/* SPDX-License-Identifier: MIT OR Apache-2.0 */
/*
 * The API, raised errors, handles and events here; the host, its modules
 * and their diagnostics in fluxion_scripting_host.inl; the API as JSON in
 * fluxion_scripting_describe.inl.
 */
#include "fluxion_scripting.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fluxion_hash.h"

uint32_t fx_scripting_abi_version(void) { return FX_SCRIPTING_ABI_VERSION; }

/* ------------------------------------------------------------------ helpers */

/* Room for one more of size bytes each; false if there is none. */
static bool grow(void **items, uint32_t *capacity, uint32_t count, size_t size) {
    if (count < *capacity) return true;
    uint32_t next = *capacity ? *capacity * 2 : 8;
    void *p = realloc(*items, (size_t)next * size);
    if (!p) return false;
    *items = p;
    *capacity = next;
    return true;
}

static fx_reflect_str copy_text(const char *s, size_t len) {
    char *p = malloc(len + 1);
    if (!p) return (fx_reflect_str){NULL, 0};
    memcpy(p, s, len);
    p[len] = 0;
    return (fx_reflect_str){p, len};
}

static fx_reflect_str copy_c(const char *s) { return copy_text(s ? s : "", s ? strlen(s) : 0); }
static void free_text(fx_reflect_str s) { free((void *)s.ptr); }
/* Eight bytes of a name from at, whatever is left: fixed-size reads, so no
 * call to memcpy. */
static FX_ALWAYS_INLINE uint64_t word(const char *at, const char *end) {
    uint64_t w;
    uint32_t lo, hi;
    size_t n = (size_t)(end - at);
    if (n >= 8) return memcpy(&w, at, 8), w;
    if (n >= 4) return memcpy(&lo, at, 4), memcpy(&hi, end - 4, 4), (uint64_t)hi << 32 | lo;
    return n ? (uint64_t)(uint8_t)at[0] << 16 | (uint64_t)(uint8_t)at[n >> 1] << 8 | (uint8_t)end[-1] : 0;
}

/* Names are short: eight bytes a step, each mixed in with one multiply. */
static uint64_t hash_of(const char *s, size_t len, uint64_t seed) {
    const char *end = s + len;
    uint64_t h = seed ^ (len * UINT64_C(0x9e3779b97f4a7c15));
    for (; end - s > 8; s += 8) {
        h = (h ^ word(s, end)) * UINT64_C(0xbf58476d1ce4e5b9);
        h ^= h >> 31;
    }
    h = (h ^ word(s, end)) * UINT64_C(0x94d049bb133111eb);
    return h ^ (h >> 29);
}

static bool same_text(fx_reflect_str a, const char *s, size_t len) {
    if (a.len != len) return false;
    const char *p = a.ptr, *end = s + len;
    for (; end - s > 8; s += 8, p += 8)
        if (word(s, end) != word(p, a.ptr + len)) return false;
    return word(s, end) == word(p, a.ptr + len);
}

/* Names to ids: open addressing, the hash kept to skip most compares. */
typedef struct name_entry {
    uint64_t hash;
    fx_reflect_str name;
    uint32_t id;
} name_entry;

typedef struct names {
    name_entry *entries;
    uint32_t mask, count;
} names;

static bool names_put(names *t, fx_reflect_str name, uint64_t hash, uint32_t id) {
    if ((t->count + 1) * 4 > (t->mask + 1) * 3 || !t->entries) {
        uint32_t size = t->entries ? (t->mask + 1) * 2 : 16;
        name_entry *e = calloc(size, sizeof *e);
        if (!e) return false;
        for (uint32_t i = 0; t->entries && i <= t->mask; i++) {
            if (!t->entries[i].name.ptr) continue;
            uint32_t at = (uint32_t)t->entries[i].hash & (size - 1);
            while (e[at].name.ptr) at = (at + 1) & (size - 1);
            e[at] = t->entries[i];
        }
        free(t->entries);
        t->entries = e;
        t->mask = size - 1;
    }
    uint32_t at = (uint32_t)hash & t->mask;
    while (t->entries[at].name.ptr) at = (at + 1) & t->mask;
    t->entries[at] = (name_entry){hash, name, id};
    t->count++;
    return true;
}

/* Every entry of that name and hash, one after another: *at starts at 0. */
static uint32_t names_next(const names *t, const char *s, size_t len, uint64_t hash, uint32_t *at) {
    if (!t->entries) return FX_SCRIPTING_NONE;
    for (uint32_t i = *at ? *at : ((uint32_t)hash & t->mask) + 1;; i++) {
        const name_entry *e = &t->entries[(i - 1) & t->mask];
        if (!e->name.ptr) return FX_SCRIPTING_NONE;
        if (e->hash == hash && same_text(e->name, s, len)) {
            *at = i + 1;
            return e->id;
        }
    }
}

static uint32_t names_find(const names *t, const char *s, size_t len) {
    uint32_t at = 0;
    return names_next(t, s, len, hash_of(s, len, 0), &at);
}

/* ------------------------------------------------------------------ errors */

static _Thread_local bool raised_now;
static _Thread_local struct {
    int32_t code;
    uint32_t line, column;
    size_t file_len, message_len;
    char file[512];
    char message[1024];
} raised;

void fx_scripting_raise_at(int32_t code, const char *file, size_t file_len, uint32_t line, uint32_t column, const char *message, size_t len) {
    raised.code = code;
    raised.line = line;
    raised.column = column;
    raised.file_len = file_len < sizeof raised.file ? file_len : sizeof raised.file;
    raised.message_len = len < sizeof raised.message ? len : sizeof raised.message;
    if (raised.file_len) memcpy(raised.file, file, raised.file_len);
    if (raised.message_len) memcpy(raised.message, message, raised.message_len);
    raised_now = true;
}

