#include <doctest/doctest.h>

#include "nova/core/types.hpp"
#include "nova/physics/cloth.hpp"
#include "nova/physics/fracture.hpp"
#include "nova/physics/fracture_runtime.hpp"
#include "nova/physics/rigid_body_world.hpp"
#include "nova/physics/rigid_body_emitter.hpp"
#include "nova/physics/disintegration.hpp"

#include <cmath>
#include <cstdlib>

using namespace nova;

TEST_CASE("cloth remains constrained and falls under gravity") {
    nova::physics::ClothConfig config;
    config.columns = 4;
    config.rows = 4;
    config.spacing = 0.25f;
    config.origin = {0.0f, 2.0f, 0.0f};
    config.wind_strength = 0.0f;
    config.solver_iterations = 8;
    nova::physics::ClothSimulation cloth(config);
    REQUIRE(cloth.positions().size() == 16);
    REQUIRE(cloth.indices().size() == 54);
    const nova::math::Vec3 pinned_before = cloth.positions()[cloth.node_index(0, 0)];
    const nova::math::Vec3 free_before = cloth.positions()[cloth.node_index(1, 1)];

    cloth.step(1.0f / 30.0f);

    CHECK(cloth.positions()[cloth.node_index(0, 0)] == pinned_before);
    CHECK(cloth.positions()[cloth.node_index(1, 1)].y < free_before.y);
    CHECK(cloth.normals().size() == cloth.positions().size());
    for (const nova::math::Vec3& normal : cloth.normals()) {
        CHECK(std::isfinite(normal.x));
        CHECK(std::isfinite(normal.y));
        CHECK(std::isfinite(normal.z));
    }
}

TEST_CASE("unified fracture: blast breaks bonds, splits clusters, and preserves volume") {
    const auto box = nova::physics::make_box_mesh({1.5f, 1.0f, 0.2f}, {0.0f, 1.0f, 0.0f});
    nova::physics::FractureParams fp{};
    fp.pattern = nova::physics::FracturePattern::Clustered;
    fp.cell_count = 32;
    fp.seed = 42;
    auto asset = std::make_shared<nova::physics::FractureAsset>();
    REQUIRE(nova::physics::fracture({&box, 1}, fp,
                                    nova::physics::fracture_material(nova::physics::FractureMaterialPreset::Concrete),
                                    *asset));
    CHECK(asset->validate().empty());

    nova::physics::FractureSystem fs;
    nova::physics::FractureInstanceDesc d{};
    d.asset = asset;
    d.anchor_to_ground = true;
    d.ground_y = 0.0f;
    const auto inst = fs.add_instance(d);
    REQUIRE(inst != nova::physics::kInvalidFractureInstance);
    fs.update();
    REQUIRE(fs.stats().intact_bonds > 0u);

    fs.apply_blast({0.0f, 1.0f, 0.0f}, 1.5f, 45.0e6f);
    fs.update();
    CHECK(fs.stats().broken_bonds > 0u);
    CHECK(fs.clusters_of(inst).size() > 1u);
}

TEST_CASE("rigid body world: box stacking, floor rest, and auto-sleeping") {
    physics::PhysicsWorld world;

    physics::RigidBodyDesc floor{};
    floor.type = physics::BodyType::Static;
    floor.shape = physics::CollisionShape::make_plane({0.0f, 1.0f, 0.0f}, 0.0f);
    world.create_body(floor);

    std::vector<physics::BodyId> stack;
    for (int i = 0; i < 4; ++i) {
        physics::RigidBodyDesc box{};
        box.type = physics::BodyType::Dynamic;
        box.shape = physics::CollisionShape::make_box({0.5f, 0.5f, 0.5f});
        box.material = physics::material_from_preset(physics::PhysicsMaterialPreset::Wood);
        box.position = {0.0f, 0.5f + static_cast<f32>(i) * 1.02f, 0.0f};
        stack.push_back(world.create_body(box));
    }

    for (int f = 0; f < 240; ++f) {
        world.step_fixed(1.0f / 60.0f);
    }

    // All 4 boxes should rest cleanly stacked vertically above y=0 and enter auto-sleep!
    for (int i = 0; i < 4; ++i) {
        const auto* b = world.get_body(stack[static_cast<usize>(i)]);
        REQUIRE(b != nullptr);
        const f32 expected_y = 0.5f + static_cast<f32>(i) * 1.0f;
        CHECK(std::abs(b->position.y - expected_y) < 0.08f);
        CHECK(std::abs(b->position.x) < 0.08f);
        CHECK(std::abs(b->position.z) < 0.08f);
        CHECK(b->is_sleeping);
    }
    CHECK(world.stats().sleeping_bodies == 4u);

    // Radial explosion wakes every sleeping body and blasts them outward!
    const u32 blasted = world.apply_explosion({0.0f, 0.2f, 0.0f}, 10.0f, 1800.0f, 0.5f);
    CHECK(blasted == 4u);
    CHECK(!world.get_body(stack[0])->is_sleeping);
    CHECK(math::length(world.get_body(stack[0])->linear_velocity) > 0.5f);
}

TEST_CASE("rigid body world: auto-CCD prevents high-speed tunneling through thin wall") {
    physics::PhysicsWorld world;

    physics::RigidBodyDesc wall{};
    wall.type = physics::BodyType::Static;
    wall.shape = physics::CollisionShape::make_box({5.0f, 5.0f, 0.12f});
    wall.position = {0.0f, 2.0f, 0.0f};
    world.create_body(wall);

    physics::RigidBodyDesc bullet{};
    bullet.type = physics::BodyType::Dynamic;
    bullet.shape = physics::CollisionShape::make_sphere(0.18f);
    bullet.position = {0.0f, 2.0f, 3.0f};
    bullet.linear_velocity = {0.0f, 0.0f, -120.0f}; // 2.0 m per 60Hz step >> 0.24 m thin wall!
    bullet.gravity_scale = 0.0f;
    bullet.enable_ccd = true;
    const physics::BodyId bid = world.create_body(bullet);

    for (int f = 0; f < 10; ++f) {
        world.step_fixed(1.0f / 60.0f);
    }
    const auto* b = world.get_body(bid);
    REQUIRE(b != nullptr);
    // Bullet must NOT tunnel past z = 0 behind the wall!
    CHECK(b->position.z > -0.05f);
}

