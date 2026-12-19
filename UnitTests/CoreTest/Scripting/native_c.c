/* SPDX-License-Identifier: MIT OR Apache-2.0 */
/* The C API from C: a small engine's API - functions, classes over handles,
 * a component, events and hooks - and a toy language run through the host,
 * loaded, reloaded wrong and right, raising and reporting. */
#include "fluxion_scripting.h"
#include "fluxion_json.h"
#include "fluxion_test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define OK(call) FX_REQUIRE((call) == FX_SCRIPTING_OK)
#define S(s) s, sizeof(s) - 1

static fx_reflect_registry *types;
static fx_scripting_api *api;
static fx_scripting_handles *handles;
static const fx_reflect_type *f32, *i32, *body_type;
static uint32_t node_class, entity_class;

typedef struct Body {
    float x, y;
    float health;
} Body;

/* ------------------------------------------------------------------ functions */

static void add(void *context, void *const *args, void *result) {
    (void)context;
    *(float *)result = *(float *)args[0] + *(float *)args[1];
}

static void divide(void *context, void *const *args, void *result) {
    (void)context;
    if (*(int32_t *)args[1] == 0) {
        fx_scripting_raise(7, S("divided by zero"));
        return;
    }
    *(int32_t *)result = *(int32_t *)args[0] / *(int32_t *)args[1];
}

static void entity_heal(void *context, void *const *args, void *result) {
    (void)context;
    Body *b = fx_scripting_handle_get(handles, *(fx_scripting_handle *)args[0], entity_class);
    if (!b) {
        fx_scripting_raise(1, S("a dead entity"));
        return;
    }
    b->health += *(float *)args[1];
    *(float *)result = b->health;
}

static void node_x(void *context, void *const *args, void *result) {
    (void)context;
    Body *b = fx_scripting_handle_get(handles, *(fx_scripting_handle *)args[0], node_class);
    *(float *)result = b ? b->x : -1;
}

static void test_functions(void) {
    const fx_reflect_type *pair[] = {f32, f32};
    const char *names[] = {"a", "b"};
    static const float one = 1;
    const void *defaults[] = {NULL, &one};
    fx_scripting_function_desc d = {.name = "math.add", .doc = "a + b", .params = pair, .param_names = names, .param_defaults = defaults,
                                    .param_count = 2, .result = f32, .invoke = add};
    uint32_t add_id, div_id;
    OK(fx_scripting_api_add_function(api, &d, &add_id));
    FX_CHECK(fx_scripting_api_add_function(api, &d, NULL) == FX_SCRIPTING_NAME_TAKEN);
    const fx_reflect_type *ints[] = {i32, i32};
    fx_scripting_function_desc dd = {.name = "math.divide", .params = ints, .param_count = 2, .result = i32, .invoke = divide};
    OK(fx_scripting_api_add_function(api, &dd, &div_id));
    FX_CHECK(fx_scripting_api_function(api, S("math.add")) == add_id && fx_scripting_api_function(api, S("math.mul")) == FX_SCRIPTING_NONE);

    float a = 2, b = 3.5f, sum = 0;
    void *args[] = {&a, &b};
    OK(fx_scripting_call(api, add_id, args, &sum));
    FX_CHECK(sum == 5.5f);
    FX_CHECK(fx_scripting_call(api, 99, args, &sum) == FX_SCRIPTING_NOT_FOUND);

    /* Converted, and the default for b. */
    int32_t seven = 7, zero = 0, quotient = 0;
    fx_reflect_value seven_v = fx_reflect_value_of(i32, &seven), out = fx_reflect_value_of(f32, &sum);
    OK(fx_scripting_call_values(api, add_id, &seven_v, 1, &out));
    FX_CHECK(sum == 8);

    /* Raised, taken, gone. */
    void *div_args[] = {&seven, &zero};
    FX_CHECK(fx_scripting_call(api, div_id, div_args, &quotient) == FX_SCRIPTING_RAISED);
    fx_scripting_error e;
    FX_CHECK(fx_scripting_take_error(&e) && e.code == 7 && e.message.len == 15 && !memcmp(e.message.ptr, "divided by zero", 15));
    FX_CHECK(!fx_scripting_take_error(&e) && !fx_scripting_raised());
    /* A conversion refused raises with the reflection status. */
    fx_reflect_str text = {"x", 1};
    fx_reflect_value text_v = fx_reflect_value_of(fx_reflect_registry_find(types, S("string")), &text);
    FX_CHECK(fx_scripting_call_values(api, add_id, &text_v, 1, &out) == FX_SCRIPTING_RAISED);
    FX_CHECK(fx_scripting_take_error(&e) && e.code == FX_REFLECT_ARGUMENT_TYPE);
}