void fx_scripting_raise(int32_t code, const char *message, size_t len) { fx_scripting_raise_at(code, NULL, 0, 0, 0, message, len); }
bool fx_scripting_raised(void) { return raised_now; }

bool fx_scripting_take_error(fx_scripting_error *out) {
    if (!raised_now) return false;
    raised_now = false;
    if (out)
        *out = (fx_scripting_error){raised.code, raised.line, raised.column, {raised.file, raised.file_len},
                                    {raised.message, raised.message_len}};
    return true;
}

/* ------------------------------------------------------------------ the API */

typedef struct list {
    void **items;
    uint32_t count, capacity;
} list;

struct fx_scripting_api {
    fx_reflect_registry *types;
    const fx_reflect_type *handle;
    /* Each item its own allocation, so a pointer to one lasts; the parameters' defaults, copied, as long as the API. */
    list functions, classes, components, events, hooks, defaults;
    names function_names, method_names, class_names, component_names, event_names, hook_names;
};

static void *list_add(list *l, size_t size) {
    if (!grow((void **)&l->items, &l->capacity, l->count, sizeof(void *))) return NULL;
    void *item = calloc(1, size);
    if (item) l->items[l->count++] = item;
    return item;
}

#define AT(l, T, id) ((const T *)(l).items[id])

fx_scripting_status fx_scripting_api_create(fx_reflect_registry *types, fx_scripting_api **out) {
    if (!types || !out) return FX_SCRIPTING_INVALID_ARGUMENT;
    fx_scripting_api *api = calloc(1, sizeof *api);
    if (!api) return FX_SCRIPTING_OUT_OF_MEMORY;
    api->types = types;
    api->handle = fx_reflect_registry_find(types, FX_REFLECT_STR("fx_scripting_handle"));
    if (!api->handle && fx_reflect_registry_define_scalar(types, "fx_scripting_handle", FX_REFLECT_INT, 64, false, &api->handle)) {
        free(api);
        return FX_SCRIPTING_OUT_OF_MEMORY;
    }
    *out = api;
    return FX_SCRIPTING_OK;
}

static void free_attributes(const fx_reflect_attribute *a, size_t count) {
    for (size_t i = 0; i < count; i++) free((void *)a[i].value);
    free((void *)a);
}

void fx_scripting_api_destroy(fx_scripting_api *api) {
    if (!api) return;
    for (uint32_t i = 0; i < api->functions.count; i++) {
        fx_scripting_function *f = api->functions.items[i];
        free_text(f->name);
        free_text(f->doc);
        if (f->method.name.ptr != f->name.ptr) free_text(f->method.name);
        free_attributes(f->method.attributes, f->method.attribute_count);
    }
    for (uint32_t i = 0; i < api->classes.count; i++) free_text(AT(api->classes, fx_scripting_class, i)->name), free_text(AT(api->classes, fx_scripting_class, i)->doc);
    for (uint32_t i = 0; i < api->components.count; i++) free_text(AT(api->components, fx_scripting_component, i)->name), free_text(AT(api->components, fx_scripting_component, i)->doc);
    for (uint32_t i = 0; i < api->events.count; i++) free_text(AT(api->events, fx_scripting_event, i)->name), free_text(AT(api->events, fx_scripting_event, i)->doc);
    for (uint32_t i = 0; i < api->hooks.count; i++) free_text(AT(api->hooks, fx_scripting_hook, i)->name), free_text(AT(api->hooks, fx_scripting_hook, i)->doc);
    list *lists[] = {&api->functions, &api->classes, &api->components, &api->events, &api->hooks, &api->defaults};
    for (size_t l = 0; l < sizeof lists / sizeof lists[0]; l++) {
        for (uint32_t i = 0; i < lists[l]->count; i++) free(lists[l]->items[i]);
        free(lists[l]->items);
    }
    names *tables[] = {&api->function_names, &api->method_names, &api->class_names, &api->component_names, &api->event_names, &api->hook_names};
    for (size_t t = 0; t < 6; t++) free(tables[t]->entries);
    free(api);
}

fx_reflect_registry *fx_scripting_api_types(const fx_scripting_api *api) { return api->types; }

static bool taken(const names *t, const char *name) { return names_find(t, name, strlen(name)) != FX_SCRIPTING_NONE; }

static fx_scripting_status copy_attributes(const fx_reflect_attribute *from, size_t count, const fx_reflect_attribute **out) {
    *out = NULL;
    if (!count) return FX_SCRIPTING_OK;
    fx_reflect_attribute *a = calloc(count, sizeof *a);
    if (!a) return FX_SCRIPTING_OUT_OF_MEMORY;
    for (size_t i = 0; i < count; i++) {
        size_t size = fx_reflect_type_size(from[i].type);
        void *v = malloc(size ? size : 1);
        if (!v) {
            free_attributes(a, i);
            return FX_SCRIPTING_OUT_OF_MEMORY;
        }
        memcpy(v, from[i].value, size);
        a[i] = (fx_reflect_attribute){from[i].type, v};
    }
    *out = a;
    return FX_SCRIPTING_OK;
}

