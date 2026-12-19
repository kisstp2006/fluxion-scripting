// SPDX-License-Identifier: MIT OR Apache-2.0
// Fluxion Scripting from C#: what the engine gives its scripts (ScriptApi),
// handles to engine objects (ScriptHandles), events (ScriptEvents), and the
// host that runs every language's modules (ScriptHost), a C# runtime among
// them (IScriptRuntime). Over the C core: one description for every
// language.
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Text;
using Fluxion.Reflect;
using static Fluxion.Scripting.Native;

namespace Fluxion.Scripting;

public enum ScriptingStatus { Ok, OutOfMemory, NameTaken, NotFound, InvalidArgument, ArgumentCount, StaleHandle, NoRuntime, LoadFailed, Raised, NoCode }

public enum Severity { Info, Warning, Error }

public sealed class ScriptingException(ScriptingStatus status, string message) : Exception(message)
{
    public ScriptingStatus Status { get; } = status;
}

/// <summary>An error a call raised: the raiser's code, where, and why.</summary>
public readonly record struct ScriptError(int Code, string Message, string File, uint Line, uint Column);

/// <summary>What went wrong where, kept with a module.</summary>
public readonly record struct Diagnostic(Severity Severity, string Message, string File, uint Line, uint Column, int Code);

/// <summary>A script's function as the engine holds it: a hook, a method an event names.</summary>
[StructLayout(LayoutKind.Sequential)]
public readonly unsafe struct ScriptEntry(delegate* unmanaged[Cdecl]<void*, void*, void**, void*, void> call, void* context)
{
    public readonly delegate* unmanaged[Cdecl]<void*, void*, void**, void*, void> Call = call;
    public readonly void* Context = context;
    public bool IsNull => Call == null;
}

/// <summary>A function or a method: its name, its parameters' types and names, its result, what calls it.</summary>
/// <param name="flags">The caller's, as fx_scripting_function_desc's: a language layer may read them.</param>
/// <param name="defaults">Each parameter's default as the bytes of its type, or null for one a script must give; the core
/// keeps a copy.</param>
public readonly unsafe struct ScriptFunction(string name, delegate* unmanaged[Cdecl]<void*, void**, void*, void> invoke, ReflectType result,
                                             ReflectType[] @params, string[]? names = null, string? doc = null, void* context = null, uint flags = 0,
                                             byte[]?[]? defaults = null)
{
    public readonly byte[]?[]? Defaults = defaults;
    public readonly string Name = name;
    public readonly delegate* unmanaged[Cdecl]<void*, void**, void*, void> Invoke = invoke;
    public readonly ReflectType Result = result;
    public readonly ReflectType[] Params = @params;
    public readonly string[]? Names = names;
    public readonly string? Doc = doc;
    public readonly void* Context = context;
    public readonly uint Flags = flags;
}

public static unsafe class FluxionScripting
{
    /// <summary>No function, class, component, event, hook or runtime.</summary>
    public const uint None = uint.MaxValue;
    public static uint AbiVersion => fx_scripting_abi_version();

    internal static void Check(int status, string what)
    {
        if (status != 0) throw new ScriptingException((ScriptingStatus)status, $"{what}: {(ScriptingStatus)status}");
    }

    /// <summary>From inside a call the engine made: it failed, and why.</summary>
    public static void Raise(int code, string message)
    {
        var m = Encoding.UTF8.GetBytes(message);
        fixed (byte* p = m) fx_scripting_raise(code, p, (nuint)m.Length);
    }

    public static void RaiseAt(int code, string file, uint line, uint column, string message)
    {
        byte[] f = Encoding.UTF8.GetBytes(file), m = Encoding.UTF8.GetBytes(message);
        fixed (byte* fp = f)
        fixed (byte* mp = m)
            fx_scripting_raise_at(code, fp, (nuint)f.Length, line, column, mp, (nuint)m.Length);
    }

    public static bool Raised => fx_scripting_raised() != 0;

    /// <summary>The error raised on this thread, cleared; null if there is none.</summary>
    public static ScriptError? TakeError()
    {
        fx_scripting_error e;
        if (fx_scripting_take_error(&e) == 0) return null;
        return new(e.code, e.message.ToString(), e.file.ToString(), e.line, e.column);
    }

