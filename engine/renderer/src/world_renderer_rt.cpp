#include "world_renderer_internal.hpp"
#include "world_rt_spv.hpp"
#include "vgeo_vis_resolve_spv.hpp"

namespace nova::renderer {

RtIgnitionStatus WorldRenderer::rt_ignition_status() const noexcept {
    const auto pso = device_.pipeline_cache_stats();
    RtIgnitionStatus st;
    st.supported = device_.info().ray_tracing;
    st.ready = (rt_ != nullptr);
    st.compiling = rt_async_active_.load(std::memory_order_acquire) && !rt_;
    st.cache_hit = pso.loaded_from_disk;
    st.batch_threads = pso.batch_threads;
    st.raster_compile_ms = raster_compile_ms_;
    st.rt_compile_ms = rt_compile_ms_.load(std::memory_order_acquire);
    return st;
}

void WorldRenderer::poll_async_rt() {
    if (!rt_async_ready_.load(std::memory_order_acquire)) {
        return;
    }
    if (rt_init_thread_.joinable()) {
        rt_init_thread_.join();
    }
    rt_async_ready_.store(false, std::memory_order_release);
    rt_async_active_.store(false, std::memory_order_release);
    if (!pending_rt_) {
        NOVA_WARN("Renderer", "async RT ignition failed; staying on raster lighting path");
        return;
    }
    // Create the GPU dynamic shadow map safely on the main thread, then attach RT live!
    pending_rt_->dyn_shadow_map = device_.create_texture({shadow_size_, shadow_size_, rhi::Format::D32_Float, true, true});
    {
        const std::vector<u32> wrc_zeros(static_cast<usize>(kWrcSlots) * kWrcUintsPerSlot, 0u);
        pending_rt_->world_cache = device_.create_buffer(
            {wrc_zeros.size() * sizeof(u32), rhi::BufferUsage::Storage, wrc_zeros.data(), /*device_local=*/true});
    }
    const bool ok = std::ranges::all_of(pending_rt_->base_pipelines(), [](rhi::PipelineHandle p) { return p.valid(); }) &&
                    pending_rt_->dyn_shadow_map.valid() && pending_rt_->world_cache.valid();
    rt_ = std::move(pending_rt_);
    if (!ok) {
        NOVA_WARN("Renderer", "async RT pipelines unavailable; staying on raster lighting path");
        if (stream_active_) {
        set_stream_recording(false, 0, 0, 60.0f, {});
    }
    destroy_ray_tracing();
        return;
    }
    device_.flush_pipeline_cache();
    NOVA_INFO("Renderer", "NOVA ZERO-WAIT RT Ignition ready in {:.1f} ms — live upgrade to Hardware RT!",
              rt_compile_ms_.load(std::memory_order_relaxed));
}

std::unique_ptr<WorldRenderer::RtState> WorldRenderer::build_rt_state_pipelines() {
    struct Entry {
        const char* name;
        rhi::ShaderStage stage;
    };
    const Entry entries[kRtShaderCount] = {
        {"mainVS", rhi::ShaderStage::Vertex},
        {"mainFS", rhi::ShaderStage::Fragment},
        {"assetOpaqueFS", rhi::ShaderStage::Fragment},
        {"assetFS", rhi::ShaderStage::Fragment},
        {"skyVS", rhi::ShaderStage::Vertex},
        {"skyFS", rhi::ShaderStage::Fragment},
        {"postVS", rhi::ShaderStage::Vertex},
        {"rtPrepassFS", rhi::ShaderStage::Fragment},
        {"rtPrepassTwoSidedFS", rhi::ShaderStage::Fragment},
        {"rtPrepassAssetOpaqueFS", rhi::ShaderStage::Fragment},
        {"rtPrepassAssetOpaqueTwoSidedFS", rhi::ShaderStage::Fragment},
        {"rtPrepassAssetFS", rhi::ShaderStage::Fragment},
        {"rtPrepassAssetTwoSidedFS", rhi::ShaderStage::Fragment},
        {"rtShadowFS", rhi::ShaderStage::Fragment},
        {"rtGiFS", rhi::ShaderStage::Fragment},
        {"rtMegaLightsFS", rhi::ShaderStage::Fragment},
        {"rtPathTraceFS", rhi::ShaderStage::Fragment},
        {"rtPtRestirFS", rhi::ShaderStage::Fragment},
        {"rtPtDirectFS", rhi::ShaderStage::Fragment},
        {"rtPtGiFS", rhi::ShaderStage::Fragment},
        {"rtPtTemporalFS", rhi::ShaderStage::Fragment},
        {"rtPtTemporalGiFS", rhi::ShaderStage::Fragment},
        {"rtPtDenoiseDirect1FS", rhi::ShaderStage::Fragment},
        {"rtPtDenoiseDirect2FS", rhi::ShaderStage::Fragment},
        {"rtPtDenoiseGi1FS", rhi::ShaderStage::Fragment},
        {"rtPtDenoiseGi2FS", rhi::ShaderStage::Fragment},
        {"rtPtDenoiseGi3FS", rhi::ShaderStage::Fragment},
        {"rtPtDenoiseGi4FS", rhi::ShaderStage::Fragment},
        {"rtPtDenoiseGi5FS", rhi::ShaderStage::Fragment},
        {"rtPtVarianceFS", rhi::ShaderStage::Fragment},
        {"rtPtRestoreFS", rhi::ShaderStage::Fragment},
        {"rtPtCompositeFS", rhi::ShaderStage::Fragment},
        {"rtPtGuideNormalFS", rhi::ShaderStage::Fragment},
        {"rtPtGuideAlbedoFS", rhi::ShaderStage::Fragment},
        {"rtPtGuideSpecularFS", rhi::ShaderStage::Fragment},
        {"rtTemporalShadowFS", rhi::ShaderStage::Fragment},
        {"rtTemporalGiFS", rhi::ShaderStage::Fragment},
        {"rtDenoiseShadowFS", rhi::ShaderStage::Fragment},
        {"rtDenoiseGiFS", rhi::ShaderStage::Fragment},
        {"rtDenoiseGi2FS", rhi::ShaderStage::Fragment},
        {"rtDenoiseGi3FS", rhi::ShaderStage::Fragment},
        {"rtDenoiseGi4FS", rhi::ShaderStage::Fragment},
        {"rtDenoiseGi5FS", rhi::ShaderStage::Fragment},
        {"rtUpsampleGiFS", rhi::ShaderStage::Fragment},
        {"rtReflTraceFS", rhi::ShaderStage::Fragment},
        {"rtTemporalReflFS", rhi::ShaderStage::Fragment},
        {"rtDenoiseReflFS", rhi::ShaderStage::Fragment},
        {"rtDenoiseRefl2FS", rhi::ShaderStage::Fragment},
        {"rtCompositeFS", rhi::ShaderStage::Fragment},
        {"rtCompositeWaterFS", rhi::ShaderStage::Fragment},
        {"rtCompositeGlassFS", rhi::ShaderStage::Fragment},
        {"vgeoVisAssetFS", rhi::ShaderStage::Fragment},
        {"velocityVS", rhi::ShaderStage::Vertex},
        {"velocityFS", rhi::ShaderStage::Fragment},
    };
    auto rt = std::make_unique<RtState>();
    for (int i = 0; i < kRtShaderCount; ++i) {
        rt->shaders[i] = device_.create_shader({world_rt_spv, entries[i].name, entries[i].stage});
        if (!rt->shaders[i].valid()) {
            NOVA_WARN("Renderer", "ray-tracing shader {} unavailable; using the raster lighting path", entries[i].name);
            for (rhi::ShaderHandle s : rt->shaders) {
                if (s.valid()) device_.destroy(s);
            }
            return nullptr;
        }
    }

    using BT = rhi::BindingType;
    using F = rhi::Filter;
    const rhi::BindingDesc frame_binding{0, BT::UniformBuffer};
    const std::vector<rhi::VertexAttribute> attributes = {
        {0, rhi::VertexFormat::Float3, static_cast<u32>(offsetof(Vertex, position))},
        {1, rhi::VertexFormat::Float3, static_cast<u32>(offsetof(Vertex, normal))},
        {2, rhi::VertexFormat::Float4, static_cast<u32>(offsetof(Vertex, color))},
        {3, rhi::VertexFormat::Float2, static_cast<u32>(offsetof(Vertex, uv))},
        {4, rhi::VertexFormat::Float4, static_cast<u32>(offsetof(Vertex, tangent))},
    };

    std::vector<rhi::GraphicsPipelineDesc> rt_descs;
    std::vector<rhi::PipelineHandle*> rt_targets;
    rt_descs.reserve(40);
    rt_targets.reserve(40);
    auto queue_rt = [&](rhi::PipelineHandle& out, const rhi::GraphicsPipelineDesc& d) {
        rt_descs.push_back(d);
        rt_targets.push_back(&out);
    };

    // Sky drawn against prepassed rt.depth[cur] (z == 1.0): Early-Z skips 100% of occluded sky pixels!
    rhi::GraphicsPipelineDesc rt_sky;
    rt_sky.vertex_shader = rt->shaders[kRtSkyVS];
    rt_sky.fragment_shader = rt->shaders[kRtSkyFS];
    rt_sky.bindings = {frame_binding,
                       {24, BT::SampledTexture, F::Material},
                       {25, BT::SampledTexture, F::Linear},
                       {27, BT::SampledTexture, F::Linear},
                       {29, BT::SampledTexture, F::Linear},
                       {32, BT::SampledTexture, F::Material}};
    rt_sky.cull = rhi::CullMode::None;
    rt_sky.depth_test = true;
    rt_sky.depth_write = false;
    rt_sky.depth_compare = rhi::CompareOp::Equal;
    rt_sky.color_format = kHdrFormat;
    queue_rt(rt->sky, rt_sky);

    // Prepass writes exact depth + normals using the identical mainVS -> main_forward reuses rt.depth[cur]
    // with CompareOp::Equal and depth_write = false (zero overdraw!).
    rhi::GraphicsPipelineDesc prepass;
    prepass.vertex_shader = rt->shaders[kRtMainVS];
    prepass.fragment_shader = rt->shaders[kRtPrepassFS];
    prepass.vertex_stride = sizeof(Vertex);
    prepass.attributes = attributes;
    prepass.push_constant_size = sizeof(ObjectPush);
    prepass.bindings = {frame_binding};
    append_water_bindings(prepass.bindings);
    prepass.color_format = kHdrFormat;
    prepass.cull = rhi::CullMode::Back;
    queue_rt(rt->prepass, prepass);
    prepass.cull = rhi::CullMode::None;
    prepass.fragment_shader = rt->shaders[kRtPrepassTwoSidedFS];
    queue_rt(rt->prepass_two_sided, prepass);
    // Opaque normal-mapped assets (NO discard -> preserves hardware Early-Z while writing exact 4K normal maps into rt_normal!)
    prepass.fragment_shader = rt->shaders[kRtPrepassAssetOpaqueFS];
    prepass.bindings = {frame_binding, {9, BT::SampledTexture, F::Material}};
    append_water_bindings(prepass.bindings);
    prepass.cull = rhi::CullMode::Back;
    queue_rt(rt->prepass_asset_opaque, prepass);
    prepass.cull = rhi::CullMode::None;
    prepass.fragment_shader = rt->shaders[kRtPrepassAssetOpaqueTwoSidedFS];
    queue_rt(rt->prepass_asset_opaque_two_sided, prepass);
    // Alpha-tested assets (base_color for cutout + normal_tex for 4K RT reflections!)
    prepass.fragment_shader = rt->shaders[kRtPrepassAssetFS];
    prepass.bindings = {frame_binding, {7, BT::SampledTexture, F::Material}, {9, BT::SampledTexture, F::Material}};
    append_water_bindings(prepass.bindings);
    prepass.cull = rhi::CullMode::Back;
    queue_rt(rt->prepass_asset, prepass);
    prepass.cull = rhi::CullMode::None;
    prepass.fragment_shader = rt->shaders[kRtPrepassAssetTwoSidedFS];
    queue_rt(rt->prepass_asset_two_sided, prepass);
    {
        rhi::GraphicsPipelineDesc vel = prepass;
        vel.vertex_shader = rt->shaders[kRtVelocityVS];
        vel.fragment_shader = rt->shaders[kRtVelocityFS];
        vel.bindings = {frame_binding};
        append_water_bindings(vel.bindings);
        vel.cull = rhi::CullMode::None;
        vel.depth_test = true;
        vel.depth_write = false;
        vel.depth_compare = rhi::CompareOp::LessOrEqual;
        vel.color_format = rhi::Format::RGBA16_Float;
        queue_rt(rt->velocity, vel);
    }

    rhi::GraphicsPipelineDesc main;
    main.vertex_shader = rt->shaders[kRtMainVS];
    main.fragment_shader = rt->shaders[kRtMainFS];
    main.vertex_stride = sizeof(Vertex);
    main.attributes = attributes;
    main.push_constant_size = sizeof(ObjectPush);
    main.bindings = {frame_binding, {1, BT::SampledTexture, F::Nearest}, {5, BT::SampledTexture, F::Nearest},
                     {12, BT::SampledTexture, F::Nearest}, {13, BT::SampledTexture, F::Nearest},
                     {19, BT::StorageBuffer}, {20, BT::StorageBuffer}, {21, BT::SampledTexture, F::Linear},
                     {22, BT::SampledTexture, F::Nearest},
                     {24, BT::SampledTexture, F::Material}, {25, BT::SampledTexture, F::Linear},
                     {27, BT::SampledTexture, F::Linear}, {28, BT::SampledTexture, F::Linear},
                     {31, BT::SampledTexture, F::Linear}};
    append_water_bindings(main.bindings);
    main.depth_test = true;
    main.depth_write = false;
    main.depth_compare = rhi::CompareOp::Equal;
    main.color_format = kHdrFormat;
    queue_rt(rt->main, main);
    main.cull = rhi::CullMode::None;
    queue_rt(rt->main_two_sided, main);

    rhi::GraphicsPipelineDesc asset = main;
    asset.fragment_shader = rt->shaders[kRtAssetOpaqueFS];
    for (u32 b = 7; b <= 11; ++b) {
        asset.bindings.push_back({b, BT::SampledTexture, F::Material});
    }
    asset.cull = rhi::CullMode::Back;
    queue_rt(rt->asset_opaque, asset);
    asset.cull = rhi::CullMode::None;
    queue_rt(rt->asset_opaque_two_sided, asset);

    asset.fragment_shader = rt->shaders[kRtAssetFS];
    asset.cull = rhi::CullMode::Back;
    queue_rt(rt->asset, asset);
    asset.cull = rhi::CullMode::None;
    queue_rt(rt->asset_two_sided, asset);

    // NOVA Geometry Phase 2: Hardware VK_EXT_mesh_shader Task + Mesh Shader RT pipelines (prepass + main_forward)
    if (vgeo_mesh_ready_) {
        auto make_rt_mesh = [&](rhi::GraphicsPipelineDesc d) {
            d.vertex_shader = {};
            d.vertex_stride = 0;
            d.attributes.clear();
            d.task_shader = vgeo_task_shader_;
            d.mesh_shader = vgeo_mesh_shader_;
            d.bindings.push_back({43, BT::StorageBuffer});
            d.bindings.push_back({44, BT::StorageBuffer});
            d.bindings.push_back({45, BT::StorageBuffer});
            d.bindings.push_back({46, BT::StorageBuffer});
            d.bindings.push_back({47, BT::SampledTexture, F::Nearest});
            d.bindings.push_back({48, BT::SampledTexture, F::Nearest});
            d.bindings.push_back({49, BT::UniformBuffer});
            return d;
        };
        rhi::GraphicsPipelineDesc mp = make_rt_mesh(prepass);
        mp.fragment_shader = rt->shaders[kRtPrepassAssetOpaqueFS];
        mp.bindings = {frame_binding, {9, BT::SampledTexture, F::Material}};
        append_water_bindings(mp.bindings);
        mp.bindings.push_back({43, BT::StorageBuffer});
        mp.bindings.push_back({44, BT::StorageBuffer});
        mp.bindings.push_back({45, BT::StorageBuffer});
        mp.bindings.push_back({46, BT::StorageBuffer});
        mp.bindings.push_back({47, BT::SampledTexture, F::Nearest});
        mp.bindings.push_back({48, BT::SampledTexture, F::Nearest});
        mp.bindings.push_back({49, BT::UniformBuffer});
        mp.cull = rhi::CullMode::Back;
        queue_rt(rt->mesh_prepass_opaque, mp);
        mp.cull = rhi::CullMode::None;
        mp.fragment_shader = rt->shaders[kRtPrepassAssetOpaqueTwoSidedFS];
        queue_rt(rt->mesh_prepass_opaque_2s, mp);

        mp.fragment_shader = rt->shaders[kRtPrepassAssetFS];
        mp.bindings = {frame_binding, {7, BT::SampledTexture, F::Material}, {9, BT::SampledTexture, F::Material}};
        append_water_bindings(mp.bindings);
        mp.bindings.push_back({43, BT::StorageBuffer});
        mp.bindings.push_back({44, BT::StorageBuffer});
        mp.bindings.push_back({45, BT::StorageBuffer});
        mp.bindings.push_back({46, BT::StorageBuffer});
        mp.bindings.push_back({47, BT::SampledTexture, F::Nearest});
        mp.bindings.push_back({48, BT::SampledTexture, F::Nearest});
        mp.bindings.push_back({49, BT::UniformBuffer});
        mp.cull = rhi::CullMode::Back;
        queue_rt(rt->mesh_prepass_alpha, mp);
        mp.cull = rhi::CullMode::None;
        mp.fragment_shader = rt->shaders[kRtPrepassAssetTwoSidedFS];
        queue_rt(rt->mesh_prepass_alpha_2s, mp);

        rhi::GraphicsPipelineDesc ma = make_rt_mesh(asset);
        ma.fragment_shader = rt->shaders[kRtAssetOpaqueFS];
        ma.cull = rhi::CullMode::Back;
        queue_rt(rt->mesh_asset_opaque, ma);
        ma.cull = rhi::CullMode::None;
        queue_rt(rt->mesh_asset_opaque_2s, ma);

        ma.fragment_shader = rt->shaders[kRtAssetFS];
        ma.cull = rhi::CullMode::Back;
        queue_rt(rt->mesh_asset_alpha, ma);
        ma.cull = rhi::CullMode::None;
        queue_rt(rt->mesh_asset_alpha_2s, ma);

        // Phase 5: Visibility Buffer PBR Resolve pipeline (reuses assetOpaqueFS via vgeoVisAssetFS + CompareOp::Equal!)
        if (vgeo_sw_ready_ && vis_prepass_vs_.valid()) {
            rhi::GraphicsPipelineDesc va = asset;
            va.vertex_shader = vis_prepass_vs_;
            va.fragment_shader = rt->shaders[kRtVisAssetFS];
            va.vertex_stride = 0;
            va.attributes.clear();
            va.cull = rhi::CullMode::None;
            va.depth_test = true;
            va.depth_write = false;
            va.depth_compare = rhi::CompareOp::Equal;
            va.bindings.push_back({43, BT::StorageBuffer});
            va.bindings.push_back({44, BT::StorageBuffer});
            va.bindings.push_back({45, BT::StorageBuffer});
            va.bindings.push_back({46, BT::StorageBuffer});
            va.bindings.push_back({47, BT::StorageBuffer});
            va.bindings.push_back({48, BT::StorageBuffer});
            queue_rt(rt->vis_asset, va);
        }
    }

    auto queue_fs = [&](rhi::PipelineHandle& out, RtShaderSlot fs, std::vector<rhi::BindingDesc> bindings,
                        rhi::Format color_fmt = kHdrFormat) {
        rhi::GraphicsPipelineDesc desc;
        desc.vertex_shader = rt->shaders[kRtPostVS];
        desc.fragment_shader = rt->shaders[fs];
        desc.bindings = std::move(bindings);
        desc.cull = rhi::CullMode::None;
        desc.depth_test = false;
        desc.depth_format = rhi::Format::Undefined;
        desc.color_format = color_fmt;
        queue_rt(out, desc);
    };
    const rhi::BindingDesc depth_b{14, BT::SampledTexture, F::Nearest};
    const rhi::BindingDesc prev_depth_b{15, BT::SampledTexture, F::Nearest};
    const rhi::BindingDesc prev_hist_b{13, BT::SampledTexture, F::Nearest};
    const rhi::BindingDesc normal_b{16, BT::SampledTexture, F::Nearest};
    const rhi::BindingDesc tlas_b{17, BT::AccelerationStructure};
    const rhi::BindingDesc inst_b{18, BT::StorageBuffer};
    const rhi::BindingDesc lights_b{19, BT::StorageBuffer};
    const rhi::BindingDesc clusters_b{20, BT::StorageBuffer};
    const rhi::BindingDesc ies_b{21, BT::SampledTexture, F::Linear};
    const rhi::BindingDesc wrc_b{33, BT::StorageBuffer};
    const rhi::BindingDesc motion_b{51, BT::SampledTexture, F::Nearest}; // per-object motion (object_motion_)
    queue_fs(rt->shadow_trace, kRtShadowFS, {frame_binding, prev_hist_b, depth_b, prev_depth_b, normal_b, tlas_b, inst_b,
                                             motion_b});
    queue_fs(rt->gi_trace, kRtGiFS, {frame_binding, {6, BT::SampledTexture, F::Linear}, prev_hist_b, depth_b,
                                     prev_depth_b, normal_b, tlas_b, inst_b, lights_b, clusters_b, ies_b,
                                     {24, BT::SampledTexture, F::Material}, {25, BT::SampledTexture, F::Linear},
                                     {27, BT::SampledTexture, F::Linear}, {28, BT::SampledTexture, F::Linear}, wrc_b,
                                     motion_b});
    queue_fs(rt->megalights, kRtMegaLightsFS,
             {frame_binding, depth_b, normal_b, tlas_b, inst_b, lights_b, clusters_b, ies_b});
    // Path-Tracing PSOs (pathtrace, pt_restir, pt_direct, pt_gi, pt_temporal*, pt_denoise*, pt_composite)
    // are compiled lazily on first Path Tracing toggle in ensure_pt_pipelines() -> saves ~38s on cold RT startup!
    const std::vector<rhi::BindingDesc> temporal = {frame_binding,
                                                    {12, BT::SampledTexture, F::Nearest},
                                                    {13, BT::SampledTexture, F::Linear},
                                                    depth_b,
                                                    prev_depth_b,
                                                    normal_b,
                                                    motion_b};
    std::vector<rhi::BindingDesc> temporal_gi_b = temporal;
    temporal_gi_b.push_back({6, BT::SampledTexture, F::Nearest}); // shadow_hist[cur].w = validated history count
    queue_fs(rt->temporal_shadow, kRtTemporalShadowFS, temporal);
    queue_fs(rt->temporal_gi, kRtTemporalGiFS, std::move(temporal_gi_b));
    const std::vector<rhi::BindingDesc> denoise = {frame_binding, {12, BT::SampledTexture, F::Nearest}, depth_b,
                                                   normal_b};
    // All three GI a-trous passes read shadow_hist[cur].w (validated history length): the filter strength
    // follows the history (strong on freshly disoccluded pixels, gentle on converged ones).
    std::vector<rhi::BindingDesc> denoise_gi_hist_b = denoise;
    denoise_gi_hist_b.push_back({6, BT::SampledTexture, F::Nearest});
    queue_fs(rt->denoise_shadow, kRtDenoiseShadowFS, denoise);
    queue_fs(rt->denoise_gi, kRtDenoiseGiFS, denoise_gi_hist_b);
    queue_fs(rt->denoise_gi2, kRtDenoiseGi2FS, denoise_gi_hist_b);
    queue_fs(rt->denoise_gi3, kRtDenoiseGi3FS, denoise_gi_hist_b);
    queue_fs(rt->denoise_gi4, kRtDenoiseGi4FS, denoise_gi_hist_b);
    queue_fs(rt->denoise_gi5, kRtDenoiseGi5FS, std::move(denoise_gi_hist_b));
    queue_fs(rt->upsample_gi, kRtUpsampleGiFS, denoise);
    queue_fs(rt->refl_trace, kRtReflTraceFS, {frame_binding,
                                              {2, BT::SampledTexture, F::Linear},
                                              depth_b,
                                              normal_b,
                                              tlas_b,
                                              inst_b,
                                              lights_b,
                                              clusters_b,
                                              ies_b,
                                              {24, BT::SampledTexture, F::Material},
                                              {25, BT::SampledTexture, F::Linear},
                                              {27, BT::SampledTexture, F::Linear},
                                              {28, BT::SampledTexture, F::Linear},
                                              {31, BT::SampledTexture, F::Linear},
                                              wrc_b});
    queue_fs(rt->temporal_refl, kRtTemporalReflFS, {frame_binding,
                                                    {6, BT::SampledTexture, F::Nearest},
                                                    {12, BT::SampledTexture, F::Nearest},
                                                    {13, BT::SampledTexture, F::Nearest},
                                                    depth_b,
                                                    prev_depth_b,
                                                    normal_b,
                                                    motion_b});
    const std::vector<rhi::BindingDesc> denoise_refl_b = {
        frame_binding, {2, BT::SampledTexture, F::Nearest}, {12, BT::SampledTexture, F::Nearest}, depth_b, normal_b};
    queue_fs(rt->denoise_refl, kRtDenoiseReflFS, denoise_refl_b);
    queue_fs(rt->denoise_refl2, kRtDenoiseRefl2FS, denoise_refl_b);
    std::vector<rhi::BindingDesc> comp_bindings = {frame_binding,
                                                         {2, BT::SampledTexture, F::Linear},
                                                         {3, BT::SampledTexture, F::Nearest},
                                                         {12, BT::SampledTexture, F::Nearest},
                                                         {13, BT::SampledTexture, F::Nearest},
                                                         normal_b,
                                                         tlas_b,
                                                         inst_b,
                                                         lights_b,
                                                         clusters_b,
                                                         ies_b,
                                                         {24, BT::SampledTexture, F::Material},
                                                         {25, BT::SampledTexture, F::Linear},
                                                         {27, BT::SampledTexture, F::Linear},
                                                         {28, BT::SampledTexture, F::Linear},
                                                         {29, BT::SampledTexture, F::Linear},
                                                         {31, BT::SampledTexture, F::Linear},
                                                         wrc_b,
                                                         {34, BT::SampledTexture, F::Linear}};
    append_water_bindings(comp_bindings);
    queue_fs(rt->composite, kRtCompositeFS, comp_bindings);
    queue_fs(rt->composite_water, kRtCompositeWaterFS, comp_bindings);
    queue_fs(rt->composite_glass, kRtCompositeGlassFS, comp_bindings);

    // Compile all Hybrid RT + MegaLights pipelines in parallel across CPU cores!
    const auto rt_handles = device_.create_graphics_pipelines_batch(rt_descs);
    for (usize i = 0; i < rt_targets.size() && i < rt_handles.size(); ++i) {
        *rt_targets[i] = rt_handles[i];
    }
    return rt;
}

void WorldRenderer::start_pt_warmup() {
    if (pt_warm_started_.exchange(true, std::memory_order_acq_rel)) {
        return;
    }
    pt_warm_done_.store(false, std::memory_order_release);
    const auto t0 = std::chrono::steady_clock::now();
    pt_warm_thread_ = std::thread([this, t0]() {
        const bool ok = compile_pt_pipelines();
        const f64 ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
        if (ok) {
            NOVA_INFO("Renderer", "Path Tracing pipelines warmed in background in {:.0f} ms (ready to use)", ms);
        } else {
            NOVA_WARN("Renderer", "Path Tracing background warm-up failed after {:.0f} ms; staying in Hybrid RT", ms);
        }
        pt_warm_done_.store(true, std::memory_order_release);
    });
}

void WorldRenderer::join_pt_warmup() {
    if (pt_warm_thread_.joinable()) {
        pt_warm_thread_.join();
    }
    pt_warm_started_.store(false, std::memory_order_release);
    pt_warm_done_.store(false, std::memory_order_release);
}

bool WorldRenderer::path_tracing_ready() const noexcept {
    if (!rt_) {
        return false;
    }
    if (pt_warm_started_.load(std::memory_order_acquire) && !pt_warm_done_.load(std::memory_order_acquire)) {
        return false;
    }
    return rt_->pathtrace.valid();
}

bool WorldRenderer::path_tracing_warming_up() const noexcept {
    return pt_warm_started_.load(std::memory_order_acquire) && !pt_warm_done_.load(std::memory_order_acquire);
}

bool WorldRenderer::ensure_pt_pipelines() {
    if (!rt_) {
        return false;
    }
    // While the background forge runs, keep rendering Hybrid RT instead of stalling the frame.
    if (pt_warm_started_.load(std::memory_order_acquire)) {
        if (!pt_warm_done_.load(std::memory_order_acquire)) {
            return false;
        }
        join_pt_warmup();
        return rt_->pathtrace.valid();
    }
    if (rt_->pathtrace.valid()) {
        return true;
    }
    if (rt_->pt_pipes_attempted) {
        return false;
    }
    start_pt_warmup();
    return false;
}

bool WorldRenderer::compile_pt_pipelines() {
    if (!rt_) {
        return false;
    }
    RtState& rt = *rt_;
    if (rt.pathtrace.valid()) {
        return true;
    }
    if (rt.pt_pipes_attempted) {
        return false;
    }
    rt.pt_pipes_attempted = true;

    using BT = rhi::BindingType;
    using F = rhi::Filter;
    const rhi::BindingDesc frame_binding{0, BT::UniformBuffer};
    const rhi::BindingDesc depth_b{14, BT::SampledTexture, F::Nearest};
    const rhi::BindingDesc prev_depth_b{15, BT::SampledTexture, F::Nearest};
    const rhi::BindingDesc prev_hist_b{13, BT::SampledTexture, F::Nearest};
    const rhi::BindingDesc normal_b{16, BT::SampledTexture, F::Nearest};
    const rhi::BindingDesc tlas_b{17, BT::AccelerationStructure};
    const rhi::BindingDesc inst_b{18, BT::StorageBuffer};
    const rhi::BindingDesc lights_b{19, BT::StorageBuffer};
    const rhi::BindingDesc clusters_b{20, BT::StorageBuffer};
    const rhi::BindingDesc ies_b{21, BT::SampledTexture, F::Linear};
    const rhi::BindingDesc motion_b{51, BT::SampledTexture, F::Nearest};

    std::vector<rhi::GraphicsPipelineDesc> pt_descs;
    std::vector<rhi::PipelineHandle*> pt_targets;
    pt_descs.reserve(17);
    pt_targets.reserve(17);
    auto queue_fs = [&](rhi::PipelineHandle& out, RtShaderSlot fs, std::vector<rhi::BindingDesc> bindings,
                        rhi::Format color_fmt = kHdrFormat) {
        rhi::GraphicsPipelineDesc desc;
        desc.vertex_shader = rt.shaders[kRtPostVS];
        desc.fragment_shader = rt.shaders[fs];
        desc.bindings = std::move(bindings);
        desc.cull = rhi::CullMode::None;
        desc.depth_test = false;
        desc.depth_format = rhi::Format::Undefined;
        desc.color_format = color_fmt;
        pt_descs.push_back(std::move(desc));
        pt_targets.push_back(&out);
    };

    const std::vector<rhi::BindingDesc> pt_bindings = {
        frame_binding, {2, BT::SampledTexture, F::Nearest}, {6, BT::SampledTexture, F::Linear}, prev_hist_b,
        depth_b, prev_depth_b, normal_b, tlas_b, inst_b, lights_b, clusters_b, ies_b};
    std::vector<rhi::BindingDesc> pt_sky_bindings = pt_bindings;
    pt_sky_bindings.push_back({3, BT::SampledTexture, F::Nearest});
    pt_sky_bindings.push_back({24, BT::SampledTexture, F::Material});
    pt_sky_bindings.push_back({25, BT::SampledTexture, F::Linear});
    pt_sky_bindings.push_back({27, BT::SampledTexture, F::Linear});
    pt_sky_bindings.push_back({29, BT::SampledTexture, F::Linear});
    pt_sky_bindings.push_back({31, BT::SampledTexture, F::Linear});
    append_water_bindings(pt_sky_bindings);
    const std::vector<rhi::BindingDesc> pt_rt_bindings = {
        frame_binding, {2, BT::SampledTexture, F::Nearest}, {6, BT::SampledTexture, F::Linear},
        depth_b, prev_depth_b, normal_b, tlas_b, inst_b, lights_b, clusters_b, ies_b,
        {24, BT::SampledTexture, F::Material}, {25, BT::SampledTexture, F::Linear},
        {27, BT::SampledTexture, F::Linear}};

    queue_fs(rt.pathtrace, kRtPathTraceFS, pt_sky_bindings, rhi::Format::RGBA32_Float);
    {
        std::vector<rhi::BindingDesc> restir_b = pt_bindings;
        restir_b.push_back(motion_b);
        queue_fs(rt.pt_restir, kRtPtRestirFS, restir_b, rhi::Format::RGBA32_Float);
    }
    queue_fs(rt.pt_direct, kRtPtDirectFS, pt_sky_bindings, kHdrFormat);
    queue_fs(rt.pt_gi, kRtPtGiFS, pt_rt_bindings, kHdrFormat);
    queue_fs(rt.pt_temporal, kRtPtTemporalFS,
             {frame_binding,
              {2, BT::SampledTexture, F::Nearest},
              {12, BT::SampledTexture, F::Nearest},
              {13, BT::SampledTexture, F::Nearest},
              depth_b,
              prev_depth_b,
              normal_b,
              motion_b},
             rhi::Format::RGBA32_Float);
    queue_fs(rt.pt_temporal_gi, kRtPtTemporalGiFS,
             {frame_binding,
              {12, BT::SampledTexture, F::Nearest},
              {13, BT::SampledTexture, F::Nearest},
              depth_b,
              prev_depth_b,
              normal_b,
              motion_b},
             kHdrFormat);
    const std::vector<rhi::BindingDesc> pt_dir_d = {
        frame_binding, {2, BT::SampledTexture, F::Nearest}, {12, BT::SampledTexture, F::Nearest}, depth_b, normal_b};
    const std::vector<rhi::BindingDesc> pt_gi_d = {
        frame_binding, {12, BT::SampledTexture, F::Nearest}, depth_b, normal_b};
    queue_fs(rt.pt_denoise_dir1, kRtPtDenoiseDirect1FS, pt_dir_d, kHdrFormat);
    queue_fs(rt.pt_denoise_dir2, kRtPtDenoiseDirect2FS, pt_dir_d, kHdrFormat);
    queue_fs(rt.pt_denoise_gi1, kRtPtDenoiseGi1FS, pt_gi_d, kHdrFormat);
    queue_fs(rt.pt_denoise_gi2, kRtPtDenoiseGi2FS, pt_gi_d, kHdrFormat);
    queue_fs(rt.pt_denoise_gi3, kRtPtDenoiseGi3FS, pt_gi_d, kHdrFormat);
    queue_fs(rt.pt_denoise_gi4, kRtPtDenoiseGi4FS, pt_gi_d, kHdrFormat);
    queue_fs(rt.pt_denoise_gi5, kRtPtDenoiseGi5FS, pt_gi_d, kHdrFormat);
    queue_fs(rt.pt_variance, kRtPtVarianceFS,
             {frame_binding, {12, BT::SampledTexture, F::Nearest}, {13, BT::SampledTexture, F::Nearest},
              {6, BT::SampledTexture, F::Nearest}, {7, BT::SampledTexture, F::Nearest}},
             rhi::Format::RG32_Float);
    queue_fs(rt.pt_restore, kRtPtRestoreFS,
             {frame_binding, {12, BT::SampledTexture, F::Nearest}, {13, BT::SampledTexture, F::Nearest},
              {6, BT::SampledTexture, F::Nearest}, depth_b, normal_b},
             kHdrFormat);
    {
        std::vector<rhi::BindingDesc> pt_comp_bindings = {
            frame_binding,
            {2, BT::SampledTexture, F::Nearest},
            {3, BT::SampledTexture, F::Nearest},
            {12, BT::SampledTexture, F::Nearest},
            {13, BT::SampledTexture, F::Nearest},
            depth_b,
            normal_b,
            {24, BT::SampledTexture, F::Material},
            {25, BT::SampledTexture, F::Linear},
            {27, BT::SampledTexture, F::Linear},
            {29, BT::SampledTexture, F::Linear}};
        append_water_bindings(pt_comp_bindings);
        queue_fs(rt.pt_composite, kRtPtCompositeFS, std::move(pt_comp_bindings), kHdrFormat);
    }
    // Neural-denoiser guides for DLSS Ray Reconstruction (all full-res RGBA16F).
    const std::vector<rhi::BindingDesc> pt_guide_b = {frame_binding, {2, BT::SampledTexture, F::Nearest},
                                                      depth_b, normal_b};
    queue_fs(rt.pt_guide_normal_pipe, kRtPtGuideNormalFS, pt_guide_b, kHdrFormat);
    queue_fs(rt.pt_guide_albedo_pipe, kRtPtGuideAlbedoFS, pt_guide_b, kHdrFormat);
    queue_fs(rt.pt_guide_specular_pipe, kRtPtGuideSpecularFS, pt_guide_b, kHdrFormat);

    const auto t0 = std::chrono::steady_clock::now();
    const auto pt_handles =
        device_.create_graphics_pipelines_batch(pt_descs, rhi::PipelineCacheKind::PathTracing);
    for (usize i = 0; i < pt_targets.size() && i < pt_handles.size(); ++i) {
        *pt_targets[i] = pt_handles[i];
    }
    const bool ok = std::ranges::all_of(rt.pt_pipelines(), [](rhi::PipelineHandle p) { return p.valid(); });
    if (ok) {
        device_.flush_pipeline_cache(rhi::PipelineCacheKind::PathTracing);
        const f64 ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
        NOVA_INFO("Renderer", "Path Tracing PSOs ready in {:.1f} ms", ms);
    } else {
        NOVA_WARN("Renderer", "Path Tracing pipelines failed to compile; staying in Hybrid RT");
        for (rhi::PipelineHandle p : rt.pt_pipelines()) {
            device_.destroy(p);
        }
        rt.pathtrace = {};
        rt.pt_restir = {};
        rt.pt_direct = {};
        rt.pt_gi = {};
        rt.pt_temporal = {};
        rt.pt_temporal_gi = {};
        rt.pt_denoise_dir1 = {};
        rt.pt_denoise_dir2 = {};
        rt.pt_denoise_gi1 = {};
        rt.pt_denoise_gi2 = {};
        rt.pt_denoise_gi3 = {};
        rt.pt_denoise_gi4 = {};
        rt.pt_denoise_gi5 = {};
        rt.pt_variance = {};
        rt.pt_restore = {};
        rt.pt_composite = {};
    }
    return ok;
}

void WorldRenderer::init_ray_tracing() {
    const auto t0 = std::chrono::steady_clock::now();
    auto rt = build_rt_state_pipelines();
    rt_compile_ms_.store(std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count(),
                         std::memory_order_release);
    if (!rt) {
        return;
    }
    rt->dyn_shadow_map = device_.create_texture({shadow_size_, shadow_size_, rhi::Format::D32_Float, true, true});
    {
        const std::vector<u32> wrc_zeros(static_cast<usize>(kWrcSlots) * kWrcUintsPerSlot, 0u);
        rt->world_cache = device_.create_buffer(
            {wrc_zeros.size() * sizeof(u32), rhi::BufferUsage::Storage, wrc_zeros.data(), /*device_local=*/true});
    }

    const bool ok = std::ranges::all_of(rt->base_pipelines(), [](rhi::PipelineHandle p) { return p.valid(); }) &&
                    rt->dyn_shadow_map.valid() && rt->world_cache.valid();
    rt_ = std::move(rt);
    if (!ok) {
        NOVA_WARN("Renderer", "ray-tracing pipelines unavailable; using the raster lighting path");
        if (stream_active_) {
        set_stream_recording(false, 0, 0, 60.0f, {});
    }
    destroy_ray_tracing();
        return;
    }
    device_.flush_pipeline_cache();
    NOVA_INFO("Renderer", "NOVA Lumina RT enabled: ray-traced shadows, AO, GI and reflections");
}

void WorldRenderer::destroy_ray_tracing() {
    // The background PT forge writes into rt_; it must finish before the state is torn down.
    join_pt_warmup();
    if (!rt_) {
        return;
    }
    for (rhi::TlasHandle t : rt_->tlas) {
        device_.destroy(t);
    }
    for (rhi::BufferHandle b : rt_->instances) {
        device_.destroy(b);
    }
    for (rhi::TextureHandle t : rt_->targets()) {
        device_.destroy(t);
    }
    device_.destroy(rt_->dyn_shadow_map);
    device_.destroy(rt_->world_cache);
    for (rhi::PipelineHandle p : rt_->pipelines()) {
        device_.destroy(p);
    }
    for (rhi::PipelineHandle p : rt_->mesh_pipelines()) {
        device_.destroy(p);
    }
    for (rhi::ShaderHandle s : rt_->shaders) {
        device_.destroy(s);
    }
    rt_.reset();
}

bool WorldRenderer::ensure_rt_targets(rhi::Extent extent) {
    RtState& rt = *rt_;
    if (rt.normal.valid() && rt.extent.width == extent.width && rt.extent.height == extent.height) {
        return true;
    }
    for (rhi::TextureHandle t : rt.targets()) {
        device_.destroy(t);
    }
    auto color = [&] { return device_.create_texture({extent.width, extent.height, kHdrFormat, true, true}); };
    const u32 hw = std::max(1u, (extent.width + 1u) / 2u);
    const u32 hh = std::max(1u, (extent.height + 1u) / 2u);
    auto half_color = [&] { return device_.create_texture({hw, hh, kHdrFormat, true, true}); };
    auto depth = [&] { return device_.create_texture({extent.width, extent.height, rhi::Format::D32_Float, true, true}); };
    rt.normal = color();
    rt.depth[0] = depth();
    rt.depth[1] = depth();
    rt.shadow_raw = color();
    rt.gi_raw = half_color();
    rt.shadow_hist[0] = color();
    rt.shadow_hist[1] = color();
    rt.gi_hist[0] = half_color();
    rt.gi_hist[1] = half_color();
    rt.shadow = color();
    rt.gi_half = half_color();
    rt.gi = color();
    rt.lights_raw = half_color();
    rt.lights_hist[0] = half_color();
    rt.lights_hist[1] = half_color();
    rt.lights_half = half_color();
    rt.lights_full = color();
    rt.refl_raw = half_color();
    rt.refl_hist[0] = half_color();
    rt.refl_hist[1] = half_color();
    rt.pt_accum[0] = {};
    rt.pt_accum[1] = {};
    rt.pt_var[0] = rt.pt_var[1] = rt.gi_var[0] = rt.gi_var[1] = {};
    rt.pt_restir_buf[0] = {};
    rt.pt_restir_buf[1] = {};
    rt.pt_guide_normal = color();
    rt.pt_guide_albedo = color();
    rt.pt_guide_specular = color();
    rt.history_valid = false;
    hzb_valid_ = false;
    rt.lights_hist_valid = false;
    rt.refl_hist_valid = false;
    rt.pt_active_prev = false;
    rt.pt_hist_valid = false;
    rt.pt_restir_hist_valid = false;
    rt.pt_samples = 0;
    const auto targets = rt.base_targets();
    const bool ok = std::ranges::all_of(targets, [](rhi::TextureHandle t) { return t.valid(); });
    rt.extent = ok ? extent : rhi::Extent{};
    return ok;
}


} // namespace nova::renderer
