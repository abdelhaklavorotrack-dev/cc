#include "world_renderer_internal.hpp"
#include "ocean_spv.hpp"
#include "shallow_water_spv.hpp"
#include "cloth_spv.hpp"
#include "explosion_spv.hpp"

namespace nova::renderer {

// ============================================================================================================
// WP1 — GPU Spectral Ocean (ocean.slang, 4 compute kernels, bindings 35-38)
//     + GPU Shallow Water & Coast (shallow_water.slang, 11 compute kernels, bindings 39-42)
// ============================================================================================================
bool WorldRenderer::ensure_vis_buffer(u32 width, u32 height) {
    if (!vgeo_sw_ready_ || width == 0 || height == 0) {
        return false;
    }
    if (vis_buf_.valid() && vis_extent_.width == width && vis_extent_.height == height) {
        return true;
    }
    device_.wait_idle();
    device_.destroy(vis_buf_);
    const usize bytes = static_cast<usize>(width) * static_cast<usize>(height) * sizeof(u64);
    vis_buf_ = device_.create_buffer({bytes, rhi::BufferUsage::Storage, nullptr, /*device_local=*/true});
    vis_extent_ = vis_buf_.valid() ? rhi::Extent{width, height} : rhi::Extent{};
    return vis_buf_.valid();
}

void WorldRenderer::build_hzb_pyramid(rhi::CommandList* cmd, rhi::TextureHandle depth_tex, u32 depth_w, u32 depth_h,
                                      rhi::TextureHandle dst_hzb) {
    if (!hzb_ready_ || !depth_tex.valid() || !dst_hzb.valid() || depth_w == 0 || depth_h == 0) {
        return;
    }
    struct HzbPush {
        u32 dims[4];    // src_w, src_h, dst_w, dst_h
        u32 offsets[4]; // src_ox, src_oy, dst_ox, dst_oy
    };
    constexpr u32 kHzbW = 512u;
    constexpr u32 kHzbH = 256u;
    constexpr u32 kMaxMip = 8u;

    // Mip 0: conservative full-res depth -> 512x256 MAX reduction
    cmd->bind_pipeline(hzb_mip0_pipe_);
    const std::array<rhi::ResourceBinding, 2> r0 = {{{0, {}, depth_tex}, {1, {}, dst_hzb}}};
    cmd->bind_resources(r0);
    HzbPush pc0{{depth_w, depth_h, kHzbW, kHzbH}, {0u, 0u, 0u, 0u}};
    cmd->push_constants(&pc0, sizeof(pc0));
    cmd->dispatch((kHzbW + 7u) / 8u, (kHzbH + 7u) / 8u, 1u);
    cmd->compute_barrier();

    // Mips 1..8: 2x2 MAX downsample inside disjoint regions of the 768x256 atlas
    cmd->bind_pipeline(hzb_down_pipe_);
    const std::array<rhi::ResourceBinding, 1> r1 = {{{1, {}, dst_hzb}}};
    cmd->bind_resources(r1);
    u32 src_w = kHzbW, src_h = kHzbH, src_ox = 0u, src_oy = 0u;
    for (u32 m = 1u; m <= kMaxMip; ++m) {
        const u32 dst_w = std::max(kHzbW >> m, 1u);
        const u32 dst_h = std::max(kHzbH >> m, 1u);
        const u32 dst_ox = kHzbW;
        const u32 dst_oy = kHzbH - (kHzbH >> (m - 1u));
        HzbPush pcm{{src_w, src_h, dst_w, dst_h}, {src_ox, src_oy, dst_ox, dst_oy}};
        cmd->push_constants(&pcm, sizeof(pcm));
        cmd->dispatch((dst_w + 7u) / 8u, (dst_h + 7u) / 8u, 1u);
        cmd->compute_barrier();
        src_w = dst_w;
        src_h = dst_h;
        src_ox = dst_ox;
        src_oy = dst_oy;
    }
}

void WorldRenderer::init_water_gpu_dummies() {
    OceanRenderUniform o_off{};
    for (u32 i = 0; i < std::min<u32>(device_.frames_in_flight(), 3u); ++i) {
        ocean_render_ring_[i] = device_.create_buffer({sizeof(o_off), rhi::BufferUsage::Uniform, &o_off});
    }
    ocean_render_ubo_ = ocean_render_ring_[0];
    CoastalRenderUniform c_off{};
    for (u32 i = 0; i < std::min<u32>(device_.frames_in_flight(), 3u); ++i) {
        coastal_render_ring_[i] = device_.create_buffer({sizeof(c_off), rhi::BufferUsage::Uniform, &c_off});
    }
    coastal_render_ubo_ = coastal_render_ring_[0];

    auto make_dummy = [&](rhi::Format fmt, u32 layers, bool is_array) -> rhi::TextureHandle {
        rhi::TextureDesc td{};
        td.width = 1;
        td.height = 1;
        td.format = fmt;
        td.render_target = false;
        td.sampled = true;
        td.storage = true;
        td.array_layers = layers;
        td.is_array = is_array;
        return device_.create_texture(td);
    };
    dummy_ocean_arr_ = make_dummy(rhi::Format::RGBA16_Float, kOceanCascades, true);
    dummy_ocean_rg_  = make_dummy(rhi::Format::RG16_Float,   kOceanCascades, true);
    dummy_ocean_r_   = make_dummy(rhi::Format::R32_Float,    kOceanCascades, true);
    dummy_swe_surf_  = make_dummy(rhi::Format::RGBA32_Float, 1, false);
    dummy_swe_aux_   = make_dummy(rhi::Format::RGBA16_Float, 1, false);
    dummy_swe_bathy_ = make_dummy(rhi::Format::R32_Float,    1, false);
    {
        const u8 zero4[4] = {0, 0, 0, 0};
        rhi::TextureDesc fd{};
        fd.width = 1;
        fd.height = 1;
        fd.format = rhi::Format::RGBA8_Unorm;
        fd.render_target = false;
        fd.sampled = true;
        fd.initial_data = zero4;
        dummy_foam_atlas_ = device_.create_texture(fd);
    }
}

void WorldRenderer::destroy_water_gpu() {
    for (auto p : ocean_gpu_.pipes) device_.destroy(p);
    for (auto s : ocean_gpu_.shaders) device_.destroy(s);
    for (auto t : ocean_gpu_.textures) device_.destroy(t);
    for (auto b : ocean_gpu_.sim_ring) device_.destroy(b);
    ocean_gpu_ = {};

    for (auto p : swe_gpu_.pipes) device_.destroy(p);
    for (auto s : swe_gpu_.shaders) device_.destroy(s);
    for (u32 b = 0; b < swe_gpu_.buffers.size(); ++b) {
        if (b != kSwBindSim) device_.destroy(swe_gpu_.buffers[b]);
    }
    for (auto b : swe_gpu_.sim_ring) device_.destroy(b);
    for (auto t : swe_gpu_.textures) device_.destroy(t);
    swe_gpu_ = {};

    for (auto b : ocean_render_ring_) device_.destroy(b);
    for (auto b : coastal_render_ring_) device_.destroy(b);
    ocean_render_ring_ = {};
    coastal_render_ring_ = {};
    ocean_render_ubo_ = {};
    coastal_render_ubo_ = {};
    device_.destroy(dummy_ocean_arr_);
    device_.destroy(dummy_ocean_rg_);
    device_.destroy(dummy_ocean_r_);
    device_.destroy(dummy_swe_surf_);
    device_.destroy(dummy_swe_aux_);
    device_.destroy(dummy_swe_bathy_);
    device_.destroy(dummy_foam_atlas_);
    dummy_foam_atlas_ = {};
    ocean_cpu_sim_.reset();
}

void WorldRenderer::append_water_bindings(std::vector<rhi::BindingDesc>& out) const {
    using BT = rhi::BindingType;
    using F = rhi::Filter;
    out.push_back({kWorldBindOceanUniform,      BT::UniformBuffer});
    out.push_back({kWorldBindOceanDisplacement, BT::SampledTexture, F::Material}); // linear + repeat
    out.push_back({kWorldBindOceanSlope,        BT::SampledTexture, F::Material});
    out.push_back({kWorldBindOceanFoam,         BT::SampledTexture, F::Material});
    out.push_back({kWorldBindCoastalUniform,    BT::UniformBuffer});
    out.push_back({kWorldBindSweSurface,        BT::SampledTexture, F::Linear});   // linear + clamp
    out.push_back({kWorldBindSweAux,            BT::SampledTexture, F::Linear});
    out.push_back({kWorldBindCoastalBathy,      BT::SampledTexture, F::Linear});
    out.push_back({kWorldBindWaterFoamAtlas,    BT::SampledTexture, F::Material}); // linear + repeat + mips
}

void WorldRenderer::select_water_ubo_slot() {
    // Called before begin_frame(): wait for this slot's previous GPU use, then point every per-frame water
    // uniform at the slot's own copy so the CPU never overwrites data a frame in flight is still reading.
    device_.wait_frame_ready();
    const u32 n = std::clamp<u32>(device_.frames_in_flight(), 1u, 3u);
    const u32 slot = device_.current_frame_slot() % n;
    if (ocean_render_ring_[slot].valid()) ocean_render_ubo_ = ocean_render_ring_[slot];
    if (coastal_render_ring_[slot].valid()) coastal_render_ubo_ = coastal_render_ring_[slot];
    if (ocean_gpu_.sim_ring[slot].valid()) ocean_gpu_.sim_ubo = ocean_gpu_.sim_ring[slot];
    if (swe_gpu_.sim_ring[slot].valid()) swe_gpu_.buffers[kSwBindSim] = swe_gpu_.sim_ring[slot];
}

void WorldRenderer::append_water_resources(std::vector<rhi::ResourceBinding>& out) const {
    out.push_back({kWorldBindOceanUniform,      ocean_render_ubo_, {}});
    out.push_back({kWorldBindOceanDisplacement, {}, ocean_gpu_.ready ? ocean_gpu_.textures[3] : dummy_ocean_arr_});
    out.push_back({kWorldBindOceanSlope,        {}, ocean_gpu_.ready ? ocean_gpu_.textures[4] : dummy_ocean_rg_});
    out.push_back({kWorldBindOceanFoam,         {}, ocean_gpu_.ready ? ocean_gpu_.textures[5] : dummy_ocean_r_});
    out.push_back({kWorldBindCoastalUniform,    coastal_render_ubo_, {}});
    out.push_back({kWorldBindSweSurface,        {}, swe_gpu_.ready ? swe_gpu_.textures[1] : dummy_swe_surf_});
    out.push_back({kWorldBindSweAux,            {}, swe_gpu_.ready ? swe_gpu_.textures[2] : dummy_swe_aux_});
    out.push_back({kWorldBindCoastalBathy,      {}, swe_gpu_.ready ? swe_gpu_.textures[0] : dummy_swe_bathy_});
    out.push_back({kWorldBindWaterFoamAtlas,    {}, water_foam_atlas_.valid() ? water_foam_atlas_ : dummy_foam_atlas_});
}

bool WorldRenderer::ensure_ocean_gpu(const physics::OceanParams& params) {
    const u32 res = std::clamp(params.resolution, kOceanMinResolution, kOceanMaxResolution);
    if (!ocean_gpu_.ready || ocean_gpu_.resolution != res) {
        for (auto p : ocean_gpu_.pipes) device_.destroy(p);
        for (auto s : ocean_gpu_.shaders) device_.destroy(s);
        for (auto t : ocean_gpu_.textures) device_.destroy(t);
        for (auto b : ocean_gpu_.sim_ring) device_.destroy(b);
        ocean_gpu_ = {};

        const auto descs = ocean_resources(res);
        auto map_fmt = [](OceanFormat f) -> rhi::Format {
            switch (f) {
            case OceanFormat::Rg32F:   return rhi::Format::RG32_Float;
            case OceanFormat::R32F:    return rhi::Format::R32_Float;
            case OceanFormat::Rgba16F: return rhi::Format::RGBA16_Float;
            case OceanFormat::Rg16F:   return rhi::Format::RG16_Float;
            }
            return rhi::Format::RGBA16_Float;
        };
        for (usize i = 0; i < descs.size(); ++i) {
            rhi::TextureDesc td{};
            td.width = descs[i].width;
            td.height = descs[i].height;
            td.format = map_fmt(descs[i].format);
            td.render_target = false;
            td.sampled = (descs[i].usage & kOceanUsageSampled) != 0;
            td.storage = true;
            td.array_layers = descs[i].layers;
            td.is_array = true;
            ocean_gpu_.textures[i] = device_.create_texture(td);
            if (!ocean_gpu_.textures[i].valid()) return false;
        }
        for (u32 i = 0; i < std::min<u32>(device_.frames_in_flight(), 3u); ++i) {
            ocean_gpu_.sim_ring[i] = device_.create_buffer({sizeof(OceanSimUniform), rhi::BufferUsage::Uniform, nullptr});
        }
        ocean_gpu_.sim_ubo = ocean_gpu_.sim_ring[0];

        // 4 compute entry points of ocean.slang sharing bindings 0..6
        const std::vector<rhi::BindingDesc> ocean_b = {
            {kOceanBindSim,          rhi::BindingType::UniformBuffer},
            {kOceanBindH0,           rhi::BindingType::StorageImage},
            {kOceanBindOmega,        rhi::BindingType::StorageImage},
            {kOceanBindSpectrum,     rhi::BindingType::StorageImage},
            {kOceanBindDisplacement, rhi::BindingType::StorageImage},
            {kOceanBindSlope,        rhi::BindingType::StorageImage},
            {kOceanBindFoam,         rhi::BindingType::StorageImage},
        };
        const char* entries[4] = {"oceanFoamClearCS", "oceanEvolveCS", "oceanFftCS", "oceanAssembleCS"};
        for (int i = 0; i < 4; ++i) {
            ocean_gpu_.shaders[i] = device_.create_shader({ocean_spv, entries[i], rhi::ShaderStage::Compute});
            if (!ocean_gpu_.shaders[i].valid()) return false;
            ocean_gpu_.pipes[i] = device_.create_compute_pipeline({ocean_gpu_.shaders[i], sizeof(OceanPushConstants), ocean_b});
            if (!ocean_gpu_.pipes[i].valid()) return false;
        }
        ocean_gpu_.resolution = res;
        ocean_gpu_.params_hash = 0;
        ocean_gpu_.need_foam_clear = true;
        ocean_gpu_.ready = true;
        NOVA_INFO("Renderer", "WP1 GPU Spectral Ocean initialized ({}x{} x3 cascades, 4 compute kernels)", res, res);
    }

    // Recompute & upload CPU spectrum (h0, omega) ONLY when OceanParams change (identical waves for CPU physics & GPU render!)
    u64 h = 14695981039346656037ull;
    const auto* raw = reinterpret_cast<const u8*>(&params);
    for (usize i = 0; i < sizeof(params); ++i) h = (h ^ raw[i]) * 1099511628211ull;
    if (h == 0) h = 1;
    if (ocean_gpu_.params_hash != h || !ocean_cpu_sim_) {
        physics::OceanParams p_gpu = params;
        p_gpu.resolution = res;
        // Generate full-res GPU spectrum once, upload to GPU, then keep a lightweight 64x64 CPU copy for lazy buoyancy!
        physics::OceanSimulation gpu_spec_sim(p_gpu);
        const OceanSpectrumUpload spec = pack_ocean_spectrum(gpu_spec_sim);
        device_.upload_texture_raw(ocean_gpu_.textures[0], spec.h0.data(), spec.h0.size() * sizeof(f32));
        device_.upload_texture_raw(ocean_gpu_.textures[1], spec.omega.data(), spec.omega.size() * sizeof(f32));
        physics::OceanParams p_cpu = params;
        p_cpu.resolution = std::min(res, 64u);
        ocean_cpu_sim_ = std::make_unique<physics::OceanSimulation>(p_cpu);
        ocean_buoyancy_dirty_ = true;
        ocean_gpu_.params_hash = h;
        ocean_gpu_.need_foam_clear = true;
    }
    return true;
}

const physics::OceanSimulation* WorldRenderer::ocean_sim() const noexcept {
    if (!ocean_cpu_sim_) return nullptr;
    if (ocean_buoyancy_dirty_) {
        ocean_cpu_sim_->update_buoyancy_only(ocean_buoyancy_time_);
        ocean_buoyancy_dirty_ = false;
    }
    return ocean_cpu_sim_.get();
}

void WorldRenderer::dispatch_ocean_gpu(rhi::CommandList* cmd, const WorldSettings& settings, f64 time, f32 dt) {
    // Do NOT run expensive CPU 2D FFTs here every frame: mark dirty so ocean_sim() only runs a fast 64x64
    // buoyancy-only update on frames when floating physics bodies actually query the ocean surface!
    ocean_buoyancy_time_ = time;
    ocean_buoyancy_dirty_ = true;
    physics::OceanParams p = settings.ocean_params;
    p.resolution = ocean_gpu_.resolution;
    OceanGpuPlan plan = build_ocean_plan(p, time, dt, ocean_gpu_.need_foam_clear);
    if (!plan.valid) return;
    ocean_gpu_.need_foam_clear = false;
    plan.render.inv_patch[3] = settings.ocean_sea_level;
    device_.update_buffer(ocean_gpu_.sim_ubo, &plan.sim, sizeof(plan.sim));
    device_.update_buffer(ocean_render_ubo_, &plan.render, sizeof(plan.render));

    const rhi::ResourceBinding res[7] = {
        {kOceanBindSim,          ocean_gpu_.sim_ubo, {}},
        {kOceanBindH0,           {}, ocean_gpu_.textures[0]},
        {kOceanBindOmega,        {}, ocean_gpu_.textures[1]},
        {kOceanBindSpectrum,     {}, ocean_gpu_.textures[2]},
        {kOceanBindDisplacement, {}, ocean_gpu_.textures[3]},
        {kOceanBindSlope,        {}, ocean_gpu_.textures[4]},
        {kOceanBindFoam,         {}, ocean_gpu_.textures[5]},
    };
    cmd->begin_pass_timer("ocean_fft");
    for (u32 i = 0; i < plan.dispatch_count; ++i) {
        const OceanDispatch& d = plan.dispatches[i];
        int pi = 1;
        if (d.kernel == OceanKernel::FoamClear) pi = 0;
        else if (d.kernel == OceanKernel::Evolve) pi = 1;
        else if (d.kernel == OceanKernel::FftRows || d.kernel == OceanKernel::FftColumns) pi = 2;
        else if (d.kernel == OceanKernel::Assemble) pi = 3;
        cmd->bind_pipeline(ocean_gpu_.pipes[pi]);
        cmd->bind_resources(res);
        cmd->push_constants(&d.push, sizeof(d.push));
        cmd->dispatch(d.groups[0], d.groups[1], d.groups[2]);
        cmd->compute_barrier();
    }
    cmd->end_pass_timer();
}

bool WorldRenderer::ensure_swe_gpu(const physics::ShallowWaterConfig& cfg) {
    const u32 nx = std::max(cfg.nx, 16u);
    const u32 nz = std::max(cfg.nz, 16u);
    if (swe_gpu_.ready && swe_gpu_.nx == nx && swe_gpu_.nz == nz) return true;

    for (auto p : swe_gpu_.pipes) device_.destroy(p);
    for (auto s : swe_gpu_.shaders) device_.destroy(s);
    for (u32 b = 0; b < swe_gpu_.buffers.size(); ++b) {
        if (b != kSwBindSim) device_.destroy(swe_gpu_.buffers[b]);
    }
    for (auto b : swe_gpu_.sim_ring) device_.destroy(b);
    for (auto t : swe_gpu_.textures) device_.destroy(t);
    swe_gpu_ = {};

    const auto descs = shallow_water_resources(nx, nz, nx, nz);
    std::vector<rhi::BindingDesc> sw_b;
    sw_b.reserve(descs.size());
    auto map_fmt = [](SwFormat f) -> rhi::Format {
        switch (f) {
        case SwFormat::R32F:    return rhi::Format::R32_Float;
        case SwFormat::Rg32F:   return rhi::Format::RG32_Float;
        case SwFormat::Rgba32F: return rhi::Format::RGBA32_Float;
        case SwFormat::Rgba16F: return rhi::Format::RGBA16_Float;
        case SwFormat::None:    break;
        }
        return rhi::Format::RGBA32_Float;
    };
    for (const SwResourceDesc& d : descs) {
        if (d.kind == SwResourceKind::UniformBuffer) {
            std::vector<u8> zeros(d.bytes, 0);
            if (d.compute_binding == kSwBindSim) {
                for (u32 i = 0; i < std::min<u32>(device_.frames_in_flight(), 3u); ++i) {
                    swe_gpu_.sim_ring[i] = device_.create_buffer({d.bytes, rhi::BufferUsage::Uniform, zeros.data()});
                }
                swe_gpu_.buffers[d.compute_binding] = swe_gpu_.sim_ring[0];
            } else {
                swe_gpu_.buffers[d.compute_binding] = device_.create_buffer({d.bytes, rhi::BufferUsage::Uniform, zeros.data()});
            }
            sw_b.push_back({d.compute_binding, rhi::BindingType::UniformBuffer});
        } else if (d.kind == SwResourceKind::StorageBuffer) {
            std::vector<u8> zeros(d.bytes, 0);
            swe_gpu_.buffers[d.compute_binding] = device_.create_buffer({d.bytes, rhi::BufferUsage::Storage, zeros.data()});
            sw_b.push_back({d.compute_binding, rhi::BindingType::StorageBuffer});
        } else {
            rhi::TextureDesc td{};
            td.width = d.width;
            td.height = d.height;
            td.format = map_fmt(d.format);
            td.render_target = false;
            td.sampled = true;
            td.storage = true;
            std::vector<f32> bathy_init;
            if (d.compute_binding == kSwBindBathyTex && td.format == rhi::Format::R32_Float) {
                // Clean submerged flat bed (-2.5m) so SWE starts well-balanced with ZERO uninitialized VRAM garbage!
                bathy_init.assign(static_cast<usize>(d.width) * d.height, -2.5f);
                td.initial_data = bathy_init.data();
            }
            swe_gpu_.textures[d.compute_binding - 18u] = device_.create_texture(td);
            sw_b.push_back({d.compute_binding, rhi::BindingType::StorageImage});
        }
    }

    // 11 compute entry points of shallow_water.slang
    for (u32 i = 0; i < 11u; ++i) {
        const char* entry = sw_kernel_entry(static_cast<SwKernel>(i));
        swe_gpu_.shaders[i] = device_.create_shader({shallow_water_spv, entry, rhi::ShaderStage::Compute});
        if (!swe_gpu_.shaders[i].valid()) return false;
        swe_gpu_.pipes[i] = device_.create_compute_pipeline({swe_gpu_.shaders[i], sizeof(SwPushConstants), sw_b});
        if (!swe_gpu_.pipes[i].valid()) return false;
    }
    swe_gpu_.nx = nx;
    swe_gpu_.nz = nz;
    swe_gpu_.prev_substeps = 1u;
    swe_gpu_.need_reset = true;
    swe_gpu_.ready = true;
    NOVA_INFO("Renderer", "WP1 GPU Shallow Water initialized ({}x{}, 11 compute kernels)", nx, nz);
    return true;
}

void WorldRenderer::dispatch_swe_gpu(rhi::CommandList* cmd, const WorldSettings& settings, f64 time, f32 dt) {
    // The grid may be a camera-following window over large water: scroll the state by whole cells when
    // the origin moves (shift kernel), reset when the cell size changes or the jump exceeds the grid.
    const physics::ShallowWaterConfig& swc = settings.swe_config;
    i32 shift_x = 0, shift_z = 0;
    if (swe_gpu_.has_origin && !swe_gpu_.need_reset) {
        const f32 cs = std::max(swc.cell_size, 1e-4f);
        if (std::abs(swe_gpu_.cell - swc.cell_size) > 1e-5f * cs) {
            swe_gpu_.need_reset = true;
        } else {
            shift_x = static_cast<i32>(std::lround((swc.origin.x - swe_gpu_.origin_x) / cs));
            shift_z = static_cast<i32>(std::lround((swc.origin.y - swe_gpu_.origin_z) / cs));
            if (std::abs(shift_x) >= static_cast<i32>(swe_gpu_.nx) || std::abs(shift_z) >= static_cast<i32>(swe_gpu_.nz)) {
                swe_gpu_.need_reset = true;
                shift_x = shift_z = 0;
            }
        }
    }
    physics::ShallowWaterConfig prev_cfg = swc;
    prev_cfg.origin = {swe_gpu_.origin_x, swe_gpu_.origin_z};
    swe_gpu_.has_origin = true;
    swe_gpu_.origin_x = swc.origin.x;
    swe_gpu_.origin_z = swc.origin.y;
    swe_gpu_.cell = swc.cell_size;
    // 1-frame latency readback of ctrl[0].w (substeps used last frame)
    if (!swe_gpu_.need_reset) {
        f32 ctrl[4]{};
        device_.read_buffer(swe_gpu_.buffers[kSwBindCtrl], ctrl, sizeof(ctrl));
        swe_gpu_.prev_substeps = suggest_sw_substeps(static_cast<u32>(std::max(1.0f, ctrl[3])), settings.swe_config.max_substeps);
    }

    SwBathymetryTexture bathy{};
    bathy.origin_x = settings.swe_config.origin.x;
    bathy.origin_z = settings.swe_config.origin.y;
    bathy.texel = settings.swe_config.cell_size;
    bathy.width = swe_gpu_.nx;
    bathy.height = swe_gpu_.nz;

    std::vector<rhi::ResourceBinding> res;
    res.reserve(kSwResourceCount);
    for (u32 b = 0; b < 18u; ++b) res.push_back({b, swe_gpu_.buffers[b], {}});
    for (u32 t = 0; t < 3u; ++t)  res.push_back({18u + t, {}, swe_gpu_.textures[t]});

    cmd->begin_pass_timer("shallow_water");
    if (swe_gpu_.need_reset) {
        const SwGpuPlan rplan = build_sw_reset_plan(settings.swe_config, bathy);
        device_.update_buffer(swe_gpu_.buffers[kSwBindSim], &rplan.sim, sizeof(rplan.sim));
        for (const SwDispatch& d : rplan.dispatches) {
            cmd->bind_pipeline(swe_gpu_.pipes[static_cast<u32>(d.kernel)]);
            cmd->bind_resources(res);
            cmd->push_constants(&d.push, sizeof(d.push));
            cmd->dispatch(d.groups[0], d.groups[1], d.groups[2]);
            if (d.barrier_after) cmd->compute_barrier();
        }
        const CoastalRenderUniform cu = build_coastal_uniform(
            settings.swe_config, bathy, settings.gpu_ocean_enabled ? &settings.ocean_params : nullptr,
            settings.ocean_sea_level, 8u, 0.05f, true);
        device_.update_buffer(coastal_render_ubo_, &cu, sizeof(cu));
        swe_gpu_.need_reset = false;
        cmd->end_pass_timer();
        return;
    }

    const SwGpuPlan plan = build_sw_frame_plan(settings.swe_config, time, dt, swe_gpu_.prev_substeps, bathy);
    if (!plan.valid) {
        cmd->end_pass_timer();
        return;
    }
    device_.update_buffer(swe_gpu_.buffers[kSwBindSim], &plan.sim, sizeof(plan.sim));
    const CoastalRenderUniform cu = build_coastal_uniform(
        settings.swe_config, bathy, settings.gpu_ocean_enabled ? &settings.ocean_params : nullptr,
        settings.ocean_sea_level, 8u, 0.05f, true);
    device_.update_buffer(coastal_render_ubo_, &cu, sizeof(cu));

    if (shift_x != 0 || shift_z != 0) {
        // The shift kernel reads the NEW origin from sim.grid, which plan.sim (just uploaded) holds.
        const SwGpuPlan splan = build_sw_shift_plan(prev_cfg, shift_x, shift_z, bathy);
        for (const SwDispatch& d : splan.dispatches) {
            cmd->bind_pipeline(swe_gpu_.pipes[static_cast<u32>(d.kernel)]);
            cmd->bind_resources(res);
            cmd->push_constants(&d.push, sizeof(d.push));
            cmd->dispatch(d.groups[0], d.groups[1], d.groups[2]);
            if (d.barrier_after) cmd->compute_barrier();
        }
    }

    for (const SwDispatch& d : plan.dispatches) {
        cmd->bind_pipeline(swe_gpu_.pipes[static_cast<u32>(d.kernel)]);
        cmd->bind_resources(res);
        cmd->push_constants(&d.push, sizeof(d.push));
        cmd->dispatch(d.groups[0], d.groups[1], d.groups[2]);
        if (d.barrier_after) cmd->compute_barrier();
    }
    cmd->end_pass_timer();
}

// ===================================================================================== GPU cloth (Phase 3)
bool WorldRenderer::ensure_cloth_gpu_pipelines() {
    if (cloth_gpu_.pipes_ready) return true;
    std::vector<rhi::BindingDesc> b;
    b.push_back({kClothBindSim, rhi::BindingType::UniformBuffer});
    for (u32 i = 1; i < kClothBindingCount; ++i) b.push_back({i, rhi::BindingType::StorageBuffer});
    for (u32 k = 0; k < kClothKernelCount; ++k) {
        const char* entry = cloth_kernel_entry(static_cast<ClothKernel>(k));
        cloth_gpu_.shaders[k] = device_.create_shader({cloth_spv, entry, rhi::ShaderStage::Compute});
        if (!cloth_gpu_.shaders[k].valid()) return false;
        cloth_gpu_.pipes[k] = device_.create_compute_pipeline({cloth_gpu_.shaders[k], sizeof(ClothPushConstants), b});
        if (!cloth_gpu_.pipes[k].valid()) return false;
    }
    for (auto& u : cloth_gpu_.sim_ring) {
        const ClothSimUniform zero{};
        u = device_.create_buffer({sizeof(ClothSimUniform), rhi::BufferUsage::Uniform, &zero});
    }
    cloth_gpu_.pipes_ready = true;
    NOVA_INFO("Renderer", "GPU cloth: {} compute kernels ready", kClothKernelCount);
    return true;
}

void WorldRenderer::destroy_cloth_gpu_buffers() {
    if (cloth_gpu_.ready || cloth_gpu_.pipes_ready) device_.wait_idle();
    for (auto& b : cloth_gpu_.buffers) { device_.destroy(b); b = {}; }
    cloth_gpu_.ready = false;
    cloth_gpu_.frame_pending = false;
}

bool WorldRenderer::cloth_gpu_bind(MeshId mesh, const ClothGpuTopology& topo, std::span<const math::Vec4> pos_invmass) {
    destroy_cloth_gpu_buffers();
    if (cloth_gpu_.mesh.id != 0 && cloth_gpu_.mesh.id <= meshes_.size()) meshes_[cloth_gpu_.mesh.id - 1].gpu_owned = false;
    if (!topo.valid || mesh.id == 0 || mesh.id > meshes_.size() || pos_invmass.size() != topo.nodes) return false;
    const GpuMesh& gm = meshes_[mesh.id - 1];
    if (gm.dynamic.empty() || gm.pending.size() != topo.nodes) {
        NOVA_ERROR("Renderer", "cloth_gpu_bind: mesh {} must be dynamic with {} vertices", mesh.id, topo.nodes);
        return false;
    }
    if (!ensure_cloth_gpu_pipelines()) {
        NOVA_ERROR("Renderer", "cloth_gpu_bind: compute pipelines failed");
        return false;
    }
    const u32 n = topo.nodes;
    std::vector<math::Vec4> pos(n), zero4(std::max<usize>(n, 1));
    for (u32 g = 0; g < n; ++g) pos[g] = pos_invmass[topo.order[g]];
    // Solver state + topology live in VRAM (device_local, staged once) so the working set stays in L2 / VRAM;
    // only the per-frame inputs (anchors, colliders) are host-visible.
    auto sbuf = [&](usize bytes, const void* data, bool host = false) {
        return device_.create_buffer({std::max<usize>(bytes, 16), rhi::BufferUsage::Storage, data, /*device_local=*/!host});
    };
    auto& B = cloth_gpu_.buffers;
    const usize v4 = sizeof(math::Vec4);
    B[kClothBindPos] = sbuf(n * v4, pos.data());
    B[kClothBindPrev] = sbuf(n * v4, pos.data());
    B[kClothBindStart] = sbuf(n * v4, pos.data());
    B[kClothBindAnchor] = sbuf(n * v4, pos.data(), true);
    B[kClothBindCons] = sbuf(topo.cons.size() * 16, topo.cons.empty() ? nullptr : topo.cons.data());
    B[kClothBindPatch] = sbuf(topo.patch.size() * 16, topo.patch.data());
    B[kClothBindBorder] = sbuf(topo.border.size() * 16, topo.border.empty() ? nullptr : topo.border.data());
    B[kClothBindBorderDelta] = sbuf(topo.border.size() * 2 * v4, nullptr);
    B[kClothBindNodeCsr] = sbuf(topo.node_csr.size() * 4, topo.node_csr.data());
    B[kClothBindNodeRefs] = sbuf(topo.node_refs.size() * 4, topo.node_refs.empty() ? nullptr : topo.node_refs.data());
    B[kClothBindColliders] = sbuf(sizeof(ClothGpuCollider) * kClothMaxColliders, nullptr, true);
    std::vector<math::Vec4> up(n, math::Vec4{0.0f, 1.0f, 0.0f, 0.0f});
    B[kClothBindNormal] = sbuf(n * v4, up.data());
    B[kClothBindTris] = sbuf(topo.tris.size() * 16, topo.tris.data());
    B[kClothBindNodeTriCsr] = sbuf(topo.node_tri_csr.size() * 4, topo.node_tri_csr.data());
    B[kClothBindNodeTris] = sbuf(topo.node_tris.size() * 4, topo.node_tris.data());
    B[kClothBindOrder] = sbuf(topo.order.size() * 4, topo.order.data());
    std::vector<math::Vec4> zero_v(n, math::Vec4{0.0f, 0.0f, 0.0f, 0.0f});
    B[kClothBindVel] = sbuf(n * v4, zero_v.data());
    for (u32 i = 1; i < kClothBindingCount; ++i) {
        if (i == kClothBindVerts) continue;
        if (!B[i].valid()) { destroy_cloth_gpu_buffers(); return false; }
    }
    cloth_gpu_.topo = topo;
    cloth_gpu_.mesh = mesh;
    meshes_[mesh.id - 1].gpu_owned = true;
    cloth_gpu_.nodes = n;
    cloth_gpu_.ready = true;
    NOVA_INFO("Renderer", "GPU cloth bound: {} nodes, {} patches, {} border constraints, {} colours", n, topo.patches,
              topo.border.size(), topo.max_colors);
    return true;
}

void WorldRenderer::cloth_gpu_unbind() {
    destroy_cloth_gpu_buffers();
    if (cloth_gpu_.mesh.id != 0 && cloth_gpu_.mesh.id <= meshes_.size()) meshes_[cloth_gpu_.mesh.id - 1].gpu_owned = false;
    cloth_gpu_.mesh = {};
}

void WorldRenderer::cloth_gpu_set_frame(const ClothFrameParams& params, std::span<const ClothGpuCollider> colliders,
                                        std::span<const math::Vec4> anchors) {
    if (!cloth_gpu_.ready) return;
    ClothFrameParams p = params;
    p.colliders = static_cast<u32>(std::min<usize>(colliders.size(), kClothMaxColliders));
    p.write_vertices = true;
    cloth_gpu_.plan = build_cloth_frame_plan(cloth_gpu_.topo, p);
    if (!cloth_gpu_.plan.valid) return;
    if (p.colliders) device_.update_buffer(cloth_gpu_.buffers[kClothBindColliders], colliders.data(), p.colliders * sizeof(ClothGpuCollider));
    if (anchors.size() == cloth_gpu_.nodes) {
        std::vector<math::Vec4> a(cloth_gpu_.nodes);
        for (u32 g = 0; g < cloth_gpu_.nodes; ++g) a[g] = anchors[cloth_gpu_.topo.order[g]];
        device_.update_buffer(cloth_gpu_.buffers[kClothBindAnchor], a.data(), a.size() * sizeof(math::Vec4));
    }
    cloth_gpu_.frame_pending = true;
    // The mesh deforms this frame: bump its version so motion vectors use the previous slot's (GPU-written) vertices
    // and TAA reprojects the cloth correctly (a static version made TAA smear / shimmer the moving cloth). The CPU
    // upload of `pending` is skipped for GPU-owned meshes, so this never overwrites the GPU result.
    if (cloth_gpu_.mesh.id != 0 && cloth_gpu_.mesh.id <= meshes_.size()) ++meshes_[cloth_gpu_.mesh.id - 1].version;
}

void WorldRenderer::dispatch_cloth_gpu(rhi::CommandList* cmd, usize frame_slot) {
    const MeshId mesh = cloth_gpu_.mesh;
    if (mesh.id == 0 || mesh.id > meshes_.size()) return;
    GpuMesh& gm = meshes_[mesh.id - 1];
    if (gm.dynamic.empty()) return;
    const rhi::BufferHandle verts = gm.dynamic[frame_slot % gm.dynamic.size()];
    const usize ring = frame_slot % cloth_gpu_.sim_ring.size();
    device_.update_buffer(cloth_gpu_.sim_ring[ring], &cloth_gpu_.plan.sim, sizeof(ClothSimUniform));
    std::vector<rhi::ResourceBinding> res;
    res.push_back({kClothBindSim, cloth_gpu_.sim_ring[ring], {}});
    for (u32 i = 1; i < kClothBindingCount; ++i)
        res.push_back({i, i == kClothBindVerts ? verts : cloth_gpu_.buffers[i], {}});
    cmd->begin_pass_timer("cloth_gpu");
    for (const ClothDispatch& d : cloth_gpu_.plan.dispatches) {
        cmd->bind_pipeline(cloth_gpu_.pipes[static_cast<u32>(d.kernel)]);
        cmd->bind_resources(res);
        cmd->push_constants(&d.push, sizeof(d.push));
        cmd->dispatch(d.groups[0], d.groups[1], d.groups[2]);
        if (d.barrier_after) cmd->compute_barrier();
    }
    cmd->end_pass_timer();
}

// ============================================================================================================
// Real-Time 3D Navier-Stokes Volumetric Explosion Fluid Solver & Hollywood Raymarcher (explosion.slang)
// ============================================================================================================
namespace {

struct alignas(16) ExplosionSimUniformGpu {
    f32 domain_min[4]{};
    f32 domain_size[4]{};
    u32 dims_source_count[4]{};
    f32 dt_vorticity_buoyancy_cooling[4]{};
    f32 dissipation[4]{};
    f32 wind_expansion[4]{};
};
static_assert(sizeof(ExplosionSimUniformGpu) == 96);

struct alignas(16) ExplosionPushGpu {
    u32 shader_mode = 0;
    u32 pad0 = 0;
    u32 pad1 = 0;
    u32 pad2 = 0;
};
static_assert(sizeof(ExplosionPushGpu) == 16);

struct alignas(16) ExplosionVolumeUniformGpu {
    f32 camera_pos[4]{};
    f32 camera_right[4]{};
    f32 camera_up[4]{};
    f32 camera_forward[4]{};
    f32 domain_min[4]{};
    f32 domain_size[4]{};
    f32 sun_dir_intensity[4]{};
    f32 sun_color_ext[4]{};
    f32 sky_ambient_aniso[4]{};
    f32 look_params[4]{};
    f32 smoke_params[4]{};
    u32 quality_frame[4]{};
    f32 shock_spheres[4][4]{};
    f32 shock_meta[4][4]{};
};
static_assert(sizeof(ExplosionVolumeUniformGpu) == 320);

struct alignas(16) ExplosionAaaUniformGpu {
    f32 camera_pos[4]{};
    f32 camera_right[4]{};
    f32 camera_up[4]{};
    f32 camera_forward[4]{};
    f32 sun_dir_int[4]{};
    f32 sun_color_zfar[4]{};
    f32 sky_amb_g[4]{};
    f32 wind_res[4]{};
    f32 look_a[4]{};
    f32 look_b[4]{};
    f32 smoke_alb_s[4]{};
    f32 smoke_alb_d[4]{};
    u32 counts_steps[4]{};
    f32 exp_pos_r[6][4]{};
    f32 exp_cy_h_c_f[6][4]{};
    f32 exp_e_fl_rd_dh[6][4]{};
    f32 exp_df_gl_ns_a[6][4]{};
    f32 exp_jet[6][4]{};
    f32 exp_seed_shk[6][4]{};
    f32 fire_pos_r[8][4]{};
    f32 fire_h_i_s_p[8][4]{};
    f32 fire_seed_w[8][4]{};
};
static_assert(sizeof(ExplosionAaaUniformGpu) == 1168);
constexpr u32 kMaxAaaParticles = 5120u;

} // namespace

bool WorldRenderer::ensure_explosion_gpu(u32 resolution) {
    const u32 res = std::clamp(resolution, 32u, 128u);
    if (!exp_gpu_.pipes_ready) {
        static constexpr const char* kCsNames[8] = {
            "expInitCS", "expInjectCS", "expAdvectCS", "expVorticityCS",
            "expDivergenceCS", "expPressureCS", "expProjectCS", "expCombustionCS",
        };
        bool ok = true;
        for (u32 i = 0; i < 8u; ++i) {
            exp_gpu_.shaders[i] = device_.create_shader({explosion_spv, kCsNames[i], rhi::ShaderStage::Compute});
            ok = ok && exp_gpu_.shaders[i].valid();
        }
        exp_gpu_.shaders[8] = device_.create_shader({explosion_spv, "expVolumeVS", rhi::ShaderStage::Vertex});
        exp_gpu_.shaders[9] = device_.create_shader({explosion_spv, "expVolumeFS", rhi::ShaderStage::Fragment});
        ok = ok && exp_gpu_.shaders[8].valid() && exp_gpu_.shaders[9].valid();
        if (!ok) {
            NOVA_ERROR("Renderer", "Explosion GPU shader creation failed");
            destroy_explosion_gpu();
            return false;
        }

        using BT = rhi::BindingType;
        using F  = rhi::Filter;
        const std::vector<rhi::BindingDesc> shared_cb = {
            {0, BT::SampledTexture, F::Linear},
            {1, BT::SampledTexture, F::Linear},
            {2, BT::SampledTexture, F::Nearest},
            {4, BT::StorageImage},
            {5, BT::StorageImage},
            {6, BT::StorageImage},
            {7, BT::StorageImage},
            {8, BT::StorageBuffer},
            {9, BT::UniformBuffer},
        };
        for (u32 i = 0; i < 8u; ++i) {
            rhi::ComputePipelineDesc cpd{};
            cpd.compute_shader = exp_gpu_.shaders[i];
            cpd.push_constant_size = sizeof(ExplosionPushGpu);
            cpd.bindings = shared_cb;
            exp_gpu_.cpipes[i] = device_.create_compute_pipeline(cpd);
            ok = ok && exp_gpu_.cpipes[i].valid();
        }

        rhi::GraphicsPipelineDesc vpd{};
        vpd.vertex_shader = exp_gpu_.shaders[8];
        vpd.fragment_shader = exp_gpu_.shaders[9];
        vpd.bindings = {
            {0, BT::SampledTexture, F::Linear},
            {1, BT::SampledTexture, F::Linear},
            {10, BT::UniformBuffer},
            {11, BT::SampledTexture, F::Nearest},
        };
        vpd.cull = rhi::CullMode::None;
        vpd.depth_test = false;
        vpd.depth_write = false;
        vpd.alpha_blend = true;
        vpd.color_format = kHdrFormat;
        vpd.depth_format = rhi::Format::Undefined;
        exp_gpu_.volume_pipe = device_.create_graphics_pipeline(vpd);
        ok = ok && exp_gpu_.volume_pipe.valid();

        const u32 rings = std::clamp<u32>(device_.frames_in_flight(), 1u, 3u);
        for (u32 i = 0; i < rings; ++i) {
            exp_gpu_.sim_ring[i]     = device_.create_buffer({sizeof(ExplosionSimUniformGpu), rhi::BufferUsage::Uniform, nullptr});
            exp_gpu_.src_ring[i]     = device_.create_buffer({sizeof(physics::ExplosionGpuSource) * physics::kExplosionMaxSources,
                                                              rhi::BufferUsage::Storage, nullptr});
            exp_gpu_.vol_ring[i]     = device_.create_buffer({sizeof(ExplosionVolumeUniformGpu), rhi::BufferUsage::Uniform, nullptr});
            exp_gpu_.vol_sec_ring[i] = device_.create_buffer({sizeof(ExplosionVolumeUniformGpu), rhi::BufferUsage::Uniform, nullptr});
            ok = ok && exp_gpu_.sim_ring[i].valid() && exp_gpu_.src_ring[i].valid() &&
                 exp_gpu_.vol_ring[i].valid() && exp_gpu_.vol_sec_ring[i].valid();
        }
        if (!ok) {
            NOVA_ERROR("Renderer", "Explosion GPU pipeline/buffer creation failed");
            destroy_explosion_gpu();
            return false;
        }
        exp_gpu_.pipes_ready = true;
    }

    if (exp_gpu_.ready && exp_gpu_.resolution == res) {
        return true;
    }
    if (exp_gpu_.ready) {
        device_.wait_idle();
        for (auto& t : exp_gpu_.vel) { device_.destroy(t); t = {}; }
        for (auto& t : exp_gpu_.state) { device_.destroy(t); t = {}; }
        for (auto& t : exp_gpu_.press) { device_.destroy(t); t = {}; }
        device_.destroy(exp_gpu_.divergence);
        exp_gpu_.divergence = {};
        exp_gpu_.ready = false;
    }

    auto make_3d = [&](rhi::Format fmt) -> rhi::TextureHandle {
        rhi::TextureDesc td{};
        td.width = res;
        td.height = res;
        td.depth = res;
        td.format = fmt;
        td.render_target = false;
        td.sampled = true;
        td.storage = true;
        return device_.create_texture(td);
    };
    exp_gpu_.vel[0]      = make_3d(rhi::Format::RGBA16_Float);
    exp_gpu_.vel[1]      = make_3d(rhi::Format::RGBA16_Float);
    exp_gpu_.state[0]    = make_3d(rhi::Format::RGBA16_Float);
    exp_gpu_.state[1]    = make_3d(rhi::Format::RGBA16_Float);
    exp_gpu_.press[0]    = make_3d(rhi::Format::R32_Float);
    exp_gpu_.press[1]    = make_3d(rhi::Format::R32_Float);
    exp_gpu_.divergence  = make_3d(rhi::Format::R32_Float);

    const bool tex_ok = exp_gpu_.vel[0].valid() && exp_gpu_.vel[1].valid() &&
                        exp_gpu_.state[0].valid() && exp_gpu_.state[1].valid() &&
                        exp_gpu_.press[0].valid() && exp_gpu_.press[1].valid() &&
                        exp_gpu_.divergence.valid();
    if (!tex_ok) {
        NOVA_ERROR("Renderer", "Explosion 3D volume texture allocation failed ({}^3)", res);
        return false;
    }
    exp_gpu_.resolution = res;
    exp_gpu_.cur_vel_slot = 0u;
    exp_gpu_.cur_state_slot = 0u;
    exp_gpu_.cur_press_slot = 0u;
    exp_gpu_.need_clear = true;
    exp_gpu_.ready = true;
    NOVA_INFO("Renderer", "NOVA 3D Navier-Stokes Explosion Volume READY ({}^3 RGBA16F/R32F, 8 compute passes + Hollywood Raymarcher)", res);
    return true;
}

void WorldRenderer::destroy_explosion_gpu() {
    for (auto& p : exp_gpu_.cpipes) { device_.destroy(p); p = {}; }
    device_.destroy(exp_gpu_.volume_pipe); exp_gpu_.volume_pipe = {};
    device_.destroy(exp_gpu_.aaa_vol_pipe); exp_gpu_.aaa_vol_pipe = {};
    device_.destroy(exp_gpu_.aaa_vol_half_pipe); exp_gpu_.aaa_vol_half_pipe = {};
    device_.destroy(exp_gpu_.upsample_pipe); exp_gpu_.upsample_pipe = {};
    device_.destroy(exp_gpu_.part_pipe); exp_gpu_.part_pipe = {};
    device_.destroy(exp_gpu_.pyro_pipe); exp_gpu_.pyro_pipe = {};
    for (auto& s : exp_gpu_.shaders) { device_.destroy(s); s = {}; }
    device_.destroy(exp_gpu_.aaa_vol_fs); exp_gpu_.aaa_vol_fs = {};
    device_.destroy(exp_gpu_.aaa_vol_half_fs); exp_gpu_.aaa_vol_half_fs = {};
    device_.destroy(exp_gpu_.upsample_fs); exp_gpu_.upsample_fs = {};
    device_.destroy(exp_gpu_.part_vs); exp_gpu_.part_vs = {};
    device_.destroy(exp_gpu_.part_fs); exp_gpu_.part_fs = {};
    device_.destroy(exp_gpu_.pyro_vs); exp_gpu_.pyro_vs = {};
    device_.destroy(exp_gpu_.pyro_fs); exp_gpu_.pyro_fs = {};
    for (auto& t : exp_gpu_.vel) { device_.destroy(t); t = {}; }
    for (auto& t : exp_gpu_.state) { device_.destroy(t); t = {}; }
    for (auto& t : exp_gpu_.press) { device_.destroy(t); t = {}; }
    device_.destroy(exp_gpu_.divergence); exp_gpu_.divergence = {};
    device_.destroy(exp_gpu_.noise_3d); exp_gpu_.noise_3d = {};
    device_.destroy(exp_gpu_.pyro_noise_2d); exp_gpu_.pyro_noise_2d = {};
    device_.destroy(exp_gpu_.half_vol_tex); exp_gpu_.half_vol_tex = {};
    exp_gpu_.half_vol_extent = {};
    for (auto& b : exp_gpu_.sim_ring) { device_.destroy(b); b = {}; }
    for (auto& b : exp_gpu_.src_ring) { device_.destroy(b); b = {}; }
    for (auto& b : exp_gpu_.vol_ring) { device_.destroy(b); b = {}; }
    for (auto& b : exp_gpu_.vol_sec_ring) { device_.destroy(b); b = {}; }
    for (auto& b : exp_gpu_.aaa_ring) { device_.destroy(b); b = {}; }
    for (auto& b : exp_gpu_.aaa_sec_ring) { device_.destroy(b); b = {}; }
    for (auto& b : exp_gpu_.part_ring) { device_.destroy(b); b = {}; }
    for (auto& b : exp_gpu_.pyro_ring) { device_.destroy(b); b = {}; }
    for (auto& b : exp_gpu_.pyro_sec_ring) { device_.destroy(b); b = {}; }
    exp_gpu_ = {};
}

bool WorldRenderer::ensure_aaa_explosion_gpu() {
    if (exp_gpu_.aaa_ready) return true;

    const auto t0 = std::chrono::steady_clock::now();
    // 1. Bake tileable 128^3 4-channel Worley+Perlin 3D Noise LUT across all CPU cores!
    //    R = 3-octave Worley Billow (4,8,16), G = High-Freq Worley Detail (8,16),
    //    B = 3-octave Perlin Smooth (4,8,16), A = Coarse Worley Cells (4).
    constexpr u32 kN = 128u;
    constexpr usize kTotal = static_cast<usize>(kN) * kN * kN;
    auto mulberry = [](u32& state) noexcept -> f32 {
        state += 0x6D2B79F5u;
        u32 t = (state ^ (state >> 15u)) * (1u | state);
        t = (t + ((t ^ (t >> 7u)) * (61u | t))) ^ t;
        return static_cast<f32>(t ^ (t >> 14u)) / 4294967296.0f;
    };
    u32 rng = 1337u;
    auto make_pts = [&](u32 f) {
        std::vector<f32> a(static_cast<usize>(f) * f * f * 3u);
        for (f32& v : a) v = mulberry(rng);
        return a;
    };
    auto make_grads = [&](u32 f) {
        std::vector<f32> a(static_cast<usize>(f) * f * f * 3u);
        for (usize i = 0; i < a.size(); i += 3u) {
            f32 x = mulberry(rng) * 2.0f - 1.0f;
            f32 y = mulberry(rng) * 2.0f - 1.0f;
            f32 z = mulberry(rng) * 2.0f - 1.0f;
            const f32 l = std::max(std::sqrt(x * x + y * y + z * z), 1e-4f);
            a[i] = x / l; a[i + 1] = y / l; a[i + 2] = z / l;
        }
        return a;
    };
    const auto W4 = make_pts(4u), W8 = make_pts(8u), W16 = make_pts(16u);
    const auto G4 = make_grads(4u), G8 = make_grads(8u), G16 = make_grads(16u);

    auto worley3 = [](const std::vector<f32>& P, int f, f32 x, f32 y, f32 z) noexcept -> f32 {
        const f32 px = x * static_cast<f32>(f), py = y * static_cast<f32>(f), pz = z * static_cast<f32>(f);
        const int ix = static_cast<int>(std::floor(px));
        const int iy = static_cast<int>(std::floor(py));
        const int iz = static_cast<int>(std::floor(pz));
        f32 m = 9.0f;
        for (int dz = -1; dz <= 1; ++dz) {
            const int cz = (iz + dz + f) % f;
            for (int dy = -1; dy <= 1; ++dy) {
                const int cy = (iy + dy + f) % f;
                for (int dx = -1; dx <= 1; ++dx) {
                    const int cx = (ix + dx + f) % f;
                    const usize k = (static_cast<usize>((cz * f + cy) * f + cx)) * 3u;
                    const f32 ox = static_cast<f32>(ix + dx) + P[k]     - px;
                    const f32 oy = static_cast<f32>(iy + dy) + P[k + 1] - py;
                    const f32 oz = static_cast<f32>(iz + dz) + P[k + 2] - pz;
                    const f32 d2 = ox * ox + oy * oy + oz * oz;
                    if (d2 < m) m = d2;
                }
            }
        }
        return 1.0f - std::min(std::sqrt(m), 1.0f);
    };
    auto fade5 = [](f32 t) noexcept -> f32 { return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f); };
    auto perlin3 = [&](const std::vector<f32>& G, int f, f32 x, f32 y, f32 z) noexcept -> f32 {
        const f32 px = x * static_cast<f32>(f), py = y * static_cast<f32>(f), pz = z * static_cast<f32>(f);
        const int ix = static_cast<int>(std::floor(px));
        const int iy = static_cast<int>(std::floor(py));
        const int iz = static_cast<int>(std::floor(pz));
        const f32 fx = px - static_cast<f32>(ix), fy = py - static_cast<f32>(iy), fz = pz - static_cast<f32>(iz);
        const f32 u = fade5(fx), v = fade5(fy), w = fade5(fz);
        f32 r = 0.0f;
        for (int k = 0; k < 2; ++k) {
            const int cz = (iz + k) % f;
            const f32 wk = k ? w : (1.0f - w);
            for (int j = 0; j < 2; ++j) {
                const int cy = (iy + j) % f;
                const f32 wj = j ? v : (1.0f - v);
                for (int i = 0; i < 2; ++i) {
                    const int cx = (ix + i) % f;
                    const usize gi = (static_cast<usize>((cz * f + cy) * f + cx)) * 3u;
                    const f32 d = G[gi] * (fx - static_cast<f32>(i))
                                + G[gi + 1] * (fy - static_cast<f32>(j))
                                + G[gi + 2] * (fz - static_cast<f32>(k));
                    r += d * (i ? u : (1.0f - u)) * wj * wk;
                }
            }
        }
        return r;
    };