/* A function's FUNCTION type, a method's taking the handle first. Each default given is copied, to last as the API. */
static fx_scripting_status function_type(fx_scripting_api *api, const fx_scripting_function_desc *d, size_t self, const fx_reflect_type **type) {
    const fx_reflect_type *params[64];
    const char *param_names[64];
    const void *defaults[64];
    char unnamed[64][8];
    size_t n = d->param_count + self;
    if (n > 64) return FX_SCRIPTING_INVALID_ARGUMENT;
    if (self) params[0] = api->handle, param_names[0] = "self", defaults[0] = NULL;
    for (size_t i = 0; i < d->param_count; i++) {
        if (!d->params[i]) return FX_SCRIPTING_INVALID_ARGUMENT;
        params[self + i] = d->params[i];
        /* Unnamed: "arg0", counted from the first after self. */
        param_names[self + i] = d->param_names && d->param_names[i] ? d->param_names[i] : (snprintf(unnamed[i], sizeof unnamed[i], "arg%zu", i), unnamed[i]);
        defaults[self + i] = NULL;
        if (d->param_defaults && d->param_defaults[i]) {
            size_t size = fx_reflect_type_size(d->params[i]);
            void *copy = list_add(&api->defaults, size ? size : 1);
            if (!copy) return FX_SCRIPTING_OUT_OF_MEMORY;
            memcpy(copy, d->param_defaults[i], size);
            defaults[self + i] = copy;
        }
    }
    return fx_reflect_registry_function_of(api->types, params, param_names, defaults, n, d->result, type) ? FX_SCRIPTING_OUT_OF_MEMORY : FX_SCRIPTING_OK;
}

/* A function, or a method of owner. */
static fx_scripting_status add_function(fx_scripting_api *api, const fx_scripting_function_desc *d, uint32_t owner, fx_reflect_str full,
                                        uint32_t *id) {
    size_t self = owner != FX_SCRIPTING_NONE;
    const fx_reflect_type *type;
    fx_scripting_status made = function_type(api, d, self, &type);
    if (made) return made;
    fx_scripting_function *f = list_add(&api->functions, sizeof *f);
    if (!f) return FX_SCRIPTING_OUT_OF_MEMORY;
    uint32_t at = api->functions.count - 1;
    f->name = full;
    f->doc = copy_c(d->doc);
    f->owner = owner;
    f->flags = d->flags;
    f->method = (fx_reflect_method){self ? copy_c(d->name) : full, type, d->invoke, d->context, 0, NULL, d->attribute_count};
    if (copy_attributes(d->attributes, d->attribute_count, &f->method.attributes)) return FX_SCRIPTING_OUT_OF_MEMORY;
    if (!names_put(&api->function_names, full, hash_of(full.ptr, full.len, 0), at)) return FX_SCRIPTING_OUT_OF_MEMORY;
    if (self && !names_put(&api->method_names, f->method.name, hash_of(f->method.name.ptr, f->method.name.len, owner + 1), at))
        return FX_SCRIPTING_OUT_OF_MEMORY;
    if (id) *id = at;
    return FX_SCRIPTING_OK;
}

fx_scripting_status fx_scripting_api_add_function(fx_scripting_api *api, const fx_scripting_function_desc *d, uint32_t *id) {
    if (!d || !d->name || !*d->name || !d->invoke) return FX_SCRIPTING_INVALID_ARGUMENT;
    if (taken(&api->function_names, d->name)) return FX_SCRIPTING_NAME_TAKEN;
    fx_reflect_str full = copy_c(d->name);
    if (!full.ptr) return FX_SCRIPTING_OUT_OF_MEMORY;
    fx_scripting_status s = add_function(api, d, FX_SCRIPTING_NONE, full, id);
    if (s && (!api->functions.count || AT(api->functions, fx_scripting_function, api->functions.count - 1)->name.ptr != full.ptr)) free_text(full);
    return s;
}

fx_scripting_status fx_scripting_api_replace_function(fx_scripting_api *api, const fx_scripting_function_desc *d, uint32_t *id) {
    if (!api || !d || !d->name || !*d->name || !d->invoke) return FX_SCRIPTING_INVALID_ARGUMENT;
    uint32_t at = names_find(&api->function_names, d->name, strlen(d->name));
    if (at == FX_SCRIPTING_NONE) return FX_SCRIPTING_NOT_FOUND;
    fx_scripting_function *f = api->functions.items[at];
    const fx_reflect_type *type;
    fx_scripting_status made = function_type(api, d, f->owner != FX_SCRIPTING_NONE, &type);
    if (made) return made;
    const fx_reflect_attribute *attributes;
    if (copy_attributes(d->attributes, d->attribute_count, &attributes)) return FX_SCRIPTING_OUT_OF_MEMORY;
    fx_reflect_str doc = copy_c(d->doc);
    if (d->doc && !doc.ptr) {
        free_attributes(attributes, d->attribute_count);
        return FX_SCRIPTING_OUT_OF_MEMORY;
    }
    free_text(f->doc);
    free_attributes(f->method.attributes, f->method.attribute_count);
    f->doc = doc;
    f->flags = d->flags;
    f->method.type = type;
    f->method.invoke = d->invoke;
    f->method.context = d->context;
    f->method.attributes = attributes;
    f->method.attribute_count = d->attribute_count;
    if (id) *id = at;
    return FX_SCRIPTING_OK;
}

/* "Class.method", allocated. */
static fx_reflect_str method_name(fx_reflect_str owner, const char *name) {
    size_t len = strlen(name);
    char *full = malloc(owner.len + 1 + len + 1);
    if (!full) return (fx_reflect_str){NULL, 0};
    memcpy(full, owner.ptr, owner.len);
    full[owner.len] = '.';
    memcpy(full + owner.len + 1, name, len + 1);
    return (fx_reflect_str){full, owner.len + 1 + len};
}

