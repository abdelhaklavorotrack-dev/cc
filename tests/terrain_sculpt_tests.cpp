#include "nova/world/terrain_sculpt.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <vector>

using namespace nova;
using namespace nova::world;

TEST_CASE("terrain: presets, sampling & raycast accuracy") {
    TerrainHeightfield hf(65, 100.0f);
    CHECK(hf.grid() == 65u);
    CHECK(hf.vertex_count() == 65u * 65u);
    CHECK(hf.triangle_count() == 64u * 64u * 2u);

    for (int p = 0; p < static_cast<int>(TerrainPreset::Count); ++p) {
        hf.generate_preset(static_cast<TerrainPreset>(p), 18.0f, 0.032f, 42.0f);
        CHECK(hf.heights().size() == 65u * 65u);
        if (static_cast<TerrainPreset>(p) == TerrainPreset::Flat) {
            CHECK(hf.min_height() == doctest::Approx(0.0f));
            CHECK(hf.max_height() == doctest::Approx(0.0f));
        } else {
            CHECK(hf.max_height() > hf.min_height());
        }
    }

    // Raycast from straight above onto Alpine terrain matches sample_height closely
    hf.generate_preset(TerrainPreset::Alpine, 20.0f, 0.035f, 17.0f);
    math::Vec3 hit{};
    const bool ok = hf.raycast({14.5f, 80.0f, -18.25f}, {0.0f, -1.0f, 0.0f}, 300.0f, hit);
    REQUIRE(ok);
    CHECK(hit.x == doctest::Approx(14.5f).epsilon(0.05f));
    CHECK(hit.z == doctest::Approx(-18.25f).epsilon(0.05f));
    CHECK(hit.y == doctest::Approx(hf.sample_height(hit.x, hit.z)).epsilon(0.05f));

    // Ray missing outside terrain bounds returns false
    math::Vec3 miss{};
    CHECK_FALSE(hf.raycast({200.0f, 50.0f, 200.0f}, {0.0f, -1.0f, 0.0f}, 300.0f, miss));
}

TEST_CASE("terrain: all sculpt, erosion, ramp & paint brushes") {
    TerrainHeightfield hf(65, 80.0f);
    hf.generate_preset(TerrainPreset::Flat, 0.0f, 0.03f, 1.0f);
    CHECK(hf.sample_height(0.0f, 0.0f) == doctest::Approx(0.0f));

    // 1. Raise brush elevates center, zero outside radius
    TerrainBrushSettings brush{};
    brush.kind = TerrainBrushKind::Raise;
    brush.falloff = TerrainFalloff::Smooth;
    brush.radius = 10.0f;
    brush.strength = 1.0f;
    for (int i = 0; i < 15; ++i) {
        const auto d = hf.apply_brush(0.0f, 0.0f, brush, 0.033f, false);
        CHECK(d.valid);
    }
    const f32 raised_h = hf.sample_height(0.0f, 0.0f);
    CHECK(raised_h > 3.0f);
    CHECK(hf.sample_height(30.0f, 30.0f) == doctest::Approx(0.0f));

    // 2. Invert Raise (= Lower) decreases height
    for (int i = 0; i < 8; ++i) {
        (void)hf.apply_brush(0.0f, 0.0f, brush, 0.033f, true);
    }
    CHECK(hf.sample_height(0.0f, 0.0f) < raised_h);

    // 3. Flatten converges toward target_height
    brush.kind = TerrainBrushKind::Flatten;
    brush.target_height = 5.0f;
    brush.falloff = TerrainFalloff::Plateau;
    for (int i = 0; i < 25; ++i) {
        (void)hf.apply_brush(0.0f, 0.0f, brush, 0.033f);
    }
    CHECK(hf.sample_height(0.0f, 0.0f) == doctest::Approx(5.0f).epsilon(0.15f));

    // 4. Terrace quantizes toward terrace_step multiples
    brush.kind = TerrainBrushKind::Terrace;
    brush.terrace_step = 2.0f;
    for (int i = 0; i < 25; ++i) {
        (void)hf.apply_brush(0.0f, 0.0f, brush, 0.033f);
    }
    const f32 th = hf.sample_height(0.0f, 0.0f);
    const f32 dist_to_step = std::abs(th - std::round(th / 2.0f) * 2.0f);
    CHECK(dist_to_step < 0.25f);

    // 5. Smooth reduces sharp spike variance
    hf.flatten_all(0.0f);
    hf.heights()[32u * 65u + 32u] = 12.0f;
    brush.kind = TerrainBrushKind::Smooth;
    brush.radius = 6.0f;
    brush.strength = 1.2f;
    for (int i = 0; i < 10; ++i) {
        (void)hf.apply_brush(0.0f, 0.0f, brush, 0.033f);
    }
    CHECK(hf.height_at_index(32, 32) < 9.0f);
    CHECK(hf.height_at_index(33, 32) > 0.2f);

    // 6. Paint brush shifts splat weights cleanly & keeps sum == 1
    brush.kind = TerrainBrushKind::Paint;
    brush.paint_layer = TerrainLayer::Snow;
    brush.radius = 8.0f;
    brush.strength = 1.5f;
    for (int i = 0; i < 15; ++i) {
        (void)hf.apply_brush(0.0f, 0.0f, brush, 0.033f);
    }
    const math::Vec4 sp = hf.sample_splat(0.0f, 0.0f);
    CHECK(sp.w > 0.85f);
    CHECK((sp.x + sp.y + sp.z + sp.w) == doctest::Approx(1.0f).epsilon(0.01f));

    // 7. Ramp sculpts linear grade between start (y=0) and end (y=10)
    hf.flatten_all(0.0f);
    for (u32 iz = 0; iz < 65; ++iz) {
        for (u32 ix = 40; ix < 65; ++ix) {
            hf.heights()[iz * 65u + ix] = 10.0f;
        }
    }
    const auto rd = hf.apply_ramp({-15.0f, 0.0f}, {20.0f, 0.0f}, 4.0f, 1.0f, true);
    CHECK(rd.valid);
    const f32 mid_y = hf.sample_height(2.5f, 0.0f);
    CHECK(mid_y == doctest::Approx(5.0f).epsilon(0.75f));
    CHECK(hf.sample_splat(2.5f, 0.0f).y > 0.65f); // Dirt road painted

    // 8. Global thermal erosion reduces overly steep cliffs while conserving approximate mass
    hf.generate_preset(TerrainPreset::Canyon, 28.0f, 0.045f, 9.0f);
    const f32 max_before = hf.max_height();
    hf.apply_global_erosion(6u, 32.0f, 0.35f);
    CHECK(hf.max_height() <= max_before + 1e-3f);
}

