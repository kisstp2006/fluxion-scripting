/* SPDX-License-Identifier: MIT OR Apache-2.0 */
/* The API as JSON, for binding generators and graph palettes: included by
 * fluxion_scripting.c. */

typedef struct out {
    char *buffer;
    size_t capacity, len;
} out;

static void put(out *o, const char *s, size_t n) {
    if (o->len < o->capacity) memcpy(o->buffer + o->len, s, n < o->capacity - o->len ? n : o->capacity - o->len);
    o->len += n;
}

static void put_c(out *o, const char *s) { put(o, s, strlen(s)); }

static void put_u(out *o, unsigned long long x) {
    char digits[24];
    put(o, digits, (size_t)snprintf(digits, sizeof digits, "%llu", x));
}

static void put_i(out *o, long long x) {
    char digits[24];
    put(o, digits, (size_t)snprintf(digits, sizeof digits, "%lld", x));
}

static void put_string(out *o, const char *s, size_t n) {
    put(o, "\"", 1);
    size_t from = 0;
    for (size_t i = 0; i < n; i++) {
        unsigned char ch = (unsigned char)s[i];
        if (ch >= 0x20 && ch != '"' && ch != '\\') continue;
        put(o, s + from, i - from);
        char esc[8];
        if (ch == '"' || ch == '\\') esc[0] = '\\', esc[1] = (char)ch, esc[2] = 0;
        else if (ch == '\n') memcpy(esc, "\\n", 3);
        else if (ch == '\t') memcpy(esc, "\\t", 3);
        else snprintf(esc, sizeof esc, "\\u%04x", ch);
        put_c(o, esc);
        from = i + 1;
    }
    put(o, s + from, n - from);
    put(o, "\"", 1);
}

static void put_str(out *o, fx_reflect_str s) { put_string(o, s.ptr ? s.ptr : "", s.len); }
static void put_key(out *o, const char *key) {
    put_string(o, key, strlen(key));
    put(o, ":", 1);
}

static void put_type_name(out *o, const fx_reflect_type *t) {
    if (t) put_str(o, fx_reflect_type_name(t));
    else put_c(o, "null");
}

/* Every type the API names, once each, in the order first met. */
typedef struct seen {
    const fx_reflect_type **items;
    uint32_t count, capacity;
    bool failed;
} seen;

static void meet(seen *s, const fx_reflect_type *t) {
    if (!t) return;
    for (uint32_t i = 0; i < s->count; i++)
        if (s->items[i] == t) return;
    if (!grow((void **)&s->items, &s->capacity, s->count, sizeof *s->items)) {
        s->failed = true;
        return;
    }
    s->items[s->count++] = t;
    switch (fx_reflect_type_kind(t)) {
    case FX_REFLECT_RECORD:
    case FX_REFLECT_VARIANT:
        meet(s, fx_reflect_type_base(t));
        meet(s, fx_reflect_type_key(t));
        for (size_t i = 0; i < fx_reflect_type_field_count(t); i++) meet(s, fx_reflect_type_field_at(t, i)->type);
        break;
    case FX_REFLECT_FUNCTION:
        for (size_t i = 0; i < fx_reflect_type_param_count(t); i++) meet(s, fx_reflect_type_param_at(t, i)->type);
        meet(s, fx_reflect_type_result(t));
        break;
    case FX_REFLECT_ENUM:
    case FX_REFLECT_POINTER:
    case FX_REFLECT_ARRAY:
    case FX_REFLECT_LIST:
    case FX_REFLECT_OPTIONAL:
    case FX_REFLECT_MAP:
        meet(s, fx_reflect_type_child(t));
        meet(s, fx_reflect_type_key(t));
        break;
    default:
        break;
    }
}

static const char *const kind_names[] = {"void", "bool", "int", "float", "enum", "pointer", "string", "array",
                                         "list", "map", "record", "variant", "optional", "function", "opaque", "type"};

/* A parameter's default, when it is a number, a bool or an enum's value: what a script that leaves it out is given. */
static void put_default(out *o, const fx_reflect_type *t, const void *value) {
    fx_reflect_kind kind = fx_reflect_type_kind(t);
    if (kind == FX_REFLECT_ENUM) t = fx_reflect_type_child(t), kind = FX_REFLECT_INT;
    size_t size = fx_reflect_type_size(t);
    char number[48];
    if (kind == FX_REFLECT_BOOL && size == 1) {
        put_c(o, *(const uint8_t *)value ? ",\"default\":true" : ",\"default\":false");
    } else if (kind == FX_REFLECT_INT && size >= 1 && size <= 8) {
        uint64_t bits = 0;
        memcpy(&bits, value, size);
        put_c(o, ",\"default\":");
        if (fx_reflect_type_is_signed(t) && size < 8 && (bits >> (size * 8 - 1)) & 1) bits |= ~0ull << (size * 8);
        if (fx_reflect_type_is_signed(t)) put_i(o, (long long)bits);
        else put_u(o, (unsigned long long)bits);
    } else if (kind == FX_REFLECT_FLOAT && (size == 4 || size == 8)) {
        double x;
        if (size == 4) {
            float single;
            memcpy(&single, value, 4);
            x = single;
        } else {
            memcpy(&x, value, 8);
        }
        if (x != x || x - x != 0) return; /* JSON has no NaN or infinity */
        snprintf(number, sizeof number, ",\"default\":%.17g", x);
        put_c(o, number);
    }
}