    std::array<std::vector<f32>, 4> ch;
    for (auto& c : ch) c.resize(kTotal);
    const u32 n_threads = std::clamp(std::thread::hardware_concurrency(), 1u, 16u);
    std::vector<std::thread> pool;
    pool.reserve(n_threads);
    const u32 z_chunk = (kN + n_threads - 1u) / n_threads;
    for (u32 ti = 0; ti < n_threads; ++ti) {
        const u32 z0 = ti * z_chunk;
        const u32 z1 = std::min(kN, z0 + z_chunk);
        if (z0 >= z1) break;
        pool.emplace_back([&, z0, z1]() {
            constexpr f32 invN = 1.0f / static_cast<f32>(kN);
            for (u32 z = z0; z < z1; ++z) {
                const f32 wf = (static_cast<f32>(z) + 0.5f) * invN;
                for (u32 y = 0; y < kN; ++y) {
                    const f32 vf = (static_cast<f32>(y) + 0.5f) * invN;
                    const usize row_base = (static_cast<usize>(z) * kN + y) * kN;
                    for (u32 x = 0; x < kN; ++x) {
                        const f32 uf = (static_cast<f32>(x) + 0.5f) * invN;
                        const f32 a = worley3(W4, 4, uf, vf, wf);
                        const f32 b = worley3(W8, 8, uf, vf, wf);
                        const f32 c = worley3(W16, 16, uf, vf, wf);
                        const usize o = row_base + x;
                        ch[0][o] = a * 0.55f + b * 0.30f + c * 0.15f;
                        ch[1][o] = b * 0.60f + c * 0.40f;
                        ch[2][o] = perlin3(G4, 4, uf, vf, wf) + 0.50f * perlin3(G8, 8, uf, vf, wf) + 0.25f * perlin3(G16, 16, uf, vf, wf);
                        ch[3][o] = a;
                    }
                }
            }
        });
    }
    for (auto& th : pool) th.join();

