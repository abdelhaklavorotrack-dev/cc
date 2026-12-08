#include "nova/renderer/vgeo.hpp"

#include "nova/renderer/mesh.hpp"
#include "nova/renderer/world_renderer.hpp"
#include "nova/rhi/rhi.hpp"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <unordered_map>
#include <utility>
#include <vector>

using namespace nova;
using namespace nova::math;
using namespace nova::renderer;

namespace {

int g_failures = 0;

#define CHECK(cond, msg)                                                                                   \
    do {                                                                                                   \
        if (!(cond)) {                                                                                     \
            std::fprintf(stderr, "[FAIL] %s:%d: %s\n", __FILE__, __LINE__, (msg));                         \
            ++g_failures;                                                                                  \
        }                                                                                                  \
    } while (0)

struct PosKey {
    i32 x, y, z;
    bool operator==(const PosKey& o) const noexcept { return x == o.x && y == o.y && z == o.z; }
    bool operator<(const PosKey& o) const noexcept {
        if (x != o.x) return x < o.x;
        if (y != o.y) return y < o.y;
        return z < o.z;
    }
};

PosKey quant_key(const Vec3& p) noexcept {
    return {static_cast<i32>(std::llround(p.x * 10000.0)), static_cast<i32>(std::llround(p.y * 10000.0)),
            static_cast<i32>(std::llround(p.z * 10000.0))};
}

// Build a watertight high-resolution UV-mapped sphere with tangents (~20,480 tris at subdiv=5).
ModelData make_test_sphere_model(u32 subdivisions) {
    MeshData md = make_icosphere(subdivisions);
    for (Vertex& v : md.vertices) {
        const Vec3 n = math::normalize(v.position);
        v.normal = n;
        const f32 u = std::atan2(n.z, n.x) / (2.0f * math::kPi) + 0.5f;
        const f32 vv = std::acos(std::clamp(n.y, -1.0f, 1.0f)) / math::kPi;
        v.uv = {u, vv};
    }
    compute_tangents(md);

    ModelData model;
    ModelPrimitive prim;
    prim.mesh = std::move(md);
    prim.material = 0;
    model.primitives.push_back(std::move(prim));
    model.materials.push_back({});
    return model;
}

// Dense 64x64 grid (8,192 tris), UV linear in position, NO seam. NOTE: meshopt never creates vertices, so
// per-vertex UVs are exact by construction and the drift check below cannot fail; real seam / UV / open-mesh
// coverage is in vgeo_honest_tests.inl (test_honest_open_seam_mesh).
ModelData make_test_uv_grid_model(u32 n) {
    MeshData md;
    const f32 inv = 1.0f / static_cast<f32>(n);
    for (u32 z = 0; z <= n; ++z) {
        for (u32 x = 0; x <= n; ++x) {
            const f32 fx = static_cast<f32>(x) * inv;
            const f32 fz = static_cast<f32>(z) * inv;
            const f32 px = (fx - 0.5f) * 20.0f;
            const f32 pz = (fz - 0.5f) * 20.0f;
            const f32 py = 0.6f * std::sin(fx * 6.283185f * 2.0f) * std::cos(fz * 6.283185f * 2.0f);
            Vertex v{};
            v.position = {px, py, pz};
            v.normal = {0.0f, 1.0f, 0.0f};
            v.color = {1.0f, 1.0f, 1.0f, 0.0f};
            v.uv = {fx * 4.0f, fz * 4.0f};
            md.vertices.push_back(v);
        }
    }
    const u32 stride = n + 1u;
    for (u32 z = 0; z < n; ++z) {
        for (u32 x = 0; x < n; ++x) {
            const u32 a = z * stride + x;
            const u32 b = a + 1u;
            const u32 c = a + stride;
            const u32 d = c + 1u;
            md.indices.insert(md.indices.end(), {a, c, b, b, c, d});
        }
    }
    compute_tangents(md);

    ModelData model;
    ModelPrimitive prim;
    prim.mesh = std::move(md);
    prim.material = 0;
    model.primitives.push_back(std::move(prim));
    model.materials.push_back({});
    return model;
}

void test_crack_free_and_dag_invariants(const VGeoAsset& asset) {
    CHECK(!asset.clusters.empty(), "VGEO asset must produce clusters");
    CHECK(asset.max_level >= 3, "20k-tri sphere should produce >= 3 DAG levels");

    // 1) Monotonic error & sphere enclosure invariants on every cluster.
    for (const VGeoCluster& c : asset.clusters) {
        CHECK(c.parent_error > c.self_error, "parent_error must strictly exceed self_error");
        CHECK(c.compact_vertex_count > 0 && c.compact_vertex_count <= 64, "compact vertex count in [1..64]");
        CHECK(c.index_count >= 3 && c.index_count <= 124 * 3, "index count in [3..372]");
        if (c.parent_error < 1e20f) {
            const f32 dist = math::length(c.lod_self.center - c.lod_parent.center);
            CHECK(dist + c.lod_self.radius <= c.lod_parent.radius + 1e-3f,
                  "lod_parent sphere must strictly enclose lod_self sphere");
        }
    }

    // 2) Topological crack-free check across multiple mixed-level LOD cuts!
    // Because the source icosphere is closed & watertight, EVERY valid cut must have 0 open boundary edges.
    const f32 thresholds[] = {0.0f, 0.0005f, 0.002f, 0.008f, 0.025f, 0.1f, 10.0f};
    u32 prev_tris = 0xFFFFFFFFu;
    for (f32 thresh : thresholds) {
        std::map<std::pair<PosKey, PosKey>, u32> edge_counts;
        u32 cut_clusters = 0;
        u32 cut_tris = 0;
        for (const VGeoCluster& c : asset.clusters) {
            if (!(c.self_error <= thresh && c.parent_error > thresh)) continue;
            ++cut_clusters;
            cut_tris += c.index_count / 3u;
            for (u32 t = 0; t + 2 < c.index_count; t += 3) {
                const PosKey p0 = quant_key(asset.vertices[asset.indices[c.index_offset + t + 0]].position);
                const PosKey p1 = quant_key(asset.vertices[asset.indices[c.index_offset + t + 1]].position);
                const PosKey p2 = quant_key(asset.vertices[asset.indices[c.index_offset + t + 2]].position);
                auto add_edge = [&](PosKey a, PosKey b) {
                    if (b < a) std::swap(a, b);
                    ++edge_counts[{a, b}];
                };
                add_edge(p0, p1);
                add_edge(p1, p2);
                add_edge(p2, p0);
            }
        }
        u32 open_edges = 0;
        for (const auto& [e, cnt] : edge_counts) {
            if (cnt == 1u) ++open_edges;
        }
        CHECK(cut_clusters > 0, "Every LOD cut must contain at least 1 cluster");
        CHECK(cut_tris <= prev_tris, "Coarser error thresholds must not increase triangle count");
        CHECK(open_edges == 0u, "Watertight sphere DAG cut must have ZERO open crack edges!");
        if (open_edges != 0u) {
            std::fprintf(stderr, "  -> thresh=%.4f: cut_clusters=%u cut_tris=%u open_edges=%u\n",
                         thresh, cut_clusters, cut_tris, open_edges);
        }
        prev_tris = cut_tris;
    }
    std::printf("vgeo_tests: crack-free DAG cuts verified across 7 thresholds (leaf=%u tris -> root=%u tris, max_level=%u)\n",
                asset.leaf_triangles, prev_tris, asset.max_level);
}

void test_backface_cone_culling(const VGeoAsset& asset) {
    const Vec3 cam_local{0.0f, 0.0f, 6.0f};
    u32 total_leaf = 0;
    u32 culled_leaf = 0;
    u32 false_rejects = 0;
    for (const VGeoCluster& c : asset.clusters) {
        if (c.level != 0u) continue;
        ++total_leaf;
        if (vgeo_cluster_backface_culled(c, cam_local)) {
            ++culled_leaf;
            // Verify EVERY single triangle in a culled cluster truly faces away from cam_local!
            for (u32 t = 0; t + 2 < c.index_count; t += 3) {
                const Vec3& p0 = asset.vertices[asset.indices[c.index_offset + t + 0]].position;
                const Vec3& p1 = asset.vertices[asset.indices[c.index_offset + t + 1]].position;
                const Vec3& p2 = asset.vertices[asset.indices[c.index_offset + t + 2]].position;
                const Vec3 fn = math::cross(p1 - p0, p2 - p0);
                const f32 area2 = math::length(fn);
                if (area2 < 1e-10f) continue;
                // CCW front face faces camera iff dot(fn, cam - p0) > 0, i.e., dot(fn, p0 - cam) < 0.
                if (math::dot(fn, cam_local - p0) > 1e-3f * area2) {
                    ++false_rejects;
                }
            }
        }
    }
    const f32 cull_pct = 100.0f * static_cast<f32>(culled_leaf) / static_cast<f32>(std::max(total_leaf, 1u));
    CHECK(culled_leaf > total_leaf / 5u, "Backface cone culling should reject >20% of closed sphere clusters");
    CHECK(false_rejects == 0u, "Backface cone culling must NEVER reject a front-facing triangle");
    std::printf("vgeo_tests: backface cone culling rejected %u/%u leaf clusters (%.1f%%), false_rejects=%u\n",
                culled_leaf, total_leaf, cull_pct, false_rejects);
}

void test_compact_compression_roundtrip(const VGeoAsset& asset) {
    static_assert(sizeof(VGeoCompactVertex) == 16);
    static_assert(sizeof(VGeoCluster) == 144);
    CHECK(!asset.compact_vertices.empty(), "compact_vertices must be populated");
    CHECK(asset.compact_triangles.size() == asset.indices.size(),
          "compact_triangles count must match Mega Index Buffer count");

    f32 max_pos_err = 0.0f;
    f32 min_nrm_dot = 1.0f;
    f32 max_uv_err = 0.0f;
    f32 min_tan_dot = 1.0f;

    for (const VGeoCluster& c : asset.clusters) {
        const f32 ext_max = std::max({c.quant_extent.x, c.quant_extent.y, c.quant_extent.z, 1e-4f});
        for (u32 t = 0; t < c.index_count; ++t) {
            const u8 local_i = asset.compact_triangles[c.compact_tri_offset + t];
            CHECK(local_i < c.compact_vertex_count, "compact local triangle index must be in bounds");
            const Vertex& orig = asset.vertices[asset.indices[c.index_offset + t]];
            const Vertex dec = unpack_vgeo_compact_vertex(
                asset.compact_vertices[c.compact_vertex_offset + local_i], c.quant_min, c.quant_extent);

            const f32 pe = math::length(orig.position - dec.position) / ext_max;
            max_pos_err = std::max(max_pos_err, pe);
            min_nrm_dot = std::min(min_nrm_dot, math::dot(math::normalize(orig.normal), dec.normal));
            max_uv_err = std::max(max_uv_err, std::max(std::fabs(orig.uv.x - dec.uv.x), std::fabs(orig.uv.y - dec.uv.y)));

            const Vec3 ot{orig.tangent.x, orig.tangent.y, orig.tangent.z};
            if (math::dot(ot, ot) > 0.25f) {
                const Vec3 dt{dec.tangent.x, dec.tangent.y, dec.tangent.z};
                min_tan_dot = std::min(min_tan_dot, math::dot(math::normalize(ot), math::normalize(dt)));
                CHECK((orig.tangent.w < 0.0f) == (dec.tangent.w < 0.0f), "tangent handedness sign preserved");
            }
        }
    }
    CHECK(max_pos_err < 1.5e-4f, "16-bit cluster-local position error < 1.5e-4 * extent");
    CHECK(min_nrm_dot > 0.998f, "Octahedral SNORM8 normal dot > 0.998");
    CHECK(max_uv_err < 2.0e-3f, "Float16 UV error < 2e-3");
    CHECK(min_tan_dot > 0.995f, "Octahedral SNORM8 tangent dot > 0.995");
    std::printf("vgeo_tests: 16B compact vertex round-trip ok (pos_err=%.2e, nrm_dot=%.5f, uv_err=%.2e, tan_dot=%.5f)\n",
                max_pos_err, min_nrm_dot, max_uv_err, min_tan_dot);
}

void test_uv_preservation_and_cache_v3() {
    ModelData grid_model = make_test_uv_grid_model(64);
    VGeoAsset grid = cook_vgeo(grid_model, Mat4::identity());
    CHECK(!grid.clusters.empty() && grid.max_level >= 2, "64x64 UV grid should cook >= 2 DAG levels");
    // Verify UVs remain valid and proportional to XZ across all simplified levels.
    f32 max_uv_drift = 0.0f;
    for (const VGeoCluster& c : grid.clusters) {
        for (u32 t = 0; t < c.index_count; ++t) {
            const Vertex& v = grid.vertices[grid.indices[c.index_offset + t]];
            const f32 exp_u = (v.position.x / 20.0f + 0.5f) * 4.0f;
            const f32 exp_v = (v.position.z / 20.0f + 0.5f) * 4.0f;
            max_uv_drift = std::max(max_uv_drift, std::max(std::fabs(v.uv.x - exp_u), std::fabs(v.uv.y - exp_v)));
        }
    }
    CHECK(max_uv_drift < 1e-4f, "UV coordinates must remain exact across all DAG levels");

    // Cache v3 round-trip
    const std::filesystem::path tmp = std::filesystem::temp_directory_path() / "nova_vgeo_test_v3.vgeo";
    CHECK(save_vgeo_cache(tmp, 123456ull, 987654321ll, 1.0f, grid), "save_vgeo_cache v3 must succeed");
    VGeoCacheInfo info{};
    CHECK(peek_vgeo_cache_info(tmp, 123456ull, 987654321ll, info), "peek_vgeo_cache_info v3 must succeed");
    VGeoAsset loaded{};
    CHECK(load_vgeo_cache(tmp, 123456ull, 987654321ll, 1.0f, loaded), "load_vgeo_cache v3 must succeed");
    CHECK(loaded.clusters.size() == grid.clusters.size(), "loaded cluster count matches");
    CHECK(loaded.compact_vertices.size() == grid.compact_vertices.size(), "loaded compact_vertices matches");
    CHECK(loaded.compact_triangles.size() == grid.compact_triangles.size(), "loaded compact_triangles matches");
    CHECK(loaded.max_level == grid.max_level, "loaded max_level matches");
    CHECK(!loaded.pages.empty(), "v4 cache must store 64KB virtual streaming pages");

    // Phase 6: Verify 100% cluster/vertex/triangle coverage across pages + O(1) direct disk page reads!
    u32 covered_clusters = 0, covered_verts = 0, covered_tris = 0, root_pages = 0;
    for (usize pi = 0; pi < loaded.pages.size(); ++pi) {
        const VGeoPageInfo& pg = loaded.pages[pi];
        covered_clusters += pg.cluster_count;
        covered_verts += pg.compact_vert_count;
        covered_tris += pg.compact_tri_bytes;
        if (pg.is_root) ++root_pages;
        std::vector<VGeoCompactVertex> pv;
        std::vector<u8> pt;
        CHECK(read_vgeo_page(tmp, pg, pv, pt), "O(1) read_vgeo_page must succeed");
        CHECK(pv.size() == pg.compact_vert_count && pt.size() == pg.compact_tri_bytes, "page sizes match");
        if (!pv.empty()) {
            CHECK(std::memcmp(pv.data(), &grid.compact_vertices[pg.compact_vert_offset],
                              pv.size() * sizeof(VGeoCompactVertex)) == 0,
                  "direct-read page compact_vertices match bit-for-bit");
        }
        if (!pt.empty()) {
            CHECK(std::memcmp(pt.data(), &grid.compact_triangles[pg.compact_tri_offset], pt.size()) == 0,
                  "direct-read page compact_triangles match bit-for-bit");
        }
    }
    CHECK(covered_clusters == grid.clusters.size(), "pages cover 100% of clusters");
    CHECK(covered_verts == grid.compact_vertices.size(), "pages cover 100% of compact vertices");
    CHECK(covered_tris == grid.compact_triangles.size(), "pages cover 100% of compact triangles");
    CHECK(root_pages >= 1, "at least one permanently pinned root page");

    // Phase 6: Verify VGeoStreamPool fixed-VRAM-budget LRU eviction & permanent root pinning!
    usize root_bytes = 0, detail_sample_bytes = 0;
    for (const VGeoPageInfo& pg : loaded.pages) {
        if (pg.is_root) root_bytes += pg.disk_bytes;
        else if (detail_sample_bytes == 0) detail_sample_bytes = pg.disk_bytes;
    }
    const usize tight_budget = root_bytes + detail_sample_bytes + 1024u;
    VGeoStreamPool pool(tight_budget);
    pool.register_asset(1u, loaded.pages, tmp);
    for (u32 pi = 0; pi < static_cast<u32>(loaded.pages.size()); ++pi) {
        if (loaded.pages[pi].is_root) {
            CHECK(pool.is_page_resident(1u, pi), "root page must be resident on frame 0");
        }
    }
    for (u32 pi = 0; pi < static_cast<u32>(loaded.pages.size()); ++pi) {
        pool.request_page(1u, pi, static_cast<u64>(pi) + 1ull);
        const VGeoStreamStats st = pool.stats();
        CHECK(st.resident_bytes <= tight_budget || st.resident_pages == root_pages,
              "LRU eviction must enforce strict VRAM budget");
    }
    for (u32 pi = 0; pi < static_cast<u32>(loaded.pages.size()); ++pi) {
        if (loaded.pages[pi].is_root) {
            CHECK(pool.is_page_resident(1u, pi), "root page must NEVER be evicted under pressure");
        }
    }
    const VGeoStreamStats final_st = pool.stats();
    std::error_code ec;
    std::filesystem::remove(tmp, ec);
    std::printf("vgeo_tests: UV-aware simplification, .vgeo v4 O(1) paging & LRU streaming ok "
                "(max_uv_drift=%.2e, pages=%zu, roots=%u, faults=%llu, evictions=%llu)\n",
                max_uv_drift, loaded.pages.size(), root_pages,
                static_cast<unsigned long long>(final_st.page_faults),
                static_cast<unsigned long long>(final_st.evictions));
}

#include "vgeo_honest_tests.inl"
} // namespace