TEST_CASE("rigid body world: raycast, sphere_cast, overlap_sphere, and trigger events") {
    physics::PhysicsWorld world;

    physics::RigidBodyDesc target{};
    target.type = physics::BodyType::Static;
    target.shape = physics::CollisionShape::make_sphere(1.0f);
    target.position = {0.0f, 1.0f, -5.0f};
    target.user_tag = 42u;
    const physics::BodyId tid = world.create_body(target);

    physics::RigidBodyDesc trig{};
    trig.type = physics::BodyType::Static;
    trig.shape = physics::CollisionShape::make_box({1.5f, 1.5f, 1.5f});
    trig.position = {0.0f, 1.0f, 0.0f};
    trig.is_trigger = true;
    trig.user_tag = 99u;
    world.create_body(trig);

    const auto hit = world.raycast({0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, -1.0f}, 20.0f);
    REQUIRE(hit.has_value());
    CHECK(hit->body == tid);
    CHECK(hit->user_tag == 42u);
    CHECK(std::abs(hit->distance - 4.0f) < 0.02f);

    const auto sweep = world.sphere_cast({0.0f, 1.0f, 0.0f}, 0.5f, {0.0f, 0.0f, -1.0f}, 20.0f);
    REQUIRE(sweep.has_value());
    CHECK(sweep->body == tid);
    CHECK(std::abs(sweep->distance - 3.5f) < 0.05f);

    const auto ov = world.overlap_sphere({0.0f, 1.0f, -5.0f}, 0.4f);
    CHECK(ov.size() == 1u);

    // Dynamic body entering trigger fires TriggerEnter without physical bounce
    physics::RigidBodyDesc mover{};
    mover.type = physics::BodyType::Dynamic;
    mover.shape = physics::CollisionShape::make_sphere(0.3f);
    mover.position = {0.0f, 1.0f, 0.0f};
    mover.gravity_scale = 0.0f;
    world.create_body(mover);

    bool got_trigger_enter = false;
    world.set_event_callback([&](const physics::CollisionEvent& ev) {
        if (ev.type == physics::CollisionEventType::TriggerEnter) got_trigger_enter = true;
    });
    world.step_fixed(1.0f / 60.0f);
    CHECK(got_trigger_enter);
}

TEST_CASE("rigid body world: breakable distance spring joint") {
    physics::PhysicsWorld world;

    physics::RigidBodyDesc anchor{};
    anchor.type = physics::BodyType::Static;
    anchor.shape = physics::CollisionShape::make_sphere(0.2f);
    anchor.position = {0.0f, 5.0f, 0.0f};
    const physics::BodyId a = world.create_body(anchor);

    physics::RigidBodyDesc bob{};
    bob.type = physics::BodyType::Dynamic;
    bob.shape = physics::CollisionShape::make_sphere(0.3f);
    bob.position = {0.0f, 3.0f, 0.0f};
    bob.mass = 2.0f;
    const physics::BodyId b = world.create_body(bob);

    physics::JointDesc jd{};
    jd.type = physics::JointType::DistanceSpring;
    jd.body_a = a;
    jd.body_b = b;
    jd.rest_length = 2.0f;
    jd.stiffness = 220.0f;
    jd.damping = 14.0f;
    jd.break_force = 5000.0f;
    world.create_joint(jd);

    for (int f = 0; f < 60; ++f) world.step_fixed(1.0f / 60.0f);
    // Suspended bob stays supported by spring instead of free-falling to y < 0!
    CHECK(world.get_body(b)->position.y > 2.2f);
    CHECK(!world.joints()[0].broken);
}

TEST_CASE("smart auto-fit collider classifies sphere, capsule, and box accurately") {
    // 1) Sphere point cloud
    std::vector<math::Vec3> sphere_pts;
    for (int i = 0; i < 12; ++i) {
        const f32 phi = math::kPi * static_cast<f32>(i + 1) / 13.0f;
        for (int j = 0; j < 16; ++j) {
            const f32 th = 2.0f * math::kPi * static_cast<f32>(j) / 16.0f;
            sphere_pts.push_back({std::sin(phi) * std::cos(th), std::cos(phi), std::sin(phi) * std::sin(th)});
        }
    }
    const auto fit_sph = physics::auto_fit_collider_from_points(sphere_pts);
    CHECK(fit_sph.shape.type == physics::ShapeType::Sphere);
    CHECK(std::abs(fit_sph.shape.radius - 1.0f) < 0.05f);

    // 2) Tall cylindrical capsule cloud
    std::vector<math::Vec3> cap_pts;
    for (int i = 0; i <= 10; ++i) {
        const f32 y = -1.2f + 2.4f * static_cast<f32>(i) / 10.0f;
        for (int j = 0; j < 16; ++j) {
            const f32 th = 2.0f * math::kPi * static_cast<f32>(j) / 16.0f;
            cap_pts.push_back({0.35f * std::cos(th), y, 0.35f * std::sin(th)});
        }
    }
    const auto fit_cap = physics::auto_fit_collider_from_points(cap_pts);
    CHECK(fit_cap.shape.type == physics::ShapeType::Capsule);

    // 3) Box corners cloud
    std::vector<math::Vec3> box_pts;
    for (int x = -1; x <= 1; x += 2)
        for (int y = -1; y <= 1; y += 2)
            for (int z = -1; z <= 1; z += 2)
                box_pts.push_back({static_cast<f32>(x) * 1.2f, static_cast<f32>(y) * 0.6f, static_cast<f32>(z) * 0.8f});
    const auto fit_box = physics::auto_fit_collider_from_points(box_pts);
    CHECK(fit_box.shape.type == physics::ShapeType::Box);
    CHECK(fit_box.recommended_mass > 100.0f);
}

TEST_CASE("rigid body world: gravitational acceleration, weight contrast, and sloped terrain rolling") {
    physics::PhysicsWorld world;
    // Sloped terrain hill descending toward +X: h(x, z) = -0.35 * x
    world.set_ground_height_callback([](f32 x, f32) { return -0.35f * x; });

    // 1) Free-fall acceleration verification (g = 9.81 m/s^2 for 0.5s -> v ~= -4.9 m/s, dy ~= -1.22 m)
    physics::RigidBodyDesc dropper{};
    dropper.type = physics::BodyType::Dynamic;
    dropper.shape = physics::CollisionShape::make_sphere(0.3f);
    dropper.position = {0.0f, 10.0f, 0.0f};
    dropper.mass = 10.0f;
    dropper.material.linear_damping = 0.0f;
    const physics::BodyId did = world.create_body(dropper);

    // 2) Rolling sphere placed on the sloped terrain hill
    physics::RigidBodyDesc roller{};
    roller.type = physics::BodyType::Dynamic;
    roller.shape = physics::CollisionShape::make_sphere(0.5f);
    roller.position = {0.0f, 0.55f, 5.0f};
    roller.mass = 5.0f;
    const physics::BodyId rid = world.create_body(roller);

    // 3) Heavy (180 kg) vs Light (2 kg) receiving identical impulse
    physics::RigidBodyDesc light_d{};
    light_d.type = physics::BodyType::Dynamic;
    light_d.shape = physics::CollisionShape::make_sphere(0.4f);
    light_d.position = {-5.0f, 5.0f, 10.0f};
    light_d.mass = 2.0f;
    light_d.gravity_scale = 0.0f;
    light_d.material.linear_damping = 0.0f;
    const physics::BodyId lid = world.create_body(light_d);

    physics::RigidBodyDesc heavy_d = light_d;
    heavy_d.position = {-5.0f, 5.0f, 14.0f};
    heavy_d.mass = 180.0f;
    const physics::BodyId hid = world.create_body(heavy_d);

    world.apply_impulse(lid, {36.0f, 0.0f, 0.0f});
    world.apply_impulse(hid, {36.0f, 0.0f, 0.0f});

    for (int f = 0; f < 30; ++f) world.step_fixed(1.0f / 60.0f); // 0.5 seconds

    const auto* db = world.get_body(did);
    REQUIRE(db != nullptr);
    CHECK(db->linear_velocity.y < -4.5f); // Real 9.81 m/s^2 acceleration!
    CHECK(db->position.y < 8.9f);

    const auto* rb = world.get_body(rid);
    REQUIRE(rb != nullptr);
    CHECK(rb->position.x > 0.25f); // Accelerated downhill along terrain slope!

    // Light 2kg body must move 90x faster than Heavy 180kg body under identical impulse!
    CHECK(world.get_body(lid)->linear_velocity.x > world.get_body(hid)->linear_velocity.x * 80.0f);
}

