// End-to-end: shallow-water <-> rigid-body coupling in a real Jolt world (two-way, through water).
#include "nova/physics/coastal_water.hpp"

#include <Jolt/Jolt.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemThreadPool.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/PhysicsSettings.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/RegisterTypes.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>

using namespace nova;
using namespace nova::physics;

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)

namespace {
constexpr JPH::ObjectLayer kMovingLayer = 0;

class PairFilter final : public JPH::ObjectLayerPairFilter {
public:
    bool ShouldCollide(JPH::ObjectLayer, JPH::ObjectLayer) const override { return true; }
};
class BroadPhaseLayers final : public JPH::BroadPhaseLayerInterface {
public:
    JPH::uint GetNumBroadPhaseLayers() const override { return 1; }
    JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer) const override { return JPH::BroadPhaseLayer(0); }
#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
    const char* GetBroadPhaseLayerName(JPH::BroadPhaseLayer) const override { return "moving"; }
#endif
};
class ObjectVsBroadPhase final : public JPH::ObjectVsBroadPhaseLayerFilter {
public:
    bool ShouldCollide(JPH::ObjectLayer, JPH::BroadPhaseLayer) const override { return true; }
};

BuoyancyHull box_hull(math::Vec3 h) {
    BuoyancyHull hull;
    for (int i = 0; i < 8; ++i)
        hull.vertices.push_back({(i & 1 ? h.x : -h.x), (i & 2 ? h.y : -h.y), (i & 4 ? h.z : -h.z)});
    const u32 f[12][3] = {{0, 2, 1}, {1, 2, 3}, {4, 5, 6}, {5, 7, 6}, {0, 1, 4}, {1, 5, 4},
                          {2, 6, 3}, {3, 6, 7}, {0, 4, 2}, {2, 4, 6}, {1, 3, 5}, {3, 7, 5}};
    for (auto& t : f) for (u32 v : t) hull.indices.push_back(v);
    return hull;
}

ShallowWaterConfig tank(u32 n, f32 cell) {
    ShallowWaterConfig c;
    c.nx = c.nz = n;
    c.cell_size = cell;
    c.origin = {-0.5f * n * cell, -0.5f * n * cell};
    c.west = c.east = c.south = c.north = ShallowWaterBoundary::Absorbing;
    return c;
}

struct World {
    JPH::TempAllocatorImpl temp{16u * 1024u * 1024u};
    JPH::JobSystemThreadPool jobs{JPH::cMaxPhysicsJobs, JPH::cMaxPhysicsBarriers, 1};
    BroadPhaseLayers bp;
    ObjectVsBroadPhase ovb;
    PairFilter pairs;
    JPH::PhysicsSystem sys;
    World() {
        sys.Init(1024, 0, 1024, 1024, bp, ovb, pairs);
        sys.SetGravity(JPH::Vec3(0, -9.81f, 0));
    }
    JPH::BodyInterface& bi() { return sys.GetBodyInterface(); }
    JPH::BodyID add_box(JPH::Vec3 half, f32 density, JPH::RVec3 pos, JPH::EMotionType mt) {
        JPH::BoxShape* box = new JPH::BoxShape(half, 0.01f);
        box->SetDensity(density);
        return bi().CreateAndAddBody(JPH::BodyCreationSettings(box, pos, JPH::Quat::sIdentity(), mt, kMovingLayer),
                                     JPH::EActivation::Activate);
    }
};

math::Vec3 to_nova(JPH::Vec3 v) { return {v.GetX(), v.GetY(), v.GetZ()}; }

void copy_state(JPH::BodyInterface& bi, JPH::BodyID id, BuoyancyBodyState& st) {
    const JPH::RVec3 p = bi.GetPosition(id);
    const JPH::Quat q = bi.GetRotation(id);
    st.position = {static_cast<f32>(p.GetX()), static_cast<f32>(p.GetY()), static_cast<f32>(p.GetZ())};
    st.rotation = {q.GetX(), q.GetY(), q.GetZ(), q.GetW()};
    const JPH::RVec3 c = bi.GetCenterOfMassPosition(id);
    st.center_of_mass = {static_cast<f32>(c.GetX()), static_cast<f32>(c.GetY()), static_cast<f32>(c.GetZ())};
    st.linear_velocity = to_nova(bi.GetLinearVelocity(id));
    st.angular_velocity = to_nova(bi.GetAngularVelocity(id));
}

void apply(JPH::BodyInterface& bi, JPH::BodyID id, const BuoyancyResult& r) {
    bi.AddForceAndTorque(id, JPH::Vec3(r.force.x, r.force.y, r.force.z), JPH::Vec3(r.torque.x, r.torque.y, r.torque.z));
}

// Lake at rest under the bodies' equilibrium footprint (no start-up slosh).
void preload_rest(ShallowWaterSim& swe, ShallowWaterBodyCoupler& c) {
    const f32 dx = swe.config().cell_size;
    for (auto& b : c.bodies())
        for (u32 k = 0; k < swe.nz(); ++k)
            for (u32 i = 0; i < swe.nx(); ++i) {
                const auto e = hull_vertical_extent(b.hull, b.state.position, b.state.rotation,
                                                    swe.origin().x + (i + 0.5f) * dx, swe.origin().y + (k + 0.5f) * dx);
                if (e.hit) swe.add_pressure(i, k, std::clamp(swe.config().sea_level - e.bottom, 0.0f, e.top - e.bottom));
            }
    swe.reset_to_rest();
}

