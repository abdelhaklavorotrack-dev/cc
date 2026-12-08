#include "world_renderer_internal.hpp"

namespace nova::renderer {

rhi::TextureHandle WorldRenderer::queue_studio_preview(StudioPreviewDesc desc) {
    if (!valid_ || desc.slot >= studio_previews_.size() || !lookdev_mesh_pipeline_.valid()) {
        return {};
    }
    desc.width = std::clamp(desc.width, 64u, 2048u);
    desc.height = std::clamp(desc.height, 64u, 2048u);
    StudioPreviewSlot& sp = studio_previews_[desc.slot];
    if (!sp.color.valid() || sp.width != desc.width || sp.height != desc.height) {
        // Retire old render targets safely after 4 frames (zero GPU wait_idle stalls on resize!)
        if (sp.color.valid()) retired_preview_tex_.push_back({sp.color, 4u});
        if (sp.depth.valid()) retired_preview_tex_.push_back({sp.depth, 4u});
        sp.color = device_.create_texture({desc.width, desc.height, rhi::Format::RGBA8_sRGB, true, true});
        sp.depth = device_.create_texture({desc.width, desc.height, rhi::Format::D32_Float, true, false});
        sp.width = desc.width;
        sp.height = desc.height;
    }
    sp.desc = std::move(desc);
    sp.pending = true;
    return sp.color;
}

rhi::TextureHandle WorldRenderer::studio_preview_texture(u32 slot) const noexcept {
    if (slot >= studio_previews_.size()) return {};
    return studio_previews_[slot].color;
}

rhi::TextureHandle WorldRenderer::queue_secondary_view(const SecondaryViewDesc& desc) {
    if (!valid_ || !desc.enabled || !post_capture_pipeline_.valid()) {
        sec_pending_ = false;
        return sec_ldr_;
    }
    const u32 w = std::clamp(desc.width, 128u, 1920u);
    const u32 h = std::clamp(desc.height, 128u, 1200u);
    if (!sec_ldr_.valid() || !sec_hdr_.valid() || !sec_depth_.valid() || sec_w_ != w || sec_h_ != h) {
        if (sec_hdr_.valid()) retired_preview_tex_.push_back({sec_hdr_, 4u});
        if (sec_depth_.valid()) retired_preview_tex_.push_back({sec_depth_, 4u});
        if (sec_ldr_.valid()) retired_preview_tex_.push_back({sec_ldr_, 4u});
        if (sec_cloud_.valid()) retired_preview_tex_.push_back({sec_cloud_, 4u});
        sec_hdr_   = device_.create_texture({w, h, kHdrFormat, true, true});
        sec_depth_ = device_.create_texture({w, h, rhi::Format::D32_Float, true, true});
        sec_ldr_   = device_.create_texture({w, h, rhi::Format::RGBA8_sRGB, true, true});
        sec_cloud_ = device_.create_texture({std::max(1u, w / 2u), std::max(1u, h / 2u), kHdrFormat, true, true});
        sec_w_ = w;
        sec_h_ = h;
    }
    sec_desc_ = desc;
    sec_desc_.width = w;
    sec_desc_.height = h;
    sec_pending_ = sec_hdr_.valid() && sec_depth_.valid() && sec_ldr_.valid();
    return sec_ldr_;
}

void WorldRenderer::render_studio_previews(rhi::CommandList& cmd, usize frame_slot) {
    // Drain safely retired preview targets once all in-flight command buffers have finished referencing them.
    // CRITICAL SAFETY: never destroy a texture that is still referenced by ANY live PbrMaterial in `materials_`
    // (e.g., GridBox / Cloth / SmartBuilding / Undo / RigidEmitter copies sharing a MaterialId)!
    auto texture_in_use = [&](rhi::TextureHandle h) noexcept -> bool {
        if (!h.valid()) return false;
        if (h.id == white_srgb_.id || h.id == white_linear_.id || h.id == flat_normal_.id ||
            h.id == hdri_env_tex_.id || h.id == water_foam_atlas_.id) {
            return true;
        }
        for (const PbrMaterial& pm : materials_) {
            if (pm.base_color.id == h.id || pm.metallic_roughness.id == h.id ||
                pm.normal.id == h.id || pm.occlusion.id == h.id || pm.emissive.id == h.id) {
                return true;
            }
        }
        return false;
    };
    for (usize i = 0; i < retired_preview_tex_.size();) {
        if (retired_preview_tex_[i].frames_left <= 1u) {
            const rhi::TextureHandle tex = retired_preview_tex_[i].tex;
            retired_preview_tex_.erase(retired_preview_tex_.begin() + static_cast<std::ptrdiff_t>(i));
            if (texture_in_use(tex)) {
                // Keep alive in owned_textures_ so it is safely destroyed on renderer shutdown (zero UAF crash!)
                owned_textures_.push_back(tex);
            } else {
                tex_albedo_cache_.erase(tex.id);
                device_.destroy(tex);
            }
        } else {
            --retired_preview_tex_[i].frames_left;
            ++i;
        }
    }

    if (!lookdev_bg_pipeline_.valid() || !lookdev_mesh_pipeline_.valid()) {
        return;
    }
    bool any_pending = false;
    for (const auto& sp : studio_previews_) {
        if (sp.pending && sp.color.valid() && sp.depth.valid()) any_pending = true;
    }
    if (!any_pending) return;

    // Dynamic (CPU-skinned) meshes used by a preview: push this slot's pending vertices before any pass begins.
    // render_frame() may take the studio-only early path, which skips the world's own dynamic upload.
    for (const StudioPreviewSlot& sp : studio_previews_) {
        if (!sp.pending) continue;
        for (const StudioPreviewItem& it : sp.desc.items) {
            if (it.mesh.id == 0 || it.mesh.id > meshes_.size()) continue;
            GpuMesh& m = meshes_[it.mesh.id - 1];
            if (m.dynamic.empty() || m.gpu_owned || frame_slot >= m.dynamic.size()) continue;
            if (m.slot_version[frame_slot] != m.version) {
                device_.update_buffer(m.dynamic[frame_slot], m.pending.data(), m.pending.size() * sizeof(Vertex));
                m.slot_version[frame_slot] = m.version;
            }
        }
    }

    for (StudioPreviewSlot& sp : studio_previews_) {
        if (!sp.pending || !sp.color.valid() || !sp.depth.valid()) continue;
        sp.pending = false;
        if (frame_slot >= sp.ubos.size() || !sp.ubos[frame_slot].valid()) continue;

        const StudioPreviewDesc& d = sp.desc;
        const f32 aspect = static_cast<f32>(sp.width) / static_cast<f32>(std::max(1u, sp.height));
        const Vec3 cam_up = (math::length(d.camera_up) > 1e-3f) ? math::normalize(d.camera_up) : Vec3{0.0f, 1.0f, 0.0f};
        const Mat4 view = math::look_at(d.camera_pos, d.camera_target, cam_up);
        const Mat4 proj = math::perspective(std::clamp(d.fov_y, 0.08f, 2.2f), aspect, 0.05f, std::max(d.z_far, 20.0f));

        LookDevFrameGpu ubo{};
        ubo.view_proj = proj * view;
        ubo.camera_pos[0] = d.camera_pos.x;
        ubo.camera_pos[1] = d.camera_pos.y;
        ubo.camera_pos[2] = d.camera_pos.z;
        ubo.camera_pos[3] = 0.0f;
        ubo.bg_params[0] = d.transparent_bg ? 1.0f : 0.0f;
        ubo.bg_params[1] = 1.0f;
        ubo.bg_params[2] = aspect;
        ubo.bg_params[3] = 0.0f;
        device_.update_buffer(sp.ubos[frame_slot], &ubo, sizeof(ubo));

        rhi::RenderPassDesc pass;
        pass.back_buffer = false;
        pass.color = sp.color;
        pass.depth = sp.depth;
        pass.default_depth = false;
        pass.load_color = false;
        pass.load_depth = false;
        pass.clear.color[0] = 0.0f;
        pass.clear.color[1] = 0.0f;
        pass.clear.color[2] = 0.0f;
        pass.clear.color[3] = d.transparent_bg ? 0.0f : 1.0f;
        pass.clear.depth = 1.0f;
        cmd.begin_render_pass(pass);
        cmd.set_viewport(0.0f, 0.0f, static_cast<f32>(sp.width), static_cast<f32>(sp.height));
        cmd.set_scissor(0, 0, sp.width, sp.height);

        const rhi::ResourceBinding ubo_res{0, sp.ubos[frame_slot], {}};

        // 1. Crisp Studio Cyclorama Backdrop
        if (!d.transparent_bg) {
            cmd.bind_pipeline(lookdev_bg_pipeline_);
            cmd.bind_resources(std::array<rhi::ResourceBinding, 1>{ubo_res});
            cmd.draw(3);
        }

        // Helper to draw a single LookDev mesh OR VGEO item with full 4K PBR textures
        auto draw_buffers = [&](rhi::BufferHandle vb, rhi::BufferHandle ib, u32 icount,
                                const Mat4& xform, MaterialId mid, f32 uv_tile,
                                rhi::PipelineHandle pso, bool bind_textures) {
            if (!vb.valid() || !ib.valid() || icount == 0) return;

            PbrMaterial def_mat{};
            def_mat.base_color = white_srgb_;
            def_mat.metallic_roughness = white_linear_;
            def_mat.normal = flat_normal_;
            def_mat.occlusion = white_linear_;
            def_mat.emissive = white_srgb_;
            def_mat.base_color_factor = {0.82f, 0.84f, 0.88f, 1.0f};
            def_mat.metallic = 0.05f;
            def_mat.roughness = 0.45f;
            def_mat.normal_scale = 0.0f;
            def_mat.occlusion_strength = 0.0f;
            const PbrMaterial& m = (mid.valid() && mid.id <= materials_.size())
                                       ? materials_[mid.id - 1]
                                       : def_mat;

            LookDevPushGpu pc{};
            pc.model = xform;
            pc.base_color[0] = m.base_color_factor.x;
            pc.base_color[1] = m.base_color_factor.y;
            pc.base_color[2] = m.base_color_factor.z;
            pc.base_color[3] = m.base_color_factor.w;
            pc.pbr[0] = m.metallic;
            pc.pbr[1] = m.roughness;
            pc.pbr[2] = m.normal.valid() ? m.normal_scale : 0.0f;
            pc.pbr[3] = m.occlusion.valid() ? m.occlusion_strength : 0.0f;
            pc.optical[0] = m.transmission_factor;
            pc.optical[1] = m.ior;
            pc.optical[2] = m.clearcoat_factor;
            pc.optical[3] = m.alpha_cutoff;
            pc.emissive[0] = m.emissive_factor.x;
            pc.emissive[1] = m.emissive_factor.y;
            pc.emissive[2] = m.emissive_factor.z;
            pc.emissive[3] = std::max(uv_tile, 0.01f);

            cmd.bind_pipeline(pso);
            if (bind_textures) {
                const std::array<rhi::ResourceBinding, 6> res = {{
                    ubo_res,
                    {1, {}, m.base_color.valid() ? m.base_color : white_srgb_},
                    {2, {}, m.metallic_roughness.valid() ? m.metallic_roughness : white_linear_},
                    {3, {}, m.normal.valid() ? m.normal : flat_normal_},
                    {4, {}, m.occlusion.valid() ? m.occlusion : white_linear_},
                    {5, {}, m.emissive.valid() ? m.emissive : white_srgb_},
                }};
                cmd.bind_resources(res);
            } else {
                cmd.bind_resources(std::array<rhi::ResourceBinding, 1>{ubo_res});
            }
            cmd.push_constants(&pc, sizeof(pc));
            cmd.bind_vertex_buffer(vb);
            cmd.bind_index_buffer(ib);
            cmd.draw_indexed(icount);
        };

        auto is_blend_mat = [&](MaterialId mid) -> bool {
            if (!mid.valid() || mid.id > materials_.size()) return false;
            const PbrMaterial& m = materials_[mid.id - 1];
            return m.alpha_blend || m.transmission_factor > 0.05f;
        };

        auto draw_item_pass = [&](const StudioPreviewItem& it, bool want_blend, bool wire_only) {
            if (it.vgeo.valid() && it.vgeo.id <= vgeos_.size()) {
                const GpuVGeo& vg = vgeos_[it.vgeo.id - 1];
                if (!vg.vertices.valid()) return;
                for (u32 si = 0; si < static_cast<u32>(vg.slices.size()); ++si) {
                    if (si < 64u && ((it.vgeo_slice_mask >> si) & 1ull) == 0ull) continue;
                    const GpuVGeo::Slice& sl = vg.slices[si];
                    if (!sl.rt_indices.valid() || sl.rt_index_count < 3u) continue;
                    const MaterialId mid = it.material.valid() ? it.material : sl.material;
                    if (!wire_only && is_blend_mat(mid) != want_blend) continue;
                    const bool ds = it.two_sided || sl.two_sided ||
                                    (mid.valid() && mid.id <= materials_.size() && materials_[mid.id - 1].double_sided);
                    const rhi::PipelineHandle pso = wire_only ? lookdev_wire_pipeline_
                                                  : want_blend ? lookdev_blend_pipeline_
                                                  : (ds ? lookdev_mesh_2s_pipeline_ : lookdev_mesh_pipeline_);
                    draw_buffers(vg.vertices, sl.rt_indices, sl.rt_index_count,
                                 it.transform, mid, it.uv_tile, pso, !wire_only);
                }
                return;
            }
            if (it.mesh.id == 0 || it.mesh.id > meshes_.size()) return;
            const GpuMesh& gm = meshes_[it.mesh.id - 1];
            const rhi::BufferHandle vb = gm.dynamic.empty() ? gm.vertices : gm.dynamic[frame_slot];
            if (!vb.valid() || !gm.indices.valid()) return; // released by mesh streaming (world cell unloaded)
            if (!wire_only && is_blend_mat(it.material) != want_blend) return;
            const bool ds = it.two_sided || (it.material.valid() && it.material.id <= materials_.size() &&
                                             materials_[it.material.id - 1].double_sided);
            const rhi::PipelineHandle pso = wire_only ? lookdev_wire_pipeline_
                                          : want_blend ? lookdev_blend_pipeline_
                                          : (ds ? lookdev_mesh_2s_pipeline_ : lookdev_mesh_pipeline_);
            draw_buffers(vb, gm.indices, gm.index_count, it.transform, it.material, it.uv_tile, pso, !wire_only);
        };

        // 2. Opaque PBR Pass (Meshes + VGEO .GLB models!)
        for (const StudioPreviewItem& it : d.items) {
            draw_item_pass(it, false, false);
        }
        // 3. Optical Dielectric Glass & Transparent PBR Pass
        for (const StudioPreviewItem& it : d.items) {
            draw_item_pass(it, true, false);
        }
        // 4. Optional Hardware Wireframe Overlay
        if (d.wireframe && lookdev_wire_pipeline_.valid()) {
            for (const StudioPreviewItem& it : d.items) {
                draw_item_pass(it, false, true);
            }
        }
        cmd.end_render_pass();
    }
}

namespace {

inline f32 half_to_float(u16 h) noexcept {
    const u32 sign = (static_cast<u32>(h) & 0x8000u) << 16u;
    const u32 exp  = (static_cast<u32>(h) >> 10u) & 0x1Fu;
    const u32 mant = static_cast<u32>(h) & 0x03FFu;
    u32 bits = 0u;
    if (exp == 0u) {
        if (mant == 0u) {
            bits = sign;
        } else {
            u32 m = mant;
            u32 e = 127u - 14u;
            while ((m & 0x0400u) == 0u) { m <<= 1u; --e; }
            m &= 0x03FFu;
            bits = sign | (e << 23u) | (m << 13u);
        }
    } else if (exp == 31u) {
        bits = sign | 0x7F800000u | (mant << 13u);
    } else {
        bits = sign | ((exp + 112u) << 23u) | (mant << 13u);
    }
    return std::bit_cast<f32>(bits);
}

inline void float3_to_rgbe(f32 r, f32 g, f32 b, u8 out[4]) noexcept {
    r = std::isfinite(r) ? std::max(r, 0.0f) : 0.0f;
    g = std::isfinite(g) ? std::max(g, 0.0f) : 0.0f;
    b = std::isfinite(b) ? std::max(b, 0.0f) : 0.0f;
    const f32 v = std::max({r, g, b});
    if (v < 1e-32f) {
        out[0] = out[1] = out[2] = out[3] = 0u;
        return;
    }
    int e = 0;
    const f32 m = std::frexp(v, &e) * 256.0f / v;
    out[0] = static_cast<u8>(std::clamp(static_cast<int>(r * m), 0, 255));
    out[1] = static_cast<u8>(std::clamp(static_cast<int>(g * m), 0, 255));
    out[2] = static_cast<u8>(std::clamp(static_cast<int>(b * m), 0, 255));
    out[3] = static_cast<u8>(std::clamp(e + 128, 0, 255));
}

inline f32 aces_tonemap_scalar(f32 x) noexcept {
    x = std::max(x, 0.0f);
    return std::clamp((x * (2.51f * x + 0.03f)) / (x * (2.43f * x + 0.59f) + 0.14f), 0.0f, 1.0f);
}

inline f32 linear_to_srgb_scalar(f32 c) noexcept {
    c = std::clamp(c, 0.0f, 1.0f);
    return (c <= 0.0031308f) ? (c * 12.92f) : (1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f);
}

bool save_radiance_hdr(const std::string& path, const std::vector<u8>& raw, u32 w, u32 h, rhi::Format fmt) {
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    std::fprintf(f, "#?RADIANCE\n# Generated by NOVA-LuminaRT RAW HD Capture\nFORMAT=32-bit_rle_rgbe\n\n-Y %u +X %u\n", h, w);
    const usize count = static_cast<usize>(w) * h;
    std::vector<u8> rgbe(count * 4u);
    if (fmt == rhi::Format::RGBA16_Float) {
        const u16* src = reinterpret_cast<const u16*>(raw.data());
        for (usize i = 0; i < count; ++i) {
            float3_to_rgbe(half_to_float(src[i * 4u + 0u]),
                           half_to_float(src[i * 4u + 1u]),
                           half_to_float(src[i * 4u + 2u]),
                           &rgbe[i * 4u]);
        }
    } else if (fmt == rhi::Format::RGBA32_Float) {
        const f32* src = reinterpret_cast<const f32*>(raw.data());
        for (usize i = 0; i < count; ++i) {
            float3_to_rgbe(src[i * 4u + 0u], src[i * 4u + 1u], src[i * 4u + 2u], &rgbe[i * 4u]);
        }
    } else {
        std::fclose(f);
        return false;
    }
    const bool ok = (std::fwrite(rgbe.data(), 1, rgbe.size(), f) == rgbe.size());
    return std::fclose(f) == 0 && ok;
}

bool save_raw16_ppm(const std::string& path, const std::vector<u8>& raw, u32 w, u32 h, rhi::Format fmt, f32 exposure) {
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    std::fprintf(f, "P6\n%u %u\n65535\n", w, h);
    const usize count = static_cast<usize>(w) * h;
    std::vector<u8> buf(count * 6u);
    auto encode16 = [&](usize i, f32 r, f32 g, f32 b) {
        const f32 sr = linear_to_srgb_scalar(aces_tonemap_scalar(r * exposure));
        const f32 sg = linear_to_srgb_scalar(aces_tonemap_scalar(g * exposure));
        const f32 sb = linear_to_srgb_scalar(aces_tonemap_scalar(b * exposure));
        const u16 qr = static_cast<u16>(std::clamp(sr * 65535.0f + 0.5f, 0.0f, 65535.0f));
        const u16 qg = static_cast<u16>(std::clamp(sg * 65535.0f + 0.5f, 0.0f, 65535.0f));
        const u16 qb = static_cast<u16>(std::clamp(sb * 65535.0f + 0.5f, 0.0f, 65535.0f));
        buf[i * 6u + 0u] = static_cast<u8>(qr >> 8u);
        buf[i * 6u + 1u] = static_cast<u8>(qr & 0xFFu);
        buf[i * 6u + 2u] = static_cast<u8>(qg >> 8u);
        buf[i * 6u + 3u] = static_cast<u8>(qg & 0xFFu);
        buf[i * 6u + 4u] = static_cast<u8>(qb >> 8u);
        buf[i * 6u + 5u] = static_cast<u8>(qb & 0xFFu);
    };
    if (fmt == rhi::Format::RGBA16_Float) {
        const u16* src = reinterpret_cast<const u16*>(raw.data());
        for (usize i = 0; i < count; ++i) {
            encode16(i, half_to_float(src[i * 4u + 0u]),
                        half_to_float(src[i * 4u + 1u]),
                        half_to_float(src[i * 4u + 2u]));
        }
    } else if (fmt == rhi::Format::RGBA32_Float) {
        const f32* src = reinterpret_cast<const f32*>(raw.data());
        for (usize i = 0; i < count; ++i) {
            encode16(i, src[i * 4u + 0u], src[i * 4u + 1u], src[i * 4u + 2u]);
        }
    } else {
        std::fclose(f);
        return false;
    }
    const bool ok = (std::fwrite(buf.data(), 1, buf.size(), f) == buf.size());
    return std::fclose(f) == 0 && ok;
}

std::string make_capture_timestamp() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm tm_local{};
#ifdef _WIN32
    localtime_s(&tm_local, &tt);
#else
    localtime_r(&tt, &tm_local);
#endif
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000;
    return std::format("{:04d}{:02d}{:02d}_{:02d}{:02d}{:02d}_{:03d}",
                       tm_local.tm_year + 1900, tm_local.tm_mon + 1, tm_local.tm_mday,
                       tm_local.tm_hour, tm_local.tm_min, tm_local.tm_sec, static_cast<int>(ms));
}

} // namespace

