/* SPDX-License-Identifier: MIT OR Apache-2.0 */
/* The host: runtimes, the modules they load, hot reload and diagnostics.
 * Included by fluxion_scripting.c. */

#define MAX_DIAGNOSTICS 256

typedef struct runtime {
    fx_scripting_runtime_desc d;
    fx_reflect_str name;
    fx_reflect_str *extensions;
} runtime;

typedef struct module_record {
    fx_reflect_str path;
    uint32_t runtime, version, generation;
    bool used;
    void *unit;
    /* Its code's hooks, by hook id: found when it loads. */
    fx_scripting_entry *hooks;
    uint32_t hook_count;
    /* The last MAX_DIAGNOSTICS, oldest at start; each one's text its own. */
    fx_scripting_diagnostic *diagnostics;
    size_t diagnostic_count, diagnostic_start;
} module_record;

struct fx_scripting_host {
    const fx_scripting_api *api;
    fx_scripting_events *events;
    runtime *runtimes;
    uint32_t runtime_count, runtime_capacity;
    module_record *modules;
    uint32_t module_count, module_capacity;
    fx_scripting_reload_fn on_reload;
    void *reload_context;
    fx_scripting_sink_fn on_report;
    void *report_context;
};

fx_scripting_status fx_scripting_host_create(const fx_scripting_api *api, fx_scripting_events *events, fx_scripting_host **out) {
    if (!api || !out) return FX_SCRIPTING_INVALID_ARGUMENT;
    *out = calloc(1, sizeof **out);
    if (!*out) return FX_SCRIPTING_OUT_OF_MEMORY;
    (*out)->api = api;
    (*out)->events = events;
    return FX_SCRIPTING_OK;
}

static void clear_diagnostics(module_record *m) {
    for (size_t i = 0; i < m->diagnostic_count; i++) free((void *)m->diagnostics[(m->diagnostic_start + i) % MAX_DIAGNOSTICS].message.ptr);
    m->diagnostic_count = m->diagnostic_start = 0;
}

static fx_scripting_module module_of(const fx_scripting_host *h, uint32_t index) {
    return (uint64_t)h->modules[index].generation << 32 | index;
}

static module_record *record_of(const fx_scripting_host *h, fx_scripting_module module) {
    uint32_t index = (uint32_t)module;
    if (index >= h->module_count) return NULL;
    module_record *m = &h->modules[index];
    return m->used && m->generation == (uint32_t)(module >> 32) ? m : NULL;
}

static void let_go(fx_scripting_host *h, fx_scripting_module module, module_record *m) {
    if (h->events) fx_scripting_unsubscribe_owner(h->events, module);
    if (m->unit) h->runtimes[m->runtime].d.unload(h->runtimes[m->runtime].d.context, m->unit);
    clear_diagnostics(m);
    free(m->diagnostics);
    free(m->hooks);
    free_text(m->path);
    uint32_t generation = m->generation + 1;
    *m = (module_record){0};
    m->generation = generation ? generation : 1;
}

void fx_scripting_host_destroy(fx_scripting_host *h) {
    if (!h) return;
    for (uint32_t i = 0; i < h->module_count; i++)
        if (h->modules[i].used) let_go(h, module_of(h, i), &h->modules[i]);
    for (uint32_t i = 0; i < h->runtime_count; i++) {
        free_text(h->runtimes[i].name);
        for (size_t e = 0; e < h->runtimes[i].d.extension_count; e++) free_text(h->runtimes[i].extensions[e]);
        free(h->runtimes[i].extensions);
    }
    free(h->runtimes);
    free(h->modules);
    free(h);
}

const fx_scripting_api *fx_scripting_host_api(const fx_scripting_host *h) { return h->api; }
fx_scripting_events *fx_scripting_host_events(const fx_scripting_host *h) { return h->events; }

static bool same_ending(fx_reflect_str ext, const char *s, size_t len) {
    if (ext.len != len) return false;
    for (size_t i = 0; i < len; i++) {
        char a = ext.ptr[i], b = s[i];
        if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
        if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
        if (a != b) return false;
    }
    return true;
}

