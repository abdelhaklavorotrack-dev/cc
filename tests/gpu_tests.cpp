// GPU tests: render offscreen through the RHI and inspect pixels. Runs on any Vulkan 1.3
// device, including lavapipe in CI. Exits 77 (CTest "skipped") when no device exists.

#define DOCTEST_CONFIG_IMPLEMENT
#include "nova/core/assert.hpp"
#include "nova/core/log.hpp"
#include "nova/renderer/renderer.hpp"
#include "nova/renderer/world_renderer.hpp"
#include "nova/rhi/rhi.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <thread>

using namespace nova;

namespace {

constexpr u32 kSize = 64;

std::unique_ptr<rhi::Device> make_device(u32 w = kSize, u32 h = kSize) {
    rhi::DeviceDesc desc;
    desc.width = w;
    desc.height = h;
    desc.validation = true; // used when installed; tests then require zero errors
    return rhi::Device::create(desc);
}

u8 to_srgb8(f32 linear) {
    const f32 s = linear <= 0.0031308f ? linear * 12.92f : 1.055f * std::pow(linear, 1.0f / 2.4f) - 0.055f;
    return static_cast<u8>(std::lround(std::clamp(s, 0.0f, 1.0f) * 255.0f));
}

struct Pixel {
    int r, g, b, a;
};

Pixel pixel_at(const std::vector<u8>& rgba, u32 width, u32 x, u32 y) {
    const usize i = (static_cast<usize>(y) * width + x) * 4;
    return {rgba[i], rgba[i + 1], rgba[i + 2], rgba[i + 3]};
}

bool close_to(const Pixel& p, int r, int g, int b, int tol = 3) {
    return std::abs(p.r - r) <= tol && std::abs(p.g - g) <= tol && std::abs(p.b - b) <= tol;
}

[[noreturn]] void throwing_assert_handler(std::string_view expr, std::string_view msg, const std::source_location&) {
    throw std::logic_error(std::string(msg) + " (" + std::string(expr) + ")");
}

} // namespace

TEST_CASE("gpu: clear colour reaches the back buffer in sRGB") {
    auto device = make_device();
    REQUIRE(device);
    rhi::CommandList* cmd = device->begin_frame();
    REQUIRE(cmd);
    rhi::ClearValues clear;
    clear.color[0] = 1.0f;
    clear.color[1] = 0.5f;
    clear.color[2] = 0.0f;
    cmd->begin_render_pass(clear);
    cmd->end_render_pass();
    device->end_frame();

    std::vector<u8> rgba;
    REQUIRE(device->read_back(rgba));
    REQUIRE(rgba.size() == kSize * kSize * 4);
    CHECK(close_to(pixel_at(rgba, kSize, 0, 0), 255, to_srgb8(0.5f), 0, 1));
    CHECK(close_to(pixel_at(rgba, kSize, kSize - 1, kSize - 1), 255, to_srgb8(0.5f), 0, 1));
    CHECK(device->validation_error_count() == 0);
}