/* ------------------------------------------------------------------ replacing */

static void subtract(void *context, void *const *args, void *result) {
    (void)context;
    *(float *)result = *(float *)args[0] - *(float *)args[1];
}

static void node_y(void *context, void *const *args, void *result) {
    (void)context;
    Body *b = fx_scripting_handle_get(handles, *(fx_scripting_handle *)args[0], node_class);
    *(float *)result = b ? b->y : -1;
}

static void test_replace(void) {
    const fx_reflect_type *ints[] = {i32, i32};
    fx_scripting_function_desc older = {.name = "math.scale", .params = ints, .param_count = 2, .result = i32, .invoke = divide};
    uint32_t before, id;
    OK(fx_scripting_api_add_function(api, &older, &before));
    const fx_reflect_type *pair[] = {f32, f32};
    const char *names[] = {"a", "b"};
    float two = 2;
    const void *defaults[] = {NULL, &two};
    fx_scripting_function_desc newer = {.name = "math.scale", .doc = "a - b", .params = pair, .param_names = names, .param_defaults = defaults,
                                        .param_count = 2, .result = f32, .invoke = subtract};
    OK(fx_scripting_api_replace_function(api, &newer, &id));
    two = 99; /* the core keeps a copy of the default */
    FX_CHECK(id == before && fx_scripting_api_function(api, S("math.scale")) == before);
    float a = 5, b = 1.5f, difference = 0;
    void *args[] = {&a, &b};
    OK(fx_scripting_call(api, id, args, &difference));
    FX_CHECK(difference == 3.5f);
    const fx_scripting_function *f = fx_scripting_api_function_at(api, id);
    const fx_reflect_param *second = fx_reflect_type_param_at(f->method.type, 1);
    FX_CHECK(second->type == f32 && *(const float *)second->default_value == 2 && fx_reflect_type_result(f->method.type) == f32);
    newer.name = "math.nothing";
    FX_CHECK(fx_scripting_api_replace_function(api, &newer, NULL) == FX_SCRIPTING_NOT_FOUND);

    /* A method, by its Class.method name: still its class's, the handle first. */
    fx_scripting_function_desc y = {.name = "Node.x", .result = f32, .invoke = node_y};
    uint32_t x = fx_scripting_api_function(api, S("Node.x"));
    OK(fx_scripting_api_replace_function(api, &y, &id));
    Body spot = {3, 4, 5};
    fx_scripting_handle h;
    OK(fx_scripting_handle_create(handles, node_class, &spot, &h));
    float got = 0;
    void *self[] = {&h};
    OK(fx_scripting_call(api, id, self, &got));
    FX_CHECK(id == x && got == 4 && fx_scripting_api_function_at(api, id)->owner == node_class
             && fx_scripting_api_method(api, node_class, S("x")) == x);
}

/* ------------------------------------------------------------------ classes and handles */

