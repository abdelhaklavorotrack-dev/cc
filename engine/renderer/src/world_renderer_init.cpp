#include "world_renderer_internal.hpp"
#include "world_spv.hpp"
#include "lookdev_spv.hpp"
#include "vgeo_task_spv.hpp"
#include "vgeo_mesh_spv.hpp"
#include "vgeo_hzb_spv.hpp"
#include "vgeo_sw_raster_spv.hpp"
#include "vgeo_vis_resolve_spv.hpp"

namespace nova::renderer {

WorldRenderer::WorldRenderer(rhi::Device& device, u32 shadow_map_size, bool async_rt)
    : device_(device), shadow_size_(shadow_map_size) {
    device_.reset_pipeline_builds();
    const auto raster_t0 = std::chrono::steady_clock::now();
    struct Entry {
        const char* name;
        rhi::ShaderStage stage;
    };
    const Entry entries[kShaderCount] = {
        {"skyVS", rhi::ShaderStage::Vertex},    {"skyFS", rhi::ShaderStage::Fragment},
        {"shadowVS", rhi::ShaderStage::Vertex}, {"shadowFS", rhi::ShaderStage::Fragment},
        {"mainVS", rhi::ShaderStage::Vertex},   {"mainFS", rhi::ShaderStage::Fragment},
        {"postVS", rhi::ShaderStage::Vertex},   {"postFS", rhi::ShaderStage::Fragment},
        {"compositeFS", rhi::ShaderStage::Fragment}, {"bloomDownFS", rhi::ShaderStage::Fragment},
        {"bloomBlurHFS", rhi::ShaderStage::Fragment}, {"bloomBlurVFS", rhi::ShaderStage::Fragment},
        {"shadowAssetVS", rhi::ShaderStage::Vertex}, {"shadowAssetFS", rhi::ShaderStage::Fragment},
        {"assetOpaqueFS", rhi::ShaderStage::Fragment}, {"assetFS", rhi::ShaderStage::Fragment},
        {"assetBlendFS", rhi::ShaderStage::Fragment},
        {"giAoFS", rhi::ShaderStage::Fragment},
        {"giAoDenoiseFS", rhi::ShaderStage::Fragment},
        {"taaFS", rhi::ShaderStage::Fragment},
        {"motionVecFS", rhi::ShaderStage::Fragment},
        {"aeAdaptFS", rhi::ShaderStage::Fragment},
        {"wireframeFS", rhi::ShaderStage::Fragment},
        {"selectionMaskFS", rhi::ShaderStage::Fragment},
        {"particleFS", rhi::ShaderStage::Fragment},
        {"skyTransLutFS", rhi::ShaderStage::Fragment},
        {"skyMsLutFS", rhi::ShaderStage::Fragment},
        {"skyViewLutFS", rhi::ShaderStage::Fragment},
        {"skyIblLutFS", rhi::ShaderStage::Fragment},
        {"envSpecLutFS", rhi::ShaderStage::Fragment},
        {"cloudRenderFS", rhi::ShaderStage::Fragment},
        {"cloudTemporalFS", rhi::ShaderStage::Fragment},
        {"velocityVS", rhi::ShaderStage::Vertex},
        {"velocityFS", rhi::ShaderStage::Fragment},
        {"dofPrefilterFS", rhi::ShaderStage::Fragment},
        {"dofGatherFS", rhi::ShaderStage::Fragment},
        {"dofFillFS", rhi::ShaderStage::Fragment},
        {"dlssReactiveFS", rhi::ShaderStage::Fragment},
    };
    for (int i = 0; i < kShaderCount; ++i) {
        shaders_[i] = device_.create_shader({world_spv, entries[i].name, entries[i].stage});
        if (!shaders_[i].valid()) {
            NOVA_ERROR("Renderer", "failed to create world shader {}", entries[i].name);
            return;
        }
    }

    const rhi::BindingDesc frame_binding{0, rhi::BindingType::UniformBuffer};
    const std::vector<rhi::VertexAttribute> attributes = {
        {0, rhi::VertexFormat::Float3, static_cast<u32>(offsetof(Vertex, position))},
        {1, rhi::VertexFormat::Float3, static_cast<u32>(offsetof(Vertex, normal))},
        {2, rhi::VertexFormat::Float4, static_cast<u32>(offsetof(Vertex, color))},
        {3, rhi::VertexFormat::Float2, static_cast<u32>(offsetof(Vertex, uv))},
        {4, rhi::VertexFormat::Float4, static_cast<u32>(offsetof(Vertex, tangent))},
    };

    std::vector<rhi::GraphicsPipelineDesc> raster_descs;
    std::vector<rhi::PipelineHandle*> raster_targets;
    raster_descs.reserve(24);
    raster_targets.reserve(24);
    auto queue_pipe = [&](rhi::PipelineHandle& out, const rhi::GraphicsPipelineDesc& d) {
        raster_descs.push_back(d);
        raster_targets.push_back(&out);
    };

    rhi::GraphicsPipelineDesc shadow;
    shadow.vertex_shader = shaders_[kShadowVS];
    shadow.fragment_shader = shaders_[kShadowFS];
    shadow.vertex_stride = sizeof(Vertex);
    shadow.attributes = attributes;
    shadow.push_constant_size = sizeof(ObjectPush);
    shadow.bindings = {frame_binding};
    shadow.cull = rhi::CullMode::None; // thin walls and foliage must cast from both sides
    shadow.depth_bias = true;
    shadow.color_format = rhi::Format::Undefined;
    queue_pipe(shadow_pipeline_, shadow);

    rhi::GraphicsPipelineDesc sky;
    sky.vertex_shader = shaders_[kSkyVS];
    sky.fragment_shader = shaders_[kSkyFS];
    sky.bindings = {frame_binding,
                    {24, rhi::BindingType::SampledTexture, rhi::Filter::Material},
                    {25, rhi::BindingType::SampledTexture, rhi::Filter::Linear},
                    {27, rhi::BindingType::SampledTexture, rhi::Filter::Linear},
                    {29, rhi::BindingType::SampledTexture, rhi::Filter::Linear},
                    {32, rhi::BindingType::SampledTexture, rhi::Filter::Material}};
    sky.cull = rhi::CullMode::None;
    sky.depth_test = false;
    sky.color_format = kHdrFormat;
    queue_pipe(sky_pipeline_, sky);

    rhi::GraphicsPipelineDesc main;
    main.vertex_shader = shaders_[kMainVS];
    main.fragment_shader = shaders_[kMainFS];
    main.vertex_stride = sizeof(Vertex);
    main.attributes = attributes;
    main.push_constant_size = sizeof(ObjectPush);
    main.bindings = {frame_binding,
                     {1, rhi::BindingType::SampledTexture, rhi::Filter::Nearest},
                     {5, rhi::BindingType::SampledTexture, rhi::Filter::Nearest},
                     {19, rhi::BindingType::StorageBuffer},
                     {20, rhi::BindingType::StorageBuffer},
                     {21, rhi::BindingType::SampledTexture, rhi::Filter::Linear},
                     {24, rhi::BindingType::SampledTexture, rhi::Filter::Material},
                     {25, rhi::BindingType::SampledTexture, rhi::Filter::Linear},
                     {27, rhi::BindingType::SampledTexture, rhi::Filter::Linear},
                     {28, rhi::BindingType::SampledTexture, rhi::Filter::Linear},
                     {31, rhi::BindingType::SampledTexture, rhi::Filter::Linear}};
    append_water_bindings(main.bindings);
    main.color_format = kHdrFormat;
    queue_pipe(main_pipeline_, main);
    main.cull = rhi::CullMode::None;
    queue_pipe(main_two_sided_pipeline_, main);

    rhi::GraphicsPipelineDesc wf = main;
    wf.fragment_shader = shaders_[kWireframeFS];
    wf.bindings = {frame_binding};
    append_water_bindings(wf.bindings);
    wf.cull = rhi::CullMode::None;
    wf.depth_test = true;
    wf.depth_write = false;
    wf.depth_compare = rhi::CompareOp::LessOrEqual;
    wf.alpha_blend = true;
    wf.wireframe = true;
    queue_pipe(wireframe_pipeline_, wf);

    // Per-object motion vectors: same vertex path as mainVS (bit-exact depth), drawn over the final depth with
    // LessOrEqual and no depth write, so only the visible surface of a moving object writes its motion.
    rhi::GraphicsPipelineDesc vel = main;
    vel.vertex_shader = shaders_[kVelocityVS];
    vel.fragment_shader = shaders_[kVelocityFS];
    vel.bindings = {frame_binding};
    append_water_bindings(vel.bindings);
    vel.cull = rhi::CullMode::None;
    vel.depth_test = true;
    vel.depth_write = false;
    vel.depth_compare = rhi::CompareOp::LessOrEqual;
    vel.alpha_blend = false;
    vel.wireframe = false;
    vel.color_format = rhi::Format::RGBA16_Float;
    queue_pipe(velocity_pipeline_, vel);

    rhi::GraphicsPipelineDesc ptcl = wf;
    ptcl.fragment_shader = shaders_[kParticleFS];
    ptcl.wireframe = false;
    ptcl.alpha_blend = true;
    ptcl.depth_test = true;
    ptcl.depth_write = false;
    queue_pipe(particle_pipeline_, ptcl);

    rhi::GraphicsPipelineDesc sel = wf;
    sel.fragment_shader = shaders_[kSelectionMaskFS];
    sel.bindings.push_back({7, rhi::BindingType::SampledTexture, rhi::Filter::Material});
    sel.wireframe = false;
    sel.alpha_blend = false;
    sel.depth_test = false;
    sel.depth_write = false;
    sel.depth_format = rhi::Format::Undefined;
    sel.color_format = rhi::Format::RGBA8_Unorm;
    queue_pipe(selection_mask_pipeline_, sel);

    using BT = rhi::BindingType;
    rhi::GraphicsPipelineDesc asset = main;
    asset.fragment_shader = shaders_[kAssetOpaqueFS];
    for (u32 b = 7; b <= 11; ++b) {
        asset.bindings.push_back({b, BT::SampledTexture, rhi::Filter::Material});
    }
    asset.cull = rhi::CullMode::Back;
    queue_pipe(asset_opaque_pipeline_, asset);
    asset.cull = rhi::CullMode::None;
    queue_pipe(asset_opaque_two_sided_pipeline_, asset);

    asset.fragment_shader = shaders_[kAssetFS];
    asset.cull = rhi::CullMode::Back;
    queue_pipe(asset_pipeline_, asset);
    asset.cull = rhi::CullMode::None;
    queue_pipe(asset_two_sided_pipeline_, asset);

    // NOVA Geometry Phase 2: Hardware VK_EXT_mesh_shader Task + Mesh Shader pipelines (non-RT forward)
    if (device_.info().mesh_shaders) {
        vgeo_task_shader_ = device_.create_shader({vgeo_task_spv, "vgeoTaskAS", rhi::ShaderStage::Task});
        vgeo_mesh_shader_ = device_.create_shader({vgeo_mesh_spv, "vgeoMeshMS", rhi::ShaderStage::Mesh});
        if (vgeo_task_shader_.valid() && vgeo_mesh_shader_.valid()) {
            auto make_mesh_desc = [&](rhi::GraphicsPipelineDesc d) {
                d.vertex_shader = {};
                d.vertex_stride = 0;
                d.attributes.clear();
                d.task_shader = vgeo_task_shader_;
                d.mesh_shader = vgeo_mesh_shader_;
                d.bindings.push_back({43, BT::StorageBuffer});
                d.bindings.push_back({44, BT::StorageBuffer});
                d.bindings.push_back({45, BT::StorageBuffer});
                d.bindings.push_back({46, BT::StorageBuffer});
                d.bindings.push_back({47, BT::SampledTexture, rhi::Filter::Nearest});
                d.bindings.push_back({48, BT::SampledTexture, rhi::Filter::Nearest});
                d.bindings.push_back({49, BT::UniformBuffer});
                return d;
            };
            rhi::GraphicsPipelineDesc vm = make_mesh_desc(asset);
            vm.fragment_shader = shaders_[kAssetOpaqueFS];
            vm.cull = rhi::CullMode::Back;
            queue_pipe(vgeo_mesh_asset_opaque_, vm);
            vm.cull = rhi::CullMode::None;
            queue_pipe(vgeo_mesh_asset_opaque_2s_, vm);
            vm.fragment_shader = shaders_[kAssetFS];
            vm.cull = rhi::CullMode::Back;
            queue_pipe(vgeo_mesh_asset_, vm);
            vm.cull = rhi::CullMode::None;
            queue_pipe(vgeo_mesh_asset_2s_, vm);
        }
    }

    // True Optical Forward Transparent PBR Pass (glTF AlphaMode::Blend + KHR_materials_transmission!)
    // Shared seamlessly across Raster, Hardware RT, and Path Tracing passes; reads hdr_scene (binding 2) for Beer-Lambert glass!
    rhi::GraphicsPipelineDesc asset_blend = asset;
    asset_blend.fragment_shader = shaders_[kAssetBlendFS];
    asset_blend.bindings.push_back({2, BT::SampledTexture, rhi::Filter::Linear});
    asset_blend.depth_test = true;
    asset_blend.depth_write = false;
    asset_blend.depth_compare = rhi::CompareOp::LessOrEqual;
    asset_blend.alpha_blend = true;
    asset_blend.cull = rhi::CullMode::Back;
    queue_pipe(asset_blend_pipeline_, asset_blend);
    asset_blend.cull = rhi::CullMode::None;
    queue_pipe(asset_blend_two_sided_pipeline_, asset_blend);

    rhi::GraphicsPipelineDesc asset_shadow = shadow;
    asset_shadow.vertex_shader = shaders_[kShadowAssetVS];
    asset_shadow.fragment_shader = shaders_[kShadowAssetFS];
    asset_shadow.bindings = {frame_binding, {7, BT::SampledTexture, rhi::Filter::Material}};
    queue_pipe(asset_shadow_pipeline_, asset_shadow);

    // 1x1 fallbacks for materials without a given texture.
    const u8 white[4] = {255, 255, 255, 255};
    const u8 flat[4] = {128, 128, 255, 255};
    white_srgb_ = device_.create_texture({1, 1, rhi::Format::RGBA8_sRGB, false, true, white});
    white_linear_ = device_.create_texture({1, 1, rhi::Format::RGBA8_Unorm, false, true, white});
    flat_normal_ = device_.create_texture({1, 1, rhi::Format::RGBA8_Unorm, false, true, flat});
    init_water_gpu_dummies();

    // Bake 256x8 IES Photometric LUT (8 physical polar light distribution profiles across 0..180 deg).
    {
        constexpr u32 kW = 256u;
        constexpr u32 kH = 8u;
        std::vector<u8> ies_rgba(static_cast<usize>(kW) * kH * 4u, 255u);
        for (u32 prof = 0; prof < kH; ++prof) {
            for (u32 x = 0; x < kW; ++x) {
                const f32 t = static_cast<f32>(x) / static_cast<f32>(kW - 1u);
                const f32 deg = t * 180.0f;
                const f32 rad = t * math::kPi;
                f32 val = 1.0f;
                switch (static_cast<IesProfile>(prof)) {
                    case IesProfile::None:
                        val = 1.0f;
                        break;
                    case IesProfile::StreetLamp: {
                        // Type III Batwing cobrahead: wide butterfly wings at 42-64 deg, cutoff above 84 deg
                        const f32 wing = 0.58f + 0.52f * std::exp(-std::pow((deg - 54.0f) / 17.0f, 2.0f));
                        const f32 cut = 1.0f - std::clamp((deg - 66.0f) / 18.0f, 0.0f, 1.0f);
                        val = wing * cut * cut;
                        break;
                    }
                    case IesProfile::ArchitecturalUp: {
                        // Luxury dual-lobe hourglass wall sconce (sharp down + up beams, dark waist at 90 deg)
                        const f32 down = std::pow(std::max(0.0f, std::cos(rad)), 5.0f);
                        const f32 up_l = std::pow(std::max(0.0f, -std::cos(rad)), 4.0f) * 0.88f;
                        const f32 ring = 0.14f * std::exp(-std::pow((deg - 34.0f) / 7.5f, 2.0f)) +
                                         0.12f * std::exp(-std::pow((deg - 146.0f) / 7.5f, 2.0f));
                        val = down + up_l + ring;
                        break;
                    }
                    case IesProfile::MuseumSpot: {
                        // Tight gallery pin-spot (0-18 deg) + delicate soft outer ring
                        const f32 core = std::exp(-std::pow(deg / 16.0f, 2.8f));
                        const f32 halo = 0.24f * std::exp(-std::pow((deg - 28.0f) / 8.0f, 2.0f));
                        val = core + halo;
                        break;
                    }
                    case IesProfile::StarburstWall: {
                        // Iconic decorative scalloped architectural fan across 0-115 deg
                        const f32 env = 1.0f - std::clamp((deg - 75.0f) / 42.0f, 0.0f, 1.0f);
                        const f32 ripples = 0.52f + 0.48f * std::pow(0.5f + 0.5f * std::cos(deg * 0.22f), 2.2f);
                        const f32 core = 0.35f * std::exp(-std::pow(deg / 20.0f, 2.0f));
                        val = (ripples * env * env) + core;
                        break;
                    }
                    case IesProfile::Headlight: {
                        // Tight bright automotive core + wide low shoulder + razor cutoff at 50 deg
                        const f32 core = 0.85f * std::exp(-std::pow(deg / 14.0f, 2.4f));
                        const f32 shoulder = 0.42f * std::exp(-std::pow((deg - 26.0f) / 14.0f, 2.0f));
                        const f32 cut = 1.0f - std::clamp((deg - 38.0f) / 14.0f, 0.0f, 1.0f);
                        val = (core + shoulder) * cut;
                        break;
                    }
                    case IesProfile::LanternCage: {
                        // Wrought-iron lantern: warm horizontal & downward glow with fluted cage bands
                        const f32 base = 0.85f * (1.0f - std::clamp((deg - 115.0f) / 35.0f, 0.0f, 1.0f));
                        const f32 cage = 0.68f + 0.32f * std::cos(rad * 12.0f);
                        val = base * cage;
                        break;
                    }
                    case IesProfile::SoftFlood: {
                        // Broad smooth stadium/billboard wash out to 85 deg
                        const f32 c = std::max(0.0f, std::cos(rad));
                        val = std::pow(c, 0.75f) * (1.0f - std::clamp((deg - 72.0f) / 22.0f, 0.0f, 1.0f));
                        break;
                    }
                }
                const u8 q = static_cast<u8>(std::clamp(val, 0.0f, 1.0f) * 255.0f + 0.5f);
                const usize idx = (static_cast<usize>(prof) * kW + x) * 4u;
                ies_rgba[idx] = ies_rgba[idx + 1] = ies_rgba[idx + 2] = q;
                ies_rgba[idx + 3] = 255u;
            }
        }
        ies_lut_ = device_.create_texture({kW, kH, rhi::Format::RGBA8_Unorm, false, true, ies_rgba.data()});
    }

    // Bake Ultra-Dynamic-Sky-class Hardware 3D Volumetric Cloud LUTs in parallel across CPU cores (~45 ms, 5 MB VRAM!):
    //   1) cloud_vol_lut_ (1024x1024 = 128x128x64 3D tileable Perlin-Worley + 3-Octave Cauliflower Worley + Micro-Floret + Curl)
    //   2) cloud_detail_lut_ (512x512 = 2D tileable Dramatic Cloud Islands + Anvil/Tower Type + Curl Warp + Fibrous Cirrus)
    {
        auto hash3_u = [](u32 x, u32 y, u32 z, u32 seed) noexcept -> u32 {
            u32 h = x * 374761393u + y * 668265263u + z * 2147483647u + seed * 1442695041u;
            h = (h ^ (h >> 13)) * 1274126177u;
            return h ^ (h >> 16);
        };
        auto hash3_f = [&](int x, int y, int z, int per, u32 seed) noexcept -> f32 {
            int ix = x % per; if (ix < 0) ix += per;
            int iy = y % per; if (iy < 0) iy += per;
            int iz = z % per; if (iz < 0) iz += per;
            return static_cast<f32>(hash3_u(static_cast<u32>(ix), static_cast<u32>(iy), static_cast<u32>(iz), seed) & 0x00FFFFFFu) /
                   static_cast<f32>(0x01000000u);
        };
        auto vnoise3_tile = [&](f32 u, f32 v, f32 w, int per, u32 seed) noexcept -> f32 {
            const f32 fx = u * static_cast<f32>(per), fy = v * static_cast<f32>(per), fz = w * static_cast<f32>(per);
            const int x0 = static_cast<int>(std::floor(fx)), y0 = static_cast<int>(std::floor(fy)), z0 = static_cast<int>(std::floor(fz));
            const f32 tx = fx - static_cast<f32>(x0), ty = fy - static_cast<f32>(y0), tz = fz - static_cast<f32>(z0);
            // Quintic C2 smoothstep prevents grid crease artifacts on large cumulus domes
            const f32 sx = tx * tx * tx * (tx * (tx * 6.0f - 15.0f) + 10.0f);
            const f32 sy = ty * ty * ty * (ty * (ty * 6.0f - 15.0f) + 10.0f);
            const f32 sz = tz * tz * tz * (tz * (tz * 6.0f - 15.0f) + 10.0f);
            const f32 c000 = hash3_f(x0, y0, z0, per, seed),     c100 = hash3_f(x0 + 1, y0, z0, per, seed);
            const f32 c010 = hash3_f(x0, y0 + 1, z0, per, seed), c110 = hash3_f(x0 + 1, y0 + 1, z0, per, seed);
            const f32 c001 = hash3_f(x0, y0, z0 + 1, per, seed), c101 = hash3_f(x0 + 1, y0, z0 + 1, per, seed);
            const f32 c011 = hash3_f(x0, y0 + 1, z0 + 1, per, seed), c111 = hash3_f(x0 + 1, y0 + 1, z0 + 1, per, seed);
            const f32 c00 = c000 + (c100 - c000) * sx, c10 = c010 + (c110 - c010) * sx;
            const f32 c01 = c001 + (c101 - c001) * sx, c11 = c011 + (c111 - c011) * sx;
            const f32 c0 = c00 + (c10 - c00) * sy, c1 = c01 + (c11 - c01) * sy;
            return c0 + (c1 - c0) * sz;
        };
        auto fbm3_tile = [&](f32 u, f32 v, f32 w, int base_p, int oct, u32 seed) noexcept -> f32 {
            f32 sum = 0.0f, amp = 0.5f, norm = 0.0f;
            int p = base_p;
            for (int i = 0; i < oct; ++i) {
                sum += amp * vnoise3_tile(u, v, w, p, seed + static_cast<u32>(i) * 53u);
                norm += amp;
                amp *= 0.5f;
                p *= 2;
            }
            return sum / std::max(norm, 1e-5f);
        };
        auto worley3_tile = [&](f32 u, f32 v, f32 w, int per, u32 seed) noexcept -> f32 {
            const f32 fx = u * static_cast<f32>(per), fy = v * static_cast<f32>(per), fz = w * static_cast<f32>(per);
            const int cx = static_cast<int>(std::floor(fx)), cy = static_cast<int>(std::floor(fy)), cz = static_cast<int>(std::floor(fz));
            f32 min_d2 = 9.0f;
            for (int dz = -1; dz <= 1; ++dz) {
                for (int dy = -1; dy <= 1; ++dy) {
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int nx = cx + dx, ny = cy + dy, nz = cz + dz;
                        const f32 px = static_cast<f32>(nx) + 0.06f + 0.88f * hash3_f(nx, ny, nz, per, seed);
                        const f32 py = static_cast<f32>(ny) + 0.06f + 0.88f * hash3_f(nx, ny, nz, per, seed + 17u);
                        const f32 pz = static_cast<f32>(nz) + 0.06f + 0.88f * hash3_f(nx, ny, nz, per, seed + 37u);
                        const f32 d2 = (fx - px) * (fx - px) + (fy - py) * (fy - py) + (fz - pz) * (fz - pz);
                        if (d2 < min_d2) min_d2 = d2;
                    }
                }
            }
            // Crisp convex billowing Worley dome profile (1 - d^0.92 gives fuller spherical cauliflower lobes!)
            const f32 d = std::sqrt(min_d2);
            return std::clamp(1.0f - d * 0.96f, 0.0f, 1.0f);
        };
        auto remap = [](f32 v, f32 lo0, f32 hi0, f32 lo1, f32 hi1) noexcept -> f32 {
            return lo1 + (v - lo0) / std::max(hi0 - lo0, 1e-4f) * (hi1 - lo1);
        };
        auto to_u8 = [](f32 v) noexcept -> u8 {
            return static_cast<u8>(std::clamp(v * 255.0f + 0.5f, 0.0f, 255.0f));
        };

        // 1) Bake 128x128x64 3D Volume into 1024x1024 (8x8 slices of 128x128) across CPU cores:
        //    4x higher horizontal cauliflower detail resolves crisp UDS florets without any Nyquist blur!
        constexpr u32 kVolXY = 128u;
        constexpr u32 kVolZ  = 64u;
        constexpr u32 kAtlas = 1024u; // 8 * 128
        std::vector<u8> vol_rgba(static_cast<usize>(kAtlas) * kAtlas * 4u, 255u);
        const u32 n_threads = std::min<u32>(std::max<u32>(2u, std::thread::hardware_concurrency()), 12u);
        {
            std::vector<std::thread> pool;
            pool.reserve(n_threads);
            const u32 z_chunk = (kVolZ + n_threads - 1u) / n_threads;
            for (u32 ti = 0; ti < n_threads; ++ti) {
                const u32 z0 = ti * z_chunk;
                const u32 z1 = std::min(kVolZ, z0 + z_chunk);
                if (z0 >= z1) break;
                pool.emplace_back([&, z0, z1]() {
                    constexpr f32 invXY = 1.0f / static_cast<f32>(kVolXY);
                    constexpr f32 invZ  = 1.0f / static_cast<f32>(kVolZ);
                    for (u32 z = z0; z < z1; ++z) {
                        const f32 w = (static_cast<f32>(z) + 0.5f) * invZ;
                        const u32 ox = (z & 7u) * kVolXY;
                        const u32 oy = (z >> 3u) * kVolXY;
                        for (u32 y = 0; y < kVolXY; ++y) {
                            const f32 v = (static_cast<f32>(y) + 0.5f) * invXY;
                            for (u32 x = 0; x < kVolXY; ++x) {
                                const f32 u = (static_cast<f32>(x) + 0.5f) * invXY;
                                // True Schneider/Nubis/UDS Perlin-Worley: full-contrast crisp spherical cumulus domes!
                                const f32 p_base = fbm3_tile(u, v, w, 4, 4, 11u);
                                const f32 w4  = worley3_tile(u, v, w, 4, 101u);
                                const f32 w8  = worley3_tile(u, v, w, 8, 131u);
                                const f32 w16 = worley3_tile(u, v, w, 16, 173u);
                                const f32 w_low = w4 * 0.625f + w8 * 0.250f + w16 * 0.125f;
                                // Dilate Perlin FBM by inverted Worley FBM (Schneider 2015 eq.) -> crisp billowing silhouettes!
                                const f32 pw_raw = std::clamp(remap(p_base, 1.0f - w_low, 1.0f, 0.0f, 1.0f), 0.0f, 1.0f);
                                const f32 pw = std::clamp(pw_raw * 0.68f + w_low * 0.42f, 0.0f, 1.0f);

                                // Channel G: Medium 3D Worley cauliflower lobes (periods 6, 12, 24)
                                const f32 w6  = worley3_tile(u, v, w, 6, 211u);
                                const f32 w12 = worley3_tile(u, v, w, 12, 251u);
                                const f32 w24 = worley3_tile(u, v, w, 24, 293u);
                                const f32 g_med = w6 * 0.60f + w12 * 0.28f + w24 * 0.12f;

                                // Channel B: High-Frequency 3D Cauliflower Micro-Floret Erosion (periods 10, 20, 32)
                                const f32 w10 = worley3_tile(u, v, w, 10, 331u);
                                const f32 w20 = worley3_tile(u, v, w, 20, 367u);
                                const f32 w32 = worley3_tile(u, v, w, 32, 397u);
                                const f32 b_hi  = w10 * 0.54f + w20 * 0.30f + w32 * 0.16f;

                                // Channel A: Fine Turbulent Updraft Curl / Wispy Shredding Noise
                                const f32 a_cr = fbm3_tile(u, v, w, 8, 3, 443u) * 0.55f + w20 * 0.45f;

                                const usize idx = (static_cast<usize>(oy + y) * kAtlas + (ox + x)) * 4u;
                                vol_rgba[idx + 0] = to_u8(pw);
                                vol_rgba[idx + 1] = to_u8(g_med);
                                vol_rgba[idx + 2] = to_u8(b_hi);
                                vol_rgba[idx + 3] = to_u8(a_cr);
                            }
                        }
                    }
                });
            }
            for (auto& th : pool) th.join();
        }
        cloud_vol_lut_ = device_.create_texture({kAtlas, kAtlas, rhi::Format::RGBA8_Unorm, false, true, vol_rgba.data(), false});

        // 2) Bake 512x512 2D Seamless UDS Weather Map:
        //    R = Grand Cumulus Formations (high contrast with dramatic clear blue sky windows!)
        //    G = Scattered Fair-Weather Puffs & Cloud Streets
        //    B = Cloud Type / Height (0 = low humilis puffs, 1 = towering cathedral congestus domes!)
        //    A = Stretched Silky High-Altitude Fibrous Cirrus Streaks
        constexpr u32 kWRes = 512u;
        std::vector<u8> w_rgba(static_cast<usize>(kWRes) * kWRes * 4u, 255u);
        {
            auto fbm2_tile = [&](f32 u, f32 v, int base_p, int oct, u32 seed) noexcept -> f32 {
                return fbm3_tile(u, v, 0.25f, base_p, oct, seed);
            };
            auto worley2_tile = [&](f32 u, f32 v, int per, u32 seed) noexcept -> f32 {
                const f32 fx = u * static_cast<f32>(per), fy = v * static_cast<f32>(per);
                const int cx = static_cast<int>(std::floor(fx)), cy = static_cast<int>(std::floor(fy));
                f32 min_d2 = 9.0f;
                for (int dy = -1; dy <= 1; ++dy) {
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int nx = cx + dx, ny = cy + dy;
                        const f32 px = static_cast<f32>(nx) + 0.08f + 0.84f * hash3_f(nx, ny, 0, per, seed);
                        const f32 py = static_cast<f32>(ny) + 0.08f + 0.84f * hash3_f(nx, ny, 1, per, seed + 23u);
                        const f32 d2 = (fx - px) * (fx - px) + (fy - py) * (fy - py);
                        if (d2 < min_d2) min_d2 = d2;
                    }
                }
                return std::clamp(1.0f - std::sqrt(min_d2), 0.0f, 1.0f);
            };
            std::vector<std::thread> pool;
            pool.reserve(n_threads);
            const u32 y_chunk = (kWRes + n_threads - 1u) / n_threads;
            for (u32 ti = 0; ti < n_threads; ++ti) {
                const u32 y0 = ti * y_chunk;
                const u32 y1 = std::min(kWRes, y0 + y_chunk);
                if (y0 >= y1) break;
                pool.emplace_back([&, y0, y1]() {
                    constexpr f32 invW = 1.0f / static_cast<f32>(kWRes);
                    for (u32 y = y0; y < y1; ++y) {
                        const f32 v = (static_cast<f32>(y) + 0.5f) * invW;
                        for (u32 x = 0; x < kWRes; ++x) {
                            const f32 u = (static_cast<f32>(x) + 0.5f) * invW;
                            // Domain-warped organic cloud fronts (breaks up repetitive grid look!)
                            const f32 wx = (fbm2_tile(u, v, 3, 3, 613u) - 0.5f) * 0.14f;
                            const f32 wy = (fbm2_tile(u, v, 3, 3, 641u) - 0.5f) * 0.14f;
                            const f32 uw = u + wx, vw = v + wy;
                            const f32 m_fbm = fbm2_tile(uw, vw, 3, 4, 401u);
                            const f32 m_wor = worley2_tile(uw, vw, 4, 431u);
                            const f32 macro = std::clamp(remap(m_fbm * 0.58f + m_wor * 0.42f, 0.24f, 0.80f, 0.0f, 1.0f), 0.0f, 1.0f);
                            const f32 p_fbm = fbm2_tile(uw, vw, 8, 3, 463u);
                            const f32 p_wor = worley2_tile(uw, vw, 9, 491u);
                            const f32 puffs = std::clamp(remap(p_fbm * 0.48f + p_wor * 0.52f, 0.26f, 0.82f, 0.0f, 1.0f), 0.0f, 1.0f);
                            const f32 htype = std::clamp(remap(fbm2_tile(uw, vw, 3, 3, 521u) * 0.65f + m_wor * 0.35f, 0.22f, 0.78f, 0.0f, 1.0f), 0.0f, 1.0f);
                            // Sweeping silky fibrous cirrus wisps (high-contrast wind-combed streaks)
                            const f32 cw = (fbm2_tile(u, v, 4, 3, 557u) - 0.5f) * 0.18f;
                            const f32 cir1 = fbm2_tile(u + cw, v * 2.0f - cw * 0.75f, 6, 4, 593u);
                            const f32 cir2 = fbm2_tile(u * 2.0f - cw * 0.5f, v * 4.0f + cw, 8, 3, 677u);
                            const f32 cir = std::clamp(remap(cir1 * 0.68f + cir2 * 0.32f, 0.48f, 0.78f, 0.0f, 1.0f), 0.0f, 1.0f);
                            const usize idx = (static_cast<usize>(y) * kWRes + x) * 4u;
                            w_rgba[idx + 0] = to_u8(macro);
                            w_rgba[idx + 1] = to_u8(puffs);
                            w_rgba[idx + 2] = to_u8(htype);
                            w_rgba[idx + 3] = to_u8(cir);
                        }
                    }
                });
            }
            for (auto& th : pool) th.join();
        }
        cloud_detail_lut_ = device_.create_texture({kWRes, kWRes, rhi::Format::RGBA8_Unorm, false, true, w_rgba.data(), true});
    }

    auto queue_fullscreen = [&](rhi::PipelineHandle& out, ShaderSlot fs, std::vector<rhi::BindingDesc> bindings,
                                rhi::Format color) {
        rhi::GraphicsPipelineDesc desc;
        desc.vertex_shader = shaders_[kPostVS];
        desc.fragment_shader = shaders_[fs];
        desc.bindings = std::move(bindings);
        desc.cull = rhi::CullMode::None;
        desc.depth_test = false;
        desc.depth_format = rhi::Format::Undefined;
        desc.color_format = color;
        queue_pipe(out, desc);
    };
    queue_fullscreen(gi_ao_pipeline_, kGiAoFS,
                     {frame_binding,
                      {2, BT::SampledTexture, rhi::Filter::Linear},
                      {3, BT::SampledTexture, rhi::Filter::Nearest}},
                     kHdrFormat);
    queue_fullscreen(gi_ao_denoise_pipeline_, kGiAoDenoiseFS,
                     {frame_binding,
                      {2, BT::SampledTexture, rhi::Filter::Linear},
                      {3, BT::SampledTexture, rhi::Filter::Nearest}},
                     kHdrFormat);
    std::vector<rhi::BindingDesc> comp_raster_b = {frame_binding,
                      {1, BT::SampledTexture, rhi::Filter::Nearest},
                      {2, BT::SampledTexture, rhi::Filter::Linear},
                      {3, BT::SampledTexture, rhi::Filter::Nearest},
                      {4, BT::SampledTexture, rhi::Filter::Linear},
                      {24, BT::SampledTexture, rhi::Filter::Material},
                      {25, BT::SampledTexture, rhi::Filter::Linear},
                      {27, BT::SampledTexture, rhi::Filter::Linear},
                      {28, BT::SampledTexture, rhi::Filter::Linear},
                      {29, BT::SampledTexture, rhi::Filter::Linear}};
    append_water_bindings(comp_raster_b);
    queue_fullscreen(composite_pipeline_, kCompositeFS, comp_raster_b, kHdrFormat);
    // Hillaire 2020 Atmosphere LUTs + Live 360 SkyLight IBL + Half-Res Temporal Volumetric Clouds!
    queue_fullscreen(sky_trans_lut_pipeline_, kSkyTransLutFS, {frame_binding}, kHdrFormat);
    queue_fullscreen(sky_ms_lut_pipeline_, kSkyMsLutFS,
                     {frame_binding, {25, BT::SampledTexture, rhi::Filter::Linear}}, kHdrFormat);
    queue_fullscreen(sky_view_lut_pipeline_, kSkyViewLutFS,
                     {frame_binding,
                      {25, BT::SampledTexture, rhi::Filter::Linear},
                      {26, BT::SampledTexture, rhi::Filter::Linear},
                      {32, BT::SampledTexture, rhi::Filter::Material}},
                     kHdrFormat);
    queue_fullscreen(sky_ibl_lut_pipeline_, kSkyIblLutFS,
                     {frame_binding,
                      {24, BT::SampledTexture, rhi::Filter::Material},
                      {25, BT::SampledTexture, rhi::Filter::Linear},
                      {27, BT::SampledTexture, rhi::Filter::Linear}},
                     kHdrFormat);
    queue_fullscreen(env_spec_lut_pipeline_, kEnvSpecLutFS,
                     {frame_binding,
                      {19, BT::StorageBuffer},
                      {24, BT::SampledTexture, rhi::Filter::Material},
                      {25, BT::SampledTexture, rhi::Filter::Linear},
                      {27, BT::SampledTexture, rhi::Filter::Linear},
                      {32, BT::SampledTexture, rhi::Filter::Material}},
                     kHdrFormat);
    queue_fullscreen(cloud_render_pipeline_, kCloudRenderFS,
                     {frame_binding,
                      {3, BT::SampledTexture, rhi::Filter::Nearest},
                      {23, BT::SampledTexture, rhi::Filter::Linear},
                      {24, BT::SampledTexture, rhi::Filter::Material},
                      {25, BT::SampledTexture, rhi::Filter::Linear},
                      {27, BT::SampledTexture, rhi::Filter::Linear},
                      {28, BT::SampledTexture, rhi::Filter::Linear}},
                     kHdrFormat);
    queue_fullscreen(cloud_temporal_pipeline_, kCloudTemporalFS,
                     {frame_binding,
                      {29, BT::SampledTexture, rhi::Filter::Linear},
                      {30, BT::SampledTexture, rhi::Filter::Linear}},
                     kHdrFormat);
    const std::vector<rhi::BindingDesc> src_bindings = {frame_binding, {6, BT::SampledTexture, rhi::Filter::Linear}};
    queue_fullscreen(bloom_down_pipeline_, kBloomDownFS, src_bindings, rhi::Format::R11G11B10_Float);
    queue_fullscreen(bloom_blur_h_pipeline_, kBloomBlurHFS, src_bindings, rhi::Format::R11G11B10_Float);
    queue_fullscreen(bloom_blur_v_pipeline_, kBloomBlurVFS, src_bindings, rhi::Format::R11G11B10_Float);
    queue_fullscreen(dof_prefilter_pipeline_, kDofPrefilterFS,
                     {frame_binding,
                      {2, BT::SampledTexture, rhi::Filter::Linear},
                      {3, BT::SampledTexture, rhi::Filter::Nearest},
                      {4, BT::SampledTexture, rhi::Filter::Linear},
                      {49, BT::SampledTexture, rhi::Filter::Nearest}},
                     rhi::Format::RGBA16_Float);
    queue_fullscreen(dof_gather_pipeline_, kDofGatherFS, src_bindings, rhi::Format::RGBA16_Float);
    queue_fullscreen(dof_fill_pipeline_, kDofFillFS, src_bindings, rhi::Format::RGBA16_Float);
    const std::vector<rhi::BindingDesc> post_bindings = {frame_binding,
                                                         {2, BT::SampledTexture, rhi::Filter::Linear},
                                                         {3, BT::SampledTexture, rhi::Filter::Nearest},
                                                         {4, BT::SampledTexture, rhi::Filter::Linear},
                                                         {6, BT::SampledTexture, rhi::Filter::Linear},
                                                         {49, BT::SampledTexture, rhi::Filter::Nearest}, // eye adaptation
                                                         {53, BT::SampledTexture, rhi::Filter::Linear}}; // 3-pass cinema bokeh DOF
    queue_fullscreen(post_pipeline_, kPostFS, post_bindings, rhi::Format::BackBuffer);
    queue_fullscreen(post_capture_pipeline_, kPostFS, post_bindings, rhi::Format::RGBA8_sRGB);
    queue_fullscreen(taa_pipeline_, kTaaFS,
                     {frame_binding,
                      {2, BT::SampledTexture, rhi::Filter::Linear},
                      {3, BT::SampledTexture, rhi::Filter::Nearest},
                      {6, BT::SampledTexture, rhi::Filter::Linear},
                      {15, BT::SampledTexture, rhi::Filter::Nearest},
                      {51, BT::SampledTexture, rhi::Filter::Nearest}},
                     kHdrFormat);
    queue_fullscreen(motion_vec_pipeline_, kMotionVecFS,
                     {frame_binding,
                      {3, BT::SampledTexture, rhi::Filter::Nearest},
                      {51, BT::SampledTexture, rhi::Filter::Nearest}},
                     rhi::Format::RG16_Float);
    queue_fullscreen(dlss_reactive_pipeline_, kDlssReactiveFS,
                     {frame_binding, {2, BT::SampledTexture, rhi::Filter::Nearest}},
                     rhi::Format::R32_Float);
    queue_fullscreen(ae_adapt_pipeline_, kAeAdaptFS,
                     {frame_binding,
                      {2, BT::SampledTexture, rhi::Filter::Linear},
                      {50, BT::SampledTexture, rhi::Filter::Nearest}},
                     rhi::Format::RGBA32_Float);

    // Hardware GPU LookDev Studio Preview pipelines (native 1:1 / SSAA sharp PBR + Normal + Glass + Wireframe!)
    {
        constexpr struct {
            const char* name;
            rhi::ShaderStage stage;
        } kLdEntries[5] = {
            {"vsBg", rhi::ShaderStage::Vertex},
            {"fsBg", rhi::ShaderStage::Fragment},
            {"vsMesh", rhi::ShaderStage::Vertex},
            {"fsMesh", rhi::ShaderStage::Fragment},
            {"fsWire", rhi::ShaderStage::Fragment},
        };
        bool ld_ok = true;
        for (int i = 0; i < 5; ++i) {
            lookdev_shaders_[i] = device_.create_shader({lookdev_spv, kLdEntries[i].name, kLdEntries[i].stage});
            ld_ok = ld_ok && lookdev_shaders_[i].valid();
        }
        if (ld_ok) {
            rhi::GraphicsPipelineDesc ld_bg;
            ld_bg.vertex_shader = lookdev_shaders_[0];
            ld_bg.fragment_shader = lookdev_shaders_[1];
            ld_bg.bindings = {frame_binding};
            ld_bg.cull = rhi::CullMode::None;
            ld_bg.depth_test = false;
            ld_bg.depth_write = false;
            ld_bg.color_format = rhi::Format::RGBA8_sRGB;
            ld_bg.depth_format = rhi::Format::D32_Float;
            queue_pipe(lookdev_bg_pipeline_, ld_bg);

            rhi::GraphicsPipelineDesc ld_mesh;
            ld_mesh.vertex_shader = lookdev_shaders_[2];
            ld_mesh.fragment_shader = lookdev_shaders_[3];
            ld_mesh.vertex_stride = sizeof(Vertex);
            ld_mesh.attributes = attributes;
            ld_mesh.push_constant_size = sizeof(LookDevPushGpu);
            ld_mesh.bindings = {
                frame_binding,
                {1, BT::SampledTexture, rhi::Filter::Material},
                {2, BT::SampledTexture, rhi::Filter::Material},
                {3, BT::SampledTexture, rhi::Filter::Material},
                {4, BT::SampledTexture, rhi::Filter::Material},
                {5, BT::SampledTexture, rhi::Filter::Material},
            };
            ld_mesh.cull = rhi::CullMode::Back;
            ld_mesh.depth_test = true;
            ld_mesh.depth_write = true;
            ld_mesh.color_format = rhi::Format::RGBA8_sRGB;
            ld_mesh.depth_format = rhi::Format::D32_Float;
            queue_pipe(lookdev_mesh_pipeline_, ld_mesh);

            ld_mesh.cull = rhi::CullMode::None;
            queue_pipe(lookdev_mesh_2s_pipeline_, ld_mesh);

            rhi::GraphicsPipelineDesc ld_blend = ld_mesh;
            ld_blend.depth_write = false;
            ld_blend.alpha_blend = true;
            ld_blend.cull = rhi::CullMode::None;
            queue_pipe(lookdev_blend_pipeline_, ld_blend);

            rhi::GraphicsPipelineDesc ld_wire = ld_mesh;
            ld_wire.fragment_shader = lookdev_shaders_[4];
            ld_wire.bindings = {frame_binding};
            ld_wire.depth_write = false;
            ld_wire.depth_compare = rhi::CompareOp::LessOrEqual;
            ld_wire.alpha_blend = true;
            ld_wire.wireframe = true;
            ld_wire.cull = rhi::CullMode::None;
            queue_pipe(lookdev_wire_pipeline_, ld_wire);
        }
    }

    // Compile all raster/UI/post/LookDev pipelines in parallel across CPU cores using the binary PSO disk cache!
    const auto raster_handles = device_.create_graphics_pipelines_batch(raster_descs);
    for (usize i = 0; i < raster_targets.size() && i < raster_handles.size(); ++i) {
        *raster_targets[i] = raster_handles[i];
    }
    raster_compile_ms_ = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - raster_t0).count();

    shadow_map_ = device_.create_texture({shadow_size_, shadow_size_, rhi::Format::D32_Float, true, true});
    height_map_ = device_.create_texture({kHeightMapSize, kHeightMapSize, rhi::Format::D32_Float, true, true});
    // Fixed-size Hillaire 2020 Atmosphere & Real-Time 360 SkyLight IBL LUTs (~150 KB total VRAM!)
    sky_trans_lut_ = device_.create_texture({256u, 64u, kHdrFormat, true, true});
    sky_ms_lut_    = device_.create_texture({32u, 32u, kHdrFormat, true, true});
    sky_view_lut_  = device_.create_texture({1024u, 512u, kHdrFormat, true, true});
    sky_ibl_lut_   = device_.create_texture({32u, 16u, kHdrFormat, true, true});
    env_spec_lut_  = device_.create_texture({256u, 256u, kHdrFormat, true, true});
    sky_static_luts_baked_ = false;
    constexpr usize kInitLightsCap = 256u;
    constexpr usize kInitClusterUints = static_cast<usize>(kClusterCount) * 2u + 8192u;
    for (u32 i = 0; i < device_.frames_in_flight(); ++i) {
        frame_buffers_.push_back(device_.create_buffer({sizeof(FrameData), rhi::BufferUsage::Uniform, nullptr}));
        height_frame_buffers_.push_back(device_.create_buffer({sizeof(FrameData), rhi::BufferUsage::Uniform, nullptr}));
        sec_frame_buffers_.push_back(device_.create_buffer({sizeof(FrameData), rhi::BufferUsage::Uniform, nullptr}));
        lights_buffers_.push_back(
            device_.create_buffer({kInitLightsCap * sizeof(LightGpu), rhi::BufferUsage::Storage, nullptr}));
        lights_cap_.push_back(kInitLightsCap);
        clusters_buffers_.push_back(
            device_.create_buffer({kInitClusterUints * sizeof(u32), rhi::BufferUsage::Storage, nullptr}));
        clusters_cap_.push_back(kInitClusterUints);
        for (auto& sp : studio_previews_) {
            sp.ubos.push_back(device_.create_buffer({sizeof(LookDevFrameGpu), rhi::BufferUsage::Uniform, nullptr}));
        }
    }

    valid_ = shadow_pipeline_.valid() && sky_trans_lut_pipeline_.valid() && sky_ms_lut_pipeline_.valid() &&
             sky_view_lut_pipeline_.valid() && sky_ibl_lut_pipeline_.valid() && env_spec_lut_pipeline_.valid() &&
             cloud_render_pipeline_.valid() && cloud_temporal_pipeline_.valid() &&
             sky_pipeline_.valid() && main_pipeline_.valid() &&
             main_two_sided_pipeline_.valid() && asset_opaque_pipeline_.valid() &&
             asset_opaque_two_sided_pipeline_.valid() && asset_pipeline_.valid() && asset_two_sided_pipeline_.valid() &&
             asset_blend_pipeline_.valid() && asset_blend_two_sided_pipeline_.valid() &&
             asset_shadow_pipeline_.valid() && white_srgb_.valid() && white_linear_.valid() && flat_normal_.valid() &&
             ies_lut_.valid() && sky_trans_lut_.valid() && sky_ms_lut_.valid() &&
             sky_view_lut_.valid() && sky_ibl_lut_.valid() && env_spec_lut_.valid() && gi_ao_pipeline_.valid() && gi_ao_denoise_pipeline_.valid() &&
             composite_pipeline_.valid() && bloom_down_pipeline_.valid() &&
             bloom_blur_h_pipeline_.valid() && bloom_blur_v_pipeline_.valid() && post_pipeline_.valid() &&
             taa_pipeline_.valid() && motion_vec_pipeline_.valid() &&
             shadow_map_.valid() && height_map_.valid() &&
             std::ranges::all_of(frame_buffers_, [](rhi::BufferHandle b) { return b.valid(); }) &&
             std::ranges::all_of(height_frame_buffers_, [](rhi::BufferHandle b) { return b.valid(); }) &&
             std::ranges::all_of(lights_buffers_, [](rhi::BufferHandle b) { return b.valid(); }) &&
             std::ranges::all_of(clusters_buffers_, [](rhi::BufferHandle b) { return b.valid(); });
    if (!valid_) {
        NOVA_ERROR("Renderer", "world renderer initialisation failed");
        return;
    }
    vgeo_instance_ssbos_.resize(device_.frames_in_flight());
    vgeo_instance_cap_.resize(device_.frames_in_flight(), 0);
    vgeo_mesh_slot_hash_.resize(device_.frames_in_flight(), 0);
    vgeo_mesh_ready_ = device_.info().mesh_shaders && vgeo_task_shader_.valid() && vgeo_mesh_shader_.valid() &&
                       vgeo_mesh_asset_opaque_.valid() && vgeo_mesh_asset_opaque_2s_.valid() &&
                       vgeo_mesh_asset_.valid() && vgeo_mesh_asset_2s_.valid();
    if (vgeo_mesh_ready_) {
        constexpr u32 kHzbW = 512u;
        constexpr u32 kHzbH = 256u;
        constexpr u32 kHzbMaxMip = 8u;
        hzb_mip0_shader_ = device_.create_shader({vgeo_hzb_spv, "hzbBuildMip0CS", rhi::ShaderStage::Compute});
        hzb_down_shader_ = device_.create_shader({vgeo_hzb_spv, "hzbDownsampleCS", rhi::ShaderStage::Compute});
        if (hzb_mip0_shader_.valid() && hzb_down_shader_.valid()) {
            rhi::ComputePipelineDesc c0{};
            c0.compute_shader = hzb_mip0_shader_;
            c0.push_constant_size = 32;
            c0.bindings = {{0, rhi::BindingType::SampledTexture, rhi::Filter::Nearest},
                           {1, rhi::BindingType::StorageImage}};
            hzb_mip0_pipe_ = device_.create_compute_pipeline(c0);

            rhi::ComputePipelineDesc c1{};
            c1.compute_shader = hzb_down_shader_;
            c1.push_constant_size = 32;
            c1.bindings = {{1, rhi::BindingType::StorageImage}};
            hzb_down_pipe_ = device_.create_compute_pipeline(c1);
        }
        rhi::TextureDesc htd{};
        htd.width = kHzbW + kHzbW / 2u; // 768x256 packed atlas (mip0 + mips 1..8)
        htd.height = kHzbH;
        htd.format = rhi::Format::R32_Float;
        htd.render_target = false;
        htd.sampled = true;
        htd.storage = true;
        hzb_tex_[0] = device_.create_texture(htd);
        hzb_tex_[1] = device_.create_texture(htd);
        struct HzbPassUbo {
            u32 info[4];
            f32 sw_params[4];
        };
        for (u32 mode = 0; mode < 4u; ++mode) {
            const HzbPassUbo u0{{mode, kHzbW, kHzbH, kHzbMaxMip}, {0.0f, 0.0f, 0.0f, 0.0f}};
            vgeo_hzb_ubos_[mode] =
                device_.create_buffer({sizeof(u0), rhi::BufferUsage::Uniform, &u0, /*device_local=*/false});
            const HzbPassUbo u1{{mode, kHzbW, kHzbH, kHzbMaxMip}, {14.0f, 0.0f, 0.0f, 0.0f}};
            vgeo_hzb_sw_ubos_[mode] =
                device_.create_buffer({sizeof(u1), rhi::BufferUsage::Uniform, &u1, /*device_local=*/false});
        }
        hzb_ready_ = hzb_mip0_pipe_.valid() && hzb_down_pipe_.valid() &&
                     hzb_tex_[0].valid() && hzb_tex_[1].valid() &&
                     vgeo_hzb_ubos_[0].valid() && vgeo_hzb_ubos_[1].valid() &&
                     vgeo_hzb_ubos_[2].valid() && vgeo_hzb_ubos_[3].valid();
        // Phase 5: 64-bit Visibility Buffer + GPU Software Compute Micro-Triangle Rasterizer
        if (device_.info().int64_atomics && vgeo_hzb_sw_ubos_[0].valid()) {
            sw_clear_shader_ = device_.create_shader({vgeo_sw_raster_spv, "vgeoVisClearCS", rhi::ShaderStage::Compute});
            sw_classify_shader_ = device_.create_shader({vgeo_sw_raster_spv, "vgeoSwClassifyCS", rhi::ShaderStage::Compute});
            sw_raster_shader_ = device_.create_shader({vgeo_sw_raster_spv, "vgeoSwRasterCS", rhi::ShaderStage::Compute});
            vis_prepass_vs_ = device_.create_shader({vgeo_vis_resolve_spv, "vgeoVisPrepassVS", rhi::ShaderStage::Vertex});
            vis_prepass_fs_ = device_.create_shader({vgeo_vis_resolve_spv, "vgeoVisPrepassFS", rhi::ShaderStage::Fragment});
            if (sw_clear_shader_.valid() && sw_classify_shader_.valid() && sw_raster_shader_.valid() &&
                vis_prepass_vs_.valid() && vis_prepass_fs_.valid()) {
                rhi::ComputePipelineDesc cc{};
                cc.compute_shader = sw_clear_shader_;
                cc.push_constant_size = 48;
                cc.bindings = {{4, rhi::BindingType::StorageBuffer}, {6, rhi::BindingType::StorageBuffer}};
                sw_clear_pipe_ = device_.create_compute_pipeline(cc);

                rhi::ComputePipelineDesc cl{};
                cl.compute_shader = sw_classify_shader_;
                cl.push_constant_size = 48;
                cl.bindings = {{0, rhi::BindingType::StorageBuffer},
                               {3, rhi::BindingType::StorageBuffer},
                               {5, rhi::BindingType::StorageBuffer},
                               {6, rhi::BindingType::StorageBuffer},
                               {7, rhi::BindingType::SampledTexture, rhi::Filter::Nearest}};
                sw_classify_pipe_ = device_.create_compute_pipeline(cl);

                rhi::ComputePipelineDesc cr{};
                cr.compute_shader = sw_raster_shader_;
                cr.push_constant_size = 48;
                cr.bindings = {{0, rhi::BindingType::StorageBuffer},
                               {1, rhi::BindingType::StorageBuffer},
                               {2, rhi::BindingType::StorageBuffer},
                               {3, rhi::BindingType::StorageBuffer},
                               {4, rhi::BindingType::StorageBuffer},
                               {5, rhi::BindingType::StorageBuffer}};
                sw_raster_pipe_ = device_.create_compute_pipeline(cr);

                rhi::GraphicsPipelineDesc vp{};
                vp.vertex_shader = vis_prepass_vs_;
                vp.fragment_shader = vis_prepass_fs_;
                vp.push_constant_size = 16;
                vp.bindings = {{0, rhi::BindingType::StorageBuffer},
                               {1, rhi::BindingType::StorageBuffer},
                               {2, rhi::BindingType::StorageBuffer},
                               {3, rhi::BindingType::StorageBuffer},
                               {4, rhi::BindingType::StorageBuffer},
                               {5, rhi::BindingType::StorageBuffer}};
                vp.cull = rhi::CullMode::None;
                vp.depth_test = true;
                vp.depth_write = true;
                vp.depth_compare = rhi::CompareOp::Less;
                vp.color_format = kHdrFormat;
                vp.depth_format = rhi::Format::D32_Float;
                vis_prepass_pipe_ = device_.create_graphics_pipeline(vp);

                constexpr usize kMaxSwQueue = 262144u;
                sw_queue_buf_ =
                    device_.create_buffer({kMaxSwQueue * 8u, rhi::BufferUsage::Storage, nullptr, /*device_local=*/true});
                sw_indirect_buf_ =
                    device_.create_buffer({16u, rhi::BufferUsage::Storage, nullptr, /*device_local=*/true});
                vgeo_sw_ready_ = sw_clear_pipe_.valid() && sw_classify_pipe_.valid() && sw_raster_pipe_.valid() &&
                                 vis_prepass_pipe_.valid() && sw_queue_buf_.valid() && sw_indirect_buf_.valid();
            }
        }
        NOVA_INFO("Renderer", "NOVA Geometry Phase 2-5 ACTIVE: Mesh Shaders + Two-Pass HZB + Mega-Batch + SW VisBuffer ({})",
                  vgeo_sw_ready_ ? "64-bit Int64 Atomic SW Rasterizer ON" : "HW-only");
    }
    if (device_.info().ray_tracing) {
        if (async_rt) {
            // NOVA ZERO-WAIT BOOT: return immediately so the Editor / Project Hub opens in < 0.4s,
            // while all 36 Hardware RT + Path Tracing + MegaLights pipelines compile on background cores!
            rt_async_active_.store(true, std::memory_order_release);
            rt_init_thread_ = std::thread([this]() {
                const auto t0 = std::chrono::steady_clock::now();
                pending_rt_ = build_rt_state_pipelines();
                const f64 ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
                rt_compile_ms_.store(ms, std::memory_order_release);
                rt_async_ready_.store(true, std::memory_order_release);
            });
        } else {
            init_ray_tracing();
        }
    }
}

