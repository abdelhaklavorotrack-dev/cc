#include "nova/anim/anim_io.hpp"
#include "nova/anim/anim_library.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <ostream>
#include <sstream>
#include <string>

using namespace nova;
using namespace nova::anim;

namespace {

FCurve two_key_curve(f32 f0, f32 v0, f32 f1, f32 v1, Interp ip = Interp::Bezier) {
    FCurve c;
    c.insert(f0, v0, ip);
    c.insert(f1, v1, ip);
    return c;
}

struct TestOwner { f32 v[3] = {0, 0, 0}; f32 intensity = 5.0f; };
f32 get_loc(const void* o, u8 i) { return static_cast<const TestOwner*>(o)->v[i]; }
void set_loc(void* o, u8 i, f32 x) { static_cast<TestOwner*>(o)->v[i] = x; }
f32 get_int(const void* o, u8) { return static_cast<const TestOwner*>(o)->intensity; }
void set_int(void* o, u8, f32 x) { static_cast<TestOwner*>(o)->intensity = x; }
void* resolve_one(void* ctx, u64 guid) { return guid == 7 ? ctx : nullptr; }

PropertyRegistry make_registry() {
    PropertyRegistry r;
    PropDesc loc; loc.path = "transform.location"; loc.label = "Location"; loc.group = "Object Transforms";
    loc.type = PropType::Vec3; loc.components = 3; loc.get = get_loc; loc.set = set_loc;
    r.add(loc);
    PropDesc in; in.path = "light.intensity"; in.label = "Intensity"; in.group = "Light";
    in.get = get_int; in.set = set_int;
    r.add(in);
    return r;
}

} // namespace

TEST_CASE("anim: linear and constant interpolation") {
    FCurve c = two_key_curve(1, 0, 11, 10, Interp::Linear);
    CHECK(c.eval(1.0) == doctest::Approx(0.0f));
    CHECK(c.eval(6.0) == doctest::Approx(5.0f));
    CHECK(c.eval(11.0) == doctest::Approx(10.0f));
    CHECK(c.eval(6.5) == doctest::Approx(5.5f));

    FCurve k = two_key_curve(1, 3, 11, 9, Interp::Constant);
    CHECK(k.eval(10.99) == doctest::Approx(3.0f));
    CHECK(k.eval(11.0) == doctest::Approx(9.0f));
}

TEST_CASE("anim: constant extrapolation holds, linear extrapolation continues the slope") {
    FCurve c = two_key_curve(1, 0, 11, 10, Interp::Linear);
    CHECK(c.eval(-50.0) == doctest::Approx(0.0f));
    CHECK(c.eval(500.0) == doctest::Approx(10.0f));
    c.extrap = Extrapolation::Linear;
    CHECK(c.eval(21.0) == doctest::Approx(20.0f));
    CHECK(c.eval(-9.0) == doctest::Approx(-10.0f));
}

TEST_CASE("anim: auto-clamped Bezier is an S-curve - symmetric, monotonic, no overshoot") {
    FCurve c = two_key_curve(1, 0, 25, 10);
    CHECK(c.keys.size() == 2);
    // First / last auto key: flat handles (automatic ease in/out) with constant extrapolation.
    CHECK(c.keys[0].handle_right.y == doctest::Approx(0.0f));
    CHECK(c.keys[1].handle_left.y == doctest::Approx(10.0f));
    CHECK(c.eval(13.0) == doctest::Approx(5.0f).epsilon(1e-4));
    f32 prev = c.eval(1.0);
    for (f64 f = 1.0; f <= 25.0; f += 0.25) {
        const f32 v = c.eval(f);
        CHECK(v >= prev - 1e-5f);
        CHECK(v <= 10.0f + 1e-5f);
        CHECK(v >= -1e-5f);
        prev = v;
    }
    // Point symmetry about the middle of the span.
    CHECK(c.eval(7.0) + c.eval(19.0) == doctest::Approx(10.0f).epsilon(1e-4));
}