    internal static ScriptingException Thrown(ScriptingStatus status, string what) =>
        status == ScriptingStatus.Raised && TakeError() is { } e ? new(status, $"{what}: {e.Message}") : new(status, $"{what}: {status}");
}

/// <summary>UTF-8 text and blocks on the native heap for one call, freed after it.</summary>
internal sealed unsafe class NativeText : IDisposable
{
    readonly List<nint> owned = [];

    public byte* Z(string? s)
    {
        if (s == null) return null;
        int n = Encoding.UTF8.GetByteCount(s);
        var p = (byte*)Block(n + 1);
        Encoding.UTF8.GetBytes(s, new Span<byte>(p, n));
        p[n] = 0;
        return p;
    }

    public void* Block(int bytes)
    {
        var p = NativeMemory.AllocZeroed((nuint)Math.Max(bytes, 1));
        owned.Add((nint)p);
        return p;
    }

    public void Dispose()
    {
        foreach (var p in owned) NativeMemory.Free((void*)p);
        owned.Clear();
    }
}

/// <summary>
/// What the engine gives its scripts: functions, classes over handles,
/// components, events and hooks, over a reflection registry that outlives it.
/// </summary>
public sealed unsafe class ScriptApi : IDisposable
{
    internal void* Handle;
    /// <summary>The native object, for a layer built on this one.</summary>
    public nint Pointer => (nint)Handle;
    public Registry Types { get; }

    public ScriptApi(Registry types)
    {
        void* a;
        FluxionScripting.Check(fx_scripting_api_create((void*)types.Pointer, &a), "create the API");
        Handle = a;
        Types = types;
        HandleType = types.Find("fx_scripting_handle");
    }

    public void Dispose()
    {
        if (Handle != null) fx_scripting_api_destroy(Handle);
        Handle = null;
    }

    /// <summary>The type a method takes first: a <see cref="ScriptHandles"/> handle.</summary>
    public ReflectType HandleType { get; }

    static fx_scripting_function_desc Describe(NativeText t, in ScriptFunction f)
    {
        var p = (void**)t.Block(f.Params.Length * sizeof(void*));
        byte** names = f.Names == null ? null : (byte**)t.Block(f.Params.Length * sizeof(void*));
        void** defaults = f.Defaults == null ? null : (void**)t.Block(f.Params.Length * sizeof(void*));
        for (int i = 0; i < f.Params.Length; i++)
        {
            p[i] = (void*)f.Params[i].Pointer;
            if (names != null && i < f.Names!.Length) names[i] = t.Z(f.Names[i]);
            if (defaults != null)
            {
                var given = i < f.Defaults!.Length ? f.Defaults[i] : null;
                defaults[i] = null;
                if (given != null)
                {
                    var copy = (byte*)t.Block(Math.Max(given.Length, 1));
                    given.CopyTo(new Span<byte>(copy, given.Length));
                    defaults[i] = copy;
                }
            }
        }
        return new()
        {
            name = t.Z(f.Name), doc = t.Z(f.Doc), @params = p, param_names = names, param_defaults = defaults, param_count = (nuint)f.Params.Length,
            result = (void*)f.Result.Pointer, invoke = f.Invoke, context = f.Context, flags = f.Flags,
        };
    }

    public uint AddFunction(in ScriptFunction f)
    {
        using var t = new NativeText();
        var d = Describe(t, f);
        uint id;
        FluxionScripting.Check(fx_scripting_api_add_function(Handle, &d, &id), $"add {f.Name}");
        return id;
    }

    /// <summary>A function, or a method by its <c>Class.method</c> name, given another signature, call, doc and flags in
    /// place: its id stays, and what a language layer links by name afterwards finds the newer one. What linked to it
    /// before holds the older call until its layer links it again.</summary>
    public uint ReplaceFunction(in ScriptFunction f)
    {
        using var t = new NativeText();
        var d = Describe(t, f);
        uint id;
        FluxionScripting.Check(fx_scripting_api_replace_function(Handle, &d, &id), $"replace {f.Name}");
        return id;
    }

    /// <summary>A method more for a class added before, named <c>Class.method</c> in the core.</summary>
    public uint AddMethod(uint classId, in ScriptFunction f)
    {
        using var t = new NativeText();
        var d = Describe(t, f);
        uint id;
        FluxionScripting.Check(fx_scripting_api_add_method(Handle, classId, &d, &id), $"add {f.Name}");
        return id;
    }

