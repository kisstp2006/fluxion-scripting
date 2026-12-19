// SPDX-License-Identifier: MIT OR Apache-2.0
<*
 Fluxion Scripting for C3: what an engine gives its scripts, handles to
 engine objects, events, and a host running every language's modules with
 hot reload and diagnostics, through the C core
 (Code/Core/Scripting/fluxion_scripting.h). Link fluxion_scripting_static
 with fluxion_reflect_static and fluxion_json_static, or the shared library.

 ```c3
 import fluxion::core::scripting, fluxion::foundation::reflect;

 Api api = scripting::create(types)!;
 defer api.free();
 uint add = api.add_function("math.add", &add, f32, { f32, f32 })!;
 float a = 1, b = 2, sum;
 api.call(add, { &a, &b }, &sum)!;
 ```

 Every fallible function returns an Optional whose excuse names the
 fx_scripting_status the C core gave: `scripting::RAISED` and the rest. A
 load that fails is LOAD_FAILED with its module made all the same.
*>
module fluxion::core::scripting;
import fluxion::foundation::reflect;

const uint ABI_VERSION = 1;
const uint NONE = 0xFFFF_FFFF;

enum Severity : CInt
{
	INFO, WARNING, ERROR,
}

typedef Api = void*;
typedef Events = void*;
typedef Host = void*;

alias EventFn = fn void(void* context, uint event, void* payload);
alias EntryFn = fn void(void* context, void* instance, void** args, void* result);
alias ComponentGetFn = fn void*(void* context, ulong entity);
alias ComponentRemoveFn = fn bool(void* context, ulong entity);
alias LoadFn = fn bool(void* context, Host host, ulong mod, Str path, void* source, usz len, void** unit);
alias UnloadFn = fn void(void* context, void* unit);
alias FindFn = fn bool(void* context, void* unit, Str name, Type type, Entry* out);
alias MigrateFn = fn void(void* context, void* old_unit, void* new_unit);
alias ActivateFn = fn void(void* context, Host host, ulong mod, void* unit);
alias ReloadFn = fn void(void* context, ulong mod, bool loaded);
alias SinkFn = fn void(void* context, ulong mod, Diagnostic* diagnostic);

struct Error
{
	CInt code;
	uint line, column;
	Str file;
	Str message;
}

struct Function
{
	Method method;
	Str name;
	Str doc;
	uint owner;
	uint flags;
}

struct FunctionDesc
{
	ZString name;
	ZString doc;
	Type* params;
	ZString* param_names;
	void** param_defaults;
	usz param_count;
	Type result;
	InvokeFn invoke;
	void* context;
	uint flags;
	Attribute* attributes;
	usz attribute_count;
}

struct ClassDesc
{
	ZString name;
	ZString doc;
	Type type;
	uint base;
	FunctionDesc* methods;
	usz method_count;
}

struct ComponentOps
{
	ComponentGetFn get;
	ComponentGetFn add;
	ComponentRemoveFn remove;
}

struct ComponentDesc
{
	ZString name;
	ZString doc;
	Type type;
	ComponentOps* ops;
	void* context;
}

struct EventDesc
{
	ZString name;
	ZString doc;
	Type payload;
}

struct HookDesc
{
	ZString name;
	ZString doc;
	Type* params;
	ZString* param_names;
	usz param_count;
	Type result;
}

struct Slot
{
	void* object;
	uint generation;
	uint class_id;
}

struct Handles
{
	Slot* slots;
	uint count, capacity, free_head, live;
	Api api;
}

struct Entry
{
	EntryFn call;
	void* context;
}

struct Diagnostic
{
	Severity severity;
	uint line, column;
	Str file;
	Str message;
	CInt code;
}

struct RuntimeDesc
{
	ZString name;
	ZString* extensions;
	usz extension_count;
	void* context;
	LoadFn load;
	UnloadFn unload;
	FindFn find;
	MigrateFn migrate;
	ActivateFn activate;
}

struct ModuleInfo
{
	Str path;
	uint runtime, version;
	void* unit;
	usz diagnostic_count;
}

extern fn uint fx_scripting_abi_version();
extern fn void fx_scripting_raise(CInt code, char* message, usz len);
extern fn void fx_scripting_raise_at(CInt code, char* file, usz file_len, uint line, uint column, char* message, usz len);
extern fn bool fx_scripting_raised();
extern fn bool fx_scripting_take_error(Error* out);

