/* SPDX-License-Identifier: MIT OR Apache-2.0 */
/*
 * Fluxion Scripting: what an engine gives its scripts, said once, for every
 * language that runs them.
 *
 *   fx_scripting_api      the functions, classes, components, events and
 *                         hooks the engine gives, over a reflection registry
 *   fx_scripting_handles  engine objects as a script holds them: a handle
 *                         that goes stale when the object goes
 *   fx_scripting_events   who listens to what, called now or queued
 *   fx_scripting_host     the runtimes (C#, a graph VM...), the modules they
 *                         load, hot reload, and what went wrong where
 *
 * One calling convention crosses every border: reflection's
 * `void call(void *context, void *const *args, void *result)`, args[i]
 * pointing at the i-th argument. A call that fails says so with
 * fx_scripting_raise and returns; whoever called it takes the error with
 * fx_scripting_take_error. Nothing about a language is built in: a C#
 * layer, a graph VM or a tool reads the same description, and
 * fx_scripting_api_describe writes it as JSON for binding generators.
 *
 * Building the API, loading and reloading modules, creating and destroying
 * handles, subscribing and unsubscribing happen on one thread; calls, emits
 * and handle lookups may run on any while none of those does. A listener may
 * subscribe and unsubscribe too, while no other thread emits.
 */
#ifndef FLUXION_SCRIPTING_H
#define FLUXION_SCRIPTING_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "fluxion_basics.h"
#include "fluxion_reflect.h"

#if !defined(FX_SCRIPTING_SHARED)
# define FX_SCRIPTING_API
#elif defined(FX_SCRIPTING_BUILD)
# define FX_SCRIPTING_API FX_EXPORT
#else
# define FX_SCRIPTING_API FX_IMPORT
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* Changes whenever a declaration below does. */
#define FX_SCRIPTING_ABI_VERSION 1
FX_SCRIPTING_API uint32_t fx_scripting_abi_version(void);

/* No function, class, component, event, hook or runtime. */
#define FX_SCRIPTING_NONE UINT32_MAX

typedef enum fx_scripting_status {
    FX_SCRIPTING_OK = 0,
    FX_SCRIPTING_OUT_OF_MEMORY = 1,
    FX_SCRIPTING_NAME_TAKEN = 2,
    /* No such name, id or module. */
    FX_SCRIPTING_NOT_FOUND = 3,
    FX_SCRIPTING_INVALID_ARGUMENT = 4,
    FX_SCRIPTING_ARGUMENT_COUNT = 5,
    /* A handle whose object is gone, or one of another class. */
    FX_SCRIPTING_STALE_HANDLE = 6,
    /* No runtime runs files that end so. */
    FX_SCRIPTING_NO_RUNTIME = 7,
    /* The runtime could not load the source: the module's diagnostics say why. */
    FX_SCRIPTING_LOAD_FAILED = 8,
    /* The call raised an error: fx_scripting_take_error has it. */
    FX_SCRIPTING_RAISED = 9,
    /* A module that has no code: its first load failed. */
    FX_SCRIPTING_NO_CODE = 10,
} fx_scripting_status;

typedef struct fx_scripting_api fx_scripting_api;
typedef struct fx_scripting_events fx_scripting_events;
typedef struct fx_scripting_host fx_scripting_host;

/* ------------------------------------------------------------------ errors */

typedef struct fx_scripting_error {
    /* The raiser's: a reflection status, a runtime's own code... */
    int32_t code;
    uint32_t line, column;
    /* Where, if the raiser knew: a script's file. Valid until the next raise
     * on this thread. */
    fx_reflect_str file;
    fx_reflect_str message;
} fx_scripting_error;

/* From inside a call: the call failed, and why. The text is copied (the
 * message up to 1 KiB, the file up to 512 bytes); a later raise on the same
 * thread before the error is taken replaces it. */