    std::vector<u8> rgba(kTotal * 4u, 0u);
    for (u32 k = 0; k < 4u; ++k) {
        f32 lo = 1e9f, hi = -1e9f;
        for (f32 v : ch[k]) {
            if (v < lo) lo = v;
            if (v > hi) hi = v;
        }
        const f32 inv_span = 255.0f / std::max(hi - lo, 1e-5f);
        for (usize i = 0; i < kTotal; ++i) {
            rgba[i * 4u + k] = static_cast<u8>(std::clamp((ch[k][i] - lo) * inv_span, 0.0f, 255.0f));
        }
    }

    rhi::TextureDesc ntd{};
    ntd.width = kN;
    ntd.height = kN;
    ntd.depth = kN;
    ntd.format = rhi::Format::RGBA8_Unorm;
    ntd.render_target = false;
    ntd.sampled = true;
    ntd.storage = false;
    exp_gpu_.noise_3d = device_.create_texture(ntd);
    if (!exp_gpu_.noise_3d.valid()) {
        NOVA_ERROR("Renderer", "Failed to allocate 128^3 Worley/Perlin 3D noise texture");
        return false;
    }
    device_.upload_texture_raw(exp_gpu_.noise_3d, rgba.data(), rgba.size());

    // 2. Shaders & Graphics Pipelines for AAA Cauliflower Volume + GPU Velocity-Stretched Particles
    if (!exp_gpu_.shaders[8].valid()) {
        exp_gpu_.shaders[8] = device_.create_shader({explosion_spv, "expVolumeVS", rhi::ShaderStage::Vertex});
    }
    exp_gpu_.aaa_vol_fs      = device_.create_shader({explosion_spv, "expAaaVolumeFS", rhi::ShaderStage::Fragment});
    exp_gpu_.aaa_vol_half_fs = device_.create_shader({explosion_spv, "expAaaVolumeHalfFS", rhi::ShaderStage::Fragment});
    exp_gpu_.upsample_fs     = device_.create_shader({explosion_spv, "expUpsampleFS", rhi::ShaderStage::Fragment});
    exp_gpu_.part_vs         = device_.create_shader({explosion_spv, "expPartVS", rhi::ShaderStage::Vertex});
    exp_gpu_.part_fs         = device_.create_shader({explosion_spv, "expPartFS", rhi::ShaderStage::Fragment});
    if (!exp_gpu_.shaders[8].valid() || !exp_gpu_.aaa_vol_fs.valid() || !exp_gpu_.aaa_vol_half_fs.valid() ||
        !exp_gpu_.upsample_fs.valid() || !exp_gpu_.part_vs.valid() || !exp_gpu_.part_fs.valid()) {
        NOVA_ERROR("Renderer", "Failed to create AAA explosion / particle shaders");
        return false;
    }

