#include "nova/renderer/grid_material_box.hpp"

#include <cmath>
#include <cstdio>
#include <limits>

using namespace nova;
using namespace nova::renderer;

namespace {

int g_failures = 0;

#define CHECK(cond, msg)                                                                           \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::fprintf(stderr, "[FAIL] %s:%d: %s\n", __FILE__, __LINE__, msg);                   \
            ++g_failures;                                                                          \
        }                                                                                          \
    } while (false)

void test_beveled_metric_geometry() {
    GridBoxConfig cfg{};
    cfg.size = {1.0f, 1.0f, 1.0f};
    cfg.bevel = 0.026f;
    const MeshData m = make_grid_box_mesh(cfg, false);
    CHECK(!m.vertices.empty() && !m.indices.empty(), "default 1x1x1 beveled box non-empty");
    CHECK(m.indices.size() % 3u == 0u, "index count multiple of 3");

    math::Vec3 mn{1e9f, 1e9f, 1e9f}, mx{-1e9f, -1e9f, -1e9f};
    for (const Vertex& v : m.vertices) {
        mn.x = std::min(mn.x, v.position.x); mn.y = std::min(mn.y, v.position.y); mn.z = std::min(mn.z, v.position.z);
        mx.x = std::max(mx.x, v.position.x); mx.y = std::max(mx.y, v.position.y); mx.z = std::max(mx.z, v.position.z);
        const f32 nl = math::length(v.normal);
        const f32 tl = math::length(math::Vec3{v.tangent.x, v.tangent.y, v.tangent.z});
        CHECK(std::abs(nl - 1.0f) < 1e-3f, "unit normal length");
        CHECK(std::abs(tl - 1.0f) < 1e-3f, "unit tangent length");
    }
    CHECK(std::abs((mx.x - mn.x) - 1.0f) < 1e-3f, "exact 1.0m width");
    CHECK(std::abs((mx.y - mn.y) - 1.0f) < 1e-3f, "exact 1.0m height");
    CHECK(std::abs((mx.z - mn.z) - 1.0f) < 1e-3f, "exact 1.0m depth");
    CHECK(std::abs(mn.y) < 1e-3f && std::abs(mx.y - 1.0f) < 1e-3f, "bottom-grounded at y=0..1");

    // Custom dimensions + world-lock UV + slot modes
    cfg.size = {2.4f, 1.2f, 0.8f};
    cfg.uv_tile = {1.5f, 1.0f};
    cfg.world_lock_uv = true;
    const MeshData m2 = make_grid_box_mesh(cfg, true);
    f32 max_u = 0.0f;
    for (const Vertex& v : m2.vertices) max_u = std::max(max_u, v.uv.x);
    CHECK(std::abs(max_u - 2.4f * 1.5f) < 1e-2f, "world-locked metric UV scales with width * uv_tile");

    cfg.slot_mode = GridBoxSlotMode::TopSidesBottom;
    const auto slots3 = make_grid_box_slot_meshes(cfg, false);
    CHECK(slots3.size() == 3u, "TopSidesBottom yields 3 slot meshes");
    usize tri_sum3 = 0;
    for (const auto& sm : slots3) tri_sum3 += sm.indices.size() / 3u;
    CHECK(tri_sum3 == m2.indices.size() / 3u, "3-slot split preserves total triangle count");

    cfg.slot_mode = GridBoxSlotMode::PerFace6;
    const auto slots6 = make_grid_box_slot_meshes(cfg, false);
    CHECK(slots6.size() == 6u, "PerFace6 yields 6 slot meshes");
    usize tri_sum6 = 0;
    for (const auto& sm : slots6) tri_sum6 += sm.indices.size() / 3u;
    CHECK(tri_sum6 == m2.indices.size() / 3u, "6-slot split preserves total triangle count");
}

