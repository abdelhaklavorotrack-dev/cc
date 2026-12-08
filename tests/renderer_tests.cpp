#include <doctest/doctest.h>

#include "nova/renderer/asset_exporter.hpp"
#include "nova/renderer/model.hpp"
#include "nova/renderer/hdri_loader.hpp"
#include <stb_image.h>
#include "nova/renderer/poly_mesh.hpp"
#include "nova/renderer/procedural_pbr.hpp"
#include "nova/renderer/water.hpp"
#include "nova/renderer/world_renderer.hpp"

#include <chrono>
#include <cstdlib>
#include <fstream>

TEST_CASE("water mesh is tessellated, tagged and faces upward") {
    const nova::renderer::MeshData water = nova::renderer::make_water_mesh(4.0f, 2.0f, 5, 3, 1.5f);
    REQUIRE(water.vertices.size() == 15);
    REQUIRE(water.indices.size() == 48);
    CHECK(water.vertices.front().position.y == doctest::Approx(1.5f));
    CHECK(water.vertices.front().color.w == static_cast<nova::f32>(nova::renderer::Material::Water));
    const auto& a = water.vertices[water.indices[0]].position;
    const auto& b = water.vertices[water.indices[1]].position;
    const auto& c = water.vertices[water.indices[2]].position;
    CHECK(nova::math::cross(b - a, c - a).y > 0.0f);
}

TEST_CASE("water wave query is deterministic and respects calm water") {
    nova::renderer::WaterSettings settings;
    const nova::math::Vec3 p{2.0f, 3.0f, -1.0f};
    CHECK(nova::renderer::water_displacement(p, settings, 5.0f) == nova::math::Vec3{});
    settings.wave_height = 0.8f;
    const nova::math::Vec3 first = nova::renderer::water_displacement(p, settings, 2.5f);
    const nova::math::Vec3 second = nova::renderer::water_displacement(p, settings, 2.5f);
    CHECK(first == second);
    CHECK(nova::renderer::water_height(p, settings, 2.5f) == doctest::Approx(p.y + first.y));
}

TEST_CASE("camera system: thin-lens focal length, multi-sensor FOV, prime kit and bookmarks") {
    using namespace nova::renderer;

    // 1. Thin-lens round-trip: Full Frame 35mm (24mm height) at 24mm focal -> 2 * atan(0.5) ~= 53.13 deg
    const nova::f32 fov_24 = vertical_fov_from_focal(24.0f, SensorFormat::FullFrame35mm);
    CHECK(nova::math::degrees(fov_24) == doctest::Approx(53.1301f).epsilon(0.01f));
    CHECK(focal_from_vertical_fov(fov_24, SensorFormat::FullFrame35mm) == doctest::Approx(24.0f).epsilon(0.01f));

    // 2. Smaller sensor (Micro 4/3) crops narrower FOV than Full Frame at the same focal length
    const nova::f32 fov_m43 = vertical_fov_from_focal(50.0f, SensorFormat::MicroFourThirds);
    const nova::f32 fov_ff = vertical_fov_from_focal(50.0f, SensorFormat::FullFrame35mm);
    const nova::f32 fov_imax = vertical_fov_from_focal(50.0f, SensorFormat::Imax70mm);
    CHECK(fov_m43 < fov_ff);
    CHECK(fov_ff < fov_imax);

    // 3. Prime lens kit selection & hyperfocal distance
    CameraRig rig;
    rig.select_prime_lens(4); // 85mm Portrait Prime
    CHECK(rig.focal_length_mm == doctest::Approx(85.0f));
    CHECK(rig.lens.aperture_fstop == doctest::Approx(1.4f));
    CHECK(hyperfocal_distance_m(85.0f, 1.4f, SensorFormat::FullFrame35mm) > 100.0f);

    // 4. Dutch angle roll keeps up-vector unit-length and orthogonal to forward
    rig.roll_deg = 25.0f;
    rig.active_roll_deg = 25.0f;
    const nova::math::Vec3 fwd{0.0f, 0.0f, -1.0f};
    const nova::math::Vec3 up = rig.rolled_up(fwd);
    CHECK(nova::math::length(up) == doctest::Approx(1.0f).epsilon(1e-4f));
    CHECK(nova::math::dot(up, fwd) == doctest::Approx(0.0f).epsilon(1e-4f));

    // 5. Camera bookmark save & instant recall
    nova::math::Vec3 pos{12.0f, 3.5f, -8.0f};
    nova::f32 yaw = 1.2f, pitch = -0.25f;
    rig.save_slot(0, pos, yaw, pitch);
    CHECK(rig.slots[0].occupied);
    rig.select_prime_lens(0); // switch to 14mm
    nova::math::Vec3 pos2{0.0f, 0.0f, 0.0f};
    nova::f32 yaw2 = 0.0f, pitch2 = 0.0f;
    CHECK(rig.recall_slot(0, true, pos2, yaw2, pitch2));
    CHECK(pos2.x == doctest::Approx(12.0f));
    CHECK(rig.focal_length_mm == doctest::Approx(85.0f));
}

