// Realism / ground-truth tests for WorldRenderer.
//
// These tests do not check that the renderer "looks good". They check that it is physically
// consistent, by measuring scene-linear radiance (the pre-exposure, pre-tonemap .hdr written by
// WorldRenderer::capture_raw_hd) and comparing it with known answers:
//
//   1. White furnace: a white sphere (albedo 1) inside a uniform environment of radiance 1 must
//      reflect exactly radiance 1 and disappear into the background. Any brighter or darker value
//      means the shading creates or loses energy (fill lights, ambient scales, missing multi-scatter).
//   2. Real-time vs path-traced reference: the same sun + sky scene rendered by the hybrid RT path
//      (and the raster path) must match the converged, unfiltered path tracer per region.
//   3. Inverse-square law: a point light at twice the height must give 1/4 of the radiance on the
//      floor directly below it, and the hybrid path must agree with the path tracer.
//
// Every test prints a report table, so a failure says by how much, not only that it failed.
// Runs on any Vulkan 1.3 device; exits 77 (CTest "skipped") when none exists. Ray-tracing parts are
// skipped on devices without ray queries.

#define DOCTEST_CONFIG_IMPLEMENT
#include "nova/core/assert.hpp"
#include "nova/core/log.hpp"
#include "nova/renderer/hdri_loader.hpp"
#include "nova/renderer/renderer.hpp"
#include "nova/renderer/world_renderer.hpp"
#include "nova/rhi/rhi.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <span>
#include <utility>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace nova;

namespace {

constexpr u32 kW = 128;
constexpr u32 kH = 128;
const char* const kCaptureDir = "nova_realism_captures";

// ---------------------------------------------------------------------------- tolerances
// Relative error allowed against the known answer. Tighten these as the renderer improves.
constexpr f32 kFurnaceTolPathTraced = 0.05f; // reference integrator: must be almost exact
constexpr f32 kFurnaceTolRealtime = 0.10f;   // hybrid RT and raster
constexpr f32 kReferenceTolHybrid = 0.12f;   // hybrid RT vs converged path tracer, per region
constexpr f32 kReferenceTolRaster = 0.20f;   // raster vs converged path tracer, per region
constexpr f32 kInverseSquareTol = 0.05f;     // ratio must be 4 within 5 %
constexpr f32 kPointVsPtTol = 0.12f;         // point-light radiance, real time vs path tracer

std::unique_ptr<rhi::Device> make_device() {
    rhi::DeviceDesc desc;
    desc.width = kW;
    desc.height = kH;
    desc.validation = true;
    return rhi::Device::create(desc);
}

[[noreturn]] void throwing_assert_handler(std::string_view expr, std::string_view msg, const std::source_location&) {
    throw std::logic_error(std::string(msg) + " (" + std::string(expr) + ")");
}

// ---------------------------------------------------------------------------- linear HDR image
struct LinearImage {
    u32 width = 0;
    u32 height = 0;
    std::vector<f32> rgb; // scene-linear radiance, row-major, top row first