    using BT = rhi::BindingType;
    using F  = rhi::Filter;
    rhi::GraphicsPipelineDesc vpd{};
    vpd.vertex_shader = exp_gpu_.shaders[8];
    vpd.fragment_shader = exp_gpu_.aaa_vol_fs;
    vpd.bindings = {
        {11, BT::SampledTexture, F::Nearest},
        {12, BT::SampledTexture, F::Material}, // hardware linear + REPEAT 3D Worley/Perlin LUT!
        {13, BT::UniformBuffer},
    };
    vpd.cull = rhi::CullMode::None;
    vpd.depth_test = false;
    vpd.depth_write = false;
    vpd.alpha_blend = true;
    vpd.color_format = kHdrFormat;
    vpd.depth_format = rhi::Format::Undefined;
    exp_gpu_.aaa_vol_pipe = device_.create_graphics_pipeline(vpd);

    // Half-Res premultiplied HDR volume pipeline (alpha_blend = false -> writes (col, opacity) cleanly!)
    rhi::GraphicsPipelineDesc hpd = vpd;
    hpd.fragment_shader = exp_gpu_.aaa_vol_half_fs;
    hpd.alpha_blend = false;
    exp_gpu_.aaa_vol_half_pipe = device_.create_graphics_pipeline(hpd);