    /// <summary>A class of engine object held by handle; its methods take the handle first.</summary>
    public uint AddClass(string name, ReflectType type, uint @base = FluxionScripting.None, string? doc = null, params ReadOnlySpan<ScriptFunction> methods) =>
        Class(replace: false, name, type, @base, doc, methods);

    /// <summary>A class given again in place, its id kept: its record, base and doc. Its methods are left as they are:
    /// <see cref="ReplaceFunction"/> or <see cref="AddMethod"/> them by name.</summary>
    public uint ReplaceClass(string name, ReflectType type, uint @base = FluxionScripting.None, string? doc = null) =>
        Class(replace: true, name, type, @base, doc, []);

    private uint Class(bool replace, string name, ReflectType type, uint @base, string? doc, ReadOnlySpan<ScriptFunction> methods)
    {
        using var t = new NativeText();
        var m = (fx_scripting_function_desc*)t.Block(methods.Length * sizeof(fx_scripting_function_desc));
        for (int i = 0; i < methods.Length; i++) m[i] = Describe(t, methods[i]);
        var d = new fx_scripting_class_desc { name = t.Z(name), doc = t.Z(doc), type = (void*)type.Pointer, @base = @base, methods = m, method_count = (nuint)methods.Length };
        uint id;
        FluxionScripting.Check(replace ? fx_scripting_api_replace_class(Handle, &d, &id) : fx_scripting_api_add_class(Handle, &d, &id), Doing(replace, name));
        return id;
    }

    /// <summary>A component reached on an entity's handle through get, add and remove.</summary>
    public uint AddComponent(string name, ReflectType type, delegate* unmanaged[Cdecl]<void*, ulong, void*> get,
                             delegate* unmanaged[Cdecl]<void*, ulong, void*> add, delegate* unmanaged[Cdecl]<void*, ulong, byte> remove,
                             void* context = null, string? doc = null) =>
        Component(replace: false, name, type, get, add, remove, context, doc);

    /// <summary>A component given again in place, its id kept: its record, calls, context and doc.</summary>
    public uint ReplaceComponent(string name, ReflectType type, delegate* unmanaged[Cdecl]<void*, ulong, void*> get,
                                 delegate* unmanaged[Cdecl]<void*, ulong, void*> add, delegate* unmanaged[Cdecl]<void*, ulong, byte> remove,
                                 void* context = null, string? doc = null) =>
        Component(replace: true, name, type, get, add, remove, context, doc);

    private uint Component(bool replace, string name, ReflectType type, delegate* unmanaged[Cdecl]<void*, ulong, void*> get,
                           delegate* unmanaged[Cdecl]<void*, ulong, void*> add, delegate* unmanaged[Cdecl]<void*, ulong, byte> remove,
                           void* context, string? doc)
    {
        using var t = new NativeText();
        var ops = new fx_scripting_component_ops { get = get, add = add, remove = remove };
        var d = new fx_scripting_component_desc { name = t.Z(name), doc = t.Z(doc), type = (void*)type.Pointer, ops = &ops, context = context };
        uint id;
        FluxionScripting.Check(replace ? fx_scripting_api_replace_component(Handle, &d, &id) : fx_scripting_api_add_component(Handle, &d, &id), Doing(replace, name));
        return id;
    }

    public uint AddEvent(string name, ReflectType payload = default, string? doc = null) => Event(replace: false, name, payload, doc);

    /// <summary>An event given again in place, its id kept: its payload and doc. Posts still queued carry the older
    /// payload: flush them first.</summary>
    public uint ReplaceEvent(string name, ReflectType payload = default, string? doc = null) => Event(replace: true, name, payload, doc);

    private uint Event(bool replace, string name, ReflectType payload, string? doc)
    {
        using var t = new NativeText();
        var d = new fx_scripting_event_desc { name = t.Z(name), doc = t.Z(doc), payload = (void*)payload.Pointer };
        uint id;
        FluxionScripting.Check(replace ? fx_scripting_api_replace_event(Handle, &d, &id) : fx_scripting_api_add_event(Handle, &d, &id), Doing(replace, name));
        return id;
    }

    /// <summary>Something the engine calls in a script, if the script has it.</summary>
    public uint AddHook(string name, ReflectType result = default, ReflectType[]? @params = null, string[]? names = null, string? doc = null) =>
        Hook(replace: false, name, result, @params, names, doc);

