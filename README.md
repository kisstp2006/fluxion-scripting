# Fluxion Scripting

What an engine gives its scripts, said once, for every language that runs
them. A C core with a C ABI, a C3 module and a thin C# layer over it, on
[Fluxion Reflect](https://github.com/kisstp2006/fluxion-reflect): C# scripts,
a node graph VM, a console or a binding generator all see the same
functions, classes, events and hooks, because there is only one
implementation and nothing about a language is built into it.

| Part | What it is |
| --- | --- |
| `fx_scripting_api` | The functions, classes and their methods, components, events and hooks the engine gives, over a reflection registry; called by id or with converted values, and described as JSON with each parameter's default. Reloaded code gives a function, method, class, component, event or hook again in place, its id kept, and adds a method to a class it had. |
| `fx_scripting_handles` | Engine objects as a script holds them: a generational handle that goes stale when the object goes, looked up inline. |
| `fx_scripting_events` | Who listens to what: emitted now, or posted and flushed later; listeners owned by a module go with it. |
| `fx_scripting_host` | The runtimes (C#, a graph VM...), the modules they load, hot reload that keeps the old code when the new does not load, and what went wrong where. |

One calling convention crosses every border, reflection's
`void call(void *context, void *const *args, void *result)`. A call that
fails says so with `fx_scripting_raise` and returns; whoever called it takes
the error with `fx_scripting_take_error`, and a hook's error is reported
against its module, with the file, line and column the runtime gave.

```c
fx_scripting_api *api;
fx_scripting_api_create(types, &api);
const fx_reflect_type *two[] = {f32, f32};
fx_scripting_function_desc add = {.name = "math.add", .doc = "a + b", .params = two, .param_count = 2,
                                  .result = f32, .invoke = math_add};
uint32_t id;
fx_scripting_api_add_function(api, &add, &id);

float a = 1, b = 2, sum;
void *args[] = {&a, &b};
fx_scripting_call(api, id, args, &sum);                 // no lookup, no conversion
uint32_t again = fx_scripting_api_function(api, "math.add", 8);
```

```c3
Api api = scripting::create(types)!;
defer api.free();
Type[2] two = { f32, f32 };
uint add = api.add_function(scripting::function("math.add", &math_add, f32, &two))!;
api.call(add, { &a, &b }, &sum)!;

Handles* live = scripting::handles(api)!;
ulong hero = live.create(body_class, &body)!;
Body* b = live.get(hero, body_class);                   // null once the body is gone
```

```csharp
using var api = new ScriptApi(types);
uint add = api.AddFunction(new ScriptFunction("math.add", &Add, f32, [f32, f32], ["a", "b"], "a + b"));
api.Invoke(add, [Value.Of(i32, ref seven), Value.Of(i32, ref one)], Value.Of(f32, ref sum));

using var host = new ScriptHost(api, events);
host.AddRuntime(new CSharpRuntime());                   // an IScriptRuntime
host.Load("res://mover.cs", source, out ulong mover);
host.CallHookAll(mover, update, instances, args);
```

## How it holds together

- **The API is data.** Every function is a reflection method with a
  FUNCTION type; a method takes its object's handle first. A class names
  the reflected type its handle points at and the class it extends; a
  component, how it is reached on an entity; a hook, what the engine calls
  in a script. `fx_scripting_api_describe` writes all of it, and every type
  it names, as JSON, and its xxHash64 is a fingerprint a generated binding
  checks at run time.
- **Runtimes are plug-ins.** A runtime is five functions - load, unload,
  find, migrate, activate - and the file endings it runs. Its hooks are
  found once when a module loads, so calling one looks nothing up.
- **A reload never loses the game.** New source that does not load leaves
  the old code running and says why; new source that does has the old
  code's state migrated in, its subscriptions dropped and its hooks found
  again.
- **Errors carry where.** The last 256 diagnostics of each module are kept
  and handed to a sink, an editor's console.

## Speed

`zig build bench`, on one core of a Ryzen 7 3750H, per call:

| | ns |
| --- | --- |
| a C function through its pointer, for comparison | 4.9 |
| a function by id, `fx_scripting_call` | 5.2 |
| by id with values that need no conversion | 10 |
| by id with defaults filled in | 15 |
| by id with ints converted to floats | 47 |
| the same method through reflection, by name | 14 |
| a function looked up by name | 13 |
| a handle looked up, its own class | 1.0 |
| a handle looked up as its base class | 3.6 |
| a handle made and dropped | 6.6 |
| an event emitted to one listener | 4.8 |
| an event emitted to sixteen, per listener | 3.0 |
| an event posted and flushed | 12.3 |
| a hook called, one instance at a time | 5.0 |
| a hook called on many at once, per instance | 1.9 |

Describing an API of 205 functions takes 51 us.

## Install

```bash
zig build native      # zig-out: fluxion_scripting (shared), fluxion_scripting_static, and fluxion_scripting.h
```

A C or C3 program links `fluxion_scripting_static` with
`fluxion_reflect_static` and `fluxion_json_static`, or the shared
`fluxion_scripting` with `FX_SCRIPTING_SHARED` defined. The C# layer,
`Fluxion.Scripting`, loads the shared library from beside the program and
builds on `Fluxion.Reflect`. [Fluxion Foundation](https://github.com/kisstp2006/fluxion-foundation),
[Fluxion Reflect](https://github.com/kisstp2006/fluxion-reflect) and
[Fluxion Hash](https://github.com/kisstp2006/fluxion-hash) are fetched by
the build.

## The tests

The same story in C, C3 and C#: a function called by id and with converted
arguments, a class's method through a handle that raises once the handle is
stale, events emitted and posted, and a toy language whose modules are
loaded, reloaded wrong - the old code running on, the diagnostic where it
should be - and right, with their state migrated. The description is read
back as JSON and its fingerprint follows the API.

Listeners that come and go have a test of their own in C: a hundred
thousand dropped in time, in any order; thousands of steps by chance
compared with a plain list, listeners that drop each other and subscribe
while they are called among them; and several threads emitting at once.

| Folder | What is in it |
| --- | --- |
| `Code/Core/Scripting/` | The C header and core (`Implementation/`), the C3 module (`C3/`) and the C# layer (`Managed/`). |
| `UnitTests/CoreTest/Scripting/` | The C, C3 and C# tests. |
| `Tools/Bench/` | The benchmark. |

## Build

```bash
zig build test                  # the C tests
zig build bench                 # calls, handles, events and hooks timed
zig build native                # the C core as a shared and a static library, with its header
zig build test-c3 -Dc3c=<c3c>   # the C3 module
zig build test-managed          # the C# layer (.NET 10)
```

On an x86-64 computer it is built for processors with AVX2 and FMA (x86-64-v3),
whichever computer that is. `-Dcpu=` names another, `-Dcpu=native` its own; with
`-Dtarget=` alone it is the plainest of that kind.

## Licence

`SPDX-License-Identifier: MIT OR Apache-2.0`

MIT OR Apache-2.0, at your option: [LICENSE-MIT](LICENSE-MIT) and
[LICENSE-APACHE](LICENSE-APACHE) - use it, change it, ship it, in anything,
under whichever of the two suits you.
