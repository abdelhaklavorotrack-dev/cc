// FBX + OBJ importer for NOVA (ufbx -> ModelData).
//
// Produces exactly what load_gltf() produces, in glTF conventions, so every engine system (static meshes,
// PBR materials, the pawn animator, retargeting, skinning) works on .fbx / .obj with no special cases:
//   * Y-up, right-handed, meters (ufbx space conversion; FBX cm / Z-up files come out the right size & way up)
//   * node hierarchy with rest TRS, skins (joint nodes + inverse bind = cluster geometry_to_bone, top-4 weights)
//   * every FBX animation stack baked to linear TRS keys per node (Mixamo clips import as named animations)
//   * PBR materials from FBX (Stingray / 3ds Max Physical / classic Phong) and OBJ .mtl, textures embedded in
//     the FBX or found next to it; roughness + metalness maps are packed into one glTF-style MR image
//   * uv with v = 0 at the top (glTF), tangents generated, triangles counter-clockwise

#include "nova/renderer/model.hpp"

#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wall"
#pragma clang diagnostic ignored "-Wextra"
#pragma clang diagnostic ignored "-Wconversion"
#pragma clang diagnostic ignored "-Wsign-conversion"
#pragma clang diagnostic ignored "-Wshadow"
#pragma clang diagnostic ignored "-Wunused-function"
#pragma clang diagnostic ignored "-Wcast-qual"
#pragma clang diagnostic ignored "-Wdouble-promotion"
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wall"
#pragma GCC diagnostic ignored "-Wextra"
#pragma GCC diagnostic ignored "-Wconversion"
#pragma GCC diagnostic ignored "-Wsign-conversion"
#pragma GCC diagnostic ignored "-Wshadow"
#pragma GCC diagnostic ignored "-Wunused-function"
#elif defined(_MSC_VER)
#pragma warning(push, 0)
#endif

#include <ufbx.h>

// Private stb_image copy with every format FBX / OBJ files reference (TGA, BMP, PSD, ...). STB_IMAGE_STATIC keeps
// its symbols local to this file, so it cannot clash with the PNG/JPEG-only copy inside the glTF loader.
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#elif defined(_MSC_VER)
#pragma warning(pop)
#pragma warning(disable : 4505) // unreferenced static stb_image functions (reported at end of file, after the pop)
#endif

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iterator>
#include <unordered_map>