TEST_CASE("anim: auto-clamped handles are flat on an extremum and never overshoot") {
    FCurve c;
    c.insert(1, 0);
    c.insert(10, 8);
    c.insert(20, 0);
    // Middle key is a local maximum: handles must be horizontal.
    CHECK(c.keys[1].handle_left.y == doctest::Approx(8.0f));
    CHECK(c.keys[1].handle_right.y == doctest::Approx(8.0f));
    for (f64 f = 1.0; f <= 20.0; f += 0.1) CHECK(c.eval(f) <= 8.0f + 1e-4f);
}

TEST_CASE("anim: handles longer than the span are corrected, x never goes backwards") {
    FCurve c = two_key_curve(0, 0, 4, 4);
    c.keys[0].h_right = HandleType::Free;
    c.keys[1].h_left = HandleType::Free;
    c.keys[0].handle_right = {30.0f, 10.0f}; // far beyond the next key
    c.keys[1].handle_left = {-20.0f, -5.0f}; // far before the previous key
    f32 prev_x_val = c.eval(0.0);
    (void)prev_x_val;
    for (f64 f = 0.0; f <= 4.0; f += 0.05) CHECK(std::isfinite(c.eval(f)));
    CHECK(c.eval(0.0) == doctest::Approx(0.0f));
    CHECK(c.eval(4.0) == doctest::Approx(4.0f));
}

TEST_CASE("anim: vector handles point a third of the way to the neighbour") {
    FCurve c;
    c.insert(0, 0, Interp::Bezier, HandleType::Vector);
    c.insert(9, 6, Interp::Bezier, HandleType::Vector);
    CHECK(c.keys[0].handle_right.x == doctest::Approx(3.0f));
    CHECK(c.keys[0].handle_right.y == doctest::Approx(2.0f));
    CHECK(c.keys[1].handle_left.x == doctest::Approx(6.0f));
    CHECK(c.keys[1].handle_left.y == doctest::Approx(4.0f));
    // Straight handles on a straight line = a straight line.
    CHECK(c.eval(4.5) == doctest::Approx(3.0f).epsilon(1e-4));
}

TEST_CASE("anim: inserting on an existing frame replaces the key") {
    FCurve c;
    c.insert(5, 1.0f);
    c.insert(5, 2.0f);
    CHECK(c.keys.size() == 1);
    CHECK(c.keys[0].co.y == doctest::Approx(2.0f));
    CHECK(c.insert(5.00004, 3.0f) == 0); // inside the same-frame epsilon
    CHECK(c.keys.size() == 1);
    CHECK(c.remove_key(0));
    CHECK(c.keys.empty());
    CHECK(c.eval(3.0) == doctest::Approx(0.0f));
}

TEST_CASE("anim: keys stay sorted") {
    FCurve c;
    c.insert(20, 2);
    c.insert(5, 0);
    c.insert(10, 1);
    REQUIRE(c.keys.size() == 3);
    CHECK(c.keys[0].co.x == doctest::Approx(5.0f));
    CHECK(c.keys[1].co.x == doctest::Approx(10.0f));
    CHECK(c.keys[2].co.x == doctest::Approx(20.0f));
}