TEST_CASE("gpu: lit cube renders front face with correct winding and orientation") {
    auto device = make_device();
    REQUIRE(device);
    {
        renderer::Renderer renderer(*device);
        REQUIRE(renderer.valid());
        const auto cube = renderer.upload(renderer::make_cube(1.0f));
        REQUIRE(cube.id != 0);

        renderer::Camera camera;
        camera.position = {0, 0, 3};
        camera.target = {0, 0, 0};
        renderer::DirectionalLight light;
        light.direction = {0, 0, 1}; // straight at the +Z face
        light.ambient = 0.0f;

        // Big cube at the centre, small cube above it: checks culling/winding and that +Y is up.
        const renderer::DrawItem items[] = {
            {cube, math::Mat4::identity(), {0.5f, 0.5f, 0.5f}},
            {cube, math::translate({0, 1.1f, 0}) * math::scale({0.3f, 0.3f, 0.3f}), {0.0f, 1.0f, 0.0f}},
        };
        const math::Vec3 clear{0.0f, 0.0f, 1.0f};
        for (int i = 0; i < 3; ++i) { // several frames exercise frames-in-flight and timestamps
            REQUIRE(renderer.render_frame(camera, light, items, clear));
        }
        CHECK(renderer.stats().draw_calls == 2);
        CHECK(renderer.stats().triangles == 24);

        std::vector<u8> rgba;
        REQUIRE(device->read_back(rgba));
        const u8 grey = to_srgb8(0.5f);
        // If back-face culling used the wrong winding we would see the unlit -Z face (black).
        CHECK(close_to(pixel_at(rgba, kSize, kSize / 2, kSize / 2), grey, grey, grey));
        CHECK(close_to(pixel_at(rgba, kSize, 1, 1), 0, 0, 255, 1)); // background
        // Small green cube must be in the upper part of the image.
        CHECK(close_to(pixel_at(rgba, kSize, kSize / 2, kSize * 10 / 64), 0, 255, 0));
        CHECK(close_to(pixel_at(rgba, kSize, kSize / 2, kSize * 57 / 64), 0, 0, 255, 1));
    }
    if (device->info().gpu_timing) {
        CHECK(device->last_gpu_frame_ms() >= 0.0);
    }
    CHECK(device->validation_error_count() == 0);
}

TEST_CASE("gpu: offscreen target resizes") {
    auto device = make_device();
    REQUIRE(device);
    device->resize(32, 16);
    CHECK(device->back_buffer_extent().width == 32);
    CHECK(device->back_buffer_extent().height == 16);
    rhi::CommandList* cmd = device->begin_frame();
    REQUIRE(cmd);
    cmd->begin_render_pass(rhi::ClearValues{});
    cmd->end_render_pass();
    device->end_frame();
    std::vector<u8> rgba;
    REQUIRE(device->read_back(rgba));
    CHECK(rgba.size() == 32 * 16 * 4);
    CHECK(device->validation_error_count() == 0);
}

TEST_CASE("gpu: world renderer casts sun shadows (ray traced and shadow map)") {
    constexpr u32 kW = 128, kH = 128;
    auto device = make_device(kW, kH);
    REQUIRE(device);
    for (const bool ray_tracing : {true, false}) {
        CAPTURE(ray_tracing);
        renderer::WorldRenderer world(*device, 512);
        REQUIRE(world.valid());
        CHECK(world.ray_tracing_available() == device->info().ray_tracing);
        // Material id 15 has no procedural detail, so pixels are flat albedo * lighting.
        const math::Vec4 grey{0.5f, 0.5f, 0.5f, 15.0f};
        renderer::MeshData ground, box;
        renderer::append(ground, renderer::make_plane(20.0f), math::Mat4::identity(), grey);
        renderer::append(box, renderer::make_cube(1.0f), math::translate({0, 1.0f, 0}), grey);
        const renderer::WorldDrawItem items[] = {{world.upload(ground)}, {world.upload(box)}};

        renderer::Camera camera;
        camera.position = {0, 12, 0};
        camera.target = {0, 0, 0};
        camera.up = {0, 0, -1};
        renderer::WorldSettings settings;
        settings.ray_tracing = ray_tracing;
        settings.sun_direction = {1, 1, 0}; // shadow falls towards -X
        settings.fog_density = 0.0f;
        settings.shadow_radius = 8.0f;
        for (int i = 0; i < 2; ++i) {
            REQUIRE(world.render_frame(camera, settings, items));
        }
        CHECK(world.stats().ray_traced == (ray_tracing && device->info().ray_tracing));
        if (world.stats().ray_traced) {
            CHECK(world.stats().rt_instances == 2);
        }

        std::vector<u8> rgba;
        REQUIRE(device->read_back(rgba));
        const math::Mat4 vp = camera.projection(1.0f) * camera.view();
        auto sample_at = [&](math::Vec3 p) {
            const math::Vec4 c = vp * math::Vec4{p.x, p.y, p.z, 1};
            const u32 x = static_cast<u32>((c.x / c.w * 0.5f + 0.5f) * kW);
            const u32 y = static_cast<u32>((c.y / c.w * 0.5f + 0.5f) * kH);
            return pixel_at(rgba, kW, std::min(x, kW - 1), std::min(y, kH - 1));
        };
        const auto sum = [](Pixel p) { return p.r + p.g + p.b; };
        const int lit = sum(sample_at({2.5f, 0, 0}));
        const int shadowed = sum(sample_at({-1.4f, 0, 0}));
        INFO("lit=" << lit << " shadowed=" << shadowed);
        CHECK(lit > 0);
        CHECK(shadowed * 10 < lit * 7);

        // Under achromatic lighting (neutral tonemap + no Rayleigh sky tint), neither contact occlusion
        // nor the neutral grade should tint grey stone.
        settings.sun_color = {1, 1, 1};
        settings.sky_zenith = settings.sky_horizon = {0.5f, 0.5f, 0.5f};
        settings.ground_color = {0.3f, 0.3f, 0.3f};
        settings.atmo_air = 0.0f;
        settings.atmo_dust = 0.0f;
        settings.atmo_ozone = 0.0f;
        settings.post_pro.tonemap_mode = 2; // Neutral
        REQUIRE(world.render_frame(camera, settings, items));
        REQUIRE(device->read_back(rgba));
        for (auto p : {sample_at({2.5f, 0, 0}), sample_at({-1.4f, 0, 0})}) {
            CHECK(std::max({p.r, p.g, p.b}) - std::min({p.r, p.g, p.b}) <= 2);
        }
    }
    CHECK(device->validation_error_count() == 0);
}

