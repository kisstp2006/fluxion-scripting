/* SPDX-License-Identifier: MIT OR Apache-2.0 */
/* Many listeners that come and go: in time however many there are, beside a
 * plain list that does the same by chance, in the middle of an emit and from
 * inside the listeners themselves, and with several threads emitting. The
 * core is included, for the numbers it gives and the room it takes; and what
 * it lets go of is overwritten, for nobody may read it any more. */
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* A block with its size before it. */
typedef struct block {
    _Alignas(16) size_t size;
    _Alignas(16) unsigned char bytes[];
} block;

static void *take(size_t size) {
    block *b = calloc(1, sizeof *b + size);
    if (!b) return NULL;
    b->size = size;
    return b->bytes;
}

static void let_go_of(void *p) {
    if (!p) return;
    block *b = (block *)((unsigned char *)p - offsetof(block, bytes));
    memset(b->bytes, 0xcc, b->size);
    free(b);
}

/* Always elsewhere. */
static void *move(void *p, size_t size) {
    void *to = take(size);
    if (!to || !p) return to;
    const size_t had = ((block *)((unsigned char *)p - offsetof(block, bytes)))->size;
    memcpy(to, p, had < size ? had : size);
    let_go_of(p);
    return to;
}

#define malloc(size) take(size)
#define calloc(count, size) take((count) * (size))
#define realloc(p, size) move(p, size)
#define free(p) let_go_of(p)
#include "Implementation/fluxion_scripting.c"
#undef malloc
#undef calloc
#undef realloc
#undef free

#include "fluxion_test.h"

#if FX_PLATFORM_WINDOWS
# define WIN32_LEAN_AND_MEAN
# include <windows.h>
#else
# include <pthread.h>
# include <time.h>
#endif

#define OK(call) FX_REQUIRE((call) == FX_SCRIPTING_OK)

static fx_reflect_registry *types;
static fx_scripting_api *api;
static fx_scripting_events *events;
static uint32_t first_event, second_event;

static double seconds(void) {
#if FX_PLATFORM_WINDOWS
    LARGE_INTEGER t, f;
    QueryPerformanceCounter(&t), QueryPerformanceFrequency(&f);
    return (double)t.QuadPart / (double)f.QuadPart;
#else
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + (double)t.tv_nsec * 1e-9;
#endif
}

static uint32_t chance = 1;

/* Below n, the same from run to run. */
static uint32_t pick(uint32_t n) {
    chance ^= chance << 13, chance ^= chance >> 17, chance ^= chance << 5;
    return chance % n;
}

static void setup(void) { OK(fx_scripting_events_create(api, &events)); }
static void teardown(void) { fx_scripting_events_destroy(events); }

/* ------------------------------------------------------------------ in time */

#define MANY 100000
static fx_scripting_subscription subs[MANY];
static int heard;

static void count(void *context, uint32_t event, const void *payload) { (void)context, (void)event, (void)payload, heard++; }

static void subscribe_many(uint64_t owners) {
    for (int i = 0; i < MANY; i++) OK(fx_scripting_subscribe(events, first_event, count, NULL, (uint64_t)i % owners, &subs[i]));
}

/* Some milliseconds when each is found by its number, and seconds when each is
 * looked for from the front: a busy computer lies between. */