TEST_CASE("terrain: undo/redo, lossless resampling, dirty-rect mesh & serialization") {
    TerrainHeightfield hf(65, 120.0f);
    hf.generate_preset(TerrainPreset::Hills, 12.0f, 0.025f, 7.0f);
    const f32 orig_center = hf.sample_height(0.0f, 0.0f);

    hf.push_undo();
    TerrainBrushSettings b{};
    b.kind = TerrainBrushKind::Raise;
    b.radius = 12.0f;
    b.strength = 1.5f;
    const auto dirty = hf.apply_brush(0.0f, 0.0f, b, 0.05f);
    const f32 sculpted_center = hf.sample_height(0.0f, 0.0f);
    CHECK(sculpted_center > orig_center + 0.3f);

    // Dirty-rect mesh update matches full rebuild
    std::vector<TerrainVertexSample> verts;
    std::vector<u32> indices;
    hf.build_mesh_samples(verts, indices);
    CHECK(verts.size() == hf.vertex_count());
    CHECK(indices.size() == hf.triangle_count() * 3u);
    hf.update_mesh_samples(verts, dirty);
    CHECK(verts[32u * 65u + 32u].position.y == doctest::Approx(hf.height_at_index(32, 32)));

    // Undo / Redo round-trip
    REQUIRE(hf.can_undo());
    CHECK(hf.undo());
    CHECK(hf.sample_height(0.0f, 0.0f) == doctest::Approx(orig_center));
    REQUIRE(hf.can_redo());
    CHECK(hf.redo());
    CHECK(hf.sample_height(0.0f, 0.0f) == doctest::Approx(sculpted_center));

    // Lossless grid resampling 65 -> 129 preserves sculpted height closely
    hf.resize_grid(129u);
    CHECK(hf.grid() == 129u);
    CHECK(hf.sample_height(0.0f, 0.0f) == doctest::Approx(sculpted_center).epsilon(0.15f));

    // Compact binary serialize / deserialize round-trip
    std::vector<u8> bytes;
    hf.serialize(bytes);
    CHECK(bytes.size() > 129u * 129u * 4u);

    TerrainHeightfield loaded;
    REQUIRE(loaded.deserialize(bytes));
    CHECK(loaded.grid() == 129u);
    CHECK(loaded.size() == doctest::Approx(120.0f));
    CHECK(loaded.sample_height(0.0f, 0.0f) == doctest::Approx(sculpted_center).epsilon(0.15f));
    CHECK(loaded.sample_height(-22.0f, 17.0f) == doctest::Approx(hf.sample_height(-22.0f, 17.0f)).epsilon(1e-4f));
    const math::Vec4 sp_a = hf.sample_splat(10.0f, -10.0f);
    const math::Vec4 sp_b = loaded.sample_splat(10.0f, -10.0f);
    CHECK(sp_b.x == doctest::Approx(sp_a.x).epsilon(0.02f));
    CHECK(sp_b.y == doctest::Approx(sp_a.y).epsilon(0.02f));
    CHECK(sp_b.z == doctest::Approx(sp_a.z).epsilon(0.02f));
    CHECK(sp_b.w == doctest::Approx(sp_a.w).epsilon(0.02f));
}