f64 ms_since(std::chrono::steady_clock::time_point t) {
    return std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t).count();
}

f64 max_accounting_error = 0.0;
void track_volume(const ShallowWaterSim& swe, f64 v0) {
    const f64 err = swe.total_volume() - v0 - swe.stats().boundary_inflow;
    max_accounting_error = std::max(max_accounting_error, std::abs(err));
}

bool all_finite(const ShallowWaterSim& swe) {
    for (f32 h : swe.depth()) if (!std::isfinite(h)) return false;
    for (f32 m : swe.momentum_x()) if (!std::isfinite(m)) return false;
    for (f32 m : swe.momentum_z()) if (!std::isfinite(m)) return false;
    return true;
}

// ---- (a) drop a cube ---------------------------------------------------------------------------
void scene_drop() {
    World w;
    ShallowWaterSim swe(tank(160, 0.25f));
    swe.set_bathymetry([](f32, f32) { return -2.0f; });
    swe.reset_to_rest();
    const f64 v0 = swe.total_volume();
    ShallowWaterBodyCoupler coupler(swe);
    const JPH::BodyID id = w.add_box({0.5f, 0.5f, 0.5f}, 500.0f, {0.0f, 1.0f, 0.0f}, JPH::EMotionType::Dynamic);
    auto& body = coupler.add_body(1, box_hull({0.5f, 0.5f, 0.5f}));

    const f32 dt = 1.0f / 60.0f;
    const f32 probe_x = 5.0f;
    f64 impact_t = -1.0, peak_t = -1.0, peak = 0.0, draft_sum = 0.0;
    int draft_n = 0;
    bool finite = true;
    f32 max_ms = 0.0f;
    for (int frame = 0; frame < 60 * 14; ++frame) {
        const f64 t = frame * dt;
        copy_state(w.bi(), id, body.state);
        const auto t0 = std::chrono::steady_clock::now();
        coupler.step(dt);
        max_ms = std::max(max_ms, static_cast<f32>(ms_since(t0)));
        apply(w.bi(), id, body.last);
        w.sys.Update(dt, 1, &w.temp, &w.jobs);
        if (impact_t < 0.0 && body.state.position.y - 0.5f <= 0.0f) impact_t = t;
        const f64 eta = swe.pressure_surface_at(probe_x, 0.0f);
        if (impact_t >= 0.0 && t - impact_t < 6.0 && std::abs(eta) > peak) { peak = std::abs(eta); peak_t = t; }
        if (t > 11.0) { draft_sum += 0.5 - body.state.position.y; ++draft_n; }
        finite = finite && std::isfinite(body.state.position.y) && all_finite(swe);
        track_volume(swe, v0);
    }
    const f64 draft = draft_sum / draft_n;
    const f64 expect_arrival = probe_x / std::sqrt(9.81 * 2.0);
    const f64 arrival = peak_t - impact_t;
    std::printf("drop: impact at t=%.2f s, mean draft %.4f m (rest 0.4878), max |eta| at x=5 m %.4f m after %.2f s "
                "(expected ~%.2f s), worst coupler.step %.2f ms\n", impact_t, draft, peak, arrival, expect_arrival, max_ms);
    CHECK(finite);
    CHECK(std::abs(draft - 0.5) < 0.03);
    CHECK(peak > 0.002);
    CHECK(std::abs(arrival - expect_arrival) < 0.3 * expect_arrival);
}