static void test_classes(void) {
    fx_scripting_function_desc node_methods[] = {{.name = "x", .result = f32, .invoke = node_x}};
    fx_scripting_class_desc node = {.name = "Node", .type = body_type, .base = FX_SCRIPTING_NONE, .methods = node_methods, .method_count = 1};
    OK(fx_scripting_api_add_class(api, &node, &node_class));
    const fx_reflect_type *heal_params[] = {f32};
    fx_scripting_function_desc entity_methods[] = {{.name = "heal", .doc = "more health", .params = heal_params, .param_count = 1, .result = f32,
                                                    .invoke = entity_heal}};
    fx_scripting_class_desc entity = {.name = "Entity", .type = body_type, .base = node_class, .methods = entity_methods, .method_count = 1};
    OK(fx_scripting_api_add_class(api, &entity, &entity_class));
    FX_CHECK(fx_scripting_api_add_class(api, &entity, NULL) == FX_SCRIPTING_NAME_TAKEN);
    fx_scripting_class_desc orphan = {.name = "Orphan", .type = body_type, .base = 40};
    FX_CHECK(fx_scripting_api_add_class(api, &orphan, NULL) == FX_SCRIPTING_NOT_FOUND);

    uint32_t heal = fx_scripting_api_method(api, entity_class, S("heal")), x = fx_scripting_api_method(api, entity_class, S("x"));
    FX_CHECK(heal != FX_SCRIPTING_NONE && heal == fx_scripting_api_function(api, S("Entity.heal")));
    FX_CHECK(x == fx_scripting_api_function(api, S("Node.x")) && fx_scripting_api_method(api, node_class, S("heal")) == FX_SCRIPTING_NONE);
    FX_CHECK(fx_scripting_api_class_is(api, entity_class, node_class) && !fx_scripting_api_class_is(api, node_class, entity_class));
    FX_CHECK(fx_scripting_api_function_at(api, heal)->owner == entity_class);

    Body hero = {1, 2, 50}, other = {9, 9, 9};
    fx_scripting_handle h, h2;
    OK(fx_scripting_handle_create(handles, entity_class, &hero, &h));
    FX_CHECK(fx_scripting_handle_get(handles, h, entity_class) == &hero);
    FX_CHECK(fx_scripting_handle_get(handles, h, node_class) == &hero);    /* a base's class */
    FX_CHECK(fx_scripting_handle_get(handles, 0, entity_class) == NULL);

    /* A method through its handle, called and converted. */
    float more = 25, now = 0, at_x = 0;
    void *heal_args[] = {&h, &more};
    OK(fx_scripting_call(api, heal, heal_args, &now));
    FX_CHECK(now == 75 && hero.health == 75);
    int32_t ten = 10;
    fx_reflect_value margs[] = {fx_reflect_value_of(fx_reflect_registry_find(types, S("fx_scripting_handle")), &h), fx_reflect_value_of(i32, &ten)};
    fx_reflect_value result = fx_reflect_value_of(f32, &now);
    OK(fx_scripting_call_values(api, heal, margs, 2, &result));
    FX_CHECK(now == 85);
    void *x_args[] = {&h};
    OK(fx_scripting_call(api, x, x_args, &at_x));
    FX_CHECK(at_x == 1);

    /* Gone: stale, and its slot's next object does not answer to it. */
    FX_CHECK(fx_scripting_handle_destroy(handles, h) && !fx_scripting_handle_destroy(handles, h));
    FX_CHECK(fx_scripting_handle_get(handles, h, entity_class) == NULL);
    FX_CHECK(fx_scripting_call(api, heal, heal_args, &now) == FX_SCRIPTING_RAISED && fx_scripting_take_error(NULL));
    OK(fx_scripting_handle_create(handles, entity_class, &other, &h2));
    FX_CHECK((uint32_t)h2 == (uint32_t)h && h2 != h);
    FX_CHECK(fx_scripting_handle_get(handles, h, entity_class) == NULL && fx_scripting_handle_get(handles, h2, entity_class) == &other);
    FX_CHECK(fx_scripting_handle_move(handles, h2, &hero) && fx_scripting_handle_get(handles, h2, entity_class) == &hero);
    uint32_t cls = 0;
    FX_CHECK(fx_scripting_handle_any(handles, h2, &cls) == &hero && cls == entity_class);
    FX_CHECK(handles->live == 1);
}

/* ------------------------------------------------------------------ components */

static Body bodies[4];
static bool has_body[4];

static void *body_get(void *context, uint64_t entity) {
    (void)context;
    return entity < 4 && has_body[entity] ? &bodies[entity] : NULL;
}

static void *body_add(void *context, uint64_t entity) {
    (void)context;
    if (entity >= 4) return NULL;
    if (!has_body[entity]) bodies[entity] = (Body){0, 0, 100};
    has_body[entity] = true;
    return &bodies[entity];
}

static bool body_remove(void *context, uint64_t entity) {
    (void)context;
    bool had = entity < 4 && has_body[entity];
    if (had) has_body[entity] = false;
    return had;
}

