// SPDX-License-Identifier: MIT OR Apache-2.0
// The C3 module: a function called by id and converted, a class through a
// handle, events, a runtime in C3 through the host, and the description.
// Run with `zig build test-c3 -Dc3c=<path to c3c>`.
module fluxion::core::scripting::tests;
import fluxion::core::scripting, fluxion::foundation::reflect;
import std::core::test;

struct Body
{
	float x, y, health;
}

Handles* live @local;
uint body_class @local;

fn void add(void* context, void** args, void* result) => *(float*)result = *(float*)args[0] + *(float*)args[1];

fn void heal(void* context, void** args, void* result)
{
	Body* b = live.get(*(ulong*)args[0], body_class);
	if (!b)
	{
		scripting::raise(1, "a dead body");
		return;
	}
	b.health += *(float*)args[1];
	*(float*)result = b.health;
}

fn void heard(void* context, uint event, void* payload) => *(float*)context += *(float*)payload;

// A language: "update" has the hook, "error" fails to load.
fn bool toy_load(void* context, Host host, ulong mod, Str path, void* source, usz len, void** unit)
{
	String text = (String)((char*)source)[:len];
	if (text.starts_with("error"))
	{
		host.report(mod, ERROR, "no such thing", path.str(), 2, 7);
		return false;
	}
	*unit = (void*)(uptr)(text == "update" ? 1 : 2);
	return true;
}

fn void toy_unload(void* context, void* unit) => (*(int*)context)++;

fn void step(void* context, void* instance, void** args, void* result) => *(float*)instance += *(float*)args[0];

fn bool toy_find(void* context, void* unit, Str name, Type type, Entry* out)
{
	if ((uptr)unit != 1 || name.str() != "update") return false;
	*out = { &step, null };
	return true;
}

fn void api_works() @test
{
	test::@check(scripting::abi_version() == scripting::ABI_VERSION, "abi version");
	Registry types = reflect::create()!!;
	defer types.free();
	types.add_c3_types()!!;
	Type f32 = types.find("float");
	Type body = types.record(Body)!!;
	Api api = scripting::create(types)!!;
	defer api.free();

	// A function by id, then converted.
	Type[2] two = { f32, f32 };
	ZString[2] names = { "a", "b" };
	uint add_id = api.add_function(scripting::function("math.add", &add, f32, &two, &names, "a + b"))!!;
	test::@check(api.function("math.add")!! == add_id && api.function_at(add_id).name.str() == "math.add", "found by name");
	test::@check(!@ok(api.function("math.sub")), "none such");
	float a = 2;
	float b = 3.5;
	float sum;
	api.call(add_id, { &a, &b }, &sum)!!;
	test::@check(sum == 5.5, "called by id: %s", sum);
	int seven = 7;
	int one = 1;
	Type i32 = types.find("int");
	Value result = reflect::of(f32, &sum);
	api.call_values(add_id, { reflect::of(i32, &seven), reflect::of(i32, &one) }, &result)!!;
	test::@check(sum == 8, "called converted: %s", sum);

	// A class, its method through a handle, raising once the handle is stale.
	Type[1] amount = { f32 };
	FunctionDesc[1] methods = { scripting::function("heal", &heal, f32, &amount) };
	body_class = api.add_class("Body", body, methods: &methods)!!;
	uint heal_id = api.method(body_class, "heal")!!;
	test::@check(heal_id == api.function("Body.heal")!!, "a method");
	live = scripting::handles(api)!!;
	defer live.free();
	Body hero = { .health = 50 };
	ulong h = live.create(body_class, &hero)!!;
	test::@check(live.get(h, body_class) == &hero && live.live == 1, "a handle");
	float more = 25;
	float now;
	api.call(heal_id, { &h, &more }, &now)!!;
	test::@check(now == 75 && hero.health == 75, "healed through the handle");
	test::@check(live.destroy(h) && live.get(h, body_class) == null, "stale");
	test::@check(@catch(api.call(heal_id, { &h, &more }, &now)) == scripting::RAISED, "raised");
	Error e = scripting::take_error()!!;
	test::@check(e.code == 1 && e.message.str() == "a dead body", "the error");

	// Events, now and queued.
	uint hit = api.add_event("hit", f32)!!;
	Events events = scripting::events(api)!!;
	defer events.free();
	float total;
	ulong sub = events.subscribe(hit, &heard, &total)!!;
	float two_ = 2;
	float three = 3;
	events.emit(hit, &two_);
	events.post(hit, &three)!!;
	test::@check(total == 2 && events.flush() == 1 && total == 5, "emitted and flushed");
	test::@check(events.unsubscribe(sub) && events.listener_count(hit) == 0, "unsubscribed");

	// A runtime in C3, through the host.
	uint update = api.add_hook("update", &amount, { "dt" })!!;
	Host host = scripting::host(api, events)!!;
	defer host.free();
	int unloads;
	ZString[1] ends = { ".toy" };
	host.add_runtime({ .name = "toy", .extensions = &ends, .extension_count = 1, .context = &unloads,
	                   .load = &toy_load, .unload = &toy_unload, .find = &toy_find })!!;
	test::@check(host.runtime_for("Mover.TOY")!! == 0, "runtime by ending");
	ulong mover;
	host.load("mover.toy", "update", &mover)!!;
	test::@check(host.has_hook(mover, update) && host.info(mover)!!.version == 1, "loaded");
	float x;
	float dt = 0.5;
	void*[2] xs = { &x, &x };
	host.call_hook_all(mover, update, &xs, { &dt })!!;
	test::@check(x == 1, "hooks on many: %s", x);
	test::@check(@catch(host.reload(mover, "error")) == scripting::LOAD_FAILED, "a reload that fails");
	test::@check(host.diagnostic_count(mover) == 1 && host.diagnostic_at(mover, 0).line == 2, "its diagnostic");
	host.call_hook(mover, update, &x, { &dt })!!;
	test::@check(x == 1.5, "the old code runs on");
	host.reload(mover, "update")!!;
	test::@check(host.info(mover)!!.version == 2 && unloads == 1 && host.diagnostic_count(mover) == 0, "reloaded");
	test::@check(@catch(host.load("x.lua", "", &mover)) == scripting::NO_RUNTIME, "no runtime");

	// The description.
	char[4096] buffer;
	String json = api.describe(&buffer);
	test::@check(json.contains("\"name\":\"math.add\",\"doc\":\"a + b\"") && json.contains("\"name\":\"Body\",\"type\":\"Body\""), "described: %s", json);
	ulong fp = api.fingerprint();
	api.add_event("more")!!;
	test::@check(fp != 0 && api.fingerprint() != fp, "the fingerprint follows the API");
}