WorldRenderer::RawScreenshotResult WorldRenderer::capture_raw_hd(const Camera& camera, const WorldSettings& settings,
                                                                 std::span<const WorldDrawItem> items,
                                                                 const RawScreenshotConfig& config) {
    RawScreenshotResult res{};
    if (!valid_) {
        return res;
    }
    const auto t0 = std::chrono::steady_clock::now();
    const rhi::Extent bb = device_.back_buffer_extent();
    if (bb.width == 0 || bb.height == 0) {
        return res;
    }

    // Preserve exact viewport framing aspect ratio while scaling up to True 4K UHD (default 3840px wide)!
    const f32 aspect = (settings.viewport_rect.z > 16.0f && settings.viewport_rect.w > 16.0f)
                           ? (settings.viewport_rect.z / settings.viewport_rect.w)
                           : (static_cast<f32>(bb.width) / static_cast<f32>(bb.height));
    const u32 cap_w = (config.target_width > 0) ? std::clamp(config.target_width, 640u, 7680u) : bb.width;
    const u32 raw_h = (config.target_height > 0)
                          ? std::clamp(config.target_height, 360u, 4320u)
                          : std::clamp(static_cast<u32>(std::round(static_cast<f32>(cap_w) / std::max(aspect, 0.25f))),
                                       360u, 4320u);
    const u32 cap_h = std::max(8u, (raw_h + 4u) & ~7u);

    // Strip ALL selection outlines, crosshair, editor panels & upscaling for a 100% pure cinema capture!
    std::vector<WorldDrawItem> clean_items(items.begin(), items.end());
    for (WorldDrawItem& it : clean_items) {
        it.selected = false;
    }
    WorldSettings cap_s = settings;
    cap_s.viewport_rect = {0.0f, 0.0f, 0.0f, 0.0f};
    cap_s.crosshair_px = 0.0f;
    cap_s.upscaler = Upscaler::Off;
    cap_s.render_scale = 1.0f;

    // Create temporary 4K RGBA8_sRGB capture target (destroyed right after capture -> 0 persistent VRAM!)
    rhi::TextureDesc ldr_td{cap_w, cap_h, rhi::Format::RGBA8_sRGB, true, false};
    ldr_td.transfer_src = true;
    rhi::TextureHandle temp_ldr = device_.create_texture(ldr_td);
    if (!temp_ldr.valid()) {
        NOVA_ERROR("Renderer", "capture_raw_hd: failed to allocate {}x{} capture target", cap_w, cap_h);
        return res;
    }

    const u32 n_frames = cap_s.path_tracing
                             ? std::clamp(config.pt_extra_samples, 1u, 128u)
                             : (cap_s.ray_tracing ? std::clamp(config.rt_warmup_frames, 1u, 16u) : 1u);

    capture_extent_ = {cap_w, cap_h};
    capture_ldr_target_ = {};
    bool render_ok = true;
    for (u32 fi = 0; fi < n_frames; ++fi) {
        // Only write the final converged frame into `temp_ldr`
        capture_ldr_target_ = (fi + 1u == n_frames) ? temp_ldr : rhi::TextureHandle{};
        if (!render_frame(camera, cap_s, clean_items)) {
            render_ok = false;
            break;
        }
    }
    capture_ldr_target_ = {};
    capture_extent_ = {};

    if (render_ok) {
        std::error_code ec;
        const std::filesystem::path out_dir = config.output_dir.empty() ? std::filesystem::path("screenshots")
                                                                        : std::filesystem::path(config.output_dir);
        std::filesystem::create_directories(out_dir, ec);
        const std::string stamp = make_capture_timestamp();
        const std::string tag = cap_s.path_tracing ? "PT" : (cap_s.ray_tracing ? "RT" : "RASTER");

        if (config.save_png) {
            std::vector<u8> ldr_bytes;
            u32 rw = 0, rh = 0;
            rhi::Format rfmt = rhi::Format::Undefined;
            if (device_.readback_texture(temp_ldr, ldr_bytes, rw, rh, rfmt) && rw == cap_w && rh == cap_h) {
                const std::string p = (out_dir / (config.file_stem.empty() ? std::format("NOVA_4K_{}_{}.png", tag, stamp)
                                                                           : config.file_stem + ".png")).string();
                if (image::save_png(p, ldr_bytes.data(), rw, rh)) {
                    res.png_path = p;
                    res.ok = true;
                }
            }
        }
        if ((config.save_hdr || config.save_raw16_ppm) && last_resolved_hdr_.valid()) {
            std::vector<u8> hdr_bytes;
            u32 hw = 0, hh = 0;
            rhi::Format hfmt = rhi::Format::Undefined;
            if (device_.readback_texture(last_resolved_hdr_, hdr_bytes, hw, hh, hfmt)) {
                if (config.save_hdr) {
                    const std::string p = (out_dir / (config.file_stem.empty() ? std::format("NOVA_RAW_{}_{}.hdr", tag, stamp)
                                                                               : config.file_stem + ".hdr")).string();
                    if (save_radiance_hdr(p, hdr_bytes, hw, hh, hfmt)) {
                        res.hdr_path = p;
                        res.ok = true;
                    }
                }
                if (config.save_raw16_ppm) {
                    const std::string p = (out_dir / std::format("NOVA_RAW16_{}_{}.ppm", tag, stamp)).string();
                    if (save_raw16_ppm(p, hdr_bytes, hw, hh, hfmt, cap_s.exposure)) {
                        res.raw16_path = p;
                        res.ok = true;
                    }
                }
            }
        }
        res.width = cap_w;
        res.height = cap_h;
    }

    device_.destroy(temp_ldr);
    res.elapsed_ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
    if (res.ok) {
        NOVA_INFO("Capture", "RAW HD {}x{} saved in {:.0f} ms | PNG: {} | HDR: {} | RAW16: {}",
                  res.width, res.height, res.elapsed_ms,
                  res.png_path.empty() ? "-" : res.png_path,
                  res.hdr_path.empty() ? "-" : res.hdr_path,
                  res.raw16_path.empty() ? "-" : res.raw16_path);
    }
    return res;
}