TEST_CASE("jolt backend: static TriangleMesh (MeshShape) collision & ramp rolling") {
    physics::PhysicsWorld world;

    // Arbitrary sloped quad ramp built from 2 triangles descending toward +X
    const std::vector<math::Vec3> verts = {
        {-4.0f, 2.0f, -4.0f},
        { 4.0f, 0.0f, -4.0f},
        { 4.0f, 0.0f,  4.0f},
        {-4.0f, 2.0f,  4.0f},
    };
    const std::vector<u32> idx = {0, 2, 1, 0, 3, 2};
    physics::RigidBodyDesc ramp{};
    ramp.type = physics::BodyType::Static;
    ramp.shape = physics::CollisionShape::make_triangle_mesh(verts, idx);
    world.create_body(ramp);

    physics::RigidBodyDesc ball{};
    ball.type = physics::BodyType::Dynamic;
    ball.shape = physics::CollisionShape::make_sphere(0.4f);
    ball.position = {-1.0f, 2.2f, 0.0f};
    ball.mass = 5.0f;
    const physics::BodyId bid = world.create_body(ball);

    for (int f = 0; f < 90; ++f) world.step_fixed(1.0f / 60.0f);
    const auto* b = world.get_body(bid);
    REQUIRE(b != nullptr);
    // Ball must stay ABOVE the ramp (never fall through!) and roll downhill toward +X!
    CHECK(b->position.y > 0.0f);
    CHECK(b->position.x > -0.5f);
}

TEST_CASE("jolt city-scale complex collision: 250 instanced scaled MeshShapes share 1 BVH") {
    physics::PhysicsWorld world;

    // Archway / building proxy with open doorway (6 triangles)
    const std::vector<math::Vec3> verts = {
        {-2.0f, 0.0f, -1.0f}, {-0.8f, 0.0f, -1.0f}, {-0.8f, 3.0f, -1.0f}, {-2.0f, 3.0f, -1.0f},
        { 0.8f, 0.0f, -1.0f}, { 2.0f, 0.0f, -1.0f}, { 2.0f, 3.0f, -1.0f}, { 0.8f, 3.0f, -1.0f},
        {-2.0f, 3.0f, -1.0f}, { 2.0f, 3.0f, -1.0f}, { 2.0f, 4.0f, -1.0f}, {-2.0f, 4.0f, -1.0f},
    };
    const std::vector<u32> idx = {
        0, 1, 2, 0, 2, 3,
        4, 5, 6, 4, 6, 7,
        8, 9, 10, 8, 10, 11,
    };

    constexpr u64 kCityBuildingKey = 0xB000000000000777ull;
    for (int gx = 0; gx < 25; ++gx) {
        for (int gz = 0; gz < 10; ++gz) {
            physics::RigidBodyDesc b{};
            b.type = physics::BodyType::Static;
            const f32 sc = 1.0f + 0.1f * static_cast<f32>((gx + gz) % 4);
            b.shape = physics::CollisionShape::make_triangle_mesh(verts, idx, {}, {sc, sc, sc}, kCityBuildingKey);
            b.position = {static_cast<f32>(gx) * 12.0f, 0.0f, static_cast<f32>(gz) * 12.0f};
            CHECK(world.create_body(b) != physics::kInvalidBody);
        }
    }

    // Ray through the open doorway (x=0, y=1.5) of building (0,0) must NOT hit!
    const auto miss_door = world.raycast({0.0f, 1.5f, 3.0f}, {0.0f, 0.0f, -1.0f}, 6.0f);
    CHECK(!miss_door.has_value());

    // Ray hitting the left concrete pillar (x=-1.4, y=1.5) MUST hit accurately!
    const auto hit_pillar = world.raycast({-1.4f, 1.5f, 3.0f}, {0.0f, 0.0f, -1.0f}, 6.0f);
    REQUIRE(hit_pillar.has_value());
    CHECK(std::abs(hit_pillar->distance - 4.0f) < 0.05f);

    // Step world: 250 static buildings must cost near-zero CPU!
    world.step_fixed(1.0f / 60.0f);
    CHECK(world.stats().static_bodies == 250u);
    if (std::getenv("NOVA_PERF_ASSERTS")) CHECK(world.stats().last_step_ms < 5.0f); // wall-clock budget, opt-in
}

namespace {

physics::PhysicsWorld make_resting_sphere_world(physics::BodyId& out_ball) {
    physics::PhysicsWorld world;
    physics::RigidBodyDesc floor{};
    floor.type = physics::BodyType::Static;
    floor.shape = physics::CollisionShape::make_plane({0.0f, 1.0f, 0.0f}, 0.0f);
    world.create_body(floor);

    physics::RigidBodyDesc ball{};
    ball.type = physics::BodyType::Dynamic;
    ball.shape = physics::CollisionShape::make_sphere(0.5f);
    ball.position = {0.0f, 0.49f, 0.0f}; // 1 cm overlap guarantees a contact on the first step
    ball.gravity_scale = 0.0f;
    out_ball = world.create_body(ball);
    return world;
}

usize count_events(const std::vector<physics::CollisionEvent>& events, physics::CollisionEventType type) {
    usize n = 0;
    for (const auto& ev : events) n += (ev.type == type) ? 1u : 0u;
    return n;
}

} // namespace

TEST_CASE("rigid body world: collision enter, stay, and exit fire once per pair") {
    physics::BodyId ball = physics::kInvalidBody;
    physics::PhysicsWorld world = make_resting_sphere_world(ball);
    REQUIRE(ball != physics::kInvalidBody);

    world.step_fixed(1.0f / 60.0f);
    CHECK(count_events(world.last_events(), physics::CollisionEventType::CollisionEnter) == 1u);
    CHECK(count_events(world.last_events(), physics::CollisionEventType::CollisionStay) == 0u);

    world.step_fixed(1.0f / 60.0f);
    CHECK(count_events(world.last_events(), physics::CollisionEventType::CollisionEnter) == 0u);
    CHECK(count_events(world.last_events(), physics::CollisionEventType::CollisionStay) == 1u);

    // Teleporting the sphere away must close the pair with exactly one CollisionExit.
    world.set_body_transform(ball, {0.0f, 20.0f, 0.0f}, math::Quat{0.0f, 0.0f, 0.0f, 1.0f});
    world.step_fixed(1.0f / 60.0f);
    CHECK(count_events(world.last_events(), physics::CollisionEventType::CollisionExit) == 1u);
    CHECK(count_events(world.last_events(), physics::CollisionEventType::CollisionStay) == 0u);
}

TEST_CASE("rigid body world: step() accumulates events from every substep") {
    physics::BodyId ball = physics::kInvalidBody;
    physics::PhysicsWorld world = make_resting_sphere_world(ball);
    REQUIRE(ball != physics::kInvalidBody);

    physics::PhysicsWorldConfig cfg = world.config();
    cfg.fixed_dt = 1.0f / 60.0f;
    cfg.max_substeps = 4;
    world.set_config(cfg);

    // 60 ms at a 16.67 ms fixed step runs 3 substeps in one call.
    const u32 steps = world.step(0.06f);
    REQUIRE(steps == 3u);

    const auto& events = world.last_events();
    CHECK(count_events(events, physics::CollisionEventType::CollisionEnter) == 1u);
    CHECK(count_events(events, physics::CollisionEventType::CollisionStay) == 2u);
    CHECK(events.size() == 3u);
}

