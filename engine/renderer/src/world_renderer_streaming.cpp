// Texture mip streaming, renderer side (render item 4.B).
//
// Every frame, before begin_frame: work out from the draw list which mip each streamable material texture needs
// (distance + the mesh's UV density, see texture_streaming.hpp), fit the total into the texture pool with a global
// bias, and hand the result to the RHI, which loads sharper mips from the .ntex cache on a worker thread and drops
// mips that are no longer needed. Textures nothing has drawn for a while fall back to their small mip tail, which
// is what actually frees VRAM when the camera leaves an area.

#include "world_renderer_internal.hpp"

#include "nova/renderer/texture_streaming.hpp"

namespace nova::renderer {

namespace {

constexpr u32 kMaxGlobalBias = 6u;
constexpr u32 kDropAfterFrames = 60u; // a texture must want fewer mips this long before they are dropped
constexpr u64 kMinPoolBytes = 256ull << 20;

[[nodiscard]] f32 max_axis_scale(const math::Mat4& m) noexcept {
    const auto len = [&](int c) {
        const f32 x = m.m[c][0], y = m.m[c][1], z = m.m[c][2]; // m[column][row]
        return std::sqrt(x * x + y * y + z * z);
    };
    return std::max({len(0), len(1), len(2), 1e-6f});
}

} // namespace

WorldRenderer::GeometryReport WorldRenderer::geometry_report() const {
    GeometryReport r{};
    const auto bb = [&](rhi::BufferHandle h) { return h.valid() ? device_.buffer_bytes(h) : 0u; };
    const auto ab = [&](rhi::BlasHandle h) { return h.valid() ? device_.blas_bytes(h) : 0u; };
    for (const GpuMesh& m : meshes_) {
        if (!m.vertices.valid() && m.dynamic.empty()) continue;
        ++r.meshes;
        r.mesh_buffers += bb(m.vertices) + bb(m.indices);
        for (const auto& l : m.lods) r.mesh_buffers += bb(l.vertices) + bb(l.indices);
        for (rhi::BufferHandle d : m.dynamic) r.mesh_buffers += bb(d);
        r.mesh_blas += ab(m.blas);
        for (rhi::BlasHandle d : m.dyn_blas) r.mesh_blas += ab(d);
    }
    for (const GpuVGeo& v : vgeos_) {
        if (!v.vertices.valid()) continue;
        ++r.vgeos;
        r.vgeo_mega += bb(v.vertices) + bb(v.indices);
        r.vgeo_compact += bb(v.gpu_clusters) + bb(v.gpu_compact_verts) + bb(v.gpu_compact_tris);
        r.vgeo_clusters += v.clusters.size();
        for (const auto& s : v.slices) {
            r.vgeo_rt_indices += bb(s.rt_indices);
            r.vgeo_blas += ab(s.blas);
            r.vgeo_leaf_tris += s.rt_index_count / 3u;
        }
    }
    return r;
}

void WorldRenderer::set_texture_streaming(const TextureStreamingSettings& s) {
    stream_settings_ = s;
    stream_settings_.tail_px = std::clamp(s.tail_px, 32u, 2048u);
    device_.set_texture_streaming(s.enabled, stream_settings_.tail_px);
}

void WorldRenderer::update_texture_streaming(const Camera& camera, f32 screen_h, std::span<const WorldDrawItem> items) {
    ++stream_frame_;
    TextureStreamingStats& st = stream_stats_;
    const TextureStreamingSettings& cfg = stream_settings_;
    const u64 upload_cap = static_cast<u64>(std::max(1u, cfg.upload_mb_per_frame)) << 20;

    if (!cfg.enabled) {
        // Turned off: bring everything streamed so far back to full resolution, then forget it.
        if (!stream_tex_.empty()) {
            for (auto it = stream_tex_.begin(); it != stream_tex_.end();) {
                const rhi::Device::TextureStreamInfo info = device_.texture_stream_info({it->first});
                if (!info.streamable || (info.resident_first_mip == 0u && !info.busy)) {
                    it = stream_tex_.erase(it);
                } else {
                    device_.request_texture_mips({it->first}, 0u);
                    ++it;
                }
            }
            (void)device_.pump_texture_streaming(upload_cap);
        }
        st = {};
        return;
    }

    // ---- 1. What does this frame's draw list need? ----
    const f32 fov = camera.fov_y;
    const math::Vec3 eye = camera.position;
    auto consider = [&](rhi::TextureHandle h, f32 size_bias_uv, f32 dist) {
        if (!h.valid()) return;
        auto [it, inserted] = stream_tex_.try_emplace(h.id);
        StreamTex& s = it->second;
        if (inserted) {
            const rhi::Device::TextureStreamInfo info = device_.texture_stream_info(h);
            s.streamable = info.streamable;
            s.width = info.full_width;
            s.height = info.full_height;
            s.mips = info.mip_levels;
            s.tail = info.tail_first_mip;
            s.block_bytes = info.block_bytes;
            s.target = info.resident_first_mip;
        }
        if (!s.streamable) return;
        const f32 size = static_cast<f32>(std::max(s.width, s.height));
        const u32 m = texstream::needed_mip(size, size_bias_uv, dist, fov, screen_h, cfg.mip_bias);
        if (s.seen_frame != stream_frame_) {
            s.seen_frame = stream_frame_;
            s.need = m;
        } else {
            s.need = std::min(s.need, m);
        }
    };
    auto consider_material = [&](MaterialId mid, f32 uv_world, f32 dist) {
        if (!mid.valid() || mid.id > materials_.size()) return;
        const PbrMaterial& pm = materials_[mid.id - 1];
        consider(pm.base_color, uv_world, dist);
        consider(pm.normal, uv_world, dist);
        consider(pm.metallic_roughness, uv_world, dist);
        consider(pm.occlusion, uv_world, dist);
        consider(pm.emissive, uv_world, dist);
    };
    for (const WorldDrawItem& item : items) {
        math::Vec3 center{0, 0, 0};
        f32 radius = 0.0f;
        f32 uvd = 0.0f;
        const GpuVGeo* vg = nullptr;
        if (item.vgeo.valid() && item.vgeo.id <= vgeos_.size()) {
            vg = &vgeos_[item.vgeo.id - 1];
            center = (vg->bounds_min + vg->bounds_max) * 0.5f;
            radius = math::length(vg->bounds_max - vg->bounds_min) * 0.5f;
            uvd = vg->uv_density;
        } else if (item.mesh.id != 0u && item.mesh.id <= meshes_.size() && item.material.valid()) {
            const GpuMesh& gm = meshes_[item.mesh.id - 1];
            center = gm.bounds_center;
            radius = gm.bounds_radius;
            uvd = gm.uv_density;
        } else {
            continue;
        }
        const f32 scale = max_axis_scale(item.transform);
        const math::Vec3 wc = math::transform_point(item.transform, center);
        const f32 dist = std::max(math::length(eye - wc) - radius * scale, 0.05f);
        // No usable UVs: assume the texture is stretched once over the object.
        if (!(uvd > 0.0f)) uvd = 0.5f / std::max(radius, 1e-3f);
        const f32 tile = std::max({std::abs(item.uv_tile.x), std::abs(item.uv_tile.y), 1e-3f});
        const f32 uv_world = uvd * tile / scale;
        if (vg) {
            for (usize si = 0; si < vg->slices.size(); ++si) {
                if (si < 64u && (item.vgeo_slice_mask & (1ull << si)) == 0u) continue;
                consider_material(vg->slices[si].material, uv_world, dist);
            }
        } else {
            consider_material(item.material, uv_world, dist);
        }
    }

    // ---- 2. Targets: needed mip, or the tail once a texture has gone unseen for a while ----
    struct Pick {
        u32 id;
        StreamTex* s;
        u32 base; // target before the global bias
    };
    std::vector<Pick> picks;
    picks.reserve(stream_tex_.size());
    for (auto& [id, s] : stream_tex_) {
        if (!s.streamable) continue;
        u32 base = s.target;
        if (s.seen_frame == stream_frame_) {
            base = s.need;
        } else if (stream_frame_ - s.seen_frame > cfg.unused_frames) {
            base = s.tail;
        }
        base = std::min(base, s.tail);
        s.target = base; // unseen textures keep this until their grace period ends
        picks.push_back({id, &s, base});
    }

    // Texture pool: what the VRAM budget leaves once everything that is not a streamed texture is counted.
    if (cfg.budget_mb > 0u) {
        stream_pool_bytes_ = static_cast<u64>(cfg.budget_mb) << 20;
    } else if (stream_pool_bytes_ == 0u || (stream_frame_ % 30u) == 0u) {
        const rhi::Device::VramStats vr = device_.vram_stats();
        const rhi::Device::TextureMemoryStats ms = device_.texture_memory_stats();
        if (vr.used_bytes > 0u && vr.budget_bytes > 0u) {
            const u64 other = vr.used_bytes > ms.streamable_resident_bytes ? vr.used_bytes - ms.streamable_resident_bytes
                                                                           : 0u;
            const u64 usable = vr.budget_bytes / 100u * 85u;
            stream_pool_bytes_ = std::max(usable > other ? usable - other : 0u, kMinPoolBytes);
        } else {
            stream_pool_bytes_ = std::max(vr.total_bytes / 2u, kMinPoolBytes);
        }
    }
    auto total_at = [&](u32 bias) {
        u64 t = 0;
        for (const Pick& p : picks) {
            t += texstream::bc_chain_bytes(p.s->width, p.s->height, std::min(p.base + bias, p.s->tail), p.s->mips,
                                           p.s->block_bytes);
        }
        return t;
    };
    u32 bias = 0;
    u64 wanted = total_at(0);
    const u64 wanted_unbiased = wanted;
    while (wanted > stream_pool_bytes_ && bias < kMaxGlobalBias) {
        ++bias;
        wanted = total_at(bias);
    }
    const bool over_budget = bias > 0u;

    // ---- 3. Requests: sharper at once, blurrier only after a while (or right away when over budget) ----
    u64 resident = 0;
    u32 sharpening = 0;
    for (const Pick& p : picks) {
        StreamTex& s = *p.s;
        const u32 target = std::min(p.base + bias, s.tail);
        const rhi::Device::TextureStreamInfo info = device_.texture_stream_info({p.id});
        if (!info.streamable) {
            s.streamable = false;
            continue;
        }
        if (info.full_width != s.width || info.full_height != s.height || info.mip_levels != s.mips) {
            // The handle id was reused by another texture: adopt its shape, decide again next frame.
            s.width = info.full_width;
            s.height = info.full_height;
            s.mips = info.mip_levels;
            s.tail = info.tail_first_mip;
            s.block_bytes = info.block_bytes;
            s.target = info.resident_first_mip;
            continue;
        }
        const u32 res = info.resident_first_mip;
        resident += texstream::bc_chain_bytes(s.width, s.height, res, s.mips, s.block_bytes);
        bool apply = true;
        if (target < res) {
            ++sharpening;
            s.coarser_frames = 0;
        } else if (target > res) {
            apply = over_budget || ++s.coarser_frames >= kDropAfterFrames;
        } else {
            s.coarser_frames = 0;
        }
        // Not applying yet = hold what is resident (this also cancels a load that is no longer wanted).
        const u32 request = apply ? target : res;
        if (info.target_first_mip != request) device_.request_texture_mips({p.id}, request);
    }
    // Non-streamable entries (fallback textures, small or uncompressed images) stay so they are not queried every
    // frame; they are forgotten now and then in case their id now belongs to a streamable texture.
    if ((stream_frame_ % 240u) == 0u) {
        for (auto it = stream_tex_.begin(); it != stream_tex_.end();) {
            it = it->second.streamable ? std::next(it) : stream_tex_.erase(it);
        }
    }

    const rhi::Device::TextureStreamPump pump = device_.pump_texture_streaming(upload_cap);
    st.enabled = true;
    st.textures = static_cast<u32>(picks.size());
    st.resident_bytes = resident;
    st.wanted_bytes = wanted_unbiased;
    st.pool_bytes = stream_pool_bytes_;
    st.global_bias = bias;
    st.sharpening = sharpening;
    st.loads_in_flight = pump.loads_in_flight;
    st.promoted_total += pump.promoted;
    st.evicted_total += pump.evicted;
    st.uploaded_bytes_total += pump.uploaded_bytes;
    st.disk_bytes_read = pump.disk_bytes_read;
    st.missing_sources = pump.missing_sources;
}

} // namespace nova::renderer