namespace nova::renderer {

namespace {

// UTF-8 std::string from a path without codepage conversion (path::string() throws on Windows for non-ANSI names).
inline std::string fbx_u8(const std::filesystem::path& p) {
    const auto u = p.u8string();
    return std::string(reinterpret_cast<const char*>(u.data()), u.size());
}


using math::Mat4;
using math::Vec2;
using math::Vec3;
using math::Vec4;

[[nodiscard]] std::string lower_ext(const std::filesystem::path& p) {
    std::string e = fbx_u8(p.extension());
    for (char& c : e) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return e;
}

[[nodiscard]] Mat4 to_mat4(const ufbx_matrix& u) {
    Mat4 r = Mat4::identity();
    for (int c = 0; c < 4; ++c) {
        for (int row = 0; row < 3; ++row) {
            r.m[static_cast<usize>(c)][static_cast<usize>(row)] = static_cast<f32>(u.cols[c].v[row]);
        }
    }
    return r;
}
[[nodiscard]] Vec3 to_vec3(const ufbx_vec3& v) {
    return {static_cast<f32>(v.x), static_cast<f32>(v.y), static_cast<f32>(v.z)};
}
[[nodiscard]] math::Quat to_quat(const ufbx_quat& q) {
    return math::normalize(math::Quat{static_cast<f32>(q.x), static_cast<f32>(q.y), static_cast<f32>(q.z),
                                      static_cast<f32>(q.w)});
}
[[nodiscard]] std::string to_string(const ufbx_string& s) { return std::string(s.data, s.length); }

[[nodiscard]] f32 det3(const Mat4& m) {
    return m.m[0][0] * (m.m[1][1] * m.m[2][2] - m.m[2][1] * m.m[1][2]) -
           m.m[1][0] * (m.m[0][1] * m.m[2][2] - m.m[2][1] * m.m[0][2]) +
           m.m[2][0] * (m.m[0][1] * m.m[1][2] - m.m[1][1] * m.m[0][2]);
}

void downscale_half(std::vector<u8>& rgba, u32& w, u32& h) {
    const u32 nw = std::max(1u, w / 2), nh = std::max(1u, h / 2);
    std::vector<u8> dst(static_cast<usize>(nw) * nh * 4u);
    for (u32 y = 0; y < nh; ++y) {
        for (u32 x = 0; x < nw; ++x) {
            for (u32 c = 0; c < 4; ++c) {
                u32 sum = 0;
                for (u32 dy = 0; dy < 2; ++dy) {
                    for (u32 dx = 0; dx < 2; ++dx) {
                        const u32 sx = std::min(w - 1, x * 2 + dx), sy = std::min(h - 1, y * 2 + dy);
                        sum += rgba[(static_cast<usize>(sy) * w + sx) * 4u + c];
                    }
                }
                dst[(static_cast<usize>(y) * nw + x) * 4u + c] = static_cast<u8>((sum + 2) / 4);
            }
        }
    }
    rgba.swap(dst);
    w = nw;
    h = nh;
}

[[nodiscard]] bool decode_image(const u8* bytes, usize size, u32 max_dim, ImageData& out) {
    if (bytes == nullptr || size == 0 || size > 0x7fffffffu) return false;
    int w = 0, h = 0, comp = 0;
    stbi_uc* px = stbi_load_from_memory(bytes, static_cast<int>(size), &w, &h, &comp, 4);
    if (px == nullptr) return false;
    out.width = static_cast<u32>(w);
    out.height = static_cast<u32>(h);
    out.rgba.assign(px, px + static_cast<usize>(w) * static_cast<usize>(h) * 4u);
    stbi_image_free(px);
    while (max_dim > 0 && (out.width > max_dim || out.height > max_dim)) downscale_half(out.rgba, out.width, out.height);
    return true;
}

[[nodiscard]] std::vector<u8> read_file(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return {};
    return std::vector<u8>(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}

// Finds a texture the way artists expect: embedded, then the stored paths, then by file name next to the model,
// in textures/ or Textures/ beside it, or one folder up (common for "model/scene.fbx + textures/").
[[nodiscard]] bool load_texture(const ufbx_texture& tex, const std::filesystem::path& model_dir, u32 max_dim,
                                ImageData& out) {
    if (tex.content.size > 0 && decode_image(static_cast<const u8*>(tex.content.data), tex.content.size, max_dim, out)) {
        return true;
    }
    std::vector<std::filesystem::path> tries;
    for (const ufbx_string* s : {&tex.filename, &tex.absolute_filename, &tex.relative_filename}) {
        if (s->length == 0) continue;
        const std::string su = to_string(*s);
        std::filesystem::path p{std::u8string(reinterpret_cast<const char8_t*>(su.data()), su.size())};
        tries.push_back(p.is_absolute() ? p : model_dir / p);
        const std::filesystem::path name = p.filename();
        for (const char* sub : {"", "textures", "Textures", "texture", "Texture", "../textures", "../Textures", ".."}) {
            tries.push_back(model_dir / sub / name);
        }
    }
    for (const auto& p : tries) {
        std::error_code ec;
        if (!std::filesystem::is_regular_file(p, ec)) continue;
        const std::vector<u8> bytes = read_file(p);
        if (decode_image(bytes.data(), bytes.size(), max_dim, out)) return true;
    }
    return false;
}

struct ImageCache {
    ModelData& model;
    std::filesystem::path dir;
    u32 max_dim;
    std::unordered_map<const ufbx_texture*, i32> slot;

    i32 get(const ufbx_texture* t) {
        if (t == nullptr) return -1;
        if (auto it = slot.find(t); it != slot.end()) return it->second;
        ImageData img;
        i32 idx = -1;
        if (load_texture(*t, dir, max_dim, img)) {
            idx = static_cast<i32>(model.images.size());
            model.images.push_back(std::move(img));
        }
        slot[t] = idx;
        return idx;
    }
};

// glTF metallicRoughness image: G = roughness, B = metallic. Built from separate grey maps (R channel used).
[[nodiscard]] i32 pack_metal_rough(ModelData& model, i32 rough_img, i32 metal_img, f32 rough_val, f32 metal_val) {
    if (rough_img < 0 && metal_img < 0) return -1;
    if (rough_img >= 0 && rough_img == metal_img) return rough_img; // already a packed ORM / MR map
    const ImageData* r = rough_img >= 0 ? &model.images[static_cast<usize>(rough_img)] : nullptr;
    const ImageData* m = metal_img >= 0 ? &model.images[static_cast<usize>(metal_img)] : nullptr;
    const ImageData* base = r ? r : m;
    ImageData out;
    out.width = base->width;
    out.height = base->height;
    out.rgba.assign(static_cast<usize>(out.width) * out.height * 4u, 255);
    auto sample = [](const ImageData* img, u32 x, u32 y, u32 W, u32 H) -> u8 {
        const u32 sx = std::min(img->width - 1, static_cast<u32>(static_cast<u64>(x) * img->width / W));
        const u32 sy = std::min(img->height - 1, static_cast<u32>(static_cast<u64>(y) * img->height / H));
        return img->rgba[(static_cast<usize>(sy) * img->width + sx) * 4u];
    };
    const u8 rv = static_cast<u8>(std::clamp(rough_val, 0.0f, 1.0f) * 255.0f + 0.5f);
    const u8 mv = static_cast<u8>(std::clamp(metal_val, 0.0f, 1.0f) * 255.0f + 0.5f);
    for (u32 y = 0; y < out.height; ++y) {
        for (u32 x = 0; x < out.width; ++x) {
            u8* p = &out.rgba[(static_cast<usize>(y) * out.width + x) * 4u];
            p[0] = 255;
            p[1] = r ? sample(r, x, y, out.width, out.height) : rv;
            p[2] = m ? sample(m, x, y, out.width, out.height) : mv;
            p[3] = 255;
        }
    }
    model.images.push_back(std::move(out));
    return static_cast<i32>(model.images.size()) - 1;
}

[[nodiscard]] MaterialData convert_material(const ufbx_material* mat, ImageCache& images, ModelData& model) {
    MaterialData md;
    if (mat == nullptr) {
        md.metallic_factor = 0.0f;
        md.roughness_factor = 0.6f;
        return md;
    }
    md.name = to_string(mat->name);
    const auto& pbr = mat->pbr;

    // Base colour
    Vec4 bc{0.8f, 0.8f, 0.8f, 1.0f};
    if (pbr.base_color.has_value) {
        bc = {static_cast<f32>(pbr.base_color.value_vec4.x), static_cast<f32>(pbr.base_color.value_vec4.y),
              static_cast<f32>(pbr.base_color.value_vec4.z), static_cast<f32>(pbr.base_color.value_vec4.w)};
        if (bc.w <= 0.0f) bc.w = 1.0f;
    }
    const f32 base_factor = pbr.base_factor.has_value ? static_cast<f32>(pbr.base_factor.value_real) : 1.0f;
    md.base_color_image = images.get(pbr.base_color.texture_enabled ? pbr.base_color.texture : nullptr);
    if (md.base_color_image < 0 && mat->fbx.diffuse_color.texture) md.base_color_image = images.get(mat->fbx.diffuse_color.texture);
    // A texture replaces the colour (classic FBX exporters often store black/grey next to a diffuse map).
    if (md.base_color_image >= 0) bc = {1.0f, 1.0f, 1.0f, bc.w};
    const f32 bf = base_factor > 0.0f ? base_factor : 1.0f;
    md.base_color_factor = {bc.x * bf, bc.y * bf, bc.z * bf, bc.w};

    // Opacity
    if (pbr.opacity.has_value && pbr.opacity.value_real < 0.999) {
        md.base_color_factor.w *= static_cast<f32>(pbr.opacity.value_real);
        md.alpha_mode = AlphaMode::Blend;
    }
    if (pbr.opacity.texture && pbr.opacity.texture_enabled) md.alpha_mode = AlphaMode::Mask;

    // Roughness / metalness (+ glossiness workflows: ufbx already converts to roughness when it can)
    f32 rough = pbr.roughness.has_value ? static_cast<f32>(pbr.roughness.value_real) : 0.6f;
    f32 metal = pbr.metalness.has_value ? static_cast<f32>(pbr.metalness.value_real) : 0.0f;
    // OBJ without the PBR extension (no "Pr"): derive roughness from the Phong exponent the way Blender, Maya
    // and most DCCs write it (Ns = (1 - roughness)^2 * 1000).
    if (mat->shader_type == UFBX_SHADER_WAVEFRONT_MTL && ufbx_find_prop(&mat->props, "Pr") == nullptr &&
        mat->fbx.specular_exponent.has_value) {
        const f64 ns = std::clamp(static_cast<f64>(mat->fbx.specular_exponent.value_real) / 1000.0, 0.0, 1.0);
        rough = static_cast<f32>(1.0 - std::sqrt(ns));
    }
    const i32 rough_img = images.get(pbr.roughness.texture_enabled ? pbr.roughness.texture : nullptr);
    const i32 metal_img = images.get(pbr.metalness.texture_enabled ? pbr.metalness.texture : nullptr);
    md.metallic_roughness_image = pack_metal_rough(model, rough_img, metal_img, rough, metal);
    md.roughness_factor = rough_img >= 0 ? 1.0f : std::clamp(rough, 0.02f, 1.0f);
    md.metallic_factor = metal_img >= 0 ? 1.0f : std::clamp(metal, 0.0f, 1.0f);

    md.normal_image = images.get(pbr.normal_map.texture_enabled ? pbr.normal_map.texture : nullptr);
    if (md.normal_image < 0 && mat->fbx.normal_map.texture) md.normal_image = images.get(mat->fbx.normal_map.texture);
    if (md.normal_image < 0 && mat->fbx.bump.texture) md.normal_image = images.get(mat->fbx.bump.texture);
    md.occlusion_image = images.get(pbr.ambient_occlusion.texture_enabled ? pbr.ambient_occlusion.texture : nullptr);

    // Emission
    md.emissive_image = images.get(pbr.emission_color.texture_enabled ? pbr.emission_color.texture : nullptr);
    if (pbr.emission_color.has_value) {
        const f32 ef = pbr.emission_factor.has_value ? static_cast<f32>(pbr.emission_factor.value_real) : 1.0f;
        md.emissive_factor = to_vec3(pbr.emission_color.value_vec3) * ef;
    }
    if (md.emissive_image >= 0 && md.emissive_factor.x + md.emissive_factor.y + md.emissive_factor.z <= 0.0f) {
        md.emissive_factor = {1.0f, 1.0f, 1.0f};
    }
    md.double_sided = mat->features.double_sided.enabled;
    return md;
}

struct Corner {
    // memcmp-deduplicated by ufbx_generate_indices: no padding, every byte written.
    f32 px, py, pz;
    f32 nx, ny, nz;
    f32 u, v;
    f32 cr, cg, cb;
    u32 j[4];
    f32 w[4];
};

} // namespace

bool is_supported_model_file(const std::filesystem::path& path) {
    const std::string e = lower_ext(path);
    return e == ".glb" || e == ".gltf" || e == ".fbx" || e == ".obj";
}

namespace {
// Size (largest axis of the world-space AABB, meters after conversion) of every mesh vertex and every node origin.
f64 scene_extent_meters(const ufbx_scene* scene) {
    f64 mn[3] = {1e30, 1e30, 1e30}, mx[3] = {-1e30, -1e30, -1e30};
    bool any = false;
    auto add = [&](const ufbx_vec3& v) {
        const f64 c[3] = {v.x, v.y, v.z};
        for (int k = 0; k < 3; ++k) {
            mn[k] = std::min(mn[k], c[k]);
            mx[k] = std::max(mx[k], c[k]);
        }
        any = true;
    };
    for (size_t i = 0; i < scene->nodes.count; ++i) {
        const ufbx_node* n = scene->nodes.data[i];
        if (n->is_root) continue;
        add(n->node_to_world.cols[3]); // node origin = translation column
        if (n->mesh != nullptr) {
            const ufbx_mesh* m = n->mesh;
            const size_t step = std::max<size_t>(1, m->vertices.count / 4096);
            for (size_t v = 0; v < m->vertices.count; v += step) {
                add(ufbx_transform_position(&n->geometry_to_world, m->vertices.data[v]));
            }
        }
    }
    if (!any) return 0.0;
    return std::max({mx[0] - mn[0], mx[1] - mn[1], mx[2] - mn[2]});
}
} // namespace

std::optional<ModelData> load_fbx_or_obj(const std::filesystem::path& path, std::string* error, u32 max_texture_dim) {
    auto fail = [&](const std::string& msg) -> std::optional<ModelData> {
        if (error) *error = msg;
        return std::nullopt;
    };

    ufbx_load_opts opts{};
    opts.target_axes = ufbx_axes_right_handed_y_up;
    opts.target_unit_meters = 1.0f;
    opts.space_conversion = UFBX_SPACE_CONVERSION_ADJUST_TRANSFORMS;
    opts.generate_missing_normals = true;
    opts.load_external_files = true;           // OBJ .mtl
    opts.ignore_missing_external_files = true;
    opts.obj_search_mtl_by_filename = true;
    opts.inherit_mode_handling = UFBX_INHERIT_MODE_HANDLING_COMPENSATE;
    opts.evaluate_skinning = false;

    ufbx_error uerr{};
    const std::string path_utf8 = fbx_u8(path);
    ufbx_scene* scene = ufbx_load_file_len(path_utf8.c_str(), path_utf8.size(), &opts, &uerr);
    if (scene == nullptr) {
        char buf[512];
        ufbx_format_error(buf, sizeof(buf), &uerr);
        return fail(std::string("FBX/OBJ: ") + buf);
    }

    // Mislabeled units: some exporters write data that is already in meters but tag the file as centimeters
    // (UnitScaleFactor = 1). Honouring the tag shrinks a 1.8 m character to 1.8 cm. When the converted scene is
    // smaller than 3 cm although its raw extent reads like a human-scale object in meters, reload without the
    // unit conversion. The test uses mesh vertices AND bone positions, so a character file and its animation-only
    // files (same exporter, no mesh) take the same decision and stay in the same units.
    if (scene->settings.unit_meters > 0.0 && scene->settings.unit_meters < 0.999) {
        const f64 extent = scene_extent_meters(scene);
        const f64 raw_extent = extent / scene->settings.unit_meters;
        if (extent > 0.0 && extent < 0.03 && raw_extent >= 0.5 && raw_extent <= 30.0) {
            opts.target_unit_meters = static_cast<ufbx_real>(scene->settings.unit_meters);
            ufbx_scene* again = ufbx_load_file_len(path_utf8.c_str(), path_utf8.size(), &opts, &uerr);
            if (again != nullptr) {
                ufbx_free_scene(scene);
                scene = again;
            }
        }
    }

    struct Guard {
        ufbx_scene* s;
        ~Guard() { ufbx_free_scene(s); }
    } guard{scene};

    ModelData model;
    ImageCache images{model, path.parent_path(), max_texture_dim, {}};

    // ---- Nodes (scene->nodes[i].typed_id == i). The synthetic root is kept so the space conversion survives.
    model.nodes.resize(scene->nodes.count);
    for (usize i = 0; i < scene->nodes.count; ++i) {
        const ufbx_node* n = scene->nodes.data[i];
        NodeData& nd = model.nodes[i];
        nd.name = n->is_root ? std::string("RootNode") : to_string(n->name);
        nd.parent = n->parent ? static_cast<i32>(n->parent->typed_id) : -1;
        nd.translation = to_vec3(n->local_transform.translation);
        nd.rotation = to_quat(n->local_transform.rotation);
        nd.scale = to_vec3(n->local_transform.scale);
    }

    // ---- Materials (one engine material per ufbx material; -1 slot for "none")
    std::unordered_map<const ufbx_material*, i32> mat_slot;
    auto material_index = [&](const ufbx_material* m) -> i32 {
        if (m == nullptr) return -1;
        if (auto it = mat_slot.find(m); it != mat_slot.end()) return it->second;
        const i32 idx = static_cast<i32>(model.materials.size());
        model.materials.push_back(convert_material(m, images, model));
        mat_slot[m] = idx;
        return idx;
    };

    // ---- Meshes
    std::vector<u32> tri_scratch;
    Vec3 bmin{1e30f, 1e30f, 1e30f}, bmax{-1e30f, -1e30f, -1e30f};
    for (usize ni = 0; ni < scene->nodes.count; ++ni) {
        const ufbx_node* node = scene->nodes.data[ni];
        const ufbx_mesh* mesh = node->mesh;
        if (mesh == nullptr || mesh->num_faces == 0) continue;

        // Skin (first deformer): joint list + inverse binds, shared by all parts of this mesh
        const ufbx_skin_deformer* skin = mesh->skin_deformers.count > 0 ? mesh->skin_deformers.data[0] : nullptr;
        i32 skin_index = -1;
        if (skin != nullptr && skin->clusters.count > 0) {
            SkinData sd;
            sd.name = to_string(node->name) + "_skin";
            for (usize c = 0; c < skin->clusters.count; ++c) {
                const ufbx_skin_cluster* cl = skin->clusters.data[c];
                sd.joints.push_back(cl->bone_node ? static_cast<i32>(cl->bone_node->typed_id) : 0);
                sd.inverse_bind.push_back(to_mat4(cl->geometry_to_bone));
            }
            skin_index = static_cast<i32>(model.skins.size());
            model.skins.push_back(std::move(sd));
        }

        // Rigid meshes are drawn with their node's world matrix: fold the FBX geometric (pivot) offset into the
        // vertices, and flip winding for mirrored nodes.
        const Mat4 node_world = to_mat4(node->node_to_world);
        const Mat4 geo_world = to_mat4(node->geometry_to_world);
        const Mat4 geo_local = math::inverse_affine(node_world) * geo_world;
        const bool flip = skin_index < 0 && det3(geo_world) < 0.0f;

        tri_scratch.resize(mesh->max_face_triangles * 3);
        const usize n_parts = std::max<usize>(1, mesh->material_parts.count);
        for (usize part = 0; part < n_parts; ++part) {
            std::vector<Corner> corners;
            auto emit_face = [&](const ufbx_face& face) {
                const u32 n_tris = ufbx_triangulate_face(tri_scratch.data(), tri_scratch.size(), mesh, face);
                for (u32 t = 0; t < n_tris; ++t) {
                    for (int k = 0; k < 3; ++k) {
                        const u32 ix = tri_scratch[t * 3 + static_cast<u32>(flip ? 2 - k : k)];
                        Corner c{};
                        Vec3 p = to_vec3(ufbx_get_vertex_vec3(&mesh->vertex_position, ix));
                        Vec3 n = mesh->vertex_normal.exists ? to_vec3(ufbx_get_vertex_vec3(&mesh->vertex_normal, ix))
                                                            : Vec3{0.0f, 1.0f, 0.0f};
                        if (skin_index < 0) {
                            p = math::transform_point(geo_local, p);
                            n = math::transform_normal(geo_local, n);
                        }
                        n = math::normalize(n);
                        c.px = p.x; c.py = p.y; c.pz = p.z;
                        c.nx = n.x; c.ny = n.y; c.nz = n.z;
                        if (mesh->vertex_uv.exists) {
                            const ufbx_vec2 uv = ufbx_get_vertex_vec2(&mesh->vertex_uv, ix);
                            c.u = static_cast<f32>(uv.x);
                            c.v = 1.0f - static_cast<f32>(uv.y); // FBX/OBJ v=0 bottom -> glTF v=0 top
                        }
                        c.cr = c.cg = c.cb = 1.0f;
                        if (mesh->vertex_color.exists) {
                            const ufbx_vec4 col = ufbx_get_vertex_vec4(&mesh->vertex_color, ix);
                            c.cr = static_cast<f32>(col.x); c.cg = static_cast<f32>(col.y); c.cb = static_cast<f32>(col.z);
                        }
                        if (skin_index >= 0) {
                            const u32 vtx = mesh->vertex_indices.data[ix];
                            f32 total = 0.0f;
                            if (vtx < skin->vertices.count) {
                                const ufbx_skin_vertex& sv = skin->vertices.data[vtx];
                                const u32 n_w = std::min<u32>(4u, sv.num_weights); // sorted by decreasing weight
                                for (u32 w = 0; w < n_w; ++w) {
                                    const ufbx_skin_weight& sw = skin->weights.data[sv.weight_begin + w];
                                    c.j[w] = sw.cluster_index;
                                    c.w[w] = static_cast<f32>(sw.weight);
                                    total += c.w[w];
                                }
                            }
                            if (total > 1e-6f) {
                                for (f32& w : c.w) w /= total;
                            } else {
                                c.w[0] = 1.0f; // unweighted vertex: follow the first joint instead of collapsing
                            }
                        }
                        corners.push_back(c);
                    }
                }
            };
            if (mesh->material_parts.count == 0) {
                for (usize f = 0; f < mesh->num_faces; ++f) emit_face(mesh->faces.data[f]);
            } else {
                const ufbx_mesh_part& mp = mesh->material_parts.data[part];
                for (usize fi = 0; fi < mp.face_indices.count; ++fi) emit_face(mesh->faces.data[mp.face_indices.data[fi]]);
            }
            if (corners.empty()) continue;

            // Deduplicate identical corners -> indexed mesh
            std::vector<u32> indices(corners.size());
            ufbx_vertex_stream stream{corners.data(), corners.size(), sizeof(Corner)};
            ufbx_error ierr{};
            const usize n_verts = ufbx_generate_indices(&stream, 1, indices.data(), indices.size(), nullptr, &ierr);
            if (ierr.type != UFBX_ERROR_NONE) return fail("FBX/OBJ: could not index mesh " + to_string(node->name));

            ModelPrimitive prim;
            prim.node = static_cast<i32>(ni);
            prim.transform = node_world;
            prim.skin = skin_index;
            prim.mesh.vertices.resize(n_verts);
            prim.mesh.indices = std::move(indices);
            if (skin_index >= 0) {
                prim.joints.resize(n_verts);
                prim.weights.resize(n_verts);
            }
            for (usize v = 0; v < n_verts; ++v) {
                const Corner& c = corners[v];
                Vertex& vx = prim.mesh.vertices[v];
                vx.position = {c.px, c.py, c.pz};
                vx.normal = {c.nx, c.ny, c.nz};
                vx.uv = {c.u, c.v};
                vx.color = {c.cr, c.cg, c.cb, 0.0f};
                if (skin_index >= 0) {
                    prim.joints[v] = {static_cast<u16>(c.j[0]), static_cast<u16>(c.j[1]), static_cast<u16>(c.j[2]),
                                      static_cast<u16>(c.j[3])};
                    prim.weights[v] = {c.w[0], c.w[1], c.w[2], c.w[3]};
                }
                const Vec3 wp = skin_index >= 0 ? math::transform_point(geo_world, vx.position)
                                                : math::transform_point(node_world, vx.position);
                bmin = {std::min(bmin.x, wp.x), std::min(bmin.y, wp.y), std::min(bmin.z, wp.z)};
                bmax = {std::max(bmax.x, wp.x), std::max(bmax.y, wp.y), std::max(bmax.z, wp.z)};
            }
            if (mesh->vertex_uv.exists) compute_tangents(prim.mesh);

            const ufbx_material* m = nullptr;
            if (part < node->materials.count) m = node->materials.data[part];
            else if (part < mesh->materials.count) m = mesh->materials.data[part];
            prim.material = material_index(m);
            model.primitives.push_back(std::move(prim));
        }
    }
    if (!model.primitives.empty()) {
        model.bounds_min = bmin;
        model.bounds_max = bmax;
    }

    // ---- Animations: every stack baked to linear TRS keys (exact for any FBX curve type / rotation order)
    for (usize si = 0; si < scene->anim_stacks.count; ++si) {
        const ufbx_anim_stack* stack = scene->anim_stacks.data[si];
        ufbx_bake_opts bopts{};
        bopts.trim_start_time = true;
        bopts.resample_rate = 60.0;
        ufbx_error berr{};
        ufbx_baked_anim* baked = ufbx_bake_anim(scene, stack->anim, &bopts, &berr);
        if (baked == nullptr) continue;
        AnimationData anim;
        anim.name = to_string(stack->name);
        {
            // Exporter placeholder take names ("mixamo.com", "Take 001", ...) say nothing: name the clip after the file.
            std::string low = anim.name;
            for (char& ch : low) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            const bool generic = low.empty() || low == "mixamo.com" || low.rfind("take ", 0) == 0 || low == "take" ||
                                 low == "default take" || low == "unreal take" || low == "animation" ||
                                 low == "anim" || low == "scene";
            if (generic) {
                anim.name = fbx_u8(path.stem());
                if (scene->anim_stacks.count > 1) anim.name += "_" + std::to_string(si);
            }
        }
        const f64 t0 = baked->playback_time_begin;
        f32 dur = 0.0f;
        for (usize bn = 0; bn < baked->nodes.count; ++bn) {
            const ufbx_baked_node& b = baked->nodes.data[bn];
            if (b.typed_id >= model.nodes.size()) continue;
            const i32 node = static_cast<i32>(b.typed_id);
            auto add_vec3 = [&](const ufbx_baked_vec3_list& keys, AnimPath path_kind) {
                if (keys.count == 0) return;
                AnimChannel ch;
                ch.node = node;
                ch.path = path_kind;
                ch.interpolation = AnimInterpolation::Linear;
                for (usize k = 0; k < keys.count; ++k) {
                    const f32 t = static_cast<f32>(keys.data[k].time - t0);
                    ch.times.push_back(std::max(0.0f, t));
                    const Vec3 v = to_vec3(keys.data[k].value);
                    ch.values.push_back({v.x, v.y, v.z, 0.0f});
                    dur = std::max(dur, t);
                }
                anim.channels.push_back(std::move(ch));
            };
            add_vec3(b.translation_keys, AnimPath::Translation);
            add_vec3(b.scale_keys, AnimPath::Scale);
            if (b.rotation_keys.count > 0) {
                AnimChannel ch;
                ch.node = node;
                ch.path = AnimPath::Rotation;
                ch.interpolation = AnimInterpolation::Linear;
                math::Quat prev{};
                for (usize k = 0; k < b.rotation_keys.count; ++k) {
                    const f32 t = static_cast<f32>(b.rotation_keys.data[k].time - t0);
                    ch.times.push_back(std::max(0.0f, t));
                    math::Quat q = to_quat(b.rotation_keys.data[k].value);
                    // keep neighbouring keys in the same hemisphere so linear blending never takes the long way
                    if (k > 0 && prev.x * q.x + prev.y * q.y + prev.z * q.z + prev.w * q.w < 0.0f) q = {-q.x, -q.y, -q.z, -q.w};
                    prev = q;
                    ch.values.push_back({q.x, q.y, q.z, q.w});
                    dur = std::max(dur, t);
                }
                anim.channels.push_back(std::move(ch));
            }
        }
        anim.duration = std::max(dur, static_cast<f32>(baked->playback_duration));
        ufbx_free_baked_anim(baked);
        if (!anim.channels.empty()) model.animations.push_back(std::move(anim));
    }
    // Animation-only files (e.g. Mixamo "Without Skin") are valid: skeleton + clips, no meshes.
    if (model.primitives.empty() && model.animations.empty()) {
        return fail("FBX/OBJ: no meshes or animations in " + fbx_u8(path.filename()));
    }
    return model;
}

std::optional<ModelData> load_model(const std::filesystem::path& path, std::string* error, u32 max_texture_dim,
                                    const LoadProgressFn& on_progress) {
    const std::string e = lower_ext(path);
    if (e == ".fbx" || e == ".obj") {
        if (on_progress) on_progress(0.05f, "Parsing FBX / OBJ...");
        auto m = load_fbx_or_obj(path, error, max_texture_dim);
        if (on_progress) on_progress(1.0f, m ? "Ready" : "Failed");
        return m;
    }
    return load_gltf(path, error, max_texture_dim, on_progress);
}

} // namespace nova::renderer