#define IN_TIME(what)                                                                \
    do {                                                                             \
        const double began = seconds();                                              \
        what;                                                                        \
        const double took = seconds() - began;                                       \
        if (took >= 3) printf("  %s took %.0f ms\n", #what, took * 1e3);             \
        FX_CHECK(took < 3);                                                          \
    } while (0)

/* How many were not found. */
static int lost;

static void drop(fx_scripting_subscription sub) { lost += !fx_scripting_unsubscribe(events, sub); }
static void oldest_first(void) { for (int i = 0; i < MANY; i++) drop(subs[i]); }
static void newest_first(void) { for (int i = MANY; i-- > 0;) drop(subs[i]); }
static void as_it_comes(void) {
    for (uint32_t i = MANY; i > 0; i--) {
        const uint32_t at = pick(i);
        drop(subs[at]);
        subs[at] = subs[i - 1];
    }
}
static void every_other(void) { FX_CHECK(fx_scripting_unsubscribe_owner(events, 1) == MANY / 2); }
/* One goes and one comes, for as many times as there are. */
static void come_and_go(void) {
    for (int i = 0; i < MANY; i++) {
        const uint32_t at = pick(MANY);
        drop(subs[at]);
        OK(fx_scripting_subscribe(events, first_event, count, NULL, 0, &subs[at]));
    }
}

static void test_in_time(void) {
    void (*const ways[])(void) = {oldest_first, newest_first, as_it_comes};
    for (int i = 0; i < 3; i++) {
        subscribe_many(1);
        IN_TIME(ways[i]());
        FX_CHECK(lost == 0 && fx_scripting_listener_count(events, first_event) == 0);
    }
    subscribe_many(2);
    IN_TIME(every_other());
    FX_CHECK(fx_scripting_listener_count(events, first_event) == MANY / 2);
    heard = 0;
    fx_scripting_emit(events, first_event, NULL);
    FX_CHECK(heard == MANY / 2);
    FX_CHECK(fx_scripting_unsubscribe_owner(events, 0) == MANY / 2);
}

/* The room of those who went is used again, also when nothing is ever emitted. */
static void test_room(void) {
    subscribe_many(1);
    const uint32_t room = events->channels[first_event].capacity;
    for (int i = 0; i < 3; i++) IN_TIME(come_and_go());
    FX_CHECK(events->channels[first_event].capacity <= 2 * room);
    FX_CHECK(fx_scripting_listener_count(events, first_event) == MANY);
    const uint32_t most = events->channels[first_event].capacity;
    for (int i = 0; i < 2; i++) {
        as_it_comes();
        subscribe_many(1);
    }
    FX_CHECK(lost == 0 && events->channels[first_event].capacity == most);
}

/* Emits go through hardly any gaps, and few listeners have none. */
static void test_gaps(void) {
    subscribe_many(1);
    const channel *c = &events->channels[first_event];
    for (int i = 0; i < MANY / 3; i++) {
        drop(subs[i]);
        if (i % 1000) continue;
        heard = 0;
        fx_scripting_emit(events, first_event, NULL);
        FX_CHECK(heard == MANY - i - 1 && c->gaps <= c->count / PLACES_FOR_A_GAP && !c->gappy);
    }
    for (int i = MANY / 3; i < MANY - PLACES_FOR_A_GAP - 10; i++) drop(subs[i]);
    fx_scripting_emit(events, first_event, NULL);
    drop(subs[MANY - 1]);
    FX_CHECK(c->gaps == 1 && c->count == PLACES_FOR_A_GAP + 10);
    for (int i = 2; i < 20; i++) drop(subs[MANY - i]);
    fx_scripting_emit(events, first_event, NULL);
    drop(subs[MANY - 20]);
    FX_CHECK(lost == 0 && c->gaps == 0 && c->count == PLACES_FOR_A_GAP - 10);
    /* An owner's leave some at any number, until the next emit. */
    for (int i = 0; i < 10; i++) OK(fx_scripting_subscribe(events, first_event, count, NULL, 77, NULL));
    FX_CHECK(fx_scripting_unsubscribe_owner(events, 77) == 10 && c->gaps == 10);
    heard = 0;
    fx_scripting_emit(events, first_event, NULL);
    FX_CHECK(heard == PLACES_FOR_A_GAP - 10 && c->gaps == 0 && c->count == PLACES_FOR_A_GAP - 10);
}

/* The lower half of a serial is what a subscription has, and never 0. */
static void test_serials(void) {
    for (uint64_t i = 1; i <= 8; i++) {
        events->serial = (i << 32) - i;
        for (int k = 0; k < 8; k++) OK(fx_scripting_subscribe(events, first_event, count, NULL, 0, &subs[k]));
        for (int k = 0; k < 8; k++) FX_CHECK((uint32_t)subs[k] && fx_scripting_unsubscribe(events, subs[k]) && !fx_scripting_unsubscribe(events, subs[k]));
    }
    FX_CHECK(!fx_scripting_unsubscribe(events, 0) && !fx_scripting_unsubscribe(events, (uint64_t)(first_event + 1) << 32));
}

/* ------------------------------------------------------------------ beside a plain list */

typedef struct one {
    fx_scripting_subscription sub;
    uint64_t owner;
    bool there;
} one;

/* Whoever ever listened to an event, in their order. */
typedef struct plain {
    one items[4096];
    uint32_t count;
    /* How many emits of it run, one inside another. */
    int emitting;
} plain;

static plain lists[2];
/* The next that is to hear the innermost emit, up to who was there when it began. */
static struct turn {
    plain *list;
    uint32_t next, end;
} now;
static int emits, deeds;

static uint32_t event_of(const plain *p) { return p == &lists[0] ? first_event : second_event; }

static void hear(void *context, uint32_t event, const void *payload);

static uint32_t there(const plain *p) {
    uint32_t n = 0;
    for (uint32_t i = 0; i < p->count; i++) n += p->items[i].there;
    return n;
}

static void come(plain *p) {
    if (p->count == sizeof p->items / sizeof *p->items) return;
    one *o = &p->items[p->count++];
    *o = (one){0, 1 + pick(5), true};
    OK(fx_scripting_subscribe(events, event_of(p), hear, o, o->owner, &o->sub));
}

static void go(plain *p) {
    if (!p->count) return;
    one *o = &p->items[pick(p->count)];
    /* One that went before is not found again. */
    FX_CHECK(fx_scripting_unsubscribe(events, o->sub) == o->there);
    o->there = false;
}

static void owner_goes(void) {
    const uint64_t owner = 1 + pick(5);
    size_t n = 0;
    for (int l = 0; l < 2; l++)
        for (uint32_t i = 0; i < lists[l].count; i++)
            if (lists[l].items[i].there && lists[l].items[i].owner == owner) lists[l].items[i].there = false, n++;
    FX_CHECK(fx_scripting_unsubscribe_owner(events, owner) == n);
}

static void skip_gone(void) { while (now.next < now.end && !now.list->items[now.next].there) now.next++; }

static void emit(plain *p) {
    const uint32_t payload = pick(1000);
    const struct turn outer = now;
    now.list = p, now.next = 0, now.end = p->count;
    p->emitting++;
    emits++;
    fx_scripting_emit(events, event_of(p), &payload);
    p->emitting--;
    skip_gone();
    FX_CHECK(now.next == now.end);
    now = outer;
}

/* Something by chance, more coming than going or the other way round. */
static void act(uint32_t come_of_ten) {
    plain *p = &lists[pick(2)];
    deeds++;
    if (pick(200) == 0) owner_goes();
    else if (pick(10) < come_of_ten) come(p);
    else go(p);
}

static uint32_t come_of_ten;

static void hear(void *context, uint32_t event, const void *payload) {
    (void)payload;
    skip_gone();
    /* Whose turn it is, and nobody else's. */
    FX_REQUIRE(now.next < now.end && context == &now.list->items[now.next] && event == event_of(now.list));
    now.next++;
    if (pick(8) == 0) act(come_of_ten);
    /* Itself, as many do that wait for one thing. */
    if (pick(40) == 0) {
        one *o = context;
        FX_CHECK(fx_scripting_unsubscribe(events, o->sub) == o->there);
        o->there = false;
    }
    if (pick(100) == 0 && lists[0].emitting + lists[1].emitting < 3) emit(&lists[pick(2)]);
}

static void test_by_chance(void) {
    emits = deeds = 0;
    for (int round = 0; round < 40; round++) {
        /* Who is gone is taken out of the plain lists; the numbers go on, past the last there is in one of the rounds. */
        fx_scripting_unsubscribe_owner(events, 0);
        for (uint64_t owner = 1; owner <= 5; owner++) fx_scripting_unsubscribe_owner(events, owner);
        lists[0].count = lists[1].count = 0;
        if (round == 20) events->serial = UINT32_MAX - 300;
        for (int phase = 0; phase < 6; phase++) {
            come_of_ten = phase % 2 ? 2 : 7;
            for (int i = 0; i < 400; i++) {
                act(come_of_ten);
                if (pick(phase < 3 ? 20 : 300) == 0) emit(&lists[pick(2)]);
            }
            for (int l = 0; l < 2; l++) FX_CHECK(fx_scripting_listener_count(events, event_of(&lists[l])) == there(&lists[l]));
        }
    }
    FX_CHECK(emits > 1000 && deeds > 90000);
}

/* ------------------------------------------------------------------ in the middle of an emit */

static uint32_t late_event;
static char told[64];

static void tell(void *context, uint32_t event, const void *payload) {
    (void)event, (void)payload;
    strcat(told, context);
}

/* The first to listen to an event that is newer than all others that anybody
 * listens to, and many more to the one that is being told. */
static void tell_and_open(void *context, uint32_t event, const void *payload) {
    tell(context, event, payload);
    if (fx_scripting_listener_count(events, late_event)) return;
    OK(fx_scripting_subscribe(events, late_event, tell, "l", 0, NULL));
    for (int i = 0; i < 100; i++) OK(fx_scripting_subscribe(events, first_event, count, NULL, 9, NULL));
}

static void test_a_new_event_inside(void) {
    OK(fx_scripting_subscribe(events, first_event, tell_and_open, "a", 0, NULL));
    OK(fx_scripting_subscribe(events, first_event, tell, "b", 0, NULL));
    char name[32];
    snprintf(name, sizeof name, "late%u", (unsigned)api->events.count);
    OK(fx_scripting_api_add_event(api, &(fx_scripting_event_desc){.name = name}, &late_event));
    told[0] = 0, heard = 0;
    fx_scripting_emit(events, first_event, NULL);
    FX_CHECK(!strcmp(told, "ab") && heard == 0);
    fx_scripting_emit(events, late_event, NULL);
    FX_CHECK(!strcmp(told, "abl"));
    fx_scripting_emit(events, first_event, NULL);
    FX_CHECK(!strcmp(told, "ablab") && heard == 100);
}

/* All go while they are told, and come again: nothing is left of them. */
static void go_and_come(void *context, uint32_t event, const void *payload) {
    (void)payload;
    fx_scripting_subscription *mine = context;
    heard++;
    FX_CHECK(fx_scripting_unsubscribe(events, *mine) && !fx_scripting_unsubscribe(events, *mine));
    OK(fx_scripting_subscribe(events, event, go_and_come, mine, 0, mine));
}

static void test_all_go_and_come(void) {
    for (int i = 0; i < 1000; i++) OK(fx_scripting_subscribe(events, first_event, go_and_come, &subs[i], 0, &subs[i]));
    for (int i = 1; i <= 100; i++) {
        heard = 0;
        fx_scripting_emit(events, first_event, NULL);
        FX_CHECK(heard == 1000 && fx_scripting_listener_count(events, first_event) == 1000);
    }
    FX_CHECK(events->channels[first_event].capacity <= 2048);
}

/* ------------------------------------------------------------------ several threads */

#define THREADS 4
#define ROUNDS 200
/* So many that those who went leave gaps, which the threads find all at once. */
#define LISTENERS (3 * PLACES_FOR_A_GAP)
static _Atomic int began, done, sum;

static void add(void *context, uint32_t event, const void *payload) { (void)context, (void)event, (void)payload, atomic_fetch_add(&sum, 1); }

static void rest(void) {
#if FX_PLATFORM_WINDOWS
    SwitchToThread();
#else
    sched_yield();
#endif
}

static void emit_each_round(void) {
    for (int round = 1; round <= ROUNDS; round++) {
        while (atomic_load(&began) < round) rest();
        fx_scripting_emit(events, first_event, NULL);
        atomic_fetch_add(&done, 1);
    }
}

#if FX_PLATFORM_WINDOWS
static DWORD WINAPI thread(void *p) { (void)p, emit_each_round(); return 0; }
#else
static void *thread(void *p) { (void)p, emit_each_round(); return NULL; }
#endif

/* Some went before all threads emit at once: each listener left hears each of them. */
static void test_threads(void) {
    for (int i = 0; i < LISTENERS; i++) OK(fx_scripting_subscribe(events, first_event, add, NULL, 0, &subs[i]));
    began = done = 0;
#if FX_PLATFORM_WINDOWS
    HANDLE threads[THREADS];
    for (int i = 0; i < THREADS; i++) FX_REQUIRE(threads[i] = CreateThread(NULL, 0, thread, NULL, 0, NULL));
#else
    pthread_t threads[THREADS];
    for (int i = 0; i < THREADS; i++) FX_REQUIRE(!pthread_create(&threads[i], NULL, thread, NULL));
#endif
    int wrong = 0;
    for (int round = 1; round <= ROUNDS; round++) {
        const int gone = 1 + (int)pick(LISTENERS / 2 - 1);
        for (int i = 0; i < gone; i++) FX_CHECK(fx_scripting_unsubscribe(events, subs[i]));
        atomic_store(&sum, 0);
        atomic_store(&began, round);
        while (atomic_load(&done) < round * THREADS) rest();
        wrong += atomic_load(&sum) != (LISTENERS - gone) * THREADS;
        memmove(subs, subs + gone, (size_t)(LISTENERS - gone) * sizeof *subs);
        for (int i = LISTENERS - gone; i < LISTENERS; i++) OK(fx_scripting_subscribe(events, first_event, add, NULL, 0, &subs[i]));
    }
    FX_CHECK(wrong == 0);
#if FX_PLATFORM_WINDOWS
    for (int i = 0; i < THREADS; i++) WaitForSingleObject(threads[i], INFINITE), CloseHandle(threads[i]);
#else
    for (int i = 0; i < THREADS; i++) pthread_join(threads[i], NULL);
#endif
    /* And the room of those who went is still used again. */
    FX_CHECK(events->channels[first_event].capacity <= 4 * LISTENERS);
}

int main(void) {
    FX_REQUIRE(fx_reflect_registry_create(&types) == FX_REFLECT_OK);
    FX_REQUIRE(fx_reflect_registry_add_c_types(types) == FX_REFLECT_OK);
    OK(fx_scripting_api_create(types, &api));
    OK(fx_scripting_api_add_event(api, &(fx_scripting_event_desc){.name = "first", .payload = fx_reflect_registry_find(types, "uint32_t", 8)}, &first_event));
    OK(fx_scripting_api_add_event(api, &(fx_scripting_event_desc){.name = "second"}, &second_event));
    static void (*const tests[])(void) = {test_in_time, test_room, test_gaps, test_serials, test_by_chance, test_a_new_event_inside, test_all_go_and_come, test_threads};
    for (size_t i = 0; i < sizeof tests / sizeof *tests; i++) {
        setup();
        lost = 0;
        tests[i]();
        teardown();
    }
    fx_scripting_api_destroy(api);
    fx_reflect_registry_destroy(types);
    return fx_test_result("fluxion-scripting listeners that come and go");
}