TEST_CASE("poly mesh: Blender-style modeling operations (loop cut, inset, extrude, bevel, subdivide, delete)") {
    using namespace nova::renderer;

    // 1. Box starts with 8 vertices, 6 quads, 12 edges
    PolyMesh m = PolyMesh::make_box(4.0f, 3.0f, 4.0f);
    REQUIRE(m.vertices.size() == 8);
    REQUIRE(m.faces.size() == 6);
    CHECK(m.unique_edges().size() == 12);

    // 2. Raycast hits front +Z face
    nova::f32 t = 0.0f;
    const nova::i32 front_fi = m.raycast_face({0.0f, 0.0f, 10.0f}, {0.0f, 0.0f, -1.0f}, t);
    REQUIRE(front_fi == 0);
    CHECK(t == doctest::Approx(8.0f).epsilon(0.01f));

    // 3. Loop Cut (2 cuts around the box ring -> adds 2*4 = 8 new faces, 6 -> 14 faces)
    const PolyEdge ring_edge = PolyEdge::make(4, 5);
    const auto preview = m.loop_cut_preview(ring_edge, 0.5f, 2);
    CHECK(preview.size() == 8); // 4 quads * 2 cuts
    const PolyEditResult lc = m.loop_cut(ring_edge, 0.5f, 2);
    REQUIRE(lc.ok);
    CHECK(m.faces.size() == 14);
    CHECK(lc.new_edges.size() == 8);

    // 4. Inset Face (window frame: 1 face -> 1 inner + 4 border quads = +4 faces)
    const nova::usize faces_before_inset = m.faces.size();
    const PolyEditResult ins = m.inset_faces({0}, 0.25f, 0.0f);
    REQUIRE(ins.ok);
    CHECK(m.faces.size() == faces_before_inset + 4);
    REQUIRE(ins.new_faces.size() == 1);

    // 5. Extrude inner window face inward by -0.35m (+4 side wall quads)
    const nova::usize faces_before_ext = m.faces.size();
    const PolyEditResult ext = m.extrude_faces(ins.new_faces, -0.35f);
    REQUIRE(ext.ok);
    CHECK(m.faces.size() == faces_before_ext + 4);

    // 6. Bevel edges on a fresh cube (2 segments -> smooth chamfered edges + 8 corner caps)
    PolyMesh b = PolyMesh::make_box(2.0f, 2.0f, 2.0f);
    const PolyEditResult bev = b.bevel_edges(b.unique_edges(), 0.15f, 2);
    REQUIRE(bev.ok);
    CHECK(b.faces.size() > 6 + 12 * 2); // 6 original + 24 bevel quads + 8 corners

    // 7. Subdivide a fresh cube (1 pass -> 6 * 4 = 24 quads)
    PolyMesh s = PolyMesh::make_box(2.0f, 2.0f, 2.0f);
    const PolyEditResult sub = s.subdivide_faces({}, 1);
    REQUIRE(sub.ok);
    CHECK(s.faces.size() == 24);

    // 8. Export to GPU MeshData produces valid non-empty triangles, unit normals, and valid indices
    const MeshData md = m.to_mesh_data();
    REQUIRE(!md.vertices.empty());
    REQUIRE(md.indices.size() >= m.faces.size() * 3);
    for (nova::u32 idx : md.indices) {
        CHECK(idx < md.vertices.size());
    }
    CHECK(nova::math::length(md.vertices.front().normal) == doctest::Approx(1.0f).epsilon(1e-3f));

    // 9. Delete face opens a window cleanly
    const nova::usize faces_before_del = m.faces.size();
    CHECK(m.delete_faces(ext.new_faces));
    CHECK(m.faces.size() == faces_before_del - 1);

    // 10. Alt+E: Extrude Along Normals, Extrude Individual Faces, and Shift+D Duplicate Faces
    PolyMesh ae = PolyMesh::make_box(2.0f, 2.0f, 2.0f);
    std::vector<nova::math::Vec3> vnorms;
    const PolyEditResult ean = ae.extrude_along_normals({0, 2}, 0.4f, &vnorms);
    REQUIRE(ean.ok);
    CHECK(ean.new_verts.size() == vnorms.size());
    CHECK(ae.faces.size() > 6);

    PolyMesh ind = PolyMesh::make_box(2.0f, 2.0f, 2.0f);
    const PolyEditResult eind = ind.extrude_individual_faces({0, 2}, 0.5f, &vnorms);
    REQUIRE(eind.ok);
    CHECK(ind.faces.size() == 6 + 8); // 4 side quads per extruded face

    const PolyEditResult dup = ind.duplicate_faces({0});
    REQUIRE(dup.ok);
    CHECK(ind.faces.size() == 6 + 8 + 1);
}

