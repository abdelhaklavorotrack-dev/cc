#include <doctest/doctest.h>

#include "../apps/guerrilla/rose_de_mai_showcase.hpp"

#include <cmath>
#include <vector>

namespace {

void check_mesh_valid(const nova::renderer::MeshData& m) {
    CHECK(!m.vertices.empty());
    CHECK(!m.indices.empty());
    CHECK((m.indices.size() % 3u) == 0u);
    for (const auto idx : m.indices) {
        CHECK(idx < m.vertices.size());
    }
    for (const auto& v : m.vertices) {
        CHECK(std::isfinite(v.position.x));
        CHECK(std::isfinite(v.position.y));
        CHECK(std::isfinite(v.position.z));
        CHECK(std::isfinite(v.normal.x));
        CHECK(std::isfinite(v.normal.y));
        CHECK(std::isfinite(v.normal.z));
    }
}

} // namespace

TEST_CASE("RoseShowcase physics slosh, fill level, cap lift, and pending spray") {
    using namespace guerrilla::rose;

    RosePhysics phys;
    phys.reset();
    CHECK(phys.fill_frac == doctest::Approx(0.84f));
    const f32 d_high = phys.d;

    phys.set_fill_ml(25.0f);
    CHECK(phys.fill_frac == doctest::Approx(0.25f));
    CHECK(phys.d < d_high);

    phys.set_fill_ml(84.0f);
    phys.trigger_shake();
    CHECK(phys.active);

    // Step 1 second at 60 Hz; slosh and waves must stay finite and bounded
    for (int i = 0; i < 60; ++i) {
        (void)phys.update(1.0f / 60.0f);
    }
    CHECK(std::isfinite(phys.n.x));
    CHECK(std::isfinite(phys.n.y));
    CHECK(std::isfinite(phys.n.z));
    CHECK(phys.n.y > 0.35f);
    CHECK(phys.bub_e >= 0.0f);
    CHECK(phys.bub_e <= 1.0f);

    // Open cap with pending_spray -> must fire spray once cap lifts past threshold
    CHECK(phys.toggle_cap());
    phys.pending_spray = true;
    bool spray_fired = false;
    for (int i = 0; i < 120; ++i) {
        if (phys.update(1.0f / 60.0f)) {
            spray_fired = true;
        }
    }
    CHECK(spray_fired);
    CHECK(phys.cap_lift > 0.90f);
    CHECK(!phys.pending_spray);
}

TEST_CASE("RoseShowcase procedural geometry builders produce valid meshes") {
    using namespace guerrilla::rose;

    const auto bottle = make_rose_bottle_glass();
    const auto collar = make_rose_collar();
    const auto skirt  = make_rose_cap_skirt();
    const auto knurl  = make_rose_cap_knurl();
    const auto bevel  = make_rose_cap_bevel();
    check_mesh_valid(bottle);
    check_mesh_valid(make_rose_dip_tube());
    check_mesh_valid(collar);
    check_mesh_valid(make_rose_atomizer());
    check_mesh_valid(skirt);
    check_mesh_valid(knurl);
    check_mesh_valid(bevel);
    check_mesh_valid(make_rose_cap_medallion());
    check_mesh_valid(make_rose_front_label());
    check_mesh_valid(make_studio_cyclorama());

    // CAD watertightness checks:
    // 1. Collar bottom seats flush on/into bottle shoulder (no floating/pinched gap!)
    f32 collar_min_y = 1e9f, bottle_max_y = -1e9f;
    for (const auto& v : collar.vertices) collar_min_y = std::min(collar_min_y, v.position.y);
    for (const auto& v : bottle.vertices) bottle_max_y = std::max(bottle_max_y, v.position.y);
    CHECK(collar_min_y <= 1.132f);
    CHECK(bottle_max_y >= 1.340f);

    // 2. Cap skirt spans full underside overhang out to lower chrome bevel (no hollow gap!)
    f32 skirt_max_x = 0.0f, skirt_max_y = -1e9f, knurl_min_y = 1e9f, knurl_max_y = -1e9f;
    for (const auto& v : skirt.vertices) {
        skirt_max_x = std::max(skirt_max_x, std::abs(v.position.x));
        skirt_max_y = std::max(skirt_max_y, v.position.y);
    }
    for (const auto& v : knurl.vertices) {
        knurl_min_y = std::min(knurl_min_y, v.position.y);
        knurl_max_y = std::max(knurl_max_y, v.position.y);
    }
    CHECK(skirt_max_x > 0.72f); // must bridge all the way out to the cap block width (~0.75-0.78)!
    CHECK(skirt_max_y == doctest::Approx(RoseCapMeridians::kYSkirtEnd).epsilon(0.005));
    CHECK(knurl_min_y == doctest::Approx(RoseCapMeridians::kYKnurlStart).epsilon(0.005));
    CHECK(knurl_max_y == doctest::Approx(RoseCapMeridians::kYKnurlEnd).epsilon(0.005));

    // Fixed-topology dynamic liquid & bubble builders
    RosePhysics phys;
    phys.reset();
    nova::renderer::MeshData liq;
    RoseLiquidMeshBuilder::fill_vertices(phys, liq.vertices, &liq.indices);
    check_mesh_valid(liq);
    const usize vcount = liq.vertices.size();

    phys.trigger_shake();
    (void)phys.update(0.05f);
    std::vector<nova::renderer::Vertex> updated_verts;
    RoseLiquidMeshBuilder::fill_vertices(phys, updated_verts, nullptr);
    CHECK(updated_verts.size() == vcount);

    nova::renderer::MeshData bub;
    RoseBubblesMeshBuilder::fill_vertices(phys, bub.vertices, &bub.indices);
    check_mesh_valid(bub);
}