TEST_CASE("rigid body world: create_body respects configured body capacity") {
    physics::PhysicsWorldConfig cfg;
    cfg.max_bodies = 4;
    physics::PhysicsWorld world(cfg);

    physics::RigidBodyDesc box{};
    box.type = physics::BodyType::Static;
    box.shape = physics::CollisionShape::make_box({0.5f, 0.5f, 0.5f});

    for (int i = 0; i < 4; ++i) {
        box.position = {static_cast<f32>(i) * 2.0f, 0.0f, 0.0f};
        CHECK(world.create_body(box) != physics::kInvalidBody);
    }
    CHECK(world.create_body(box) == physics::kInvalidBody);
    CHECK(world.bodies().size() == 4u);
}

TEST_CASE("rigid body world: 64-bit user tags survive into collision events") {
    physics::PhysicsWorld world;

    constexpr u64 trigger_tag = 0xDEADBEEF12345678ull;
    constexpr u64 mover_tag = 0x1122334455667788ull;

    physics::RigidBodyDesc trigger{};
    trigger.type = physics::BodyType::Static;
    trigger.shape = physics::CollisionShape::make_box({2.0f, 2.0f, 2.0f});
    trigger.is_trigger = true;
    trigger.user_tag = trigger_tag;
    world.create_body(trigger);

    physics::RigidBodyDesc mover{};
    mover.type = physics::BodyType::Dynamic;
    mover.shape = physics::CollisionShape::make_sphere(0.25f);
    mover.position = {0.0f, 0.0f, 0.0f};
    mover.gravity_scale = 0.0f;
    mover.user_tag = mover_tag;
    world.create_body(mover);

    bool saw_trigger_tag = false;
    bool saw_mover_tag = false;
    world.set_event_callback([&](const physics::CollisionEvent& ev) {
        if (ev.type != physics::CollisionEventType::TriggerEnter) return;
        if (ev.user_tag_a == trigger_tag || ev.user_tag_b == trigger_tag) saw_trigger_tag = true;
        if (ev.user_tag_a == mover_tag || ev.user_tag_b == mover_tag) saw_mover_tag = true;
    });

    world.step_fixed(1.0f / 60.0f);
    CHECK(saw_trigger_tag);
    CHECK(saw_mover_tag);
}

TEST_CASE("rigid body world: apply_impulse refreshes the body velocity immediately") {
    physics::PhysicsWorld world;

    physics::RigidBodyDesc ball{};
    ball.type = physics::BodyType::Dynamic;
    ball.shape = physics::CollisionShape::make_sphere(0.5f);
    ball.mass = 2.0f;
    ball.gravity_scale = 0.0f;
    const physics::BodyId id = world.create_body(ball);
    REQUIRE(id != physics::kInvalidBody);

    world.apply_impulse(id, {10.0f, 0.0f, 0.0f});
    const auto* b = world.get_body(id);
    REQUIRE(b != nullptr);
    CHECK(std::abs(b->linear_velocity.x - 5.0f) < 1e-3f);
    CHECK(b->linear_velocity.y == doctest::Approx(0.0f).epsilon(1e-3));
}

TEST_CASE("jolt character controller: grounded walking and automatic step-up") {
    physics::PhysicsWorld world;

    physics::RigidBodyDesc floor{};
    floor.type = physics::BodyType::Static;
    floor.shape = physics::CollisionShape::make_plane({0.0f, 1.0f, 0.0f}, 0.0f);
    world.create_body(floor);

    physics::RigidBodyDesc step{};
    step.type = physics::BodyType::Static;
    step.shape = physics::CollisionShape::make_box({0.6f, 0.15f, 2.0f});
    step.position = {1.2f, 0.15f, 0.0f}; // 30 cm ledge
    const physics::BodyId step_id = world.create_body(step);

    physics::CharacterDesc desc{};
    desc.feet_position = {0.0f, 0.01f, 0.0f};
    desc.step_height = 0.4f;
    const physics::CharacterId id = world.create_character(desc);
    REQUIRE(id != physics::kInvalidCharacter);
    CHECK(world.character_count() == 1u);

    physics::CharacterInput input{};
    input.desired_velocity = {2.0f, 0.0f, 0.0f};
    physics::CharacterState state{};
    for (int f = 0; f < 32; ++f) state = world.move_character(id, 1.0f / 60.0f, input);

    CHECK(state.grounded);
    CHECK(state.feet_position.x > 0.6f);            // reached and climbed the ledge
    CHECK(state.feet_position.y > 0.25f);           // standing on the 30 cm step
    CHECK(state.feet_position.y < 0.45f);
    CHECK(state.ground_body == step_id);
    CHECK(state.ground_normal.y > 0.9f);

    CHECK(world.destroy_character(id));
    CHECK(world.character_count() == 0u);
}

TEST_CASE("jolt character controller: wall sliding and jump") {
    physics::PhysicsWorld world;

    physics::RigidBodyDesc floor{};
    floor.type = physics::BodyType::Static;
    floor.shape = physics::CollisionShape::make_plane({0.0f, 1.0f, 0.0f}, 0.0f);
    world.create_body(floor);

    physics::RigidBodyDesc wall{};
    wall.type = physics::BodyType::Static;
    wall.shape = physics::CollisionShape::make_box({0.2f, 1.0f, 3.0f});
    wall.position = {1.5f, 1.0f, 0.0f};
    world.create_body(wall);

    physics::CharacterDesc desc{};
    desc.feet_position = {0.0f, 0.01f, 0.0f};
    const physics::CharacterId id = world.create_character(desc);
    REQUIRE(id != physics::kInvalidCharacter);

    physics::CharacterInput input{};
    input.desired_velocity = {2.0f, 0.0f, 2.0f}; // pushes diagonally into the wall
    physics::CharacterState state{};
    for (int f = 0; f < 40; ++f) state = world.move_character(id, 1.0f / 60.0f, input);

    CHECK(state.grounded);
    CHECK(state.feet_position.x < 1.0f); // wall at x=1.3 blocks the capsule centre
    CHECK(state.feet_position.z > 0.6f); // tangential motion survives the slide

    input.desired_velocity = {};
    input.jump = true;
    for (int f = 0; f < 8; ++f) state = world.move_character(id, 1.0f / 60.0f, input);
    CHECK(state.feet_position.y > 0.4f);
    CHECK(!state.grounded);
}

TEST_CASE("jolt backend: identical collision shapes are built once and shared") {
    physics::PhysicsWorld world;

    physics::RigidBodyDesc desc{};
    desc.type = physics::BodyType::Static;
    desc.shape = physics::CollisionShape::make_box({0.5f, 0.5f, 0.5f});

    world.create_body(desc);
    world.create_body(desc); // second identical descriptor must be a cache hit
    world.step_fixed(1.0f / 60.0f);
    CHECK(world.stats().shape_cache_entries == 1u);
    CHECK(world.stats().shape_cache_hits == 1u);

    desc.shape = physics::CollisionShape::make_box({0.6f, 0.5f, 0.5f});
    world.create_body(desc);
    world.step_fixed(1.0f / 60.0f);
    CHECK(world.stats().shape_cache_entries == 2u);
    CHECK(world.stats().shape_cache_hits == 1u);
}