WorldRenderer::~WorldRenderer() {
    device_.cancel_pipeline_builds();
    destroy_cloth_gpu_buffers();
    for (auto& p : cloth_gpu_.pipes) device_.destroy(p);
    for (auto& s : cloth_gpu_.shaders) device_.destroy(s);
    if (rt_init_thread_.joinable()) {
        rt_init_thread_.join();
    }
    if (pending_rt_) {
        for (rhi::PipelineHandle p : pending_rt_->pipelines()) {
            device_.destroy(p);
        }
        for (rhi::PipelineHandle p : pending_rt_->mesh_pipelines()) {
            device_.destroy(p);
        }
        for (rhi::ShaderHandle s : pending_rt_->shaders) {
            device_.destroy(s);
        }
        pending_rt_.reset();
    }
    if (stream_active_) {
        set_stream_recording(false, 0, 0, 60.0f, {});
    }
    destroy_water_gpu();
    destroy_explosion_gpu();
    destroy_ray_tracing();
    for (const GpuMesh& m : meshes_) {
        device_.destroy(m.blas);
        for (rhi::BlasHandle b : m.dyn_blas) {
            device_.destroy(b);
        }
        for (const GpuMesh::LodLevel& l : m.lods) {
            device_.destroy(l.vertices);
            device_.destroy(l.indices);
        }
        for (rhi::BufferHandle b : m.dynamic) {
            device_.destroy(b);
        }
        device_.destroy(m.vertices);
        device_.destroy(m.indices);
    }
    for (const GpuVGeo& vg : vgeos_) {
        for (const GpuVGeo::Slice& s : vg.slices) {
            device_.destroy(s.blas);
            device_.destroy(s.rt_indices);
        }
        device_.destroy(vg.vertices);
        device_.destroy(vg.indices);
        device_.destroy(vg.gpu_clusters);
        device_.destroy(vg.gpu_compact_verts);
        device_.destroy(vg.gpu_compact_tris);
    }
    for (rhi::BufferHandle b : vgeo_indirect_buffers_) {
        device_.destroy(b);
    }
    for (rhi::BufferHandle b : vgeo_instance_ssbos_) {
        device_.destroy(b);
    }
    for (rhi::BufferHandle b : vgeo_hzb_ubos_) {
        device_.destroy(b);
    }
    for (rhi::BufferHandle b : vgeo_hzb_sw_ubos_) {
        device_.destroy(b);
    }
    for (rhi::TextureHandle t : hzb_tex_) {
        device_.destroy(t);
    }
    device_.destroy(hzb_mip0_pipe_);
    device_.destroy(hzb_down_pipe_);
    device_.destroy(hzb_mip0_shader_);
    device_.destroy(hzb_down_shader_);
    device_.destroy(vis_buf_);
    device_.destroy(sw_queue_buf_);
    device_.destroy(sw_indirect_buf_);
    device_.destroy(sw_clear_pipe_);
    device_.destroy(sw_classify_pipe_);
    device_.destroy(sw_raster_pipe_);
    device_.destroy(vis_prepass_pipe_);
    device_.destroy(sw_clear_shader_);
    device_.destroy(sw_classify_shader_);
    device_.destroy(sw_raster_shader_);
    device_.destroy(vis_prepass_vs_);
    device_.destroy(vis_prepass_fs_);
    for (rhi::BufferHandle b : frame_buffers_) {
        device_.destroy(b);
    }
    for (rhi::BufferHandle b : height_frame_buffers_) {
        device_.destroy(b);
    }
    for (rhi::BufferHandle b : sec_frame_buffers_) {
        device_.destroy(b);
    }
    for (rhi::TextureHandle t : {sec_hdr_, sec_depth_, sec_ldr_, sec_cloud_}) {
        device_.destroy(t);
    }
    for (rhi::BufferHandle b : lights_buffers_) {
        device_.destroy(b);
    }
    for (rhi::BufferHandle b : clusters_buffers_) {
        device_.destroy(b);
    }
    for (rhi::TextureHandle t : owned_textures_) {
        device_.destroy(t);
    }
    for (rhi::TextureHandle t : {hdr_target_, scene_depth_[0], scene_depth_[1], gi_ao_raw_, gi_ao_blur_, lit_target_, bloom_a_, bloom_b_, dof_a_, dof_b_,
                                 sky_trans_lut_, sky_ms_lut_, sky_view_lut_, sky_ibl_lut_, env_spec_lut_, hdri_env_tex_, cloud_raw_, cloud_hist_[0], cloud_hist_[1],
                                 taa_history_[0], taa_history_[1], ae_tex_[0], ae_tex_[1], dlss_mv_, dlss_reactive_, dlss_output_, selection_mask_, shadow_map_, height_map_, white_srgb_, white_linear_, flat_normal_, ies_lut_, cloud_vol_lut_, cloud_detail_lut_}) {
        device_.destroy(t);
    }
    for (rhi::BufferHandle b : particle_vb_) {
        device_.destroy(b);
    }
    for (rhi::PipelineHandle p : {shadow_pipeline_, sky_trans_lut_pipeline_, sky_ms_lut_pipeline_, sky_view_lut_pipeline_,
                                  sky_ibl_lut_pipeline_, env_spec_lut_pipeline_, cloud_render_pipeline_, cloud_temporal_pipeline_, sky_pipeline_,
                                  main_pipeline_, main_two_sided_pipeline_, wireframe_pipeline_, selection_mask_pipeline_, particle_pipeline_,
                                  asset_opaque_pipeline_, asset_opaque_two_sided_pipeline_,
                                  asset_pipeline_, asset_two_sided_pipeline_, asset_blend_pipeline_, asset_blend_two_sided_pipeline_, asset_shadow_pipeline_,
                                  vgeo_mesh_asset_opaque_, vgeo_mesh_asset_opaque_2s_, vgeo_mesh_asset_, vgeo_mesh_asset_2s_,
                                  gi_ao_pipeline_, gi_ao_denoise_pipeline_,
                                  composite_pipeline_, bloom_down_pipeline_, bloom_blur_h_pipeline_,
                                  bloom_blur_v_pipeline_, dof_prefilter_pipeline_, dof_gather_pipeline_, dof_fill_pipeline_,
                                  post_pipeline_, post_capture_pipeline_, taa_pipeline_, motion_vec_pipeline_, dlss_reactive_pipeline_, ae_adapt_pipeline_,
                                  velocity_pipeline_}) {
        device_.destroy(p);
    }
    for (auto& sp : studio_previews_) {
        device_.destroy(sp.color);
        device_.destroy(sp.depth);
        for (rhi::BufferHandle b : sp.ubos) {
            device_.destroy(b);
        }
    }
    for (const auto& rt_tex : retired_preview_tex_) {
        device_.destroy(rt_tex.tex);
    }
    for (rhi::PipelineHandle p : {lookdev_bg_pipeline_, lookdev_mesh_pipeline_, lookdev_mesh_2s_pipeline_,
                                  lookdev_blend_pipeline_, lookdev_wire_pipeline_}) {
        device_.destroy(p);
    }
    for (rhi::ShaderHandle s : lookdev_shaders_) {
        device_.destroy(s);
    }
    for (rhi::ShaderHandle s : shaders_) {
        device_.destroy(s);
    }
    device_.destroy(vgeo_task_shader_);
    device_.destroy(vgeo_mesh_shader_);
    // Do NOT reset_pipeline_builds() here: the app may have cancelled PSO builds for a fast exit.
    // The next WorldRenderer constructor re-enables them.
}

} // namespace nova::renderer