fx_scripting_status fx_scripting_api_add_class(fx_scripting_api *api, const fx_scripting_class_desc *d, uint32_t *id) {
    if (!d || !d->name || !*d->name || !d->type || (d->method_count && !d->methods)) return FX_SCRIPTING_INVALID_ARGUMENT;
    if (d->base != FX_SCRIPTING_NONE && d->base >= api->classes.count) return FX_SCRIPTING_NOT_FOUND;
    if (taken(&api->class_names, d->name)) return FX_SCRIPTING_NAME_TAKEN;
    for (size_t i = 0; i < d->method_count; i++) {
        if (!d->methods[i].name || !*d->methods[i].name || !d->methods[i].invoke) return FX_SCRIPTING_INVALID_ARGUMENT;
        for (size_t j = 0; j < i; j++)
            if (!strcmp(d->methods[i].name, d->methods[j].name)) return FX_SCRIPTING_NAME_TAKEN;
    }
    fx_scripting_class *c = list_add(&api->classes, sizeof *c);
    if (!c) return FX_SCRIPTING_OUT_OF_MEMORY;
    uint32_t at = api->classes.count - 1;
    *c = (fx_scripting_class){copy_c(d->name), copy_c(d->doc), d->type, d->base, api->functions.count, (uint32_t)d->method_count};
    if (!c->name.ptr || !names_put(&api->class_names, c->name, hash_of(c->name.ptr, c->name.len, 0), at)) return FX_SCRIPTING_OUT_OF_MEMORY;
    for (size_t i = 0; i < d->method_count; i++) {
        fx_reflect_str full = method_name(c->name, d->methods[i].name);
        if (!full.ptr) return FX_SCRIPTING_OUT_OF_MEMORY;
        fx_scripting_status s = add_function(api, &d->methods[i], at, full, NULL);
        if (s) return s;
    }
    if (id) *id = at;
    return FX_SCRIPTING_OK;
}

fx_scripting_status fx_scripting_api_add_method(fx_scripting_api *api, uint32_t class_id, const fx_scripting_function_desc *d, uint32_t *id) {
    if (!api || !d || !d->name || !*d->name || !d->invoke) return FX_SCRIPTING_INVALID_ARGUMENT;
    if (class_id >= api->classes.count) return FX_SCRIPTING_NOT_FOUND;
    fx_reflect_str full = method_name(AT(api->classes, fx_scripting_class, class_id)->name, d->name);
    if (!full.ptr) return FX_SCRIPTING_OUT_OF_MEMORY;
    fx_scripting_status s = names_find(&api->function_names, full.ptr, full.len) != FX_SCRIPTING_NONE ? FX_SCRIPTING_NAME_TAKEN
                                                                                                       : add_function(api, d, class_id, full, id);
    if (s && (!api->functions.count || AT(api->functions, fx_scripting_function, api->functions.count - 1)->name.ptr != full.ptr)) free_text(full);
    return s;
}

/* The item of that name in l through t, or NULL. */
static void *named(const list *l, const names *t, const char *name) {
    uint32_t at = name ? names_find(t, name, strlen(name)) : FX_SCRIPTING_NONE;
    return at == FX_SCRIPTING_NONE ? NULL : l->items[at];
}

/* doc copied in place of *into: false when out of memory. */
static bool replace_doc(fx_reflect_str *into, const char *doc) {
    fx_reflect_str copy = copy_c(doc);
    if (!copy.ptr) return false;
    free_text(*into);
    *into = copy;
    return true;
}

fx_scripting_status fx_scripting_api_replace_class(fx_scripting_api *api, const fx_scripting_class_desc *d, uint32_t *id) {
    if (!api || !d || !d->name || !d->type) return FX_SCRIPTING_INVALID_ARGUMENT;
    fx_scripting_class *c = named(&api->classes, &api->class_names, d->name);
    if (!c) return FX_SCRIPTING_NOT_FOUND;
    uint32_t at = names_find(&api->class_names, d->name, strlen(d->name));
    /* A base added before it, as when it was added: no class extends itself. */
    if (d->base != FX_SCRIPTING_NONE && d->base >= at) return FX_SCRIPTING_NOT_FOUND;
    if (!replace_doc(&c->doc, d->doc)) return FX_SCRIPTING_OUT_OF_MEMORY;
    c->type = d->type;
    c->base = d->base;
    if (id) *id = at;
    return FX_SCRIPTING_OK;
}

fx_scripting_status fx_scripting_api_replace_component(fx_scripting_api *api, const fx_scripting_component_desc *d, uint32_t *id) {
    if (!api || !d || !d->name || !d->type || !d->ops || !d->ops->get) return FX_SCRIPTING_INVALID_ARGUMENT;
    fx_scripting_component *c = named(&api->components, &api->component_names, d->name);
    if (!c) return FX_SCRIPTING_NOT_FOUND;
    if (!replace_doc(&c->doc, d->doc)) return FX_SCRIPTING_OUT_OF_MEMORY;
    c->type = d->type;
    c->ops = *d->ops;
    c->context = d->context;
    if (id) *id = names_find(&api->component_names, d->name, strlen(d->name));
    return FX_SCRIPTING_OK;
}

fx_scripting_status fx_scripting_api_replace_event(fx_scripting_api *api, const fx_scripting_event_desc *d, uint32_t *id) {
    if (!api || !d || !d->name) return FX_SCRIPTING_INVALID_ARGUMENT;
    fx_scripting_event *e = named(&api->events, &api->event_names, d->name);
    if (!e) return FX_SCRIPTING_NOT_FOUND;
    if (!replace_doc(&e->doc, d->doc)) return FX_SCRIPTING_OUT_OF_MEMORY;
    e->payload = d->payload;
    if (id) *id = names_find(&api->event_names, d->name, strlen(d->name));
    return FX_SCRIPTING_OK;
}