    [[nodiscard]] bool valid() const noexcept { return width > 0 && height > 0; }
    [[nodiscard]] f32 lum(u32 x, u32 y) const noexcept {
        const usize i = (static_cast<usize>(y) * width + x) * 3u;
        return 0.2126f * rgb[i] + 0.7152f * rgb[i + 1] + 0.0722f * rgb[i + 2];
    }
    // Mean luminance of the pixels inside a disc (clipped to the image).
    [[nodiscard]] f32 disc_mean(f32 cx, f32 cy, f32 radius) const noexcept {
        f64 sum = 0.0;
        u32 n = 0;
        const int x0 = std::max(0, static_cast<int>(std::floor(cx - radius)));
        const int x1 = std::min(static_cast<int>(width) - 1, static_cast<int>(std::ceil(cx + radius)));
        const int y0 = std::max(0, static_cast<int>(std::floor(cy - radius)));
        const int y1 = std::min(static_cast<int>(height) - 1, static_cast<int>(std::ceil(cy + radius)));
        for (int y = y0; y <= y1; ++y) {
            for (int x = x0; x <= x1; ++x) {
                const f32 dx = static_cast<f32>(x) + 0.5f - cx;
                const f32 dy = static_cast<f32>(y) + 0.5f - cy;
                if (dx * dx + dy * dy <= radius * radius) {
                    sum += lum(static_cast<u32>(x), static_cast<u32>(y));
                    ++n;
                }
            }
        }
        return n ? static_cast<f32>(sum / n) : 0.0f;
    }
};

// Reads the flat (non-RLE) Radiance RGBE file written by WorldRenderer::capture_raw_hd.
LinearImage read_radiance_hdr(const std::string& path) {
    LinearImage img;
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        return img;
    }
    std::string line;
    bool header_done = false;
    while (std::getline(f, line)) {
        if (!header_done) {
            if (line.empty()) {
                header_done = true;
            }
            continue;
        }
        unsigned h = 0, w = 0;
        if (std::sscanf(line.c_str(), "-Y %u +X %u", &h, &w) == 2) {
            img.width = w;
            img.height = h;
        }
        break;
    }
    if (!img.valid()) {
        return {};
    }
    const usize count = static_cast<usize>(img.width) * img.height;
    std::vector<u8> rgbe(count * 4u);
    if (!f.read(reinterpret_cast<char*>(rgbe.data()), static_cast<std::streamsize>(rgbe.size()))) {
        return {};
    }
    img.rgb.resize(count * 3u);
    for (usize i = 0; i < count; ++i) {
        const u8 e = rgbe[i * 4u + 3u];
        for (usize c = 0; c < 3; ++c) {
            img.rgb[i * 3u + c] =
                e == 0 ? 0.0f : std::ldexp(static_cast<f32>(rgbe[i * 4u + c]) + 0.5f, static_cast<int>(e) - 136);
        }
    }
    return img;
}

// Settings that remove everything that is not light transport: no fog, clouds, bloom, lens effects,
// grading, auto exposure or anti-aliasing jitter. The .hdr is captured before exposure and tone
// mapping anyway, so these only keep the comparison deterministic.
renderer::WorldSettings measurement_settings() {
    renderer::WorldSettings s;
    s.fog_density = 0.0f;
    s.cloud_coverage = 0.0f;
    s.bloom = 0.0f;
    s.time = 0.0f;
    s.taa = false;
    s.anti_aliasing = renderer::AntiAliasing::None;
    s.sharpness = 0.0f;
    s.camera_lens = {};
    s.camera_lens.vignette = 0.0f;
    s.post_pro = {};
    s.water.wave_height = 0.0f;
    return s;
}

enum class Mode { Raster, HybridRt, PathTraced };

const char* mode_name(Mode m) {
    switch (m) {
    case Mode::Raster: return "raster";
    case Mode::HybridRt: return "hybrid RT";
    case Mode::PathTraced: return "path traced";
    }
    return "?";
}

// Renders a converged frame in the given mode and returns its scene-linear radiance.
LinearImage render_linear(renderer::WorldRenderer& world, const renderer::Camera& camera,
                          renderer::WorldSettings settings, std::span<const renderer::WorldDrawItem> items, Mode mode) {
    settings.ray_tracing = mode != Mode::Raster;
    settings.path_tracing = mode == Mode::PathTraced;
    settings.pt_denoise = false; // unfiltered progressive reference
    settings.pt_max_bounces = 8;

    // Let temporal accumulation converge on a static view before the capture.
    const int warmup = mode == Mode::HybridRt ? 48 : 2;
    for (int i = 0; i < warmup; ++i) {
        if (!world.render_frame(camera, settings, items)) {
            return {};
        }
    }

    renderer::WorldRenderer::RawScreenshotConfig cfg;
    cfg.output_dir = kCaptureDir;
    cfg.target_width = 0; // native back buffer
    cfg.target_height = 0;
    cfg.save_png = false;
    cfg.save_hdr = true;
    cfg.save_raw16_ppm = false;
    cfg.pt_extra_samples = 128;
    cfg.rt_warmup_frames = 16;
    const auto cap = world.capture_raw_hd(camera, settings, items, cfg);
    if (!cap.ok || cap.hdr_path.empty()) {
        return {};
    }
    return read_radiance_hdr(cap.hdr_path);
}