// ---- (b) two boxes through the water -----------------------------------------------------------
f64 scene_pair(bool heave, f64* settled_std) {
    World w;
    ShallowWaterSim swe(tank(160, 0.25f));
    swe.set_bathymetry([](f32, f32) { return -2.0f; });
    swe.reset_to_rest();
    ShallowWaterBodyCoupler coupler(swe);
    // 2 x 0.5 x 2 m plates (a 1 m cube at this density capsizes: GM < 0).
    const f32 draft = 0.5f * 500.0f / 1025.0f, y0 = 0.25f - draft;
    const JPH::BodyID a = w.add_box({1.0f, 0.25f, 1.0f}, 500.0f, {-3.5f, y0, 0.0f}, JPH::EMotionType::Kinematic);
    const JPH::BodyID b = w.add_box({1.0f, 0.25f, 1.0f}, 500.0f, {3.5f, y0, 0.0f}, JPH::EMotionType::Dynamic);
    coupler.add_body(1, box_hull({1.0f, 0.25f, 1.0f}));
    coupler.add_body(2, box_hull({1.0f, 0.25f, 1.0f}));
    auto& ba = *coupler.body(1); // taken after both adds: add_body may reallocate
    auto& bb = *coupler.body(2);
    copy_state(w.bi(), a, ba.state);
    copy_state(w.bi(), b, bb.state);
    preload_rest(swe, coupler);
    const f64 v0 = swe.total_volume();

    const f32 dt = 1.0f / 60.0f;
    const f32 settle = 4.0f;
    f64 s1 = 0, s2 = 0, h1 = 0, h2 = 0;
    int n = 0, hn = 0;
    bool finite = true;
    for (int frame = 0; frame < 60 * 16; ++frame) {
        const f64 t = frame * dt;
        const f32 y = y0 + ((heave && t > settle) ? 0.3f * std::sin(6.2831853f * static_cast<f32>(t - settle)) : 0.0f);
        w.bi().MoveKinematic(a, JPH::RVec3(-3.5f, y, 0.0f), JPH::Quat::sIdentity(), dt);
        copy_state(w.bi(), a, ba.state);
        copy_state(w.bi(), b, bb.state);
        coupler.step(dt);
        apply(w.bi(), b, bb.last);
        w.sys.Update(dt, 1, &w.temp, &w.jobs);
        const f64 vy = w.bi().GetLinearVelocity(b).GetY();
        if (t > 2.0 && t <= settle) { s1 += vy; s2 += vy * vy; ++n; }
        if (t > settle + 3.0) { h1 += vy; h2 += vy * vy; ++hn; }
        finite = finite && std::isfinite(vy) && all_finite(swe);
        track_volume(swe, v0);
    }
    *settled_std = std::sqrt(std::max(0.0, s2 / n - (s1 / n) * (s1 / n)));
    const f64 std_h = std::sqrt(std::max(0.0, h2 / hn - (h1 / hn) * (h1 / hn)));
    CHECK(finite);
    const JPH::Quat qb = w.bi().GetRotation(b);
    std::printf("  [%s] B final tilt %.2f deg\n", heave ? "heave" : "control", std::acos(std::min(1.0f, (qb * JPH::Vec3::sAxisY()).GetY())) * 57.2957795);
    return std_h;
}

// ---- (d) cost ----------------------------------------------------------------------------------
void scene_cost() {
    ShallowWaterSim swe(tank(160, 0.25f));
    swe.set_bathymetry([](f32, f32) { return -2.0f; });
    swe.reset_to_rest();
    ShallowWaterBodyCoupler coupler(swe);
    const f32 draft = 500.0f / 1025.0f;
    for (int i = 0; i < 4; ++i) {
        auto& b = coupler.add_body(static_cast<u64>(i + 1), box_hull({1.0f, 0.5f, 0.5f}));
        b.state.position = {-9.0f + 6.0f * i, 0.5f - draft, (i % 2) ? 4.0f : -4.0f};
        b.state.center_of_mass = b.state.position;
    }
    const f32 dt = 1.0f / 60.0f;
    for (int i = 0; i < 30; ++i) coupler.step(dt);
    const auto t0 = std::chrono::steady_clock::now();
    const int frames = 300;
    for (int i = 0; i < frames; ++i) {
        // Heaving bodies keep the lake active (worst case for substeps).
        for (auto& b : coupler.bodies()) b.state.position.y = 0.5f - draft + 0.2f * std::sin(0.1f * i + static_cast<f32>(b.id));
        coupler.step(dt);
    }
    const f64 with_bodies = ms_since(t0) / frames;

    ShallowWaterSim swe0(tank(160, 0.25f));
    swe0.set_bathymetry([](f32, f32) { return -2.0f; });
    swe0.reset_to_rest();
    ShallowWaterBodyCoupler empty(swe0);
    const auto t1 = std::chrono::steady_clock::now();
    for (int i = 0; i < frames; ++i) empty.step(dt);
    const f64 no_bodies = ms_since(t1) / frames;
    std::printf("cost: coupler.step, 160x160 grid, 4 bodies: %.3f ms/frame (0 bodies, still lake: %.3f ms/frame; "
                "avg substeps last frame %u)\n", with_bodies, no_bodies, swe.stats().substeps);
}

} // namespace

int main() {
    JPH::RegisterDefaultAllocator();
    JPH::Factory::sInstance = new JPH::Factory();
    JPH::RegisterTypes();
    {
        scene_drop();

        f64 settled_active = 0, settled_control = 0;
        const f64 active = scene_pair(true, &settled_active);
        const f64 control = scene_pair(false, &settled_control);
        std::printf("pair: box B vertical velocity std: A heaving %.4f m/s (pre-heave %.5f), control A still %.5f m/s\n",
                    active, settled_active, control);
        CHECK(active > 0.01);
        CHECK(control < 0.1 * active);

        std::printf("volume accounting: max |V - V0 - boundary inflow| = %.3e m^3 over all frames (V0 = 3200 m^3)\n",
                    max_accounting_error);
        CHECK(max_accounting_error < 1e-4 * 3200.0);

        scene_cost();
    }
    JPH::UnregisterTypes();
    delete JPH::Factory::sInstance;
    JPH::Factory::sInstance = nullptr;
    std::printf(failures ? "coastal jolt e2e: %d failures\n" : "coastal jolt e2e: all passed\n", failures);
    return failures ? 1 : 0;
}