fx_scripting_status fx_scripting_api_replace_hook(fx_scripting_api *api, const fx_scripting_hook_desc *d, uint32_t *id) {
    if (!api || !d || !d->name || (d->param_count && !d->params)) return FX_SCRIPTING_INVALID_ARGUMENT;
    fx_scripting_hook *h = named(&api->hooks, &api->hook_names, d->name);
    if (!h) return FX_SCRIPTING_NOT_FOUND;
    for (size_t i = 0; i < d->param_count; i++)
        if (!d->params[i]) return FX_SCRIPTING_INVALID_ARGUMENT;
    const fx_reflect_type *type;
    if (fx_reflect_registry_function_of(api->types, d->params, d->param_names, NULL, d->param_count, d->result, &type) ||
        !replace_doc(&h->doc, d->doc))
        return FX_SCRIPTING_OUT_OF_MEMORY;
    h->type = type;
    if (id) *id = names_find(&api->hook_names, d->name, strlen(d->name));
    return FX_SCRIPTING_OK;
}

fx_scripting_status fx_scripting_api_add_component(fx_scripting_api *api, const fx_scripting_component_desc *d, uint32_t *id) {
    if (!d || !d->name || !*d->name || !d->type || !d->ops || !d->ops->get) return FX_SCRIPTING_INVALID_ARGUMENT;
    if (taken(&api->component_names, d->name)) return FX_SCRIPTING_NAME_TAKEN;
    fx_scripting_component *c = list_add(&api->components, sizeof *c);
    if (!c) return FX_SCRIPTING_OUT_OF_MEMORY;
    *c = (fx_scripting_component){copy_c(d->name), copy_c(d->doc), d->type, *d->ops, d->context};
    if (!names_put(&api->component_names, c->name, hash_of(c->name.ptr, c->name.len, 0), api->components.count - 1))
        return FX_SCRIPTING_OUT_OF_MEMORY;
    if (id) *id = api->components.count - 1;
    return FX_SCRIPTING_OK;
}

fx_scripting_status fx_scripting_api_add_event(fx_scripting_api *api, const fx_scripting_event_desc *d, uint32_t *id) {
    if (!d || !d->name || !*d->name) return FX_SCRIPTING_INVALID_ARGUMENT;
    if (taken(&api->event_names, d->name)) return FX_SCRIPTING_NAME_TAKEN;
    fx_scripting_event *e = list_add(&api->events, sizeof *e);
    if (!e) return FX_SCRIPTING_OUT_OF_MEMORY;
    *e = (fx_scripting_event){copy_c(d->name), copy_c(d->doc), d->payload};
    if (!names_put(&api->event_names, e->name, hash_of(e->name.ptr, e->name.len, 0), api->events.count - 1)) return FX_SCRIPTING_OUT_OF_MEMORY;
    if (id) *id = api->events.count - 1;
    return FX_SCRIPTING_OK;
}

fx_scripting_status fx_scripting_api_add_hook(fx_scripting_api *api, const fx_scripting_hook_desc *d, uint32_t *id) {
    if (!d || !d->name || !*d->name || (d->param_count && !d->params)) return FX_SCRIPTING_INVALID_ARGUMENT;
    if (taken(&api->hook_names, d->name)) return FX_SCRIPTING_NAME_TAKEN;
    for (size_t i = 0; i < d->param_count; i++)
        if (!d->params[i]) return FX_SCRIPTING_INVALID_ARGUMENT;
    const fx_reflect_type *type;
    if (fx_reflect_registry_function_of(api->types, d->params, d->param_names, NULL, d->param_count, d->result, &type))
        return FX_SCRIPTING_OUT_OF_MEMORY;
    fx_scripting_hook *h = list_add(&api->hooks, sizeof *h);
    if (!h) return FX_SCRIPTING_OUT_OF_MEMORY;
    *h = (fx_scripting_hook){copy_c(d->name), copy_c(d->doc), type};
    if (!names_put(&api->hook_names, h->name, hash_of(h->name.ptr, h->name.len, 0), api->hooks.count - 1)) return FX_SCRIPTING_OUT_OF_MEMORY;
    if (id) *id = api->hooks.count - 1;
    return FX_SCRIPTING_OK;
}

uint32_t fx_scripting_api_function(const fx_scripting_api *api, const char *name, size_t len) { return names_find(&api->function_names, name, len); }
uint32_t fx_scripting_api_class(const fx_scripting_api *api, const char *name, size_t len) { return names_find(&api->class_names, name, len); }
uint32_t fx_scripting_api_component(const fx_scripting_api *api, const char *name, size_t len) { return names_find(&api->component_names, name, len); }
uint32_t fx_scripting_api_event(const fx_scripting_api *api, const char *name, size_t len) { return names_find(&api->event_names, name, len); }
uint32_t fx_scripting_api_hook(const fx_scripting_api *api, const char *name, size_t len) { return names_find(&api->hook_names, name, len); }

uint32_t fx_scripting_api_method(const fx_scripting_api *api, uint32_t class_id, const char *name, size_t len) {
    for (uint32_t c = class_id; c < api->classes.count; c = AT(api->classes, fx_scripting_class, c)->base) {
        uint32_t at = 0, id;
        while ((id = names_next(&api->method_names, name, len, hash_of(name, len, c + 1), &at)) != FX_SCRIPTING_NONE)
            if (AT(api->functions, fx_scripting_function, id)->owner == c) return id;
    }
    return FX_SCRIPTING_NONE;
}

#define BY_ID(kind, field, T)                                                                         \
    uint32_t fx_scripting_api_##kind##_count(const fx_scripting_api *api) { return api->field.count; } \
    const T *fx_scripting_api_##kind##_at(const fx_scripting_api *api, uint32_t id) {                 \
        return id < api->field.count ? AT(api->field, T, id) : NULL;                                  \
    }
BY_ID(function, functions, fx_scripting_function)
BY_ID(class, classes, fx_scripting_class)
BY_ID(component, components, fx_scripting_component)
BY_ID(event, events, fx_scripting_event)
BY_ID(hook, hooks, fx_scripting_hook)