// Projects a world point into pixel coordinates of a kW x kH image.
math::Vec2 project(const renderer::Camera& camera, math::Vec3 p) {
    const math::Mat4 vp = camera.projection(static_cast<f32>(kW) / static_cast<f32>(kH)) * camera.view();
    const math::Vec4 c = vp * math::Vec4{p.x, p.y, p.z, 1.0f};
    return {(c.x / c.w * 0.5f + 0.5f) * static_cast<f32>(kW), (c.y / c.w * 0.5f + 0.5f) * static_cast<f32>(kH)};
}

f32 rel_err(f32 value, f32 expected) {
    return std::abs(value - expected) / std::max(std::abs(expected), 1e-6f);
}

// Uniform equirectangular environment of linear radiance `value` (half floats).
renderer::HdriImage uniform_environment(f32 value) {
    // value is written as an IEEE half; 1.0 = 0x3C00. Only exact powers of two are needed here.
    int e = 0;
    const f32 m = std::frexp(value, &e); // value = m * 2^e, m in [0.5, 1)
    if (m != 0.5f || e < -13 || e > 16) {
        throw std::invalid_argument("uniform_environment: value must be an exact power of two");
    }
    const u16 half = static_cast<u16>((e - 1 + 15) << 10);
    renderer::HdriImage img;
    img.width = 64;
    img.height = 32;
    img.rgba16f.assign(static_cast<usize>(img.width) * img.height * 4u, half);
    img.info.format_label = "uniform furnace";
    img.info.dominant_color = {1.0f, 1.0f, 1.0f};
    img.info.peak_luminance = value;
    img.info.avg_luminance = value;
    return img;
}

struct ReportRow {
    std::string label;
    f32 measured;
    f32 expected;
    f32 tolerance;
};

void print_report(const char* title, const std::vector<ReportRow>& rows) {
    std::printf("\n== %s\n", title);
    std::printf("  %-34s %12s %12s %9s %9s  %s\n", "case", "measured", "expected", "error", "allowed", "");
    for (const auto& r : rows) {
        const f32 err = rel_err(r.measured, r.expected);
        std::printf("  %-34s %12.5f %12.5f %8.1f%% %8.1f%%  %s\n", r.label.c_str(), r.measured, r.expected,
                    err * 100.0f, r.tolerance * 100.0f, err <= r.tolerance ? "ok" : "FAIL");
    }
    std::fflush(stdout);
}

struct CaptureDirGuard {
    ~CaptureDirGuard() {
        std::error_code ec;
        std::filesystem::remove_all(kCaptureDir, ec);
    }
};

renderer::WorldDrawItem draw_item(renderer::MeshId mesh) {
    renderer::WorldDrawItem item;
    item.mesh = mesh;
    return item;
}

std::vector<Mode> available_modes(const renderer::WorldRenderer& world) {
    std::vector<Mode> modes{Mode::Raster};
    if (world.ray_tracing_available()) {
        modes.push_back(Mode::HybridRt);
        modes.push_back(Mode::PathTraced);
    }
    return modes;
}

} // namespace