static uint32_t runtime_by_ending(const fx_scripting_host *h, const char *ending, size_t len) {
    for (uint32_t r = 0; r < h->runtime_count; r++)
        for (size_t e = 0; e < h->runtimes[r].d.extension_count; e++)
            if (same_ending(h->runtimes[r].extensions[e], ending, len)) return r;
    return FX_SCRIPTING_NONE;
}

fx_scripting_status fx_scripting_host_add_runtime(fx_scripting_host *h, const fx_scripting_runtime_desc *d, uint32_t *id) {
    if (!d || !d->name || !d->load || !d->unload || !d->find || (d->extension_count && !d->extensions)) return FX_SCRIPTING_INVALID_ARGUMENT;
    for (uint32_t r = 0; r < h->runtime_count; r++)
        if (!strcmp(h->runtimes[r].name.ptr, d->name)) return FX_SCRIPTING_NAME_TAKEN;
    for (size_t e = 0; e < d->extension_count; e++)
        if (!d->extensions[e] || runtime_by_ending(h, d->extensions[e], strlen(d->extensions[e])) != FX_SCRIPTING_NONE) return FX_SCRIPTING_NAME_TAKEN;
    if (!grow((void **)&h->runtimes, &h->runtime_capacity, h->runtime_count, sizeof *h->runtimes)) return FX_SCRIPTING_OUT_OF_MEMORY;
    runtime *r = &h->runtimes[h->runtime_count];
    *r = (runtime){*d, copy_c(d->name), calloc(d->extension_count ? d->extension_count : 1, sizeof(fx_reflect_str))};
    if (!r->name.ptr || !r->extensions) return FX_SCRIPTING_OUT_OF_MEMORY;
    for (size_t e = 0; e < d->extension_count; e++) r->extensions[e] = copy_c(d->extensions[e]);
    r->d.extensions = NULL;
    r->d.name = r->name.ptr;
    if (id) *id = h->runtime_count;
    h->runtime_count++;
    return FX_SCRIPTING_OK;
}

uint32_t fx_scripting_host_runtime_for(const fx_scripting_host *h, const char *path, size_t len) {
    size_t dot = len;
    for (size_t i = len; i-- > 0;) {
        if (path[i] == '/' || path[i] == '\\') break;
        if (path[i] == '.') {
            dot = i;
            break;
        }
    }
    return dot == len ? FX_SCRIPTING_NONE : runtime_by_ending(h, path + dot, len - dot);
}

/* The code's hooks, found once: a frame then looks nothing up. */
static bool find_hooks(fx_scripting_host *h, module_record *m) {
    const runtime *r = &h->runtimes[m->runtime];
    uint32_t n = h->api->hooks.count;
    fx_scripting_entry *hooks = n ? calloc(n, sizeof *hooks) : NULL;
    if (n && !hooks) return false;
    for (uint32_t i = 0; i < n; i++) {
        const fx_scripting_hook *hook = AT(h->api->hooks, fx_scripting_hook, i);
        if (!r->d.find(r->d.context, m->unit, hook->name, hook->type, &hooks[i])) hooks[i] = (fx_scripting_entry){0};
    }
    free(m->hooks);
    m->hooks = hooks;
    m->hook_count = n;
    return true;
}

static fx_scripting_status went_live(fx_scripting_host *h, fx_scripting_module module, module_record *m) {
    m->version++;
    if (!find_hooks(h, m)) return FX_SCRIPTING_OUT_OF_MEMORY;
    const runtime *r = &h->runtimes[m->runtime];
    if (r->d.activate) r->d.activate(r->d.context, h, module, m->unit);
    if (h->on_reload) h->on_reload(h->reload_context, module, true);
    return FX_SCRIPTING_OK;
}