TEST_CASE("RoseShowcase procedural PBR textures, mist, and synthesized audio clips") {
    using namespace guerrilla::rose;

    const auto knurl = generate_knurl_textures(64u, 32u);
    CHECK(knurl.base_color.rgba.size() == 64u * 32u * 4u);
    CHECK(knurl.normal.rgba.size() == 64u * 32u * 4u);
    CHECK(knurl.metallic_roughness.rgba.size() == 64u * 32u * 4u);

    const auto med = generate_medallion_textures(64u);
    CHECK(med.base_color.rgba.size() == 64u * 64u * 4u);

    const auto lbl = generate_front_label_texture(128u);
    CHECK(lbl.rgba.size() == 128u * 128u * 4u);
    bool has_ink = false;
    for (usize i = 3; i < lbl.rgba.size(); i += 4) {
        if (lbl.rgba[i] > 128u) {
            has_ink = true;
            break;
        }
    }
    CHECK(has_ink);

    for (int m = 0; m < 4; ++m) {
        const auto bg = generate_velvet_backdrop_texture(static_cast<LightPreset>(m), 32u, 32u);
        CHECK(bg.rgba.size() == 32u * 32u * 4u);
    }

    // 1:1 Studio Softbox HDRI dome validation
    const auto hdri = generate_rose_studio_hdri(LightPreset::AdStudio, 256u, 128u);
    CHECK(hdri.width == 256u);
    CHECK(hdri.height == 128u);
    CHECK(hdri.rgba16f.size() == 256u * 128u * 4u);
    CHECK(hdri.info.peak_luminance > 8.0f);

    // Mist spray emission and particle export
    RoseMistSystem mist;
    mist.emit_spritz({0.0f, 2.0f, 0.2f}, {0.0f, 0.2f, 1.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f});
    CHECK(!mist.drops.empty());
    mist.update(0.1f);
    std::vector<nova::renderer::WorldSettings::VolumetricParticle> vp;
    mist.emit_to(vp);
    CHECK(!vp.empty());

    // 48 kHz synthesized audio clips
    const auto cap_open = make_cap_sound_clip(true);
    const auto cap_close = make_cap_sound_clip(false);
    const auto spritz = make_spritz_sound_clip();
    REQUIRE(cap_open != nullptr);
    REQUIRE(cap_close != nullptr);
    REQUIRE(spritz != nullptr);
    CHECK(cap_open->sample_rate == 48000u);
    CHECK(cap_open->channels == 1u);
    CHECK(!cap_open->mono_samples.empty());
    CHECK(!cap_close->mono_samples.empty());
    CHECK(!spritz->mono_samples.empty());
}