    /// <summary>A hook given again in place, its id kept: its signature and doc.</summary>
    public uint ReplaceHook(string name, ReflectType result = default, ReflectType[]? @params = null, string[]? names = null, string? doc = null) =>
        Hook(replace: true, name, result, @params, names, doc);

    private uint Hook(bool replace, string name, ReflectType result, ReflectType[]? @params, string[]? names, string? doc)
    {
        using var t = new NativeText();
        @params ??= [];
        var p = (void**)t.Block(@params.Length * sizeof(void*));
        byte** n = names == null ? null : (byte**)t.Block(@params.Length * sizeof(void*));
        for (int i = 0; i < @params.Length; i++)
        {
            p[i] = (void*)@params[i].Pointer;
            if (n != null && i < names!.Length) n[i] = t.Z(names[i]);
        }
        var d = new fx_scripting_hook_desc { name = t.Z(name), doc = t.Z(doc), @params = p, param_names = n, param_count = (nuint)@params.Length, result = (void*)result.Pointer };
        uint id;
        FluxionScripting.Check(replace ? fx_scripting_api_replace_hook(Handle, &d, &id) : fx_scripting_api_add_hook(Handle, &d, &id), Doing(replace, name));
        return id;
    }

    private static string Doing(bool replace, string name) => (replace ? "replace " : "add ") + name;

    static uint Find(void* api, string name, delegate*<void*, byte*, nuint, uint> lookup)
    {
        Span<byte> room = stackalloc byte[256];
        var utf8 = Encoding.UTF8.GetMaxByteCount(name.Length) > room.Length ? Encoding.UTF8.GetBytes(name) : room[..Encoding.UTF8.GetBytes(name, room)];
        fixed (byte* p = utf8) return lookup(api, p, (nuint)utf8.Length);
    }

    public uint Function(string name) => Find(Handle, name, &fx_scripting_api_function);
    public uint Class(string name) => Find(Handle, name, &fx_scripting_api_class);
    public uint Component(string name) => Find(Handle, name, &fx_scripting_api_component);
    public uint Event(string name) => Find(Handle, name, &fx_scripting_api_event);
    public uint Hook(string name) => Find(Handle, name, &fx_scripting_api_hook);

    public uint Method(uint classId, string name)
    {
        var utf8 = Encoding.UTF8.GetBytes(name);
        fixed (byte* p = utf8) return fx_scripting_api_method(Handle, classId, p, (nuint)utf8.Length);
    }

    public int FunctionCount => (int)fx_scripting_api_function_count(Handle);
    public int ClassCount => (int)fx_scripting_api_class_count(Handle);
    public int ComponentCount => (int)fx_scripting_api_component_count(Handle);
    public int EventCount => (int)fx_scripting_api_event_count(Handle);
    public int HookCount => (int)fx_scripting_api_hook_count(Handle);

    public string FunctionName(uint id) => fx_scripting_api_function_at(Handle, id) is var f && f != null ? f->name.ToString() : "";
    /// <summary>The class a method is of, or <see cref="FluxionScripting.None"/>.</summary>
    public uint FunctionOwner(uint id) => fx_scripting_api_function_at(Handle, id) is var f && f != null ? f->owner : FluxionScripting.None;
    public ReflectType FunctionType(uint id) => fx_scripting_api_function_at(Handle, id) is var f && f != null ? new(f->method.type) : default;
    public string ClassName(uint id) => fx_scripting_api_class_at(Handle, id) is var c && c != null ? c->name.ToString() : "";
    public uint ClassBase(uint id) => fx_scripting_api_class_at(Handle, id) is var c && c != null ? c->@base : FluxionScripting.None;
    public bool ClassIs(uint classId, uint @base) => fx_scripting_api_class_is(Handle, classId, @base) != 0;
    public ReflectType EventPayload(uint id) => fx_scripting_api_event_at(Handle, id) is var e && e != null ? new(e->type) : default;
    public ReflectType HookType(uint id) => fx_scripting_api_hook_at(Handle, id) is var h && h != null ? new(h->type) : default;

    /// <summary>A component of an entity, or null.</summary>
    public void* GetComponent(uint component, ulong entity)
    {
        var c = fx_scripting_api_component_at(Handle, component);
        return c == null ? null : ((delegate* unmanaged[Cdecl]<void*, ulong, void*>)c->ops.get)(c->context, entity);
    }

