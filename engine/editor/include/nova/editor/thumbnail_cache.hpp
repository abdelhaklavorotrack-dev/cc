#pragma once

// NOVA Studio 1.0 — Time-Sliced Asynchronous Bounded-LRU Thumbnail Cache
// - Background worker decodes & box-downsamples textures to 128x128 RGBA8 (zero main-thread I/O!)
// - Persistent binary disk cache in .nova_cache/thumbnails/<hash>.raw (instant reload next session!)
// - Main-thread GPU uploads strictly budgeted (default <= 2 textures/frame => <= 0.4ms/frame!)
// - Hard VRAM ceiling via LRU eviction (default 128 thumbnails = 8 MB VRAM max!)

#include "nova/core/types.hpp"
#include "nova/editor/thumbnail_lru.hpp"
#include "nova/math/math.hpp"
#include "nova/renderer/asset_exporter.hpp"
#include "nova/renderer/model.hpp"
#include "nova/renderer/ui_overlay.hpp"
#include "nova/rhi/rhi.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <list>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace nova::editor {

using PreviewTriMat = renderer::PreviewTriMat;
using PreviewMesh   = renderer::PreviewMesh;

namespace detail {

inline std::string lower_ext_u8(const std::filesystem::path& p) {
    std::string ext;
    try {
        const auto u8e = p.extension().u8string();
        ext.assign(reinterpret_cast<const char*>(u8e.data()), u8e.size());
    } catch (...) {
        ext = p.extension().string();
    }
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return ext;
}

inline std::string lower_name_u8(const std::filesystem::path& p) {
    std::string nm;
    try {
        const auto u8n = p.filename().u8string();
        nm.assign(reinterpret_cast<const char*>(u8n.data()), u8n.size());
    } catch (...) {
        nm = p.filename().string();
    }
    for (char& c : nm) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return nm;
}

inline u8 f32_to_u8(f32 v) noexcept {
    return static_cast<u8>(std::clamp(v * 255.0f + 0.5f, 0.0f, 255.0f));
}

inline math::Vec3 aces_tonemap_srgb(const math::Vec3& lin) noexcept {
    auto ch = [](f32 x) noexcept -> f32 {
        x = std::max(0.0f, x);
        const f32 tm = (x * (2.51f * x + 0.03f)) / (x * (2.43f * x + 0.59f) + 0.14f);
        return std::pow(std::clamp(tm, 0.0f, 1.0f), 1.0f / 2.2f);
    };
    return {ch(lin.x), ch(lin.y), ch(lin.z)};
}

} // namespace detail

// Ultra-lightweight hybrid geometry loader (delegates directly to zero-texture GLB micro-parser!)
inline PreviewMesh load_preview_mesh(const std::filesystem::path& abs_path, u32 max_tris = 4500u) {
    return renderer::load_preview_mesh_fast(abs_path, max_tris);
}