FX_SCRIPTING_API void fx_scripting_raise(int32_t code, const char *message, size_t len);
FX_SCRIPTING_API void fx_scripting_raise_at(int32_t code, const char *file, size_t file_len, uint32_t line, uint32_t column,
                                            const char *message, size_t len);
/* Whether a call on this thread raised since the error was last taken. */
FX_SCRIPTING_API bool fx_scripting_raised(void);
/* The error raised on this thread, cleared; false if there is none. */
FX_SCRIPTING_API bool fx_scripting_take_error(fx_scripting_error *out);

/* ------------------------------------------------------------------ the API */

/* Something a script can call: a reflection method (its FUNCTION type, its
 * invoke and context) with a doc and the class it is a method of. A
 * method's args[0] points at the object's fx_scripting_handle. */
typedef struct fx_scripting_function {
    fx_reflect_method method;
    /* The whole name: "physics.raycast", "Entity.despawn". */
    fx_reflect_str name;
    fx_reflect_str doc;
    /* FX_SCRIPTING_NONE for a free function. */
    uint32_t owner;
    uint32_t flags;
} fx_scripting_function;

typedef struct fx_scripting_function_desc {
    /* A free function's dotted name, its namespaces first: "physics.raycast".
     * A method's bare name: "despawn". */
    const char *name;
    const char *doc;
    const fx_reflect_type *const *params;
    /* May be NULL, or hold NULLs: "arg0", "arg1"... */
    const char *const *param_names;
    /* May be NULL, or hold NULLs: none. */
    const void *const *param_defaults;
    size_t param_count;
    /* NULL for none. */
    const fx_reflect_type *result;
    fx_reflect_invoke_fn invoke;
    void *context;
    /* The caller's: a language layer may read them. */
    uint32_t flags;
    const fx_reflect_attribute *attributes;
    size_t attribute_count;
} fx_scripting_function_desc;

/* An engine object a script holds by handle: what the handle points at
 * (a record whose fields scripts read and write, or an opaque type), its
 * methods, and the class it extends. */
typedef struct fx_scripting_class_desc {
    const char *name;
    const char *doc;
    const fx_reflect_type *type;
    /* FX_SCRIPTING_NONE, or a class added before. */
    uint32_t base;
    const fx_scripting_function_desc *methods;
    size_t method_count;
} fx_scripting_class_desc;

typedef struct fx_scripting_class {
    fx_reflect_str name;
    fx_reflect_str doc;
    const fx_reflect_type *type;
    uint32_t base;
    /* The function ids of the methods given with it: first .. first + count - 1.
     * One added later (fx_scripting_api_add_method) is a function it owns. */
    uint32_t first_method, method_count;
} fx_scripting_class;

/* How a component is reached on an entity, held by its handle. */
typedef struct fx_scripting_component_ops {
    /* The entity's component, or NULL if it has none. */
    void *(*get)(void *context, uint64_t entity);
    /* The entity's component, added holding the type's default if it had none. */
    void *(*add)(void *context, uint64_t entity);
    /* Whether it had one. */
    bool (*remove)(void *context, uint64_t entity);
} fx_scripting_component_ops;

typedef struct fx_scripting_component_desc {
    const char *name;
    const char *doc;
    /* A record. */
    const fx_reflect_type *type;
    const fx_scripting_component_ops *ops;
    void *context;
} fx_scripting_component_desc;

typedef struct fx_scripting_component {
    fx_reflect_str name;
    fx_reflect_str doc;
    const fx_reflect_type *type;
    fx_scripting_component_ops ops;
    void *context;
} fx_scripting_component;

typedef struct fx_scripting_event_desc {
    const char *name;
    const char *doc;
    /* What it carries, or NULL for nothing. */
    const fx_reflect_type *payload;
} fx_scripting_event_desc;

typedef struct fx_scripting_event {
    fx_reflect_str name;
    fx_reflect_str doc;
    const fx_reflect_type *payload;
} fx_scripting_event;

/* Something the engine calls in a script, if the script has it: "ready",
 * "update(dt)". A script's hook is called with its instance first. */