// ============================================================================ 1. white furnace
TEST_CASE("realism: white furnace - a white sphere in a uniform environment disappears") {
    CaptureDirGuard guard;
    auto device = make_device();
    REQUIRE(device);
    renderer::WorldRenderer world(*device, 512);
    REQUIRE(world.valid());

    constexpr f32 kEnv = 1.0f;
    REQUIRE(world.set_hdri_image(uniform_environment(kEnv)));
    REQUIRE(world.has_hdri_environment());

    renderer::MeshData sphere;
    // Material 15 = flat neutral dielectric (no procedural detail). Albedo 1 = lossless diffuse.
    renderer::append(sphere, renderer::make_icosphere(4), math::Mat4::identity(), {1.0f, 1.0f, 1.0f, 15.0f});
    const renderer::WorldDrawItem items[] = {draw_item(world.upload(sphere))};

    renderer::Camera camera;
    camera.position = {0.0f, 0.0f, 3.2f};
    camera.target = {0.0f, 0.0f, 0.0f};

    renderer::WorldSettings settings = measurement_settings();
    settings.sun_intensity = 0.0f; // the environment is the only light
    settings.hdri_intensity = 1.0f;
    settings.hdri_bg_brightness = 1.0f;
    settings.hdri_backdrop_blur = 0.0f;
    // Neutral multipliers: 1 means "do not scale the physically computed value".
    settings.ambient = 1.0f;
    settings.rt_indirect = 1.0f;
    settings.ssao = 0.0f;
    settings.contact_ao = 0.0f;
    settings.bounce = 0.0f;

    const math::Vec2 c = project(camera, {0.0f, 0.0f, 0.0f});
    const math::Vec2 edge = project(camera, {1.0f, 0.0f, 0.0f});
    const f32 r_px = std::abs(edge.x - c.x);

    std::vector<ReportRow> rows;
    for (const Mode mode : available_modes(world)) {
        CAPTURE(mode_name(mode));
        const LinearImage img = render_linear(world, camera, settings, items, mode);
        REQUIRE(img.valid());
        const f32 tol = mode == Mode::PathTraced ? kFurnaceTolPathTraced : kFurnaceTolRealtime;
        // Inner disc avoids silhouette pixels; the rim is checked separately because grazing Fresnel
        // and missing multi-scatter compensation show up there first.
        const f32 centre = img.disc_mean(c.x, c.y, r_px * 0.45f);
        const f32 rim = img.disc_mean(c.x + r_px * 0.80f, c.y, r_px * 0.08f);
        const f32 background = img.disc_mean(6.0f, 6.0f, 5.0f);
        rows.push_back({std::string(mode_name(mode)) + ": sphere centre", centre, kEnv, tol});
        rows.push_back({std::string(mode_name(mode)) + ": sphere rim (grazing)", rim, kEnv, tol * 1.5f});
        rows.push_back({std::string(mode_name(mode)) + ": background", background, kEnv, 0.02f});
        CHECK(rel_err(background, kEnv) <= 0.02f);
        CHECK(rel_err(centre, kEnv) <= tol);
        CHECK(rel_err(rim, kEnv) <= tol * 1.5f);
    }
    print_report("White furnace (expected: everything = environment radiance)", rows);
    CHECK(device->validation_error_count() == 0);
}