bool fx_scripting_api_class_is(const fx_scripting_api *api, uint32_t class_id, uint32_t base) {
    for (uint32_t c = class_id; c < api->classes.count; c = AT(api->classes, fx_scripting_class, c)->base)
        if (c == base) return true;
    return false;
}

fx_scripting_status fx_scripting_call(const fx_scripting_api *api, uint32_t function, void *const *args, void *result) {
    if (FX_UNLIKELY(function >= api->functions.count)) return FX_SCRIPTING_NOT_FOUND;
    const fx_scripting_function *f = api->functions.items[function];
    f->method.invoke(f->method.context, args, result);
    return FX_UNLIKELY(raised_now) ? FX_SCRIPTING_RAISED : FX_SCRIPTING_OK;
}

static const char *const reflect_errors[] = {
    "", "an argument of the wrong type", "no such field", "no such member", "no such method", "no such key",
    "an index out of bounds", "read-only", "null", "a number out of range", "an inactive arm", "not callable",
    "the wrong number of arguments", "an argument that does not convert", "a syntax error", "out of memory",
    "unsupported", "a name taken", "an invalid layout", "an unknown type", "an invalid argument",
};

fx_scripting_status fx_scripting_call_values(const fx_scripting_api *api, uint32_t function, const fx_reflect_value *args, size_t count,
                                             const fx_reflect_value *result) {
    if (function >= api->functions.count) return FX_SCRIPTING_NOT_FOUND;
    const fx_scripting_function *f = api->functions.items[function];
    fx_reflect_status s = fx_reflect_method_call(&f->method, NULL, args, count, result);
    if (s) {
        const char *why = (size_t)s < sizeof reflect_errors / sizeof *reflect_errors ? reflect_errors[s] : "a reflection error";
        fx_scripting_raise((int32_t)s, why, strlen(why));
    }
    return raised_now ? FX_SCRIPTING_RAISED : FX_SCRIPTING_OK;
}

/* ------------------------------------------------------------------ handles */

fx_scripting_status fx_scripting_handles_create(const fx_scripting_api *api, fx_scripting_handles **out) {
    if (!out) return FX_SCRIPTING_INVALID_ARGUMENT;
    *out = calloc(1, sizeof **out);
    if (!*out) return FX_SCRIPTING_OUT_OF_MEMORY;
    (*out)->api = api;
    (*out)->free_head = FX_SCRIPTING_NONE;
    return FX_SCRIPTING_OK;
}

void fx_scripting_handles_destroy(fx_scripting_handles *h) {
    if (!h) return;
    free(h->slots);
    free(h);
}

fx_scripting_status fx_scripting_handle_create(fx_scripting_handles *h, uint32_t class_id, void *object, fx_scripting_handle *out) {
    if (class_id == FX_SCRIPTING_NONE || !out) return FX_SCRIPTING_INVALID_ARGUMENT;
    uint32_t index = h->free_head;
    if (index != FX_SCRIPTING_NONE) {
        h->free_head = (uint32_t)(uintptr_t)h->slots[index].object;
    } else {
        if (h->count == FX_SCRIPTING_NONE || !grow((void **)&h->slots, &h->capacity, h->count, sizeof *h->slots)) return FX_SCRIPTING_OUT_OF_MEMORY;
        index = h->count++;
        h->slots[index].generation = 1;
    }
    fx_scripting_slot *s = &h->slots[index];
    s->object = object;
    s->class_id = class_id;
    h->live++;
    *out = (uint64_t)s->generation << 32 | index;
    return FX_SCRIPTING_OK;
}

static fx_scripting_slot *live_slot(const fx_scripting_handles *h, fx_scripting_handle handle) {
    uint32_t index = (uint32_t)handle;
    if (index >= h->count) return NULL;
    fx_scripting_slot *s = &h->slots[index];
    return s->generation == (uint32_t)(handle >> 32) && s->class_id != FX_SCRIPTING_NONE ? s : NULL;
}

bool fx_scripting_handle_destroy(fx_scripting_handles *h, fx_scripting_handle handle) {
    fx_scripting_slot *s = live_slot(h, handle);
    if (!s) return false;
    s->class_id = FX_SCRIPTING_NONE;
    h->live--;
    /* A slot whose generation has come round again is not used again. */
    if (++s->generation == 0) return true;
    s->object = (void *)(uintptr_t)h->free_head;
    h->free_head = (uint32_t)handle;
    return true;
}

bool fx_scripting_handle_move(fx_scripting_handles *h, fx_scripting_handle handle, void *object) {
    fx_scripting_slot *s = live_slot(h, handle);
    if (s) s->object = object;
    return s != NULL;
}

void *fx_scripting_handle_get_slow(const fx_scripting_handles *h, fx_scripting_handle handle, uint32_t class_id) {
    const fx_scripting_slot *s = live_slot(h, handle);
    return s && h->api && fx_scripting_api_class_is(h->api, s->class_id, class_id) ? s->object : NULL;
}

/* ------------------------------------------------------------------ events */

typedef struct listener {
    _Atomic(fx_scripting_event_fn) fn;
    void *context;
    uint64_t owner;
    /* Its subscription has the lower half: the whole of it never comes again. */
    uint64_t serial;
} listener;

typedef struct channel {
    /* In the order they subscribed, which is that of their serials. One that
     * was dropped leaves a gap until the gaps are closed. */
    listener *items;
    uint32_t count, capacity, gaps;
    /* So many gaps that the next emit closes them. */
    _Atomic bool gappy;
} channel;

/* So many listeners for each gap that may stay: an emit goes through it without
 * anybody noticing. */