TEST_CASE("procedural pbr: limestone paver maps are valid, physically plausible, and seed-sensitive") {
    using namespace nova::renderer;

    const ProceduralPbrMaps a = make_limestone_paver_maps({128u, 3.6f, 1.0f});
    const ProceduralPbrMaps a_repeat = make_limestone_paver_maps({128u, 3.6f, 1.0f});
    const ProceduralPbrMaps b = make_limestone_paver_maps({128u, 3.6f, 42.5f});

    REQUIRE(a.albedo.width == 128u);
    REQUIRE(a.albedo.height == 128u);
    REQUIRE(a.albedo.rgba.size() == 128u * 128u * 4u);
    REQUIRE(a.normal.rgba.size() == 128u * 128u * 4u);
    REQUIRE(a.metallic_roughness.rgba.size() == 128u * 128u * 4u);
    REQUIRE(a.occlusion.rgba.size() == 128u * 128u * 4u);

    // Deterministic for identical seed
    CHECK(a.albedo.rgba == a_repeat.albedo.rgba);
    CHECK(a.normal.rgba == a_repeat.normal.rgba);

    // Different seed changes layout
    CHECK(a.albedo.rgba != b.albedo.rgba);

    // Inspect pixels: non-metallic, varied warm limestone albedo, varied roughness/AO, unit +Z normals
    nova::u8 min_rough = 255, max_rough = 0;
    nova::u8 min_ao = 255, max_ao = 0;
    bool any_non_zero_metallic = false;
    bool all_normals_unit_plus_z = true;

    const nova::usize px_count = 128u * 128u;
    for (nova::usize i = 0; i < px_count; ++i) {
        const nova::usize o = i * 4u;
        const nova::u8 rough = a.metallic_roughness.rgba[o + 1u];
        const nova::u8 metal = a.metallic_roughness.rgba[o + 2u];
        const nova::u8 ao = a.occlusion.rgba[o + 0u];
        min_rough = std::min(min_rough, rough);
        max_rough = std::max(max_rough, rough);
        min_ao = std::min(min_ao, ao);
        max_ao = std::max(max_ao, ao);
        if (metal != 0u) any_non_zero_metallic = true;

        const nova::f32 nx = (static_cast<nova::f32>(a.normal.rgba[o + 0u]) / 255.0f) * 2.0f - 1.0f;
        const nova::f32 ny = (static_cast<nova::f32>(a.normal.rgba[o + 1u]) / 255.0f) * 2.0f - 1.0f;
        const nova::f32 nz = (static_cast<nova::f32>(a.normal.rgba[o + 2u]) / 255.0f) * 2.0f - 1.0f;
        const nova::f32 len = std::sqrt(nx * nx + ny * ny + nz * nz);
        if (nz <= 0.0f || std::abs(len - 1.0f) > 0.05f) {
            all_normals_unit_plus_z = false;
        }
    }

    CHECK_FALSE(any_non_zero_metallic);
    CHECK(all_normals_unit_plus_z);
    CHECK(min_rough < 140u); // worn stone patches reach smooth specular values
    CHECK(max_rough > 220u); // mortar joints are rough (> 0.90)
    CHECK(min_ao < 120u);    // recessed mortar joints have strong ambient occlusion
    CHECK(max_ao > 235u);    // flat slab faces are unoccluded
}