extern fn CInt fx_scripting_api_create(Registry types, Api* out);
extern fn void fx_scripting_api_destroy(Api api);
extern fn CInt fx_scripting_api_add_function(Api api, FunctionDesc* desc, uint* id);
extern fn CInt fx_scripting_api_add_class(Api api, ClassDesc* desc, uint* id);
extern fn CInt fx_scripting_api_add_component(Api api, ComponentDesc* desc, uint* id);
extern fn CInt fx_scripting_api_add_event(Api api, EventDesc* desc, uint* id);
extern fn CInt fx_scripting_api_add_hook(Api api, HookDesc* desc, uint* id);
extern fn CInt fx_scripting_api_replace_function(Api api, FunctionDesc* desc, uint* id);
extern fn CInt fx_scripting_api_add_method(Api api, uint class_id, FunctionDesc* desc, uint* id);
extern fn CInt fx_scripting_api_replace_class(Api api, ClassDesc* desc, uint* id);
extern fn CInt fx_scripting_api_replace_component(Api api, ComponentDesc* desc, uint* id);
extern fn CInt fx_scripting_api_replace_event(Api api, EventDesc* desc, uint* id);
extern fn CInt fx_scripting_api_replace_hook(Api api, HookDesc* desc, uint* id);
extern fn uint fx_scripting_api_function(Api api, char* name, usz len);
extern fn uint fx_scripting_api_method(Api api, uint class_id, char* name, usz len);
extern fn uint fx_scripting_api_class(Api api, char* name, usz len);
extern fn uint fx_scripting_api_component(Api api, char* name, usz len);
extern fn uint fx_scripting_api_event(Api api, char* name, usz len);
extern fn uint fx_scripting_api_hook(Api api, char* name, usz len);
extern fn uint fx_scripting_api_function_count(Api api);
extern fn Function* fx_scripting_api_function_at(Api api, uint id);
extern fn bool fx_scripting_api_class_is(Api api, uint class_id, uint base);
extern fn CInt fx_scripting_call(Api api, uint function, void** args, void* result);
extern fn CInt fx_scripting_call_values(Api api, uint function, Value* args, usz count, Value* result);
extern fn usz fx_scripting_api_describe(Api api, char* buffer, usz capacity);
extern fn ulong fx_scripting_api_fingerprint(Api api);

extern fn CInt fx_scripting_handles_create(Api api, Handles** out);
extern fn void fx_scripting_handles_destroy(Handles* handles);
extern fn CInt fx_scripting_handle_create(Handles* handles, uint class_id, void* target, ulong* out);
extern fn bool fx_scripting_handle_destroy(Handles* handles, ulong handle);
extern fn bool fx_scripting_handle_move(Handles* handles, ulong handle, void* target);
extern fn void* fx_scripting_handle_get_slow(Handles* handles, ulong handle, uint class_id);

extern fn CInt fx_scripting_events_create(Api api, Events* out);
extern fn void fx_scripting_events_destroy(Events events);
extern fn CInt fx_scripting_subscribe(Events events, uint event, EventFn fn_, void* context, ulong owner, ulong* out);
extern fn bool fx_scripting_unsubscribe(Events events, ulong subscription);
extern fn usz fx_scripting_unsubscribe_owner(Events events, ulong owner);
extern fn void fx_scripting_emit(Events events, uint event, void* payload);
extern fn CInt fx_scripting_post(Events events, uint event, void* payload);
extern fn usz fx_scripting_flush(Events events);
extern fn usz fx_scripting_listener_count(Events events, uint event);

extern fn CInt fx_scripting_host_create(Api api, Events events, Host* out);
extern fn void fx_scripting_host_destroy(Host host);
extern fn CInt fx_scripting_host_add_runtime(Host host, RuntimeDesc* desc, uint* id);
extern fn uint fx_scripting_host_runtime_for(Host host, char* path, usz len);
extern fn CInt fx_scripting_host_load(Host host, char* path, usz path_len, void* source, usz len, ulong* out);
extern fn CInt fx_scripting_host_reload(Host host, ulong mod, void* source, usz len);
extern fn bool fx_scripting_host_unload(Host host, ulong mod);
extern fn ulong fx_scripting_host_find(Host host, char* path, usz len);
extern fn bool fx_scripting_host_module_info(Host host, ulong mod, ModuleInfo* out);
extern fn void fx_scripting_host_on_reload(Host host, ReloadFn fn_, void* context);
extern fn bool fx_scripting_host_has_hook(Host host, ulong mod, uint hook);
extern fn CInt fx_scripting_host_call_hook(Host host, ulong mod, uint hook, void* instance, void** args, void* result);
extern fn CInt fx_scripting_host_call_hook_all(Host host, ulong mod, uint hook, void** instances, usz count, void** args);
extern fn CInt fx_scripting_host_entry(Host host, ulong mod, char* name, usz len, Entry* out);
extern fn void fx_scripting_report(Host host, ulong mod, Diagnostic* diagnostic);
extern fn void fx_scripting_host_on_report(Host host, SinkFn fn_, void* context);
extern fn usz fx_scripting_host_diagnostic_count(Host host, ulong mod);
extern fn Diagnostic* fx_scripting_host_diagnostic_at(Host host, ulong mod, usz index);

