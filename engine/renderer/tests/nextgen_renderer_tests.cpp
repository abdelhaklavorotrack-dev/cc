#include "nova/renderer/nextgen_renderer.hpp"

#include "nova/math/math.hpp"
#include "nova/renderer/mesh.hpp"
#include "nova/rhi/rhi.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <thread>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using namespace nova;
using namespace nova::renderer;

#define CHECK(c)                                                                                \
    do {                                                                                        \
        if (!(c)) {                                                                             \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                   \
            std::exit(1);                                                                       \
        }                                                                                       \
    } while (0)

namespace {

struct ImageStats {
    f64 mean_r = 0.0;
    f64 mean_g = 0.0;
    f64 mean_b = 0.0;
    f64 mean_lum = 0.0;
    f64 var_lum = 0.0;
    u32 non_finite = 0;
    u32 negative = 0;
    u32 pixels = 0;
};

ImageStats read_accum_stats(rhi::Device& device, rhi::TextureHandle tex, bool center_disk_only) {
    std::vector<u8> bytes;
    u32 w = 0, h = 0;
    rhi::Format fmt = rhi::Format::Undefined;
    CHECK(device.readback_texture(tex, bytes, w, h, fmt));
    CHECK(fmt == rhi::Format::RGBA32_Float);
    CHECK(bytes.size() == static_cast<usize>(w) * h * 16u);

    const auto* px = reinterpret_cast<const f32*>(bytes.data());
    const f64 cx = 0.5 * static_cast<f64>(w);
    const f64 cy = 0.5 * static_cast<f64>(h);
    const f64 rad = 0.28 * static_cast<f64>(w < h ? w : h);
    const f64 rad2 = rad * rad;

    ImageStats st{};
    f64 sum_l2 = 0.0;
    for (u32 y = 0; y < h; ++y) {
        for (u32 x = 0; x < w; ++x) {
            const f32 r = px[(y * w + x) * 4u + 0u];
            const f32 g = px[(y * w + x) * 4u + 1u];
            const f32 b = px[(y * w + x) * 4u + 2u];
            if (!std::isfinite(r) || !std::isfinite(g) || !std::isfinite(b)) {
                ++st.non_finite;
                continue;
            }
            if (r < -1e-5f || g < -1e-5f || b < -1e-5f) {
                ++st.negative;
            }
            if (center_disk_only) {
                const f64 dx = static_cast<f64>(x) + 0.5 - cx;
                const f64 dy = static_cast<f64>(y) + 0.5 - cy;
                if (dx * dx + dy * dy > rad2) continue;
            }
            const f64 lum = 0.2126 * r + 0.7152 * g + 0.0722 * b;
            st.mean_r += r;
            st.mean_g += g;
            st.mean_b += b;
            st.mean_lum += lum;
            sum_l2 += lum * lum;
            ++st.pixels;
        }
    }
    CHECK(st.pixels > 0);
    st.mean_r /= static_cast<f64>(st.pixels);
    st.mean_g /= static_cast<f64>(st.pixels);
    st.mean_b /= static_cast<f64>(st.pixels);
    st.mean_lum /= static_cast<f64>(st.pixels);
    st.var_lum = std::max(0.0, sum_l2 / static_cast<f64>(st.pixels) - st.mean_lum * st.mean_lum);
    return st;
}

void render_n_frames(NextGenRenderer& renderer, const Camera& cam, const WorldSettings& ws,
                     std::span<const WorldDrawItem> items, u32 frames) {
    for (u32 i = 0; i < frames; ++i) {
        CHECK(renderer.render_frame(cam, ws, items));
    }
}

} // namespace