TEST_CASE("hdri_loader: universal Radiance HDR (RLE + streaming 16K), PFM, and extension checks") {
    using namespace nova::renderer;

    CHECK(is_hdri_extension("sky.hdr"));
    CHECK(is_hdri_extension("SKY.HDRI"));
    CHECK(is_hdri_extension("studio_4k.EXR"));
    CHECK(is_hdri_extension("env.pfm"));
    CHECK(is_hdri_extension("env.rgbe"));
    CHECK(is_hdri_extension("env.dds"));
    CHECK_FALSE(is_hdri_extension("albedo.png"));

    // 1. Synthetic Radiance HDR with CRLF header + new-style adaptive RLE (16x8 -> downscaled to 8x4)
    const auto tmp_dir = std::filesystem::temp_directory_path();
    const auto hdr_path = tmp_dir / "nova_test_rle.hdr";
    {
        std::ofstream f(hdr_path, std::ios::binary);
        const std::string header = "#?RADIANCE\r\n# Test\r\nFORMAT=32-bit_rle_rgbe\r\n\r\n-Y 8 +X 16\r\n";
        f.write(header.data(), static_cast<std::streamsize>(header.size()));
        for (int y = 0; y < 8; ++y) {
            const nova::u8 sc_hdr[4] = {2u, 2u, 0u, 16u};
            f.write(reinterpret_cast<const char*>(sc_hdr), 4);
            // 4 RLE planes: R=200, G=160, B=120, E=(y==1 ? 132 : 129)
            const nova::u8 vals[4] = {200u, 160u, 120u, static_cast<nova::u8>(y == 1 ? 132u : 129u)};
            for (int c = 0; c < 4; ++c) {
                const nova::u8 run[2] = {static_cast<nova::u8>(128u + 16u), vals[c]};
                f.write(reinterpret_cast<const char*>(run), 2);
            }
        }
    }
    HdriImage img{};
    std::string err;
    REQUIRE(load_hdri_image(hdr_path, img, &err, 8u));
    CHECK(img.width == 8u);
    CHECK(img.height == 4u);
    CHECK(img.rgba16f.size() == 8u * 4u * 4u);
    CHECK(img.info.peak_luminance > 5.0f);
    CHECK(img.info.avg_luminance > 0.5f);
    std::error_code ec;
    std::filesystem::remove(hdr_path, ec);

    // 2. Synthetic PFM RGB32F little-endian
    const auto pfm_path = tmp_dir / "nova_test.pfm";
    {
        std::ofstream f(pfm_path, std::ios::binary);
        const std::string header = "PF\n4 2\n-1.0\n";
        f.write(header.data(), static_cast<std::streamsize>(header.size()));
        const float px[3] = {2.0f, 1.5f, 1.0f};
        for (int i = 0; i < 8; ++i) {
            f.write(reinterpret_cast<const char*>(px), sizeof(px));
        }
    }
    HdriImage pfm_img{};
    REQUIRE(load_hdri_image(pfm_path, pfm_img, &err, 4096u));
    CHECK(pfm_img.width == 4u);
    CHECK(pfm_img.height == 2u);
    CHECK(pfm_img.info.avg_luminance == doctest::Approx(1.5703f).epsilon(0.05f));
    std::filesystem::remove(pfm_path, ec);

    // 3. Optional large real-world HDR (e.g. 16K Radiance): opt in by pointing NOVA_TEST_HDRI_16K at the file.
    const char* real_16k_env = std::getenv("NOVA_TEST_HDRI_16K");
    const std::filesystem::path real_16k = real_16k_env ? real_16k_env : "";
    if (!real_16k.empty() && std::filesystem::exists(real_16k, ec)) {
        HdriImage big{};
        std::string big_err;
        REQUIRE(load_hdri_image(real_16k, big, &big_err, 4096u));
        CHECK(big.width == 4096u);
        CHECK(big.height == 2048u);
        CHECK(big.rgba16f.size() == 4096u * 2048u * 4u);
        CHECK(big.info.peak_luminance > 1.0f);
        CHECK(big.info.avg_luminance > 0.01f);
    }
}