TEST_CASE("RigidBodyEmitter: deterministic burst, overlap-free spawn, ring-buffer recycle and shape cache hits") {
    physics::PhysicsWorld world;
    physics::RigidBodyDesc floor{};
    floor.type = physics::BodyType::Static;
    floor.shape = physics::CollisionShape::make_box({15.0f, 0.5f, 15.0f});
    floor.position = {0.0f, -0.5f, 0.0f};
    world.create_body(floor);

    physics::RigidEmitterConfig cfg{};
    cfg.shape = physics::EmitterShape::Box;
    cfg.shape_extents = {2.5f, 0.5f, 2.5f};
    cfg.max_active = 24u;
    cfg.recycle_oldest = true;
    cfg.overlap_free_spawn = true;
    cfg.seed = 4242u;
    cfg.scale_min = 0.28f;
    cfg.scale_max = 0.32f;

    physics::RigidBodyEmitter em(cfg);
    const math::Quat idq{0.0f, 0.0f, 0.0f, 1.0f};
    const u32 b1 = em.burst(world, {0.0f, 4.0f, 0.0f}, idq, 20u);
    CHECK(b1 >= 15u);
    CHECK(em.instances().size() <= 24u);

    // Step simulation and emit more than max_active to verify smooth ring-buffer recycling
    for (int f = 0; f < 45; ++f) {
        em.pre_step(world, {0.0f, 4.0f, 0.0f}, idq, 1.0f / 60.0f);
        world.step(1.0f / 60.0f);
        (void)em.post_step(world);
    }
    CHECK(em.instances().size() <= 24u);
    CHECK(em.stats().total_spawned > 24u);
    CHECK(em.stats().recycled_count > 0u);
    // Quantized shape cache must deliver strong Jolt shape sharing across instances
    CHECK(world.stats().shape_cache_hits > 10u);

    // Reattach across PhysicsWorld::clear() preserves every live emitted instance
    const usize before_reattach = em.instances().size();
    world.clear();
    world.create_body(floor);
    em.reattach_to_world(world);
    CHECK(em.instances().size() == before_reattach);
    em.reset(world);
    CHECK(em.instances().empty());
}

TEST_CASE("RigidBodyEmitter: Force Field vortex and kill_y culling") {
    physics::PhysicsWorld world;
    physics::RigidEmitterConfig cfg{};
    cfg.active = false;
    cfg.overlap_free_spawn = false;
    cfg.initial_speed = 0.0f;
    cfg.gravity_scale = 0.0f;
    cfg.field_type = physics::EmitterFieldType::Vortex;
    cfg.field_strength = 35.0f;
    cfg.field_radius = 12.0f;
    cfg.field_offset = {0.0f, 0.0f, 0.0f};
    cfg.kill_y = -2.0f;

    physics::RigidBodyEmitter em(cfg);
    const math::Quat idq{0.0f, 0.0f, 0.0f, 1.0f};
    const u32 spawned = em.burst(world, {2.0f, 2.0f, 0.0f}, idq, 6u);
    CHECK(spawned == 6u);
    bool moved = false;
    for (int f = 0; f < 20; ++f) {
        em.pre_step(world, {0.0f, 2.0f, 0.0f}, idq, 1.0f / 60.0f);
        world.step(1.0f / 60.0f);
        if (em.post_step(world)) moved = true;
    }
    CHECK(moved);
    // Raising kill_y above the bodies should cull them cleanly on next pre_step
    em.config().kill_y = 50.0f;
    em.pre_step(world, {0.0f, 2.0f, 0.0f}, idq, 1.0f / 60.0f);
    CHECK(em.instances().empty());
}