    /// <summary>A function by id, args already of its parameters' types: no lookup, no conversion.</summary>
    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    public ScriptingStatus Call(uint function, void** args, void* result) => (ScriptingStatus)fx_scripting_call(Handle, function, args, result);

    /// <summary>The same, throwing what it raised.</summary>
    public void Invoke(uint function, void** args, void* result)
    {
        var s = Call(function, args, result);
        if (s != ScriptingStatus.Ok) throw FluxionScripting.Thrown(s, FunctionName(function));
    }

    /// <summary>A function with its arguments converted to its parameters' types; a method's self is args[0].</summary>
    public void Invoke(uint function, ReadOnlySpan<Value> args, Value result = default)
    {
        fixed (Value* a = args)
        {
            var s = (ScriptingStatus)fx_scripting_call_values(Handle, function, a, (nuint)args.Length, result.Type.IsNull ? null : &result);
            if (s != ScriptingStatus.Ok) throw FluxionScripting.Thrown(s, FunctionName(function));
        }
    }

    /// <summary>The API as JSON, for a binding generator or a graph editor's palette.</summary>
    public string Describe()
    {
        nuint n = fx_scripting_api_describe(Handle, null, 0);
        var bytes = new byte[(int)n + 1];
        fixed (byte* p = bytes) fx_scripting_api_describe(Handle, p, n + 1);
        return Encoding.UTF8.GetString(bytes, 0, (int)n);
    }

    /// <summary>The xxHash64 of <see cref="Describe"/>: a generated binding checks it at run time.</summary>
    public ulong Fingerprint => fx_scripting_api_fingerprint(Handle);
}

/// <summary>Engine objects as scripts hold them: a handle goes stale when its object goes.</summary>
public sealed unsafe class ScriptHandles : IDisposable
{
    internal fx_scripting_handles* Handle;
    /// <summary>The native object, for a layer built on this one.</summary>
    public nint Pointer => (nint)Handle;

    /// <summary>api says which classes extend which; null: a lookup is by exact class.</summary>
    public ScriptHandles(ScriptApi? api = null)
    {
        fx_scripting_handles* h;
        FluxionScripting.Check(fx_scripting_handles_create(api == null ? null : api.Handle, &h), "create handles");
        Handle = h;
    }

    public void Dispose()
    {
        if (Handle != null) fx_scripting_handles_destroy(Handle);
        Handle = null;
    }

    public ulong Create(uint classId, void* obj)
    {
        ulong h;
        FluxionScripting.Check(fx_scripting_handle_create(Handle, classId, obj, &h), "create a handle");
        return h;
    }

    public bool Destroy(ulong handle) => fx_scripting_handle_destroy(Handle, handle) != 0;
    public bool Move(ulong handle, void* obj) => fx_scripting_handle_move(Handle, handle, obj) != 0;
    public int Live => (int)Handle->live;

    /// <summary>The object, if the handle is live and of the class or one extending it; read here, not called.</summary>
    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    public void* Get(ulong handle, uint classId)
    {
        var h = Handle;
        uint i = (uint)handle;
        if (i < h->count)
        {
            var s = &h->slots[i];
            if (s->generation == (uint)(handle >> 32) && s->class_id == classId) return s->@object;
        }
        return fx_scripting_handle_get_slow(h, handle, classId);
    }
}

/// <summary>Who listens to what: called now, or queued and flushed.</summary>
public sealed unsafe class ScriptEvents : IDisposable
{
    internal void* Handle;
    /// <summary>The native object, for a layer built on this one.</summary>
    public nint Pointer => (nint)Handle;
    readonly Dictionary<ulong, (GCHandle Listener, ulong Owner)> managed = [];

    public ScriptEvents(ScriptApi api)
    {
        void* e;
        FluxionScripting.Check(fx_scripting_events_create(api.Handle, &e), "create events");
        Handle = e;
    }

    public void Dispose()
    {
        if (Handle != null) fx_scripting_events_destroy(Handle);
        Handle = null;
        foreach (var (listener, _) in managed.Values) listener.Free();
        managed.Clear();
    }

