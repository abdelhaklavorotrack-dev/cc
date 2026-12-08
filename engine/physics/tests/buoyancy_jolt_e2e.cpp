// End-to-end: buoyancy in a real Jolt 5.2 world through JoltBuoyancy (flat water at y = 0).
#include "nova/physics/jolt_buoyancy.hpp"

#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemThreadPool.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/PhysicsSettings.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/RegisterTypes.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>

using namespace nova;
using namespace nova::physics;

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)

namespace {
constexpr JPH::ObjectLayer kMovingLayer = 0;
constexpr f32 kPi = 3.14159265358979f;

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

// Drag defaults (C = 10) are far too weak to settle a 1 m^2 face within seconds; the e2e uses a
// strongly damped set. Hydrostatics are untouched.
BuoyancyParams tuned_params() {
    BuoyancyParams p;
    p.water_density = 1000.0f;
    p.gravity = 9.81f;
    p.pressure_drag_linear = 1500.0f;
    p.pressure_drag_quadratic = 500.0f;
    p.suction_drag_linear = 1500.0f;
    p.suction_drag_quadratic = 500.0f;
    return p;
}

JPH::BodyID add_box(JPH::BodyInterface& bi, JPH::Vec3 half, f32 density, JPH::RVec3 pos, JPH::Quat rot) {
    JPH::BoxShape* box = new JPH::BoxShape(half, 0.01f);
    box->SetDensity(density);
    return bi.CreateAndAddBody(JPH::BodyCreationSettings(box, pos, rot, JPH::EMotionType::Dynamic, kMovingLayer),
                               JPH::EActivation::Activate);
}
f32 up_dot_y(JPH::BodyInterface& bi, JPH::BodyID id) { return bi.GetRotation(id).RotateAxisY().GetY(); }
} // namespace