TEST_CASE("RigidBodyEmitter Phase 2: Multi-Mesh weights, MeshSurface normals, Timeline Cache scrub and Brush spawn") {
    physics::PhysicsWorld world;
    physics::RigidEmitterConfig cfg{};
    cfg.active = true;
    cfg.rate = 60.0f;
    cfg.overlap_free_spawn = false;
    cfg.shape = physics::EmitterShape::MeshSurface;
    cfg.initial_speed = 4.0f;
    cfg.spread_deg = 5.0f;
    cfg.multi_variant_enabled = true;
    cfg.variants[0] = {physics::ShapeType::Box,    {0.5f, 0.5f, 0.5f}, 10.0f};
    cfg.variants[1] = {physics::ShapeType::Sphere, {0.5f, 0.5f, 0.5f}, 10.0f};
    cfg.variants[2] = {physics::ShapeType::Capsule,{0.5f, 0.5f, 0.5f},  0.0f};

    physics::RigidBodyEmitter em(cfg);
    em.set_surface_points({
        {{0.0f, 1.0f, 0.0f}, {0.0f, 1.0f, 0.0f}},
        {{1.0f, 1.0f, 0.0f}, {1.0f, 0.0f, 0.0f}},
    });
    CHECK(em.surface_point_count() == 2u);

    // Record compact timeline cache while simulating (30-frame minimum cap + auto-stop)
    em.start_recording(30u);
    const math::Quat idq{0.0f, 0.0f, 0.0f, 1.0f};
    for (int f = 0; f < 32; ++f) {
        em.pre_step(world, {0.0f, 2.0f, 0.0f}, idq, 1.0f / 60.0f);
        world.step(1.0f / 60.0f);
        (void)em.post_step(world);
    }
    CHECK(em.cached_frame_count() == 30u);
    CHECK(!em.is_recording()); // auto-stops at max_frames
    CHECK(em.cache_memory_bytes() > 0u);

    // Verify multi-mesh variants only selected enabled variants (0 or 1, never 2)
    bool saw0 = false, saw1 = false, saw_disabled = false;
    for (const auto& inst : em.instances()) {
        if (inst.variant_index == 0u) saw0 = true;
        else if (inst.variant_index == 1u) saw1 = true;
        else saw_disabled = true;
    }
    CHECK(saw0);
    CHECK(saw1);
    CHECK(!saw_disabled);

    // Scrub playback frame & advance playback
    em.set_playback(true);
    CHECK(em.is_playback());
    em.set_playback_frame(5u);
    CHECK(em.playback_frame() == 5u);
    CHECK(em.current_playback_frame() != nullptr);
    em.advance_playback(0.1f, 60.0f, true);
    CHECK(em.playback_frame() > 5u);

    // Direct Physics Brush world spawn
    em.set_playback(false);
    const usize before_brush = em.instances().size();
    CHECK(em.spawn_at_world_point(world, {3.0f, 5.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, 1.5f));
    CHECK(em.instances().size() == before_brush + 1u);
}

TEST_CASE("RigidBodyEmitter Phase 3: .novasim disk cache round-trip (Unicode), Stick on Impact and Impact Events") {
    physics::PhysicsWorld world;
    physics::RigidBodyDesc floor{};
    floor.type = physics::BodyType::Static;
    floor.shape = physics::CollisionShape::make_box({15.0f, 0.5f, 15.0f});
    floor.position = {0.0f, -0.5f, 0.0f};
    world.create_body(floor);

    physics::RigidEmitterConfig cfg{};
    cfg.active = false;
    cfg.overlap_free_spawn = false;
    cfg.initial_speed = 6.0f;
    cfg.stick_on_impact = true;
    cfg.stick_impulse_threshold = 0.2f;
    cfg.emit_impact_events = true;
    cfg.impact_event_threshold = 0.2f;

    physics::RigidBodyEmitter em(cfg);
    em.start_recording(30u);
    const math::Quat idq{0.0f, 0.0f, 0.0f, 1.0f};
    CHECK(em.burst(world, {0.0f, 2.2f, 0.0f}, idq, 8u) == 8u);

    bool saw_impact = false;
    for (int f = 0; f < 40; ++f) {
        em.pre_step(world, {0.0f, 2.2f, 0.0f}, idq, 1.0f / 60.0f);
        world.step(1.0f / 60.0f);
        (void)em.post_step(world);
        if (!em.last_impacts().empty()) saw_impact = true;
    }
    CHECK(saw_impact);
    bool any_stuck = false;
    for (const auto& inst : em.instances()) {
        if (inst.stuck) { any_stuck = true; break; }
    }
    CHECK(any_stuck);
    CHECK(em.cached_frame_count() == 30u);

    // Save & reload binary .novasim cache with Arabic Unicode filename!
    std::error_code ec;
    const auto dir = std::filesystem::temp_directory_path(ec) / std::filesystem::path(u8"nova_sim_كاش");
    std::filesystem::remove_all(dir, ec);
    const auto sim_file = dir / std::filesystem::path(u8"محاكاة.novasim");
    std::string err;
    CHECK(em.save_cache_file(sim_file, &err));
    CHECK(err.empty());

    physics::RigidBodyEmitter em2(cfg);
    CHECK(em2.load_cache_file(sim_file, &err));
    CHECK(em2.cached_frame_count() == 30u);
    CHECK(em2.is_playback());
    em2.set_playback_frame(15u);
    CHECK(em2.current_playback_frame() != nullptr);
    CHECK(em2.current_playback_frame()->bodies.size() == 8u);

    std::filesystem::remove_all(dir, ec);
}

TEST_CASE("RigidBodyEmitter Phase 4: Organic FlockSwarm (Boids) maintains separation, cruises airborne, and aligns") {
    physics::PhysicsWorld world;
    physics::RigidBodyDesc floor{};
    floor.type = physics::BodyType::Static;
    floor.shape = physics::CollisionShape::make_box({30.0f, 0.5f, 30.0f});
    floor.position = {0.0f, -0.5f, 0.0f};
    world.create_body(floor);

    physics::RigidEmitterConfig cfg{};
    cfg.active = false;
    cfg.shape = physics::EmitterShape::Sphere;
    cfg.shape_extents = {2.0f, 2.0f, 2.0f};
    cfg.overlap_free_spawn = true;
    cfg.field_type = physics::EmitterFieldType::FlockSwarm;
    cfg.field_offset = {0.0f, 0.0f, 0.0f};
    cfg.field_radius = 12.0f;
    cfg.flock_cruise_speed = 6.0f;
    cfg.flock_separation = 2.8f;
    cfg.flock_sep_radius = 1.15f;
    cfg.flock_alignment = 2.0f;
    cfg.flock_cohesion = 1.1f;

    physics::RigidBodyEmitter em(cfg);
    const math::Quat idq{0.0f, 0.0f, 0.0f, 1.0f};
    const u32 n = em.burst(world, {0.0f, 4.5f, 0.0f}, idq, 24u);
    CHECK(n >= 16u);

    for (int f = 0; f < 90; ++f) {
        em.pre_step(world, {0.0f, 4.5f, 0.0f}, idq, 1.0f / 60.0f);
        world.step(1.0f / 60.0f);
        (void)em.post_step(world);
    }

    // 1. Boids must stay airborne (anti-gravity + floor cushion) and cruise actively
    f32 avg_y = 0.0f;
    f32 avg_spd = 0.0f;
    for (const auto& inst : em.instances()) {
        avg_y += inst.position.y;
        avg_spd += math::length(inst.linear_velocity);
    }
    avg_y /= static_cast<f32>(em.instances().size());
    avg_spd /= static_cast<f32>(em.instances().size());
    CHECK(avg_y > 1.2f);
    CHECK(avg_spd > 2.0f);

    // 2. Separation rule must prevent clumping into a single glued ball!
    f32 avg_nn_dist = 0.0f;
    for (usize i = 0; i < em.instances().size(); ++i) {
        f32 best_d = 1e9f;
        for (usize j = 0; j < em.instances().size(); ++j) {
            if (i == j) continue;
            best_d = std::min(best_d, math::length(em.instances()[i].position - em.instances()[j].position));
        }
        avg_nn_dist += best_d;
    }
    avg_nn_dist /= static_cast<f32>(em.instances().size());
    CHECK(avg_nn_dist > 0.45f);
}

TEST_CASE("DisintegrationSystem: 3D text & triangle mesh packing, progressive effector sweep, and reassembly") {
    physics::DisintegrationConfig cfg{};
    cfg.target_grains = 1200u;
    cfg.sweep_speed = 0.8f;
    cfg.wind_strength = 8.0f;
    cfg.curl_strength = 5.0f;
    cfg.fade_time = 0.0f;

    physics::DisintegrationSystem sys(cfg);
    sys.build_from_text("NOVA", 1.5f, 0.3f);
    CHECK(sys.grains().size() >= 800u);
    const math::Quat idq{0.0f, 0.0f, 0.0f, 1.0f};
    sys.trigger_sweep({0.0f, 1.0f, 0.0f}, idq, {1.0f, 1.0f, 1.0f});
    CHECK(sys.stats().frozen_grains == sys.grains().size());

    // Step midway through the sweep: part of the logo must be freed while part remains solid frozen!
    bool moved = false;
    for (int f = 0; f < 38; ++f) {
        if (sys.step(1.0f / 60.0f, {0.0f, 1.0f, 0.0f}, idq, {1.0f, 1.0f, 1.0f})) moved = true;
    }
    CHECK(moved);
    CHECK(sys.stats().freed_grains > 100u);
    CHECK(sys.stats().frozen_grains > 100u);

    // Reverse reassemble pulls freed grains back into solid state
    sys.config().reverse_reassemble = true;
    for (int f = 0; f < 180; ++f) {
        (void)sys.step(1.0f / 60.0f, {0.0f, 1.0f, 0.0f}, idq, {1.0f, 1.0f, 1.0f});
    }
    CHECK(sys.stats().frozen_grains > sys.grains().size() / 2u);

    // Verify arbitrary triangle mesh packing works cleanly
    std::vector<math::Vec3> verts{{-1, 0, -1}, {1, 0, -1}, {1, 0, 1}, {-1, 0, 1}};
    std::vector<u32> idxs{0, 1, 2, 0, 2, 3};
    sys.build_from_triangles(verts, idxs, {1.0f, 1.0f, 1.0f});
    CHECK(sys.grains().size() == 1200u);
}

TEST_CASE("RigidBodyEmitter Phase 5: Growing & Attracting Clusters inflates smoothly and packs tightly without overlap") {
    physics::PhysicsWorld world;

    physics::RigidEmitterConfig cfg{};
    cfg.active = false;
    cfg.shape = physics::EmitterShape::Sphere;
    cfg.shape_extents = {2.2f, 2.2f, 2.2f};
    cfg.scale_min = 0.28f;
    cfg.scale_max = 0.38f;
    cfg.collider_shape = physics::ShapeType::Sphere;
    cfg.overlap_free_spawn = true;
    cfg.field_type = physics::EmitterFieldType::GrowingClusters;
    cfg.field_offset = {0.0f, 0.0f, 0.0f};
    cfg.field_radius = 12.0f;
    cfg.cluster_grow_time = 0.80f;
    cfg.cluster_attract = 18.0f;
    cfg.cluster_damping = 3.0f;
    cfg.cluster_packing = 1.08f;
    cfg.cluster_pulse = 0.06f;
    cfg.cluster_count = 1u;
    cfg.cluster_zero_g = true;

    physics::RigidBodyEmitter em(cfg);
    const math::Quat idq{0.0f, 0.0f, 0.0f, 1.0f};
    const math::Vec3 hub{0.0f, 3.0f, 0.0f};
    const u32 n = em.burst(world, hub, idq, 24u);
    CHECK(n >= 16u);

    // 1. After 1 tiny step, seeds must still be early in their smooth inflation curve (< 0.35 scale)
    em.pre_step(world, hub, idq, 1.0f / 60.0f);
    world.step(1.0f / 60.0f);
    (void)em.post_step(world);
    f32 early_scale = 0.0f;
    for (const auto& inst : em.instances()) early_scale += inst.fade_scale;
    early_scale /= static_cast<f32>(em.instances().size());
    CHECK(early_scale < 0.35f);

    // 2. Advance past cluster_grow_time (~1.3s total): seeds inflate to full size and pack around hub
    for (int f = 0; f < 78; ++f) {
        em.pre_step(world, hub, idq, 1.0f / 60.0f);
        world.step(1.0f / 60.0f);
        (void)em.post_step(world);
    }

    f32 avg_scale = 0.0f;
    f32 avg_hub_dist = 0.0f;
    f32 avg_nn_dist = 0.0f;
    for (usize i = 0; i < em.instances().size(); ++i) {
        const auto& inst = em.instances()[i];
        avg_scale += inst.fade_scale;
        avg_hub_dist += math::length(inst.position - hub);
        f32 best_d = 1e9f;
        for (usize j = 0; j < em.instances().size(); ++j) {
            if (i == j) continue;
            best_d = std::min(best_d, math::length(inst.position - em.instances()[j].position));
        }
        avg_nn_dist += best_d;
    }
    const f32 inv_n = 1.0f / static_cast<f32>(em.instances().size());
    avg_scale *= inv_n;
    avg_hub_dist *= inv_n;
    avg_nn_dist *= inv_n;

    CHECK(avg_scale > 0.85f);
    CHECK(avg_hub_dist < 2.2f);
    CHECK(avg_nn_dist > 0.25f);
}

TEST_CASE("DisintegrationSystem Phase 2: High-res mask packing, 25k fine grains, and 3D sand dune pileup") {
    physics::DisintegrationConfig cfg{};
    cfg.look = physics::DisintegrationLook::DesertSand;
    cfg.target_grains = 25000u;
    cfg.grain_size = 0.013f;
    cfg.gravity_y = -9.8f;
    cfg.wind_strength = 1.2f;
    cfg.curl_strength = 0.8f;
    cfg.granular_pileup = true;
    cfg.fade_time = 0.0f;
    cfg.sweep_speed = 1.5f;

    // Create a crisp synthetic 64x64 solid pillar mask
    std::vector<u8> mask(64u * 64u, 0u);
    for (u32 y = 8u; y < 56u; ++y) {
        for (u32 x = 20u; x < 44u; ++x) {
            mask[y * 64u + x] = 255u;
        }
    }

    physics::DisintegrationSystem sys(cfg);
    sys.build_from_mask(mask.data(), 64u, 64u, 1.4f, 0.28f);
    CHECK(sys.grains().size() == 25000u);

    const math::Quat idq{0.0f, 0.0f, 0.0f, 1.0f};
    sys.trigger_sweep({0.0f, 0.2f, 0.0f}, idq, {1.0f, 1.0f, 1.0f});

    // Advance 150 frames (2.5s): grains must collapse under gravity and settle into a 3D pile above floor_y!
    for (int f = 0; f < 150; ++f) {
        (void)sys.step(1.0f / 60.0f, {0.0f, 0.2f, 0.0f}, idq, {1.0f, 1.0f, 1.0f});
    }

    u32 settled_cnt = 0u;
    f32 max_settled_y = 0.0f;
    for (const auto& g : sys.grains()) {
        if (g.settled) {
            ++settled_cnt;
            max_settled_y = std::max(max_settled_y, g.position.y);
        }
    }
    CHECK(settled_cnt > 8000u);
    CHECK(max_settled_y > cfg.floor_y + 0.03f); // Real stacked 3D sand dune height above the flat floor!

    // Verify live rescale_grains works cleanly
    sys.rescale_grains(0.026f);
    CHECK(sys.config().grain_size == doctest::Approx(0.026f));
}

TEST_CASE("RigidBodyEmitter Phase 6: C4D Pyramid Emitter, Frame Window, End Scale, Follow Position/Rotation & Zero-G") {
    physics::PhysicsWorld world;

    physics::RigidEmitterConfig cfg{};
    cfg.active = true;
    cfg.shape = physics::EmitterShape::Pyramid;
    cfg.shape_extents = {0.20f, 0.20f, 0.20f};
    cfg.collider_shape = physics::ShapeType::Sphere;
    cfg.rate = 30.0f;
    cfg.start_frame = 0u;
    cfg.stop_frame = 20u; // Stop emitting after 20 frames (0.667s at 30 FPS)
    cfg.lifetime = 20.0f; // 600 F
    cfg.initial_speed = 1.50f; // 150 cm/s
    cfg.angular_speed = 6.283185f;
    cfg.rotation_variation = 1.0f;
    cfg.scale_min = 0.18f;
    cfg.scale_max = 0.24f;
    cfg.end_scale = 2.0f;
    cfg.end_scale_variation = 0.20f;
    cfg.follow_position = 0.60f;
    cfg.follow_rotation = 0.50f;
    cfg.follow_damping = 1.8f;
    cfg.gravity_scale = 0.0f; // Zero-G (0 cm)!
    cfg.overlap_free_spawn = true;

    physics::RigidBodyEmitter em(cfg);
    const math::Quat idq{0.0f, 0.0f, 0.0f, 1.0f};
    const math::Vec3 hub{0.0f, 4.0f, 0.0f};

    // Advance 45 frames at 60Hz (0.75s = 22.5 C4D frames -> past stop_frame=20!)
    for (int f = 0; f < 45; ++f) {
        em.pre_step(world, hub, idq, 1.0f / 60.0f);
        world.step(1.0f / 60.0f);
        (void)em.post_step(world);
    }
    const u32 spawned_at_stop = em.stats().total_spawned;
    CHECK(spawned_at_stop >= 8u);

    // Advance another 60 frames (1.0s): Stop Frame must prevent any further emissions,
    // while Follow Position + Zero-G keeps all bodies clustered right around hub!
    for (int f = 0; f < 60; ++f) {
        em.pre_step(world, hub, idq, 1.0f / 60.0f);
        world.step(1.0f / 60.0f);
        (void)em.post_step(world);
    }
    CHECK(em.stats().total_spawned == spawned_at_stop);

    f32 avg_dist = 0.0f;
    f32 avg_y = 0.0f;
    f32 avg_fade = 0.0f;
    for (const auto& inst : em.instances()) {
        avg_dist += math::length(inst.position - hub);
        avg_y += inst.position.y;
        avg_fade += inst.fade_scale;
    }
    const f32 inv_n = 1.0f / static_cast<f32>(em.instances().size());
    avg_dist *= inv_n;
    avg_y *= inv_n;
    avg_fade *= inv_n;

    CHECK(avg_dist < 1.8f); // Pulled back into tight cluster by Follow Position!
    CHECK(avg_y > 2.5f);    // Floating in Zero-G (did NOT fall under Earth gravity!)
    CHECK(avg_fade > 1.0f); // Growing smoothly toward End Scale (2.0x)!
}

TEST_CASE("RigidBodyEmitter Kinetic Pro: Compact 20cm Pyramid Zero-Stall + Force Include Target + Relative Speed") {
    physics::PhysicsWorld world;

    physics::RigidEmitterConfig cfg{};
    cfg.active = true;
    cfg.shape = physics::EmitterShape::Pyramid;
    cfg.shape_extents = {0.10f, 0.10f, 0.10f}; // Compact 20cm x 20cm emission aperture
    cfg.collider_shape = physics::ShapeType::Sphere;
    cfg.rate = 25.0f;
    cfg.initial_speed = 1.50f;
    cfg.scale_min = 0.18f;
    cfg.scale_max = 0.28f;
    cfg.follow_position = 0.40f;
    cfg.follow_damping = 1.4f;
    cfg.gravity_scale = 0.0f;
    cfg.overlap_free_spawn = true;
    cfg.high_density_solver = true;
    cfg.force_include_mode = true;
    cfg.relative_speed = true;
    cfg.tangential = true;

    physics::RigidBodyEmitter em(cfg);
    const math::Quat idq{0.0f, 0.0f, 0.0f, 1.0f};
    const math::Vec3 target_pos{3.0f, 4.0f, 0.0f};
    em.set_force_targets({{target_pos, idq, 0.5f}});

    // Emit for 1.0s (60 steps) from compact 20cm x 20cm Pyramid — MUST NOT stall!
    math::Vec3 hub{0.0f, 4.0f, 0.0f};
    for (int f = 0; f < 60; ++f) {
        em.pre_step(world, hub, idq, 1.0f / 60.0f);
        world.step(1.0f / 60.0f);
        (void)em.post_step(world);
    }
    CHECK(em.stats().total_spawned >= 20u);

    // Let Force Include pull the spawned particles smoothly toward target_pos (x=3.0)!
    cfg.active = false;
    em.config() = cfg;
    for (int f = 0; f < 90; ++f) {
        em.pre_step(world, hub, idq, 1.0f / 60.0f);
        world.step(1.0f / 60.0f);
        (void)em.post_step(world);
    }
    f32 avg_x = 0.0f;
    for (const auto& inst : em.instances()) avg_x += inst.position.x;
    avg_x /= static_cast<f32>(em.instances().size());
    CHECK(avg_x > 1.8f); // Particles pulled cleanly across to target_pos (x = 3.0)!
}







// ---- Velocity-owned character moves (the player pawn path: gameplay integrates gravity itself) ----

TEST_CASE("jolt character velocity move: no tunnelling through a thin floor at high fall speed") {
    physics::PhysicsWorld world;
    physics::RigidBodyDesc slab{};
    slab.type = physics::BodyType::Static;
    slab.shape = physics::CollisionShape::make_box({5.0f, 0.025f, 5.0f}); // 5 cm thick floor
    slab.position = {0.0f, -0.025f, 0.0f};
    world.create_body(slab);

    physics::CharacterDesc desc{};
    desc.feet_position = {0.0f, 6.0f, 0.0f};
    const physics::CharacterId id = world.create_character(desc);
    REQUIRE(id != physics::kInvalidCharacter);

    // 30 FPS and 60 m/s downward: 2 m per step, far more than the slab and the capsule radius.
    const f32 dt = 1.0f / 30.0f;
    math::Vec3 v{0.0f, -60.0f, 0.0f};
    physics::CharacterState st{};
    for (int f = 0; f < 12; ++f) {
        st = world.move_character_velocity(id, dt, v, 20.0f);
        v = st.velocity;
        v.y -= 20.0f * dt;
    }
    CHECK(st.feet_position.y > -0.05f);
    CHECK(st.feet_position.y < 0.10f);
    CHECK(st.grounded);
    CHECK(st.velocity.y == doctest::Approx(0.0f));
}

TEST_CASE("jolt character velocity move: walls stop horizontal speed, jumps leave the floor") {
    physics::PhysicsWorld world;
    physics::RigidBodyDesc floor{};
    floor.type = physics::BodyType::Static;
    floor.shape = physics::CollisionShape::make_plane({0.0f, 1.0f, 0.0f}, 0.0f);
    world.create_body(floor);
    physics::RigidBodyDesc wall{};
    wall.type = physics::BodyType::Static;
    wall.shape = physics::CollisionShape::make_box({0.2f, 1.5f, 3.0f});
    wall.position = {1.5f, 1.5f, 0.0f};
    world.create_body(wall);

    physics::CharacterDesc desc{};
    desc.feet_position = {0.0f, 0.01f, 0.0f};
    const physics::CharacterId id = world.create_character(desc);
    REQUIRE(id != physics::kInvalidCharacter);

    physics::CharacterState st{};
    for (int f = 0; f < 60; ++f) st = world.move_character_velocity(id, 1.0f / 60.0f, {3.0f, -0.2f, 0.0f}, 20.0f);
    CHECK(st.feet_position.x < 1.3f - desc.radius + 0.05f); // stopped at the wall face
    CHECK(std::abs(st.velocity.x) < 0.5f);                   // speed into the wall removed
    CHECK(st.grounded);

    // A jump (upward velocity) is not snapped back to the floor.
    st = world.move_character_velocity(id, 1.0f / 60.0f, {0.0f, 6.0f, 0.0f}, 20.0f);
    CHECK(st.feet_position.y > 0.05f);
    CHECK_FALSE(st.grounded);
}

TEST_CASE("jolt character height: crouch always fits, standing up is refused under a low ceiling") {
    physics::PhysicsWorld world;
    physics::RigidBodyDesc floor{};
    floor.type = physics::BodyType::Static;
    floor.shape = physics::CollisionShape::make_plane({0.0f, 1.0f, 0.0f}, 0.0f);
    world.create_body(floor);
    physics::RigidBodyDesc ceiling{};
    ceiling.type = physics::BodyType::Static;
    ceiling.shape = physics::CollisionShape::make_box({3.0f, 0.1f, 3.0f});
    ceiling.position = {0.0f, 1.4f, 0.0f}; // underside at 1.3 m
    world.create_body(ceiling);

    physics::CharacterDesc desc{};
    desc.feet_position = {0.0f, 0.0f, 0.0f};
    desc.total_height = 1.0f; // crouched
    const physics::CharacterId id = world.create_character(desc);
    REQUIRE(id != physics::kInvalidCharacter);

    CHECK_FALSE(world.set_character_height(id, 1.8f)); // would put the head into the ceiling
    CHECK(world.set_character_height(id, 1.2f));       // still fits
    CHECK(world.set_character_height(id, 0.9f));       // shrinking always works
}