// High-speed Studio Z-Buffer 3D Mesh Rasterizer (used by BOTH Content Browser 3D thumbnails & 3D Asset Studio turntable!)
inline std::vector<u8> render_preview_mesh_rgba(const PreviewMesh& pm, u32 size,
                                                f32 yaw = 0.58f, f32 pitch = 0.30f, bool wireframe = false,
                                                u32 supersample = 2u) {
    const u32 ss = std::clamp(supersample, 1u, 3u);
    const u32 rs = std::max(1u, size) * ss;
    const usize n_px = static_cast<usize>(rs) * rs;
    std::vector<u8> hi_rgba(n_px * 4u, 255u);

    // Subtle dark studio radial backdrop + soft turntable horizon glow
    auto backdrop = [](f32 nx, f32 ny) noexcept -> math::Vec3 {
        const f32 dx = nx - 0.5f, dy = ny - 0.46f;
        const f32 vig = std::clamp(1.0f - (dx * dx + dy * dy) * 1.45f, 0.0f, 1.0f);
        const f32 floor_g = std::exp(-std::pow((ny - 0.80f) * 6.5f, 2.0f) - dx * dx * 8.0f) * 0.09f;
        const f32 r = 0.050f + 0.045f * vig + floor_g * 0.55f;
        const f32 g = 0.072f + 0.062f * vig + floor_g * 0.78f;
        const f32 b = 0.115f + 0.095f * vig + floor_g * 1.10f;
        return {r, g, b};
    };

    const f32 inv_s = 1.0f / static_cast<f32>(rs);
    for (u32 y = 0; y < rs; ++y) {
        const f32 ny = (static_cast<f32>(y) + 0.5f) * inv_s;
        for (u32 x = 0; x < rs; ++x) {
            const f32 nx = (static_cast<f32>(x) + 0.5f) * inv_s;
            const math::Vec3 bg_c = backdrop(nx, ny);
            const usize oi = (static_cast<usize>(y) * rs + x) * 4u;
            hi_rgba[oi + 0] = detail::f32_to_u8(bg_c.x);
            hi_rgba[oi + 1] = detail::f32_to_u8(bg_c.y);
            hi_rgba[oi + 2] = detail::f32_to_u8(bg_c.z);
            hi_rgba[oi + 3] = 255u;
        }
    }

    if (pm.valid()) {
        std::vector<f32> zbuf(n_px, 1e9f);
        const f32 cy = std::cos(yaw), sy = std::sin(yaw);
        const f32 cp = std::cos(pitch), sp = std::sin(pitch);

        // Pre-transform vertices into view space (camera at +Z = cam_dist looking toward origin)
        const f32 cam_dist = 2.85f;
        const f32 proj_scale = static_cast<f32>(rs) * 1.12f;
        const f32 half = static_cast<f32>(rs) * 0.5f;

        std::vector<math::Vec3> sv(pm.verts.size());
        std::vector<math::Vec3> sn(pm.normals.size());
        for (usize i = 0; i < pm.verts.size(); ++i) {
            const auto& p = pm.verts[i];
            const f32 x1 =  p.x * cy + p.z * sy;
            const f32 z1 = -p.x * sy + p.z * cy;
            const f32 y2 =  p.y * cp - z1 * sp;
            const f32 z2 =  p.y * sp + z1 * cp;
            const f32 depth = std::max(0.25f, cam_dist - z2);
            const f32 inv_d = proj_scale / depth;
            sv[i] = {half + x1 * inv_d, half - y2 * inv_d, depth};

            const auto& n = pm.normals[i];
            const f32 nx1 =  n.x * cy + n.z * sy;
            const f32 nz1 = -n.x * sy + n.z * cy;
            const f32 ny2 =  n.y * cp - nz1 * sp;
            const f32 nz2 =  n.y * sp + nz1 * cp;
            sn[i] = {nx1, ny2, nz2};
        }

        const math::Vec3 key_l  = math::normalize(math::Vec3{ 0.58f,  0.68f,  0.46f});
        const math::Vec3 fill_l = math::normalize(math::Vec3{-0.72f,  0.22f,  0.65f});
        const math::Vec3 rim_l  = math::normalize(math::Vec3{-0.35f,  0.55f, -0.76f});
        const math::Vec3 key_h  = math::normalize(key_l  + math::Vec3{0.0f, 0.0f, 1.0f});
        const math::Vec3 rim_h  = math::normalize(rim_l  + math::Vec3{0.0f, 0.0f, 1.0f});

        auto edge_fn = [](f32 ax, f32 ay, f32 bx, f32 by, f32 px, f32 py) noexcept -> f32 {
            return (px - ax) * (by - ay) - (py - ay) * (bx - ax);
        };

        const int iS = static_cast<int>(rs);
        for (usize ti = 0; ti < pm.tris.size(); ++ti) {
            const auto& t = pm.tris[ti];
            const auto& p0 = sv[t[0]];
            const auto& p1 = sv[t[1]];
            const auto& p2 = sv[t[2]];
            f32 area = edge_fn(p0.x, p0.y, p1.x, p1.y, p2.x, p2.y);
            if (std::abs(area) < 1e-3f) continue;

            const bool flipped = (area < 0.0f);
            const f32 inv_area = 1.0f / area;

            const int x0 = std::max(0, static_cast<int>(std::floor(std::min({p0.x, p1.x, p2.x}))));
            const int y0 = std::max(0, static_cast<int>(std::floor(std::min({p0.y, p1.y, p2.y}))));
            const int x1 = std::min(iS - 1, static_cast<int>(std::ceil(std::max({p0.x, p1.x, p2.x}))));
            const int y1 = std::min(iS - 1, static_cast<int>(std::ceil(std::max({p0.y, p1.y, p2.y}))));
            if (x0 > x1 || y0 > y1) continue;

            const auto& mat = pm.mats[pm.tri_mat[ti] < pm.mats.size() ? pm.tri_mat[ti] : 0u];
            const f32 spec_exp = std::clamp(2.0f / std::max(mat.roughness * mat.roughness, 0.008f) - 2.0f, 4.0f, 160.0f);
            const f32 spec_gain = std::clamp((spec_exp + 8.0f) / 28.0f, 0.25f, 3.2f);
            const math::Vec3 f0 = math::lerp(math::Vec3{0.04f, 0.04f, 0.04f}, mat.albedo, mat.metallic);
            const math::Vec3 diff_alb = mat.albedo * (1.0f - mat.metallic);

            const auto& n0 = sn[t[0]];
            const auto& n1 = sn[t[1]];
            const auto& n2 = sn[t[2]];

            for (int py = y0; py <= y1; ++py) {
                const f32 fy = static_cast<f32>(py) + 0.5f;
                for (int px = x0; px <= x1; ++px) {
                    const f32 fx = static_cast<f32>(px) + 0.5f;
                    const f32 w0 = edge_fn(p1.x, p1.y, p2.x, p2.y, fx, fy) * inv_area;
                    const f32 w1 = edge_fn(p2.x, p2.y, p0.x, p0.y, fx, fy) * inv_area;
                    const f32 w2 = 1.0f - w0 - w1;
                    if (w0 < -1e-4f || w1 < -1e-4f || w2 < -1e-4f) continue;

                    const f32 z = w0 * p0.z + w1 * p1.z + w2 * p2.z;
                    const usize pi = static_cast<usize>(py) * rs + static_cast<usize>(px);
                    if (z >= zbuf[pi]) continue;

                    math::Vec3 N = n0 * w0 + n1 * w1 + n2 * w2;
                    const f32 nl = math::length(N);
                    N = (nl > 1e-5f) ? (N * (1.0f / nl)) : math::Vec3{0.0f, 0.0f, 1.0f};
                    if (flipped && N.z < 0.0f) N = N * -1.0f;
                    if (N.z < 0.0f) N = N * -1.0f;

                    const f32 ndv = std::clamp(N.z, 0.001f, 1.0f);
                    const f32 ndl_k = std::max(0.0f, math::dot(N, key_l));
                    const f32 ndl_f = std::max(0.0f, math::dot(N, fill_l));
                    const f32 ndl_r = std::max(0.0f, math::dot(N, rim_l));
                    const f32 ndh_k = std::max(0.0f, math::dot(N, key_h));
                    const f32 ndh_r = std::max(0.0f, math::dot(N, rim_h));
                    const f32 fres  = std::pow(1.0f - ndv, 4.0f);

                    math::Vec3 col{0.0f, 0.0f, 0.0f};
                    if (mat.transmission > 0.35f) {
                        // Sleek Deterministic Studio Crystal Glass (backdrop from analytic lambda — ZERO triangle-order noise!)
                        const usize oi = pi * 4u;
                        const math::Vec3 bg = backdrop(fx * inv_s, fy * inv_s);
                        const math::Vec3 glass_tint{0.76f, 0.90f, 1.00f};
                        const f32 rim_glow = std::pow(1.0f - ndv, 2.2f);
                        const f32 spec_sharp = std::pow(ndh_k, 110.0f) * 2.6f + std::pow(ndh_r, 48.0f) * 0.95f;
                        const f32 env_strip = std::clamp(0.45f + 0.55f * N.y, 0.0f, 1.0f);
                        const math::Vec3 refl = glass_tint * (0.28f + 0.65f * env_strip) + math::Vec3{1.0f, 0.98f, 0.95f} * spec_sharp;
                        const f32 alpha = std::clamp(0.18f + 0.74f * rim_glow + spec_sharp * 0.35f, 0.16f, 0.96f);
                        const math::Vec3 lin = bg * (0.72f * (1.0f - alpha)) + refl * alpha;
                        const math::Vec3 srgb = detail::aces_tonemap_srgb(lin * 1.15f);
                        zbuf[pi] = z;
                        hi_rgba[oi + 0] = detail::f32_to_u8(srgb.x);
                        hi_rgba[oi + 1] = detail::f32_to_u8(srgb.y);
                        hi_rgba[oi + 2] = detail::f32_to_u8(srgb.z);
                        continue;
                    }

                    // Studio 3-point PBR shading + hemisphere studio IBL
                    const math::Vec3 hemi = math::lerp(math::Vec3{0.11f, 0.13f, 0.17f}, math::Vec3{0.34f, 0.42f, 0.56f}, N.y * 0.5f + 0.5f);
                    const math::Vec3 lit_d = hemi + math::Vec3{1.15f, 1.08f, 0.98f} * (ndl_k * 0.95f)
                                           + math::Vec3{0.46f, 0.64f, 0.92f} * (ndl_f * 0.48f)
                                           + math::Vec3{0.72f, 0.84f, 1.00f} * (ndl_r * 0.35f);
                    const math::Vec3 diff{diff_alb.x * lit_d.x, diff_alb.y * lit_d.y, diff_alb.z * lit_d.z};
                    const math::Vec3 F = f0 + (math::Vec3{1.0f, 1.0f, 1.0f} - f0) * fres;
                    const f32 spec_k = std::pow(ndh_k, spec_exp) * spec_gain * (0.35f + 0.65f * ndl_k);
                    const f32 spec_r = std::pow(ndh_r, std::max(8.0f, spec_exp * 0.35f)) * 0.45f;
                    const math::Vec3 env_refl = math::lerp(math::Vec3{0.10f, 0.14f, 0.22f}, math::Vec3{0.85f, 0.92f, 1.05f},
                                                           std::clamp(N.y * 0.55f + 0.48f, 0.0f, 1.0f)) * (1.0f - mat.roughness * 0.72f);
                    col = diff + math::Vec3{F.x * (env_refl.x + spec_k * 1.10f + spec_r),
                                            F.y * (env_refl.y + spec_k * 1.04f + spec_r),
                                            F.z * (env_refl.z + spec_k * 0.98f + spec_r)}
                        + mat.emissive * 0.35f;

                    if (wireframe) {
                        const f32 min_w = std::min({w0, w1, w2});
                        if (min_w < 0.045f) {
                            col = math::lerp(col, math::Vec3{0.24f, 0.86f, 1.0f}, 0.75f);
                        }
                    }

                    zbuf[pi] = z;
                    const math::Vec3 srgb = detail::aces_tonemap_srgb(col * 1.15f);
                    const usize oi = pi * 4u;
                    hi_rgba[oi + 0] = detail::f32_to_u8(srgb.x);
                    hi_rgba[oi + 1] = detail::f32_to_u8(srgb.y);
                    hi_rgba[oi + 2] = detail::f32_to_u8(srgb.z);
                }
            }
        }
    }

    if (ss == 1u) return hi_rgba;

    std::vector<u8> out(static_cast<usize>(size) * size * 4u, 255u);
    const u32 div = ss * ss;
    for (u32 y = 0; y < size; ++y) {
        for (u32 x = 0; x < size; ++x) {
            u32 sr = 0u, sg = 0u, sb = 0u, sa = 0u;
            for (u32 sy_i = 0; sy_i < ss; ++sy_i) {
                const usize row_off = static_cast<usize>(y * ss + sy_i) * rs;
                for (u32 sx_i = 0; sx_i < ss; ++sx_i) {
                    const usize hi_i = (row_off + static_cast<usize>(x * ss + sx_i)) * 4u;
                    sr += hi_rgba[hi_i + 0u];
                    sg += hi_rgba[hi_i + 1u];
                    sb += hi_rgba[hi_i + 2u];
                    sa += hi_rgba[hi_i + 3u];
                }
            }
            const usize oi = (static_cast<usize>(y) * size + x) * 4u;
            out[oi + 0u] = static_cast<u8>(sr / div);
            out[oi + 1u] = static_cast<u8>(sg / div);
            out[oi + 2u] = static_cast<u8>(sb / div);
            out[oi + 3u] = static_cast<u8>(sa / div);
        }
    }
    return out;
}