    public ulong Subscribe(uint @event, delegate* unmanaged[Cdecl]<void*, uint, void*, void> fn, void* context = null, ulong owner = 0)
    {
        ulong s;
        FluxionScripting.Check(fx_scripting_subscribe(Handle, @event, fn, context, owner, &s), "subscribe");
        return s;
    }

    /// <summary>A C# listener: the event and a pointer to its payload.</summary>
    public ulong Subscribe(uint @event, Action<uint, nint> listener, ulong owner = 0)
    {
        var g = GCHandle.Alloc(listener);
        ulong s;
        int status = fx_scripting_subscribe(Handle, @event, (delegate* unmanaged[Cdecl]<void*, uint, void*, void>)&Heard, (void*)GCHandle.ToIntPtr(g), owner, &s);
        if (status != 0)
        {
            g.Free();
            FluxionScripting.Check(status, "subscribe");
        }
        managed[s] = (g, owner);
        return s;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    static void Heard(void* context, uint @event, void* payload) => ((Action<uint, nint>)GCHandle.FromIntPtr((nint)context).Target!)(@event, (nint)payload);

    public bool Unsubscribe(ulong subscription)
    {
        if (managed.Remove(subscription, out var m)) m.Listener.Free();
        return fx_scripting_unsubscribe(Handle, subscription) != 0;
    }

    public int UnsubscribeOwner(ulong owner)
    {
        foreach (var (s, m) in managed.Where(kv => kv.Value.Owner == owner).ToList())
        {
            m.Listener.Free();
            managed.Remove(s);
        }
        return (int)fx_scripting_unsubscribe_owner(Handle, owner);
    }

    public void Emit(uint @event, void* payload = null) => fx_scripting_emit(Handle, @event, payload);
    public void Emit<T>(uint @event, T payload) where T : unmanaged => fx_scripting_emit(Handle, @event, &payload);
    public void Post<T>(uint @event, T payload) where T : unmanaged => FluxionScripting.Check(fx_scripting_post(Handle, @event, &payload), "post");
    public void Post(uint @event) => FluxionScripting.Check(fx_scripting_post(Handle, @event, null), "post");
    public int Flush() => (int)fx_scripting_flush(Handle);
    public int ListenerCount(uint @event) => (int)fx_scripting_listener_count(Handle, @event);
}

/// <summary>
/// What runs one language, written in C#: loads source into a unit of its own,
/// finds a unit's functions, and carries state across a reload.
/// </summary>
public interface IScriptRuntime
{
    string Name { get; }
    string[] Extensions { get; }
    /// <summary>The unit, or null if it does not load: say why with <see cref="ScriptHost.Report"/>.</summary>
    object? Load(ScriptHost host, ulong module, string path, ReadOnlySpan<byte> source);
    void Unload(object unit) { }
    /// <summary>The unit's function of that name, for a hook of that type (null: any).</summary>
    bool Find(object unit, string name, ReflectType hookType, out ScriptEntry entry);
    void Migrate(object oldUnit, object newUnit) { }
    /// <summary>The unit is live: subscribe to events here, owned by module.</summary>
    void Activate(ScriptHost host, ulong module, object unit) { }
}

/// <summary>The runtimes, the modules they load, hot reload, and what went wrong where.</summary>
public sealed unsafe class ScriptHost : IDisposable
{
    internal void* Handle;
    /// <summary>The native object, for a layer built on this one.</summary>
    public nint Pointer => (nint)Handle;
    readonly List<GCHandle> runtimes = [];
    GCHandle self;

    public ScriptApi Api { get; }
    public ScriptEvents? Events { get; }

    /// <summary>A module loaded, or one that did not (false): after every load and reload.</summary>
    public event Action<ulong, bool>? Reloaded;
    /// <summary>Every diagnostic, as it is reported.</summary>
    public event Action<ulong, Diagnostic>? Reported;

    public ScriptHost(ScriptApi api, ScriptEvents? events = null)
    {
        void* h;
        FluxionScripting.Check(fx_scripting_host_create(api.Handle, events == null ? null : events.Handle, &h), "create the host");
        Handle = h;
        Api = api;
        Events = events;
        self = GCHandle.Alloc(this, GCHandleType.Weak);
        fx_scripting_host_on_reload(Handle, (delegate* unmanaged[Cdecl]<void*, ulong, byte, void>)&OnReload, (void*)GCHandle.ToIntPtr(self));
        fx_scripting_host_on_report(Handle, (delegate* unmanaged[Cdecl]<void*, ulong, fx_scripting_diagnostic*, void>)&OnReport, (void*)GCHandle.ToIntPtr(self));
    }