TEST_CASE("gpu: TAA converges on a static view and matches the unjittered image on flat areas") {
    constexpr u32 kW = 96, kH = 96;
    auto device = make_device(kW, kH);
    REQUIRE(device);
    {
        renderer::WorldRenderer world(*device, 512);
        REQUIRE(world.valid());
        const math::Vec4 grey{0.5f, 0.5f, 0.5f, 15.0f};
        renderer::MeshData ground, box;
        renderer::append(ground, renderer::make_plane(20.0f), math::Mat4::identity(), grey);
        renderer::append(box, renderer::make_cube(1.0f), math::translate({0, 1.0f, 0}), grey);
        const renderer::WorldDrawItem items[] = {{world.upload(ground)}, {world.upload(box)}};
        renderer::Camera camera;
        camera.position = {4, 5, 6};
        camera.target = {0, 0.5f, 0};
        renderer::WorldSettings settings;
        settings.fog_density = 0.0f;
        settings.shadow_radius = 8.0f;
        settings.ray_tracing = false; // isolate TAA from RT accumulation

        auto frame = [&](bool taa, int count) {
            settings.taa = taa;
            for (int i = 0; i < count; ++i) {
                REQUIRE(world.render_frame(camera, settings, items));
            }
            std::vector<u8> rgba;
            REQUIRE(device->read_back(rgba));
            return rgba;
        };
        const auto plain = frame(false, 2);
        const auto a = frame(true, 40);
        const auto b = frame(true, 1);
        int max_step = 0;
        int flat_err = 0;
        int flat_px = 0;
        for (u32 y = 1; y + 1 < kH; ++y) {
            for (u32 x = 1; x + 1 < kW; ++x) {
                const usize i = (static_cast<usize>(y) * kW + x) * 4;
                max_step = std::max(max_step, std::abs(int(a[i + 1]) - int(b[i + 1])));
                // Flat pixel: its 3x3 neighbourhood in the plain frame is uniform (no edge).
                bool flat = true;
                for (int dy = -1; dy <= 1 && flat; ++dy) {
                    for (int dx = -1; dx <= 1 && flat; ++dx) {
                        const usize j = ((static_cast<usize>(y) + dy) * kW + x + dx) * 4;
                        flat = std::abs(int(plain[j + 1]) - int(plain[i + 1])) <= 2;
                    }
                }
                if (flat) {
                    flat_err = std::max(flat_err, std::abs(int(a[i + 1]) - int(plain[i + 1])));
                    ++flat_px;
                }
            }
        }
        INFO("max frame-to-frame step " << max_step << ", max flat-area error " << flat_err);
        CHECK(flat_px > 1000);
        CHECK(flat_err <= 4);  // no colour drift or reprojection shift on surfaces
        CHECK(max_step <= 12); // converged: one jittered frame moves the resolve only slightly
    }
    CHECK(device->validation_error_count() == 0);
}