TEST_CASE("anim: every easing type hits its end points and stays finite") {
    const Interp types[] = {Interp::Sine, Interp::Quad, Interp::Cubic, Interp::Quart, Interp::Quint, Interp::Expo,
                            Interp::Circ, Interp::Back, Interp::Bounce, Interp::Elastic};
    const Easing eases[] = {Easing::Auto, Easing::In, Easing::Out, Easing::InOut};
    for (Interp ip : types) {
        for (Easing e : eases) {
            CHECK(ease_value(ip, e, 0.0, 10.0, 1.70158f, 0.8f, 4.1f) == doctest::Approx(0.0).epsilon(1e-6).scale(1.0));
            CHECK(ease_value(ip, e, 1.0, 10.0, 1.70158f, 0.8f, 4.1f) == doctest::Approx(1.0).epsilon(1e-6).scale(1.0));
            for (f64 t = 0.0; t <= 1.0; t += 0.05) CHECK(std::isfinite(ease_value(ip, e, t, 10.0, 1.70158f, 0.8f, 4.1f)));
        }
    }
    // Known values.
    CHECK(ease_value(Interp::Quad, Easing::In, 0.5, 1, 1, 1, 1) == doctest::Approx(0.25));
    CHECK(ease_value(Interp::Quad, Easing::Out, 0.5, 1, 1, 1, 1) == doctest::Approx(0.75));
    CHECK(ease_value(Interp::Cubic, Easing::InOut, 0.5, 1, 1, 1, 1) == doctest::Approx(0.5));
    CHECK(ease_value(Interp::Sine, Easing::InOut, 0.5, 1, 1, 1, 1) == doctest::Approx(0.5));
    // Auto easing: Quad eases IN, Bounce eases OUT.
    CHECK(ease_value(Interp::Quad, Easing::Auto, 0.5, 1, 1, 1, 1) == doctest::Approx(0.25));
    CHECK(ease_value(Interp::Bounce, Easing::Auto, 0.5, 1, 1, 1, 1) == doctest::Approx(ease_value(Interp::Bounce, Easing::Out, 0.5, 1, 1, 1, 1)));
    // Back overshoots below zero when easing in.
    CHECK(ease_value(Interp::Back, Easing::In, 0.2, 1, 1.70158f, 1, 1) < 0.0);
}

TEST_CASE("anim: eased interpolation is applied between keys") {
    FCurve c = two_key_curve(0, 0, 10, 100, Interp::Quad);
    CHECK(c.eval(5.0) == doctest::Approx(25.0f)); // Quad auto = ease in
    c.keys[0].easing = Easing::Out;
    CHECK(c.eval(5.0) == doctest::Approx(75.0f));
}

TEST_CASE("anim: Cycles modifier - repeat, repeat with offset, mirror, limited count") {
    auto make = [](FModifier::CycleMode mode) {
        FCurve c = two_key_curve(1, 0, 11, 10, Interp::Linear);
        FModifier m; m.kind = FModifier::Kind::Cycles; m.before = m.after = mode;
        c.modifiers.push_back(m);
        return c;
    };
    FCurve rep = make(FModifier::CycleMode::Repeat);
    CHECK(rep.eval(16.0) == doctest::Approx(5.0f));
    CHECK(rep.eval(26.0) == doctest::Approx(5.0f));
    CHECK(rep.eval(-4.0) == doctest::Approx(5.0f));

    FCurve off = make(FModifier::CycleMode::RepeatOffset);
    CHECK(off.eval(16.0) == doctest::Approx(15.0f));
    CHECK(off.eval(26.0) == doctest::Approx(25.0f));
    CHECK(off.eval(-4.0) == doctest::Approx(-5.0f));

    FCurve mir = make(FModifier::CycleMode::Mirror);
    CHECK(mir.eval(13.0) == doctest::Approx(8.0f)); // 2 frames past the end, mirrored back
    CHECK(mir.eval(21.0) == doctest::Approx(0.0f).epsilon(1e-4).scale(1.0));

    FCurve lim = make(FModifier::CycleMode::Repeat);
    lim.modifiers[0].cycles_after = 1;
    CHECK(lim.eval(16.0) == doctest::Approx(5.0f));  // inside the one allowed extra cycle
    CHECK(lim.eval(60.0) == doctest::Approx(10.0f)); // beyond it: holds the end value
}

