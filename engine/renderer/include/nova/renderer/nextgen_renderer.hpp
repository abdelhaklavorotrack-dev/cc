// NextGenRenderer -- standalone path-traced renderer for NOVA-LuminaRT.
//
// Drop-in alternative to WorldRenderer: same construction, upload, material and render_frame
// signatures, so a host can switch between the two with one `if`. It never touches WorldRenderer,
// world.slang or any existing shader module, and it talks to the GPU through nova::rhi only.
//
//   settings.pt_denoise == false  ->  reference mode: unbiased progressive path tracing, no clamps,
//                                     no bounce cap, accumulated until camera, scene or settings change.
//   settings.pt_denoise == true   ->  real-time mode: capped, clamped path tracing at pt_spp samples
//                                     per pixel + temporal reprojection + a-trous filter.
#pragma once

#include <functional>
#include <memory>
#include <span>

#include "nova/renderer/mesh.hpp"
#include "nova/renderer/renderer.hpp"
#include "nova/renderer/world_renderer.hpp"
#include "nova/rhi/rhi.hpp"

namespace nova::renderer {

// Self-check switches. Everything is off in normal use.
struct NextGenDebug {
    enum class Mis : u32 {
        Balanced,           // normal operation: light sampling and BSDF sampling combined by MIS
        LightSamplingOnly,  // must converge to the same image as Balanced
        BsdfSamplingOnly,   // must converge to the same image as Balanced
    };
    // White furnace: sky radiance 1, sun and lights off, every base colour 1, no emission.
    // The frame shows mid grey where radiance is within 1 % of 1, red above, blue below.
    bool white_furnace = false;
    Mis mis = Mis::Balanced;
    // Skip AgX: backbuffer = saturate(radiance * exposure), still sRGB-encoded by the swapchain.
    bool raw_output = false;
    // Use NVIDIA DLSS Ray Reconstruction neural denoiser instead of SVGF in real-time mode (when supported).
    bool dlss_rr = false;
    // DLSS-RR input resolution: paths are traced at this share of the viewport and DLSS-RR upscales to it.
    // 0 Native (1.0), 1 Quality (0.667), 2 Balanced (0.58), 3 Performance (0.5), 4 Ultra Performance (0.333).
    // Path tracing cost follows the pixel count: Balanced traces ~1/3 of the rays of Native.
    u32 rr_quality = 2;
};

struct NextGenStats {
    u32 accumulated_samples = 0;  // reference mode: samples per pixel in the running mean
    u32 instance_count = 0;
    u32 light_count = 0;
    bool reference_mode = false;
    bool has_dielectric = false;  // false => shadow rays use the accept-first-hit fast path
    bool dlss_rr_active = false;  // true when NVIDIA DLSS Ray Reconstruction denoised this frame
};

class NextGenRenderer {
public:
    explicit NextGenRenderer(rhi::Device& device);
    ~NextGenRenderer();
    NextGenRenderer(const NextGenRenderer&) = delete;
    NextGenRenderer& operator=(const NextGenRenderer&) = delete;

    [[nodiscard]] bool valid() const noexcept;
    [[nodiscard]] MeshId upload(const MeshData& mesh);
    [[nodiscard]] MaterialId add_material(const PbrMaterial& material);
    void update_material(MaterialId id, const PbrMaterial& material);

    using OverlayCallback = std::function<void(rhi::CommandList&)>;
    bool render_frame(const Camera& camera,
                      const WorldSettings& settings,
                      std::span<const WorldDrawItem> items,
                      const OverlayCallback& overlay = {});
    // Zero-VRAM-copy Studio mode: traces directly against BLASes/buffers/materials already resident in `world`.
    bool render_frame_from_world(WorldRenderer& world,
                                 const Camera& camera,
                                 const WorldSettings& settings,
                                 std::span<const WorldDrawItem> items,
                                 const OverlayCallback& overlay = {});

    // ---- additions beyond the WorldRenderer surface (all optional for a host)
    void set_debug(const NextGenDebug& debug) noexcept;
    void reset_accumulation() noexcept;
    [[nodiscard]] NextGenStats stats() const noexcept;
    // Reference mode's running-mean radiance (RGBA32_Float, scene-linear, before exposure and AgX).
    [[nodiscard]] rhi::TextureHandle reference_accumulation() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace nova::renderer