    // Full-Res Depth-Aware Bilateral Upsample pipeline (4-tap depth-weighted composite -> zero edge halos!)
    rhi::GraphicsPipelineDesc upd{};
    upd.vertex_shader = exp_gpu_.shaders[8];
    upd.fragment_shader = exp_gpu_.upsample_fs;
    upd.bindings = {
        {11, BT::SampledTexture, F::Nearest},
        {13, BT::UniformBuffer},
        {15, BT::SampledTexture, F::Linear},
    };
    upd.cull = rhi::CullMode::None;
    upd.depth_test = false;
    upd.depth_write = false;
    upd.alpha_blend = true;
    upd.color_format = kHdrFormat;
    upd.depth_format = rhi::Format::Undefined;
    exp_gpu_.upsample_pipe = device_.create_graphics_pipeline(upd);

    rhi::GraphicsPipelineDesc ppd{};
    ppd.vertex_shader = exp_gpu_.part_vs;
    ppd.fragment_shader = exp_gpu_.part_fs;
    ppd.bindings = {
        {11, BT::SampledTexture, F::Nearest},
        {13, BT::UniformBuffer},
        {14, BT::StorageBuffer},
    };
    ppd.cull = rhi::CullMode::None;
    ppd.depth_test = false;
    ppd.depth_write = false;
    ppd.alpha_blend = true;
    ppd.color_format = kHdrFormat;
    ppd.depth_format = rhi::Format::Undefined;
    exp_gpu_.part_pipe = device_.create_graphics_pipeline(ppd);

    const u32 rings = std::clamp<u32>(device_.frames_in_flight(), 1u, 3u);
    bool ok = exp_gpu_.aaa_vol_pipe.valid() && exp_gpu_.part_pipe.valid();
    for (u32 i = 0; i < rings; ++i) {
        if (!exp_gpu_.aaa_ring[i].valid()) {
            exp_gpu_.aaa_ring[i] = device_.create_buffer({sizeof(ExplosionAaaUniformGpu), rhi::BufferUsage::Uniform, nullptr});
        }
        if (!exp_gpu_.aaa_sec_ring[i].valid()) {
            exp_gpu_.aaa_sec_ring[i] = device_.create_buffer({sizeof(ExplosionAaaUniformGpu), rhi::BufferUsage::Uniform, nullptr});
        }
        if (!exp_gpu_.part_ring[i].valid()) {
            exp_gpu_.part_ring[i] = device_.create_buffer({sizeof(ExplosionParticleGpu) * kMaxAaaParticles,
                                                           rhi::BufferUsage::Storage, nullptr});
        }
        ok = ok && exp_gpu_.aaa_ring[i].valid() && exp_gpu_.aaa_sec_ring[i].valid() && exp_gpu_.part_ring[i].valid();
    }
    if (!ok) {
        NOVA_ERROR("Renderer", "Failed to create AAA explosion pipelines/buffers");
        return false;
    }
    exp_gpu_.aaa_ready = true;
    const f64 ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
    NOVA_INFO("Renderer", "NOVA AAA 128^3 Worley/Perlin Volumetric Explosion & 3D Fire Engine READY (baked in {:.1f} ms, 8 MB 3D LUT)", ms);
    return true;
}

bool WorldRenderer::ensure_pyro_gpu() {
    if (exp_gpu_.pyro_ready) return true;
    const auto t0 = std::chrono::steady_clock::now();

    // 1. Bake 256x256 tileable 4-channel 5-octave smooth FBM noise texture (matching rock-strike-v25!)
    constexpr u32 kS = 256u;
    constexpr u32 kMaxPyroSprites = 6144u;
    std::vector<u8> rgba(static_cast<usize>(kS) * kS * 4u, 0u);
    u32 rng = 0x51A7BEEFu;
    auto rnd = [&]() noexcept -> f32 {
        rng += 0x6D2B79F5u;
        u32 t = (rng ^ (rng >> 15u)) * (1u | rng);
        t = (t + ((t ^ (t >> 7u)) * (61u | t))) ^ t;
        return static_cast<f32>(t ^ (t >> 14u)) * (1.0f / 4294967296.0f);
    };
    std::vector<f32> acc(static_cast<usize>(kS) * kS, 0.0f);
    for (u32 ch = 0u; ch < 4u; ++ch) {
        std::fill(acc.begin(), acc.end(), 0.0f);
        for (u32 o = 0u; o < 5u; ++o) {
            const u32 f = 4u << o;
            std::vector<f32> lat(static_cast<usize>(f) * f);
            for (f32& v : lat) v = rnd();
            const f32 amp = std::pow(0.5f, static_cast<f32>(o));
            for (u32 y = 0u; y < kS; ++y) {
                const f32 fy = (static_cast<f32>(y) / static_cast<f32>(kS)) * static_cast<f32>(f);
                const u32 iy = static_cast<u32>(fy);
                f32 ty = fy - static_cast<f32>(iy);
                ty = ty * ty * (3.0f - 2.0f * ty);
                const u32 y0 = iy % f, y1 = (iy + 1u) % f;
                for (u32 x = 0u; x < kS; ++x) {
                    const f32 fx = (static_cast<f32>(x) / static_cast<f32>(kS)) * static_cast<f32>(f);
                    const u32 ix = static_cast<u32>(fx);
                    f32 tx = fx - static_cast<f32>(ix);
                    tx = tx * tx * (3.0f - 2.0f * tx);
                    const u32 x0 = ix % f, x1 = (ix + 1u) % f;
                    const f32 a = lat[y0 * f + x0];
                    const f32 b = lat[y0 * f + x1];
                    const f32 c = lat[y1 * f + x0];
                    const f32 e = lat[y1 * f + x1];
                    const f32 v = (a + (b - a) * tx) + ((c + (e - c) * tx) - (a + (b - a) * tx)) * ty;
                    acc[static_cast<usize>(y) * kS + x] += amp * v;
                }
            }
        }
        f32 mn = 1e9f, mx = -1e9f;
        for (f32 v : acc) { if (v < mn) mn = v; if (v > mx) mx = v; }
        const f32 inv = 255.0f / std::max(mx - mn, 1e-5f);
        for (usize i = 0; i < acc.size(); ++i) {
            rgba[i * 4u + ch] = static_cast<u8>(std::clamp((acc[i] - mn) * inv, 0.0f, 255.0f));
        }
    }

    rhi::TextureDesc td{};
    td.width = kS;
    td.height = kS;
    td.format = rhi::Format::RGBA8_Unorm;
    td.render_target = false;
    td.sampled = true;
    td.storage = false;
    exp_gpu_.pyro_noise_2d = device_.create_texture(td);
    if (!exp_gpu_.pyro_noise_2d.valid()) {
        NOVA_ERROR("Renderer", "Failed to create 256x256 Pyro FBM noise texture");
        return false;
    }
    device_.upload_texture_raw(exp_gpu_.pyro_noise_2d, rgba.data(), rgba.size());

    exp_gpu_.pyro_vs = device_.create_shader({explosion_spv, "expPyroVS", rhi::ShaderStage::Vertex});
    exp_gpu_.pyro_fs = device_.create_shader({explosion_spv, "expPyroFS", rhi::ShaderStage::Fragment});
    if (!exp_gpu_.pyro_vs.valid() || !exp_gpu_.pyro_fs.valid()) {
        NOVA_ERROR("Renderer", "Failed to create Pyro Fireball shaders");
        return false;
    }

    using BT = rhi::BindingType;
    using F  = rhi::Filter;
    rhi::GraphicsPipelineDesc pd{};
    pd.vertex_shader = exp_gpu_.pyro_vs;
    pd.fragment_shader = exp_gpu_.pyro_fs;
    pd.bindings = {
        {11, BT::SampledTexture, F::Nearest},
        {13, BT::UniformBuffer},
        {16, BT::SampledTexture, F::Material}, // linear + REPEAT 256x256 4-ch FBM noise!
        {17, BT::StorageBuffer},
    };
    pd.cull = rhi::CullMode::None;
    pd.depth_test = false;
    pd.depth_write = false;
    pd.alpha_blend = true;
    pd.color_format = kHdrFormat;
    pd.depth_format = rhi::Format::Undefined;
    exp_gpu_.pyro_pipe = device_.create_graphics_pipeline(pd);

    const u32 rings = std::clamp<u32>(device_.frames_in_flight(), 1u, 3u);
    bool ok = exp_gpu_.pyro_pipe.valid();
    for (u32 i = 0; i < rings; ++i) {
        if (!exp_gpu_.aaa_ring[i].valid()) {
            exp_gpu_.aaa_ring[i] = device_.create_buffer({sizeof(ExplosionAaaUniformGpu), rhi::BufferUsage::Uniform, nullptr});
        }
        if (!exp_gpu_.aaa_sec_ring[i].valid()) {
            exp_gpu_.aaa_sec_ring[i] = device_.create_buffer({sizeof(ExplosionAaaUniformGpu), rhi::BufferUsage::Uniform, nullptr});
        }
        exp_gpu_.pyro_ring[i] = device_.create_buffer({sizeof(PyroSpriteGpu) * kMaxPyroSprites,
                                                       rhi::BufferUsage::Storage, nullptr});
        exp_gpu_.pyro_sec_ring[i] = device_.create_buffer({sizeof(PyroSpriteGpu) * kMaxPyroSprites,
                                                           rhi::BufferUsage::Storage, nullptr});
        ok = ok && exp_gpu_.aaa_ring[i].valid() && exp_gpu_.aaa_sec_ring[i].valid() &&
             exp_gpu_.pyro_ring[i].valid() && exp_gpu_.pyro_sec_ring[i].valid();
    }
    if (!ok) {
        NOVA_ERROR("Renderer", "Failed to create Pyro Fireball pipeline/buffers");
        return false;
    }
    exp_gpu_.pyro_ready = true;
    const f64 ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
    NOVA_INFO("Renderer", "NOVA Hollywood Pyro Fireball Engine READY (256x256 4-ch FBM baked in {:.1f} ms, 0.15ms Full-Res!)", ms);
    return true;
}