// ============================================================================ 2. real time vs reference
TEST_CASE("realism: hybrid RT and raster match the converged path tracer in a sun + sky scene") {
    CaptureDirGuard guard;
    auto device = make_device();
    REQUIRE(device);
    renderer::WorldRenderer world(*device, 1024);
    REQUIRE(world.valid());
    if (!world.ray_tracing_available()) {
        MESSAGE("no ray queries on this device: path-traced reference unavailable, test skipped");
        return;
    }

    // Grey ground, a box and a wall: direct sun, a cast shadow lit only by sky + bounce, and a
    // corner where indirect light dominates.
    const math::Vec4 grey{0.5f, 0.5f, 0.5f, 15.0f};
    renderer::MeshData ground, box, wall;
    renderer::append(ground, renderer::make_plane(30.0f), math::Mat4::identity(), grey);
    renderer::append(box, renderer::make_cube(1.0f), math::translate({0.0f, 0.75f, 0.0f}) * math::scale({1.5f, 1.5f, 1.5f}),
                     grey);
    renderer::append(wall, renderer::make_cube(1.0f),
                     math::translate({-3.0f, 1.5f, 0.0f}) * math::scale({0.3f, 3.0f, 8.0f}), grey);
    const renderer::WorldDrawItem items[] = {draw_item(world.upload(ground)), draw_item(world.upload(box)), draw_item(world.upload(wall))};

    renderer::Camera camera;
    camera.position = {5.5f, 6.0f, 7.5f};
    camera.target = {-0.5f, 0.5f, 0.0f};

    // Engine defaults on purpose (only non-transport effects are disabled): this measures what a
    // user actually gets, not a hand-tuned configuration.
    renderer::WorldSettings settings = measurement_settings();
    settings.sun_direction = {0.6f, 0.7f, 0.35f};
    settings.shadow_radius = 15.0f;

    struct Region {
        const char* name;
        math::Vec3 p;
        f32 radius_px;
    };
    const Region regions[] = {
        {"ground, sunlit", {3.0f, 0.0f, -2.0f}, 3.0f},
        {"ground, box shadow", {-0.9f, 0.0f, -0.6f}, 2.0f},
        {"box top, sunlit", {0.0f, 1.5f, 0.0f}, 2.5f},
        {"wall face, sky + bounce", {-2.84f, 1.5f, 2.0f}, 2.0f},
        {"ground-wall corner", {-2.6f, 0.05f, 2.5f}, 1.5f},
    };

    const LinearImage ref = render_linear(world, camera, settings, items, Mode::PathTraced);
    REQUIRE(ref.valid());
    std::vector<ReportRow> rows;
    for (const Mode mode : {Mode::HybridRt, Mode::Raster}) {
        CAPTURE(mode_name(mode));
        const LinearImage img = render_linear(world, camera, settings, items, mode);
        REQUIRE(img.valid());
        const f32 tol = mode == Mode::HybridRt ? kReferenceTolHybrid : kReferenceTolRaster;
        for (const Region& r : regions) {
            CAPTURE(r.name);
            const math::Vec2 px = project(camera, r.p);
            const f32 expected = ref.disc_mean(px.x, px.y, r.radius_px);
            const f32 measured = img.disc_mean(px.x, px.y, r.radius_px);
            REQUIRE(expected > 0.0f);
            rows.push_back({std::string(mode_name(mode)) + ": " + r.name, measured, expected, tol});
            CHECK(rel_err(measured, expected) <= tol);
        }
        // Shadow contrast is what the eye reads first: compare lit/shadow ratios too.
        const math::Vec2 lit_px = project(camera, regions[0].p);
        const math::Vec2 shd_px = project(camera, regions[1].p);
        const f32 ref_ratio = ref.disc_mean(lit_px.x, lit_px.y, 3.0f) / std::max(ref.disc_mean(shd_px.x, shd_px.y, 2.0f), 1e-6f);
        const f32 img_ratio = img.disc_mean(lit_px.x, lit_px.y, 3.0f) / std::max(img.disc_mean(shd_px.x, shd_px.y, 2.0f), 1e-6f);
        rows.push_back({std::string(mode_name(mode)) + ": lit / shadow contrast", img_ratio, ref_ratio, tol});
        CHECK(rel_err(img_ratio, ref_ratio) <= tol);
    }
    print_report("Real time vs path-traced reference (expected = path tracer, 128 spp)", rows);
    CHECK(device->validation_error_count() == 0);
}