// ------------------------------------------------------------------ status

excuse
{
	OUT_OF_MEMORY,
	NAME_TAKEN,
	NOT_FOUND,
	INVALID_ARGUMENT,
	ARGUMENT_COUNT,
	STALE_HANDLE,
	NO_RUNTIME,
	LOAD_FAILED,
	RAISED,
	NO_CODE,
}

<*
 The excuse for a non-zero fx_scripting_status.
*>
fn fault status_fault(CInt status)
{
	switch (status)
	{
		case 1: return OUT_OF_MEMORY;
		case 2: return NAME_TAKEN;
		case 3: return NOT_FOUND;
		case 5: return ARGUMENT_COUNT;
		case 6: return STALE_HANDLE;
		case 7: return NO_RUNTIME;
		case 8: return LOAD_FAILED;
		case 9: return RAISED;
		case 10: return NO_CODE;
		default: return INVALID_ARGUMENT;
	}
}

macro void? check(CInt status) @local
{
	if (status != 0) return status_fault(status)~;
}

macro uint? found(uint id) @local
{
	if (id == NONE) return NOT_FOUND~;
	return id;
}

fn uint abi_version() => fx_scripting_abi_version();

// ------------------------------------------------------------------ errors

<*
 From inside a call: it failed, and why.
*>
fn void raise(CInt code, String message) => fx_scripting_raise(code, message.ptr, message.len);
fn void raise_at(CInt code, String file, uint line, uint column, String message)
	=> fx_scripting_raise_at(code, file.ptr, file.len, line, column, message.ptr, message.len);
fn bool raised() => fx_scripting_raised();

<*
 The error raised on this thread, cleared; NOT_FOUND if there is none.
*>
fn Error? take_error()
{
	Error e;
	if (!fx_scripting_take_error(&e)) return NOT_FOUND~;
	return e;
}

// ------------------------------------------------------------------ the API

fn Api? create(Registry types)
{
	Api a;
	check(fx_scripting_api_create(types, &a))!;
	return a;
}

fn void Api.free(self) => fx_scripting_api_destroy(self);

<*
 A function's description, for add_function and a class's methods.
*>
fn FunctionDesc function(ZString name, InvokeFn invoke, Type result, Type[] params = {}, ZString[] names = {}, ZString doc = null, void* context = null)
{
	return { .name = name, .doc = doc, .params = params.ptr, .param_names = names.len ? names.ptr : null, .param_count = params.len,
	         .result = result, .invoke = invoke, .context = context };
}

fn uint? Api.add_function(self, FunctionDesc desc)
{
	uint id;
	check(fx_scripting_api_add_function(self, &desc, &id))!;
	return id;
}

<* A function, or a method by its "Class.method" name, given another signature, call, doc and flags in place. *>
fn uint? Api.replace_function(self, FunctionDesc desc)
{
	uint id;
	check(fx_scripting_api_replace_function(self, &desc, &id))!;
	return id;
}

<* A method more for a class added before, named "Class.method" in the core. *>
fn uint? Api.add_method(self, uint class_id, FunctionDesc desc)
{
	uint id;
	check(fx_scripting_api_add_method(self, class_id, &desc, &id))!;
	return id;
}

<* A class given again in place, its id kept: its record, base and doc; its methods are left as they are. *>
fn uint? Api.replace_class(self, ZString name, Type type, uint base = NONE, ZString doc = null)
{
	ClassDesc d = { .name = name, .doc = doc, .type = type, .base = base };
	uint id;
	check(fx_scripting_api_replace_class(self, &d, &id))!;
	return id;
}

<* A component given again in place, its id kept: its record, calls, context and doc. *>
fn uint? Api.replace_component(self, ZString name, Type type, ComponentOps* ops, void* context = null, ZString doc = null)
{
	ComponentDesc d = { .name = name, .doc = doc, .type = type, .ops = ops, .context = context };
	uint id;
	check(fx_scripting_api_replace_component(self, &d, &id))!;
	return id;
}