WorldRenderer::ReferenceCompareResult WorldRenderer::compare_with_reference(const Camera& camera,
                                                                           const WorldSettings& settings,
                                                                           std::span<const WorldDrawItem> items,
                                                                           const ReferenceCompareConfig& config) {
    ReferenceCompareResult res{};
    const auto t0 = std::chrono::steady_clock::now();
    if (!valid_) {
        res.error = "renderer not initialised";
        return res;
    }
    if (!rt_) {
        res.error = "the path-traced reference needs hardware ray tracing (not available / not ready yet)";
        return res;
    }
    const rhi::Extent bb = device_.back_buffer_extent();
    if (bb.width == 0 || bb.height == 0) {
        res.error = "no back buffer";
        return res;
    }
    const f32 aspect = (settings.viewport_rect.z > 16.0f && settings.viewport_rect.w > 16.0f)
                           ? (settings.viewport_rect.z / settings.viewport_rect.w)
                           : (static_cast<f32>(bb.width) / static_cast<f32>(bb.height));
    const u32 cap_w = std::max(8u, (std::clamp(config.width, 320u, 3840u) + 4u) & ~7u);
    const u32 cap_h = std::max(8u, (std::clamp(static_cast<u32>(std::round(static_cast<f32>(cap_w) /
                                                                          std::max(aspect, 0.25f))),
                                               180u, 2160u) + 4u) & ~7u);

    std::vector<WorldDrawItem> clean_items(items.begin(), items.end());
    for (WorldDrawItem& it : clean_items) it.selected = false;
    WorldSettings base = settings;
    base.viewport_rect = {0.0f, 0.0f, 0.0f, 0.0f};
    base.crosshair_px = 0.0f;
    base.upscaler = Upscaler::Off;
    base.render_scale = 1.0f;

    rhi::TextureDesc ldr_td{cap_w, cap_h, rhi::Format::RGBA8_sRGB, true, false};
    ldr_td.transfer_src = true;
    rhi::TextureHandle temp_ldr = device_.create_texture(ldr_td);
    if (!temp_ldr.valid()) {
        res.error = "failed to allocate the capture target";
        return res;
    }

    // Renders `frames` frames of `s` at the capture size; returns the final LDR image and linear HDR radiance.
    auto render_capture = [&](const WorldSettings& s, u32 frames, const char* label, std::vector<u8>& ldr,
                              std::vector<u8>& hdr_raw, rhi::Format& hdr_fmt, imgcmp::ImageRGB& hdr) -> bool {
        capture_extent_ = {cap_w, cap_h};
        bool ok = true;
        for (u32 fi = 0; fi < frames && ok; ++fi) {
            capture_ldr_target_ = (fi + 1u == frames) ? temp_ldr : rhi::TextureHandle{};
            ok = render_frame(camera, s, clean_items);
            if ((fi + 1u) % 256u == 0u) NOVA_INFO("RefCompare", "{}: {}/{} frames", label, fi + 1u, frames);
        }
        capture_ldr_target_ = {};
        capture_extent_ = {};
        if (!ok) return false;
        u32 rw = 0, rh = 0;
        rhi::Format rf = rhi::Format::Undefined;
        if (!device_.readback_texture(temp_ldr, ldr, rw, rh, rf) || rw != cap_w || rh != cap_h) return false;
        if (!last_resolved_hdr_.valid()) return false;
        u32 hw = 0, hh = 0;
        if (!device_.readback_texture(last_resolved_hdr_, hdr_raw, hw, hh, hdr_fmt) || hw != cap_w || hh != cap_h) {
            return false;
        }
        const usize count = static_cast<usize>(hw) * hh;
        hdr = {hw, hh, std::vector<f32>(count * 3u)};
        if (hdr_fmt == rhi::Format::RGBA16_Float) {
            const u16* src = reinterpret_cast<const u16*>(hdr_raw.data());
            for (usize i = 0; i < count; ++i) {
                for (usize c = 0; c < 3; ++c) hdr.rgb[i * 3 + c] = half_to_float(src[i * 4 + c]);
            }
        } else if (hdr_fmt == rhi::Format::RGBA32_Float) {
            const f32* src = reinterpret_cast<const f32*>(hdr_raw.data());
            for (usize i = 0; i < count; ++i) {
                for (usize c = 0; c < 3; ++c) hdr.rgb[i * 3 + c] = src[i * 4 + c];
            }
        } else {
            return false;
        }
        for (f32& v : hdr.rgb) v = std::isfinite(v) ? std::max(v, 0.0f) : 0.0f;
        return true;
    };

    WorldSettings rt_s = base;
    rt_s.path_tracing = false;
    WorldSettings ref_s = base;
    ref_s.ray_tracing = true;
    ref_s.path_tracing = true;
    ref_s.pt_denoise = false; // raw progressive reference: no denoiser bias
    ref_s.pt_max_bounces = std::clamp(config.reference_bounces, 1u, 8u);

    std::vector<u8> rt_ldr, ref_ldr, rt_raw, ref_raw;
    rhi::Format rt_fmt = rhi::Format::Undefined, ref_fmt = rhi::Format::Undefined;
    imgcmp::ImageRGB rt_img, ref_img;
    const u32 rt_frames = std::clamp(config.realtime_frames, 1u, 1024u);
    const u32 ref_frames = std::clamp(config.reference_frames, 16u, 16384u);
    const bool ok_rt = render_capture(rt_s, rt_frames, "real-time", rt_ldr, rt_raw, rt_fmt, rt_img);
    const bool ok_ref = ok_rt && render_capture(ref_s, ref_frames, "reference", ref_ldr, ref_raw, ref_fmt, ref_img);
    device_.destroy(temp_ldr);
    if (!ok_rt || !ok_ref) {
        res.error = "rendering or GPU readback failed";
        return res;
    }

    imgcmp::FlipConfig fc{};
    fc.pixels_per_degree = config.pixels_per_degree;
    const std::vector<f32> flip = imgcmp::flip_hdr(ref_img, rt_img, fc);
    res.flip = imgcmp::error_stats(flip);
    res.bias = imgcmp::luminance_bias(ref_img, rt_img, 8);
    res.width = cap_w;
    res.height = cap_h;

    std::error_code ec;
    const std::filesystem::path dir = std::filesystem::path(config.output_dir.empty() ? "captures/reference_compare"
                                                                                      : config.output_dir) /
                                      make_capture_timestamp();
    std::filesystem::create_directories(dir, ec);
    res.folder = dir.string();
    bool files_ok = image::save_png((dir / "reference.png").string(), ref_ldr.data(), cap_w, cap_h);
    files_ok = image::save_png((dir / "realtime.png").string(), rt_ldr.data(), cap_w, cap_h) && files_ok;
    files_ok = save_radiance_hdr((dir / "reference.hdr").string(), ref_raw, cap_w, cap_h, ref_fmt) && files_ok;
    files_ok = save_radiance_hdr((dir / "realtime.hdr").string(), rt_raw, cap_w, cap_h, rt_fmt) && files_ok;
    const std::vector<u8> heat = imgcmp::error_heatmap(flip, cap_w, cap_h);
    files_ok = image::save_png((dir / "flip.png").string(), heat.data(), cap_w, cap_h) && files_ok;
    const std::vector<u8> bias = imgcmp::bias_map(ref_img, rt_img, 1.0f, 4);
    files_ok = !bias.empty() && image::save_png((dir / "bias.png").string(), bias.data(), cap_w, cap_h) && files_ok;

    const imgcmp::BiasReport& b = res.bias;
    auto verdict = [](f32 ev) {
        const f32 a = std::abs(ev);
        return a < 0.10f ? "matches" : (a < 0.35f ? (ev < 0 ? "slightly darker" : "slightly brighter")
                                                  : (ev < 0 ? "DARKER" : "BRIGHTER"));
    };
    std::string hints;
    if (std::abs(b.shadows_ev) >= 0.25f && std::abs(b.shadows_ev) > std::abs(b.highlights_ev) + 0.15f) {
        hints += "- Shadows are off much more than highlights: look at indirect light (RT GI, sky fill, AO), not the sun.\n";
    }
    if (std::abs(b.highlights_ev) >= 0.25f && std::abs(b.highlights_ev) > std::abs(b.shadows_ev) + 0.15f) {
        hints += "- Highlights are off much more than shadows: look at direct sun / specular / emissive intensity.\n";
    }
    if (std::abs(b.overall_ev) >= 0.25f && std::abs(b.shadows_ev - b.highlights_ev) < 0.15f) {
        hints += "- The whole image is shifted evenly: an energy / unit mismatch (sun or sky scale), not a local term.\n";
    }
    const f32 tint = std::max({std::abs(b.rgb_ratio[0] - 1.0f), std::abs(b.rgb_ratio[1] - 1.0f),
                               std::abs(b.rgb_ratio[2] - 1.0f)});
    if (tint > 0.05f) {
        hints += std::format("- Colour drift of {:.0f}%: sky / ambient colour or GI colour bleeding differs.\n",
                             tint * 100.0f);
    }
    if (res.flip.p99 > 0.5f && res.flip.mean < 0.12f) {
        hints += "- Low average but high p99: the difference is local (edges, thin geometry, reflections) - see flip.png.\n";
    }
    if (hints.empty()) hints = "- No dominant pattern: inspect flip.png and bias.png.\n";

    const std::string report = std::format(
        "# NOVA reference comparison\n\n"
        "Resolution {}x{} | real-time: {} ({} frames) | reference: raw path tracer, {} frames, {} bounces\n\n"
        "## Perceptual error (HDR-FLIP, {:.1f} px/degree, 0 = identical, 1 = maximal)\n\n"
        "| mean | median | p95 | p99 | max |\n|---|---|---|---|---|\n| {:.4f} | {:.4f} | {:.4f} | {:.4f} | {:.4f} |\n\n"
        "## Exposure bias of real-time vs reference (EV, negative = real-time darker)\n\n"
        "| overall | shadows (< p25) | midtones | highlights (> p90) |\n|---|---|---|---|\n"
        "| {:+.2f} ({}) | {:+.2f} ({}) | {:+.2f} ({}) | {:+.2f} ({}) |\n\n"
        "White balance (channel ratio / luminance ratio): R {:.3f}  G {:.3f}  B {:.3f}\n\n"
        "## What it points at\n\n{}\n"
        "Files: reference.png / realtime.png (final images), *.hdr (linear radiance), flip.png (magma: brighter = "
        "more visible difference), bias.png (blue = real-time darker, red = brighter, +-1 EV).\n",
        cap_w, cap_h, settings.ray_tracing ? "hybrid RT" : "raster", rt_frames, ref_frames, ref_s.pt_max_bounces,
        fc.pixels_per_degree, res.flip.mean, res.flip.median, res.flip.p95, res.flip.p99, res.flip.max,
        b.overall_ev, verdict(b.overall_ev), b.shadows_ev, verdict(b.shadows_ev), b.midtones_ev, verdict(b.midtones_ev),
        b.highlights_ev, verdict(b.highlights_ev), b.rgb_ratio[0], b.rgb_ratio[1], b.rgb_ratio[2], hints);
    res.report_path = (dir / "report.md").string();
    if (std::FILE* f = std::fopen(res.report_path.c_str(), "wb")) {
        files_ok = std::fwrite(report.data(), 1, report.size(), f) == report.size() && files_ok;
        std::fclose(f);
    } else {
        files_ok = false;
    }
    res.ok = files_ok;
    if (!files_ok) res.error = "could not write every output file into " + res.folder;
    res.elapsed_ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
    NOVA_INFO("RefCompare", "{}x{} in {:.1f} s | FLIP mean {:.4f} p95 {:.4f} | bias {:+.2f} EV (shadows {:+.2f}, "
                            "highlights {:+.2f}) | {}",
              cap_w, cap_h, res.elapsed_ms / 1000.0, res.flip.mean, res.flip.p95, b.overall_ev, b.shadows_ev,
              b.highlights_ev, res.folder);
    return res;
}