static void put_params(out *o, const fx_reflect_type *fn, size_t first) {
    put_key(o, "params");
    put(o, "[", 1);
    for (size_t i = first; i < fx_reflect_type_param_count(fn); i++) {
        const fx_reflect_param *p = fx_reflect_type_param_at(fn, i);
        if (i > first) put(o, ",", 1);
        put(o, "{", 1);
        put_key(o, "name");
        put_str(o, p->name);
        put(o, ",", 1);
        put_key(o, "type");
        put_type_name(o, p->type);
        if (p->default_value) {
            put_c(o, ",\"optional\":true");
            put_default(o, p->type, p->default_value);
        }
        put(o, "}", 1);
    }
    put_c(o, "],\"result\":");
    put_type_name(o, fx_reflect_type_result(fn));
}

static void put_head(out *o, fx_reflect_str name, fx_reflect_str doc) {
    put(o, "{", 1);
    put_key(o, "name");
    put_str(o, name);
    if (doc.len) {
        put(o, ",", 1);
        put_key(o, "doc");
        put_str(o, doc);
    }
}

static void put_function(out *o, const fx_scripting_function *f, bool method) {
    put_head(o, method ? f->method.name : f->name, f->doc);
    put(o, ",", 1);
    put_params(o, f->method.type, method);
    if (f->flags) {
        put_c(o, ",\"flags\":");
        put_u(o, f->flags);
    }
    put(o, "}", 1);
}

static void put_type(out *o, const fx_reflect_type *t) {
    fx_reflect_kind k = fx_reflect_type_kind(t);
    put(o, "{", 1);
    put_key(o, "name");
    put_type_name(o, t);
    put_c(o, ",\"kind\":\"");
    put_c(o, kind_names[k]);
    put_c(o, "\",\"size\":");
    put_u(o, fx_reflect_type_size(t));
    put_c(o, ",\"alignment\":");
    put_u(o, fx_reflect_type_alignment(t));
    if (k == FX_REFLECT_INT || k == FX_REFLECT_FLOAT) {
        put_c(o, ",\"bits\":");
        put_u(o, fx_reflect_type_bits(t));
        if (k == FX_REFLECT_INT) put_c(o, fx_reflect_type_is_signed(t) ? ",\"signed\":true" : ",\"signed\":false");
    }
    const fx_reflect_type *child = fx_reflect_type_child(t), *key = fx_reflect_type_key(t), *base = fx_reflect_type_base(t);
    if (child && k != FX_REFLECT_RECORD && k != FX_REFLECT_VARIANT) {
        put_c(o, k == FX_REFLECT_ENUM ? ",\"tag\":" : ",\"item\":");
        put_type_name(o, child);
    }
    if (key) {
        put_c(o, k == FX_REFLECT_VARIANT ? ",\"tag\":" : ",\"key\":");
        put_type_name(o, key);
    }
    if (k == FX_REFLECT_ARRAY) {
        put_c(o, ",\"count\":");
        put_u(o, fx_reflect_type_count(t));
    }
    if (base) {
        put_c(o, ",\"base\":");
        put_type_name(o, base);
    }
    if (k == FX_REFLECT_ENUM) {
        put_c(o, ",\"members\":[");
        for (size_t i = 0; i < fx_reflect_type_member_count(t); i++) {
            const fx_reflect_member *m = fx_reflect_type_member_at(t, i);
            if (i) put(o, ",", 1);
            put(o, "{", 1);
            put_key(o, "name");
            put_str(o, m->name);
            put_c(o, ",\"value\":");
            put_i(o, m->value);
            put(o, "}", 1);
        }
        put(o, "]", 1);
    }
    if (k == FX_REFLECT_RECORD || k == FX_REFLECT_VARIANT) {
        put_c(o, k == FX_REFLECT_RECORD ? ",\"fields\":[" : ",\"arms\":[");
        for (size_t i = 0; i < fx_reflect_type_field_count(t); i++) {
            const fx_reflect_field *f = fx_reflect_type_field_at(t, i);
            if (i) put(o, ",", 1);
            put(o, "{", 1);
            put_key(o, "name");
            put_str(o, f->name);
            put(o, ",", 1);
            put_key(o, "type");
            put_type_name(o, f->type);
            if (k == FX_REFLECT_VARIANT) {
                put_c(o, ",\"tag\":");
                put_i(o, f->tag);
            } else if (f->get) {
                put_c(o, f->set ? ",\"property\":true" : ",\"property\":true,\"read_only\":true");
            } else {
                put_c(o, ",\"offset\":");
                put_u(o, f->offset);
                if (f->bit_size) {
                    put_c(o, ",\"bit_offset\":");
                    put_u(o, f->bit_offset);
                    put_c(o, ",\"bit_size\":");
                    put_u(o, f->bit_size);
                }
                if (f->flags & FX_REFLECT_READ_ONLY_FIELD) put_c(o, ",\"read_only\":true");
            }
            put(o, "}", 1);
        }
        put(o, "]", 1);
    }
    if (k == FX_REFLECT_FUNCTION) {
        put(o, ",", 1);
        put_params(o, t, 0);
    }
    put(o, "}", 1);
}

