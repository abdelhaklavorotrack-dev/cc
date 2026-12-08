// FBX / OBJ importer (ufbx) - fixtures in tests/assets/fbx_obj (Blender-exported crate monkey + red box, external PNG)
// plus the raw Mixamo-style locomotion pack in assets/Animations/TPS_Locomotion/raw_fbx when it is present.
#include "nova/gameplay/pawn_animation.hpp"
#include "nova/gameplay/pawn_system.hpp"
#include "nova/renderer/model.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <string>
#include <thread>

using namespace nova;
using namespace nova::renderer;

namespace {
std::filesystem::path fixture(const char* name) {
    return std::filesystem::path(NOVA_TEST_FIXTURE_DIR) / "fbx_obj" / name;
}
const MaterialData* find_mat(const ModelData& m, const char* name) {
    for (const auto& mt : m.materials) {
        if (mt.name == name) return &mt;
    }
    return nullptr;
}
void check_props(const ModelData& m) {
    CHECK(m.primitives.size() == 2);
    CHECK(m.materials.size() == 2);
    REQUIRE(m.images.size() == 1); // Textures/crate_albedo.png found next to the model
    CHECK(m.images[0].width == 256);
    CHECK(m.images[0].height == 256);
    // Blender Z-up -> Y-up: box centre (3, 1, 0) in Blender becomes (3, 0, -1); size 2.
    CHECK(m.bounds_max.x == doctest::Approx(4.0f).epsilon(0.01));
    CHECK(m.bounds_min.y == doctest::Approx(-1.0f).epsilon(0.01));
    CHECK(m.bounds_max.y == doctest::Approx(1.0f).epsilon(0.01));
    CHECK(m.bounds_min.z == doctest::Approx(-2.0f).epsilon(0.01));
    const MaterialData* crate = find_mat(m, "CrateMat");
    const MaterialData* red = find_mat(m, "Red");
    REQUIRE(crate != nullptr);
    REQUIRE(red != nullptr);
    CHECK(crate->base_color_image == 0);
    CHECK(crate->roughness_factor == doctest::Approx(0.35f).epsilon(0.03));
    CHECK(red->base_color_image == -1);
    CHECK(red->base_color_factor.x == doctest::Approx(1.0f));
    CHECK(red->base_color_factor.y == doctest::Approx(0.0f));
    CHECK(red->metallic_factor == doctest::Approx(0.0f));
    for (const auto& p : m.primitives) {
        CHECK_FALSE(p.mesh.vertices.empty());
        CHECK(p.mesh.indices.size() % 3 == 0);
    }
}
} // namespace

TEST_CASE("fbx_obj: OBJ + MTL with an external texture") {
    std::string err;
    auto m = load_model(fixture("props.obj"), &err);
    REQUIRE_MESSAGE(m.has_value(), err);
    check_props(*m);
}

TEST_CASE("fbx_obj: binary FBX with an external texture") {
    std::string err;
    auto m = load_model(fixture("props.fbx"), &err);
    REQUIRE_MESSAGE(m.has_value(), err);
    check_props(*m);
}

TEST_CASE("fbx_obj: supported extensions and missing files") {
    CHECK(is_supported_model_file("a/b/Hero.FBX"));
    CHECK(is_supported_model_file("prop.obj"));
    CHECK(is_supported_model_file("x.glb"));
    CHECK(is_supported_model_file("x.gltf"));
    CHECK_FALSE(is_supported_model_file("x.blend"));
    std::string err;
    CHECK_FALSE(load_model(fixture("does_not_exist.fbx"), &err).has_value());
    CHECK_FALSE(err.empty());
}