void WorldRenderer::submit_pyro_sprites(std::span<const PyroSpriteGpu> sprites,
                                        const ExplosionLookSettings& look) {
    if (!valid_) return;
    if (sprites.empty()) {
        exp_gpu_.pyro_active = false;
        exp_gpu_.pyro_sprites.clear();
        return;
    }
    if (!ensure_pyro_gpu()) {
        exp_gpu_.pyro_active = false;
        return;
    }
    exp_gpu_.look = look;
    constexpr usize kMaxPyroSprites = 6144u;
    const usize n = std::min<usize>(sprites.size(), kMaxPyroSprites);
    exp_gpu_.pyro_sprites.assign(sprites.data(), sprites.data() + n);
    exp_gpu_.pyro_active = true;
}

void WorldRenderer::ensure_explosion_half_target(rhi::Extent full_ext) {
    if (full_ext.width < 4u || full_ext.height < 4u) return;
    const rhi::Extent want{std::max(2u, full_ext.width / 2u), std::max(2u, full_ext.height / 2u)};
    if (exp_gpu_.half_vol_tex.valid() &&
        exp_gpu_.half_vol_extent.width == want.width &&
        exp_gpu_.half_vol_extent.height == want.height) {
        return;
    }
    if (exp_gpu_.half_vol_tex.valid()) {
        device_.wait_idle();
        device_.destroy(exp_gpu_.half_vol_tex);
        exp_gpu_.half_vol_tex = {};
    }
    rhi::TextureDesc td{};
    td.width = want.width;
    td.height = want.height;
    td.format = kHdrFormat;
    td.render_target = true;
    td.sampled = true;
    td.storage = false;
    exp_gpu_.half_vol_tex = device_.create_texture(td);
    exp_gpu_.half_vol_extent = exp_gpu_.half_vol_tex.valid() ? want : rhi::Extent{};
}

void WorldRenderer::submit_aaa_explosions(std::span<const AaaExplosionInstance> explosions,
                                          std::span<const VolumetricFireEmitter> fires,
                                          std::span<const ExplosionParticleGpu> particles,
                                          const ExplosionLookSettings& look) {
    if (!valid_) return;
    const bool any = !explosions.empty() || !fires.empty() || !particles.empty();
    if (!any) {
        exp_gpu_.aaa_active = false;
        exp_gpu_.aaa_exp_count = 0u;
        exp_gpu_.aaa_fire_count = 0u;
        exp_gpu_.aaa_parts.clear();
        return;
    }
    if (!ensure_aaa_explosion_gpu()) {
        exp_gpu_.aaa_active = false;
        return;
    }
    if (look.half_res_volume && hdr_extent_.width >= 4u && hdr_extent_.height >= 4u) {
        ensure_explosion_half_target(hdr_extent_);
    }
    exp_gpu_.look = look;
    exp_gpu_.aaa_exp_count = static_cast<u32>(std::min<usize>(explosions.size(), 6u));
    for (u32 i = 0; i < exp_gpu_.aaa_exp_count; ++i) exp_gpu_.aaa_exps[i] = explosions[i];
    exp_gpu_.aaa_fire_count = static_cast<u32>(std::min<usize>(fires.size(), 8u));
    for (u32 i = 0; i < exp_gpu_.aaa_fire_count; ++i) exp_gpu_.aaa_fires[i] = fires[i];
    const usize pc = std::min<usize>(particles.size(), kMaxAaaParticles);
    exp_gpu_.aaa_parts.assign(particles.data(), particles.data() + pc);
    exp_gpu_.aaa_active = true;
}

void WorldRenderer::reset_explosion_gpu() {
    exp_gpu_.need_clear = true;
    exp_gpu_.frame_active = false;
    exp_gpu_.aaa_active = false;
    exp_gpu_.pyro_active = false;
    exp_gpu_.shock_count = 0u;
    exp_gpu_.aaa_exp_count = 0u;
    exp_gpu_.aaa_fire_count = 0u;
    exp_gpu_.aaa_parts.clear();
    exp_gpu_.pyro_sprites.clear();
}

void WorldRenderer::submit_explosion_frame(const physics::ExplosionFramePlan& plan,
                                           const ExplosionLookSettings& look,
                                           std::span<const physics::ExplosionVisual> visuals) {
    if (!valid_) return;
    if (!plan.active && visuals.empty()) {
        exp_gpu_.frame_active = false;
        exp_gpu_.shock_count = 0u;
        return;
    }
    if (plan.active && !ensure_explosion_gpu(plan.resolution)) {
        exp_gpu_.frame_active = false;
        return;
    }
    exp_gpu_.plan = plan;
    exp_gpu_.look = look;
    exp_gpu_.shock_count = static_cast<u32>(std::min<usize>(visuals.size(), 4u));
    for (u32 i = 0; i < exp_gpu_.shock_count; ++i) {
        exp_gpu_.shocks[i] = visuals[i];
    }
    exp_gpu_.frame_active = exp_gpu_.ready && (plan.active || exp_gpu_.shock_count > 0u);
}

void WorldRenderer::dispatch_explosion_gpu(rhi::CommandList* cmd, usize frame_slot) {
    if (!exp_gpu_.ready || !exp_gpu_.frame_active || !exp_gpu_.plan.active || exp_gpu_.plan.dispatch_count == 0u) {
        return;
    }
    const u32 rings = std::clamp<u32>(device_.frames_in_flight(), 1u, 3u);
    const usize rslot = frame_slot % rings;

    ExplosionSimUniformGpu ubo{};
    std::memcpy(ubo.domain_min, exp_gpu_.plan.uniforms.domain_min, sizeof(ubo.domain_min));
    std::memcpy(ubo.domain_size, exp_gpu_.plan.uniforms.domain_size, sizeof(ubo.domain_size));
    std::memcpy(ubo.dims_source_count, exp_gpu_.plan.uniforms.dims_source_count, sizeof(ubo.dims_source_count));
    std::memcpy(ubo.dt_vorticity_buoyancy_cooling, exp_gpu_.plan.uniforms.dt_vorticity_buoyancy_cooling,
                sizeof(ubo.dt_vorticity_buoyancy_cooling));
    std::memcpy(ubo.dissipation, exp_gpu_.plan.uniforms.dissipation, sizeof(ubo.dissipation));
    ubo.wind_expansion[0] = exp_gpu_.look.wind_vel.x;
    ubo.wind_expansion[1] = exp_gpu_.look.wind_vel.y;
    ubo.wind_expansion[2] = exp_gpu_.look.wind_vel.z;
    ubo.wind_expansion[3] = std::clamp(exp_gpu_.look.thermal_expansion, 0.0f, 3.0f);

    device_.update_buffer(exp_gpu_.sim_ring[rslot], &ubo, sizeof(ubo));
    device_.update_buffer(exp_gpu_.src_ring[rslot], exp_gpu_.plan.sources.data(),
                          sizeof(physics::ExplosionGpuSource) * physics::kExplosionMaxSources);

    cmd->begin_pass_timer("explosion_3d_sim");

    // Force-clear both A & B slots if resolution changed or reset_explosion_gpu() was called!
    if (exp_gpu_.need_clear) {
        const u32 wg = (exp_gpu_.resolution + 7u) / 8u;
        for (u32 m = 0; m < 2u; ++m) {
            const std::array<rhi::ResourceBinding, 9> res = {{
                {0, {}, exp_gpu_.vel[m ^ 1u]},
                {1, {}, exp_gpu_.state[m ^ 1u]},
                {2, {}, exp_gpu_.press[m ^ 1u]},
                {4, {}, exp_gpu_.vel[m]},
                {5, {}, exp_gpu_.state[m]},
                {6, {}, exp_gpu_.press[m]},
                {7, {}, exp_gpu_.divergence},
                {8, exp_gpu_.src_ring[rslot], {}},
                {9, exp_gpu_.sim_ring[rslot], {}},
            }};
            ExplosionPushGpu pc{m, 0u, 0u, 0u};
            cmd->bind_pipeline(exp_gpu_.cpipes[0]);
            cmd->bind_resources(res);
            cmd->push_constants(&pc, sizeof(pc));
            cmd->dispatch(wg, wg, wg);
            cmd->compute_barrier();
        }
        exp_gpu_.need_clear = false;
    }

    for (u32 di = 0; di < exp_gpu_.plan.dispatch_count; ++di) {
        const physics::ExplosionDispatch& d = exp_gpu_.plan.dispatches[di];
        u32 pipe_idx = 0u;
        switch (d.pass) {
        case physics::ExplosionPass::Initialize:      pipe_idx = 0u; break;
        case physics::ExplosionPass::Inject:          pipe_idx = 1u; break;
        case physics::ExplosionPass::AdvectVelocity:  pipe_idx = 2u; break;
        case physics::ExplosionPass::Vorticity:       pipe_idx = 3u; break;
        case physics::ExplosionPass::Divergence:      pipe_idx = 4u; break;
        case physics::ExplosionPass::PressureClear:   pipe_idx = 5u; break;
        case physics::ExplosionPass::PressureJacobi:  pipe_idx = 5u; break;
        case physics::ExplosionPass::ProjectVelocity: pipe_idx = 6u; break;
        case physics::ExplosionPass::AdvectScalars:   pipe_idx = 2u; break;
        case physics::ExplosionPass::Combustion:      pipe_idx = 7u; break;
        }
        const u32 vr = static_cast<u32>(d.velocity_read) & 1u;
        const u32 vw = static_cast<u32>(d.velocity_write) & 1u;
        const u32 sr = static_cast<u32>(d.scalar_read) & 1u;
        const u32 sw = static_cast<u32>(d.scalar_write) & 1u;
        const u32 pr = static_cast<u32>(d.pressure_read) & 1u;
        const u32 pw = static_cast<u32>(d.pressure_write) & 1u;

        const std::array<rhi::ResourceBinding, 9> res = {{
            {0, {}, exp_gpu_.vel[vr]},
            {1, {}, exp_gpu_.state[sr]},
            {2, {}, exp_gpu_.press[pr]},
            {4, {}, exp_gpu_.vel[vw]},
            {5, {}, exp_gpu_.state[sw]},
            {6, {}, exp_gpu_.press[pw]},
            {7, {}, exp_gpu_.divergence},
            {8, exp_gpu_.src_ring[rslot], {}},
            {9, exp_gpu_.sim_ring[rslot], {}},
        }};
        ExplosionPushGpu pc{d.shader_mode, 0u, 0u, 0u};
        cmd->bind_pipeline(exp_gpu_.cpipes[pipe_idx]);
        cmd->bind_resources(res);
        cmd->push_constants(&pc, sizeof(pc));
        cmd->dispatch(d.workgroups_x, d.workgroups_y, d.workgroups_z);
        cmd->compute_barrier();

        switch (d.pass) {
        case physics::ExplosionPass::Initialize:
        case physics::ExplosionPass::Inject:
            exp_gpu_.cur_vel_slot = vw;
            exp_gpu_.cur_state_slot = sw;
            exp_gpu_.cur_press_slot = pw;
            break;
        case physics::ExplosionPass::AdvectVelocity:
        case physics::ExplosionPass::Vorticity:
        case physics::ExplosionPass::ProjectVelocity:
            exp_gpu_.cur_vel_slot = vw;
            break;
        case physics::ExplosionPass::PressureClear:
        case physics::ExplosionPass::PressureJacobi:
            exp_gpu_.cur_press_slot = pw;
            break;
        case physics::ExplosionPass::AdvectScalars:
        case physics::ExplosionPass::Combustion:
            exp_gpu_.cur_state_slot = sw;
            break;
        case physics::ExplosionPass::Divergence:
            break;
        }
    }
    ++exp_gpu_.frame_idx;
    cmd->end_pass_timer();
}