size_t fx_scripting_api_describe(const fx_scripting_api *api, char *buffer, size_t capacity) {
    out o = {buffer, capacity, 0};
    seen types = {0};
    put_c(&o, "{\"abi\":");
    put_u(&o, FX_SCRIPTING_ABI_VERSION);
    put_c(&o, ",\"handle\":");
    put_type_name(&o, api->handle);
    put_c(&o, ",\"functions\":[");
    for (uint32_t i = 0, n = 0; i < api->functions.count; i++) {
        const fx_scripting_function *f = AT(api->functions, fx_scripting_function, i);
        if (f->owner != FX_SCRIPTING_NONE) continue;
        if (n++) put(&o, ",", 1);
        put_function(&o, f, false);
        meet(&types, f->method.type);
    }
    put_c(&o, "],\"classes\":[");
    for (uint32_t i = 0; i < api->classes.count; i++) {
        const fx_scripting_class *c = AT(api->classes, fx_scripting_class, i);
        if (i) put(&o, ",", 1);
        put_head(&o, c->name, c->doc);
        put_c(&o, ",\"type\":");
        put_type_name(&o, c->type);
        meet(&types, c->type);
        if (c->base != FX_SCRIPTING_NONE) {
            put_c(&o, ",\"base\":");
            put_str(&o, AT(api->classes, fx_scripting_class, c->base)->name);
        }
        put_c(&o, ",\"methods\":[");
        /* Those given with it, then any added later. */
        for (uint32_t m = c->first_method, n = 0; m < api->functions.count; m++) {
            const fx_scripting_function *f = AT(api->functions, fx_scripting_function, m);
            if (f->owner != i) continue;
            if (n++) put(&o, ",", 1);
            put_function(&o, f, true);
            meet(&types, f->method.type);
        }
        put_c(&o, "]}");
    }
    put_c(&o, "],\"components\":[");
    for (uint32_t i = 0; i < api->components.count; i++) {
        const fx_scripting_component *c = AT(api->components, fx_scripting_component, i);
        if (i) put(&o, ",", 1);
        put_head(&o, c->name, c->doc);
        put_c(&o, ",\"type\":");
        put_type_name(&o, c->type);
        put(&o, "}", 1);
        meet(&types, c->type);
    }
    put_c(&o, "],\"events\":[");
    for (uint32_t i = 0; i < api->events.count; i++) {
        const fx_scripting_event *e = AT(api->events, fx_scripting_event, i);
        if (i) put(&o, ",", 1);
        put_head(&o, e->name, e->doc);
        put_c(&o, ",\"payload\":");
        put_type_name(&o, e->payload);
        put(&o, "}", 1);
        meet(&types, e->payload);
    }
    put_c(&o, "],\"hooks\":[");
    for (uint32_t i = 0; i < api->hooks.count; i++) {
        const fx_scripting_hook *h = AT(api->hooks, fx_scripting_hook, i);
        if (i) put(&o, ",", 1);
        put_head(&o, h->name, h->doc);
        put(&o, ",", 1);
        put_params(&o, h->type, 0);
        put(&o, "}", 1);
        meet(&types, h->type);
    }
    put_c(&o, "],\"types\":[");
    for (uint32_t i = 0, n = 0; i < types.count; i++) {
        /* A function's type is said where it is used. */
        if (fx_reflect_type_kind(types.items[i]) == FX_REFLECT_FUNCTION) continue;
        if (n++) put(&o, ",", 1);
        put_type(&o, types.items[i]);
    }
    put_c(&o, "]}");
    free(types.items);
    if (o.capacity) o.buffer[o.len < o.capacity ? o.len : o.capacity - 1] = 0;
    return types.failed ? 0 : o.len;
}

uint64_t fx_scripting_api_fingerprint(const fx_scripting_api *api) {
    size_t n = fx_scripting_api_describe(api, NULL, 0);
    char *text = malloc(n + 1);
    if (!text) return 0;
    fx_scripting_api_describe(api, text, n + 1);
    uint64_t h = fx_hash_xx64(text, n, 0);
    free(text);
    return h;
}