typedef struct fx_scripting_hook_desc {
    const char *name;
    const char *doc;
    const fx_reflect_type *const *params;
    const char *const *param_names;
    size_t param_count;
    const fx_reflect_type *result;
} fx_scripting_hook_desc;

typedef struct fx_scripting_hook {
    fx_reflect_str name;
    fx_reflect_str doc;
    /* Its FUNCTION type: parameters (the instance not among them), result. */
    const fx_reflect_type *type;
} fx_scripting_hook;

/* types is the reflection registry every type named here is from, and
 * stays the caller's: it outlives the API. */
FX_SCRIPTING_API fx_scripting_status fx_scripting_api_create(fx_reflect_registry *types, fx_scripting_api **out);
FX_SCRIPTING_API void fx_scripting_api_destroy(fx_scripting_api *api);
FX_SCRIPTING_API fx_reflect_registry *fx_scripting_api_types(const fx_scripting_api *api);

/* Each refuses a name taken (by its own kind: a function and an event may
 * share one), a NULL type where one is wanted, and a method of an unknown
 * class. id may be NULL. */
FX_SCRIPTING_API fx_scripting_status fx_scripting_api_add_function(fx_scripting_api *api, const fx_scripting_function_desc *desc,
                                                                   uint32_t *id);
FX_SCRIPTING_API fx_scripting_status fx_scripting_api_add_class(fx_scripting_api *api, const fx_scripting_class_desc *desc, uint32_t *id);
FX_SCRIPTING_API fx_scripting_status fx_scripting_api_add_component(fx_scripting_api *api, const fx_scripting_component_desc *desc,
                                                                    uint32_t *id);
FX_SCRIPTING_API fx_scripting_status fx_scripting_api_add_event(fx_scripting_api *api, const fx_scripting_event_desc *desc, uint32_t *id);
FX_SCRIPTING_API fx_scripting_status fx_scripting_api_add_hook(fx_scripting_api *api, const fx_scripting_hook_desc *desc, uint32_t *id);

/* A function, or a method by its "Class.method" name, given another
 * signature, call, doc and flags in place: its id stays, so what a language
 * layer links by name afterwards finds the newer one. What linked to it before
 * holds the older call, and is linked again by its layer. NOT_FOUND for a name
 * no function has. id may be NULL. */
FX_SCRIPTING_API fx_scripting_status fx_scripting_api_replace_function(fx_scripting_api *api, const fx_scripting_function_desc *desc,
                                                                       uint32_t *id);

/* A method more for a class added before, named "Class.method" in the core.
 * NAME_TAKEN when the class has one of that name. id may be NULL. */
FX_SCRIPTING_API fx_scripting_status fx_scripting_api_add_method(fx_scripting_api *api, uint32_t class_id, const fx_scripting_function_desc *desc,
                                                                 uint32_t *id);

/* Given again in place by name, its id kept, as code loaded again gives it:
 * a class its record, base and doc, its methods left as they are (replace or
 * add them by name); a component its record, ops, context and doc; an event
 * its payload and doc; a hook its signature and doc. What linked to it before
 * is linked again by its layer. An event's posts still queued carry the older
 * payload: flush them first. NOT_FOUND for a name none of its kind has. id may
 * be NULL. */
FX_SCRIPTING_API fx_scripting_status fx_scripting_api_replace_class(fx_scripting_api *api, const fx_scripting_class_desc *desc, uint32_t *id);
FX_SCRIPTING_API fx_scripting_status fx_scripting_api_replace_component(fx_scripting_api *api, const fx_scripting_component_desc *desc,
                                                                        uint32_t *id);
FX_SCRIPTING_API fx_scripting_status fx_scripting_api_replace_event(fx_scripting_api *api, const fx_scripting_event_desc *desc, uint32_t *id);
FX_SCRIPTING_API fx_scripting_status fx_scripting_api_replace_hook(fx_scripting_api *api, const fx_scripting_hook_desc *desc, uint32_t *id);