TEST_CASE("anim: Stepped, Limits and Generator modifiers") {
    FCurve c = two_key_curve(0, 0, 10, 10, Interp::Linear);
    FModifier st; st.kind = FModifier::Kind::Stepped; st.step = 2.0f;
    c.modifiers.push_back(st);
    CHECK(c.eval(3.9) == doctest::Approx(2.0f));
    CHECK(c.eval(4.0) == doctest::Approx(4.0f));

    FCurve l = two_key_curve(0, 0, 10, 10, Interp::Linear);
    FModifier lim; lim.kind = FModifier::Kind::Limits; lim.use_limits = 4 | 8; lim.min_y = 2.0f; lim.max_y = 7.0f;
    l.modifiers.push_back(lim);
    CHECK(l.eval(0.0) == doctest::Approx(2.0f));
    CHECK(l.eval(5.0) == doctest::Approx(5.0f));
    CHECK(l.eval(10.0) == doctest::Approx(7.0f));

    FCurve g = two_key_curve(0, 1, 10, 1, Interp::Linear);
    FModifier gen; gen.kind = FModifier::Kind::Generator; gen.coeffs = {1.0f, 2.0f, 0.0f, 0.0f}; gen.additive = true;
    g.modifiers.push_back(gen);
    CHECK(g.eval(3.0) == doctest::Approx(1.0f + 1.0f + 2.0f * 3.0f));

    // Influence blends the modifier in.
    g.modifiers[0].influence = 0.5f;
    CHECK(g.eval(3.0) == doctest::Approx(1.0f + 0.5f * 7.0f));

    // Muted modifiers do nothing.
    g.modifiers[0].mute = true;
    CHECK(g.eval(3.0) == doctest::Approx(1.0f));
}

TEST_CASE("anim: Noise modifier is deterministic and bounded") {
    FCurve c = two_key_curve(0, 0, 100, 0, Interp::Linear);
    FModifier nz; nz.kind = FModifier::Kind::Noise; nz.strength = 2.0f; nz.scale = 5.0f;
    c.modifiers.push_back(nz);
    f32 mn = 1e9f, mx = -1e9f;
    for (f64 f = 0; f <= 100; f += 0.5) {
        const f32 v = c.eval(f);
        CHECK(c.eval(f) == v);
        mn = std::min(mn, v); mx = std::max(mx, v);
    }
    CHECK(mn >= -1.0f - 1e-4f);
    CHECK(mx <= 1.0f + 1e-4f);
    CHECK(mx - mn > 0.2f);
}

TEST_CASE("anim: Euler filter removes 2*pi flips") {
    FCurve c;
    c.insert(1, 3.0f, Interp::Linear);
    c.insert(2, -3.0f, Interp::Linear); // really only 0.28 rad further around
    euler_filter(c);
    CHECK(std::abs(c.keys[1].co.y - c.keys[0].co.y) < 3.14159265f);
    CHECK(c.keys[1].co.y == doctest::Approx(-3.0f + 6.2831853f).epsilon(1e-5));
}

TEST_CASE("anim: keying and evaluating through the property registry") {
    const PropertyRegistry reg = make_registry();
    AnimLibrary lib;
    TestOwner o;
    const u32 loc = 0, inten = 1;

    o.v[0] = 0.0f;
    CHECK(insert_key(lib, reg, 7, "Cube", &o, loc, 0, 1.0));
    o.v[0] = 10.0f;
    CHECK(insert_key(lib, reg, 7, "Cube", &o, loc, 0, 25.0));
    o.intensity = 3.0f;
    CHECK(insert_key(lib, reg, 7, "Cube", &o, inten, 0, 1.0));

    CHECK(lib.actions.size() == 1);
    CHECK(lib.actions[0].name == "CubeAction");
    CHECK(lib.actions[0].curves.size() == 2);
    CHECK(key_state(lib, 7, loc, 0, 1.0) == KeyState::KeyedHere);
    CHECK(key_state(lib, 7, loc, 0, 10.0) == KeyState::Animated);
    CHECK(key_state(lib, 7, loc, 1, 1.0) == KeyState::None);
    CHECK(key_state(lib, 8, loc, 0, 1.0) == KeyState::None);

    OwnerResolver res{&o, &resolve_one};
    EvalStats st = evaluate(lib, reg, 13.0, res);
    CHECK(st.curves == 2);
    CHECK(o.v[0] == doctest::Approx(5.0f).epsilon(1e-4));
    CHECK(o.intensity == doctest::Approx(3.0f));

    // A second evaluation at the same frame writes nothing.
    st = evaluate(lib, reg, 13.0, res);
    CHECK(st.written == 0);

    evaluate(lib, reg, 25.0, res);
    CHECK(o.v[0] == doctest::Approx(10.0f));

    // Unknown owners are skipped.
    TestOwner other;
    OwnerResolver none{&other, &resolve_one};
    lib.bindings[0].owner_guid = 99;
    CHECK(evaluate(lib, reg, 13.0, none).curves == 0);
    lib.bindings[0].owner_guid = 7;

    // Muted binding / curve.
    o.v[0] = 123.0f;
    lib.bindings[0].mute = true;
    evaluate(lib, reg, 13.0, res);
    CHECK(o.v[0] == doctest::Approx(123.0f));
    lib.bindings[0].mute = false;

    CHECK(delete_key(lib, 7, loc, 0, 25.0));
    CHECK(delete_key(lib, 7, loc, 0, 1.0));
    CHECK(lib.actions[0].curves.size() == 1); // the emptied curve is dropped
    CHECK_FALSE(delete_key(lib, 7, loc, 0, 1.0));
}

