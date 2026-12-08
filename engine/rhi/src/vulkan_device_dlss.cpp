#include "vulkan_device_internal.hpp"

namespace nova::rhi::vk_detail {

#if defined(NOVA_HAS_DLSS)
static NVSDK_NGX_PerfQuality_Value to_ngx_quality(DlssQuality q) {
    switch (q) {
    case DlssQuality::Native: return NVSDK_NGX_PerfQuality_Value_DLAA;
    case DlssQuality::Quality: return NVSDK_NGX_PerfQuality_Value_MaxQuality;
    case DlssQuality::Balanced: return NVSDK_NGX_PerfQuality_Value_Balanced;
    case DlssQuality::Performance: return NVSDK_NGX_PerfQuality_Value_MaxPerf;
    case DlssQuality::UltraPerformance: return NVSDK_NGX_PerfQuality_Value_UltraPerformance;
    }
    return NVSDK_NGX_PerfQuality_Value_MaxQuality;
}
#endif

void VulkanDevice::init_dlss() {
#if defined(NOVA_HAS_DLSS)
    if (std::getenv("NOVA_NO_DLSS") != nullptr) {
        return;
    }
    const wchar_t* dll_paths[] = {NOVA_DLSS_DLL_DIR};
    NVSDK_NGX_FeatureCommonInfo common_info{};
    common_info.PathListInfo.Path = dll_paths;
    common_info.PathListInfo.Length = 1;

    NVSDK_NGX_Result res = NVSDK_NGX_VULKAN_Init_with_ProjectID(
        "a0f57b54-1daf-4934-90ae-c4035c19df04",
        NVSDK_NGX_ENGINE_TYPE_CUSTOM,
        "1.0",
        L".",
        instance_,
        physical_,
        device_,
        vkGetInstanceProcAddr,
        vkGetDeviceProcAddr,
        &common_info,
        NVSDK_NGX_Version_API);
    if (NVSDK_NGX_FAILED(res)) {
        NOVA_WARN("RHI", "NVIDIA NGX DLSS init unavailable (result 0x{:08x})", static_cast<u32>(res));
        return;
    }
    dlss_initialized_ = true;

    res = NVSDK_NGX_VULKAN_GetCapabilityParameters(&dlss_params_);
    if (NVSDK_NGX_FAILED(res) || !dlss_params_) {
        NOVA_WARN("RHI", "NVIDIA NGX GetCapabilityParameters failed (result 0x{:08x})", static_cast<u32>(res));
        shutdown_dlss();
        return;
    }

    int dlss_available = 0;
    res = dlss_params_->Get(NVSDK_NGX_Parameter_SuperSampling_Available, &dlss_available);
    if (NVSDK_NGX_FAILED(res) || dlss_available == 0) {
        NOVA_WARN("RHI", "NVIDIA DLSS Super Resolution not supported on this GPU/driver");
        shutdown_dlss();
        return;
    }
    info_.dlss = true;
    NOVA_INFO("RHI", "NVIDIA DLSS Super Resolution / DLAA ready (NGX Vulkan)");

    // DLSS Ray Reconstruction (DLSSD): a separate NGX feature that learns to denoise path-traced
    // radiance from colour + depth + motion + normal/albedo/roughness guides. This is the piece
    // that removes residual path-tracing noise without the blur/ghosting of hand-written SVGF.
    {
        NVSDK_NGX_FeatureDiscoveryInfo rr_disc{};
        rr_disc.SDKVersion = NVSDK_NGX_Version_API;
        rr_disc.FeatureID = NVSDK_NGX_Feature_RayReconstruction;
        rr_disc.Identifier.IdentifierType = NVSDK_NGX_Application_Identifier_Type_Project_Id;
        rr_disc.Identifier.v.ProjectDesc.ProjectId = "a0f57b54-1daf-4934-90ae-c4035c19df04";
        rr_disc.Identifier.v.ProjectDesc.EngineType = NVSDK_NGX_ENGINE_TYPE_CUSTOM;
        rr_disc.Identifier.v.ProjectDesc.EngineVersion = "1.0";
        rr_disc.ApplicationDataPath = L".";
        rr_disc.FeatureInfo = &common_info;
        NVSDK_NGX_FeatureRequirement rr_req{};
        const NVSDK_NGX_Result rr_res =
            NVSDK_NGX_VULKAN_GetFeatureRequirements(instance_, physical_, &rr_disc, &rr_req);
        if (NVSDK_NGX_SUCCEED(rr_res) && rr_req.FeatureSupported == NVSDK_NGX_FeatureSupportResult_Supported) {
            info_.dlss_rr = true;
            NOVA_INFO("RHI", "NVIDIA DLSS Ray Reconstruction ready (neural path-tracing denoiser)");
        } else {
            NOVA_INFO("RHI", "NVIDIA DLSS Ray Reconstruction unavailable (result 0x{:08x}, support {}); SVGF stays active",
                      static_cast<u32>(rr_res), static_cast<u32>(rr_req.FeatureSupported));
        }
    }
#endif
}

void VulkanDevice::shutdown_dlss() {
#if defined(NOVA_HAS_DLSS)
    if (dlss_rr_handle_) {
        NVSDK_NGX_VULKAN_ReleaseFeature(dlss_rr_handle_);
        dlss_rr_handle_ = nullptr;
    }
    if (dlss_handle_) {
        NVSDK_NGX_VULKAN_ReleaseFeature(dlss_handle_);
        dlss_handle_ = nullptr;
    }
    if (dlss_params_) {
        NVSDK_NGX_VULKAN_DestroyParameters(dlss_params_);
        dlss_params_ = nullptr;
    }
    if (dlss_initialized_) {
        NVSDK_NGX_VULKAN_Shutdown1(device_);
        dlss_initialized_ = false;
    }
    info_.dlss = false;
    info_.dlss_rr = false;
#endif
}

DlssOptimalSettings VulkanDevice::dlss_optimal_settings(Extent output_extent, DlssQuality quality) {
    DlssOptimalSettings out{};
#if defined(NOVA_HAS_DLSS)
    if (!info_.dlss || !dlss_params_ || output_extent.width == 0 || output_extent.height == 0) {
        return out;
    }
    // Use a dedicated temporary parameter bag so querying optimal settings never mutates dlss_params_ mid-frame!
    NVSDK_NGX_Parameter* query_params = nullptr;
    if (NVSDK_NGX_FAILED(NVSDK_NGX_VULKAN_AllocateParameters(&query_params)) || !query_params) {
        query_params = dlss_params_;
    }
    void* callback = nullptr;
    NVSDK_NGX_Parameter_GetVoidPointer(dlss_params_, NVSDK_NGX_Parameter_DLSSOptimalSettingsCallback, &callback);
    u32 opt_w = 0, opt_h = 0;
    if (callback) {
        NVSDK_NGX_Parameter_SetUI(query_params, NVSDK_NGX_Parameter_Width, output_extent.width);
        NVSDK_NGX_Parameter_SetUI(query_params, NVSDK_NGX_Parameter_Height, output_extent.height);
        NVSDK_NGX_Parameter_SetI(query_params, NVSDK_NGX_Parameter_PerfQualityValue, to_ngx_quality(quality));
        NVSDK_NGX_Parameter_SetI(query_params, NVSDK_NGX_Parameter_RTXValue, 0);

        auto pfn = reinterpret_cast<PFN_NVSDK_NGX_DLSS_GetOptimalSettingsCallback>(callback);
        if (NVSDK_NGX_SUCCEED(pfn(query_params))) {
            NVSDK_NGX_Parameter_GetUI(query_params, NVSDK_NGX_Parameter_OutWidth, &opt_w);
            NVSDK_NGX_Parameter_GetUI(query_params, NVSDK_NGX_Parameter_OutHeight, &opt_h);
        }
    }
    if (query_params != dlss_params_) {
        NVSDK_NGX_VULKAN_DestroyParameters(query_params);
    }
    if (opt_w == 0 || opt_h == 0) {
        // Safe fallback (especially for DLAA Native on drivers where optimal callback returns 0)
        if (quality == DlssQuality::Native) {
            opt_w = output_extent.width;
            opt_h = output_extent.height;
        }
    }
    if (opt_w > 0 && opt_h > 0) {
        out.render_extent = {opt_w, opt_h};
        out.valid = true;
    }
#else
    (void)output_extent;
    (void)quality;
#endif
    return out;
}

bool VulkanDevice::prepare_dlss(Extent render_extent, Extent output_extent, DlssQuality quality) {
#if defined(NOVA_HAS_DLSS)
    if (!info_.dlss || !dlss_params_ || render_extent.width == 0 || render_extent.height == 0 ||
        output_extent.width == 0 || output_extent.height == 0) {
        return false;
    }
    const bool need_create = !dlss_handle_ ||
                             dlss_render_extent_.width != render_extent.width ||
                             dlss_render_extent_.height != render_extent.height ||
                             dlss_output_extent_.width != output_extent.width ||
                             dlss_output_extent_.height != output_extent.height ||
                             dlss_quality_ != quality;
    if (!need_create) {
        return true;
    }
    vkDeviceWaitIdle(device_);
    if (dlss_handle_) {
        NVSDK_NGX_VULKAN_ReleaseFeature(dlss_handle_);
        dlss_handle_ = nullptr;
    }
    NVSDK_NGX_DLSS_Create_Params cp{};
    cp.Feature.InWidth = render_extent.width;
    cp.Feature.InHeight = render_extent.height;
    cp.Feature.InTargetWidth = output_extent.width;
    cp.Feature.InTargetHeight = output_extent.height;
    cp.Feature.InPerfQualityValue = to_ngx_quality(quality);
    cp.InFeatureCreateFlags = NVSDK_NGX_DLSS_Feature_Flags_IsHDR |
                              NVSDK_NGX_DLSS_Feature_Flags_MVLowRes |
                              NVSDK_NGX_DLSS_Feature_Flags_AutoExposure;
    cp.InEnableOutputSubrects = false;

    NVSDK_NGX_Result res = NVSDK_NGX_Result_Fail;
    const bool submitted = one_shot("DLSS feature create", [&](VkCommandBuffer init_cmd) {
        res = NGX_VULKAN_CREATE_DLSS_EXT1(device_, init_cmd, 1, 1, &dlss_handle_, dlss_params_, &cp);
    });
    if (!submitted || NVSDK_NGX_FAILED(res) || !dlss_handle_) {
        NOVA_ERROR("RHI", "NGX_VULKAN_CREATE_DLSS_EXT1 failed (0x{:08x}) for {}x{} -> {}x{}",
                   static_cast<u32>(res), render_extent.width, render_extent.height,
                   output_extent.width, output_extent.height);
        return false;
    }
    dlss_render_extent_ = render_extent;
    dlss_output_extent_ = output_extent;
    dlss_quality_ = quality;
    dlss_reset_pending_ = true;
    NOVA_INFO("RHI", "NVIDIA DLSS feature active: {}x{} -> {}x{}",
              render_extent.width, render_extent.height,
              output_extent.width, output_extent.height);
    return true;
#else
    (void)render_extent; (void)output_extent; (void)quality;
    return false;
#endif
}

bool VulkanDevice::prepare_dlss_rr(Extent render_extent, Extent output_extent, DlssQuality quality) {
#if defined(NOVA_HAS_DLSS)
    if (!info_.dlss_rr || !dlss_params_ || render_extent.width == 0 || render_extent.height == 0 ||
        output_extent.width == 0 || output_extent.height == 0) {
        return false;
    }
    const bool need_create = !dlss_rr_handle_ ||
                             dlss_rr_render_extent_.width != render_extent.width ||
                             dlss_rr_render_extent_.height != render_extent.height ||
                             dlss_rr_output_extent_.width != output_extent.width ||
                             dlss_rr_output_extent_.height != output_extent.height ||
                             dlss_rr_quality_ != quality;
    if (!need_create) {
        return true;
    }
    vkDeviceWaitIdle(device_);
    if (dlss_rr_handle_) {
        NVSDK_NGX_VULKAN_ReleaseFeature(dlss_rr_handle_);
        dlss_rr_handle_ = nullptr;
    }
    NVSDK_NGX_DLSSD_Create_Params cp{};
    cp.InDenoiseMode = NVSDK_NGX_DLSS_Denoise_Mode_DLUnified;
    cp.InRoughnessMode = NVSDK_NGX_DLSS_Roughness_Mode_Packed; // roughness in normals.w
    cp.InUseHWDepth = NVSDK_NGX_DLSS_Depth_Type_HW;
    cp.InWidth = render_extent.width;
    cp.InHeight = render_extent.height;
    cp.InTargetWidth = output_extent.width;
    cp.InTargetHeight = output_extent.height;
    cp.InPerfQualityValue = to_ngx_quality(quality);
    cp.InFeatureCreateFlags = NVSDK_NGX_DLSS_Feature_Flags_IsHDR |
                              NVSDK_NGX_DLSS_Feature_Flags_MVLowRes |
                              NVSDK_NGX_DLSS_Feature_Flags_AutoExposure;
    cp.InEnableOutputSubrects = false;

    NVSDK_NGX_Result res = NVSDK_NGX_Result_Fail;
    const bool submitted = one_shot("DLSS-RR feature create", [&](VkCommandBuffer init_cmd) {
        res = NGX_VULKAN_CREATE_DLSSD_EXT1(device_, init_cmd, 1, 1, &dlss_rr_handle_, dlss_params_, &cp);
    });
    if (!submitted || NVSDK_NGX_FAILED(res) || !dlss_rr_handle_) {
        NOVA_ERROR("RHI", "NGX_VULKAN_CREATE_DLSSD_EXT1 failed (0x{:08x}) for {}x{} -> {}x{}",
                   static_cast<u32>(res), render_extent.width, render_extent.height,
                   output_extent.width, output_extent.height);
        return false;
    }
    dlss_rr_render_extent_ = render_extent;
    dlss_rr_output_extent_ = output_extent;
    dlss_rr_quality_ = quality;
    dlss_rr_reset_pending_ = true;
    NOVA_INFO("RHI", "NVIDIA DLSS Ray Reconstruction active: {}x{} -> {}x{}",
              render_extent.width, render_extent.height, output_extent.width, output_extent.height);
    return true;
#else
    (void)render_extent; (void)output_extent; (void)quality;
    return false;
#endif
}

bool VulkanDevice::evaluate_dlss_cmd(VkCommandBuffer cmd, const DlssEvalDesc& desc) {
#if defined(NOVA_HAS_DLSS)
    if (!info_.dlss || !dlss_params_) {
        return false;
    }
    Texture* t_color = texture(desc.color);
    Texture* t_depth = texture(desc.depth);
    Texture* t_mv = texture(desc.motion_vectors);
    Texture* t_out = texture(desc.output);
    if (!t_color || !t_depth || !t_mv || !t_out) {
        return false;
    }
    Texture* t_mask = desc.reactive_mask.valid() ? texture(desc.reactive_mask) : nullptr;
    if (t_mask && (t_mask->extent.width != desc.render_extent.width || t_mask->extent.height != desc.render_extent.height)) {
        t_mask = nullptr; // optional input: a stale size never blocks DLSS
    }
    if (t_color->extent.width != desc.render_extent.width || t_color->extent.height != desc.render_extent.height ||
        t_depth->extent.width != desc.render_extent.width || t_depth->extent.height != desc.render_extent.height ||
        t_mv->extent.width != desc.render_extent.width || t_mv->extent.height != desc.render_extent.height ||
        t_out->extent.width != desc.output_extent.width || t_out->extent.height != desc.output_extent.height) {
        NOVA_WARN("RHI", "DLSS skipped: mismatched texture extents (color {}x{}, depth {}x{}, mv {}x{}, out {}x{})",
                  t_color->extent.width, t_color->extent.height, t_depth->extent.width, t_depth->extent.height,
                  t_mv->extent.width, t_mv->extent.height, t_out->extent.width, t_out->extent.height);
        return false;
    }

    const bool need_create = !dlss_handle_ ||
                             dlss_render_extent_.width != desc.render_extent.width ||
                             dlss_render_extent_.height != desc.render_extent.height ||
                             dlss_output_extent_.width != desc.output_extent.width ||
                             dlss_output_extent_.height != desc.output_extent.height ||
                             dlss_quality_ != desc.quality;
    if (need_create) {
        // Feature must be created via prepare_dlss() outside begin_frame/end_frame; skip this frame safely if not ready.
        return false;
    }
    const bool reset_now = desc.reset || dlss_reset_pending_;
    dlss_reset_pending_ = false;

    // Barrier inputs -> SHADER_READ_ONLY_OPTIMAL (compute readable) and output -> GENERAL (compute storage write).
    std::array<VkImageMemoryBarrier2, 5> pre{};
    u32 pre_count = 0;
    auto push_read_barrier = [&](Texture* t) {
        const bool from_undef = (t->layout == VK_IMAGE_LAYOUT_UNDEFINED);
        pre[pre_count++] = image_barrier(
            t->image.image, t->aspect, t->layout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            from_undef ? VK_PIPELINE_STAGE_2_NONE : (VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT),
            from_undef ? 0 : (VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                              VK_ACCESS_2_SHADER_WRITE_BIT),
            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT);
        t->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    };
    push_read_barrier(t_color);
    push_read_barrier(t_depth);
    push_read_barrier(t_mv);
    if (t_mask) {
        push_read_barrier(t_mask);
    }
    const bool out_undef = (t_out->layout == VK_IMAGE_LAYOUT_UNDEFINED);
    pre[pre_count++] = image_barrier(
        t_out->image.image, t_out->aspect, t_out->layout, VK_IMAGE_LAYOUT_GENERAL,
        out_undef ? VK_PIPELINE_STAGE_2_NONE : (VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT),
        out_undef ? 0 : (VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT),
        VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_SHADER_READ_BIT);
    t_out->layout = VK_IMAGE_LAYOUT_GENERAL;
    cmd_barriers(cmd, {pre.data(), pre_count});

    VkImageSubresourceRange color_range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkImageSubresourceRange depth_range{t_depth->aspect, 0, 1, 0, 1};
    NVSDK_NGX_Resource_VK res_color = NVSDK_NGX_Create_ImageView_Resource_VK(
        t_color->image.view, t_color->image.image, color_range, t_color->format,
        t_color->extent.width, t_color->extent.height, false);
    NVSDK_NGX_Resource_VK res_depth = NVSDK_NGX_Create_ImageView_Resource_VK(
        t_depth->image.view, t_depth->image.image, depth_range, t_depth->format,
        t_depth->extent.width, t_depth->extent.height, false);
    NVSDK_NGX_Resource_VK res_mv = NVSDK_NGX_Create_ImageView_Resource_VK(
        t_mv->image.view, t_mv->image.image, color_range, t_mv->format,
        t_mv->extent.width, t_mv->extent.height, false);
    NVSDK_NGX_Resource_VK res_out = NVSDK_NGX_Create_ImageView_Resource_VK(
        t_out->image.view, t_out->image.image, color_range, t_out->format,
        t_out->extent.width, t_out->extent.height, true);
    NVSDK_NGX_Resource_VK res_mask{};
    if (t_mask) {
        res_mask = NVSDK_NGX_Create_ImageView_Resource_VK(t_mask->image.view, t_mask->image.image, color_range,
                                                          t_mask->format, t_mask->extent.width, t_mask->extent.height, false);
    }

    NVSDK_NGX_VK_DLSS_Eval_Params ep{};
    ep.Feature.pInColor = &res_color;
    ep.Feature.pInOutput = &res_out;
    ep.pInDepth = &res_depth;
    ep.pInMotionVectors = &res_mv;
    ep.pInBiasCurrentColorMask = t_mask ? &res_mask : nullptr;
    ep.InJitterOffsetX = desc.jitter_x;
    ep.InJitterOffsetY = desc.jitter_y;
    ep.InRenderSubrectDimensions = {desc.render_extent.width, desc.render_extent.height};
    ep.InReset = reset_now ? 1 : 0;
    ep.InMVScaleX = 1.0f;
    ep.InMVScaleY = 1.0f;
    ep.InPreExposure = 1.0f;
    ep.InFrameTimeDeltaInMsec = desc.frame_time_ms;

    NVSDK_NGX_Result res = NGX_VULKAN_EVALUATE_DLSS_EXT(cmd, dlss_handle_, dlss_params_, &ep);

    // Transition DLSS output back to SHADER_READ_ONLY_OPTIMAL for bloom & tonemap.
    VkImageMemoryBarrier2 post = image_barrier(
        t_out->image.image, t_out->aspect, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT,
        VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT);
    t_out->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    cmd_barriers(cmd, {&post, 1});

    if (NVSDK_NGX_FAILED(res)) {
        NOVA_ERROR("RHI", "NGX_VULKAN_EVALUATE_DLSS_EXT failed (0x{:08x})", static_cast<u32>(res));
        return false;
    }
    return true;
#else
    (void)cmd;
    (void)desc;
    return false;
#endif
}

bool VulkanDevice::evaluate_dlss_rr_cmd(VkCommandBuffer cmd, const DlssRREvalDesc& desc) {
#if defined(NOVA_HAS_DLSS)
    if (!info_.dlss_rr || !dlss_params_ || !dlss_rr_handle_) {
        return false;
    }
    Texture* t_color = texture(desc.color);
    Texture* t_depth = texture(desc.depth);
    Texture* t_mv = texture(desc.motion_vectors);
    Texture* t_normal = texture(desc.normals);
    Texture* t_diffuse = texture(desc.diffuse_albedo);
    Texture* t_specular = texture(desc.specular_albedo);
    Texture* t_out = texture(desc.output);
    if (!t_color || !t_depth || !t_mv || !t_normal || !t_diffuse || !t_specular || !t_out) {
        return false;
    }
    if (t_color->extent.width != desc.render_extent.width || t_color->extent.height != desc.render_extent.height ||
        t_depth->extent.width != desc.render_extent.width || t_depth->extent.height != desc.render_extent.height ||
        t_mv->extent.width != desc.render_extent.width || t_mv->extent.height != desc.render_extent.height ||
        t_normal->extent.width != desc.render_extent.width || t_normal->extent.height != desc.render_extent.height ||
        t_diffuse->extent.width != desc.render_extent.width || t_diffuse->extent.height != desc.render_extent.height ||
        t_specular->extent.width != desc.render_extent.width || t_specular->extent.height != desc.render_extent.height ||
        t_out->extent.width != desc.output_extent.width || t_out->extent.height != desc.output_extent.height) {
        NOVA_WARN("RHI", "DLSS-RR skipped: mismatched texture extents");
        return false;
    }
    if (dlss_rr_render_extent_.width != desc.render_extent.width ||
        dlss_rr_render_extent_.height != desc.render_extent.height ||
        dlss_rr_output_extent_.width != desc.output_extent.width ||
        dlss_rr_output_extent_.height != desc.output_extent.height) {
        // Feature must be (re)created via prepare_dlss_rr() outside begin_frame/end_frame.
        return false;
    }
    const bool reset_now = desc.reset || dlss_rr_reset_pending_;
    dlss_rr_reset_pending_ = false;

    std::array<VkImageMemoryBarrier2, 7> pre{};
    u32 pre_count = 0;
    auto push_read_barrier = [&](Texture* t) {
        const bool from_undef = (t->layout == VK_IMAGE_LAYOUT_UNDEFINED);
        pre[pre_count++] = image_barrier(
            t->image.image, t->aspect, t->layout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            from_undef ? VK_PIPELINE_STAGE_2_NONE
                       : (VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT),
            from_undef ? 0
                       : (VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                          VK_ACCESS_2_SHADER_WRITE_BIT),
            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT);
        t->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    };
    push_read_barrier(t_color);
    push_read_barrier(t_depth);
    push_read_barrier(t_mv);
    push_read_barrier(t_normal);
    push_read_barrier(t_diffuse);
    push_read_barrier(t_specular);
    const bool out_undef = (t_out->layout == VK_IMAGE_LAYOUT_UNDEFINED);
    pre[pre_count++] = image_barrier(
        t_out->image.image, t_out->aspect, t_out->layout, VK_IMAGE_LAYOUT_GENERAL,
        out_undef ? VK_PIPELINE_STAGE_2_NONE
                  : (VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT),
        out_undef ? 0 : (VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT),
        VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_SHADER_READ_BIT);
    t_out->layout = VK_IMAGE_LAYOUT_GENERAL;
    cmd_barriers(cmd, {pre.data(), pre_count});

    VkImageSubresourceRange color_range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkImageSubresourceRange depth_range{t_depth->aspect, 0, 1, 0, 1};
    auto make_color_res = [&](Texture* t, bool read_write) {
        return NVSDK_NGX_Create_ImageView_Resource_VK(t->image.view, t->image.image, color_range, t->format,
                                                      t->extent.width, t->extent.height, read_write);
    };
    NVSDK_NGX_Resource_VK res_color = make_color_res(t_color, false);
    NVSDK_NGX_Resource_VK res_depth = NVSDK_NGX_Create_ImageView_Resource_VK(
        t_depth->image.view, t_depth->image.image, depth_range, t_depth->format,
        t_depth->extent.width, t_depth->extent.height, false);
    NVSDK_NGX_Resource_VK res_mv = make_color_res(t_mv, false);
    NVSDK_NGX_Resource_VK res_normal = make_color_res(t_normal, false);
    NVSDK_NGX_Resource_VK res_diffuse = make_color_res(t_diffuse, false);
    NVSDK_NGX_Resource_VK res_specular = make_color_res(t_specular, false);
    NVSDK_NGX_Resource_VK res_out = make_color_res(t_out, true);

    NVSDK_NGX_VK_DLSSD_Eval_Params ep{};
    ep.pInColor = &res_color;
    ep.pInOutput = &res_out;
    ep.pInDepth = &res_depth;
    ep.pInMotionVectors = &res_mv;
    ep.pInNormals = &res_normal;
    ep.pInDiffuseAlbedo = &res_diffuse;
    ep.pInSpecularAlbedo = &res_specular;
    ep.pInRoughness = nullptr; // packed into normals.w
    ep.InJitterOffsetX = desc.jitter_x;
    ep.InJitterOffsetY = desc.jitter_y;
    ep.InRenderSubrectDimensions = {desc.render_extent.width, desc.render_extent.height};
    ep.InReset = reset_now ? 1 : 0;
    ep.InMVScaleX = 1.0f;
    ep.InMVScaleY = 1.0f;
    ep.InPreExposure = 1.0f;
    ep.InFrameTimeDeltaInMsec = desc.frame_time_ms;

    const NVSDK_NGX_Result res = NGX_VULKAN_EVALUATE_DLSSD_EXT(cmd, dlss_rr_handle_, dlss_params_, &ep);

    VkImageMemoryBarrier2 post = image_barrier(
        t_out->image.image, t_out->aspect, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT,
        VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
        VK_ACCESS_2_SHADER_READ_BIT);
    t_out->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    cmd_barriers(cmd, {&post, 1});

    if (NVSDK_NGX_FAILED(res)) {
        NOVA_ERROR("RHI", "NGX_VULKAN_EVALUATE_DLSSD_EXT failed (0x{:08x})", static_cast<u32>(res));
        return false;
    }
    return true;
#else
    (void)cmd;
    (void)desc;
    return false;
#endif
}


} // namespace nova::rhi::vk_detail