TEST_CASE("gpu: buffers can be created, updated and destroyed") {
    auto device = make_device();
    REQUIRE(device);
    const u32 data[4] = {1, 2, 3, 4};
    const auto buf = device->create_buffer({sizeof(data), rhi::BufferUsage::Vertex, data});
    REQUIRE(buf.valid());
    device->update_buffer(buf, data, sizeof(u32), 4);
    CHECK_THROWS_AS(device->update_buffer(buf, data, sizeof(data), 4), std::logic_error); // out of range
    device->destroy(buf);
    device->destroy(buf); // second destroy is a no-op
    CHECK(device->validation_error_count() == 0);
}

TEST_CASE("gpu: mesh streaming drops a far mesh to its coarsest LOD and brings the full chain back") {
    constexpr u32 kW = 128, kH = 128;
    auto device = make_device(kW, kH);
    REQUIRE(device);
    {
        renderer::WorldRenderer world(*device, 512);
        REQUIRE(world.valid());
        renderer::WorldRenderer::MeshStreamingSettings ms;
        ms.enabled = true;
        ms.min_mesh_kb = 64;
        ms.evict_frames = 40; // short, so the test can watch a release
        world.set_mesh_streaming(ms);

        const renderer::MeshId mesh = world.upload(renderer::make_icosphere(6)); // 81920 tris + 3 LODs
        REQUIRE(mesh.id != 0);
        const u64 full_bytes = world.geometry_report().mesh_buffers;
        CHECK(world.mesh_streaming_stats().streamable == 0u); // counted from the first update on

        renderer::WorldDrawItem item;
        item.mesh = mesh;
        item.transform = math::Mat4::identity();
        const renderer::WorldDrawItem items[] = {item};
        renderer::WorldSettings settings;
        settings.fog_density = 0.0f;
        settings.taa = false;
        settings.lod_pixel_error = 1.6f;

        auto run_until = [&](const renderer::Camera& cam, auto&& done) {
            for (int i = 0; i < 600; ++i) {
                REQUIRE(world.render_frame(cam, settings, items));
                if (done()) return true;
                std::this_thread::sleep_for(std::chrono::milliseconds(2)); // cache write / read run on a worker
            }
            return false;
        };

        renderer::Camera cam_far;
        cam_far.position = {0.0f, 2.0f, 400.0f};
        cam_far.target = {0.0f, 0.0f, 0.0f};
        cam_far.z_far = 1000.0f;
        CHECK(run_until(cam_far, [&] { return world.mesh_streaming_stats().proxy == 1u; }));
        const u64 proxy_bytes = world.geometry_report().mesh_buffers;
        MESSAGE("mesh buffers full " << full_bytes / 1024 << " KB -> proxy " << proxy_bytes / 1024 << " KB");
        CHECK(proxy_bytes * 10u < full_bytes); // the coarsest LOD is a small fraction of the chain
        CHECK(world.mesh_streaming_stats().cache_writes >= 1u);
        CHECK(world.mesh_streaming_stats().demoted_total >= 1u);

        renderer::Camera cam_near;
        cam_near.position = {0.0f, 0.4f, 2.6f};
        cam_near.target = {0.0f, 0.0f, 0.0f};
        CHECK(run_until(cam_near, [&] {
            const auto& s = world.mesh_streaming_stats();
            return s.full == 1u && s.loading == 0u;
        }));
        CHECK(world.mesh_streaming_stats().promoted_total >= 1u);
        CHECK(world.geometry_report().mesh_buffers == full_bytes); // the whole chain is back, nothing leaked
        REQUIRE(world.render_frame(cam_near, settings, items));
        std::vector<u8> rgba;
        REQUIRE(device->read_back(rgba));
        const usize ci = ((kH / 2) * kW + (kW / 2)) * 4;
        CHECK(rgba[ci + 0] > 40); // the full-detail sphere is drawn

        // World cell unloaded (render item 7): not drawn, but hinted -> stays resident.
        const std::span<const renderer::WorldDrawItem> nothing{};
        for (int i = 0; i < 80; ++i) {
            world.set_streaming_hints(items);
            REQUIRE(world.render_frame(cam_near, settings, nothing));
        }
        CHECK(world.mesh_streaming_stats().released == 0u);
        // Neither drawn nor hinted -> released entirely after evict_frames.
        bool released = false;
        for (int i = 0; i < 300 && !released; ++i) {
            REQUIRE(world.render_frame(cam_near, settings, nothing));
            released = world.mesh_streaming_stats().released == 1u;
        }
        CHECK(released);
        CHECK(world.geometry_report().mesh_buffers == 0u);
        // Drawn again: the draw is skipped until the read lands, then the full chain is back.
        REQUIRE(world.render_frame(cam_near, settings, items));
        CHECK(world.mesh_streaming_stats().dropped_draws == 1u);
        CHECK(run_until(cam_near, [&] {
            const auto& s = world.mesh_streaming_stats();
            return s.released == 0u && s.full == 1u && s.loading == 0u;
        }));
        CHECK(world.mesh_streaming_stats().restored_total >= 1u);
        CHECK(world.geometry_report().mesh_buffers == full_bytes);
    }
    CHECK(device->validation_error_count() == 0);
}