#define PLACES_FOR_A_GAP 256

/* A posted event: its id, its payload's size, then the payload, 16-aligned. */
typedef struct queue {
    unsigned char *bytes;
    size_t len, capacity;
} queue;

struct fx_scripting_events {
    const fx_scripting_api *api;
    channel *channels;
    uint32_t channel_count;
    /* The last number given: to a listener, or to a move. */
    _Atomic uint64_t serial;
    /* When listeners last came to lie elsewhere: an emit that began before
     * that finds its place again. */
    _Atomic uint64_t moved;
    /* One of the threads that emit at once closes the gaps. */
    atomic_flag closing;
    queue posted, flushing;
    bool in_flush;
};

fx_scripting_status fx_scripting_events_create(const fx_scripting_api *api, fx_scripting_events **out) {
    if (!api || !out) return FX_SCRIPTING_INVALID_ARGUMENT;
    *out = calloc(1, sizeof **out);
    if (!*out) return FX_SCRIPTING_OUT_OF_MEMORY;
    (*out)->api = api;
    return FX_SCRIPTING_OK;
}

void fx_scripting_events_destroy(fx_scripting_events *e) {
    if (!e) return;
    for (uint32_t i = 0; i < e->channel_count; i++) free(e->channels[i].items);
    free(e->channels);
    free(e->posted.bytes);
    free(e->flushing.bytes);
    free(e);
}

/* One thread at a time counts on, others may read meanwhile. */
static uint64_t next_serial(fx_scripting_events *e) {
    const uint64_t next = atomic_load_explicit(&e->serial, memory_order_relaxed) + 1;
    atomic_store_explicit(&e->serial, next, memory_order_relaxed);
    return next;
}

static void note_move(fx_scripting_events *e) { atomic_store_explicit(&e->moved, next_serial(e), memory_order_relaxed); }

fx_scripting_status fx_scripting_subscribe(fx_scripting_events *e, uint32_t event, fx_scripting_event_fn fn, void *context, uint64_t owner,
                                           fx_scripting_subscription *out) {
    if (!fn || event >= e->api->events.count) return FX_SCRIPTING_INVALID_ARGUMENT;
    if (event >= e->channel_count) {
        uint32_t n = e->api->events.count;
        channel *c = realloc(e->channels, n * sizeof *c);
        if (!c) return FX_SCRIPTING_OUT_OF_MEMORY;
        memset(c + e->channel_count, 0, (n - e->channel_count) * sizeof *c);
        e->channels = c;
        e->channel_count = n;
    }
    channel *c = &e->channels[event];
    if (c->count == c->capacity) note_move(e);
    if (!grow((void **)&c->items, &c->capacity, c->count, sizeof *c->items)) return FX_SCRIPTING_OUT_OF_MEMORY;
    uint64_t serial = next_serial(e);
    if ((uint32_t)serial == 0) serial = next_serial(e);
    c->items[c->count++] = (listener){fn, context, owner, serial};
    if (out) *out = (uint64_t)(event + 1) << 32 | (uint32_t)serial;
    return FX_SCRIPTING_OK;
}

/* In the place of a listener that was dropped, so that an emit need not ask. */
static void gap(void *context, uint32_t event, const void *payload) { (void)context, (void)event, (void)payload; }

static void close_gaps(fx_scripting_events *e, channel *c) {
    uint32_t kept = 0;
    while (kept < c->count && c->items[kept].fn != gap) kept++;
    for (uint32_t i = kept; i < c->count; i++)
        if (c->items[i].fn != gap) c->items[kept++] = c->items[i];
    c->count = kept;
    c->gaps = 0;
    note_move(e);
    /* Last: whoever sees this sees the listeners closed up. */
    atomic_store_explicit(&c->gappy, false, memory_order_release);
}

/* n more of them are gone. The next emit closes the gaps if there are many,
 * or this once they are the most: little work for each, however many
 * listeners there are. */
static void leave_gaps(fx_scripting_events *e, channel *c, uint32_t n) {
    c->gaps += n;
    if (c->gaps > c->count / 2) close_gaps(e, c);
    else if (c->gaps > c->count / PLACES_FOR_A_GAP) atomic_store_explicit(&c->gappy, true, memory_order_relaxed);
}

/* The place of the first that subscribed after serial. */
static uint32_t place_after(const channel *c, uint64_t serial) {
    if (!c->count || serial < c->items[0].serial) return 0;
    const uint64_t before = serial - c->items[0].serial, last = c->items[c->count - 1].serial;
    if (serial >= last) return c->count;
    /* No two have the same serial: there are no more listeners between two of
     * them than numbers. Where none has gone the place is known at once. */
    uint32_t from = last - serial < c->count ? c->count - (uint32_t)(last - serial) : 0;
    uint32_t to = before < c->count ? (uint32_t)before + 1 : c->count;
    while (from < to) {
        const uint32_t middle = from + (to - from) / 2;
        if (c->items[middle].serial <= serial) from = middle + 1;
        else to = middle;
    }
    return from;
}

bool fx_scripting_unsubscribe(fx_scripting_events *e, fx_scripting_subscription sub) {
    uint32_t event = (uint32_t)(sub >> 32) - 1, low = (uint32_t)sub;
    if (event >= e->channel_count) return false;
    channel *c = &e->channels[event];
    /* The newest whose serial ends so: after more than four thousand million
     * of them there may be an older one too. */
    for (uint64_t high = (e->serial >> 32) + 1; high-- > 0;) {
        const uint64_t serial = high << 32 | low;
        const uint32_t i = place_after(c, serial - 1);
        if (i == c->count || c->items[i].serial != serial || c->items[i].fn == gap) continue;
        if (c->count <= PLACES_FOR_A_GAP) {
            /* So few are closed up at once. */
            memmove(&c->items[i], &c->items[i + 1], (c->count - i - 1) * sizeof *c->items);
            c->count--;
            note_move(e);
        } else {
            atomic_store_explicit(&c->items[i].fn, gap, memory_order_relaxed);
            leave_gaps(e, c, 1);
        }
        return true;
    }
    return false;
}

