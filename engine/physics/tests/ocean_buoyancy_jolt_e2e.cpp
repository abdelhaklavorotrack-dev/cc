// End-to-end: buoyancy in a real Jolt 5.2 world through JoltBuoyancy (flat water at y = 0).
#include "nova/physics/jolt_buoyancy.hpp"
#include "nova/physics/ocean.hpp"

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

JPH::BodyID add_box(JPH::BodyInterface& bi, JPH::Vec3 half, f32 density, JPH::RVec3 pos, JPH::Quat rot) {
    JPH::BoxShape* box = new JPH::BoxShape(half, 0.01f);
    box->SetDensity(density);
    return bi.CreateAndAddBody(JPH::BodyCreationSettings(box, pos, rot, JPH::EMotionType::Dynamic, kMovingLayer),
                               JPH::EActivation::Activate);
}
} // namespace

int main() {
    JPH::RegisterDefaultAllocator();
    JPH::Factory::sInstance = new JPH::Factory();
    JPH::RegisterTypes();
    {
        JPH::TempAllocatorImpl temp(16u * 1024u * 1024u);
        JPH::JobSystemThreadPool jobs(JPH::cMaxPhysicsJobs, JPH::cMaxPhysicsBarriers, 1);
        BroadPhaseLayers bp;
        ObjectVsBroadPhase ovb;
        PairFilter pairs;
        JPH::PhysicsSystem world;
        world.Init(1024, 0, 1024, 1024, bp, ovb, pairs);
        world.SetGravity(JPH::Vec3(0, -9.81f, 0));
        JPH::BodyInterface& bi = world.GetBodyInterface();

        // Moderate wind sea: 12 m/s, 100 km fetch. CPU ocean at 64^2 per cascade drives physics.
        OceanParams op;
        op.wind_speed = 12.0f;
        op.fetch_km = 100.0f;
        op.resolution = 64;
        OceanSimulation ocean(op);
        const OceanSpectrumInfo info = ocean_spectrum_info(op);
        ocean.update(0.0, 0.0f);
        const WaterSurfaceQuery water = [&](f32 x, f32 z) {
            return WaterSurfaceSample{ocean.height_at(x, z), ocean.vertical_velocity_at(x, z)};
        };

        // 12 x 4 x 2 m barge, density 400 -> static draft 0.8 m.
        const JPH::Vec3 half(6.0f, 1.0f, 2.0f);
        const JPH::BodyID barge = add_box(bi, half, 400.0f, {0.0f, 0.2f, 0.0f}, JPH::Quat::sIdentity());
        JoltBuoyancy buoy(bi);
        buoy.add_body(barge, make_hull_from_box({half.GetX(), half.GetY(), half.GetZ()}));

        const f32 dt = 1.0f / 60.0f;
        f64 sum_b = 0, sum_w = 0, sum_bb = 0, sum_ww = 0, sum_bw = 0, max_tilt = 0, ocean_ms = 0, buoy_ms = 0;
        int n = 0;
        bool finite = true, afloat = true;
        for (int frame = 0; frame < 60 * 60; ++frame) {
            const f64 t = frame * dt;
            auto t0 = std::chrono::steady_clock::now();
            ocean.update(t, dt);
            auto t1 = std::chrono::steady_clock::now();
            buoy.apply(water, dt);
            auto t2 = std::chrono::steady_clock::now();
            ocean_ms += std::chrono::duration<f64, std::milli>(t1 - t0).count();
            buoy_ms += std::chrono::duration<f64, std::milli>(t2 - t1).count();
            world.Update(dt, 1, &temp, &jobs);
            const JPH::RVec3 p = bi.GetCenterOfMassPosition(barge);
            const JPH::Quat q = bi.GetRotation(barge);
            finite = finite && std::isfinite(p.GetY());
            const f32 surface = ocean.height_at(static_cast<f32>(p.GetX()), static_cast<f32>(p.GetZ()));
            if (frame >= 600) { // after 10 s of settling
                const f64 b = p.GetY(), w = surface;
                sum_b += b; sum_w += w; sum_bb += b * b; sum_ww += w * w; sum_bw += b * w; ++n;
                const f64 up = (q * JPH::Vec3::sAxisY()).GetY();
                max_tilt = std::max(max_tilt, std::acos(std::min(1.0, std::abs(up))) * 57.2957795);
                afloat = afloat && (b > surface - 2.0 * half.GetY()) && (b < surface + 2.0 * half.GetY());
            }
        }
        const f64 mb = sum_b / n, mw = sum_w / n;
        const f64 cov = sum_bw / n - mb * mw;
        const f64 corr = cov / std::sqrt((sum_bb / n - mb * mb) * (sum_ww / n - mw * mw));
        const f64 mean_draft = (mw - mb) + half.GetY(); // bottom below mean surface
        std::printf("sea: Hs %.2f m (spectrum), realised %.2f m, peak wavelength %.1f m\n", info.significant_wave_height,
                    4.0 * std::sqrt(ocean.height_variance()), info.peak_wavelength);
        std::printf("barge 12x4x2 m @400 kg/m3: mean draft %.3f m (static 0.800), heave/surface corr %.3f, max tilt %.1f deg\n",
                    mean_draft, corr, max_tilt);
        std::printf("cost per frame: ocean CPU 64^2x3 %.3f ms, buoyancy %.3f ms\n", ocean_ms / 3600.0, buoy_ms / 3600.0);
        CHECK(finite);
        CHECK(afloat);
        CHECK(std::abs(mean_draft - 0.8) < 0.15);
        CHECK(corr > 0.6);
        CHECK(max_tilt < 30.0);
    }
    JPH::UnregisterTypes();
    delete JPH::Factory::sInstance;
    JPH::Factory::sInstance = nullptr;
    std::printf(failures ? "ocean+buoyancy e2e: %d failures\n" : "ocean+buoyancy e2e: all passed\n", failures);
    return failures ? 1 : 0;
}