static void test_components(void) {
    static const fx_scripting_component_ops ops = {body_get, body_add, body_remove};
    fx_scripting_component_desc d = {.name = "Body", .doc = "where and how well", .type = body_type, .ops = &ops};
    uint32_t id;
    OK(fx_scripting_api_add_component(api, &d, &id));
    const fx_scripting_component *c = fx_scripting_api_component_at(api, fx_scripting_api_component(api, S("Body")));
    FX_CHECK(c && c->type == body_type && c->ops.get(c->context, 2) == NULL);
    Body *b = c->ops.add(c->context, 2);
    FX_CHECK(b && b->health == 100 && c->ops.get(c->context, 2) == b);
    FX_CHECK(c->ops.remove(c->context, 2) && !c->ops.get(c->context, 2));
}

/* ------------------------------------------------------------------ events */

static fx_scripting_events *events;
static uint32_t hit_event, tick_event;
static char heard[64];
static size_t heard_len;
static fx_scripting_subscription to_drop;

static void hear(void *context, uint32_t event, const void *payload) {
    (void)event;
    heard[heard_len++] = *(const char *)context;
    if (payload) heard[heard_len++] = (char)('0' + (int)*(const float *)payload);
}

static void hear_and_leave(void *context, uint32_t event, const void *payload) {
    hear(context, event, payload);
    fx_scripting_unsubscribe(events, to_drop);
    fx_scripting_subscribe(events, event, hear, "z", 0, NULL);
}

static void hear_and_post(void *context, uint32_t event, const void *payload) {
    hear(context, event, payload);
    float again = 7;
    fx_scripting_post(events, hit_event, &again);
}

static void test_events(void) {
    fx_scripting_event_desc hit = {.name = "hit", .payload = f32}, tick = {.name = "tick"};
    OK(fx_scripting_api_add_event(api, &hit, &hit_event));
    OK(fx_scripting_api_add_event(api, &tick, &tick_event));
    OK(fx_scripting_events_create(api, &events));
    fx_scripting_subscription a, b;
    OK(fx_scripting_subscribe(events, hit_event, hear_and_leave, "a", 0, &a));
    OK(fx_scripting_subscribe(events, hit_event, hear, "b", 0, &b));
    to_drop = b;
    float three = 3;
    fx_scripting_emit(events, hit_event, &three);
    /* a heard it and dropped b, which was not called; z came in after. */
    FX_CHECK(heard_len == 2 && !memcmp(heard, "a3", 2));
    heard_len = 0;
    FX_CHECK(fx_scripting_unsubscribe(events, a) && !fx_scripting_unsubscribe(events, a));
    fx_scripting_emit(events, hit_event, &three);
    FX_CHECK(heard_len == 2 && !memcmp(heard, "z3", 2));

    /* Owned, and dropped together. */
    OK(fx_scripting_subscribe(events, tick_event, hear, "o", 42, NULL));
    OK(fx_scripting_subscribe(events, hit_event, hear, "p", 42, NULL));
    FX_CHECK(fx_scripting_listener_count(events, hit_event) == 2);
    FX_CHECK(fx_scripting_unsubscribe_owner(events, 42) == 2 && fx_scripting_listener_count(events, hit_event) == 1);

    /* Posted, copied, flushed in order; one posted while flushing waits. */
    heard_len = 0;
    OK(fx_scripting_subscribe(events, tick_event, hear_and_post, "t", 0, NULL));
    float one = 1, two = 2;
    OK(fx_scripting_post(events, hit_event, &one));
    OK(fx_scripting_post(events, tick_event, NULL));
    OK(fx_scripting_post(events, hit_event, &two));
    one = two = 9;
    FX_CHECK(heard_len == 0);
    FX_CHECK(fx_scripting_flush(events) == 3);
    FX_CHECK(heard_len == 5 && !memcmp(heard, "z1tz2", 5));
    FX_CHECK(fx_scripting_flush(events) == 1 && heard_len == 7 && !memcmp(heard + 5, "z7", 2));
    FX_CHECK(fx_scripting_flush(events) == 0);
    FX_CHECK(fx_scripting_subscribe(events, 99, hear, "x", 0, NULL) == FX_SCRIPTING_INVALID_ARGUMENT);
}

/* ------------------------------------------------------------------ a toy language */

/* A unit: which hooks it has, as "ready", "update" or "boom" lines, and a
 * count carried across a reload. A line "error L:C text" fails the load. */
typedef struct toy_unit {
    bool ready, update, boom;
    int count;
} toy_unit;