int main() {
    rhi::DeviceDesc dd{};
    dd.window = nullptr;
    dd.width = 256;
    dd.height = 256;
    dd.vsync = false;
    dd.validation = true;
    dd.ray_tracing = true;

    auto device = rhi::Device::create(dd);
    if (!device) {
        std::puts("nova_nextgen_tests: skipped (no Vulkan device)");
        return 0;
    }
    std::printf("Device: %s (%s) | RT=%d | Validation=%d | Timing=%d\n",
                device->info().device_name.c_str(), device->info().api_version.c_str(),
                device->info().ray_tracing ? 1 : 0, device->info().validation ? 1 : 0,
                device->info().gpu_timing ? 1 : 0);
    if (!device->info().ray_tracing) {
        std::puts("nova_nextgen_tests: skipped (hardware ray tracing unavailable)");
        return 0;
    }

    NextGenRenderer renderer(*device);
    CHECK(renderer.valid());

    // Upload test meshes: sphere + floor + glass slab
    const MeshId sphere_mesh = renderer.upload(make_icosphere(3));
    const MeshId plane_mesh = renderer.upload(make_plane(10.0f));
    const MeshId cube_mesh = renderer.upload(make_cube(1.0f));
    CHECK(sphere_mesh.id != 0 && plane_mesh.id != 0 && cube_mesh.id != 0);

    // =========================================================================
    // TEST 1: White Furnace Energy Conservation (metallic x roughness + glass + coat)
    // =========================================================================
    std::puts("\n=== [TEST 1] White Furnace Energy Conservation ===");
    {
        Camera cam{};
        cam.position = {0.0f, 0.0f, 2.35f};
        cam.target = {0.0f, 0.0f, 0.0f};
        cam.up = {0.0f, 1.0f, 0.0f};
        cam.fov_y = math::radians(50.0f);

        WorldSettings ws{};
        ws.pt_denoise = false;         // unbiased reference mode
        ws.pt_samples_per_frame = 64;  // 64 * 4 = 256 SPP
        ws.exposure = 1.0f;

        PbrMaterial mat{};
        mat.base_color_factor = {1.0f, 1.0f, 1.0f, 1.0f};
        const MaterialId mat_id = renderer.add_material(mat);

        WorldDrawItem item{};
        item.mesh = sphere_mesh;
        item.material = mat_id;
        item.transform = math::Mat4::identity();
        const std::vector<WorldDrawItem> items = {item};

        NextGenDebug dbg{};
        dbg.white_furnace = true;
        dbg.mis = NextGenDebug::Mis::Balanced;
        renderer.set_debug(dbg);

        struct FurnaceCase {
            const char* name;
            f32 metallic;
            f32 roughness;
            f32 transmission;
            f32 coat;
            f32 ior;
            f64 max_err;
        };
        const FurnaceCase cases[] = {
            {"Dielectric m=0.0 r=0.05", 0.0f, 0.05f, 0.0f, 0.0f, 1.5f, 0.015},
            {"Dielectric m=0.0 r=0.30", 0.0f, 0.30f, 0.0f, 0.0f, 1.5f, 0.015},
            {"Dielectric m=0.0 r=0.80", 0.0f, 0.80f, 0.0f, 0.0f, 1.5f, 0.015},
            {"HalfMetal  m=0.5 r=0.05", 0.5f, 0.05f, 0.0f, 0.0f, 1.5f, 0.015},
            {"HalfMetal  m=0.5 r=0.30", 0.5f, 0.30f, 0.0f, 0.0f, 1.5f, 0.015},
            {"HalfMetal  m=0.5 r=0.80", 0.5f, 0.80f, 0.0f, 0.0f, 1.5f, 0.015},
            {"Metal      m=1.0 r=0.05", 1.0f, 0.05f, 0.0f, 0.0f, 1.5f, 0.015},
            {"Metal      m=1.0 r=0.30", 1.0f, 0.30f, 0.0f, 0.0f, 1.5f, 0.015},
            {"Metal      m=1.0 r=0.80", 1.0f, 0.80f, 0.0f, 0.0f, 1.5f, 0.015},
            {"ClearGlass t=1.0 r=0.02", 0.0f, 0.02f, 1.0f, 0.0f, 1.5f, 0.025},
            {"RoughGlass t=1.0 r=0.30", 0.0f, 0.30f, 1.0f, 0.0f, 1.5f, 0.025},
            {"Clearcoat  c=1.0 r=0.40", 0.0f, 0.40f, 0.0f, 1.0f, 1.5f, 0.020},
        };

        for (const FurnaceCase& tc : cases) {
            mat.metallic = tc.metallic;
            mat.roughness = tc.roughness;
            mat.transmission_factor = tc.transmission;
            mat.clearcoat_factor = tc.coat;
            mat.ior = tc.ior;
            renderer.update_material(mat_id, mat);
            renderer.reset_accumulation();

            render_n_frames(renderer, cam, ws, items, 4);
            CHECK(renderer.stats().accumulated_samples == 256u);
            CHECK(renderer.stats().reference_mode == true);
            CHECK(renderer.stats().has_dielectric == (tc.transmission > 0.0f));

            const ImageStats st = read_accum_stats(*device, renderer.reference_accumulation(), true);
            const f64 err = std::fabs(st.mean_lum - 1.0);
            std::printf("  %-24s -> mean=(%.4f, %.4f, %.4f) lum=%.4f err=%.3f%% nonfinite=%u\n",
                        tc.name, st.mean_r, st.mean_g, st.mean_b, st.mean_lum, err * 100.0, st.non_finite);
            CHECK(st.non_finite == 0);
            CHECK(st.negative == 0);
            CHECK(err <= tc.max_err);
        }
    }

    // =========================================================================
    // TEST 2: MIS Equivalence (Balanced == LightSamplingOnly == BsdfSamplingOnly)
    // =========================================================================
    std::puts("\n=== [TEST 2] MIS Equivalence (Sun + Rect Light) ===");
    {
        Camera cam{};
        cam.position = {0.0f, 1.6f, 4.0f};
        cam.target = {0.0f, 0.6f, 0.0f};
        cam.up = {0.0f, 1.0f, 0.0f};
        cam.fov_y = math::radians(48.0f);

        PbrMaterial floor_m{};
        floor_m.base_color_factor = {0.65f, 0.65f, 0.65f, 1.0f};
        floor_m.metallic = 0.0f;
        floor_m.roughness = 0.45f;
        const MaterialId floor_mat = renderer.add_material(floor_m);

        PbrMaterial sphere_m{};
        sphere_m.base_color_factor = {0.75f, 0.45f, 0.25f, 1.0f};
        sphere_m.metallic = 0.25f;
        sphere_m.roughness = 0.25f;
        const MaterialId sphere_mat = renderer.add_material(sphere_m);

        WorldDrawItem floor_item{};
        floor_item.mesh = plane_mesh;
        floor_item.material = floor_mat;
        floor_item.transform = math::Mat4::identity();

        WorldDrawItem sphere_item{};
        sphere_item.mesh = sphere_mesh;
        sphere_item.material = sphere_mat;
        sphere_item.transform = math::translate({0.0f, 0.9f, 0.0f}) * math::scale({0.9f, 0.9f, 0.9f});

        const std::vector<WorldDrawItem> items = {floor_item, sphere_item};

        WorldSettings ws{};
        ws.pt_denoise = false;
        ws.pt_samples_per_frame = 64; // 64 * 8 = 512 SPP
        ws.sun_direction = {0.45f, 0.80f, 0.35f};
        ws.sun_color = {1.0f, 0.92f, 0.80f};
        ws.sun_intensity = 2.0f;
        ws.sun_angular_radius = 0.08f; // wide disc so BSDF-only converges accurately at 512 SPP
        ws.sky_zenith = {0.15f, 0.28f, 0.55f};
        ws.sky_horizon = {0.45f, 0.55f, 0.70f};
        ws.ground_color = {0.20f, 0.18f, 0.16f};
        ws.sky_gain = 0.6f;

        SceneLight rect{};
        rect.type = LightType::Rect;
        rect.position = {-1.2f, 3.2f, 0.8f};
        rect.direction = {0.25f, -0.95f, -0.15f};
        rect.color = {0.85f, 0.92f, 1.0f};
        rect.intensity = 4.0f;
        rect.radius = 0.9f;
        rect.height = 0.9f;
        ws.lights = {rect};

        auto run_mis = [&](NextGenDebug::Mis mode, const char* label) -> ImageStats {
            NextGenDebug dbg{};
            dbg.white_furnace = false;
            dbg.mis = mode;
            renderer.set_debug(dbg);
            renderer.reset_accumulation();
            render_n_frames(renderer, cam, ws, items, 8); // 512 SPP
            const ImageStats st = read_accum_stats(*device, renderer.reference_accumulation(), true);
            std::printf("  %-18s -> mean=(%.4f, %.4f, %.4f) lum=%.4f std=%.4f nonfinite=%u\n",
                        label, st.mean_r, st.mean_g, st.mean_b, st.mean_lum, std::sqrt(st.var_lum), st.non_finite);
            CHECK(st.non_finite == 0);
            CHECK(st.negative == 0);
            return st;
        };

        const ImageStats s_bal = run_mis(NextGenDebug::Mis::Balanced, "MIS Balanced");
        const ImageStats s_nee = run_mis(NextGenDebug::Mis::LightSamplingOnly, "LightSamplingOnly");
        const ImageStats s_bsdf = run_mis(NextGenDebug::Mis::BsdfSamplingOnly, "BsdfSamplingOnly");

        const f64 diff_nee = std::fabs(s_bal.mean_lum - s_nee.mean_lum) / std::max(s_bal.mean_lum, 1e-6);
        const f64 diff_bsdf = std::fabs(s_bal.mean_lum - s_bsdf.mean_lum) / std::max(s_bal.mean_lum, 1e-6);
        std::printf("  Delta(Balanced vs LightOnly) = %.3f%% | Delta(Balanced vs BsdfOnly) = %.3f%%\n",
                    diff_nee * 100.0, diff_bsdf * 100.0);
        CHECK(s_bal.mean_lum > 0.1);
        CHECK(diff_nee < 0.025);
        CHECK(diff_bsdf < 0.035);

        // =====================================================================
        // TEST 3: Dielectric Shadow Transmittance MIS Consistency (Glass Slab)
        // =====================================================================
        std::puts("\n=== [TEST 3] Glass Shadow Transmittance + MIS Consistency ===");
        PbrMaterial glass_m{};
        glass_m.base_color_factor = {0.88f, 0.96f, 1.0f, 1.0f};
        glass_m.metallic = 0.0f;
        glass_m.roughness = 0.04f;
        glass_m.ior = 1.5f;
        glass_m.transmission_factor = 1.0f;
        const MaterialId glass_mat = renderer.add_material(glass_m);

        WorldDrawItem glass_slab{};
        glass_slab.mesh = cube_mesh;
        glass_slab.material = glass_mat;
        glass_slab.transform = math::translate({0.35f, 1.9f, 0.3f}) * math::scale({2.4f, 0.08f, 2.4f});

        const std::vector<WorldDrawItem> glass_items = {floor_item, sphere_item, glass_slab};
        auto run_glass_mis = [&](NextGenDebug::Mis mode, const char* label) -> ImageStats {
            NextGenDebug dbg{};
            dbg.mis = mode;
            renderer.set_debug(dbg);
            renderer.reset_accumulation();
            render_n_frames(renderer, cam, ws, glass_items, 8);
            CHECK(renderer.stats().has_dielectric == true);
            const ImageStats st = read_accum_stats(*device, renderer.reference_accumulation(), true);
            std::printf("  %-18s -> mean=(%.4f, %.4f, %.4f) lum=%.4f nonfinite=%u\n",
                        label, st.mean_r, st.mean_g, st.mean_b, st.mean_lum, st.non_finite);
            CHECK(st.non_finite == 0);
            CHECK(st.negative == 0);
            return st;
        };

        const ImageStats g_bal = run_glass_mis(NextGenDebug::Mis::Balanced, "Glass Balanced");
        const ImageStats g_nee = run_glass_mis(NextGenDebug::Mis::LightSamplingOnly, "Glass LightOnly");
        const ImageStats g_bsdf = run_glass_mis(NextGenDebug::Mis::BsdfSamplingOnly, "Glass BsdfOnly");
        const f64 gdiff_nee = std::fabs(g_bal.mean_lum - g_nee.mean_lum) / std::max(g_bal.mean_lum, 1e-6);
        const f64 gdiff_bsdf = std::fabs(g_bal.mean_lum - g_bsdf.mean_lum) / std::max(g_bal.mean_lum, 1e-6);
        std::printf("  Glass Delta(Bal vs NEE) = %.3f%% | Delta(Bal vs BSDF) = %.3f%%\n",
                    gdiff_nee * 100.0, gdiff_bsdf * 100.0);
        CHECK(g_bal.mean_lum > 0.1);
        CHECK(gdiff_nee < 0.03);
        CHECK(gdiff_bsdf < 0.04);

        // =====================================================================
        // TEST 4: Real-Time SVGF Mode (Temporal + 4x A-Trous + AgX Present + Motion)
        // =====================================================================
        std::puts("\n=== [TEST 4] Real-Time SVGF Mode + Camera Motion + GPU Timing ===");
        NextGenDebug dbg{};
        dbg.mis = NextGenDebug::Mis::Balanced;
        renderer.set_debug(dbg);
        ws.pt_denoise = true;
        ws.pt_samples_per_frame = 1;
        ws.pt_max_bounces = 4;

        for (u32 f = 0; f < 12; ++f) {
            const f32 ang = 0.04f * static_cast<f32>(f);
            cam.position = {std::sin(ang) * 4.0f, 1.6f, std::cos(ang) * 4.0f};
            CHECK(renderer.render_frame(cam, ws, glass_items));
            CHECK(renderer.stats().reference_mode == false);
        }
        device->wait_idle();

        std::vector<u8> rgba;
        CHECK(device->read_back(rgba));
        CHECK(rgba.size() == 256u * 256u * 4u);
        u64 sum_rgb = 0;
        for (usize i = 0; i < rgba.size(); i += 4) {
            sum_rgb += rgba[i] + rgba[i + 1] + rgba[i + 2];
        }
        const f64 avg_u8 = static_cast<f64>(sum_rgb) / (256.0 * 256.0 * 3.0);
        std::printf("  Real-time backbuffer mean RGB = %.2f / 255 | GPU frame = %.3f ms\n",
                    avg_u8, device->last_gpu_frame_ms());
        for (const auto& t : device->last_gpu_pass_timings()) {
            std::printf("    pass %-14s : %.3f ms\n", t.name, t.ms);
        }
        CHECK(avg_u8 > 5.0 && avg_u8 < 250.0);

        // =====================================================================
        // TEST 5: NVIDIA DLSS Ray Reconstruction (Neural Denoiser) + Auto-Ref Furnace
        // =====================================================================
        std::puts("\n=== [TEST 5] DLSS Ray Reconstruction + Auto-Reference White Furnace ===");
        if (device->info().dlss_rr) {
            NextGenDebug rr_dbg{};
            rr_dbg.dlss_rr = true;
            renderer.set_debug(rr_dbg);
            ws.pt_denoise = true;
            ws.pt_samples_per_frame = 1;
            ws.pt_max_bounces = 4;

            for (u32 f = 0; f < 10; ++f) {
                const f32 ang = 0.04f * static_cast<f32>(f);
                cam.position = {std::sin(ang) * 4.0f, 1.6f, std::cos(ang) * 4.0f};
                CHECK(renderer.render_frame(cam, ws, glass_items));
                CHECK(renderer.stats().reference_mode == false);
                CHECK(renderer.stats().dlss_rr_active == true);
            }
            device->wait_idle();

            std::vector<u8> rr_rgba;
            CHECK(device->read_back(rr_rgba));
            CHECK(rr_rgba.size() == 256u * 256u * 4u);
            u64 rr_sum = 0;
            for (usize i = 0; i < rr_rgba.size(); i += 4) {
                rr_sum += rr_rgba[i] + rr_rgba[i + 1] + rr_rgba[i + 2];
            }
            const f64 rr_avg = static_cast<f64>(rr_sum) / (256.0 * 256.0 * 3.0);
            std::printf("  DLSS-RR backbuffer mean RGB = %.2f / 255 | GPU frame = %.3f ms\n",
                        rr_avg, device->last_gpu_frame_ms());
            for (const auto& t : device->last_gpu_pass_timings()) {
                std::printf("    pass %-14s : %.3f ms\n", t.name, t.ms);
            }
            CHECK(rr_avg > 5.0 && rr_avg < 250.0);

            // Verify Auto-Reference Furnace overrides pt_denoise = true + dlss_rr = true
            rr_dbg.white_furnace = true;
            renderer.set_debug(rr_dbg);
            CHECK(renderer.render_frame(cam, ws, glass_items));
            CHECK(renderer.stats().reference_mode == true);
            CHECK(renderer.stats().dlss_rr_active == false);
            std::puts("  Auto-Reference White Furnace override verified!");
        } else {
            std::puts("  [SKIP] DLSS-RR not supported on this GPU");
        }

        // =====================================================================
        // TEST 6: GPU Compute Dual-Mode BC7 (Mode 6 ColorBC7 + Mode 5 LinearBC7)
        //         Hardware Vulkan Decoder Verification & Exact Measured PSNR
        // =====================================================================
        std::puts("\n=== [TEST 6] GPU Compute Dual-Mode BC7 Hardware Decode & PSNR ===");
        {
            constexpr u32 kW = 256u, kH = 256u;
            std::vector<u8> color_px(kW * kH * 4u);
            std::vector<u8> pbr_px(kW * kH * 4u);
            for (u32 y = 0; y < kH; ++y) {
                for (u32 x = 0; x < kW; ++x) {
                    const usize o = (static_cast<usize>(y) * kW + x) * 4u;
                    const f32 u = static_cast<f32>(x) / static_cast<f32>(kW - 1u);
                    const f32 v = static_cast<f32>(y) / static_cast<f32>(kH - 1u);
                    // Smooth sRGB color gradient + subtle ripples (exercises BC7 Mode 6)
                    color_px[o + 0] = static_cast<u8>(std::clamp(u * 235.0f + 10.0f + std::sin(v * 25.0f) * 8.0f, 0.0f, 255.0f));
                    color_px[o + 1] = static_cast<u8>(std::clamp(v * 235.0f + 10.0f + std::cos(u * 21.0f) * 8.0f, 0.0f, 255.0f));
                    color_px[o + 2] = static_cast<u8>(std::clamp((1.0f - 0.5f * (u + v)) * 240.0f, 0.0f, 255.0f));
                    color_px[o + 3] = 255u;
                    // Uncorrelated PBR map: R=smooth AO, G=wave roughness, B=sharp metallic step (exercises BC7 Mode 5 rotation!)
                    pbr_px[o + 0] = static_cast<u8>(std::clamp(180.0f + 60.0f * u, 0.0f, 255.0f));
                    pbr_px[o + 1] = static_cast<u8>(std::clamp((0.5f + 0.45f * std::sin(v * 18.0f + u * 6.0f)) * 255.0f, 0.0f, 255.0f));
                    pbr_px[o + 2] = (((x >> 4u) ^ (y >> 4u)) & 1u) ? 255u : 0u;
                    pbr_px[o + 3] = 255u;
                }
            }

            auto make_tex = [&](const std::vector<u8>& px, rhi::Format fmt, rhi::TextureCompression comp) {
                rhi::TextureDesc td{};
                td.width = kW;
                td.height = kH;
                td.format = fmt;
                td.render_target = false;
                td.sampled = true;
                td.mipmaps = true;
                td.initial_data = px.data();
                td.compression = comp;
                return device->create_texture(td);
            };

            const rhi::TextureHandle ref_col = make_tex(color_px, rhi::Format::RGBA8_sRGB, rhi::TextureCompression::None);
            const rhi::TextureHandle bc7_col = make_tex(color_px, rhi::Format::RGBA8_sRGB, rhi::TextureCompression::ColorBC7);
            const rhi::TextureHandle ref_pbr = make_tex(pbr_px, rhi::Format::RGBA8_Unorm, rhi::TextureCompression::None);
            const rhi::TextureHandle bc7_pbr = make_tex(pbr_px, rhi::Format::RGBA8_Unorm, rhi::TextureCompression::LinearBC7);
            CHECK(ref_col.valid() && bc7_col.valid() && ref_pbr.valid() && bc7_pbr.valid());

            // Fullscreen-facing flat emissive quad so hardware BC7 texels pass directly to reference_accumulation()
            MeshData quad_mesh{};
            quad_mesh.vertices = {
                {{-2.0f, -2.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 1.0f}},
                {{ 2.0f, -2.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 1.0f}},
                {{ 2.0f,  2.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f}},
                {{-2.0f,  2.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f}},
            };
            quad_mesh.indices = {0, 1, 2, 0, 2, 3};
            const MeshId qm = renderer.upload(quad_mesh);
            CHECK(qm.id != 0);

            auto render_tex_rgba32f = [&](rhi::TextureHandle tex) {
                PbrMaterial pm{};
                pm.base_color_factor = {0.0f, 0.0f, 0.0f, 1.0f};
                pm.emissive_factor = {1.0f, 1.0f, 1.0f};
                pm.emissive = tex;
                const MaterialId mid = renderer.add_material(pm);
                WorldDrawItem item{};
                item.mesh = qm;
                item.material = mid;
                item.transform = math::Mat4::identity();
                Camera qcam{};
                qcam.position = {0.0f, 0.0f, 2.0f};
                qcam.target = {0.0f, 0.0f, 0.0f};
                WorldSettings qws{};
                qws.pt_denoise = false;
                qws.pt_samples_per_frame = 1;
                qws.pt_max_bounces = 0;
                qws.sun_color = {0.0f, 0.0f, 0.0f};
                qws.sky_zenith = {0.0f, 0.0f, 0.0f};
                qws.sky_horizon = {0.0f, 0.0f, 0.0f};
                qws.ground_color = {0.0f, 0.0f, 0.0f};
                NextGenDebug qdbg{};
                renderer.set_debug(qdbg);
                renderer.reset_accumulation();
                std::vector<WorldDrawItem> qitems = {item};
                CHECK(renderer.render_frame(qcam, qws, qitems));
                device->wait_idle();
                std::vector<u8> raw;
                u32 rw = 0, rh = 0;
                rhi::Format rfmt = rhi::Format::Undefined;
                CHECK(device->readback_texture(renderer.reference_accumulation(), raw, rw, rh, rfmt));
                CHECK(rfmt == rhi::Format::RGBA32_Float);
                return raw;
            };

            auto compute_psnr = [](const std::vector<u8>& a_raw, const std::vector<u8>& b_raw) {
                const auto* a = reinterpret_cast<const f32*>(a_raw.data());
                const auto* b = reinterpret_cast<const f32*>(b_raw.data());
                const usize n = a_raw.size() / (4u * sizeof(f32));
                f64 mse = 0.0;
                for (usize i = 0; i < n; ++i) {
                    for (usize c = 0; c < 3; ++c) {
                        const f64 d = static_cast<f64>(a[i * 4 + c]) - static_cast<f64>(b[i * 4 + c]);
                        mse += d * d;
                    }
                }
                mse /= static_cast<f64>(n * 3u);
                return (mse > 1e-12) ? (10.0 * std::log10(1.0 / mse)) : 99.0;
            };

            const auto ref_col_img = render_tex_rgba32f(ref_col);
            const auto bc7_col_img = render_tex_rgba32f(bc7_col);
            const auto ref_pbr_img = render_tex_rgba32f(ref_pbr);
            const auto bc7_pbr_img = render_tex_rgba32f(bc7_pbr);
            const f64 psnr_col = compute_psnr(ref_col_img, bc7_col_img);
            const f64 psnr_pbr = compute_psnr(ref_pbr_img, bc7_pbr_img);
            std::printf("  ColorBC7  (sRGB Mode 6) hardware decode PSNR = %.2f dB\n", psnr_col);
            std::printf("  LinearBC7 (PBR  Mode 5) hardware decode PSNR = %.2f dB\n", psnr_pbr);
            CHECK(psnr_col > 36.0);
            CHECK(psnr_pbr > 36.0);

            // Second upload hits Microsoft GACL .ntex disk cache + GPU bcUnshuffleCS -> must be BIT-EXACT (99 dB)!
            const rhi::TextureHandle ntex_col = make_tex(color_px, rhi::Format::RGBA8_sRGB, rhi::TextureCompression::ColorBC7);
            const rhi::TextureHandle ntex_pbr = make_tex(pbr_px, rhi::Format::RGBA8_Unorm, rhi::TextureCompression::LinearBC7);
            CHECK(ntex_col.valid() && ntex_pbr.valid());
            const f64 psnr_ntex_col = compute_psnr(bc7_col_img, render_tex_rgba32f(ntex_col));
            const f64 psnr_ntex_pbr = compute_psnr(bc7_pbr_img, render_tex_rgba32f(ntex_pbr));
            std::printf("  GACL .ntex GPU-Unshuffle bit-exactness: Color=%.2f dB | PBR=%.2f dB\n",
                        psnr_ntex_col, psnr_ntex_pbr);
            CHECK(psnr_ntex_col >= 90.0);
            CHECK(psnr_ntex_pbr >= 90.0);

            // -----------------------------------------------------------------
            // TEST 6b: mip streaming (render item 4.B). The .ntex of the colour texture exists now (its first
            // upload saved it), so the texture can drop mips and read them back. Tail = 64 px -> mip 2 of 256.
            // Bringing mip 0 back must give a bit-exact image again.
            // -----------------------------------------------------------------
            std::puts("\n=== [TEST 6b] Texture mip streaming: drop, reload, tail-only load ===");
            {
                device->set_texture_streaming(true, 64u);
                auto pump_until = [&](rhi::TextureHandle h, u32 want) {
                    for (int i = 0; i < 400; ++i) {
                        (void)device->pump_texture_streaming(64ull << 20);
                        const rhi::Device::TextureStreamInfo si = device->texture_stream_info(h);
                        if (si.resident_first_mip == want && !si.busy) return true;
                        // Frames would retire the old image; with none running, an idle GPU does it.
                        device->wait_idle();
                        std::this_thread::sleep_for(std::chrono::milliseconds(5));
                    }
                    return false;
                };
                const rhi::Device::TextureStreamInfo s0 = device->texture_stream_info(ntex_col);
                std::printf("  streamable=%d %ux%u mips=%u resident=%u tail=%u\n", s0.streamable ? 1 : 0,
                            s0.full_width, s0.full_height, s0.mip_levels, s0.resident_first_mip, s0.tail_first_mip);
                CHECK(s0.streamable && s0.mip_levels == 9u && s0.resident_first_mip == 0u && s0.tail_first_mip == 2u);

                // Drop to the tail: the image shrinks to 64x64 and still renders (blurrier).
                device->request_texture_mips(ntex_col, 99u); // clamped to the tail
                const rhi::Device::TextureMemoryStats before = device->texture_memory_stats();
                const rhi::Device::TextureStreamPump p1 = device->pump_texture_streaming(64ull << 20);
                CHECK(p1.evicted == 1u);
                const f64 psnr_tail = compute_psnr(bc7_col_img, render_tex_rgba32f(ntex_col)); // frames apply the swap
                CHECK(pump_until(ntex_col, 2u));
                const rhi::Device::TextureMemoryStats after = device->texture_memory_stats();
                std::printf("  dropped to mip 2: PSNR vs full %.2f dB | streamed resident %.1f KB -> %.1f KB\n",
                            psnr_tail, static_cast<f64>(before.streamable_resident_bytes) / 1024.0,
                            static_cast<f64>(after.streamable_resident_bytes) / 1024.0);
                CHECK(after.streamable_resident_bytes < before.streamable_resident_bytes);
                CHECK(psnr_tail > 12.0 && psnr_tail < 90.0);

                // Back to full resolution from the .ntex file: bit-exact with the original upload.
                device->request_texture_mips(ntex_col, 0u);
                CHECK(pump_until(ntex_col, 0u));
                const f64 psnr_back = compute_psnr(bc7_col_img, render_tex_rgba32f(ntex_col));
                std::printf("  reloaded mips 0-1 from .ntex: PSNR vs original %.2f dB\n", psnr_back);
                CHECK(psnr_back >= 90.0);

                // With streaming on, a cache hit is created with only its tail resident, then sharpened on request.
                const rhi::TextureHandle tail_col =
                    make_tex(color_px, rhi::Format::RGBA8_sRGB, rhi::TextureCompression::ColorBC7);
                CHECK(tail_col.valid());
                const rhi::Device::TextureStreamInfo st = device->texture_stream_info(tail_col);
                std::printf("  cache hit with streaming on: resident first mip %u (tail %u)\n",
                            st.resident_first_mip, st.tail_first_mip);
                CHECK(st.resident_first_mip == 2u);
                device->request_texture_mips(tail_col, 0u);
                CHECK(pump_until(tail_col, 0u));
                const f64 psnr_tail_load = compute_psnr(bc7_col_img, render_tex_rgba32f(tail_col));
                std::printf("  tail-only load sharpened to mip 0: PSNR vs original %.2f dB\n", psnr_tail_load);
                CHECK(psnr_tail_load >= 90.0);
                device->destroy(tail_col);
                device->set_texture_streaming(false, 256u);
            }

            device->destroy(ntex_col);
            device->destroy(ntex_pbr);
            device->destroy(ref_col);
            device->destroy(bc7_col);
            device->destroy(ref_pbr);
            device->destroy(bc7_pbr);
        }
    }

    // =========================================================================
    // TEST 7 (opt-in): .ntex cache benchmark on REAL glTF textures.
    //   NOVA_NTEX_BENCH_GLB=<path to .glb>   NOVA_NTEX_BENCH_MAX=<image count, default 12>
    //   Clears %LOCALAPPDATA%\NOVA-LuminaRT\tex_cache_v1\*.ntex first so the first pass is a true cold run.
    // =========================================================================
    if (const char* bench_glb = std::getenv("NOVA_NTEX_BENCH_GLB"); bench_glb && *bench_glb) {
        std::puts("\n=== [TEST 7] .ntex cache benchmark on real glTF textures ===");
#if defined(_WIN32)
        _putenv_s("NOVA_NTEX_VERBOSE", "1");
#endif
        if (const char* appdata = std::getenv("LOCALAPPDATA"); appdata && *appdata) {
            std::error_code ec;
            const std::filesystem::path dir = std::filesystem::path(appdata) / "NOVA-LuminaRT" / "tex_cache_v1";
            if (std::filesystem::exists(dir, ec)) {
                for (const auto& e : std::filesystem::directory_iterator(dir, ec)) {
                    if (e.path().extension() == ".ntex") std::filesystem::remove(e.path(), ec);
                }
            }
        }
        std::string err;
        auto model = load_model(bench_glb, &err, 4096);
        if (!model) {
            std::printf("  [SKIP] could not load model: %s\n", err.c_str());
        } else {
            u32 max_images = 12;
            if (const char* m = std::getenv("NOVA_NTEX_BENCH_MAX"); m && *m) max_images = static_cast<u32>(std::max(1, std::atoi(m)));
            using Clock = std::chrono::steady_clock;
            f64 cold_ms = 0.0, warm_ms = 0.0;
            u32 used = 0;
            for (const ImageData& img : model->images) {
                if (used >= max_images) break;
                if (img.width < 256u || img.height < 256u || img.width > 4096u || img.height > 4096u ||
                    (img.width & 3u) != 0u || (img.height & 3u) != 0u ||
                    img.rgba.size() < static_cast<usize>(img.width) * img.height * 4u) {
                    continue;
                }
                rhi::TextureDesc td{};
                td.width = img.width;
                td.height = img.height;
                td.format = rhi::Format::RGBA8_sRGB;
                td.render_target = false;
                td.sampled = true;
                td.mipmaps = true;
                td.initial_data = img.rgba.data();
                td.compression = rhi::TextureCompression::ColorBC7;

                const auto t0 = Clock::now();
                const rhi::TextureHandle cold = device->create_texture(td);
                device->wait_idle();
                const f64 c_ms = std::chrono::duration<f64, std::milli>(Clock::now() - t0).count();
                CHECK(cold.valid());
                device->destroy(cold);

                const auto t1 = Clock::now();
                const rhi::TextureHandle warm = device->create_texture(td);
                device->wait_idle();
                const f64 w_ms = std::chrono::duration<f64, std::milli>(Clock::now() - t1).count();
                CHECK(warm.valid());
                device->destroy(warm);

                std::printf("  image %2u: %4ux%-4u  cold(compress+save) %8.2f ms | warm(cache hit) %8.2f ms\n",
                            used, img.width, img.height, c_ms, w_ms);
                cold_ms += c_ms;
                warm_ms += w_ms;
                ++used;
            }
            std::printf("  %u images | cold total %.1f ms | warm total %.1f ms | warm/cold = %.2fx\n", used, cold_ms,
                        warm_ms, warm_ms > 0.0 ? cold_ms / warm_ms : 0.0);
        }
    }

    // =========================================================================
    // TEST 8 (opt-in): texture VRAM breakdown + projected mip-streaming savings on REAL scenes.
    //   NOVA_VRAM_BENCH_GLB=<a.glb;b.glb;...>
    //   Uploads every material image exactly like WorldRenderer::upload_texture (ColorBC7 / NormalBC5 /
    //   LinearBC7, full mip chain), then reports what an always-resident mip tail of N px would save.
    // =========================================================================
    if (const char* vb = std::getenv("NOVA_VRAM_BENCH_GLB"); vb && *vb) {
        std::puts("\n=== [TEST 8] Texture VRAM breakdown + projected mip-streaming savings ===");
        constexpr f64 kMB = 1024.0 * 1024.0;
        const rhi::Device::VramStats v0 = device->vram_stats();
        std::vector<rhi::TextureHandle> live;
        const std::string list = vb;
        usize pos = 0;
        while (pos < list.size()) {
            usize sep = list.find(';', pos);
            if (sep == std::string::npos) sep = list.size();
            const std::string path = list.substr(pos, sep - pos);
            pos = sep + 1;
            if (path.empty()) continue;
            std::string err;
            auto model = load_model(path, &err, 4096);
            if (!model) {
                std::printf("  [SKIP] %s: %s\n", path.c_str(), err.c_str());
                continue;
            }
            // Role per image from the materials that reference it: 0 = unused, 1 = sRGB, 2 = normal, 3 = linear.
            std::vector<u8> role(model->images.size(), 0u);
            const auto mark = [&](i32 idx, u8 r) {
                if (idx >= 0 && static_cast<usize>(idx) < role.size() && role[static_cast<usize>(idx)] == 0u) {
                    role[static_cast<usize>(idx)] = r;
                }
            };
            for (const MaterialData& m : model->materials) {
                mark(m.base_color_image, 1u);
                mark(m.emissive_image, 1u);
                mark(m.normal_image, 2u);
                mark(m.metallic_roughness_image, 3u);
                mark(m.occlusion_image, 3u);
            }
            u32 uploaded = 0;
            for (usize i = 0; i < model->images.size(); ++i) {
                const ImageData& img = model->images[i];
                if (role[i] == 0u || img.width == 0u || img.height == 0u ||
                    img.rgba.size() < static_cast<usize>(img.width) * img.height * 4u) {
                    continue;
                }
                rhi::TextureDesc td{};
                td.width = img.width;
                td.height = img.height;
                td.format = role[i] == 1u ? rhi::Format::RGBA8_sRGB : rhi::Format::RGBA8_Unorm;
                td.render_target = false;
                td.sampled = true;
                td.mipmaps = true;
                td.initial_data = img.rgba.data();
                td.compression = role[i] == 1u ? rhi::TextureCompression::ColorBC7
                               : role[i] == 2u ? rhi::TextureCompression::NormalBC5
                                               : rhi::TextureCompression::LinearBC7;
                const rhi::TextureHandle h = device->create_texture(td);
                if (h.valid()) {
                    live.push_back(h);
                    ++uploaded;
                }
            }
            std::printf("  %s: %u / %zu images uploaded\n", path.c_str(), uploaded, model->images.size());
        }
        device->wait_idle();
        const rhi::Device::VramStats v1 = device->vram_stats();
        const rhi::Device::TextureMemoryStats ts = device->texture_memory_stats();
        const auto pct = [&](u64 capped) {
            return ts.asset_bytes ? 100.0 * (1.0 - static_cast<f64>(capped) / static_cast<f64>(ts.asset_bytes)) : 0.0;
        };
        std::printf("  VRAM budget %.0f MB | process used %.1f MB -> %.1f MB (delta %+.1f MB, slab-granular)\n",
                    v1.budget_bytes / kMB, v0.used_bytes / kMB, v1.used_bytes / kMB,
                    (static_cast<f64>(v1.used_bytes) - static_cast<f64>(v0.used_bytes)) / kMB);
        std::printf("  all textures : %u | %.1f MB (render targets included)\n", ts.total_textures,
                    ts.total_bytes / kMB);
        std::printf("  asset textures: %u (%u larger than 1K) | %.1f MB resident today\n", ts.asset_textures,
                    ts.asset_textures_over_1k, ts.asset_bytes / kMB);
        std::printf("  projected with always-resident mip tail:\n");
        std::printf("    <= 2048 px : %8.1f MB  (saves %5.1f%%)\n", ts.asset_bytes_cap_2048 / kMB, pct(ts.asset_bytes_cap_2048));
        std::printf("    <= 1024 px : %8.1f MB  (saves %5.1f%%)\n", ts.asset_bytes_cap_1024 / kMB, pct(ts.asset_bytes_cap_1024));
        std::printf("    <=  512 px : %8.1f MB  (saves %5.1f%%)\n", ts.asset_bytes_cap_512 / kMB, pct(ts.asset_bytes_cap_512));
        std::printf("    <=  256 px : %8.1f MB  (saves %5.1f%%)\n", ts.asset_bytes_cap_256 / kMB, pct(ts.asset_bytes_cap_256));
        if (v1.budget_bytes > 0) {
            std::printf("  asset textures = %.1f%% of the VRAM budget -> %s\n",
                        100.0 * static_cast<f64>(ts.asset_bytes) / static_cast<f64>(v1.budget_bytes),
                        ts.asset_bytes * 4u > v1.budget_bytes ? "mip streaming is WORTH it"
                                                              : "mip streaming not needed for this scene yet");
        }
        CHECK(ts.asset_bytes_cap_256 <= ts.asset_bytes_cap_1024 && ts.asset_bytes_cap_1024 <= ts.asset_bytes);
        for (rhi::TextureHandle h : live) device->destroy(h);
        device->wait_idle();
    }

    const u32 val_errs = device->validation_error_count();
    std::printf("\nVulkan Validation Errors: %u\n", val_errs);
    CHECK(val_errs == 0);
    std::puts("nova_nextgen_tests: ALL PASSED!");
    return 0;
}
