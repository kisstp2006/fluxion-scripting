// SPDX-License-Identifier: MIT OR Apache-2.0
// The C# layer: an engine's API given from C#, handles and events, and a
// runtime written in C# loaded, reloaded wrong and right, raising and
// reporting through the host. Run with `zig build test-managed`.
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Text;
using Fluxion.Reflect;
using Fluxion.Scripting;

#pragma warning disable CS0649 // written through reflection

struct Body
{
    public float X, Y, Health;
}

/// <summary>A unit of the toy language: which hooks it has, and a count carried across a reload.</summary>
sealed class ToyUnit
{
    public bool Update, Boom;
    public int Count;
}

/// <summary>A language in C#: a line per hook, "error L:C text" to fail.</summary>
sealed unsafe class Toy : IScriptRuntime
{
    public string Name => "toy";
    public string[] Extensions => [".toy"];
    public int Activations, Unloads;

    public object? Load(ScriptHost host, ulong module, string path, ReadOnlySpan<byte> source)
    {
        var unit = new ToyUnit();
        bool ok = true;
        foreach (var line in Encoding.UTF8.GetString(source).Split('\n'))
        {
            if (line == "update") unit.Update = true;
            else if (line == "boom") unit.Boom = unit.Update = true;
            else if (line.StartsWith("error "))
            {
                var parts = line[6..].Split(' ', 2);
                var at = parts[0].Split(':');
                host.Report(module, Severity.Error, parts[1], path, uint.Parse(at[0]), uint.Parse(at[1]));
                ok = false;
            }
        }
        return ok ? unit : null;
    }

    public void Unload(object unit) => Unloads++;

    public bool Find(object unit, string name, ReflectType hookType, out ScriptEntry entry)
    {
        var u = (ToyUnit)unit;
        entry = name == "update" && u.Update ? new(&Step, (void*)GCHandle.ToIntPtr(Units[u] = Units.TryGetValue(u, out var g) ? g : GCHandle.Alloc(u))) : default;
        return !entry.IsNull;
    }

    public void Migrate(object oldUnit, object newUnit) => ((ToyUnit)newUnit).Count = ((ToyUnit)oldUnit).Count;
    public void Activate(ScriptHost host, ulong module, object unit) => Activations++;

    public static readonly Dictionary<ToyUnit, GCHandle> Units = [];

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    static void Step(void* context, void* instance, void** args, void* result)
    {
        var u = (ToyUnit)GCHandle.FromIntPtr((nint)context).Target!;
        if (u.Boom)
        {
            FluxionScripting.RaiseAt(3, "boom.toy", 4, 2, "it went off");
            return;
        }
        u.Count++;
        *(float*)instance += *(float*)args[0];
    }
}

static unsafe class Program
{
    static int checks;
    static ScriptHandles handles = null!;
    static uint entityClass;