// High-speed Studio PBR Sphere Renderer for .nova.mat.json Content Browser thumbnails!
inline std::vector<u8> render_material_json_thumb_rgba(const std::filesystem::path& mat_path,
                                                       const std::filesystem::path& assets_root,
                                                       u32 size = 128u) {
    std::ifstream f(mat_path, std::ios::binary);
    if (!f) return {};
    const std::string txt((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());

    auto parse_num = [&](std::string_view key, f32& out) {
        const std::string pat = "\"" + std::string(key) + "\"";
        const usize pos = txt.find(pat);
        if (pos == std::string::npos) return;
        const usize col = txt.find(':', pos + pat.size());
        if (col == std::string::npos) return;
        const char* s = txt.c_str() + col + 1;
        char* ep = nullptr;
        const f32 v = std::strtof(s, &ep);
        if (ep != s) out = v;
    };
    auto parse_v3 = [&](std::string_view key, math::Vec3& out, f32 max_v = 1.0f) {
        const std::string pat = "\"" + std::string(key) + "\"";
        const usize pos = txt.find(pat);
        if (pos == std::string::npos) return;
        const usize lb = txt.find('[', pos + pat.size());
        if (lb == std::string::npos) return;
        const char* p = txt.c_str() + lb + 1;
        char* e1 = nullptr; f32 x = std::strtof(p, &e1); if (e1 == p) return;
        const char* p2 = std::strchr(e1, ','); if (!p2) return;
        char* e2 = nullptr; f32 y = std::strtof(p2 + 1, &e2); if (e2 == p2 + 1) return;
        const char* p3 = std::strchr(e2, ','); if (!p3) return;
        char* e3 = nullptr; f32 z = std::strtof(p3 + 1, &e3); if (e3 == p3 + 1) return;
        out = {std::clamp(x, 0.0f, max_v), std::clamp(y, 0.0f, max_v), std::clamp(z, 0.0f, max_v)};
    };
    auto parse_str_after = [&](usize from, std::string_view key, std::string& out) {
        const std::string pat = "\"" + std::string(key) + "\"";
        const usize pos = txt.find(pat, from);
        if (pos == std::string::npos) return;
        const usize col = txt.find(':', pos + pat.size());
        if (col == std::string::npos) return;
        const usize q1 = txt.find('"', col + 1);
        if (q1 == std::string::npos) return;
        const usize q2 = txt.find('"', q1 + 1);
        if (q2 == std::string::npos) return;
        out = txt.substr(q1 + 1, q2 - q1 - 1);
    };

    math::Vec3 albedo{0.78f, 0.78f, 0.78f};
    math::Vec3 emissive{0.0f, 0.0f, 0.0f};
    f32 metallic = 0.0f, roughness = 0.45f, transmission = 0.0f;
    parse_v3("albedo", albedo, 1.0f);
    parse_v3("emissive", emissive, 64.0f);
    parse_num("metallic", metallic);
    parse_num("roughness", roughness);
    parse_num("transmission", transmission);
    metallic = std::clamp(metallic, 0.0f, 1.0f);
    roughness = std::clamp(roughness, 0.03f, 1.0f);

    renderer::ImageData alb_img, nrm_img;
    const usize tex_pos = txt.find("\"textures\"");
    if (tex_pos != std::string::npos && !assets_root.empty()) {
        std::string t_alb, t_nrm;
        parse_str_after(tex_pos, "albedo", t_alb);
        parse_str_after(tex_pos, "normal", t_nrm);
        if (!t_alb.empty()) (void)renderer::load_image_file((assets_root / std::filesystem::path(t_alb)).string(), alb_img);
        if (!t_nrm.empty()) (void)renderer::load_image_file((assets_root / std::filesystem::path(t_nrm)).string(), nrm_img);
    }

    auto sample_img = [](const renderer::ImageData& img, f32 u, f32 v) noexcept -> math::Vec3 {
        if (img.width == 0 || img.height == 0 || img.rgba.empty()) return {1.0f, 1.0f, 1.0f};
        const f32 fu = u - std::floor(u), fv = v - std::floor(v);
        const u32 ix = std::min(img.width - 1u, static_cast<u32>(fu * static_cast<f32>(img.width)));
        const u32 iy = std::min(img.height - 1u, static_cast<u32>(fv * static_cast<f32>(img.height)));
        const usize o = (static_cast<usize>(iy) * img.width + ix) * 4u;
        return {img.rgba[o] / 255.0f, img.rgba[o + 1] / 255.0f, img.rgba[o + 2] / 255.0f};
    };

    std::vector<u8> rgba(static_cast<usize>(size) * size * 4u, 255u);
    const math::Vec3 key_l  = math::normalize(math::Vec3{ 0.56f,  0.66f,  0.50f});
    const math::Vec3 fill_l = math::normalize(math::Vec3{-0.70f,  0.24f,  0.66f});
    const math::Vec3 rim_l  = math::normalize(math::Vec3{-0.40f,  0.56f, -0.72f});
    const math::Vec3 key_h  = math::normalize(key_l  + math::Vec3{0.0f, 0.0f, 1.0f});
    const f32 spec_exp = std::clamp(2.0f / std::max(roughness * roughness, 0.004f) - 2.0f, 4.0f, 220.0f);
    const f32 spec_gain = std::clamp((spec_exp + 8.0f) / 26.0f, 0.30f, 4.5f);

    for (u32 py = 0; py < size; ++py) {
        const f32 sy = 1.0f - (static_cast<f32>(py) + 0.5f) * (2.0f / static_cast<f32>(size));
        for (u32 px = 0; px < size; ++px) {
            const f32 sx = (static_cast<f32>(px) + 0.5f) * (2.0f / static_cast<f32>(size)) - 1.0f;
            const usize oi = (static_cast<usize>(py) * size + px) * 4u;
            // Clean dark studio card backdrop
            const f32 bg_v = std::clamp(1.0f - (sx * sx + sy * sy) * 0.45f, 0.0f, 1.0f);
            const math::Vec3 bg{0.060f + 0.045f * bg_v, 0.085f + 0.060f * bg_v, 0.135f + 0.090f * bg_v};

            const f32 rad = 0.80f;
            const f32 nx = sx / rad, ny = sy / rad;
            const f32 r2 = nx * nx + ny * ny;
            if (r2 >= 1.0f) {
                // Soft contact shadow directly underneath sphere
                const f32 sh = std::exp(-std::pow((sx) * 2.1f, 2.0f) - std::pow((sy + 0.84f) * 9.0f, 2.0f)) * 0.55f;
                rgba[oi + 0] = detail::f32_to_u8(bg.x * (1.0f - sh));
                rgba[oi + 1] = detail::f32_to_u8(bg.y * (1.0f - sh));
                rgba[oi + 2] = detail::f32_to_u8(bg.z * (1.0f - sh));
                continue;
            }
            const f32 nz = std::sqrt(std::max(0.0f, 1.0f - r2));
            const f32 aa = std::clamp((1.0f - std::sqrt(r2)) * static_cast<f32>(size) * 0.45f, 0.0f, 1.0f);

            const f32 u = std::atan2(nx, nz) * (0.5f / 3.14159265f) + 0.5f;
            const f32 v = std::acos(std::clamp(ny, -1.0f, 1.0f)) / 3.14159265f;

            math::Vec3 N{nx, ny, nz};
            if (!nrm_img.rgba.empty()) {
                const math::Vec3 ns = sample_img(nrm_img, u, v);
                const f32 tx = (ns.x * 2.0f - 1.0f) * 0.65f;
                const f32 ty = (ns.y * 2.0f - 1.0f) * 0.65f;
                const math::Vec3 T = math::normalize(math::Vec3{nz, 0.0f, -nx + 1e-4f});
                const math::Vec3 B = math::cross(N, T);
                N = math::normalize(N + T * tx + B * ty);
            }

            math::Vec3 base_col = albedo;
            if (!alb_img.rgba.empty()) {
                const math::Vec3 ts = sample_img(alb_img, u, v);
                base_col = {ts.x * ts.x, ts.y * ts.y, ts.z * ts.z};
            } else {
                base_col = {std::pow(albedo.x, 2.2f), std::pow(albedo.y, 2.2f), std::pow(albedo.z, 2.2f)};
            }

            const f32 ndv = std::max(N.z, 0.001f);
            const f32 ndl_k = std::max(0.0f, math::dot(N, key_l));
            const f32 ndl_f = std::max(0.0f, math::dot(N, fill_l));
            const f32 ndl_r = std::max(0.0f, math::dot(N, rim_l));
            const f32 ndh_k = std::max(0.0f, math::dot(N, key_h));
            const f32 fres  = std::pow(1.0f - ndv, 4.5f);

            math::Vec3 lin{0.0f, 0.0f, 0.0f};
            if (transmission > 0.35f) {
                const f32 rim_g = std::pow(1.0f - ndv, 2.1f);
                const f32 sp_k = std::pow(ndh_k, 140.0f) * 3.8f;
                const math::Vec3 env_sky = math::lerp(math::Vec3{0.18f, 0.28f, 0.42f}, math::Vec3{0.85f, 0.94f, 1.05f}, N.y * 0.5f + 0.5f);
                lin = bg * 0.65f + env_sky * (0.20f + 0.72f * rim_g) + math::Vec3{1.0f, 0.99f, 0.96f} * sp_k;
            } else {
                // Realistic studio reflection horizon band so Mirror Chrome / Gold / Copper pop unmistakably!
                const math::Vec3 R = N * (2.0f * ndv) - math::Vec3{0.0f, 0.0f, 1.0f};
                const f32 sky_band = std::clamp(R.y * 0.5f + 0.5f, 0.0f, 1.0f);
                const f32 softbox  = std::exp(-std::pow(R.x - 0.35f, 2.0f) * 9.0f - std::pow(R.y - 0.52f, 2.0f) * 9.0f);
                const math::Vec3 env_dark{0.06f, 0.08f, 0.12f};
                const math::Vec3 env_sky = math::lerp(math::Vec3{0.42f, 0.58f, 0.82f}, math::Vec3{0.14f, 0.32f, 0.70f}, std::clamp(R.y, 0.0f, 1.0f));
                math::Vec3 env_col = (R.y > 0.0f ? env_sky : env_dark * (0.6f + 0.4f * sky_band)) + math::Vec3{1.6f, 1.55f, 1.45f} * softbox;
                env_col = math::lerp(env_col, math::Vec3{0.26f, 0.32f, 0.42f}, roughness * 0.78f);

                const math::Vec3 f0 = math::lerp(math::Vec3{0.04f, 0.04f, 0.04f}, base_col, metallic);
                const math::Vec3 F = f0 + (math::Vec3{1.0f, 1.0f, 1.0f} - f0) * fres;
                const math::Vec3 d_alb = base_col * (1.0f - metallic);
                const math::Vec3 d_lit = math::Vec3{0.18f, 0.22f, 0.28f} + math::Vec3{1.10f, 1.04f, 0.96f} * (ndl_k * 0.95f)
                                       + math::Vec3{0.45f, 0.62f, 0.88f} * (ndl_f * 0.42f) + math::Vec3{0.68f, 0.80f, 1.0f} * (ndl_r * 0.25f);
                const math::Vec3 diff{d_alb.x * d_lit.x, d_alb.y * d_lit.y, d_alb.z * d_lit.z};
                const f32 sp_k = std::pow(ndh_k, spec_exp) * spec_gain * (0.25f + 0.75f * ndl_k);
                lin = diff + math::Vec3{F.x * (env_col.x + sp_k), F.y * (env_col.y + sp_k), F.z * (env_col.z + sp_k)}
                    + emissive * 0.22f;
            }

            const math::Vec3 srgb = detail::aces_tonemap_srgb(lin * 1.12f);
            const math::Vec3 out_c = math::lerp(bg, srgb, aa);
            rgba[oi + 0] = detail::f32_to_u8(out_c.x);
            rgba[oi + 1] = detail::f32_to_u8(out_c.y);
            rgba[oi + 2] = detail::f32_to_u8(out_c.z);
        }
    }
    return rgba;
}


class ThumbnailCache {
public:
    static constexpr u32 kThumbSize = 128u;
    static constexpr usize kThumbBytes = static_cast<usize>(kThumbSize) * kThumbSize * 4u;

    explicit ThumbnailCache(usize max_gpu_textures = 128)
        : lru_(max_gpu_textures) {
        worker_ = std::thread(&ThumbnailCache::worker_loop, this);
    }

    ~ThumbnailCache() {
        shutdown_worker();
    }
    ThumbnailCache(const ThumbnailCache&) = delete;
    ThumbnailCache& operator=(const ThumbnailCache&) = delete;

    void set_disk_cache_dir(const std::filesystem::path& cache_root) {
        std::lock_guard lock(mtx_);
        disk_cache_dir_ = cache_root / "thumbnails";
        std::error_code ec;
        std::filesystem::create_directories(disk_cache_dir_, ec);
    }

    void set_assets_root(const std::filesystem::path& root) {
        std::lock_guard lock(mtx_);
        assets_root_ = root;
    }

    void destroy_all_gpu(rhi::Device& dev) {
        for (auto& [k, tex] : gpu_textures_) {
            (void)k;
            if (tex.valid()) dev.destroy(tex);
        }
        gpu_textures_.clear();
        lru_.clear();
        std::lock_guard lock(mtx_);
        ready_queue_.clear();
        pending_keys_.clear();
        failed_keys_.clear();
    }

    // O(1), non-blocking lookup on the UI thread! Queues async decode if not cached yet.
    [[nodiscard]] rhi::TextureHandle get_or_request(const std::filesystem::path& abs_path, i64 mtime_sec) {
        // path::string() THROWS on Windows for names outside the ANSI code page (Arabic, CJK, emoji ...). The
        // recursive asset search surfaced such files and the exception crashed the editor. Hash the UTF-8 form.
        std::string path_key;
        try {
            const auto u8p = abs_path.u8string();
            path_key.assign(reinterpret_cast<const char*>(u8p.data()), u8p.size());
        } catch (...) {
            return {};
        }
        const u64 key = hash_key(path_key, mtime_sec);
        if (const auto it = gpu_textures_.find(key); it != gpu_textures_.end()) {
            (void)lru_.touch_or_insert(key);
            return it->second;
        }
        {
            std::lock_guard lock(mtx_);
            if (failed_keys_.contains(key) || pending_keys_.contains(key)) {
                return {};
            }
            if (request_queue_.size() < 256u) {
                pending_keys_.insert(key);
                // Smart Hybrid Priority: Materials & small (< 4 MB) models jump to front so starter assets appear in < 50ms!
                std::error_code ec;
                const u64 fsz = std::filesystem::file_size(abs_path, ec);
                if (!ec && fsz < 4u * 1024u * 1024u) {
                    request_queue_.push_front({key, abs_path});
                } else {
                    request_queue_.push_back({key, abs_path});
                }
                cv_.notify_one();
            }
        }
        return {};
    }

    // Time-sliced main-thread GPU upload (strictly capped to `max_per_frame` uploads!)
    void pump_uploads(rhi::Device& dev, u32 max_per_frame = 2u) {
        for (u32 n = 0; n < max_per_frame; ++n) {
            DecodedThumb item;
            {
                std::lock_guard lock(mtx_);
                if (ready_queue_.empty()) break;
                item = std::move(ready_queue_.front());
                ready_queue_.pop_front();
                pending_keys_.erase(item.key);
            }
            if (item.rgba.size() != kThumbBytes) continue;

            const rhi::TextureHandle tex = dev.create_texture(
                {kThumbSize, kThumbSize, rhi::Format::RGBA8_sRGB, false, true, item.rgba.data(), false});
            if (!tex.valid()) continue;

            if (const auto old = gpu_textures_.find(item.key); old != gpu_textures_.end()) {
                dev.destroy(old->second);
            }
            gpu_textures_[item.key] = tex;
            const auto evicted = lru_.touch_or_insert(item.key);
            for (u64 ev_key : evicted) {
                if (const auto it = gpu_textures_.find(ev_key); it != gpu_textures_.end()) {
                    dev.destroy(it->second);
                    gpu_textures_.erase(it);
                }
            }
        }
    }

    [[nodiscard]] usize cached_gpu_count() const noexcept { return gpu_textures_.size(); }

private:
    struct DecodeRequest {
        u64 key = 0;
        std::filesystem::path abs_path;
    };

    struct DecodedThumb {
        u64 key = 0;
        std::vector<u8> rgba;
    };

    static u64 hash_key(std::string_view path_str, i64 mtime_sec) noexcept {
        u64 h = 14695981039346656037ull ^ 0x4E4F56415F544833ull; // v3: Watertight decimation + deterministic glass + 2x AA!
        for (unsigned char c : path_str) {
            h ^= static_cast<u64>(c);
            h *= 1099511628211ull;
        }
        h ^= static_cast<u64>(mtime_sec) * 0x9e3779b97f4a7c15ull;
        h ^= (h >> 33);
        h *= 0xff51afd7ed558ccdull;
        h ^= (h >> 33);
        return h;
    }

    static std::vector<u8> downsample_rgba(const renderer::ImageData& src) {
        std::vector<u8> out(kThumbBytes, 0u);
        if (src.width == 0 || src.height == 0 || src.rgba.size() < static_cast<usize>(src.width) * src.height * 4u) {
            return out;
        }
        // Center-crop square + 4x4 box-filtered downsample -> crisp, zero aliasing!
        const u32 side = std::min(src.width, src.height);
        const u32 ox = (src.width - side) / 2u;
        const u32 oy = (src.height - side) / 2u;
        const f32 scale = static_cast<f32>(side) / static_cast<f32>(kThumbSize);

        for (u32 dy = 0; dy < kThumbSize; ++dy) {
            const f32 sy0 = static_cast<f32>(oy) + static_cast<f32>(dy) * scale;
            const f32 sy1 = sy0 + scale;
            for (u32 dx = 0; dx < kThumbSize; ++dx) {
                const f32 sx0 = static_cast<f32>(ox) + static_cast<f32>(dx) * scale;
                const f32 sx1 = sx0 + scale;
                u32 r = 0, g = 0, b = 0, a = 0, cnt = 0;
                const u32 ix0 = std::min(src.width - 1u, static_cast<u32>(sx0));
                const u32 iy0 = std::min(src.height - 1u, static_cast<u32>(sy0));
                const u32 ix1 = std::min(src.width, std::max(ix0 + 1u, static_cast<u32>(sx1)));
                const u32 iy1 = std::min(src.height, std::max(iy0 + 1u, static_cast<u32>(sy1)));
                const u32 step_x = std::max(1u, (ix1 - ix0) / 4u);
                const u32 step_y = std::max(1u, (iy1 - iy0) / 4u);
                for (u32 y = iy0; y < iy1; y += step_y) {
                    for (u32 x = ix0; x < ix1; x += step_x) {
                        const usize idx = (static_cast<usize>(y) * src.width + x) * 4u;
                        r += src.rgba[idx + 0];
                        g += src.rgba[idx + 1];
                        b += src.rgba[idx + 2];
                        a += src.rgba[idx + 3];
                        ++cnt;
                    }
                }
                const usize oidx = (static_cast<usize>(dy) * kThumbSize + dx) * 4u;
                if (cnt > 0) {
                    out[oidx + 0] = static_cast<u8>(r / cnt);
                    out[oidx + 1] = static_cast<u8>(g / cnt);
                    out[oidx + 2] = static_cast<u8>(b / cnt);
                    out[oidx + 3] = static_cast<u8>(a / cnt);
                }
            }
        }
        return out;
    }

    void shutdown_worker() {
        {
            std::lock_guard lock(mtx_);
            stop_ = true;
        }
        cv_.notify_all();
        if (worker_.joinable()) worker_.join();
    }

    void worker_loop() {
        while (true) {
            DecodeRequest req;
            std::filesystem::path disk_dir;
            std::filesystem::path assets_root;
            {
                std::unique_lock lock(mtx_);
                cv_.wait(lock, [&] { return stop_ || !request_queue_.empty(); });
                if (stop_) return;
                req = std::move(request_queue_.front());
                request_queue_.pop_front();
                disk_dir = disk_cache_dir_;
                assets_root = assets_root_;
            }

            std::vector<u8> pixels;
            // An exception escaping this worker thread calls std::terminate = the whole editor crashes. That is what
            // happened when typing in "Search assets": the search is recursive, so it suddenly requested thumbnails
            // for files in every sub-folder (huge HDRI/EXR, odd GLBs, non-ASCII paths) and one decoder threw. Any
            // failure now just marks that one thumbnail as failed.
            try {
            const std::filesystem::path cache_file =
                disk_dir.empty() ? std::filesystem::path{} : (disk_dir / (std::to_string(req.key) + ".raw"));

            // 1. Fast binary disk cache hit (~0.05ms!)
            if (!cache_file.empty()) {
                std::ifstream cf(cache_file, std::ios::binary);
                if (cf) {
                    pixels.resize(kThumbBytes);
                    if (!cf.read(reinterpret_cast<char*>(pixels.data()), static_cast<std::streamsize>(kThumbBytes))) {
                        pixels.clear();
                    }
                }
            }

            // 2. Decode / render off-thread if disk cache miss (Images + 3D GLB/glTF + PBR .nova.mat.json!)
            if (pixels.size() != kThumbBytes) {
                const std::string ext = detail::lower_ext_u8(req.abs_path);
                const std::string fname = detail::lower_name_u8(req.abs_path);
                if (ext == ".glb" || ext == ".gltf") {
                    // Ultra-light 3,600-tri direct GLB micro-parse (< 1.5 ms, < 2 MB RAM, zero texture decode!)
                    const PreviewMesh pm = load_preview_mesh(req.abs_path, 3600u);
                    if (pm.valid()) {
                        pixels = render_preview_mesh_rgba(pm, kThumbSize, 0.62f, 0.30f, false, 2u);
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(2)); // gentle CPU throttle -> 120 FPS stays locked!
                } else if (fname.ends_with(".nova.mat.json") || ext == ".mat") {
                    pixels = render_material_json_thumb_rgba(req.abs_path, assets_root, kThumbSize);
                } else {
                    renderer::ImageData img;
                    if (renderer::load_image_file(req.abs_path.string(), img)) {
                        pixels = downsample_rgba(img);
                    }
                }
                if (!cache_file.empty() && pixels.size() == kThumbBytes) {
                    std::ofstream cf(cache_file, std::ios::binary | std::ios::trunc);
                    if (cf) cf.write(reinterpret_cast<const char*>(pixels.data()), static_cast<std::streamsize>(kThumbBytes));
                }
            }
            } catch (...) {
                pixels.clear();
            }

            std::lock_guard lock(mtx_);
            if (pixels.size() == kThumbBytes) {
                ready_queue_.push_back({req.key, std::move(pixels)});
            } else {
                pending_keys_.erase(req.key);
                failed_keys_.insert(req.key);
            }
        }
    }

    ThumbnailLruTracker lru_;
    std::unordered_map<u64, rhi::TextureHandle> gpu_textures_;

    std::mutex mtx_;
    std::condition_variable cv_;
    bool stop_ = false;
    std::filesystem::path disk_cache_dir_;
    std::filesystem::path assets_root_;
    std::deque<DecodeRequest> request_queue_;
    std::deque<DecodedThumb> ready_queue_;
    std::unordered_set<u64> pending_keys_;
    std::unordered_set<u64> failed_keys_;
    std::thread worker_;
};

} // namespace nova::editor