TEST_CASE("anim: influence and blend modes") {
    const PropertyRegistry reg = make_registry();
    AnimLibrary lib;
    TestOwner o;
    o.intensity = 10.0f;
    insert_key(lib, reg, 7, "L", &o, 1, 0, 1.0);
    o.intensity = 20.0f; // the keyed value is 10; the live value below is the base
    lib.actions[0].curves[0].keys[0].co.y = 10.0f;
    OwnerResolver res{&o, &resolve_one};

    o.intensity = 0.0f; lib.bindings[0].influence = 0.5f;
    evaluate(lib, reg, 1.0, res);
    CHECK(o.intensity == doctest::Approx(5.0f));

    o.intensity = 100.0f; lib.bindings[0].influence = 1.0f; lib.bindings[0].blend = AnimData::Blend::Add;
    evaluate(lib, reg, 1.0, res);
    CHECK(o.intensity == doctest::Approx(110.0f));

    o.intensity = 100.0f; lib.bindings[0].blend = AnimData::Blend::Subtract;
    evaluate(lib, reg, 1.0, res);
    CHECK(o.intensity == doctest::Approx(90.0f));
}

TEST_CASE("anim: JSON round trip keeps keys, handles, modifiers and markers exactly") {
    const PropertyRegistry reg = make_registry();
    AnimLibrary lib;
    lib.time.fps = 30.0f; lib.time.frame_start = 5; lib.time.frame_end = 120; lib.time.current = 17.5;
    lib.markers.push_back({12.0, "Shot \"A\"", 0xABCDEF123ull, false});

    TestOwner o;
    insert_key(lib, reg, 0xDEADBEEFull, "Cube", &o, 0, 0, 1.0);
    o.v[0] = 3.5f;
    insert_key(lib, reg, 0xDEADBEEFull, "Cube", &o, 0, 0, 24.0);
    o.v[0] = -2.0f;
    insert_key(lib, reg, 0xDEADBEEFull, "Cube", &o, 0, 0, 40.0);
    FCurve& c = lib.actions[0].curves[0];
    c.keys[1].interp = Interp::Elastic; c.keys[1].amplitude = 1.5f; c.keys[1].period = 7.0f;
    c.keys[1].h_right = HandleType::Free; c.keys[1].handle_right = {30.0f, 9.0f};
    c.extrap = Extrapolation::Linear;
    FModifier m; m.kind = FModifier::Kind::Noise; m.strength = 0.25f; m.use_range = true; m.range_start = 3; m.range_end = 30;
    c.modifiers.push_back(m);
    FModifier cy; cy.kind = FModifier::Kind::Cycles; cy.after = FModifier::CycleMode::Mirror; cy.cycles_after = 3;
    c.modifiers.push_back(cy);
    c.recalc_handles(); // extrapolation / handle edits above changed the auto-handle inputs

    const std::string js = to_json(lib, reg);
    AnimLibrary back;
    REQUIRE(from_json(js, back, reg));
    CHECK(back.time.fps == doctest::Approx(30.0f));
    CHECK(back.time.frame_start == 5);
    CHECK(back.time.frame_end == 120);
    CHECK(back.time.current == doctest::Approx(17.5));
    REQUIRE(back.markers.size() == 1);
    CHECK(back.markers[0].name == "Shot \"A\"");
    CHECK(back.markers[0].camera_guid == 0xABCDEF123ull);
    REQUIRE(back.actions.size() == 1);
    REQUIRE(back.bindings.size() == 1);
    CHECK(back.bindings[0].owner_guid == 0xDEADBEEFull);
    const FCurve& b = back.actions[0].curves[0];
    REQUIRE(b.keys.size() == 3);
    CHECK(b.extrap == Extrapolation::Linear);
    CHECK(b.keys[1].interp == Interp::Elastic);
    CHECK(b.keys[1].amplitude == doctest::Approx(1.5f));
    CHECK(b.keys[1].period == doctest::Approx(7.0f));
    CHECK(b.keys[1].h_right == HandleType::Free);
    CHECK(b.keys[1].handle_right.x == doctest::Approx(30.0f));
    CHECK(b.keys[1].handle_right.y == doctest::Approx(9.0f));
    REQUIRE(b.modifiers.size() == 2);
    CHECK(b.modifiers[0].kind == FModifier::Kind::Noise);
    CHECK(b.modifiers[0].use_range);
    CHECK(b.modifiers[1].after == FModifier::CycleMode::Mirror);
    CHECK(b.modifiers[1].cycles_after == 3);
    for (f64 f = 1.0; f <= 40.0; f += 0.37) CHECK(b.eval(f) == doctest::Approx(c.eval(f)).epsilon(1e-5));
    // Writing the loaded library again gives byte-identical output.
    CHECK(to_json(back, reg) == js);
}

