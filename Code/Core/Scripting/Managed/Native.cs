// SPDX-License-Identifier: MIT OR Apache-2.0
// fluxion_scripting.h as C# sees it: the structs laid out as C lays them out,
// and the calls.
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;

namespace Fluxion.Scripting;

internal static unsafe partial class Native
{
    const string Lib = "fluxion_scripting";

    [StructLayout(LayoutKind.Sequential)]
    internal struct Text8
    {
        public byte* ptr;
        public nuint len;
        public readonly override string ToString() => ptr == null ? "" : System.Text.Encoding.UTF8.GetString(ptr, (int)len);
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct fx_scripting_error
    {
        public int code;
        public uint line, column;
        public Text8 file, message;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct fx_reflect_method
    {
        public Text8 name;
        public void* type;
        public void* invoke;
        public void* context;
        public uint flags;
        public void* attributes;
        public nuint attribute_count;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct fx_scripting_function
    {
        public fx_reflect_method method;
        public Text8 name, doc;
        public uint owner, flags;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct fx_scripting_function_desc
    {
        public byte* name, doc;
        public void** @params;
        public byte** param_names;
        public void** param_defaults;
        public nuint param_count;
        public void* result;
        public void* invoke;
        public void* context;
        public uint flags;
        public void* attributes;
        public nuint attribute_count;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct fx_scripting_class_desc
    {
        public byte* name, doc;
        public void* type;
        public uint @base;
        public fx_scripting_function_desc* methods;
        public nuint method_count;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct fx_scripting_class
    {
        public Text8 name, doc;
        public void* type;
        public uint @base, first_method, method_count;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct fx_scripting_component_ops
    {
        public void* get, add, remove;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct fx_scripting_component_desc
    {
        public byte* name, doc;
        public void* type;
        public fx_scripting_component_ops* ops;
        public void* context;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct fx_scripting_component
    {
        public Text8 name, doc;
        public void* type;
        public fx_scripting_component_ops ops;
        public void* context;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct fx_scripting_event_desc
    {
        public byte* name, doc;
        public void* payload;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct fx_scripting_named
    {
        public Text8 name, doc;
        public void* type;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct fx_scripting_hook_desc
    {
        public byte* name, doc;
        public void** @params;
        public byte** param_names;
        public nuint param_count;
        public void* result;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct fx_scripting_slot
    {
        public void* @object;
        public uint generation, class_id;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct fx_scripting_handles
    {
        public fx_scripting_slot* slots;
        public uint count, capacity, free_head, live;
        public void* api;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct fx_scripting_runtime_desc
    {
        public byte* name;
        public byte** extensions;
        public nuint extension_count;
        public void* context;
        public void* load, unload, find, migrate, activate;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct fx_scripting_diagnostic
    {
        public int severity;
        public uint line, column;
        public Text8 file, message;
        public int code;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct fx_scripting_module_info
    {
        public Text8 path;
        public uint runtime, version;
        public void* unit;
        public nuint diagnostic_count;
    }

    [LibraryImport(Lib), UnmanagedCallConv(CallConvs = [typeof(CallConvCdecl), typeof(CallConvSuppressGCTransition)])]
    internal static partial uint fx_scripting_abi_version();

    // Errors
    [LibraryImport(Lib)] internal static partial void fx_scripting_raise(int code, byte* message, nuint len);
    [LibraryImport(Lib)] internal static partial void fx_scripting_raise_at(int code, byte* file, nuint file_len, uint line, uint column, byte* message, nuint len);
    [LibraryImport(Lib), UnmanagedCallConv(CallConvs = [typeof(CallConvCdecl), typeof(CallConvSuppressGCTransition)])]
    internal static partial byte fx_scripting_raised();
    [LibraryImport(Lib)] internal static partial byte fx_scripting_take_error(fx_scripting_error* error);

    // The API
    [LibraryImport(Lib)] internal static partial int fx_scripting_api_create(void* types, void** api);
    [LibraryImport(Lib)] internal static partial void fx_scripting_api_destroy(void* api);
    [LibraryImport(Lib)] internal static partial int fx_scripting_api_add_function(void* api, fx_scripting_function_desc* desc, uint* id);
    [LibraryImport(Lib)] internal static partial int fx_scripting_api_replace_function(void* api, fx_scripting_function_desc* desc, uint* id);
    [LibraryImport(Lib)] internal static partial int fx_scripting_api_add_method(void* api, uint classId, fx_scripting_function_desc* desc, uint* id);
    [LibraryImport(Lib)] internal static partial int fx_scripting_api_replace_class(void* api, fx_scripting_class_desc* desc, uint* id);
    [LibraryImport(Lib)] internal static partial int fx_scripting_api_replace_component(void* api, fx_scripting_component_desc* desc, uint* id);
    [LibraryImport(Lib)] internal static partial int fx_scripting_api_replace_event(void* api, fx_scripting_event_desc* desc, uint* id);
    [LibraryImport(Lib)] internal static partial int fx_scripting_api_replace_hook(void* api, fx_scripting_hook_desc* desc, uint* id);
    [LibraryImport(Lib)] internal static partial int fx_scripting_api_add_class(void* api, fx_scripting_class_desc* desc, uint* id);
    [LibraryImport(Lib)] internal static partial int fx_scripting_api_add_component(void* api, fx_scripting_component_desc* desc, uint* id);
    [LibraryImport(Lib)] internal static partial int fx_scripting_api_add_event(void* api, fx_scripting_event_desc* desc, uint* id);
    [LibraryImport(Lib)] internal static partial int fx_scripting_api_add_hook(void* api, fx_scripting_hook_desc* desc, uint* id);
    [LibraryImport(Lib)] internal static partial uint fx_scripting_api_function(void* api, byte* name, nuint len);
    [LibraryImport(Lib)] internal static partial uint fx_scripting_api_method(void* api, uint class_id, byte* name, nuint len);
    [LibraryImport(Lib)] internal static partial uint fx_scripting_api_class(void* api, byte* name, nuint len);
    [LibraryImport(Lib)] internal static partial uint fx_scripting_api_component(void* api, byte* name, nuint len);
    [LibraryImport(Lib)] internal static partial uint fx_scripting_api_event(void* api, byte* name, nuint len);
    [LibraryImport(Lib)] internal static partial uint fx_scripting_api_hook(void* api, byte* name, nuint len);
    [LibraryImport(Lib)] internal static partial uint fx_scripting_api_function_count(void* api);
    [LibraryImport(Lib)] internal static partial fx_scripting_function* fx_scripting_api_function_at(void* api, uint id);
    [LibraryImport(Lib)] internal static partial uint fx_scripting_api_class_count(void* api);
    [LibraryImport(Lib)] internal static partial fx_scripting_class* fx_scripting_api_class_at(void* api, uint id);
    [LibraryImport(Lib)] internal static partial uint fx_scripting_api_component_count(void* api);
    [LibraryImport(Lib)] internal static partial fx_scripting_component* fx_scripting_api_component_at(void* api, uint id);
    [LibraryImport(Lib)] internal static partial uint fx_scripting_api_event_count(void* api);
    [LibraryImport(Lib)] internal static partial fx_scripting_named* fx_scripting_api_event_at(void* api, uint id);
    [LibraryImport(Lib)] internal static partial uint fx_scripting_api_hook_count(void* api);
    [LibraryImport(Lib)] internal static partial fx_scripting_named* fx_scripting_api_hook_at(void* api, uint id);
    [LibraryImport(Lib)] internal static partial byte fx_scripting_api_class_is(void* api, uint class_id, uint @base);
    [LibraryImport(Lib)] internal static partial int fx_scripting_call(void* api, uint function, void** args, void* result);
    [LibraryImport(Lib)] internal static partial int fx_scripting_call_values(void* api, uint function, void* args, nuint count, void* result);
    [LibraryImport(Lib)] internal static partial nuint fx_scripting_api_describe(void* api, byte* buffer, nuint capacity);
    [LibraryImport(Lib)] internal static partial ulong fx_scripting_api_fingerprint(void* api);

    // Handles
    [LibraryImport(Lib)] internal static partial int fx_scripting_handles_create(void* api, fx_scripting_handles** handles);
    [LibraryImport(Lib)] internal static partial void fx_scripting_handles_destroy(fx_scripting_handles* handles);
    [LibraryImport(Lib)] internal static partial int fx_scripting_handle_create(fx_scripting_handles* handles, uint class_id, void* obj, ulong* handle);
    [LibraryImport(Lib)] internal static partial byte fx_scripting_handle_destroy(fx_scripting_handles* handles, ulong handle);
    [LibraryImport(Lib)] internal static partial byte fx_scripting_handle_move(fx_scripting_handles* handles, ulong handle, void* obj);
    [LibraryImport(Lib), UnmanagedCallConv(CallConvs = [typeof(CallConvCdecl), typeof(CallConvSuppressGCTransition)])]
    internal static partial void* fx_scripting_handle_get_slow(fx_scripting_handles* handles, ulong handle, uint class_id);

    // Events
    [LibraryImport(Lib)] internal static partial int fx_scripting_events_create(void* api, void** events);
    [LibraryImport(Lib)] internal static partial void fx_scripting_events_destroy(void* events);
    [LibraryImport(Lib)] internal static partial int fx_scripting_subscribe(void* events, uint @event, void* fn, void* context, ulong owner, ulong* subscription);
    [LibraryImport(Lib)] internal static partial byte fx_scripting_unsubscribe(void* events, ulong subscription);
    [LibraryImport(Lib)] internal static partial nuint fx_scripting_unsubscribe_owner(void* events, ulong owner);
    [LibraryImport(Lib)] internal static partial void fx_scripting_emit(void* events, uint @event, void* payload);
    [LibraryImport(Lib)] internal static partial int fx_scripting_post(void* events, uint @event, void* payload);
    [LibraryImport(Lib)] internal static partial nuint fx_scripting_flush(void* events);
    [LibraryImport(Lib)] internal static partial nuint fx_scripting_listener_count(void* events, uint @event);

    // The host
    [LibraryImport(Lib)] internal static partial int fx_scripting_host_create(void* api, void* events, void** host);
    [LibraryImport(Lib)] internal static partial void fx_scripting_host_destroy(void* host);
    [LibraryImport(Lib)] internal static partial int fx_scripting_host_add_runtime(void* host, fx_scripting_runtime_desc* desc, uint* id);
    [LibraryImport(Lib)] internal static partial uint fx_scripting_host_runtime_for(void* host, byte* path, nuint len);
    [LibraryImport(Lib)] internal static partial int fx_scripting_host_load(void* host, byte* path, nuint path_len, void* source, nuint len, ulong* module);
    [LibraryImport(Lib)] internal static partial int fx_scripting_host_reload(void* host, ulong module, void* source, nuint len);
    [LibraryImport(Lib)] internal static partial byte fx_scripting_host_unload(void* host, ulong module);
    [LibraryImport(Lib)] internal static partial ulong fx_scripting_host_find(void* host, byte* path, nuint len);
    [LibraryImport(Lib)] internal static partial byte fx_scripting_host_module_info(void* host, ulong module, fx_scripting_module_info* info);
    [LibraryImport(Lib)] internal static partial void fx_scripting_host_on_reload(void* host, void* fn, void* context);
    [LibraryImport(Lib)] internal static partial byte fx_scripting_host_has_hook(void* host, ulong module, uint hook);
    [LibraryImport(Lib)] internal static partial int fx_scripting_host_call_hook(void* host, ulong module, uint hook, void* instance, void** args, void* result);
    [LibraryImport(Lib)] internal static partial int fx_scripting_host_call_hook_all(void* host, ulong module, uint hook, void** instances, nuint count, void** args);
    [LibraryImport(Lib)] internal static partial int fx_scripting_host_entry(void* host, ulong module, byte* name, nuint len, ScriptEntry* entry);
    [LibraryImport(Lib)] internal static partial void fx_scripting_report(void* host, ulong module, fx_scripting_diagnostic* diagnostic);
    [LibraryImport(Lib)] internal static partial void fx_scripting_host_on_report(void* host, void* fn, void* context);
    [LibraryImport(Lib)] internal static partial nuint fx_scripting_host_diagnostic_count(void* host, ulong module);
    [LibraryImport(Lib)] internal static partial fx_scripting_diagnostic* fx_scripting_host_diagnostic_at(void* host, ulong module, nuint index);
}