    static void Check(bool condition, string what)
    {
        checks++;
        if (!condition) throw new Exception("check failed: " + what);
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    static void Add(void* context, void** args, void* result) => *(float*)result = *(float*)args[0] + *(float*)args[1];

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    static void Subtract(void* context, void** args, void* result) => *(float*)result = *(float*)args[0] - *(float*)args[1];

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    static void Heal(void* context, void** args, void* result)
    {
        var b = (Body*)handles.Get(*(ulong*)args[0], entityClass);
        if (b == null)
        {
            FluxionScripting.Raise(1, "a dead entity");
            return;
        }
        b->Health += *(float*)args[1];
        *(float*)result = b->Health;
    }

    static int Main()
    {
        Check(FluxionScripting.AbiVersion == 1, "abi version");
        using var types = new Registry();
        types.AddClrTypes();
        var f32 = types.Of<float>();
        var body = types.Record<Body>();
        using var api = new ScriptApi(types);

        // A function from C#, by id and converted.
        uint add = api.AddFunction(new ScriptFunction("math.add", &Add, f32, [f32, f32], ["a", "b"], "a + b"));
        Check(api.Function("math.add") == add && api.FunctionName(add) == "math.add", "found by name");
        float a = 2, b = 3.5f, sum = 0;
        void** args = stackalloc void*[] { &a, &b };
        Check(api.Call(add, args, &sum) == ScriptingStatus.Ok && sum == 5.5f, "called by id");
        int seven = 7, one = 1;
        api.Invoke(add, [Value.Of(types.Of<int>(), ref seven), Value.Of(types.Of<int>(), ref one)], Value.Of(f32, ref sum));
        Check(sum == 8, "called converted");

        // Replaced in place: the same id, the newer call, and a default the core keeps a copy of.
        uint scale = api.AddFunction(new ScriptFunction("math.scale", &Add, f32, [f32, f32]));
        Check(api.ReplaceFunction(new ScriptFunction("math.scale", &Subtract, f32, [f32, f32], ["a", "b"], defaults: [null, BitConverter.GetBytes(2f)])) == scale
              && api.Call(scale, args, &sum) == ScriptingStatus.Ok && sum == -1.5f, "replaced, its id kept and its newer call made");
        Check(api.Describe().Contains("\"name\":\"b\",\"type\":\"float\",\"optional\":true,\"default\":2"), "and its default described");

        // A class, its method through a handle, the handle stale after.
        entityClass = api.AddClass("Entity", body, methods: new ScriptFunction("heal", &Heal, f32, [f32]));
        uint heal = api.Method(entityClass, "heal");
        Check(heal == api.Function("Entity.heal") && api.FunctionOwner(heal) == entityClass, "a method");
        uint added = api.AddMethod(entityClass, new ScriptFunction("more", &Heal, f32, [f32]));
        Check(api.Method(entityClass, "more") == added && api.FunctionOwner(added) == entityClass && api.ReplaceClass("Entity", body, doc: "moved") == entityClass
              && api.Describe().Contains("\"name\":\"Entity\",\"doc\":\"moved\""), "a method added to it, and the class given again in place");
        using (handles = new ScriptHandles(api))
        {
            var hero = (Body*)NativeMemory.AllocZeroed((nuint)sizeof(Body));
            hero->Health = 50;
            ulong h = handles.Create(entityClass, hero);
            Check(handles.Get(h, entityClass) == hero && handles.Live == 1, "a handle");
            float more = 25, now = 0;
            void** hargs = stackalloc void*[] { &h, &more };
            api.Invoke(heal, hargs, &now);
            Check(now == 75 && hero->Health == 75, "healed through the handle");
            Check(handles.Destroy(h) && handles.Get(h, entityClass) == null, "stale");
            try
            {
                api.Invoke(heal, hargs, &now);
                Check(false, "a raise thrown");
            }
            catch (ScriptingException e)
            {
                Check(e.Status == ScriptingStatus.Raised && e.Message.Contains("a dead entity"), "a raise thrown: " + e.Message);
            }
            NativeMemory.Free(hero);
        }

        // Events, with a C# listener.
        uint hit = api.AddEvent("hit", f32), tick = api.AddEvent("tick");
        using var events = new ScriptEvents(api);
        float heard = 0;
        ulong sub = events.Subscribe(hit, (_, payload) => heard += *(float*)payload);
        events.Emit(hit, 2f);
        events.Post(hit, 3f);
        Check(heard == 2 && events.Flush() == 1 && heard == 5, "emitted and flushed");
        Check(events.Unsubscribe(sub) && events.ListenerCount(hit) == 0, "unsubscribed");

        // A runtime in C#, through the host.
        uint update = api.AddHook("update", default, [f32], ["dt"], "every frame");
        Check(api.ReplaceHook("update", default, [f32], ["dt"], "each frame") == update && api.ReplaceEvent("tick", default, "each tick") == tick,
              "a hook and an event given again in place");
        using var host = new ScriptHost(api, events);
        var toy = new Toy();
        host.AddRuntime(toy);
        var reports = new List<Diagnostic>();
        int loads = 0, failures = 0;
        host.Reported += (_, d) => reports.Add(d);
        host.Reloaded += (_, ok) => { if (ok) loads++; else failures++; };
        Check(host.RuntimeFor("res://Mover.TOY") == 0, "runtime by ending");
        Check(host.Load("res://mover.toy", "update", out ulong mover) == ScriptingStatus.Ok && host.Version(mover) == 1, "loaded");
        Check(host.HasHook(mover, update) && toy.Activations == 1 && loads == 1, "its hooks");
        float x = 0, dt = 0.5f;
        void** dargs = stackalloc void*[] { &dt };
        nint* xs = stackalloc nint[] { (nint)(&x), (nint)(&x) };
        Check(host.CallHookAll(mover, update, new ReadOnlySpan<nint>(xs, 2), dargs) == ScriptingStatus.Ok && x == 1, "hooks on many");

        Check(host.Reload(mover, "update\nerror 2:7 no such thing") == ScriptingStatus.LoadFailed && failures == 1, "a reload that fails");
        var ds = host.Diagnostics(mover);
        Check(ds.Length == 1 && ds[0] == new Diagnostic(Severity.Error, "no such thing", "res://mover.toy", 2, 7, 0) && reports.Count == 1, "its diagnostic");
        Check(host.CallHook(mover, update, &x, dargs) == ScriptingStatus.Ok && x == 1.5f, "the old code runs on");
        Check(host.Reload(mover, "update") == ScriptingStatus.Ok && host.Version(mover) == 2 && ((ToyUnit)host.Unit(mover)!).Count == 3, "migrated");
        Check(toy.Unloads == 1 && host.Diagnostics(mover).Length == 0, "the old unit gone");

        Check(host.Reload(mover, "boom") == ScriptingStatus.Ok, "boom loaded");
        Check(host.CallHook(mover, update, &x, dargs) == ScriptingStatus.Raised, "a raise in a hook");
        ds = host.Diagnostics(mover);
        Check(ds.Length == 1 && ds[0].Code == 3 && ds[0].Line == 4 && ds[0].File == "boom.toy" && ds[0].Message == "it went off", "reported where");
        Check(!host.Entry(mover, "update").IsNull && host.Entry(mover, "draw").IsNull, "entries by name");
        Check(host.Load("x.lua", "", out _) == ScriptingStatus.NoRuntime, "no runtime");
        Check(host.Unload(mover) && host.Version(mover) == -1, "unloaded");

        // The description.
        var json = api.Describe();
        Check(json.Contains("\"name\":\"math.add\",\"doc\":\"a + b\"") && json.Contains("\"name\":\"Entity\",\"doc\":\"moved\",\"type\":\"Body\"") &&
              json.Contains("\"name\":\"update\",\"doc\":\"each frame\",\"params\":[{\"name\":\"dt\",\"type\":\"float\"}]"), "described: " + json);
        ulong fp = api.Fingerprint;
        api.AddEvent("more");
        Check(fp != 0 && api.Fingerprint != fp, "the fingerprint follows the API");

        foreach (var g in Toy.Units.Values) g.Free();
        Console.WriteLine($"Fluxion.Scripting: {checks} checks passed");
        return 0;
    }
}