/* By name, through a hash: FX_SCRIPTING_NONE when there is none. A method's
 * name is "Class.method"; fx_scripting_api_method also looks in the bases. */
FX_SCRIPTING_API uint32_t fx_scripting_api_function(const fx_scripting_api *api, const char *name, size_t len);
FX_SCRIPTING_API uint32_t fx_scripting_api_method(const fx_scripting_api *api, uint32_t class_id, const char *name, size_t len);
FX_SCRIPTING_API uint32_t fx_scripting_api_class(const fx_scripting_api *api, const char *name, size_t len);
FX_SCRIPTING_API uint32_t fx_scripting_api_component(const fx_scripting_api *api, const char *name, size_t len);
FX_SCRIPTING_API uint32_t fx_scripting_api_event(const fx_scripting_api *api, const char *name, size_t len);
FX_SCRIPTING_API uint32_t fx_scripting_api_hook(const fx_scripting_api *api, const char *name, size_t len);

/* Everything, by id: 0 .. count - 1, in the order added. A pointer stays
 * valid as long as the API. */
FX_SCRIPTING_API uint32_t fx_scripting_api_function_count(const fx_scripting_api *api);
FX_SCRIPTING_API const fx_scripting_function *fx_scripting_api_function_at(const fx_scripting_api *api, uint32_t id);
FX_SCRIPTING_API uint32_t fx_scripting_api_class_count(const fx_scripting_api *api);
FX_SCRIPTING_API const fx_scripting_class *fx_scripting_api_class_at(const fx_scripting_api *api, uint32_t id);
FX_SCRIPTING_API uint32_t fx_scripting_api_component_count(const fx_scripting_api *api);
FX_SCRIPTING_API const fx_scripting_component *fx_scripting_api_component_at(const fx_scripting_api *api, uint32_t id);
FX_SCRIPTING_API uint32_t fx_scripting_api_event_count(const fx_scripting_api *api);
FX_SCRIPTING_API const fx_scripting_event *fx_scripting_api_event_at(const fx_scripting_api *api, uint32_t id);
FX_SCRIPTING_API uint32_t fx_scripting_api_hook_count(const fx_scripting_api *api);
FX_SCRIPTING_API const fx_scripting_hook *fx_scripting_api_hook_at(const fx_scripting_api *api, uint32_t id);
/* Whether a class is base, or extends it. */
FX_SCRIPTING_API bool fx_scripting_api_class_is(const fx_scripting_api *api, uint32_t class_id, uint32_t base);

/* A function by id, args already of the parameters' types: no lookup, no
 * conversion. RAISED if it raised. */
FX_SCRIPTING_API fx_scripting_status fx_scripting_call(const fx_scripting_api *api, uint32_t function, void *const *args, void *result);
/* The same with values converted to the parameters' types and defaults for
 * those left out at the end; a method's self is args[0], a handle. A
 * conversion that fails raises, with the reflection status as its code. */
FX_SCRIPTING_API fx_scripting_status fx_scripting_call_values(const fx_scripting_api *api, uint32_t function, const fx_reflect_value *args,
                                                              size_t count, const fx_reflect_value *result);

/* The API as JSON, snprintf-style: every function, class, component, event
 * and hook, and every type they name - fields, members, items - for a
 * binding generator or a graph editor's palette. */
FX_SCRIPTING_API size_t fx_scripting_api_describe(const fx_scripting_api *api, char *buffer, size_t capacity);
/* The xxHash64 of that text: a binding generated from it checks this at run
 * time to know it was generated from the API it is running against. */
FX_SCRIPTING_API uint64_t fx_scripting_api_fingerprint(const fx_scripting_api *api);

/* ------------------------------------------------------------------ handles */

/* An engine object as a script holds it: the low 32 bits a slot, the high
 * 32 the slot's generation when it was made. 0 is no object. */
typedef uint64_t fx_scripting_handle;