fx_scripting_status fx_scripting_host_load(fx_scripting_host *h, const char *path, size_t path_len, const void *source, size_t len,
                                           fx_scripting_module *out) {
    if (!path || !out) return FX_SCRIPTING_INVALID_ARGUMENT;
    uint32_t rt = fx_scripting_host_runtime_for(h, path, path_len);
    if (rt == FX_SCRIPTING_NONE) return FX_SCRIPTING_NO_RUNTIME;
    uint32_t index = 0;
    while (index < h->module_count && h->modules[index].used) index++;
    if (index == h->module_count) {
        if (!grow((void **)&h->modules, &h->module_capacity, h->module_count, sizeof *h->modules)) return FX_SCRIPTING_OUT_OF_MEMORY;
        h->modules[h->module_count++] = (module_record){.generation = 1};
    }
    module_record *m = &h->modules[index];
    m->path = copy_text(path, path_len);
    if (!m->path.ptr) return FX_SCRIPTING_OUT_OF_MEMORY;
    m->used = true;
    m->runtime = rt;
    fx_scripting_module module = module_of(h, index);
    *out = module;
    const runtime *r = &h->runtimes[rt];
    void *unit = NULL;
    if (!r->d.load(r->d.context, h, module, m->path, source, len, &unit) || !unit) {
        /* The runtime may have reported, and so moved the records. */
        m = record_of(h, module);
        if (h->on_reload) h->on_reload(h->reload_context, module, false);
        return FX_SCRIPTING_LOAD_FAILED;
    }
    m = record_of(h, module);
    m->unit = unit;
    return went_live(h, module, m);
}

fx_scripting_status fx_scripting_host_reload(fx_scripting_host *h, fx_scripting_module module, const void *source, size_t len) {
    module_record *m = record_of(h, module);
    if (!m) return FX_SCRIPTING_NOT_FOUND;
    clear_diagnostics(m);
    const runtime *r = &h->runtimes[m->runtime];
    void *unit = NULL;
    if (!r->d.load(r->d.context, h, module, m->path, source, len, &unit) || !unit) {
        if (h->on_reload) h->on_reload(h->reload_context, module, false);
        return FX_SCRIPTING_LOAD_FAILED;
    }
    m = record_of(h, module);
    if (h->events) fx_scripting_unsubscribe_owner(h->events, module);
    if (m->unit) {
        if (r->d.migrate) r->d.migrate(r->d.context, m->unit, unit);
        r->d.unload(r->d.context, m->unit);
    }
    m->unit = unit;
    return went_live(h, module, m);
}

bool fx_scripting_host_unload(fx_scripting_host *h, fx_scripting_module module) {
    module_record *m = record_of(h, module);
    if (m) let_go(h, module, m);
    return m != NULL;
}

fx_scripting_module fx_scripting_host_find(const fx_scripting_host *h, const char *path, size_t len) {
    for (uint32_t i = 0; i < h->module_count; i++)
        if (h->modules[i].used && same_text(h->modules[i].path, path, len)) return module_of(h, i);
    return 0;
}

bool fx_scripting_host_module_info(const fx_scripting_host *h, fx_scripting_module module, fx_scripting_module_info *out) {
    const module_record *m = record_of(h, module);
    if (m && out) *out = (fx_scripting_module_info){m->path, m->runtime, m->unit ? m->version : 0, m->unit, m->diagnostic_count};
    return m != NULL;
}

void fx_scripting_host_on_reload(fx_scripting_host *h, fx_scripting_reload_fn fn, void *context) {
    h->on_reload = fn;
    h->reload_context = context;
}

bool fx_scripting_host_has_hook(const fx_scripting_host *h, fx_scripting_module module, uint32_t hook) {
    const module_record *m = record_of(h, module);
    return m && hook < m->hook_count && m->hooks[hook].call;
}

/* A raised error, said against the module. */
static FX_NOINLINE fx_scripting_status report_raised(fx_scripting_host *h, fx_scripting_module module) {
    fx_scripting_error e;
    fx_scripting_take_error(&e);
    fx_scripting_diagnostic d = {FX_SCRIPTING_ERROR, e.line, e.column, e.file, e.message, e.code};
    fx_scripting_report(h, module, &d);
    return FX_SCRIPTING_RAISED;
}

static FX_NOINLINE fx_scripting_status hook_missing(const module_record *m) {
    return !m ? FX_SCRIPTING_NOT_FOUND : !m->unit ? FX_SCRIPTING_NO_CODE : FX_SCRIPTING_NOT_FOUND;
}

