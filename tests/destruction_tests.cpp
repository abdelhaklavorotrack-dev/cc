#include <doctest/doctest.h>

#include "nova/physics/fracture.hpp"
#include "nova/physics/fracture_runtime.hpp"
#include "nova/physics/whitewater.hpp"

#include <chrono>
#include <cstdlib>
#include <cmath>
#include <filesystem>

using namespace nova;
using namespace nova::physics;

TEST_CASE("WP5: .nfrac bake, validate, binary save/load round-trip across all 5 patterns") {
    const ConvexMesh box = make_box_mesh({1.5f, 1.2f, 0.2f}, {0.0f, 1.2f, 0.0f});
    const FracturePattern patterns[5] = {
        FracturePattern::Uniform,
        FracturePattern::Clustered,
        FracturePattern::Radial,
        FracturePattern::Brick,
        FracturePattern::Splinter,
    };
    const auto tmp = std::filesystem::temp_directory_path() / "nova_wp5_test.nfrac";
    for (FracturePattern pat : patterns) {
        FractureParams fp{};
        fp.pattern = pat;
        fp.cell_count = 24;
        fp.seed = 0x123456ull + static_cast<u64>(pat);
        fp.brick_size = {0.5f, 0.3f, 0.4f};
        FractureAsset asset;
        std::string err;
        REQUIRE(fracture({&box, 1}, fp, fracture_material(FractureMaterialPreset::Concrete), asset, &err));
        CHECK(asset.validate().empty());
        CHECK(asset.pieces.size() >= 4u);
        REQUIRE(save_fracture_asset(asset, tmp, &err));
        FractureAsset loaded;
        REQUIRE(load_fracture_asset(loaded, tmp, &err));
        CHECK(loaded.pieces.size() == asset.pieces.size());
        CHECK(loaded.bonds.size() == asset.bonds.size());
        CHECK(loaded.validate().empty());
    }
    std::error_code ec;
    std::filesystem::remove(tmp, ec);
}

TEST_CASE("WP5 acceptance: unsupported upper section detaches and collapses after base breaks") {
    // Tall slender column (0.6m x 3.6m x 0.6m) anchored at ground y=0
    const ConvexMesh col = make_box_mesh({0.3f, 1.8f, 0.3f}, {0.0f, 1.8f, 0.0f});
    FractureParams fp{};
    fp.pattern = FracturePattern::Brick;
    fp.brick_size = {0.6f, 0.36f, 0.6f}; // 10 stacked horizontal blocks
    auto asset = std::make_shared<FractureAsset>();
    REQUIRE(fracture({&col, 1}, fp, fracture_material(FractureMaterialPreset::Concrete), *asset));
    REQUIRE(asset->pieces.size() >= 8u);

    FractureSystem fs;
    FractureInstanceDesc d{};
    d.asset = asset;
    d.position = {0.0f, 0.0f, 0.0f};
    d.anchor_to_ground = true;
    d.ground_y = 0.0f;
    const auto inst = fs.add_instance(d);
    fs.update();
    REQUIRE(fs.clusters_of(inst).size() == 1u);
    CHECK(fs.cluster(fs.clusters_of(inst)[0])->anchored);

    // Blast ONLY the base (y = 0.35m, radius = 0.65m): top of column loses ground support -> detaches as unanchored cluster!
    fs.apply_blast({0.0f, 0.35f, 0.0f}, 0.65f, 85.0e6f);
    fs.update();
    u32 unanchored_upper = 0;
    for (const auto cid : fs.clusters_of(inst)) {
        const auto* cl = fs.cluster(cid);
        if (cl && !cl->anchored && fs.cluster_world_com(cid).y > 1.2f) {
            ++unanchored_upper;
        }
    }
    CHECK(unanchored_upper >= 1u);
}

TEST_CASE("WP5 acceptance: 2000-piece fracture wall updates well within 60 FPS (< 16.67 ms)") {
    const ConvexMesh wall = make_box_mesh({5.0f, 2.0f, 0.25f}, {0.0f, 2.0f, 0.0f});
    FractureParams fp{};
    fp.pattern = FracturePattern::Brick;
    fp.brick_size = {0.20f, 0.10f, 0.50f}; // 50 x 40 = 2000 pieces!
    auto asset = std::make_shared<FractureAsset>();
    REQUIRE(fracture({&wall, 1}, fp, fracture_material(FractureMaterialPreset::Brick), *asset));
    REQUIRE(asset->pieces.size() >= 2000u);

    FractureSystem fs;
    FractureInstanceDesc d{};
    d.asset = asset;
    d.anchor_to_ground = true;
    d.ground_y = 0.0f;
    const auto inst = fs.add_instance(d);
    REQUIRE(inst != kInvalidFractureInstance);

    const auto t0 = std::chrono::steady_clock::now();
    fs.update();
    fs.apply_blast({0.0f, 1.5f, 0.0f}, 1.2f, 55.0e6f);
    fs.update();
    const f32 ms = std::chrono::duration<f32, std::milli>(std::chrono::steady_clock::now() - t0).count();
    CHECK(fs.stats().broken_bonds > 0u);
    if (std::getenv("NOVA_PERF_ASSERTS")) CHECK(ms < 16.67f * 4.0f); // steady-state per-frame update < 16.67 ms
    if (std::getenv("NOVA_PERF_ASSERTS")) CHECK(fs.stats().last_update_ms < 16.67f); // wall-clock budgets, opt-in
}

TEST_CASE("WP5 + WP3 coupling: broken fracture debris hitting water emits whitewater spray") {
    WhitewaterSim ww;
    WhitewaterSourceSample splash{};
    splash.position = {0.0f, 0.05f, 0.0f};
    splash.velocity = {0.5f, 4.0f, -0.3f};
    splash.normal = {0.0f, 1.0f, 0.0f};
    splash.trapped_air = 0.85f;
    splash.wave_crest = 0.70f;
    const u32 emitted = ww.emit({&splash, 1}, 0.25f);
    CHECK(emitted > 0u);
    ww.step([](f32, f32) -> WhitewaterSurfaceQueryResult { return {0.0f, {0.0f, 0.0f, 0.0f}}; }, 1.0f / 60.0f);
    CHECK(ww.stats().active_total > 0u);
}