bool WorldRenderer::set_stream_recording(bool active, u32 width, u32 height, f32 target_fps,
                                         StreamFrameCallback on_frame) {
    if (!active) {
        if (stream_active_) {
            // Flush any in-flight async slots once cleanly on stop
            device_.shutdown_async_readback();
            device_.destroy(stream_ldr_);
            stream_ldr_ = {};
            stream_cb_ = {};
            stream_slot_pending_.fill(false);
            stream_active_ = false;
            stream_w_ = 0;
            stream_h_ = 0;
        }
        return true;
    }
    if (!valid_ || !post_capture_pipeline_.valid() || width < 64 || height < 64) {
        return false;
    }
    // H.264 / NV12 requires even dimensions
    width = (width + 1u) & ~1u;
    height = (height + 1u) & ~1u;
    set_stream_recording(false, 0, 0, target_fps, {});

    rhi::TextureDesc td{width, height, rhi::Format::RGBA8_sRGB, true, false};
    td.transfer_src = true;
    stream_ldr_ = device_.create_texture(td);
    if (!stream_ldr_.valid() || !device_.init_async_readback(width, height)) {
        device_.destroy(stream_ldr_);
        stream_ldr_ = {};
        device_.shutdown_async_readback();
        return false;
    }
    stream_w_ = width;
    stream_h_ = height;
    stream_interval_sec_ = 1.0 / static_cast<f64>(std::clamp(target_fps, 15.0f, 120.0f));
    stream_next_time_sec_ = 0.0;
    stream_cb_ = std::move(on_frame);
    stream_slot_pending_.fill(false);
    stream_active_ = true;
    return true;
}


} // namespace nova::renderer