TEST_CASE("gpu: VGEO Cluster-DAG renders via Multi-Draw Indirect and simplifies with distance") {
    constexpr u32 kW = 128, kH = 128;
    auto device = make_device(kW, kH);
    REQUIRE(device);
    {
        renderer::WorldRenderer world(*device, 512);
        REQUIRE(world.valid());

        renderer::ModelData model;
        renderer::ModelPrimitive prim;
        prim.mesh = renderer::make_icosphere(4); // 5120 tris
        prim.material = 0;
        model.primitives.push_back(std::move(prim));
        renderer::MaterialData mat;
        mat.base_color_factor = {0.82f, 0.72f, 0.58f, 1.0f};
        mat.metallic_factor = 0.0f;
        mat.roughness_factor = 0.75f;
        model.materials.push_back(mat);

        const std::vector<renderer::MaterialId> mats = world.upload_materials(model);
        const renderer::VGeoAsset asset = renderer::cook_vgeo(model, math::Mat4::identity());
        REQUIRE(asset.max_level >= 1);
        const renderer::VGeoId vg = world.upload_vgeo(asset, mats);
        REQUIRE(vg.valid());

        renderer::WorldDrawItem item;
        item.vgeo = vg;
        item.transform = math::Mat4::identity();
        item.casts_shadow = true;
        const renderer::WorldDrawItem items[] = {item};

        renderer::WorldSettings settings;
        settings.fog_density = 0.0f;
        settings.taa = false;
        settings.lod_pixel_error = 1.6f;

        renderer::Camera cam_near;
        cam_near.position = {0.0f, 0.4f, 2.6f};
        cam_near.target = {0.0f, 0.0f, 0.0f};
        REQUIRE(world.render_frame(cam_near, settings, items));
        REQUIRE(world.render_frame(cam_near, settings, items));
        const auto st_near = world.stats();
        CHECK(st_near.vgeo_clusters_total == asset.clusters.size());
        CHECK(st_near.vgeo_clusters_drawn > 0);
        CHECK(st_near.triangles > 0);

        std::vector<u8> rgba;
        REQUIRE(device->read_back(rgba));
        // Centre pixel should hit the lit warm sphere (not pure sky blue).
        const usize ci = ((kH / 2) * kW + (kW / 2)) * 4;
        CHECK(rgba[ci + 0] > 40);

        renderer::Camera cam_far;
        cam_far.position = {0.0f, 5.0f, 65.0f};
        cam_far.target = {0.0f, 0.0f, 0.0f};
        REQUIRE(world.render_frame(cam_far, settings, items));
        const auto st_far = world.stats();
        CHECK(st_far.vgeo_clusters_drawn > 0);
        CHECK(st_far.vgeo_clusters_drawn < st_near.vgeo_clusters_drawn);
        CHECK(st_far.triangles < st_near.triangles);
    }
    CHECK(device->validation_error_count() == 0);
}

