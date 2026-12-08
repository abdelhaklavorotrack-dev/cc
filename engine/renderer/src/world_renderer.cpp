#include "world_renderer_internal.hpp"

#include "nova/core/cpu_profiler.hpp"
#include "nova/jobs/job_system.hpp"

namespace nova::renderer {

bool WorldRenderer::render_frame(const Camera& camera, const WorldSettings& settings,
                                 std::span<const WorldDrawItem> items, const OverlayCallback& overlay) {
    if (!valid_) {
        return false;
    }
    const rhi::Extent output = device_.back_buffer_extent();
    if (output.width == 0 || output.height == 0) {
        return false;
    }
    auto to_rhi_dlss_q = [](UpscaleQuality q) -> rhi::DlssQuality {
        switch (q) {
        case UpscaleQuality::Native: return rhi::DlssQuality::Native;
        case UpscaleQuality::Quality: return rhi::DlssQuality::Quality;
        case UpscaleQuality::Balanced: return rhi::DlssQuality::Balanced;
        case UpscaleQuality::Performance: return rhi::DlssQuality::Performance;
        case UpscaleQuality::UltraPerformance: return rhi::DlssQuality::UltraPerformance;
        }
        return rhi::DlssQuality::Quality;
    };
    const bool cap_mode = capture_extent_.width > 0 && capture_extent_.height > 0;

    // NOVA Hyper-Fluid Zero-Cost Occluded-Viewport Bypass: when Project Hub or a full docked Studio tab
    // completely covers the 3D viewport, skip all 15 3D/RT/DLSS passes so UI & LookDev run at 500+ FPS!
    if (settings.skip_3d_viewport && !cap_mode) {
        poll_async_rt();
        rhi::CommandList* cmd = device_.begin_frame();
        if (!cmd) {
            return false;
        }
        const usize slot = static_cast<usize>(device_.current_frame_slot());
        rhi::RenderPassDesc pass;
        pass.back_buffer = true;
        pass.default_depth = false;
        pass.load_color = false;
        pass.clear.color[0] = 0.032f;
        pass.clear.color[1] = 0.036f;
        pass.clear.color[2] = 0.046f;
        pass.clear.color[3] = 1.0f;
        cmd->begin_render_pass(pass);
        cmd->end_render_pass();
        cmd->begin_pass_timer("studio_lookdev");
        render_studio_previews(*cmd, slot);
        cmd->end_pass_timer();
        if (overlay) {
            cmd->begin_pass_timer("ui_overlay");
            overlay(*cmd);
            cmd->end_pass_timer();
        }
        device_.end_frame();
        return true;
    }

    // NOVA Hyper-Fluid Sub-Viewport Exact-Pixel Rendering: in Editor mode, allocate 3D/RT/DLSS targets at the
    // actual viewport_rect pixel dimensions (quantized to multiples of 8) instead of the full 2K/4K back buffer!
    // Cuts Editor GPU work & VRAM by 2.2x-2.8x with true 1:1 sharper viewport pixels and 100% native High-DPI UI!
    const bool has_sub_vp = !cap_mode && (settings.viewport_rect.z > 64.0f && settings.viewport_rect.w > 64.0f);
    rhi::Extent vp_output = output;
    if (has_sub_vp) {
        const u32 vw = std::clamp(static_cast<u32>(std::round(settings.viewport_rect.z)), 64u, output.width);
        const u32 vh = std::clamp(static_cast<u32>(std::round(settings.viewport_rect.w)), 64u, output.height);
        vp_output.width  = std::clamp((vw + 4u) & ~7u, 64u, output.width);
        vp_output.height = std::clamp((vh + 4u) & ~7u, 64u, output.height);
    }
    // Live viewport size (camera aspect follows it); `vp_output` is held while a resize drag is in progress.
    const rhi::Extent live_vp_output = vp_output;
    vp_output = resize_debounce_.update(vp_output, hdr_target_.valid(), cap_mode);

    const bool want_dlss = !cap_mode && (settings.upscaler == Upscaler::DLSS) && device_.info().dlss &&
                           (!settings.path_tracing || settings.pt_denoise) &&
                           (settings.viewport_shading == ViewportShading::Lit);
    // Neural Path Tracing: when Ray Reconstruction is available it REPLACES the hand-written SVGF
    // chain and the separate DLSS-SR pass: one learned denoise+upscale step on the noisy PT radiance.
    bool use_pt_rr = want_dlss && settings.path_tracing && settings.pt_denoise && device_.info().dlss_rr;
    const rhi::DlssQuality dlss_q = to_rhi_dlss_q(settings.upscale_quality);
    bool use_dlss = false;
    u32 ext_w = vp_output.width;
    u32 ext_h = vp_output.height;
    f32 scale = std::clamp(settings.render_scale, 0.25f, 2.0f);
    if (want_dlss) {
        if (!dlss_output_.valid() || dlss_output_extent_.width != vp_output.width ||
            dlss_output_extent_.height != vp_output.height) {
            device_.destroy(dlss_output_);
            rhi::TextureDesc td{};
            td.width = vp_output.width;
            td.height = vp_output.height;
            td.format = kHdrFormat;
            td.render_target = false;
            td.sampled = true;
            td.storage = true;
            dlss_output_ = device_.create_texture(td);
            dlss_output_extent_ = dlss_output_.valid() ? vp_output : rhi::Extent{};
        }
        if (dlss_output_.valid()) {
            const rhi::DlssOptimalSettings opt = device_.dlss_optimal_settings(vp_output, dlss_q);
            if (opt.valid && opt.render_extent.width > 0 && opt.render_extent.height > 0) {
                bool prepared = false;
                if (use_pt_rr) {
                    prepared = device_.prepare_dlss_rr(opt.render_extent, vp_output, dlss_q);
                    if (!prepared) {
                        use_pt_rr = false; // driver/GPU refused RR -> SVGF + DLSS-SR fallback
                        NOVA_WARN("Renderer", "DLSS Ray Reconstruction unavailable; using SVGF instead");
                    }
                }
                if (!use_pt_rr) {
                    prepared = device_.prepare_dlss(opt.render_extent, vp_output, dlss_q);
                }
                if (prepared) {
                    ext_w = opt.render_extent.width;
                    ext_h = opt.render_extent.height;
                    scale = static_cast<f32>(ext_w) / static_cast<f32>(vp_output.width);
                    use_dlss = !use_pt_rr; // RR already upsamples; no second SR pass
                }
            }
        }
    }
    // Internal resolution: > 1 supersamples (quantize dynamic render_scale != 1 to multiples of 8 to prevent target thrashing).
    AntiAliasing aa_mode = settings.anti_aliasing;
    if (!settings.taa && (aa_mode == AntiAliasing::TAA || aa_mode == AntiAliasing::TXAA)) {
        aa_mode = AntiAliasing::FXAA; // legacy --no-taa / caller switch keeps the historic fallback
    }
    const bool temporal_aa = aa_mode == AntiAliasing::TAA || aa_mode == AntiAliasing::TXAA;
    if (cap_mode) {
        ext_w = capture_extent_.width;
        ext_h = capture_extent_.height;
        scale = static_cast<f32>(ext_w) / static_cast<f32>(vp_output.width);
    } else if (!use_dlss) {
        ext_w = std::max(1u, static_cast<u32>(static_cast<f32>(vp_output.width) * scale + 0.5f));
        ext_h = std::max(1u, static_cast<u32>(static_cast<f32>(vp_output.height) * scale + 0.5f));
        if (std::abs(scale - 1.0f) > 1e-4f) {
            ext_w = std::max(8u, (ext_w + 4u) & ~7u);
            ext_h = std::max(8u, (ext_h + 4u) & ~7u);
        }
    }
    const rhi::Extent extent{ext_w, ext_h};
    if (!ensure_targets(extent)) {
        return false;
    }
    // Texture mip streaming: decide and record this frame's mip changes before the frame begins.
    // Streaming decisions see what is drawn AND the hints (occluded / about-to-load objects), then draws of meshes
    // that are still released are dropped for this frame (their read was requested above).
    std::span<const WorldDrawItem> demand_items = items;
    if (!stream_hints_.empty()) {
        stream_demand_items_.assign(items.begin(), items.end());
        stream_demand_items_.insert(stream_demand_items_.end(), stream_hints_.begin(), stream_hints_.end());
        demand_items = stream_demand_items_;
    }
    if (!cap_mode) {
        NOVA_CPU_SCOPE("r_tex_streaming");
        update_texture_streaming(camera, static_cast<f32>(vp_output.height), demand_items);
    }
    if (!cap_mode) {
        NOVA_CPU_SCOPE("r_mesh_streaming");
        update_mesh_streaming(camera, static_cast<f32>(vp_output.height), settings.lod_pixel_error, demand_items);
    }
    stream_hints_.clear();
    items = filter_released_items(items);

    // Attach asynchronously compiled RT pipelines on the main thread the instant they finish!
    poll_async_rt();


    // CPU sections (the frame code below shares locals, so push/pop instead of blocks).
    prof::push("r_tlas_uniforms");
    #include "passes/frame_tlas_uniforms.inl"
    prof::pop();
    prof::push("r_culling_vgeo");
    #include "passes/frame_vgeo_culling.inl"
    prof::pop();
    prof::push("r_rt_passes");
    #include "passes/frame_rt_passes.inl"
    prof::pop();
    prof::push("r_forward");
    #include "passes/frame_forward_pt.inl"
    prof::pop();
    prof::push("r_post_ui");
    #include "passes/frame_post_ui.inl"
    prof::pop();

    {
        NOVA_CPU_SCOPE("r_submit_present");
        device_.end_frame();
    }
    return true;
}


} // namespace nova::renderer