typedef struct fx_scripting_slot {
    void *object;
    uint32_t generation;
    /* FX_SCRIPTING_NONE for a free slot. */
    uint32_t class_id;
} fx_scripting_slot;

/* Laid out here so a lookup can be inlined; change it only through the
 * calls below. */
typedef struct fx_scripting_handles {
    fx_scripting_slot *slots;
    uint32_t count, capacity;
    uint32_t free_head, live;
    const fx_scripting_api *api;
} fx_scripting_handles;

/* api says which classes extend which; NULL: a lookup is by exact class. */
FX_SCRIPTING_API fx_scripting_status fx_scripting_handles_create(const fx_scripting_api *api, fx_scripting_handles **out);
FX_SCRIPTING_API void fx_scripting_handles_destroy(fx_scripting_handles *handles);
FX_SCRIPTING_API fx_scripting_status fx_scripting_handle_create(fx_scripting_handles *handles, uint32_t class_id, void *object,
                                                                fx_scripting_handle *out);
/* The object goes: every handle of it is stale from now on. Whether it was live. */
FX_SCRIPTING_API bool fx_scripting_handle_destroy(fx_scripting_handles *handles, fx_scripting_handle handle);
/* Another object behind the same handle: a moved one. */
FX_SCRIPTING_API bool fx_scripting_handle_move(fx_scripting_handles *handles, fx_scripting_handle handle, void *object);
/* The object, if the handle is live and of class_id or a class extending it. */
FX_SCRIPTING_API void *fx_scripting_handle_get_slow(const fx_scripting_handles *handles, fx_scripting_handle handle, uint32_t class_id);

static FX_ALWAYS_INLINE void *fx_scripting_handle_get(const fx_scripting_handles *handles, fx_scripting_handle handle, uint32_t class_id) {
    uint32_t index = (uint32_t)handle;
    if (FX_LIKELY(index < handles->count)) {
        const fx_scripting_slot *s = &handles->slots[index];
        if (FX_LIKELY(s->generation == (uint32_t)(handle >> 32) && s->class_id == class_id)) return s->object;
    }
    return fx_scripting_handle_get_slow(handles, handle, class_id);
}

/* The object and its class, whatever the class; NULL if stale. */
static FX_ALWAYS_INLINE void *fx_scripting_handle_any(const fx_scripting_handles *handles, fx_scripting_handle handle, uint32_t *class_id) {
    uint32_t index = (uint32_t)handle;
    if (index >= handles->count) return NULL;
    const fx_scripting_slot *s = &handles->slots[index];
    if (s->generation != (uint32_t)(handle >> 32) || s->class_id == FX_SCRIPTING_NONE) return NULL;
    if (class_id) *class_id = s->class_id;
    return s->object;
}

/* ------------------------------------------------------------------ events */

typedef void (*fx_scripting_event_fn)(void *context, uint32_t event, const void *payload);
/* 0 is none. */
typedef uint64_t fx_scripting_subscription;

FX_SCRIPTING_API fx_scripting_status fx_scripting_events_create(const fx_scripting_api *api, fx_scripting_events **out);
FX_SCRIPTING_API void fx_scripting_events_destroy(fx_scripting_events *events);
/* owner is whoever is to drop it later all at once (a module's handle), or 0. */
FX_SCRIPTING_API fx_scripting_status fx_scripting_subscribe(fx_scripting_events *events, uint32_t event, fx_scripting_event_fn fn,
                                                            void *context, uint64_t owner, fx_scripting_subscription *out);
/* Safe from inside an emit: a listener dropped is not called again. */
FX_SCRIPTING_API bool fx_scripting_unsubscribe(fx_scripting_events *events, fx_scripting_subscription subscription);
/* Every subscription of owner's; how many. */
FX_SCRIPTING_API size_t fx_scripting_unsubscribe_owner(fx_scripting_events *events, uint64_t owner);
/* Every listener of event, now, in the order they subscribed; payload is a
 * value of the event's payload type. One subscribing during it is called
 * from the next emit. */