TEST_CASE("GPU: Clustered Forward+ (Point/Spot/Rect/IES) & MegaLights RT") {
    constexpr u32 kW = 192, kH = 128;
    auto device = make_device(kW, kH);
    REQUIRE(device);
    {
        renderer::WorldRenderer world(*device, 512);
        REQUIRE(world.valid());

        renderer::MeshData floor_m = renderer::make_cube(1.0f);
        for (auto& v : floor_m.vertices) {
            v.color = renderer::material_color(renderer::Material::Clay, {0.82f, 0.82f, 0.82f});
        }
        const renderer::MeshId floor_id = world.upload(floor_m);
        REQUIRE(floor_id.id != 0);

        renderer::WorldDrawItem floor_item;
        floor_item.mesh = floor_id;
        floor_item.transform = math::translate({0.0f, -0.5f, 0.0f}) * math::scale({20.0f, 1.0f, 20.0f});
        floor_item.casts_shadow = true;

        renderer::WorldDrawItem wall_item;
        wall_item.mesh = floor_id;
        wall_item.transform = math::translate({0.0f, 2.0f, 0.0f}) * math::scale({0.35f, 4.0f, 12.0f});
        wall_item.casts_shadow = true;

        const renderer::WorldDrawItem items[] = {floor_item, wall_item};

        renderer::Camera cam;
        cam.position = {0.0f, 5.5f, 6.2f};
        cam.target = {0.0f, 0.0f, 0.0f};

        renderer::WorldSettings settings;
        settings.sun_intensity = 0.0f;
        settings.ambient = 0.005f;
        settings.fog_density = 0.0f;
        settings.ssao = 0.0f;
        settings.contact_ao = 0.0f;
        settings.bounce = 0.0f;
        settings.bloom = 0.0f;
        settings.taa = false;
        settings.exposure = 1.0f;

        // 1. Raster Clustered Forward+ with Point + Spot + Rect + IES profiles
        settings.ray_tracing = false;
        renderer::SceneLight l_pt;
        l_pt.type = renderer::LightType::Point;
        l_pt.ies = renderer::IesProfile::StreetLamp;
        l_pt.position = {2.2f, 1.8f, 0.5f};
        l_pt.color = {1.0f, 0.88f, 0.72f};
        l_pt.intensity = 28.0f;
        l_pt.range = 14.0f;

        renderer::SceneLight l_spot;
        l_spot.type = renderer::LightType::Spot;
        l_spot.ies = renderer::IesProfile::MuseumSpot;
        l_spot.position = {-2.2f, 2.4f, 0.5f};
        l_spot.direction = {0.0f, -1.0f, 0.0f};
        l_spot.color = {0.25f, 0.85f, 1.0f};
        l_spot.intensity = 32.0f;
        l_spot.range = 12.0f;

        renderer::SceneLight l_rect;
        l_rect.type = renderer::LightType::Rect;
        l_rect.ies = renderer::IesProfile::SoftFlood;
        l_rect.position = {2.5f, 1.2f, -2.5f};
        l_rect.direction = {0.0f, -0.35f, 1.0f};
        l_rect.color = {1.0f, 0.35f, 0.65f};
        l_rect.intensity = 24.0f;
        l_rect.range = 12.0f;
        l_rect.radius = 1.2f;
        l_rect.height = 0.5f;

        settings.lights = {l_pt, l_spot, l_rect};
        REQUIRE(world.render_frame(cam, settings, items));
        CHECK(world.stats().active_lights == 3u);
        CHECK(world.stats().cluster_light_refs > 0u);

        std::vector<u8> rgba;
        REQUIRE(device->read_back(rgba));
        auto sample_lum = [&](u32 x, u32 y) -> int {
            const usize i = (static_cast<usize>(y) * kW + x) * 4u;
            return (rgba[i] + rgba[i + 1] + rgba[i + 2]) / 3;
        };
        CHECK(sample_lum(kW * 3 / 4, kH * 2 / 3) > 50);

        // 2. Hardware RT MegaLights soft shadows: single bright light on +X occluded from -X by wall at x = 0!
        if (world.ray_tracing_available()) {
            settings.ray_tracing = true;
            renderer::SceneLight one;
            one.type = renderer::LightType::Point;
            one.position = {2.4f, 1.5f, 0.4f};
            one.color = {1.0f, 1.0f, 1.0f};
            one.intensity = 40.0f;
            one.range = 16.0f;
            one.radius = 0.12f;
            one.casts_shadow = true;
            settings.lights = {one};
            for (int f = 0; f < 6; ++f) {
                REQUIRE(world.render_frame(cam, settings, items));
            }
            CHECK(world.stats().ray_traced);
            CHECK(world.stats().active_lights == 1u);
            REQUIRE(device->read_back(rgba));
            const int lit_right = sample_lum(kW * 3 / 4, kH * 2 / 3);
            const int shd_left = sample_lum(kW / 4, kH * 2 / 3);
            CHECK(lit_right > shd_left + 40);

            // 3. 64-light overlapping RIS stress test (all 4 types + all 8 IES profiles)
            settings.lights.clear();
            for (int i = 0; i < 64; ++i) {
                renderer::SceneLight ml;
                ml.type = static_cast<renderer::LightType>(i % 3);
                ml.ies = static_cast<renderer::IesProfile>(i % 8);
                ml.position = {static_cast<f32>((i % 8) - 4) * 1.4f + 0.7f, 1.8f, static_cast<f32>((i / 8) - 4) * 1.4f};
                ml.direction = (ml.type == renderer::LightType::Rect) ? math::Vec3{0.0f, -0.5f, 0.86f}
                                                                      : math::Vec3{0.0f, -1.0f, 0.0f};
                ml.color = {(i & 1) ? 1.0f : 0.3f, (i & 2) ? 0.9f : 0.3f, (i & 4) ? 1.0f : 0.3f};
                ml.intensity = 10.0f;
                ml.range = 10.0f;
                ml.radius = (ml.type == renderer::LightType::Rect) ? 0.8f : 0.14f;
                ml.height = 0.4f;
                ml.casts_shadow = true;
                settings.lights.push_back(ml);
            }
            REQUIRE(world.render_frame(cam, settings, items));
            REQUIRE(world.render_frame(cam, settings, items));
            CHECK(world.stats().active_lights > 0u);

            // 4. NOVA Real-Time Denoised Path Tracer (Radiance Cache + Albedo-Demod SVGF + RGBA32F convergence)
            settings.path_tracing = true;
            settings.pt_denoise = true;
            settings.pt_max_bounces = 5;
            settings.lights = {one};
            // PT pipelines compile asynchronously on first toggle so Studio never stalls; wait for warm-up to finish.
            for (int w = 0; w < 600; ++w) {
                REQUIRE(world.render_frame(cam, settings, items));
                if (world.stats().path_traced) break;
                if (!world.path_tracing_warming_up() && w > 2) break;
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
            }
            // Exercise moving camera frames first (temporal reprojection + radiance cache + SVGF!)
            for (int m = 0; m < 3; ++m) {
                renderer::Camera moved = cam;
                moved.position.x += static_cast<f32>(m) * 0.08f;
                REQUIRE(world.render_frame(moved, settings, items));
            }
            CHECK(world.stats().path_traced);
            CHECK(world.stats().pt_samples == 1u);
            // Stationary frames seamlessly accumulate to 8 SPP!
            for (int f = 0; f < 8; ++f) {
                REQUIRE(world.render_frame(cam, settings, items));
            }
            CHECK(world.stats().path_traced);
            CHECK(world.stats().pt_samples == 8u);
            REQUIRE(device->read_back(rgba));
            const int pt_lit = sample_lum(kW * 3 / 4, kH * 2 / 3);
            const int pt_shd = sample_lum(kW / 4, kH * 2 / 3);
            CHECK(pt_lit > pt_shd + 30);

            // 5. Raw Reference Path Tracer mode (unfiltered RGBA32F ground truth)
            settings.pt_denoise = false;
            for (int f = 0; f < 4; ++f) {
                REQUIRE(world.render_frame(cam, settings, items));
            }
            CHECK(world.stats().path_traced);
            CHECK(world.stats().pt_samples == 4u);
            REQUIRE(device->read_back(rgba));
            CHECK(sample_lum(kW * 3 / 4, kH * 2 / 3) > sample_lum(kW / 4, kH * 2 / 3) + 30);

            // Switching cleanly back to Hybrid RT resets path_traced & pt_samples
            settings.path_tracing = false;
            settings.pt_denoise = true;
            REQUIRE(world.render_frame(cam, settings, items));
            CHECK(!world.stats().path_traced);
            CHECK(world.stats().pt_samples == 0u);

            // 6. RAW High-Definition Screenshot Capture (Lossless PNG + 32-bit Linear RAW .hdr + 48-bit .ppm)
            renderer::WorldRenderer::RawScreenshotConfig cap_cfg{};
            cap_cfg.output_dir = "nova_test_captures";
            cap_cfg.target_width = 640u;
            cap_cfg.target_height = 360u;
            cap_cfg.save_png = true;
            cap_cfg.save_hdr = true;
            cap_cfg.save_raw16_ppm = true;
            cap_cfg.rt_warmup_frames = 2u;
            const auto cap = world.capture_raw_hd(cam, settings, items, cap_cfg);
            CHECK(cap.ok);
            CHECK(cap.width == 640u);
            CHECK(cap.height == 360u);
            CHECK(!cap.png_path.empty());
            CHECK(!cap.hdr_path.empty());
            CHECK(!cap.raw16_path.empty());
            std::error_code rm_ec;
            std::filesystem::remove_all("nova_test_captures", rm_ec);
        }
    }
    CHECK(device->validation_error_count() == 0);
}

int main(int argc, char** argv) {
    nova::set_assert_handler(&throwing_assert_handler);
    if (!make_device()) {
        // CI sets NOVA_REQUIRE_GPU where lavapipe is installed, so a broken driver can't skip silently.
        if (const char* req = std::getenv("NOVA_REQUIRE_GPU"); req && *req) {
            std::fprintf(stderr, "NOVA_REQUIRE_GPU is set but no Vulkan 1.3 device is available\n");
            return 1;
        }
        std::fprintf(stderr, "no Vulkan 1.3 device available; skipping GPU tests\n");
        return 77;
    }
    log::set_level(log::Level::Warn);
    doctest::Context context(argc, argv);
    return context.run();
}