TEST_CASE("fbx_obj: GlbHyperStream streams FBX geometry then its textures") {
    GlbHyperStream hs;
    REQUIRE(hs.start(fixture("props.fbx")));
    for (int i = 0; i < 10000 && !hs.geometry_ready() && !hs.failed(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    REQUIRE_FALSE(hs.failed());
    REQUIRE(hs.geometry_ready());
    ModelData m = hs.take_geometry();
    CHECK(m.primitives.size() == 2);
    int textures = 0;
    StreamedTexture t;
    for (int i = 0; i < 10000; ++i) {
        while (hs.pop_decoded_texture(t)) ++textures;
        if (hs.all_textures_done()) {
            while (hs.pop_decoded_texture(t)) ++textures;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(textures == 1);
}

TEST_CASE("fbx_obj: raw Mixamo FBX character + animation-only FBX clips drive the pawn") {
    const std::filesystem::path dir =
        std::filesystem::path(NOVA_TEST_ASSET_DIR) / "Animations" / "TPS_Locomotion" / "raw_fbx";
    if (!std::filesystem::exists(dir / "ROBOOTobj.fbx")) return; // pack not checked out

    std::string err;
    auto ch = load_model(dir / "ROBOOTobj.fbx", &err);
    REQUIRE_MESSAGE(ch.has_value(), err);
    CHECK(ch->skins.size() >= 1);
    // The file is tagged centimeters but holds meters: the importer must not shrink it to ~1 cm.
    CHECK(ch->bounds_max.y - ch->bounds_min.y > 0.5f);

    auto idle = load_model(dir / "idle.fbx", &err);
    REQUIRE_MESSAGE(idle.has_value(), err);
    CHECK(idle->primitives.empty());
    REQUIRE(idle->animations.size() == 1);
    CHECK(idle->animations[0].name == "idle"); // "mixamo.com" take renamed after the file
    CHECK(idle->animations[0].duration > 1.0f);

    gameplay::CharacterAnimator an;
    REQUIRE(an.load_character_glb(dir / "ROBOOTobj.fbx", 1.78f, &err));
    CHECK(an.import_animations_from_glb(dir / "idle.fbx") == 1);
    CHECK(an.import_animations_from_glb(dir / "running.fbx") == 1);
    CHECK(an.find_clip("idle") >= 0);
    CHECK(an.find_clip("running") >= 0);
}

TEST_CASE("fbx_obj: pistol armed pack - draw / holster swaps clips, speeds and weapon socket") {
    const std::filesystem::path manifest =
        std::filesystem::path(NOVA_TEST_ASSET_DIR) / "Animations" / "TPS_Locomotion" / "tps_locomotion_manifest.json";
    if (!std::filesystem::exists(manifest)) return;
    gameplay::PawnSystem ps;
    std::string err;
    REQUIRE_MESSAGE(ps.load_locomotion_pack(manifest, &err), err);
    if (ps.armed_pack_path.empty()) return; // pack without "armed_pack"
    auto& an = ps.animator;
    REQUIRE(an.has_armed_set());
    CHECK(an.armed_slot_bindings()[static_cast<usize>(gameplay::AnimSlot::Run)].clip_index >= 0);
    CHECK(an.armed_slot_bindings()[static_cast<usize>(gameplay::AnimSlot::RunBack)].clip_index >= 0);
    const i32 unarmed_idle = an.slot_bindings()[0].clip_index;
    const f32 unarmed_walk = ps.movement.walk_speed;

    std::vector<gameplay::PawnAudioEvent> aud;
    ps.state.grounded = true;
    for (int i = 0; i < 20; ++i) an.update(1.0f / 60.0f, ps.state, aud);
    ps.set_armed(true);
    CHECK(an.is_armed());
    CHECK(ps.state.is_armed);
    CHECK(an.slot_bindings()[0].clip_index != unarmed_idle);
    CHECK(ps.movement.walk_speed == doctest::Approx(ps.armed_walk_speed));
    CHECK_FALSE(an.has_turn_in_place_clips()); // unarmed turn clips must not play with a pistol in hand
    for (int i = 0; i < 40; ++i) an.update(1.0f / 60.0f, ps.state, aud);

    // Two-hand grip: weapon socket in front of the chest, barrel forward, close to the left hand
    const gameplay::PawnSocket* w = an.find_socket("WeaponR");
    const gameplay::PawnSocket* lh = an.find_socket("LeftHand");
    REQUIRE(w != nullptr);
    REQUIRE(lh != nullptr);
    const math::Vec3 gp{w->world_transform.m[3][0], w->world_transform.m[3][1], w->world_transform.m[3][2]};
    const math::Vec3 lp{lh->world_transform.m[3][0], lh->world_transform.m[3][1], lh->world_transform.m[3][2]};
    const math::Vec3 barrel = math::normalize(math::Vec3{w->world_transform.m[2][0], w->world_transform.m[2][1], w->world_transform.m[2][2]});
    CHECK(gp.y > 1.1f);
    CHECK(gp.z > 0.25f);
    CHECK(barrel.z > 0.8f);
    CHECK(math::length(gp - lp) < 0.2f);

    // Skinned character still stands (hips retargeted into the glTF Armature space)
    std::vector<std::vector<renderer::Vertex>> verts;
    REQUIRE(an.evaluate_skinning(verts, false));
    f32 ymin = 1e9f, ymax = -1e9f;
    for (const auto& p : verts) for (const auto& v : p) { ymin = std::min(ymin, v.position.y); ymax = std::max(ymax, v.position.y); }
    CHECK(ymax - ymin > 1.5f);

    ps.set_armed(false);
    CHECK_FALSE(an.is_armed());
    CHECK(an.slot_bindings()[0].clip_index == unarmed_idle);
    CHECK(ps.movement.walk_speed == doctest::Approx(unarmed_walk));
}