FX_SCRIPTING_API void fx_scripting_emit(fx_scripting_events *events, uint32_t event, const void *payload);
/* The payload copied, to be emitted by the next flush, in the order posted. */
FX_SCRIPTING_API fx_scripting_status fx_scripting_post(fx_scripting_events *events, uint32_t event, const void *payload);
/* What was posted before it began; what listeners post meanwhile waits for
 * the next. How many were emitted. */
FX_SCRIPTING_API size_t fx_scripting_flush(fx_scripting_events *events);
FX_SCRIPTING_API size_t fx_scripting_listener_count(const fx_scripting_events *events, uint32_t event);

/* ------------------------------------------------------------------ the host */

/* A module: a source file a runtime loaded. 0 is none. */
typedef uint64_t fx_scripting_module;

/* A script's function as the engine holds it: a hook, a method an event
 * names. instance is the runtime's own (the script's object for an entity),
 * args the hook's parameters. */
typedef void (*fx_scripting_entry_fn)(void *context, void *instance, void *const *args, void *result);

typedef struct fx_scripting_entry {
    fx_scripting_entry_fn call;
    void *context;
} fx_scripting_entry;

typedef enum fx_scripting_severity {
    FX_SCRIPTING_INFO = 0,
    FX_SCRIPTING_WARNING = 1,
    FX_SCRIPTING_ERROR = 2,
} fx_scripting_severity;

typedef struct fx_scripting_diagnostic {
    fx_scripting_severity severity;
    uint32_t line, column;
    /* The file, or a zero-length str for the module's own. */
    fx_reflect_str file;
    fx_reflect_str message;
    /* A raised error's code; 0 for what a load found. */
    int32_t code;
} fx_scripting_diagnostic;

/* What runs one language. A unit is the runtime's own: its compiled module. */
typedef struct fx_scripting_runtime_desc {
    /* "csharp", "graph". */
    const char *name;
    /* What its files end in, with the dot: ".fxgraph". */
    const char *const *extensions;
    size_t extension_count;
    void *context;
    /* Compile source into a unit. What is wrong is said with
     * fx_scripting_report against module; false if it could not be loaded. */
    bool (*load)(void *context, fx_scripting_host *host, fx_scripting_module module, fx_reflect_str path, const void *source,
                 size_t len, void **unit);
    void (*unload)(void *context, void *unit);
    /* The unit's function of that name, for a hook of that FUNCTION type
     * (NULL: any); false if it has none. */
    bool (*find)(void *context, void *unit, fx_reflect_str name, const fx_reflect_type *type, fx_scripting_entry *out);
    /* May be NULL. A reload: the old unit's state into the new before the
     * old is unloaded. */
    void (*migrate)(void *context, void *old_unit, void *new_unit);
    /* May be NULL. The unit is live: subscribe to events here, owned by
     * module, which a reload drops. */
    void (*activate)(void *context, fx_scripting_host *host, fx_scripting_module module, void *unit);
} fx_scripting_runtime_desc;

typedef struct fx_scripting_module_info {
    fx_reflect_str path;
    uint32_t runtime;
    /* 1 after the first load that worked, one more each reload that did; 0
     * for a module with no code. */
    uint32_t version;
    void *unit;
    size_t diagnostic_count;
} fx_scripting_module_info;

typedef void (*fx_scripting_reload_fn)(void *context, fx_scripting_module module, bool loaded);
typedef void (*fx_scripting_sink_fn)(void *context, fx_scripting_module module, const fx_scripting_diagnostic *diagnostic);

/* events may be NULL: a host whose runtimes subscribe to nothing. */
FX_SCRIPTING_API fx_scripting_status fx_scripting_host_create(const fx_scripting_api *api, fx_scripting_events *events,
                                                              fx_scripting_host **out);