<* An event given again in place, its id kept: its payload and doc. Posts still queued carry the older payload. *>
fn uint? Api.replace_event(self, ZString name, Type payload = (Type)null, ZString doc = null)
{
	EventDesc d = { .name = name, .doc = doc, .payload = payload };
	uint id;
	check(fx_scripting_api_replace_event(self, &d, &id))!;
	return id;
}

<* A hook given again in place, its id kept: its signature and doc. *>
fn uint? Api.replace_hook(self, ZString name, Type[] params = {}, ZString[] names = {}, Type result = (Type)null, ZString doc = null)
{
	HookDesc d = { .name = name, .doc = doc, .params = params.ptr, .param_names = names.len ? names.ptr : null,
	               .param_count = params.len, .result = result };
	uint id;
	check(fx_scripting_api_replace_hook(self, &d, &id))!;
	return id;
}

fn uint? Api.add_class(self, ZString name, Type type, uint base = NONE, FunctionDesc[] methods = {}, ZString doc = null)
{
	ClassDesc d = { .name = name, .doc = doc, .type = type, .base = base, .methods = methods.ptr, .method_count = methods.len };
	uint id;
	check(fx_scripting_api_add_class(self, &d, &id))!;
	return id;
}

fn uint? Api.add_component(self, ZString name, Type type, ComponentOps* ops, void* context = null, ZString doc = null)
{
	ComponentDesc d = { .name = name, .doc = doc, .type = type, .ops = ops, .context = context };
	uint id;
	check(fx_scripting_api_add_component(self, &d, &id))!;
	return id;
}

fn uint? Api.add_event(self, ZString name, Type payload = (Type)null, ZString doc = null)
{
	EventDesc d = { .name = name, .doc = doc, .payload = payload };
	uint id;
	check(fx_scripting_api_add_event(self, &d, &id))!;
	return id;
}

fn uint? Api.add_hook(self, ZString name, Type[] params = {}, ZString[] names = {}, Type result = (Type)null, ZString doc = null)
{
	HookDesc d = { .name = name, .doc = doc, .params = params.ptr, .param_names = names.len ? names.ptr : null,
	               .param_count = params.len, .result = result };
	uint id;
	check(fx_scripting_api_add_hook(self, &d, &id))!;
	return id;
}

fn uint? Api.function(self, String name) => found(fx_scripting_api_function(self, name.ptr, name.len));
fn uint? Api.method(self, uint class_id, String name) => found(fx_scripting_api_method(self, class_id, name.ptr, name.len));
fn uint? Api.class(self, String name) => found(fx_scripting_api_class(self, name.ptr, name.len));
fn uint? Api.component(self, String name) => found(fx_scripting_api_component(self, name.ptr, name.len));
fn uint? Api.event(self, String name) => found(fx_scripting_api_event(self, name.ptr, name.len));
fn uint? Api.hook(self, String name) => found(fx_scripting_api_hook(self, name.ptr, name.len));
fn Function* Api.function_at(self, uint id) => fx_scripting_api_function_at(self, id);
fn bool Api.class_is(self, uint class_id, uint base) => fx_scripting_api_class_is(self, class_id, base);

<*
 A function by id, args already of its parameters' types: RAISED if it raised.
*>
fn void? Api.call(self, uint function, void*[] args, void* result = null) => check(fx_scripting_call(self, function, args.ptr, result));

<*
 The same with the arguments converted to the parameters' types.
*>
fn void? Api.call_values(self, uint function, Value[] args, Value* result = null)
	=> check(fx_scripting_call_values(self, function, args.ptr, args.len, result));

<*
 The API as JSON, in buffer; cut short if it does not fit.
*>
fn String Api.describe(self, char[] buffer)
{
	usz n = fx_scripting_api_describe(self, buffer.ptr, buffer.len);
	return (String)buffer[:n < buffer.len ? n : buffer.len > 0 ? buffer.len - 1 : 0];
}

fn ulong Api.fingerprint(self) => fx_scripting_api_fingerprint(self);

// ------------------------------------------------------------------ handles

fn Handles*? handles(Api api = (Api)null)
{
	Handles* h;
	check(fx_scripting_handles_create(api, &h))!;
	return h;
}

fn void Handles.free(&self) => fx_scripting_handles_destroy(self);

fn ulong? Handles.create(&self, uint class_id, void* target)
{
	ulong h;
	check(fx_scripting_handle_create(self, class_id, target, &h))!;
	return h;
}

fn bool Handles.destroy(&self, ulong handle) => fx_scripting_handle_destroy(self, handle);
fn bool Handles.move(&self, ulong handle, void* target) => fx_scripting_handle_move(self, handle, target);