TEST_CASE("asset_exporter: binary GLB 2.0 (with KHR_materials_transmission/ior) and lossless PNG round-trip") {
    using namespace nova::renderer;

    const auto tmp_dir = std::filesystem::temp_directory_path();
    const auto glb_path = tmp_dir / "nova_test_crystal_mesh.glb";
    const auto png_path = tmp_dir / "nova_test_pbr_tex.png";
    std::error_code ec;

    MeshData src_mesh = make_cube(1.0f);
    GlbExportMaterial glass_mat{};
    glass_mat.name = "Optical_Crystal_Glass";
    glass_mat.base_color = {0.96f, 0.98f, 1.0f, 0.18f};
    glass_mat.metallic = 0.0f;
    glass_mat.roughness = 0.02f;
    glass_mat.transmission = 0.95f;
    glass_mat.ior = 1.52f;

    std::string err;
    REQUIRE(save_mesh_glb(glb_path, src_mesh, glass_mat, "Crystal_Block"));

    auto loaded = load_gltf(glb_path, &err);
    REQUIRE(loaded.has_value());
    REQUIRE(loaded->primitives.size() == 1u);
    CHECK(loaded->primitives[0].mesh.vertices.size() == src_mesh.vertices.size());
    CHECK(loaded->primitives[0].mesh.indices.size() == src_mesh.indices.size());
    REQUIRE(loaded->materials.size() == 1u);
    CHECK(loaded->materials[0].transmission_factor == doctest::Approx(0.95f).epsilon(0.01f));
    CHECK(loaded->materials[0].ior == doctest::Approx(1.52f).epsilon(0.01f));
    CHECK(loaded->materials[0].alpha_mode == AlphaMode::Blend);

    // Verify ultra-light direct GLB preview micro-parser (0 textures decoded, glass transmission preserved!)
    const PreviewMesh pm = load_preview_mesh_fast(glb_path, 4000u);
    REQUIRE(pm.valid());
    CHECK(pm.orig_tris == src_mesh.indices.size() / 3u);
    REQUIRE(!pm.mats.empty());
    CHECK(pm.mats[0].transmission == doctest::Approx(0.95f).epsilon(0.01f));
    std::filesystem::remove(glb_path, ec);

    ImageData src_img{};
    src_img.width = 16u;
    src_img.height = 16u;
    src_img.rgba.resize(16u * 16u * 4u);
    for (nova::usize i = 0; i < src_img.rgba.size(); i += 4u) {
        src_img.rgba[i + 0u] = 210u;
        src_img.rgba[i + 1u] = 145u;
        src_img.rgba[i + 2u] = 75u;
        src_img.rgba[i + 3u] = 255u;
    }
    REQUIRE(save_image_png(png_path, src_img));

    int w = 0, h = 0, comp = 0;
    stbi_uc* px = stbi_load(png_path.string().c_str(), &w, &h, &comp, 4);
    REQUIRE(px != nullptr);
    CHECK(w == 16);
    CHECK(h == 16);
    CHECK(px[0] == 210u);
    CHECK(px[1] == 145u);
    CHECK(px[2] == 75u);
    CHECK(px[3] == 255u);
    stbi_image_free(px);
    std::filesystem::remove(png_path, ec);
}