/* Every module unloaded, then the host. */
FX_SCRIPTING_API void fx_scripting_host_destroy(fx_scripting_host *host);
FX_SCRIPTING_API const fx_scripting_api *fx_scripting_host_api(const fx_scripting_host *host);
FX_SCRIPTING_API fx_scripting_events *fx_scripting_host_events(const fx_scripting_host *host);
/* Refuses a name or an extension another runtime has. */
FX_SCRIPTING_API fx_scripting_status fx_scripting_host_add_runtime(fx_scripting_host *host, const fx_scripting_runtime_desc *desc,
                                                                   uint32_t *id);
FX_SCRIPTING_API uint32_t fx_scripting_host_runtime_for(const fx_scripting_host *host, const char *path, size_t len);

/* A module from source, by the runtime its path's ending names. A load that
 * fails still makes the module, with no code and the diagnostics of why:
 * LOAD_FAILED, *out set; a reload may fix it. */
FX_SCRIPTING_API fx_scripting_status fx_scripting_host_load(fx_scripting_host *host, const char *path, size_t path_len, const void *source,
                                                            size_t len, fx_scripting_module *out);
/* New source for a module. If it loads, the old code's subscriptions go,
 * its state is migrated and its hooks found again; if not, the old code
 * runs on and the diagnostics say why. */
FX_SCRIPTING_API fx_scripting_status fx_scripting_host_reload(fx_scripting_host *host, fx_scripting_module module, const void *source,
                                                              size_t len);
FX_SCRIPTING_API bool fx_scripting_host_unload(fx_scripting_host *host, fx_scripting_module module);
/* A module by the path it was loaded from; 0 if none. */
FX_SCRIPTING_API fx_scripting_module fx_scripting_host_find(const fx_scripting_host *host, const char *path, size_t len);
FX_SCRIPTING_API bool fx_scripting_host_module_info(const fx_scripting_host *host, fx_scripting_module module,
                                                    fx_scripting_module_info *out);
FX_SCRIPTING_API void fx_scripting_host_on_reload(fx_scripting_host *host, fx_scripting_reload_fn fn, void *context);

/* Whether the module's code has the hook. */
FX_SCRIPTING_API bool fx_scripting_host_has_hook(const fx_scripting_host *host, fx_scripting_module module, uint32_t hook);
/* The module's hook on one instance, or on many, one after another: the
 * hooks were found when the module loaded, so this looks nothing up. An
 * error raised is reported against the module and stops the run: RAISED. */
FX_SCRIPTING_API fx_scripting_status fx_scripting_host_call_hook(fx_scripting_host *host, fx_scripting_module module, uint32_t hook,
                                                                 void *instance, void *const *args, void *result);
FX_SCRIPTING_API fx_scripting_status fx_scripting_host_call_hook_all(fx_scripting_host *host, fx_scripting_module module, uint32_t hook,
                                                                     void *const *instances, size_t count, void *const *args);
/* Any function of the module's by name: one an event or a signal names.
 * The entry lasts until the module reloads or goes. */
FX_SCRIPTING_API fx_scripting_status fx_scripting_host_entry(const fx_scripting_host *host, fx_scripting_module module, const char *name,
                                                             size_t len, fx_scripting_entry *out);

/* What went wrong where, kept with the module (its last 256) and handed to
 * the sink. The text is copied. A load or reload clears what the last one
 * found. */
FX_SCRIPTING_API void fx_scripting_report(fx_scripting_host *host, fx_scripting_module module, const fx_scripting_diagnostic *diagnostic);
FX_SCRIPTING_API void fx_scripting_host_on_report(fx_scripting_host *host, fx_scripting_sink_fn fn, void *context);
FX_SCRIPTING_API size_t fx_scripting_host_diagnostic_count(const fx_scripting_host *host, fx_scripting_module module);
FX_SCRIPTING_API const fx_scripting_diagnostic *fx_scripting_host_diagnostic_at(const fx_scripting_host *host, fx_scripting_module module,
                                                                               size_t index);

#ifdef __cplusplus
}
#endif
#endif