fx_scripting_status fx_scripting_host_call_hook(fx_scripting_host *h, fx_scripting_module module, uint32_t hook, void *instance,
                                                void *const *args, void *result) {
    const module_record *m = record_of(h, module);
    if (FX_UNLIKELY(!m || hook >= m->hook_count || !m->hooks[hook].call)) return hook_missing(m);
    const fx_scripting_entry e = m->hooks[hook];
    e.call(e.context, instance, args, result);
    return FX_UNLIKELY(raised_now) ? report_raised(h, module) : FX_SCRIPTING_OK;
}

fx_scripting_status fx_scripting_host_call_hook_all(fx_scripting_host *h, fx_scripting_module module, uint32_t hook, void *const *instances,
                                                    size_t count, void *const *args) {
    const module_record *m = record_of(h, module);
    if (FX_UNLIKELY(!m || hook >= m->hook_count || !m->hooks[hook].call)) return hook_missing(m);
    const fx_scripting_entry e = m->hooks[hook];
    for (size_t i = 0; i < count; i++) {
        e.call(e.context, instances[i], args, NULL);
        if (FX_UNLIKELY(raised_now)) return report_raised(h, module);
    }
    return FX_SCRIPTING_OK;
}

fx_scripting_status fx_scripting_host_entry(const fx_scripting_host *h, fx_scripting_module module, const char *name, size_t len,
                                            fx_scripting_entry *out) {
    const module_record *m = record_of(h, module);
    if (!m || !out) return FX_SCRIPTING_NOT_FOUND;
    if (!m->unit) return FX_SCRIPTING_NO_CODE;
    const runtime *r = &h->runtimes[m->runtime];
    return r->d.find(r->d.context, m->unit, (fx_reflect_str){name, len}, NULL, out) ? FX_SCRIPTING_OK : FX_SCRIPTING_NOT_FOUND;
}

void fx_scripting_report(fx_scripting_host *h, fx_scripting_module module, const fx_scripting_diagnostic *d) {
    module_record *m = record_of(h, module);
    fx_scripting_diagnostic kept = *d;
    char *text = NULL;
    if (m && (m->diagnostics || (m->diagnostics = malloc(MAX_DIAGNOSTICS * sizeof *m->diagnostics))) &&
        (text = malloc(d->message.len + d->file.len + 2))) {
        /* One allocation: the message, then the file. */
        memcpy(text, d->message.ptr, d->message.len);
        text[d->message.len] = 0;
        memcpy(text + d->message.len + 1, d->file.ptr, d->file.len);
        text[d->message.len + 1 + d->file.len] = 0;
        kept.message = (fx_reflect_str){text, d->message.len};
        kept.file = (fx_reflect_str){text + d->message.len + 1, d->file.len};
        size_t at = (m->diagnostic_start + m->diagnostic_count) % MAX_DIAGNOSTICS;
        if (m->diagnostic_count == MAX_DIAGNOSTICS) {
            free((void *)m->diagnostics[at].message.ptr);
            m->diagnostic_start = (m->diagnostic_start + 1) % MAX_DIAGNOSTICS;
        } else {
            m->diagnostic_count++;
        }
        m->diagnostics[at] = kept;
    }
    if (h->on_report) h->on_report(h->report_context, module, &kept);
}

void fx_scripting_host_on_report(fx_scripting_host *h, fx_scripting_sink_fn fn, void *context) {
    h->on_report = fn;
    h->report_context = context;
}

size_t fx_scripting_host_diagnostic_count(const fx_scripting_host *h, fx_scripting_module module) {
    const module_record *m = record_of(h, module);
    return m ? m->diagnostic_count : 0;
}

const fx_scripting_diagnostic *fx_scripting_host_diagnostic_at(const fx_scripting_host *h, fx_scripting_module module, size_t index) {
    const module_record *m = record_of(h, module);
    return m && index < m->diagnostic_count ? &m->diagnostics[(m->diagnostic_start + index) % MAX_DIAGNOSTICS] : NULL;
}