<*
 The object, if the handle is live and of the class or one extending it.
*>
macro void* Handles.get(&self, ulong handle, uint class_id)
{
	uint index = (uint)handle;
	if (index < self.count)
	{
		Slot* s = &self.slots[index];
		if (s.generation == (uint)(handle >> 32) && s.class_id == class_id) return s.object;
	}
	return fx_scripting_handle_get_slow(self, handle, class_id);
}

// ------------------------------------------------------------------ events

fn Events? events(Api api)
{
	Events e;
	check(fx_scripting_events_create(api, &e))!;
	return e;
}

fn void Events.free(self) => fx_scripting_events_destroy(self);

fn ulong? Events.subscribe(self, uint event, EventFn listener, void* context = null, ulong owner = 0)
{
	ulong s;
	check(fx_scripting_subscribe(self, event, listener, context, owner, &s))!;
	return s;
}

fn bool Events.unsubscribe(self, ulong subscription) => fx_scripting_unsubscribe(self, subscription);
fn usz Events.unsubscribe_owner(self, ulong owner) => fx_scripting_unsubscribe_owner(self, owner);
fn void Events.emit(self, uint event, void* payload = null) => fx_scripting_emit(self, event, payload);
fn void? Events.post(self, uint event, void* payload = null) => check(fx_scripting_post(self, event, payload));
fn usz Events.flush(self) => fx_scripting_flush(self);
fn usz Events.listener_count(self, uint event) => fx_scripting_listener_count(self, event);

// ------------------------------------------------------------------ the host

fn Host? host(Api api, Events events = (Events)null)
{
	Host h;
	check(fx_scripting_host_create(api, events, &h))!;
	return h;
}

fn void Host.free(self) => fx_scripting_host_destroy(self);

fn uint? Host.add_runtime(self, RuntimeDesc desc)
{
	uint id;
	check(fx_scripting_host_add_runtime(self, &desc, &id))!;
	return id;
}

fn uint? Host.runtime_for(self, String path) => found(fx_scripting_host_runtime_for(self, path.ptr, path.len));

<*
 A module from source, by the runtime its path's ending names. LOAD_FAILED
 still makes the module, in *out, with no code and the diagnostics of why.
*>
fn void? Host.load(self, String path, char[] source, ulong* out)
	=> check(fx_scripting_host_load(self, path.ptr, path.len, source.ptr, source.len, out));

<*
 New source for a module: if it does not load, the old code runs on.
*>
fn void? Host.reload(self, ulong mod, char[] source) => check(fx_scripting_host_reload(self, mod, source.ptr, source.len));
fn bool Host.unload(self, ulong mod) => fx_scripting_host_unload(self, mod);
fn ulong Host.find(self, String path) => fx_scripting_host_find(self, path.ptr, path.len);

fn ModuleInfo? Host.info(self, ulong mod)
{
	ModuleInfo i;
	if (!fx_scripting_host_module_info(self, mod, &i)) return NOT_FOUND~;
	return i;
}

fn void Host.on_reload(self, ReloadFn listener, void* context = null) => fx_scripting_host_on_reload(self, listener, context);
fn void Host.on_report(self, SinkFn sink, void* context = null) => fx_scripting_host_on_report(self, sink, context);
fn bool Host.has_hook(self, ulong mod, uint hook) => fx_scripting_host_has_hook(self, mod, hook);

fn void? Host.call_hook(self, ulong mod, uint hook, void* instance, void*[] args = {}, void* result = null)
	=> check(fx_scripting_host_call_hook(self, mod, hook, instance, args.ptr, result));
fn void? Host.call_hook_all(self, ulong mod, uint hook, void*[] instances, void*[] args = {})
	=> check(fx_scripting_host_call_hook_all(self, mod, hook, instances.ptr, instances.len, args.ptr));

fn Entry? Host.entry(self, ulong mod, String name)
{
	Entry e;
	check(fx_scripting_host_entry(self, mod, name.ptr, name.len, &e))!;
	return e;
}

fn void Host.report(self, ulong mod, Severity severity, String message, String file = "", uint line = 0, uint column = 0, CInt code = 0)
{
	Diagnostic d = { severity, line, column, { file.ptr, file.len }, { message.ptr, message.len }, code };
	fx_scripting_report(self, mod, &d);
}

fn usz Host.diagnostic_count(self, ulong mod) => fx_scripting_host_diagnostic_count(self, mod);
fn Diagnostic* Host.diagnostic_at(self, ulong mod, usz index) => fx_scripting_host_diagnostic_at(self, mod, index);