// ============================================================================ 3. inverse-square law
TEST_CASE("realism: a point light follows the inverse-square law and matches the path tracer") {
    CaptureDirGuard guard;
    auto device = make_device();
    REQUIRE(device);
    renderer::WorldRenderer world(*device, 512);
    REQUIRE(world.valid());

    renderer::MeshData ground;
    renderer::append(ground, renderer::make_plane(40.0f), math::Mat4::identity(), {0.5f, 0.5f, 0.5f, 15.0f});
    const renderer::WorldDrawItem items[] = {draw_item(world.upload(ground))};

    renderer::Camera camera;
    camera.position = {0.0f, 4.0f, 6.0f};
    camera.target = {0.0f, 0.0f, 0.0f};

    // Black world: the point light is the only light.
    renderer::WorldSettings settings = measurement_settings();
    settings.sun_intensity = 0.0f;
    settings.sky_zenith = settings.sky_horizon = {0.0f, 0.0f, 0.0f};
    settings.ground_color = {0.0f, 0.0f, 0.0f};
    settings.ambient = 0.0f;
    settings.ssao = 0.0f;
    settings.contact_ao = 0.0f;
    settings.bounce = 0.0f;
    settings.light_influence_threshold = 0.0f; // no perceptual culling

    auto light_at = [](f32 height) {
        renderer::SceneLight l;
        l.type = renderer::LightType::Point;
        l.ies = renderer::IesProfile::None;
        l.position = {0.0f, height, 0.0f};
        l.color = {1.0f, 1.0f, 1.0f};
        l.intensity = 20.0f;
        l.range = 200.0f; // far beyond the test distances: the smooth range window must not matter
        l.radius = 0.02f;
        l.casts_shadow = false;
        return l;
    };

    const math::Vec2 below = project(camera, {0.0f, 0.0f, 0.0f});
    std::vector<ReportRow> rows;
    f32 pt_near = -1.0f;
    std::vector<std::pair<Mode, f32>> near_values;
    for (const Mode mode : available_modes(world)) {
        CAPTURE(mode_name(mode));
        settings.lights = {light_at(1.5f)};
        const LinearImage near_img = render_linear(world, camera, settings, items, mode);
        settings.lights = {light_at(3.0f)};
        const LinearImage far_img = render_linear(world, camera, settings, items, mode);
        REQUIRE(near_img.valid());
        REQUIRE(far_img.valid());
        const f32 l_near = near_img.disc_mean(below.x, below.y, 1.5f);
        const f32 l_far = far_img.disc_mean(below.x, below.y, 1.5f);
        REQUIRE(l_far > 0.0f);
        const f32 ratio = l_near / l_far;
        rows.push_back({std::string(mode_name(mode)) + ": L(1.5 m) / L(3 m)", ratio, 4.0f, kInverseSquareTol});
        CHECK(rel_err(ratio, 4.0f) <= kInverseSquareTol);
        if (mode == Mode::PathTraced) {
            pt_near = l_near;
        } else {
            near_values.emplace_back(mode, l_near);
        }
    }
    if (pt_near > 0.0f) {
        for (const auto& [mode, value] : near_values) {
            rows.push_back({std::string(mode_name(mode)) + ": radiance vs path tracer", value, pt_near, kPointVsPtTol});
            CHECK(rel_err(value, pt_near) <= kPointVsPtTol);
        }
    }
    print_report("Point light: inverse-square law and agreement with the path tracer", rows);
    CHECK(device->validation_error_count() == 0);
}

int main(int argc, char** argv) {
    nova::set_assert_handler(&throwing_assert_handler);
    if (!make_device()) {
        if (const char* req = std::getenv("NOVA_REQUIRE_GPU"); req && *req) {
            std::fprintf(stderr, "NOVA_REQUIRE_GPU is set but no Vulkan 1.3 device is available\n");
            return 1;
        }
        std::fprintf(stderr, "no Vulkan 1.3 device available; skipping realism tests\n");
        return 77;
    }
    log::set_level(log::Level::Warn);
    doctest::Context context(argc, argv);
    return context.run();
}