static fx_scripting_host *host;
static uint32_t ready_hook, update_hook;
static int migrations, activations, unloaded;

static bool toy_load(void *context, fx_scripting_host *h, fx_scripting_module module, fx_reflect_str path, const void *source, size_t len,
                     void **unit) {
    (void)context;
    char text[256];
    if (len >= sizeof text) return false;
    memcpy(text, source, len);
    text[len] = 0;
    toy_unit u = {0};
    bool ok = true;

    for (char *at = text; *at;) {
        char *end = strchr(at, '\n');
        if (end) *end = 0;
        unsigned l, c;
        if (!strcmp(at, "ready")) u.ready = true;
        else if (!strcmp(at, "update")) u.update = true;
        else if (!strcmp(at, "boom")) u.boom = u.update = true;
        else if (sscanf(at, "error %u:%u", &l, &c) == 2) {
            const char *why = strchr(strchr(at, ':'), ' ') + 1;
            fx_scripting_diagnostic d = {FX_SCRIPTING_ERROR, l, c, path, {why, strlen(why)}, 0};
            fx_scripting_report(h, module, &d);
            ok = false;
        }
        at = end ? end + 1 : at + strlen(at);
    }
    if (!ok) return false;
    toy_unit *p = malloc(sizeof *p);
    *p = u;
    *unit = p;
    return true;
}

static void toy_unload(void *context, void *unit) {
    (void)context;
    unloaded++;
    free(unit);
}

static void toy_update(void *context, void *instance, void *const *args, void *result) {
    (void)result;
    toy_unit *u = context;
    if (u->boom) {
        fx_scripting_raise_at(3, S("boom.toy"), 4, 2, S("it went off"));
        return;
    }
    u->count++;
    *(float *)instance += *(float *)args[0];
}

static void toy_ready(void *context, void *instance, void *const *args, void *result) {
    (void)context, (void)args, (void)result;
    *(float *)instance = 100;
}

static bool toy_find(void *context, void *unit, fx_reflect_str name, const fx_reflect_type *type, fx_scripting_entry *out) {
    (void)context, (void)type;
    toy_unit *u = unit;
    if (name.len == 6 && !memcmp(name.ptr, "update", 6) && u->update) *out = (fx_scripting_entry){toy_update, u};
    else if (name.len == 5 && !memcmp(name.ptr, "ready", 5) && u->ready) *out = (fx_scripting_entry){toy_ready, u};
    else return false;
    return true;
}

static void toy_migrate(void *context, void *old_unit, void *new_unit) {
    (void)context;
    ((toy_unit *)new_unit)->count = ((toy_unit *)old_unit)->count;
    migrations++;
}

static void toy_activate(void *context, fx_scripting_host *h, fx_scripting_module module, void *unit) {
    (void)context, (void)unit;
    activations++;
    fx_scripting_subscribe(fx_scripting_host_events(h), tick_event, hear, "m", module, NULL);
}

static size_t reports, reloads, failed_reloads;
static void on_report(void *context, fx_scripting_module module, const fx_scripting_diagnostic *d) {
    (void)context, (void)module, (void)d;
    reports++;
}
static void on_reload(void *context, fx_scripting_module module, bool loaded) {
    (void)context, (void)module;
    if (loaded) reloads++;
    else failed_reloads++;
}

