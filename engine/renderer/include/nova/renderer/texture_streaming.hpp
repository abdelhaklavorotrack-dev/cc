#pragma once

// Texture mip streaming math (render item 4.B), kept free of GPU state so it can be unit tested.
//
// Which mip does an object need? A texture of `size` texels laid over the mesh at `uv_per_meter` UV units per metre
// has size * uv_per_meter texels per metre. One screen pixel at distance d covers 2 d tan(fov_y / 2) / screen_h
// metres. Their product is the texels per pixel at mip 0, and every mip halves it: the sharpest mip worth having
// is floor(log2(texels per pixel)). The streamer keeps the minimum over everything that uses the texture.

#include "nova/core/types.hpp"
#include "nova/renderer/mesh.hpp"

#include <algorithm>
#include <cmath>
#include <span>

namespace nova::renderer::texstream {

// Average UV units per object-space metre: sqrt(total UV area / total surface area). 0 when the mesh has no
// usable UVs (all zero, degenerate triangles).
[[nodiscard]] inline f32 mesh_uv_density(std::span<const Vertex> vertices, std::span<const u32> indices) noexcept {
    f64 uv_area = 0.0;
    f64 area = 0.0;
    const usize n = indices.size() - indices.size() % 3u;
    for (usize i = 0; i < n; i += 3u) {
        const u32 a = indices[i], b = indices[i + 1u], c = indices[i + 2u];
        if (a >= vertices.size() || b >= vertices.size() || c >= vertices.size()) continue;
        const math::Vec3 e1 = vertices[b].position - vertices[a].position;
        const math::Vec3 e2 = vertices[c].position - vertices[a].position;
        const math::Vec3 cr = math::cross(e1, e2);
        area += 0.5 * std::sqrt(static_cast<f64>(cr.x) * cr.x + static_cast<f64>(cr.y) * cr.y +
                                static_cast<f64>(cr.z) * cr.z);
        const f64 u1 = vertices[b].uv.x - vertices[a].uv.x, v1 = vertices[b].uv.y - vertices[a].uv.y;
        const f64 u2 = vertices[c].uv.x - vertices[a].uv.x, v2 = vertices[c].uv.y - vertices[a].uv.y;
        uv_area += 0.5 * std::abs(u1 * v2 - u2 * v1);
    }
    if (!(area > 1e-12) || !(uv_area > 1e-12)) return 0.0f;
    return static_cast<f32>(std::sqrt(uv_area / area));
}

// Sharpest full-chain mip needed for a texture whose largest side is `size` texels, seen at `distance` metres on a
// mesh with `uv_per_meter` (world space, tiling included). `bias` > 0 makes it blurrier. Result >= 0.
[[nodiscard]] inline u32 needed_mip(f32 size, f32 uv_per_meter, f32 distance, f32 fov_y, f32 screen_h,
                                    f32 bias = 0.0f) noexcept {
    if (!(size > 0.0f) || !(uv_per_meter > 0.0f) || !(screen_h > 0.0f)) return 0u;
    const f32 metres_per_px = 2.0f * std::max(distance, 1e-3f) * std::tan(std::clamp(fov_y, 0.01f, 3.0f) * 0.5f) /
                              screen_h;
    const f32 texels_per_px = size * uv_per_meter * metres_per_px;
    if (!(texels_per_px > 1.0f)) return 0u;
    const f32 m = std::floor(std::log2(texels_per_px) + bias);
    return m > 0.0f ? static_cast<u32>(std::min(m, 31.0f)) : 0u;
}

// Bytes of a 4x4 block-compressed chain holding mips [first, mips) of a w x h image.
[[nodiscard]] inline u64 bc_chain_bytes(u32 w, u32 h, u32 first, u32 mips, u32 block_bytes) noexcept {
    u64 total = 0;
    for (u32 m = first; m < mips; ++m) {
        const u64 mw = std::max(1u, w >> m), mh = std::max(1u, h >> m);
        total += ((mw + 3u) / 4u) * ((mh + 3u) / 4u) * block_bytes;
    }
    return total;
}

} // namespace nova::renderer::texstream