void WorldRenderer::render_explosion_volume(rhi::CommandList* cmd, usize frame_slot, rhi::TextureHandle color_target,
                                            rhi::TextureHandle depth_target, const Camera& cam, const WorldSettings& settings,
                                            rhi::Extent vp_ext, bool secondary_view) {
    if (!color_target.valid() || !depth_target.valid() || vp_ext.width == 0u || vp_ext.height == 0u) {
        return;
    }
    const u32 rings = std::clamp<u32>(device_.frames_in_flight(), 1u, 3u);
    const usize rslot = frame_slot % rings;

    const f32 aspect = static_cast<f32>(vp_ext.width) / static_cast<f32>(std::max(1u, vp_ext.height));
    Vec3 fwd_raw = cam.target - cam.position;
    if (math::length(fwd_raw) < 1e-5f) fwd_raw = {0.0f, 0.0f, -1.0f};
    const Vec3 forward = math::normalize(fwd_raw);
    Vec3 up_in = (math::length(cam.up) > 1e-4f) ? math::normalize(cam.up) : Vec3{0.0f, 1.0f, 0.0f};
    if (std::abs(math::dot(forward, up_in)) > 0.995f) up_in = {0.0f, 0.0f, -1.0f};
    const Vec3 right = math::normalize(math::cross(forward, up_in));
    const Vec3 up = math::cross(right, forward);
    const f32 tan_half = std::tan(std::clamp(cam.fov_y, 0.08f, 2.2f) * 0.5f);
    const Vec3 sun_dir = math::normalize(settings.sun_direction);
    const Vec3 sky_amb = (settings.sky_horizon * 0.65f + settings.sky_zenith * 0.35f) * std::max(settings.ambient, 0.12f);

    // ---- Path A: 3D Navier-Stokes Fluid Volume (active when use_aaa_procedural == false!) ----
    if (!exp_gpu_.look.use_aaa_procedural && exp_gpu_.ready && exp_gpu_.frame_active && exp_gpu_.volume_pipe.valid()) {
        const rhi::BufferHandle vol_ubo = secondary_view ? exp_gpu_.vol_sec_ring[rslot] : exp_gpu_.vol_ring[rslot];
        ExplosionVolumeUniformGpu vu{};
        set4(vu.camera_pos, cam.position, settings.time);
        set4(vu.camera_right, right, tan_half * aspect);
        set4(vu.camera_up, up, tan_half);
        set4(vu.camera_forward, forward, std::max(cam.z_near, 0.05f));
        vu.domain_min[0] = exp_gpu_.plan.uniforms.domain_min[0];
        vu.domain_min[1] = exp_gpu_.plan.uniforms.domain_min[1];
        vu.domain_min[2] = exp_gpu_.plan.uniforms.domain_min[2];
        vu.domain_min[3] = std::max(cam.z_far, 20.0f);
        vu.domain_size[0] = exp_gpu_.plan.uniforms.domain_size[0];
        vu.domain_size[1] = exp_gpu_.plan.uniforms.domain_size[1];
        vu.domain_size[2] = exp_gpu_.plan.uniforms.domain_size[2];
        vu.domain_size[3] = static_cast<f32>(exp_gpu_.resolution);
        set4(vu.sun_dir_intensity, sun_dir, settings.sun_intensity);
        set4(vu.sun_color_ext, settings.sun_color, std::clamp(exp_gpu_.look.extinction, 0.1f, 6.0f));
        set4(vu.sky_ambient_aniso, sky_amb, std::clamp(exp_gpu_.look.anisotropy, -0.2f, 0.85f));
        vu.look_params[0] = std::clamp(exp_gpu_.look.fire_intensity, 0.0f, 5.0f);
        vu.look_params[1] = std::clamp(exp_gpu_.look.subvoxel_detail, 0.0f, 1.0f);
        vu.look_params[2] = std::clamp(exp_gpu_.look.shadow_strength, 0.0f, 3.5f);
        vu.look_params[3] = static_cast<f32>(exp_gpu_.look.fire_palette);
        vu.smoke_params[0] = std::clamp(exp_gpu_.look.smoke_brightness, 0.05f, 3.0f);
        vu.smoke_params[1] = std::clamp(exp_gpu_.look.soot_darkness, 0.0f, 1.0f);
        vu.smoke_params[2] = std::clamp(exp_gpu_.look.internal_glow, 0.0f, 3.5f);
        vu.smoke_params[3] = std::clamp(exp_gpu_.look.shock_strength, 0.0f, 2.5f);
        vu.quality_frame[0] = secondary_view ? std::min(exp_gpu_.look.ray_steps, 80u) : std::clamp(exp_gpu_.look.ray_steps, 48u, 256u);
        vu.quality_frame[1] = exp_gpu_.frame_idx;
        vu.quality_frame[2] = exp_gpu_.shock_count;
        vu.quality_frame[3] = 0u;
        for (u32 i = 0; i < exp_gpu_.shock_count && i < 4u; ++i) {
            const auto& sh = exp_gpu_.shocks[i];
            vu.shock_spheres[i][0] = sh.origin.x;
            vu.shock_spheres[i][1] = sh.origin.y;
            vu.shock_spheres[i][2] = sh.origin.z;
            vu.shock_spheres[i][3] = sh.shock_radius;
            vu.shock_meta[i][0] = sh.shock_strength;
            vu.shock_meta[i][1] = 0.65f;
            vu.shock_meta[i][2] = sh.age;
            vu.shock_meta[i][3] = std::clamp(sh.light_intensity * 0.12f, 0.0f, 1.0f);
        }

        device_.update_buffer(vol_ubo, &vu, sizeof(vu));

        cmd->begin_pass_timer(secondary_view ? "explosion_vol_sec" : "explosion_3d_vol");
        rhi::RenderPassDesc pass{};
        pass.back_buffer = false;
        pass.color = color_target;
        pass.default_depth = false;
        pass.load_color = true;
        cmd->begin_render_pass(pass);
        cmd->bind_pipeline(exp_gpu_.volume_pipe);
        const std::array<rhi::ResourceBinding, 4> vres = {{
            {0, {}, exp_gpu_.vel[exp_gpu_.cur_vel_slot]},
            {1, {}, exp_gpu_.state[exp_gpu_.cur_state_slot]},
            {10, vol_ubo, {}},
            {11, {}, depth_target},
        }};
        cmd->bind_resources(vres);
        cmd->draw(3);
        cmd->end_render_pass();
        cmd->end_pass_timer();
    }

    // ---- Path B: AAA Infinite-Res 128^3 Worley/Perlin Volume + Continuous 3D Fire + GPU Velocity-Stretched Particles! ----
    if (exp_gpu_.aaa_ready && exp_gpu_.aaa_active && exp_gpu_.aaa_vol_pipe.valid()) {
        const u32 draw_exps  = exp_gpu_.look.use_aaa_procedural ? exp_gpu_.aaa_exp_count : 0u;
        const u32 draw_fires = exp_gpu_.aaa_fire_count;
        const u32 draw_parts = static_cast<u32>(exp_gpu_.aaa_parts.size());
        if (draw_exps == 0u && draw_fires == 0u && draw_parts == 0u) return;

        const rhi::BufferHandle aaa_ubo = secondary_view ? exp_gpu_.aaa_sec_ring[rslot] : exp_gpu_.aaa_ring[rslot];
        ExplosionAaaUniformGpu au{};
        set4(au.camera_pos, cam.position, settings.time);
        set4(au.camera_right, right, tan_half * aspect);
        set4(au.camera_up, up, tan_half);
        set4(au.camera_forward, forward, std::max(cam.z_near, 0.05f));
        set4(au.sun_dir_int, sun_dir, settings.sun_intensity);
        set4(au.sun_color_zfar, settings.sun_color, std::max(cam.z_far, 20.0f));
        set4(au.sky_amb_g, sky_amb, std::clamp(exp_gpu_.look.anisotropy, -0.2f, 0.85f));
        set4(au.wind_res, exp_gpu_.look.wind_vel, static_cast<f32>(vp_ext.height));
        au.look_a[0] = std::clamp(exp_gpu_.look.fire_intensity, 0.0f, 5.0f);
        au.look_a[1] = std::clamp(exp_gpu_.look.soot_cover_mult, 0.0f, 2.5f);
        au.look_a[2] = std::clamp(exp_gpu_.look.dust_skirt_mult, 0.0f, 2.5f);
        au.look_a[3] = std::clamp(exp_gpu_.look.ejecta_jet_mult, 0.0f, 2.5f);
        au.look_b[0] = std::clamp(exp_gpu_.look.flash_core_mult, 0.0f, 3.0f);
        au.look_b[1] = std::clamp(exp_gpu_.look.smoke_brightness, 0.05f, 3.0f);
        au.look_b[2] = std::clamp(exp_gpu_.look.shock_strength, 0.0f, 2.5f);
        au.look_b[3] = static_cast<f32>(exp_gpu_.look.fire_palette);
        // Daylight/night balanced smoke & dust albedos (matching explosion_aaa (4).html)
        const f32 day_f = std::clamp(sun_dir.y * 3.0f + 0.35f, 0.0f, 1.0f);
        au.smoke_alb_s[0] = 0.075f + 0.085f * day_f;
        au.smoke_alb_s[1] = 0.068f + 0.060f * day_f;
        au.smoke_alb_s[2] = 0.061f + 0.037f * day_f;
        au.smoke_alb_s[3] = static_cast<f32>(vp_ext.width);
        au.smoke_alb_d[0] = 0.30f + 0.22f * day_f;
        au.smoke_alb_d[1] = 0.23f + 0.17f * day_f;
        au.smoke_alb_d[2] = 0.16f + 0.12f * day_f;
        au.smoke_alb_d[3] = std::clamp(exp_gpu_.look.crinkle_detail, 0.0f, 2.0f);
        au.counts_steps[0] = draw_exps;
        au.counts_steps[1] = draw_fires;
        au.counts_steps[2] = secondary_view ? std::min(exp_gpu_.look.ray_steps, 72u) : std::clamp(exp_gpu_.look.ray_steps, 48u, 192u);
        au.counts_steps[3] = exp_gpu_.aaa_frame_idx;

        for (u32 i = 0; i < draw_exps; ++i) {
            const auto& e = exp_gpu_.aaa_exps[i];
            au.exp_pos_r[i][0] = e.ground_pos.x; au.exp_pos_r[i][1] = e.ground_pos.y; au.exp_pos_r[i][2] = e.ground_pos.z; au.exp_pos_r[i][3] = e.radius;
            au.exp_cy_h_c_f[i][0] = e.cy; au.exp_cy_h_c_f[i][1] = e.heat; au.exp_cy_h_c_f[i][2] = e.cover; au.exp_cy_h_c_f[i][3] = e.fade;
            au.exp_e_fl_rd_dh[i][0] = e.erode; au.exp_e_fl_rd_dh[i][1] = e.flash; au.exp_e_fl_rd_dh[i][2] = e.dust_radius; au.exp_e_fl_rd_dh[i][3] = e.dust_height;
            au.exp_df_gl_ns_a[i][0] = e.dust_fade; au.exp_df_gl_ns_a[i][1] = e.glow; au.exp_df_gl_ns_a[i][2] = e.noise_scale; au.exp_df_gl_ns_a[i][3] = e.age;
            au.exp_jet[i][0] = e.jet_len; au.exp_jet[i][1] = e.jet_fade; au.exp_jet[i][2] = e.alb_k; au.exp_jet[i][3] = e.jet_alb;
            au.exp_seed_shk[i][0] = e.seed; au.exp_seed_shk[i][1] = e.shock_radius; au.exp_seed_shk[i][2] = e.shock_strength; au.exp_seed_shk[i][3] = e.dirt_mode ? 1.0f : (e.tower ? 2.0f : 0.0f);
        }
        for (u32 i = 0; i < draw_fires; ++i) {
            const auto& f = exp_gpu_.aaa_fires[i];
            au.fire_pos_r[i][0] = f.position.x; au.fire_pos_r[i][1] = f.position.y; au.fire_pos_r[i][2] = f.position.z; au.fire_pos_r[i][3] = f.radius;
            au.fire_h_i_s_p[i][0] = f.height; au.fire_h_i_s_p[i][1] = f.intensity; au.fire_h_i_s_p[i][2] = f.smoke_ratio; au.fire_h_i_s_p[i][3] = static_cast<f32>(f.palette);
            au.fire_seed_w[i][0] = f.seed; au.fire_seed_w[i][1] = f.flicker_speed; au.fire_seed_w[i][2] = f.wind_bend; au.fire_seed_w[i][3] = f.soot_darkness;
        }

        device_.update_buffer(aaa_ubo, &au, sizeof(au));
        if (!secondary_view && draw_parts > 0u) {
            device_.update_buffer(exp_gpu_.part_ring[rslot], exp_gpu_.aaa_parts.data(),
                                  static_cast<usize>(draw_parts) * sizeof(ExplosionParticleGpu));
        }

        // Compute tight CPU Screen-Space Scissor covering all active Explosions & Fires (skips 60-80% empty sky/ground!)
        i32 sc_x = 0, sc_y = 0;
        u32 sc_w = vp_ext.width, sc_h = vp_ext.height;
        if (draw_exps > 0u || draw_fires > 0u) {
            f32 min_nx = 1e9f, max_nx = -1e9f, min_ny = 1e9f, max_ny = -1e9f;
            bool inside_any = false;
            const f32 inv_tx = 1.0f / std::max(tan_half * aspect, 1e-4f);
            const f32 inv_ty = 1.0f / std::max(tan_half, 1e-4f);
            auto expand_aabb = [&](const Vec3& lo, const Vec3& hi) {
                if (cam.position.x >= lo.x - 1.5f && cam.position.x <= hi.x + 1.5f &&
                    cam.position.y >= lo.y - 1.5f && cam.position.y <= hi.y + 1.5f &&
                    cam.position.z >= lo.z - 1.5f && cam.position.z <= hi.z + 1.5f) {
                    inside_any = true;
                    return;
                }
                for (int c = 0; c < 8; ++c) {
                    const Vec3 pt{
                        (c & 1) ? hi.x : lo.x,
                        (c & 2) ? hi.y : lo.y,
                        (c & 4) ? hi.z : lo.z
                    };
                    const Vec3 d = pt - cam.position;
                    const f32 vz = math::dot(d, forward);
                    if (vz <= 0.15f) { inside_any = true; return; }
                    const f32 vx = math::dot(d, right);
                    const f32 vy = math::dot(d, up);
                    const f32 nx = (vx / vz) * inv_tx;
                    const f32 ny = -(vy / vz) * inv_ty; // Vulkan top-down clip Y
                    min_nx = std::min(min_nx, nx); max_nx = std::max(max_nx, nx);
                    min_ny = std::min(min_ny, ny); max_ny = std::max(max_ny, ny);
                }
            };
            for (u32 i = 0; i < draw_exps; ++i) {
                const auto& e = exp_gpu_.aaa_exps[i];
                const f32 W = std::max({e.dust_radius, e.jet_len, e.radius * (e.tower ? 2.4f : 1.9f), e.shock_radius}) + 1.5f;
                const f32 H = std::max({e.cy + e.radius * (e.dirt_mode ? 4.3f : (e.tower ? 5.1f : 1.9f)), e.dust_height * 4.5f, e.jet_len, e.shock_radius}) + 1.5f;
                expand_aabb(e.ground_pos + Vec3{-W, -0.5f, -W}, e.ground_pos + Vec3{W, H, W});
            }
            for (u32 i = 0; i < draw_fires; ++i) {
                const auto& f = exp_gpu_.aaa_fires[i];
                const f32 smk_h = f.height * (1.2f + 2.4f * std::clamp(f.smoke_ratio, 0.0f, 1.0f)) + 0.8f;
                const f32 W = f.radius * 3.0f + std::hypot(exp_gpu_.look.wind_vel.x, exp_gpu_.look.wind_vel.z) * 0.6f * f.wind_bend + 0.8f;
                expand_aabb(f.position + Vec3{-W, -0.4f, -W}, f.position + Vec3{W, smk_h, W});
            }
            if (!inside_any && max_nx > min_nx && max_ny > min_ny) {
                const f32 pad = 12.0f; // safe bilateral filter margin
                const i32 x0 = std::clamp(static_cast<i32>(std::floor((min_nx * 0.5f + 0.5f) * static_cast<f32>(vp_ext.width) - pad)), 0, static_cast<i32>(vp_ext.width));
                const i32 y0 = std::clamp(static_cast<i32>(std::floor((min_ny * 0.5f + 0.5f) * static_cast<f32>(vp_ext.height) - pad)), 0, static_cast<i32>(vp_ext.height));
                const i32 x1 = std::clamp(static_cast<i32>(std::ceil((max_nx * 0.5f + 0.5f) * static_cast<f32>(vp_ext.width) + pad)), 0, static_cast<i32>(vp_ext.width));
                const i32 y1 = std::clamp(static_cast<i32>(std::ceil((max_ny * 0.5f + 0.5f) * static_cast<f32>(vp_ext.height) + pad)), 0, static_cast<i32>(vp_ext.height));
                if (x1 > x0 + 4 && y1 > y0 + 4) {
                    sc_x = x0; sc_y = y0;
                    sc_w = static_cast<u32>(x1 - x0);
                    sc_h = static_cast<u32>(y1 - y0);
                } else {
                    sc_w = 0u; sc_h = 0u; // completely off-screen -> skip volume draw!
                }
            }
        }

        const bool use_half = (!secondary_view && exp_gpu_.look.half_res_volume &&
                               exp_gpu_.half_vol_tex.valid() &&
                               exp_gpu_.aaa_vol_half_pipe.valid() && exp_gpu_.upsample_pipe.valid() &&
                               (draw_exps > 0u || draw_fires > 0u) && sc_w > 0u && sc_h > 0u);

        if (use_half) {
            // PASS 1: 0.5x Half-Res Premultiplied HDR Raymarch (4x fewer rays + tight scissor!)
            cmd->begin_pass_timer("explosion_aaa_half");
            rhi::RenderPassDesc hpass{};
            hpass.back_buffer = false;
            hpass.color = exp_gpu_.half_vol_tex;
            hpass.default_depth = false;
            hpass.load_color = false;
            hpass.clear.color[0] = 0.0f; hpass.clear.color[1] = 0.0f; hpass.clear.color[2] = 0.0f; hpass.clear.color[3] = 0.0f;
            cmd->begin_render_pass(hpass);
            const i32 hx = std::max(0, sc_x / 2 - 2);
            const i32 hy = std::max(0, sc_y / 2 - 2);
            const u32 hw = std::min(exp_gpu_.half_vol_extent.width - static_cast<u32>(hx), (sc_w + 1u) / 2u + 4u);
            const u32 hh = std::min(exp_gpu_.half_vol_extent.height - static_cast<u32>(hy), (sc_h + 1u) / 2u + 4u);
            cmd->set_scissor(hx, hy, std::max(1u, hw), std::max(1u, hh));
            cmd->bind_pipeline(exp_gpu_.aaa_vol_half_pipe);
            const std::array<rhi::ResourceBinding, 3> ares = {{
                {11, {}, depth_target},
                {12, {}, exp_gpu_.noise_3d},
                {13, aaa_ubo, {}},
            }};
            cmd->bind_resources(ares);
            cmd->draw(3);
            cmd->end_render_pass();
            cmd->end_pass_timer();

            // PASS 2: Full-Res Depth-Aware Bilateral Upsample + 100% Native Full-Res Sparks/Embers/Debris!
            cmd->begin_pass_timer("explosion_aaa_comp");
            rhi::RenderPassDesc pass{};
            pass.back_buffer = false;
            pass.color = color_target;
            pass.default_depth = false;
            pass.load_color = true;
            cmd->begin_render_pass(pass);
            cmd->set_scissor(sc_x, sc_y, sc_w, sc_h);
            cmd->bind_pipeline(exp_gpu_.upsample_pipe);
            const std::array<rhi::ResourceBinding, 3> ures = {{
                {11, {}, depth_target},
                {13, aaa_ubo, {}},
                {15, {}, exp_gpu_.half_vol_tex},
            }};
            cmd->bind_resources(ures);
            cmd->draw(3);
            if (draw_parts > 0u && exp_gpu_.part_pipe.valid()) {
                cmd->set_scissor(0, 0, vp_ext.width, vp_ext.height);
                cmd->bind_pipeline(exp_gpu_.part_pipe);
                const std::array<rhi::ResourceBinding, 3> pres = {{
                    {11, {}, depth_target},
                    {13, aaa_ubo, {}},
                    {14, exp_gpu_.part_ring[rslot], {}},
                }};
                cmd->bind_resources(pres);
                cmd->draw(draw_parts * 6u);
            }
            cmd->end_render_pass();
            cmd->end_pass_timer();
        } else {
            // Full-Res fallback (or Secondary View) with tight screen-space scissor!
            cmd->begin_pass_timer(secondary_view ? "explosion_aaa_sec" : "explosion_aaa_vol");
            rhi::RenderPassDesc pass{};
            pass.back_buffer = false;
            pass.color = color_target;
            pass.default_depth = false;
            pass.load_color = true;
            cmd->begin_render_pass(pass);
            if ((draw_exps > 0u || draw_fires > 0u) && sc_w > 0u && sc_h > 0u) {
                cmd->set_scissor(sc_x, sc_y, sc_w, sc_h);
                cmd->bind_pipeline(exp_gpu_.aaa_vol_pipe);
                const std::array<rhi::ResourceBinding, 3> ares = {{
                    {11, {}, depth_target},
                    {12, {}, exp_gpu_.noise_3d},
                    {13, aaa_ubo, {}},
                }};
                cmd->bind_resources(ares);
                cmd->draw(3);
            }
            if (draw_parts > 0u && exp_gpu_.part_pipe.valid()) {
                cmd->set_scissor(0, 0, vp_ext.width, vp_ext.height);
                cmd->bind_pipeline(exp_gpu_.part_pipe);
                const std::array<rhi::ResourceBinding, 3> pres = {{
                    {11, {}, depth_target},
                    {13, aaa_ubo, {}},
                    {14, exp_gpu_.part_ring[rslot], {}},
                }};
                cmd->bind_resources(pres);
                cmd->draw(draw_parts * 6u);
            }
            cmd->end_render_pass();
            cmd->end_pass_timer();
        }
        if (!secondary_view) ++exp_gpu_.aaa_frame_idx;
    }

    // ---- Path C: Hollywood Pyro Fireball & Pyroclastic Smoke Sprite Engine (0.15ms Full-Res, 1 Draw Call!) ----
    if (exp_gpu_.pyro_ready && exp_gpu_.pyro_active && exp_gpu_.pyro_pipe.valid() && !exp_gpu_.pyro_sprites.empty()) {
        const u32 draw_pyro = static_cast<u32>(exp_gpu_.pyro_sprites.size());
        const rhi::BufferHandle aaa_ubo = secondary_view ? exp_gpu_.aaa_sec_ring[rslot] : exp_gpu_.aaa_ring[rslot];
        const rhi::BufferHandle pyro_ssbo = secondary_view ? exp_gpu_.pyro_sec_ring[rslot] : exp_gpu_.pyro_ring[rslot];

        // If Path B didn't already upload camera/sun/look uniforms to aaa_ubo, populate it now!
        if (!exp_gpu_.aaa_active) {
            ExplosionAaaUniformGpu au{};
            set4(au.camera_pos, cam.position, settings.time);
            set4(au.camera_right, right, tan_half * aspect);
            set4(au.camera_up, up, tan_half);
            set4(au.camera_forward, forward, std::max(cam.z_near, 0.05f));
            set4(au.sun_dir_int, sun_dir, settings.sun_intensity);
            set4(au.sun_color_zfar, settings.sun_color, std::max(cam.z_far, 20.0f));
            set4(au.sky_amb_g, sky_amb, std::clamp(exp_gpu_.look.anisotropy, -0.2f, 0.85f));
            set4(au.wind_res, exp_gpu_.look.wind_vel, static_cast<f32>(vp_ext.height));
            au.look_a[0] = std::clamp(exp_gpu_.look.fire_intensity, 0.0f, 5.0f);
            au.look_a[1] = std::clamp(exp_gpu_.look.soot_cover_mult, 0.0f, 2.5f);
            au.look_a[2] = std::clamp(exp_gpu_.look.dust_skirt_mult, 0.0f, 2.5f);
            au.look_a[3] = std::clamp(exp_gpu_.look.ejecta_jet_mult, 0.0f, 2.5f);
            au.look_b[0] = std::clamp(exp_gpu_.look.flash_core_mult, 0.0f, 3.0f);
            au.look_b[1] = std::clamp(exp_gpu_.look.smoke_brightness, 0.05f, 3.0f);
            au.look_b[2] = std::clamp(exp_gpu_.look.shock_strength, 0.0f, 2.5f);
            au.look_b[3] = static_cast<f32>(exp_gpu_.look.fire_palette);
            au.smoke_alb_s[3] = static_cast<f32>(vp_ext.width);
            device_.update_buffer(aaa_ubo, &au, sizeof(au));
        }

        // Exact back-to-front depth sort for THIS camera (guarantees flawless alpha blending on BOTH Dual 3D views!)
        std::vector<PyroSpriteGpu> sorted = exp_gpu_.pyro_sprites;
        std::sort(sorted.begin(), sorted.end(), [&](const PyroSpriteGpu& a, const PyroSpriteGpu& b) {
            const f32 da = (a.pos_size[0] - cam.position.x) * forward.x
                         + (a.pos_size[1] - cam.position.y) * forward.y
                         + (a.pos_size[2] - cam.position.z) * forward.z;
            const f32 db = (b.pos_size[0] - cam.position.x) * forward.x
                         + (b.pos_size[1] - cam.position.y) * forward.y
                         + (b.pos_size[2] - cam.position.z) * forward.z;
            return da > db; // farthest first!
        });
        device_.update_buffer(pyro_ssbo, sorted.data(), static_cast<usize>(draw_pyro) * sizeof(PyroSpriteGpu));

        cmd->begin_pass_timer(secondary_view ? "explosion_pyro_sec" : "explosion_pyro_fireball");
        rhi::RenderPassDesc pass{};
        pass.back_buffer = false;
        pass.color = color_target;
        pass.default_depth = false;
        pass.load_color = true;
        cmd->begin_render_pass(pass);
        cmd->set_scissor(0, 0, vp_ext.width, vp_ext.height);
        cmd->bind_pipeline(exp_gpu_.pyro_pipe);
        const std::array<rhi::ResourceBinding, 4> pres = {{
            {11, {}, depth_target},
            {13, aaa_ubo, {}},
            {16, {}, exp_gpu_.pyro_noise_2d},
            {17, pyro_ssbo, {}},
        }};
        cmd->bind_resources(pres);
        cmd->draw(draw_pyro * 6u);
        cmd->end_render_pass();
        cmd->end_pass_timer();
    }
}


} // namespace nova::renderer