static void test_host(void) {
    const fx_reflect_type *dt[] = {f32};
    const char *dt_name[] = {"dt"};
    fx_scripting_hook_desc ready = {.name = "ready"}, update = {.name = "update", .params = dt, .param_names = dt_name, .param_count = 1};
    OK(fx_scripting_api_add_hook(api, &ready, &ready_hook));
    OK(fx_scripting_api_add_hook(api, &update, &update_hook));
    FX_CHECK(fx_scripting_api_hook(api, S("update")) == update_hook);

    OK(fx_scripting_host_create(api, events, &host));
    fx_scripting_host_on_report(host, on_report, NULL);
    fx_scripting_host_on_reload(host, on_reload, NULL);
    const char *ext[] = {".toy"};
    fx_scripting_runtime_desc toy = {"toy", ext, 1, NULL, toy_load, toy_unload, toy_find, toy_migrate, toy_activate};
    uint32_t toy_id;
    OK(fx_scripting_host_add_runtime(host, &toy, &toy_id));
    FX_CHECK(fx_scripting_host_add_runtime(host, &toy, NULL) == FX_SCRIPTING_NAME_TAKEN);
    FX_CHECK(fx_scripting_host_runtime_for(host, S("res://a/Mover.TOY")) == toy_id);
    FX_CHECK(fx_scripting_host_runtime_for(host, S("res://a.toy/mover")) == FX_SCRIPTING_NONE);

    fx_scripting_module m, none;
    FX_CHECK(fx_scripting_host_load(host, S("mover.lua"), S("update"), &none) == FX_SCRIPTING_NO_RUNTIME);
    OK(fx_scripting_host_load(host, S("res://mover.toy"), S("update"), &m));
    FX_CHECK(fx_scripting_host_find(host, S("res://mover.toy")) == m);
    FX_CHECK(fx_scripting_host_has_hook(host, m, update_hook) && !fx_scripting_host_has_hook(host, m, ready_hook));
    fx_scripting_module_info info;
    FX_CHECK(fx_scripting_host_module_info(host, m, &info) && info.version == 1 && info.runtime == toy_id && activations == 1);

    /* Hooks on many instances, found at load. */
    float xs[3] = {0, 10, 20}, step = 0.5f;
    void *instances[] = {&xs[0], &xs[1], &xs[2]}, *args[] = {&step};
    OK(fx_scripting_host_call_hook_all(host, m, update_hook, instances, 3, args));
    OK(fx_scripting_host_call_hook(host, m, update_hook, &xs[0], args, NULL));
    FX_CHECK(xs[0] == 1 && xs[1] == 10.5f && xs[2] == 20.5f && ((toy_unit *)info.unit)->count == 4);
    FX_CHECK(fx_scripting_host_call_hook(host, m, ready_hook, &xs[0], NULL, NULL) == FX_SCRIPTING_NOT_FOUND);
    fx_scripting_entry entry;
    OK(fx_scripting_host_entry(host, m, S("update"), &entry));
    FX_CHECK(fx_scripting_host_entry(host, m, S("draw"), &entry) == FX_SCRIPTING_NOT_FOUND);

    /* Its activate subscribed, owned by the module. */
    heard_len = 0;
    fx_scripting_emit(events, tick_event, NULL);
    FX_CHECK(heard_len >= 1 && memchr(heard, 'm', heard_len));

    /* A reload that does not load: the old code runs on, the errors kept. */
    FX_CHECK(fx_scripting_host_reload(host, m, S("ready\nerror 2:7 no such thing")) == FX_SCRIPTING_LOAD_FAILED);
    FX_CHECK(failed_reloads == 1 && reports == 1);
    FX_CHECK(fx_scripting_host_diagnostic_count(host, m) == 1);
    const fx_scripting_diagnostic *d = fx_scripting_host_diagnostic_at(host, m, 0);
    FX_CHECK(d && d->severity == FX_SCRIPTING_ERROR && d->line == 2 && d->column == 7 && d->message.len == 13 &&
             !memcmp(d->message.ptr, "no such thing", 13) && d->file.len == 15 && !memcmp(d->file.ptr, "res://mover.toy", 15));
    OK(fx_scripting_host_call_hook(host, m, update_hook, &xs[0], args, NULL));
    FX_CHECK(xs[0] == 1.5f);

    /* One that does: state carried, the old subscriptions gone, new hooks. */
    OK(fx_scripting_host_reload(host, m, S("ready\nupdate")));
    FX_CHECK(fx_scripting_host_module_info(host, m, &info) && info.version == 2 && info.diagnostic_count == 0);
    FX_CHECK(migrations == 1 && unloaded == 1 && activations == 2 && reloads == 2);
    FX_CHECK(((toy_unit *)info.unit)->count == 5);
    FX_CHECK(fx_scripting_host_has_hook(host, m, ready_hook));
    OK(fx_scripting_host_call_hook(host, m, ready_hook, &xs[0], NULL, NULL));
    FX_CHECK(xs[0] == 100);
    heard_len = 0;
    fx_scripting_emit(events, tick_event, NULL);
    size_t ms = 0;
    for (size_t i = 0; i < heard_len; i++) ms += heard[i] == 'm';
    FX_CHECK(ms == 1);

    /* A raise in a hook, reported against the module where it happened. */
    OK(fx_scripting_host_reload(host, m, S("boom")));
    FX_CHECK(fx_scripting_host_call_hook_all(host, m, update_hook, instances, 3, args) == FX_SCRIPTING_RAISED);
    d = fx_scripting_host_diagnostic_at(host, m, 0);
    FX_CHECK(d && d->code == 3 && d->line == 4 && d->column == 2 && d->file.len == 8 && !memcmp(d->message.ptr, "it went off", 11));
    FX_CHECK(!fx_scripting_raised());

    /* A first load that fails still makes the module; a reload mends it. */
    fx_scripting_module broken;
    FX_CHECK(fx_scripting_host_load(host, S("broken.toy"), S("error 1:1 nope"), &broken) == FX_SCRIPTING_LOAD_FAILED);
    FX_CHECK(broken && fx_scripting_host_module_info(host, broken, &info) && info.version == 0 && !info.unit);
    FX_CHECK(fx_scripting_host_call_hook(host, broken, update_hook, &xs[0], args, NULL) == FX_SCRIPTING_NO_CODE);
    OK(fx_scripting_host_reload(host, broken, S("update")));
    FX_CHECK(fx_scripting_host_module_info(host, broken, &info) && info.version == 1);

    /* Gone, and stale. */
    FX_CHECK(fx_scripting_host_unload(host, m) && !fx_scripting_host_unload(host, m));
    FX_CHECK(fx_scripting_host_call_hook(host, m, update_hook, &xs[0], args, NULL) == FX_SCRIPTING_NOT_FOUND);
    fx_scripting_module again;
    OK(fx_scripting_host_load(host, S("again.toy"), S("update"), &again));
    FX_CHECK((uint32_t)again == (uint32_t)m && again != m && !fx_scripting_host_module_info(host, m, &info));
}