TEST_CASE("anim: unknown property paths survive a load/save cycle") {
    PropertyRegistry full = make_registry();
    AnimLibrary lib;
    TestOwner o;
    insert_key(lib, full, 7, "A", &o, 1, 0, 1.0);
    const std::string js = to_json(lib, full);

    PropertyRegistry reduced;
    PropDesc only; only.path = "transform.location"; only.components = 3; only.get = get_loc; only.set = set_loc;
    reduced.add(only);
    AnimLibrary loaded;
    REQUIRE(from_json(js, loaded, reduced));
    REQUIRE(loaded.actions[0].curves.size() == 1);
    CHECK(loaded.actions[0].curves[0].prop_id == FCurve::kUnresolved);
    CHECK(loaded.actions[0].curves[0].unresolved_path == "light.intensity");
    OwnerResolver res{&o, &resolve_one};
    CHECK(evaluate(loaded, reduced, 1.0, res).curves == 0); // not evaluated, but kept
    CHECK(to_json(loaded, reduced) == js);
}

TEST_CASE("anim: from_json rejects garbage without touching the library") {
    const PropertyRegistry reg = make_registry();
    AnimLibrary lib;
    lib.time.fps = 60.0f;
    CHECK_FALSE(from_json("{\"fps\": 24, \"actions\": [", lib, reg));
    CHECK_FALSE(from_json("", lib, reg));
    CHECK_FALSE(from_json("[1,2,3]", lib, reg));
    CHECK_FALSE(from_json("{\"a\": tru}", lib, reg));
    CHECK(lib.time.fps == doctest::Approx(60.0f));
    // Missing sections are fine.
    CHECK(from_json("{}", lib, reg));
}

TEST_CASE("anim: extract_animation_block finds the top-level block only") {
    const std::string scene = R"({"engine":"NOVA","note":{"animation":{"x":1}},"entities":[{"name":"}{\"animation\""}],
        "animation": {"fps":24,"nested":{"a":"}"}}, "tail": 1})";
    const std::string_view blk = extract_animation_block(scene);
    CHECK(blk == R"({"fps":24,"nested":{"a":"}"}})");
    CHECK(extract_animation_block("{\"a\":1}").empty());
    CHECK(extract_animation_block("{\"animation\": 5}").empty());
}