    public void Dispose()
    {
        if (Handle != null) fx_scripting_host_destroy(Handle);
        Handle = null;
        foreach (var r in runtimes) r.Free();
        runtimes.Clear();
        if (self.IsAllocated) self.Free();
    }

    static ScriptHost? Of(void* context) => GCHandle.FromIntPtr((nint)context).Target as ScriptHost;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    static void OnReload(void* context, ulong module, byte loaded) => Of(context)?.Reloaded?.Invoke(module, loaded != 0);

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    static void OnReport(void* context, ulong module, fx_scripting_diagnostic* d) => Of(context)?.Reported?.Invoke(module, Read(d));

    static Diagnostic Read(fx_scripting_diagnostic* d) =>
        new((Severity)d->severity, d->message.ToString(), d->file.ToString(), d->line, d->column, d->code);

    // A C# runtime seen from C: its context the runtime's GCHandle, its units GCHandles too.
    sealed class Bound(IScriptRuntime runtime, ScriptHost host)
    {
        public readonly IScriptRuntime Runtime = runtime;
        public readonly ScriptHost Host = host;
    }

    static Bound BoundOf(void* context) => (Bound)GCHandle.FromIntPtr((nint)context).Target!;
    static object UnitOf(void* unit) => GCHandle.FromIntPtr((nint)unit).Target!;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    static byte Load(void* context, void* host, ulong module, Text8 path, void* source, nuint len, void** unit)
    {
        var b = BoundOf(context);
        try
        {
            var u = b.Runtime.Load(b.Host, module, path.ToString(), new ReadOnlySpan<byte>(source, (int)len));
            if (u == null) return 0;
            *unit = (void*)GCHandle.ToIntPtr(GCHandle.Alloc(u));
            return 1;
        }
        catch (Exception e)
        {
            b.Host.Report(module, Severity.Error, e.Message);
            return 0;
        }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    static void Unload(void* context, void* unit)
    {
        var g = GCHandle.FromIntPtr((nint)unit);
        BoundOf(context).Runtime.Unload(g.Target!);
        g.Free();
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    static byte FindEntry(void* context, void* unit, Text8 name, void* type, ScriptEntry* entry)
    {
        bool found = BoundOf(context).Runtime.Find(UnitOf(unit), name.ToString(), new ReflectType(type), out var e);
        *entry = e;
        return found ? (byte)1 : (byte)0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    static void Migrate(void* context, void* oldUnit, void* newUnit) => BoundOf(context).Runtime.Migrate(UnitOf(oldUnit), UnitOf(newUnit));

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    static void Activate(void* context, void* host, ulong module, void* unit)
    {
        var b = BoundOf(context);
        b.Runtime.Activate(b.Host, module, UnitOf(unit));
    }

    public uint AddRuntime(IScriptRuntime runtime)
    {
        using var t = new NativeText();
        var g = GCHandle.Alloc(new Bound(runtime, this));
        var ext = (byte**)t.Block(runtime.Extensions.Length * sizeof(byte*));
        for (int i = 0; i < runtime.Extensions.Length; i++) ext[i] = t.Z(runtime.Extensions[i]);
        var d = new fx_scripting_runtime_desc
        {
            name = t.Z(runtime.Name), extensions = ext, extension_count = (nuint)runtime.Extensions.Length, context = (void*)GCHandle.ToIntPtr(g),
            load = (delegate* unmanaged[Cdecl]<void*, void*, ulong, Text8, void*, nuint, void**, byte>)&Load,
            unload = (delegate* unmanaged[Cdecl]<void*, void*, void>)&Unload,
            find = (delegate* unmanaged[Cdecl]<void*, void*, Text8, void*, ScriptEntry*, byte>)&FindEntry,
            migrate = (delegate* unmanaged[Cdecl]<void*, void*, void*, void>)&Migrate,
            activate = (delegate* unmanaged[Cdecl]<void*, void*, ulong, void*, void>)&Activate,
        };
        uint id;
        int s = fx_scripting_host_add_runtime(Handle, &d, &id);
        if (s != 0)
        {
            g.Free();
            FluxionScripting.Check(s, $"add the runtime {runtime.Name}");
        }
        runtimes.Add(g);
        return id;
    }

    public uint RuntimeFor(string path)
    {
        var p = Encoding.UTF8.GetBytes(path);
        fixed (byte* pp = p) return fx_scripting_host_runtime_for(Handle, pp, (nuint)p.Length);
    }

    /// <summary>A module from source. Ok, or LoadFailed with the module made, no code, and the diagnostics of why.</summary>
    public ScriptingStatus Load(string path, ReadOnlySpan<byte> source, out ulong module)
    {
        var p = Encoding.UTF8.GetBytes(path);
        ulong m = 0;
        int s;
        fixed (byte* pp = p)
        fixed (byte* sp = source)
            s = fx_scripting_host_load(Handle, pp, (nuint)p.Length, sp, (nuint)source.Length, &m);
        module = m;
        return (ScriptingStatus)s;
    }

    public ScriptingStatus Load(string path, string source, out ulong module) => Load(path, Encoding.UTF8.GetBytes(source), out module);

    /// <summary>New source: if it loads, it replaces the old code; if not, the old code runs on.</summary>
    public ScriptingStatus Reload(ulong module, ReadOnlySpan<byte> source)
    {
        fixed (byte* sp = source) return (ScriptingStatus)fx_scripting_host_reload(Handle, module, sp, (nuint)source.Length);
    }

    public ScriptingStatus Reload(ulong module, string source) => Reload(module, Encoding.UTF8.GetBytes(source));
    public bool Unload(ulong module) => fx_scripting_host_unload(Handle, module) != 0;

    public ulong Find(string path)
    {
        var p = Encoding.UTF8.GetBytes(path);
        fixed (byte* pp = p) return fx_scripting_host_find(Handle, pp, (nuint)p.Length);
    }

    /// <summary>The module's code version: 1 after its first load that worked, 0 if it has none; -1 if there is no such module.</summary>
    public int Version(ulong module)
    {
        fx_scripting_module_info i;
        return fx_scripting_host_module_info(Handle, module, &i) != 0 ? (int)i.version : -1;
    }

    /// <summary>The runtime's unit of a module, or null.</summary>
    public object? Unit(ulong module)
    {
        fx_scripting_module_info i;
        return fx_scripting_host_module_info(Handle, module, &i) != 0 && i.unit != null ? UnitOf(i.unit) : null;
    }

    public bool HasHook(ulong module, uint hook) => fx_scripting_host_has_hook(Handle, module, hook) != 0;

    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    public ScriptingStatus CallHook(ulong module, uint hook, void* instance, void** args = null, void* result = null) =>
        (ScriptingStatus)fx_scripting_host_call_hook(Handle, module, hook, instance, args, result);

    public ScriptingStatus CallHookAll(ulong module, uint hook, ReadOnlySpan<nint> instances, void** args = null)
    {
        fixed (nint* i = instances) return (ScriptingStatus)fx_scripting_host_call_hook_all(Handle, module, hook, (void**)i, (nuint)instances.Length, args);
    }

    public ScriptEntry Entry(ulong module, string name)
    {
        var n = Encoding.UTF8.GetBytes(name);
        ScriptEntry e;
        fixed (byte* p = n) return fx_scripting_host_entry(Handle, module, p, (nuint)n.Length, &e) == 0 ? e : default;
    }

    public void Report(ulong module, Severity severity, string message, string? file = null, uint line = 0, uint column = 0, int code = 0)
    {
        byte[] m = Encoding.UTF8.GetBytes(message), f = file == null ? [] : Encoding.UTF8.GetBytes(file);
        fixed (byte* mp = m)
        fixed (byte* fp = f)
        {
            var d = new fx_scripting_diagnostic
            {
                severity = (int)severity, line = line, column = column, code = code,
                file = new() { ptr = fp, len = (nuint)f.Length }, message = new() { ptr = mp, len = (nuint)m.Length },
            };
            fx_scripting_report(Handle, module, &d);
        }
    }

    public Diagnostic[] Diagnostics(ulong module)
    {
        var all = new Diagnostic[(int)fx_scripting_host_diagnostic_count(Handle, module)];
        for (int i = 0; i < all.Length; i++) all[i] = Read(fx_scripting_host_diagnostic_at(Handle, module, (nuint)i));
        return all;
    }
}