int main() {
    JPH::RegisterDefaultAllocator();
    JPH::Factory::sInstance = new JPH::Factory();
    JPH::RegisterTypes();
    {
        JPH::TempAllocatorImpl temp(32u * 1024u * 1024u);
        JPH::JobSystemThreadPool jobs(JPH::cMaxPhysicsJobs, JPH::cMaxPhysicsBarriers, 1);
        BroadPhaseLayers bp;
        ObjectVsBroadPhase ovb;
        PairFilter pairs;
        JPH::PhysicsSystem world;
        world.Init(1024, 0, 4096, 4096, bp, ovb, pairs);
        JPH::BodyInterface& bi = world.GetBodyInterface();
        JoltBuoyancy buoy(bi, tuned_params());
        const WaterSurfaceQuery water = flat_water(0.0f);

        // a) density 250 / 500 / 750 boxes, b) density 1200 box.
        const f32 densities[4] = {250, 500, 750, 1200};
        JPH::BodyID boxes[4];
        for (int i = 0; i < 4; ++i) {
            boxes[i] = add_box(bi, {0.5f, 0.5f, 0.5f}, densities[i], {10.0f * i, 1.0f, 0.0f}, JPH::Quat::sIdentity());
            buoy.add_body(boxes[i], make_hull_from_box({0.5f, 0.5f, 0.5f}));
        }
        // c) plank released at 20 deg roll; column upright with 2 deg tilt.
        const JPH::BodyID plank = add_box(bi, {2.0f, 0.2f, 1.0f}, 600.0f, {50.0f, -0.04f, 0.0f},
                                           JPH::Quat::sRotation(JPH::Vec3::sAxisX(), 20.0f * kPi / 180.0f));
        buoy.add_body(plank, make_hull_from_box({2.0f, 0.2f, 1.0f}));
        const JPH::BodyID column = add_box(bi, {0.2f, 2.0f, 0.2f}, 600.0f, {60.0f, 0.4f, 0.0f},
                                            JPH::Quat::sRotation(JPH::Vec3::sAxisX(), 2.0f * kPi / 180.0f));
        buoy.add_body(column, make_hull_from_box({0.2f, 2.0f, 0.2f}));

        const f32 dt = 1.0f / 60.0f;
        const int frames = 20 * 60;
        f32 min_y1200 = 1.0f;
        bool finite = true;
        for (int f = 0; f < frames; ++f) {
            buoy.apply(water, dt);
            world.Update(dt, 1, &temp, &jobs);
            min_y1200 = std::min(min_y1200, static_cast<f32>(bi.GetPosition(boxes[3]).GetY()));
            if (f % 600 == 599)
                for (JPH::BodyID id : {boxes[0], boxes[1], boxes[2], boxes[3], plank, column}) {
                    const JPH::RVec3 p = bi.GetPosition(id);
                    finite = finite && std::isfinite(p.GetX()) && std::isfinite(p.GetY()) && std::isfinite(p.GetZ());
                }
        }
        for (int i = 0; i < 3; ++i) {
            const f32 y = static_cast<f32>(bi.GetPosition(boxes[i]).GetY());
            const f32 draft = 0.5f - y, vy = bi.GetLinearVelocity(boxes[i]).GetY();
            std::printf("a) density %.0f: draft %.4f m (expect %.3f), vy %.5f m/s\n", densities[i], draft, densities[i] / 1000.0f, vy);
            CHECK(std::fabs(draft - densities[i] / 1000.0f) < 0.02f);
            CHECK(std::fabs(vy) < 0.01f);
        }
        std::printf("b) density 1200: y %.3f m (min %.3f), vy %.3f\n", static_cast<f32>(bi.GetPosition(boxes[3]).GetY()), min_y1200,
                    bi.GetLinearVelocity(boxes[3]).GetY());
        CHECK(bi.GetPosition(boxes[3]).GetY() < -5.0f && bi.GetLinearVelocity(boxes[3]).GetY() < -0.1f); // sinking at drag-limited speed
        const f32 plank_up = up_dot_y(bi, plank);
        const f32 plank_tilt = std::acos(std::min(1.0f, plank_up)) * 180.0f / kPi;
        std::printf("c) plank: tilt %.3f deg (start 20), y %.4f (expect -0.04 + settle)\n", plank_tilt, static_cast<f32>(bi.GetPosition(plank).GetY()));
        CHECK(plank_tilt < 2.0f);
        const f32 col_up = up_dot_y(bi, column);
        std::printf("c) column: |up.Y| %.4f (needs < 0.3), y %.4f\n", std::fabs(col_up), static_cast<f32>(bi.GetPosition(column).GetY()));
        CHECK(std::fabs(col_up) < 0.3f);
        CHECK(finite);
        std::printf("d) finite: %s\n", finite ? "yes" : "NO");

        // d) apply() cost for 50 boxes (12 triangles each), half in the water.
        for (JPH::BodyID id : {boxes[0], boxes[1], boxes[2], boxes[3], plank, column}) { buoy.remove_body(id); bi.RemoveBody(id); bi.DestroyBody(id); }
        for (int i = 0; i < 50; ++i) {
            const JPH::BodyID id = add_box(bi, {0.5f, 0.5f, 0.5f}, 500.0f, {5.0f * i, 0.3f, 100.0f}, JPH::Quat::sRotation(JPH::Vec3(1, 0, 1).Normalized(), 0.3f));
            buoy.add_body(id, make_hull_from_box({0.5f, 0.5f, 0.5f}));
        }
        f64 total_ms = 0.0, worst_ms = 0.0;
        const int perf_frames = 600;
        for (int f = 0; f < perf_frames; ++f) {
            const auto t0 = std::chrono::steady_clock::now();
            buoy.apply(water, dt);
            const f64 ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
            if (f >= 10) { total_ms += ms; worst_ms = std::max(worst_ms, ms); }
            world.Update(dt, 1, &temp, &jobs);
        }
        const f64 avg = total_ms / (perf_frames - 10);
        std::printf("d) apply() for 50 boxes: avg %.4f ms/frame, worst %.4f ms (bodies=%zu)\n", avg, worst_ms, buoy.body_count());
        if (std::getenv("NOVA_PERF_ASSERTS")) CHECK(avg < 1.0); // wall-clock budget, opt-in
    }
    delete JPH::Factory::sInstance;
    JPH::Factory::sInstance = nullptr;
    std::printf(failures == 0 ? "ALL BUOYANCY E2E CHECKS PASSED\n" : "BUOYANCY E2E FAILED (%d)\n", failures);
    return failures == 0 ? 0 : 1;
}