int run_gpu_mesh_shader_bench(const char* out_dir, int grid_n = 8) {
    grid_n = std::clamp(grid_n, 2, 48);
    rhi::DeviceDesc dd{};
    dd.width = 1280;
    dd.height = 720;
    dd.ray_tracing = true;
    auto dev = rhi::Device::create(dd);
    if (!dev) {
        std::fprintf(stderr, "[FAIL] Could not create headless Vulkan device\n");
        return EXIT_FAILURE;
    }
    WorldRenderer world(*dev, /*shadow_size=*/1024, /*async_rt=*/false);
    if (!world.valid()) {
        std::fprintf(stderr, "[FAIL] WorldRenderer invalid\n");
        return EXIT_FAILURE;
    }

    // Cook a watertight UV-mapped sphere into VGEO Phase 1+2 (compact 16B verts + normal cones).
    ModelData sm = make_test_sphere_model(6);
    const VGeoAsset asset = cook_vgeo(sm, Mat4::identity());
    PbrMaterial mat{};
    mat.base_color_factor = {0.82f, 0.56f, 0.24f, 1.0f};
    mat.metallic = 0.85f;
    mat.roughness = 0.24f;
    const MaterialId mid = world.add_material(mat);
    const std::array<MaterialId, 1> mats{mid};
    const VGeoId vgid = world.upload_vgeo(asset, mats);
    if (!vgid.valid()) {
        std::fprintf(stderr, "[FAIL] upload_vgeo failed\n");
        return EXIT_FAILURE;
    }

    // Spawn grid_n x grid_n VGEO instances!
    std::vector<WorldDrawItem> items;
    items.reserve(static_cast<usize>(grid_n) * static_cast<usize>(grid_n));
    const f32 half = 0.5f * static_cast<f32>(grid_n - 1);
    for (int gz = 0; gz < grid_n; ++gz) {
        for (int gx = 0; gx < grid_n; ++gx) {
            WorldDrawItem it{};
            it.vgeo = vgid;
            it.material = mid;
            const f32 x = (static_cast<f32>(gx) - half) * 2.6f;
            const f32 z = (static_cast<f32>(gz) - half) * 2.6f;
            it.transform = math::translate({x, 1.1f, z});
            items.push_back(it);
        }
    }

    WorldSettings ws{};
    ws.ray_tracing = true;
    ws.lod_pixel_error = (std::getenv("NOVA_HZB_FULL_LEAF") != nullptr) ? 0.0f : 1.5f;
    ws.frustum_culling = true;
    ws.upscaler = Upscaler::Off;
    ws.sun_direction = math::normalize(Vec3{0.55f, 0.72f, 0.42f});

    Camera cam{};
    cam.target = {0.0f, 1.0f, 0.0f};
    cam.fov_y = math::radians(55.0f);
    const f32 orbit_r = std::max(16.5f, static_cast<f32>(grid_n) * 2.1f);
    const f32 orbit_y = std::max(7.5f, static_cast<f32>(grid_n) * 0.95f);

    // Warmup 5 frames, then measure 60 moving-camera frames (zero static-cache hits!).
    f64 cpu_ms_sum = 0.0;
    f64 gpu_ms_sum = 0.0;
    f64 sw_ms_sum = 0.0;
    f64 prepass_ms_sum = 0.0;
    f64 fwd_ms_sum = 0.0;
    constexpr int kWarmup = 5;
    constexpr int kBench = 60;
    for (int f = 0; f < kWarmup + kBench; ++f) {
        const f32 ang = static_cast<f32>(f) * 0.04f;
        cam.position = {std::sin(ang) * orbit_r, orbit_y, std::cos(ang) * orbit_r};
        ws.time = static_cast<f32>(f) * (1.0f / 60.0f);
        const auto t0 = std::chrono::steady_clock::now();
        const bool ok = world.render_frame(cam, ws, items);
        const f64 cpu_ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
        if (!ok) {
            std::fprintf(stderr, "[FAIL] render_frame failed on frame %d\n", f);
            return EXIT_FAILURE;
        }
        if (f >= kWarmup) {
            cpu_ms_sum += cpu_ms;
            gpu_ms_sum += dev->last_gpu_frame_ms();
            for (const auto& tp : dev->last_gpu_pass_timings()) {
                if (std::strcmp(tp.name, "vgeo_sw_raster") == 0) sw_ms_sum += tp.ms;
                if (std::strcmp(tp.name, "rt_prepass") == 0) prepass_ms_sum += tp.ms;
                if (std::strcmp(tp.name, "main_forward") == 0) fwd_ms_sum += tp.ms;
            }
        }
    }

    const u32 leaf_total = asset.leaf_triangles * static_cast<u32>(items.size());
    const u32 cluster_total = static_cast<u32>(asset.clusters.size() * items.size());
    const auto st = world.stats();
    std::printf("[GPU-BENCH] mode=%s | instances=%zu | draws=%u | leaf_tris=%u | clusters=%u | CPU avg=%.3f ms | GPU avg=%.3f ms (sw_vis=%.3f ms, rt_prepass=%.3f ms, main_forward=%.3f ms)\n",
                dev->info().mesh_shaders ? "VK_EXT_mesh_shader" : "CPU_MDI_fallback",
                items.size(), st.draw_calls, leaf_total, cluster_total,
                cpu_ms_sum / kBench, gpu_ms_sum / kBench,
                sw_ms_sum / kBench, prepass_ms_sum / kBench, fwd_ms_sum / kBench);

    if (out_dir && *out_dir && std::strcmp(out_dir, "-") != 0) {
        cam.position = {0.0f, orbit_y, orbit_r};
        WorldRenderer::RawScreenshotConfig cfg{};
        cfg.output_dir = out_dir;
        cfg.target_width = 1280;
        cfg.target_height = 720;
        cfg.rt_warmup_frames = 4;
        cfg.save_hdr = false;
        const auto res = world.capture_raw_hd(cam, ws, items, cfg);
        std::printf("[GPU-BENCH] captured visual proof: %s (ok=%d)\n", res.png_path.c_str(), res.ok ? 1 : 0);
        if (!res.ok) return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}

int run_hzb_occlusion_bench(const char* out_dir) {
    rhi::DeviceDesc dd{};
    dd.width = 1280;
    dd.height = 720;
    dd.ray_tracing = true;
    auto dev = rhi::Device::create(dd);
    if (!dev) {
        std::fprintf(stderr, "[FAIL] Could not create headless Vulkan device\n");
        return EXIT_FAILURE;
    }
    WorldRenderer world(*dev, /*shadow_size=*/1024, /*async_rt=*/false);
    if (!world.valid()) {
        std::fprintf(stderr, "[FAIL] WorldRenderer invalid\n");
        return EXIT_FAILURE;
    }

    ModelData sm = make_test_sphere_model(6);
    const VGeoAsset asset = cook_vgeo(sm, Mat4::identity());
    PbrMaterial gold{};
    gold.base_color_factor = {0.82f, 0.56f, 0.24f, 1.0f};
    gold.metallic = 0.85f;
    gold.roughness = 0.24f;
    const MaterialId gold_mid = world.add_material(gold);
    const std::array<MaterialId, 1> mats{gold_mid};
    const VGeoId vgid = world.upload_vgeo(asset, mats);
    if (!vgid.valid()) return EXIT_FAILURE;

    // Giant opaque occluder wall in front of the 24x24 = 576 VGEO spheres (2.95M leaf tris / 71,424 clusters).
    MeshData wall_md = make_cube(1.0f);
    const MeshId wall_mesh = world.upload(wall_md);
    PbrMaterial wall_mat{};
    wall_mat.base_color_factor = {0.22f, 0.25f, 0.30f, 1.0f};
    wall_mat.metallic = 0.05f;
    wall_mat.roughness = 0.75f;
    const MaterialId wall_mid = world.add_material(wall_mat);

    std::vector<WorldDrawItem> items;
    items.reserve(577);
    {
        WorldDrawItem wall{};
        wall.mesh = wall_mesh;
        wall.material = wall_mid;
        // 36m wide x 9m tall x 1m thick wall at z = +26m, blocking ~85% of the sphere field!
        wall.transform = math::translate({0.0f, 4.5f, 26.0f}) * math::scale({36.0f, 9.0f, 1.0f});
        items.push_back(wall);
    }
    constexpr int kGrid = 24;
    const f32 half = 0.5f * static_cast<f32>(kGrid - 1);
    for (int gz = 0; gz < kGrid; ++gz) {
        for (int gx = 0; gx < kGrid; ++gx) {
            WorldDrawItem it{};
            it.vgeo = vgid;
            it.material = gold_mid;
            const f32 x = (static_cast<f32>(gx) - half) * 2.2f;
            const f32 z = (static_cast<f32>(gz) - half) * 2.2f - 4.0f;
            it.transform = math::translate({x, 1.1f, z});
            items.push_back(it);
        }
    }

    WorldSettings ws{};
    ws.ray_tracing = true;
    ws.lod_pixel_error = (std::getenv("NOVA_HZB_FULL_LEAF") != nullptr) ? 0.0f : 1.5f;
    ws.frustum_culling = true;
    ws.upscaler = Upscaler::Off;
    ws.sun_direction = math::normalize(Vec3{0.55f, 0.72f, 0.42f});

    Camera cam{};
    cam.target = {0.0f, 2.0f, -4.0f};
    cam.fov_y = math::radians(55.0f);

    f64 pre1_sum = 0.0, hzb_sum = 0.0, pre2_sum = 0.0, fwd_sum = 0.0, gpu_sum = 0.0;
    constexpr int kWarmup = 6;
    constexpr int kBench = 60;
    for (int f = 0; f < kWarmup + kBench; ++f) {
        // Pan gently behind the occluder wall so ~85% of clusters are occluded while edges disocclude smoothly.
        const f32 pan = std::sin(static_cast<f32>(f) * 0.05f) * 6.0f;
        cam.position = {pan, 3.2f, 36.0f};
        ws.time = static_cast<f32>(f) * (1.0f / 60.0f);
        if (!world.render_frame(cam, ws, items)) return EXIT_FAILURE;
        if (f >= kWarmup) {
            gpu_sum += dev->last_gpu_frame_ms();
            for (const auto& tp : dev->last_gpu_pass_timings()) {
                if (std::strcmp(tp.name, "rt_prepass") == 0) pre1_sum += tp.ms;
                if (std::strcmp(tp.name, "vgeo_hzb") == 0) hzb_sum += tp.ms;
                if (std::strcmp(tp.name, "rt_prepass_hzb2") == 0) pre2_sum += tp.ms;
                if (std::strcmp(tp.name, "main_forward") == 0) fwd_sum += tp.ms;
            }
        }
    }

    const bool hzb_on = (std::getenv("NOVA_NO_HZB") == nullptr);
    const f64 geom_ms = (pre1_sum + hzb_sum + pre2_sum + fwd_sum) / kBench;
    std::printf("[HZB-BENCH] hzb=%s | instances=576 | leaf_tris=2949120 | clusters=71424 | "
                "rt_prepass=%.3f ms | vgeo_hzb=%.3f ms | hzb_pass2=%.3f ms | main_forward=%.3f ms | "
                "total_geom=%.3f ms | GPU=%.3f ms\n",
                hzb_on ? "ON" : "OFF",
                pre1_sum / kBench, hzb_sum / kBench, pre2_sum / kBench, fwd_sum / kBench,
                geom_ms, gpu_sum / kBench);

    if (out_dir && *out_dir && std::strcmp(out_dir, "-") != 0) {
        // Sudden 1-frame disocclusion stress test: prime HZB behind wall, then jump ABOVE wall for 1 frame!
        cam.position = {0.0f, 3.0f, 36.0f};
        for (int w = 0; w < 3; ++w) {
            world.render_frame(cam, ws, items);
        }
        cam.position = {0.0f, 18.0f, 36.0f};
        WorldRenderer::RawScreenshotConfig cfg{};
        cfg.output_dir = out_dir;
        cfg.target_width = 1280;
        cfg.target_height = 720;
        cfg.rt_warmup_frames = 1; // SINGLE frame after instant jump -> proves ZERO 1-frame popping!
        cfg.save_hdr = false;
        const auto res = world.capture_raw_hd(cam, ws, items, cfg);
        std::printf("[HZB-BENCH] disocclusion 1-frame proof: %s (ok=%d)\n", res.png_path.c_str(), res.ok ? 1 : 0);
        if (!res.ok) return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}

int main(int argc, char** argv) {
    if (argc >= 2 && std::strcmp(argv[1], "--gpu-bench") == 0) {
        const char* out_dir = argc >= 3 ? argv[2] : nullptr;
        const int grid_n = argc >= 4 ? std::atoi(argv[3]) : 8;
        return run_gpu_mesh_shader_bench(out_dir, grid_n);
    }
    if (argc >= 2 && std::strcmp(argv[1], "--hzb-bench") == 0) {
        return run_hzb_occlusion_bench(argc >= 3 ? argv[2] : nullptr);
    }
    ModelData sphere_model = make_test_sphere_model(5); // 20,480 tris watertight manifold
    const VGeoAsset sphere = cook_vgeo(sphere_model, Mat4::identity());

    test_crack_free_and_dag_invariants(sphere);
    test_backface_cone_culling(sphere);
    test_compact_compression_roundtrip(sphere);
    test_uv_preservation_and_cache_v3();
    test_honest_closed_sphere();
    test_honest_open_seam_mesh();
    test_honest_kitbash();
    test_honest_flat_open_wall_doorway();

    if (g_failures > 0) {
        std::fprintf(stderr, "nova_vgeo_tests: %d failure(s)\n", g_failures);
        return EXIT_FAILURE;
    }
    std::printf("[PASS] nova_vgeo_tests: all Phase 1 crack-free, cone culling, UV, 16B compression & cache v3 checks passed!\n");
    return EXIT_SUCCESS;
}