size_t fx_scripting_unsubscribe_owner(fx_scripting_events *e, uint64_t owner) {
    size_t n = 0;
    for (uint32_t ch = 0; ch < e->channel_count; ch++) {
        channel *c = &e->channels[ch];
        uint32_t gone = 0;
        for (uint32_t i = 0; i < c->count; i++) {
            if (c->items[i].owner == owner && c->items[i].fn != gap) {
                atomic_store_explicit(&c->items[i].fn, gap, memory_order_relaxed);
                gone++;
            }
        }
        if (gone) leave_gaps(e, c, gone);
        n += gone;
    }
    return n;
}

/* An emit writes nothing down, for other threads may emit the same. */

static bool moved_since(const fx_scripting_events *e, uint64_t serial) {
    return FX_UNLIKELY(atomic_load_explicit(&e->moved, memory_order_relaxed) > serial);
}

/* On behind the listener with this serial, up to the newest there was when the
 * emit began, wherever they lie by now. */
static FX_NOINLINE void emit_to_rest(fx_scripting_events *e, uint32_t event, const void *payload, uint64_t serial, uint64_t newest) {
    uint64_t now;
    do {
        now = e->serial;
        const channel *c = &e->channels[event];
        const listener *l = c->items + place_after(c, serial), *end = c->items + place_after(c, newest);
        for (; l < end && !moved_since(e, now); l++) {
            serial = l->serial;
            l->fn(l->context, event, payload);
        }
    } while (moved_since(e, now));
}

/* Written as it was timed to be quickest: what is left is counted down, and fn
 * read as an atomic, which the compiler calls through a register. */
static FX_NOINLINE void emit_to_many(fx_scripting_events *e, uint32_t event, const void *payload, const channel *c) {
    const uint64_t newest = atomic_load_explicit(&e->serial, memory_order_relaxed);
    const listener *l = c->items;
    for (uint32_t left = c->count; left; left--, l++) {
        const uint64_t serial = l->serial;
        atomic_load_explicit(&l->fn, memory_order_relaxed)(l->context, event, payload);
        if (moved_since(e, newest)) {
            emit_to_rest(e, event, payload, serial, newest);
            return;
        }
    }
}

/* The gaps closed first, so that no emit goes through them again and again. */
static FX_NOINLINE void emit_over_gaps(fx_scripting_events *e, uint32_t event, const void *payload) {
    channel *c = &e->channels[event];
    while (atomic_flag_test_and_set_explicit(&e->closing, memory_order_acquire)) {}
    if (c->gappy) close_gaps(e, c);
    atomic_flag_clear_explicit(&e->closing, memory_order_release);
    emit_to_many(e, event, payload, c);
}

void fx_scripting_emit(fx_scripting_events *e, uint32_t event, const void *payload) {
    if (event >= e->channel_count) return;
    const channel *c = &e->channels[event];
    if (FX_UNLIKELY(atomic_load_explicit(&c->gappy, memory_order_acquire))) emit_over_gaps(e, event, payload);
    else if (FX_LIKELY(c->count > 1)) emit_to_many(e, event, payload, c);
    /* Behind the only one there is no place to find again. */
    else if (c->count) c->items->fn(c->items->context, event, payload);
}

static size_t payload_size(const fx_scripting_events *e, uint32_t event) {
    const fx_reflect_type *t = AT(e->api->events, fx_scripting_event, event)->payload;
    return t ? fx_reflect_type_size(t) : 0;
}

fx_scripting_status fx_scripting_post(fx_scripting_events *e, uint32_t event, const void *payload) {
    if (event >= e->api->events.count) return FX_SCRIPTING_INVALID_ARGUMENT;
    size_t size = payload_size(e, event), need = 16 + ((size + 15) & ~(size_t)15);
    queue *q = &e->posted;
    if (q->len + need > q->capacity) {
        size_t cap = q->capacity ? q->capacity : 1024;
        while (cap < q->len + need) cap *= 2;
        unsigned char *b = realloc(q->bytes, cap);
        if (!b) return FX_SCRIPTING_OUT_OF_MEMORY;
        q->bytes = b;
        q->capacity = cap;
    }
    uint32_t head[2] = {event, (uint32_t)size};
    memcpy(q->bytes + q->len, head, sizeof head);
    if (size) memcpy(q->bytes + q->len + 16, payload, size);
    q->len += need;
    return FX_SCRIPTING_OK;
}

size_t fx_scripting_flush(fx_scripting_events *e) {
    if (e->in_flush || !e->posted.len) return 0;
    queue taken = e->posted;
    e->posted = e->flushing;
    e->posted.len = 0;
    e->in_flush = true;
    size_t n = 0;
    for (size_t at = 0; at < taken.len; n++) {
        uint32_t head[2];
        memcpy(head, taken.bytes + at, sizeof head);
        fx_scripting_emit(e, head[0], head[1] ? taken.bytes + at + 16 : NULL);
        at += 16 + ((head[1] + 15u) & ~15u);
    }
    e->in_flush = false;
    e->flushing = taken;
    e->flushing.len = 0;
    return n;
}

size_t fx_scripting_listener_count(const fx_scripting_events *e, uint32_t event) {
    if (event >= e->channel_count) return 0;
    return e->channels[event].count - e->channels[event].gaps;
}

#include "fluxion_scripting_describe.inl"
#include "fluxion_scripting_host.inl"