void test_all_10_variants_pbr_maps() {
    f32 clean_height_var = 0.0f;
    f32 broken_height_var = 0.0f;
    f32 metal_mean_m = 0.0f;
    f32 concrete_mean_m = 0.0f;

    for (u32 vi = 0; vi < static_cast<u32>(GridBoxVariant::Count); ++vi) {
        GridBoxConfig cfg{};
        cfg.variant = static_cast<GridBoxVariant>(vi);
        cfg.resolution = 128u;
        cfg.damage = 0.65f;
        cfg.wear = 0.50f;
        const GridBoxPbrMaps maps = make_grid_box_maps(cfg);

        const usize expected_bytes = 128u * 128u * 4u;
        CHECK(maps.albedo.rgba.size() == expected_bytes, "albedo size matches");
        CHECK(maps.normal.rgba.size() == expected_bytes, "normal size matches");
        CHECK(maps.height.rgba.size() == expected_bytes, "height size matches");
        CHECK(maps.roughness.rgba.size() == expected_bytes, "roughness size matches");
        CHECK(maps.ao.rgba.size() == expected_bytes, "ao size matches");
        CHECK(maps.metallic.rgba.size() == expected_bytes, "metallic size matches");
        CHECK(maps.metallic_roughness.rgba.size() == expected_bytes, "ORM size matches");
        CHECK(maps.emissive.rgba.size() == expected_bytes, "emissive size matches");

        f64 sum_h = 0.0, sum_h2 = 0.0, sum_m = 0.0, sum_em = 0.0;
        f64 sum_r = 0.0, sum_g = 0.0, sum_b = 0.0;
        for (usize p = 0; p < 128u * 128u; ++p) {
            const usize o = p * 4u;
            const f64 h = static_cast<f64>(maps.height.rgba[o]) / 255.0;
            sum_h += h;
            sum_h2 += h * h;
            sum_m += static_cast<f64>(maps.metallic.rgba[o]) / 255.0;
            sum_em += (static_cast<f64>(maps.emissive.rgba[o + 0u]) +
                       static_cast<f64>(maps.emissive.rgba[o + 1u]) +
                       static_cast<f64>(maps.emissive.rgba[o + 2u])) / (255.0 * 3.0);
            sum_r += static_cast<f64>(maps.albedo.rgba[o + 0u]) / 255.0;
            sum_g += static_cast<f64>(maps.albedo.rgba[o + 1u]) / 255.0;
            sum_b += static_cast<f64>(maps.albedo.rgba[o + 2u]) / 255.0;
        }
        const f64 inv_n = 1.0 / static_cast<f64>(128u * 128u);
        const f64 mean_h = sum_h * inv_n;
        const f32 var_h  = static_cast<f32>(std::max(0.0, sum_h2 * inv_n - mean_h * mean_h));
        const f32 mean_m = static_cast<f32>(sum_m * inv_n);
        const f32 mean_em = static_cast<f32>(sum_em * inv_n);

        if (cfg.variant == GridBoxVariant::Clean)    clean_height_var = var_h;
        if (cfg.variant == GridBoxVariant::Broken)   broken_height_var = var_h;
        if (cfg.variant == GridBoxVariant::Metal)    metal_mean_m = mean_m;
        if (cfg.variant == GridBoxVariant::Concrete) concrete_mean_m = mean_m;
        if (cfg.variant == GridBoxVariant::SciFi) {
            CHECK(maps.has_emissive && mean_em > 0.01f, "SciFi variant emits glowing cyan circuits");
        } else {
            CHECK(!maps.has_emissive && mean_em < 1e-4f, "Non-SciFi variants have zero emissive");
        }
        if (cfg.variant == GridBoxVariant::Mossy) {
            CHECK(sum_g > sum_r && sum_g > sum_b, "Mossy variant has green channel dominance");
        }
    }

    CHECK(broken_height_var > clean_height_var * 2.0f, "Broken variant has much deeper height relief than Clean");
    CHECK(metal_mean_m > 0.65f, "Metal variant has high mean metallic");
    CHECK(concrete_mean_m < 0.15f, "Concrete variant has low dielectric metallic");

    // Verify 5-tile seamless strip
    GridBoxConfig scfg{};
    const ImageData strip = make_grid_box_tile_preview(scfg, 5u, 64u);
    CHECK(strip.width == 320u && strip.height == 64u && strip.rgba.size() == 320u * 64u * 4u,
          "5-tile preview strip has exact dimensions");
}

} // namespace

int main() {
    test_beveled_metric_geometry();
    test_all_10_variants_pbr_maps();
    if (g_failures == 0) {
        std::printf("[PASS] nova_grid_material_box_tests: all geometry, 10 PBR variants, and tile preview checks passed!\n");
        return 0;
    }
    std::fprintf(stderr, "[FAIL] nova_grid_material_box_tests: %d failure(s)\n", g_failures);
    return 1;
}
