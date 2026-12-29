/* SPDX-License-Identifier: MIT OR Apache-2.0 */
/* What an engine does with its scripts every frame, timed: calls into the
 * engine by id and with conversion, against a plain function pointer and
 * reflection's call by name; handles looked up, made and let go of; events
 * emitted, posted and flushed; hooks called on one instance and on many.
 *
 *   zig build bench                  timings, printed
 *   zig build bench -- --only hook   only the cases whose name has "hook"
 *   zig build bench -- --rounds 15   more rounds (default 9)
 *
 * Each round repeats the operation until it has taken at least 30 ms; the
 * median and 95th percentile of the rounds are kept. */
#include "fluxion_scripting.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(_WIN32)
# define WIN32_LEAN_AND_MEAN
# include <windows.h>
static uint64_t now_ns(void) {
    static LARGE_INTEGER f;
    LARGE_INTEGER t;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t);
    return (uint64_t)((double)t.QuadPart * 1e9 / (double)f.QuadPart);
}
#else
# include <time.h>
static uint64_t now_ns(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000000u + (uint64_t)t.tv_nsec;
}
#endif

#define BATCH 1024
#define S(s) (s), sizeof(s) - 1
#define TRY(x)                                                       \
    do {                                                             \
        if ((x) != 0) {                                              \
            fprintf(stderr, "%s:%d: %s failed\n", __FILE__, __LINE__, #x); \
            exit(1);                                                 \
        }                                                            \
    } while (0)

static int rounds = 9;
static const char *only;

typedef void (*bench_fn)(void *context);

static int by_value(const void *a, const void *b) {
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

static void run(const char *name, uint64_t items, bench_fn f, void *context) {
    if (only && !strstr(name, only)) return;
    f(context);
    uint64_t reps = 1;
    for (;;) {
        uint64_t t = now_ns();
        for (uint64_t i = 0; i < reps; i++) f(context);
        uint64_t took = now_ns() - t;
        if (took >= 30000000 / 16) {
            reps = (reps * 30000000 + took - 1) / took;
            break;
        }
        reps *= 2;
    }
    double samples[64];
    for (int r = 0; r < rounds; r++) {
        uint64_t t = now_ns();
        for (uint64_t i = 0; i < reps; i++) f(context);
        samples[r] = (double)(now_ns() - t) / (double)reps;
    }
    qsort(samples, (size_t)rounds, sizeof *samples, by_value);
    int p95 = (rounds * 95 + 99) / 100 - 1;
    double median = samples[rounds / 2], high = samples[p95 < rounds - 1 ? p95 : rounds - 1];
    printf("%-40s%9.3f us%9.3f us%8.1f%%%8.2f ns/item\n", name, median / 1e3, high / 1e3, 100 * (high - median) / median,
           median / (double)items);
    fflush(stdout);
}

/* ------------------------------------------------------------------ the engine */

static fx_reflect_registry *types;
static fx_scripting_api *api;
static fx_scripting_handles *handles;
static fx_scripting_events *events;
static fx_scripting_host *host;
static const fx_reflect_type *f32, *i32;
static uint32_t add_id, default_id, node_class, entity_class, hit_event, update_hook;
static fx_scripting_handle entity_handles[BATCH];
static float positions[BATCH];
static void *instances[BATCH];
static fx_scripting_module module;
static volatile float sink;

static void add(void *context, void *const *args, void *result) {
    (void)context;
    *(float *)result = *(float *)args[0] + *(float *)args[1];
}

static void listen(void *context, uint32_t event, const void *payload) {
    (void)event;
    *(float *)context += *(const float *)payload;
}

static void step(void *context, void *instance, void *const *args, void *result) {
    (void)context, (void)result;
    *(float *)instance += *(const float *)args[0];
}

static bool bench_load(void *c, fx_scripting_host *h, fx_scripting_module m, fx_reflect_str p, const void *s, size_t n, void **unit) {
    (void)c, (void)h, (void)m, (void)p, (void)s, (void)n;
    *unit = &positions;
    return true;
}
static void bench_unload(void *c, void *unit) { (void)c, (void)unit; }
static bool bench_find(void *c, void *unit, fx_reflect_str name, const fx_reflect_type *type, fx_scripting_entry *out) {
    (void)c, (void)unit, (void)type;
    if (name.len != 6 || memcmp(name.ptr, "update", 6)) return false;
    *out = (fx_scripting_entry){step, NULL};
    return true;
}

static void make_engine(void) {
    TRY(fx_reflect_registry_create(&types));
    TRY(fx_reflect_registry_add_c_types(types));
    f32 = fx_reflect_registry_find(types, S("float"));
    i32 = fx_reflect_registry_find(types, S("int32_t"));
    TRY(fx_scripting_api_create(types, &api));
    const fx_reflect_type *pair[] = {f32, f32};
    fx_scripting_function_desc d = {.name = "math.add", .params = pair, .param_count = 2, .result = f32, .invoke = add};
    TRY(fx_scripting_api_add_function(api, &d, &add_id));
    static const float two = 2;
    const void *defaults[] = {NULL, &two};
    fx_scripting_function_desc dd = d;
    dd.name = "math.add_default", dd.param_defaults = defaults;
    TRY(fx_scripting_api_add_function(api, &dd, &default_id));
    /* The same function in reflection's registry, called by name there. */
    fx_reflect_method_desc rd = {.name = "add", .params = pair, .param_count = 2, .result = f32, .invoke = add};
    TRY(fx_reflect_registry_add_function(types, &rd, NULL));
    /* A few more, so lookups are not into a table of one. */
    char name[32];
    for (int i = 0; i < 200; i++) {
        snprintf(name, sizeof name, "engine.function%d", i);
        d.name = name;
        TRY(fx_scripting_api_add_function(api, &d, NULL));
    }
    fx_scripting_class_desc node = {.name = "Node", .type = f32, .base = FX_SCRIPTING_NONE};
    TRY(fx_scripting_api_add_class(api, &node, &node_class));
    fx_scripting_class_desc entity = {.name = "Entity", .type = f32, .base = node_class};
    TRY(fx_scripting_api_add_class(api, &entity, &entity_class));
    TRY(fx_scripting_handles_create(api, &handles));
    for (int i = 0; i < BATCH; i++) {
        TRY(fx_scripting_handle_create(handles, entity_class, &positions[i], &entity_handles[i]));
        instances[i] = &positions[i];
    }
    fx_scripting_event_desc hit = {.name = "hit", .payload = f32};
    TRY(fx_scripting_api_add_event(api, &hit, &hit_event));
    TRY(fx_scripting_events_create(api, &events));
    const fx_reflect_type *dt[] = {f32};
    fx_scripting_hook_desc update = {.name = "update", .params = dt, .param_count = 1};
    TRY(fx_scripting_api_add_hook(api, &update, &update_hook));
    TRY(fx_scripting_host_create(api, events, &host));
    const char *ext[] = {".bench"};
    fx_scripting_runtime_desc rt = {"bench", ext, 1, NULL, bench_load, bench_unload, bench_find, NULL, NULL};
    TRY(fx_scripting_host_add_runtime(host, &rt, NULL));
    TRY(fx_scripting_host_load(host, S("mover.bench"), "", 0, &module));
}

/* ------------------------------------------------------------------ the cases */

static void direct_invoke(void *context) {
    fx_reflect_invoke_fn volatile fn = add;
    float a = 1, b = 2, r = 0;
    void *args[] = {&a, &b};
    for (int i = 0; i < BATCH; i++) fn(context, args, &r), a = r;
    sink = r;
}

static void call_by_id(void *context) {
    (void)context;
    float a = 1, b = 2, r = 0;
    void *args[] = {&a, &b};
    for (int i = 0; i < BATCH; i++) fx_scripting_call(api, add_id, args, &r), a = r;
    sink = r;
}

static void call_values(void *context) {
    (void)context;
    int32_t a = 1, b = 2;
    float r = 0;
    fx_reflect_value args[] = {fx_reflect_value_of(i32, &a), fx_reflect_value_of(i32, &b)}, out = fx_reflect_value_of(f32, &r);
    for (int i = 0; i < BATCH; i++) fx_scripting_call_values(api, add_id, args, 2, &out);
    sink = r;
}

static void call_values_exact(void *context) {
    (void)context;
    float a = 1, b = 2, r = 0;
    fx_reflect_value args[] = {fx_reflect_value_of(f32, &a), fx_reflect_value_of(f32, &b)}, out = fx_reflect_value_of(f32, &r);
    for (int i = 0; i < BATCH; i++) fx_scripting_call_values(api, add_id, args, 2, &out);
    sink = r;
}

static void call_values_default(void *context) {
    (void)context;
    float a = 1, r = 0;
    fx_reflect_value args[] = {fx_reflect_value_of(f32, &a)}, out = fx_reflect_value_of(f32, &r);
    for (int i = 0; i < BATCH; i++) fx_scripting_call_values(api, default_id, args, 1, &out);
    sink = r;
}

static void reflect_by_name(void *context) {
    (void)context;
    float a = 1, b = 2, r = 0;
    fx_reflect_value args[] = {fx_reflect_value_of(f32, &a), fx_reflect_value_of(f32, &b)}, out = fx_reflect_value_of(f32, &r);
    for (int i = 0; i < BATCH; i++) fx_reflect_method_call(fx_reflect_registry_function(types, S("add")), NULL, args, 2, &out);
    sink = r;
}

static void lookup_by_name(void *context) {
    (void)context;
    uint32_t n = 0;
    for (int i = 0; i < BATCH; i++) n += fx_scripting_api_function(api, S("engine.function123"));
    sink = (float)n;
}

static void handle_get(void *context) {
    uint32_t cls = *(const uint32_t *)context;
    float total = 0;
    for (int i = 0; i < BATCH; i++) total += *(float *)fx_scripting_handle_get(handles, entity_handles[i], cls);
    sink = total;
}

static void handle_churn(void *context) {
    (void)context;
    fx_scripting_handle h[BATCH / 4];
    for (int k = 0; k < 4; k++) {
        for (int i = 0; i < BATCH / 4; i++) fx_scripting_handle_create(handles, entity_class, &positions[i], &h[i]);
        for (int i = 0; i < BATCH / 4; i++) fx_scripting_handle_destroy(handles, h[i]);
    }
}

static void emit(void *context) {
    (void)context;
    float one = 1;
    for (int i = 0; i < BATCH; i++) fx_scripting_emit(events, hit_event, &one);
}

static void emit_wide(void *context) {
    (void)context;
    float one = 1;
    for (int i = 0; i < BATCH / 16; i++) fx_scripting_emit(events, hit_event, &one);
}

#define CROWD 10000
static fx_scripting_subscription crowd[CROWD];

/* The oldest of ten thousand goes, and another comes. */
static void listener_churn(void *context) {
    static uint32_t oldest;
    for (int i = 0; i < BATCH; i++) {
        fx_scripting_subscription *sub = &crowd[oldest++ % CROWD];
        fx_scripting_unsubscribe(events, *sub);
        fx_scripting_subscribe(events, hit_event, listen, context, 0, sub);
    }
}

static void post_flush(void *context) {
    (void)context;
    float one = 1;
    for (int i = 0; i < BATCH; i++) fx_scripting_post(events, hit_event, &one);
    fx_scripting_flush(events);
}

static void hook_each(void *context) {
    (void)context;
    float dt = 0.001f;
    void *args[] = {&dt};
    for (int i = 0; i < BATCH; i++) fx_scripting_host_call_hook(host, module, update_hook, instances[i], args, NULL);
}

static void hook_all(void *context) {
    (void)context;
    float dt = 0.001f;
    void *args[] = {&dt};
    fx_scripting_host_call_hook_all(host, module, update_hook, instances, BATCH, args);
}

static void describe(void *context) {
    char *buffer = context;
    sink = (float)fx_scripting_api_describe(api, buffer, 1 << 20);
}

int main(int argc, char **argv) {
    for (int i = 1; i < argc; i++) {
        const char *value = i + 1 < argc ? argv[i + 1] : "";
        if (!strcmp(argv[i], "--only")) only = value, i++;
        else if (!strcmp(argv[i], "--rounds")) rounds = atoi(value), i++;
        else {
            fprintf(stderr, "unknown argument: %s\n", argv[i]);
            return 1;
        }
    }
    if (rounds < 1) rounds = 1;
    if (rounds > 64) rounds = 64;
    make_engine();
    printf("%-40s%12s%12s%9s%16s\n", "case", "median", "p95", "spread", "per item");

    run("call-function-pointer-x1024", BATCH, direct_invoke, NULL);
    run("call-by-id-x1024", BATCH, call_by_id, NULL);
    run("call-converted-x1024", BATCH, call_values, NULL);
    run("call-values-exact-x1024", BATCH, call_values_exact, NULL);
    run("call-values-default-x1024", BATCH, call_values_default, NULL);
    run("call-reflection-by-name-x1024", BATCH, reflect_by_name, NULL);
    run("function-lookup-by-name-x1024", BATCH, lookup_by_name, NULL);
    run("handle-get-x1024", BATCH, handle_get, &entity_class);
    run("handle-get-as-base-x1024", BATCH, handle_get, &node_class);
    run("handle-create-destroy-x1024", BATCH, handle_churn, NULL);
    float heard = 0;
    TRY(fx_scripting_subscribe(events, hit_event, listen, &heard, 0, NULL));
    run("emit-one-listener-x1024", BATCH, emit, NULL);
    run("post-flush-one-listener-x1024", BATCH, post_flush, NULL);
    for (int i = 1; i < 16; i++) TRY(fx_scripting_subscribe(events, hit_event, listen, &heard, 0, NULL));
    run("emit-16-listeners-x64", BATCH, emit_wide, NULL);
    for (int i = 0; i < CROWD; i++) TRY(fx_scripting_subscribe(events, hit_event, listen, &heard, 0, &crowd[i]));
    run("drop-and-subscribe-of-10000-x1024", BATCH, listener_churn, &heard);
    run("hook-call-each-x1024", BATCH, hook_each, NULL);
    run("hook-call-all-x1024", BATCH, hook_all, NULL);
    char *buffer = malloc(1 << 20);
    run("api-describe-205-functions", 1, describe, buffer);
    free(buffer);

    fx_scripting_host_destroy(host);
    fx_scripting_events_destroy(events);
    fx_scripting_handles_destroy(handles);
    fx_scripting_api_destroy(api);
    fx_reflect_registry_destroy(types);
    return 0;
}