/* ------------------------------------------------------------------ the description */

static void test_describe(void) {
    size_t n = fx_scripting_api_describe(api, NULL, 0);
    char *text = malloc(n + 1);
    FX_REQUIRE(text && fx_scripting_api_describe(api, text, n + 1) == n && strlen(text) == n);
    FX_CHECK(fx_json_valid((const uint8_t *)text, n, FX_JSON_SYNTAX_JSON, FX_JSON_FORMAT_JSON, 64, NULL));
    const char *wanted[] = {"\"name\":\"math.add\",\"doc\":\"a + b\",\"params\":[{\"name\":\"a\",\"type\":\"float\"},{\"name\":\"b\",\"type\":\"float\",\"optional\":true,\"default\":1}],\"result\":\"float\"",
                            "\"name\":\"Entity\",\"type\":\"Body\",\"base\":\"Node\",\"methods\":[{\"name\":\"heal\",\"doc\":\"more health\",\"params\":[{\"name\":\"arg0\",\"type\":\"float\"}]",
                            "\"name\":\"hit\",\"payload\":\"float\"",
                            "\"name\":\"update\",\"params\":[{\"name\":\"dt\",\"type\":\"float\"}],\"result\":null",
                            "{\"name\":\"Body\",\"kind\":\"record\",\"size\":12,\"alignment\":4,\"fields\":[{\"name\":\"x\",\"type\":\"float\",\"offset\":0}",
                            "{\"name\":\"float\",\"kind\":\"float\",\"size\":4,\"alignment\":4,\"bits\":32}"};
    for (size_t i = 0; i < sizeof wanted / sizeof *wanted; i++) {
        if (!strstr(text, wanted[i])) fprintf(stderr, "missing %s\n", wanted[i]);
        FX_CHECK(strstr(text, wanted[i]) != NULL);
    }
    uint64_t before = fx_scripting_api_fingerprint(api);
    FX_CHECK(before != 0 && before == fx_scripting_api_fingerprint(api));
    fx_scripting_event_desc more = {.name = "more"};
    OK(fx_scripting_api_add_event(api, &more, NULL));
    FX_CHECK(fx_scripting_api_fingerprint(api) != before);
    free(text);
}

