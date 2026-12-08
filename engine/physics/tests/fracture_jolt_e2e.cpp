// End-to-end: bake a fracture asset, run it inside a real Jolt 5.2 world through
// FractureBridge + JoltFractureBackend, blast it, simulate 3 s and check the physics.
#include "nova/physics/fracture.hpp"
#include "nova/physics/fracture_bridge.hpp"
#include "nova/physics/fracture_runtime.hpp"
#include "nova/physics/jolt_fracture_backend.hpp"

#include <Jolt/Jolt.h>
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
#include <memory>

using namespace nova;
using namespace nova::physics;

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)

namespace {
constexpr JPH::ObjectLayer kStaticLayer = 0;
constexpr JPH::ObjectLayer kMovingLayer = 1;

class PairFilter final : public JPH::ObjectLayerPairFilter {
public:
    bool ShouldCollide(JPH::ObjectLayer a, JPH::ObjectLayer b) const override {
        return a == kMovingLayer || b == kMovingLayer;
    }
};
class BroadPhaseLayers final : public JPH::BroadPhaseLayerInterface {
public:
    JPH::uint GetNumBroadPhaseLayers() const override { return 2; }
    JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer layer) const override { return JPH::BroadPhaseLayer(static_cast<JPH::uint8>(layer)); }
#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
    const char* GetBroadPhaseLayerName(JPH::BroadPhaseLayer layer) const override { return layer.GetValue() == 0 ? "static" : "moving"; }
#endif
};
class ObjectVsBroadPhase final : public JPH::ObjectVsBroadPhaseLayerFilter {
public:
    bool ShouldCollide(JPH::ObjectLayer layer, JPH::BroadPhaseLayer bp) const override {
        return layer == kMovingLayer || bp.GetValue() == kMovingLayer;
    }
};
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
        world.Init(8192, 0, 16384, 8192, bp, ovb, pairs);
        JPH::BodyInterface& bodies = world.GetBodyInterface();
        bodies.CreateAndAddBody(JPH::BodyCreationSettings(new JPH::BoxShape(JPH::Vec3(50, 1, 50)), JPH::RVec3(0, -1, 0),
                                                          JPH::Quat::sIdentity(), JPH::EMotionType::Static, kStaticLayer),
                                JPH::EActivation::DontActivate);

        // 4 x 3 x 0.3 m concrete wall standing on the ground, impact-clustered fracture.
        const ConvexMesh wall = make_box_mesh({2.0f, 1.5f, 0.15f}, {0.0f, 1.5f, 0.0f});
        FractureParams params;
        params.pattern = FracturePattern::Clustered;
        params.cell_count = 160;
        params.impact_point = {0.0f, 1.2f, 0.15f};
        params.impact_radius = 0.9f;
        params.seed = 7;
        auto asset = std::make_shared<FractureAsset>();
        std::string err;
        const auto t_bake = std::chrono::steady_clock::now();
        CHECK(fracture({&wall, 1}, params, fracture_material(FractureMaterialPreset::Concrete), *asset, &err));
        const f64 bake_ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t_bake).count();
        CHECK(asset->validate().empty());
        const f64 total_mass = asset->total_piece_volume() * asset->material.density;
        std::printf("bake: %zu pieces, %zu bonds in %.1f ms, mass %.1f kg (expected %.1f)\n", asset->pieces.size(),
                    asset->bonds.size(), bake_ms, total_mass, 4.0 * 3.0 * 0.3 * 2400.0);

        FractureSystem fractures;
        JoltFractureBackend backend(bodies, kMovingLayer, kStaticLayer);
        FractureBridge bridge(fractures, backend);
        FractureInstanceDesc desc;
        desc.asset = asset;
        const FractureInstanceId inst = fractures.add_instance(desc);
        CHECK(inst != kInvalidFractureInstance);
        bridge.update();
        CHECK(bridge.body_count() == 1);
        CHECK(fractures.cluster(fractures.clusters_of(inst).at(0))->anchored);

        // Contact charge: ~40 MPa peak reflected overpressure (concrete tensile strength is 3 MPa), 1.5 m radius.
        const math::Vec3 blast{0.0f, 1.2f, 0.5f};
        fractures.apply_blast(blast, 1.5f, 4.0e7f);
        bridge.update();
        const usize broken = fractures.bond_breaks().size();
        f64 mass_sum = 0.0;
        usize dynamic = 0, anchored = 0;
        for (FractureClusterId c : fractures.clusters_of(inst)) {
            const FractureCluster* cl = fractures.cluster(c);
            mass_sum += cl->mass_kg;
            (cl->anchored ? anchored : dynamic)++;
            if (!cl->anchored) {
                // Host side of the blast: push loose debris away from the charge.
                const math::Vec3 com = fractures.cluster_world_com(c);
                math::Vec3 dir = com - blast;
                const f32 d = std::max(math::length(dir), 0.05f);
                dir = dir * (1.0f / d);
                const f32 speed = 12.0f * std::max(0.0f, 1.0f - d / 2.5f);
                bodies.AddImpulse(JoltFractureBackend::to_body_id(bridge.body_of(c)),
                                  JPH::Vec3(dir.x, dir.y, dir.z) * (speed * cl->mass_kg));
            }
        }
        std::printf("blast: %zu bonds broke -> %zu clusters (%zu dynamic, %zu anchored), %zu Jolt bodies\n", broken,
                    dynamic + anchored, dynamic, anchored, bridge.body_count());
        CHECK(broken > 0);
        CHECK(dynamic > 0);
        CHECK(anchored >= 1);
        CHECK(bridge.body_count() == dynamic + anchored);
        CHECK(std::abs(mass_sum - total_mass) <= 1e-3 * total_mass); // mass conserved across the split

        // Simulate 3 s at 60 Hz with the bridge syncing every frame.
        f64 sim_ms = 0.0;
        for (int frame = 0; frame < 180; ++frame) {
            const auto t0 = std::chrono::steady_clock::now();
            world.Update(1.0f / 60.0f, 1, &temp, &jobs);
            bridge.update();
            sim_ms += std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
        }

        f32 min_y = 1e9f;
        f64 travelled = 0.0;
        bool finite = true;
        usize moved = 0;
        for (FractureClusterId c : fractures.clusters_of(inst)) {
            const FractureCluster* cl = fractures.cluster(c);
            if (cl->anchored) continue;
            const math::Vec3 com = fractures.cluster_world_com(c);
            finite = finite && std::isfinite(com.x) && std::isfinite(com.y) && std::isfinite(com.z);
            // Lowest world vertex of the cluster: nothing may tunnel through the ground.
            const math::Mat4 m = math::compose(cl->position, cl->rotation, {1.0f, 1.0f, 1.0f});
            for (u32 p : cl->pieces) {
                for (const math::Vec3& v : asset->pieces[p].vertices) min_y = std::min(min_y, math::transform_point(m, v).y);
            }
            const math::Vec3 rest = cl->mass.center_of_mass; // asset frame == initial world frame
            const f64 dist = math::length(com - rest);
            travelled += dist;
            if (dist > 0.1) ++moved;
        }
        std::printf("after 3 s: %zu/%zu debris clusters moved >10 cm, mean travel %.2f m, lowest point y=%.3f m, "
                    "sim+bridge %.2f ms/frame\n",
                    moved, dynamic, dynamic ? travelled / static_cast<f64>(dynamic) : 0.0, min_y, sim_ms / 180.0);
        CHECK(finite);
        CHECK(moved >= dynamic / 2);
        // No tunnelling below the ground plane. min_y is measured on the render mesh, whose sharp corners stick out
        // past the rounded convex-radius hull (<= 2 cm) and the 2 mm fracture gap; resting and impact contacts may
        // also sink by Jolt's penetration slop (2 cm). A piece that tunnels ends up far below the 2 m thick ground.
        CHECK(min_y > -0.1f);
    }
    JPH::UnregisterTypes();
    delete JPH::Factory::sInstance;
    JPH::Factory::sInstance = nullptr;
    std::printf(failures ? "jolt e2e: %d failures\n" : "jolt e2e: all passed\n", failures);
    return failures ? 1 : 0;
}