/* Each given again in place, as code loaded again gives it: its id kept. */
static void test_replace_shapes(void) {
    fx_scripting_function_desc y = {.name = "y", .result = f32, .invoke = node_y};
    uint32_t id;
    OK(fx_scripting_api_add_method(api, node_class, &y, &id));
    FX_CHECK(fx_scripting_api_method(api, node_class, S("y")) == id && fx_scripting_api_method(api, entity_class, S("y")) == id
             && fx_scripting_api_function_at(api, id)->owner == node_class);
    FX_CHECK(fx_scripting_api_add_method(api, node_class, &y, NULL) == FX_SCRIPTING_NAME_TAKEN
             && fx_scripting_api_add_method(api, 99, &y, NULL) == FX_SCRIPTING_NOT_FOUND);
    size_t n = fx_scripting_api_describe(api, NULL, 0);
    char *text = malloc(n + 1);
    FX_REQUIRE(text && fx_scripting_api_describe(api, text, n + 1) == n);
    const char *node = strstr(text, "{\"name\":\"Node\""), *added = strstr(text, "{\"name\":\"y\""), *next = strstr(text, "{\"name\":\"Entity\"");
    FX_CHECK(node && added && next && node < added && added < next);
    free(text);

    fx_scripting_class_desc moved = {.name = "Node", .doc = "moved", .type = body_type, .base = FX_SCRIPTING_NONE};
    OK(fx_scripting_api_replace_class(api, &moved, &id));
    FX_CHECK(id == node_class && fx_scripting_api_class_at(api, id)->doc.len == 5);
    moved.base = entity_class;
    FX_CHECK(fx_scripting_api_replace_class(api, &moved, NULL) == FX_SCRIPTING_NOT_FOUND);

    uint32_t body = fx_scripting_api_component(api, S("Body"));
    const fx_scripting_component *older = fx_scripting_api_component_at(api, body);
    fx_scripting_component_desc component = {.name = "Body", .doc = "again", .type = body_type, .ops = &older->ops};
    OK(fx_scripting_api_replace_component(api, &component, &id));
    FX_CHECK(id == body && fx_scripting_api_component_at(api, id)->doc.len == 5);

    fx_scripting_event_desc hit = {.name = "hit", .payload = i32};
    OK(fx_scripting_api_replace_event(api, &hit, &id));
    FX_CHECK(id == hit_event && fx_scripting_api_event_at(api, id)->payload == i32);

    const fx_reflect_type *two[] = {f32, f32};
    const char *names[] = {"dt", "scale"};
    fx_scripting_hook_desc update = {.name = "update", .params = two, .param_names = names, .param_count = 2};
    OK(fx_scripting_api_replace_hook(api, &update, &id));
    FX_CHECK(id == update_hook && fx_reflect_type_param_count(fx_scripting_api_hook_at(api, id)->type) == 2);
    update.name = "nothing";
    FX_CHECK(fx_scripting_api_replace_hook(api, &update, NULL) == FX_SCRIPTING_NOT_FOUND);
}

int main(void) {
    FX_REQUIRE(fx_scripting_abi_version() == FX_SCRIPTING_ABI_VERSION);
    OK(fx_reflect_registry_create(&types) == FX_REFLECT_OK ? FX_SCRIPTING_OK : FX_SCRIPTING_OUT_OF_MEMORY);
    FX_REQUIRE(fx_reflect_registry_add_c_types(types) == FX_REFLECT_OK);
    f32 = fx_reflect_registry_find(types, S("float"));
    i32 = fx_reflect_registry_find(types, S("int32_t"));
    fx_reflect_field_desc fields[] = {FX_REFLECT_FIELD(Body, x, f32), FX_REFLECT_FIELD(Body, y, f32), FX_REFLECT_FIELD(Body, health, f32)};
    fx_reflect_record_desc body = FX_REFLECT_RECORD(Body, "Body", fields);
    FX_REQUIRE(fx_reflect_registry_define_record(types, &body, &body_type) == FX_REFLECT_OK);
    OK(fx_scripting_api_create(types, &api));
    OK(fx_scripting_handles_create(api, &handles));

    test_functions();
    test_classes();
    test_components();
    test_events();
    test_host();
    test_describe();
    test_replace();
    test_replace_shapes();

    fx_scripting_host_destroy(host);
    fx_scripting_events_destroy(events);
    fx_scripting_handles_destroy(handles);
    fx_scripting_api_destroy(api);
    fx_reflect_registry_destroy(types);
    return fx_test_result("fluxion-scripting C API");
}
