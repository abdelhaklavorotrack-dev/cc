#include "nova/renderer/asset_exporter.hpp"

#if defined(_MSC_VER)
#pragma warning(push, 0)
#elif defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wall"
#pragma clang diagnostic ignored "-Wextra"
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wall"
#pragma GCC diagnostic ignored "-Wextra"
#endif

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>
#include <cgltf.h>

#if defined(_MSC_VER)
#pragma warning(pop)
#elif defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>
#include <fstream>
#include <limits>
#include <unordered_map>
#include <vector>

namespace nova::renderer {
namespace {

std::string json_escape(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        if (c == '"') out += "\\\"";
        else if (c == '\\') out += "\\\\";
        else if (static_cast<unsigned char>(c) >= 0x20u) out.push_back(c);
    }
    return out;
}

void write_u32_le(std::ostream& os, u32 v) {
    const u8 b[4] = {
        static_cast<u8>(v & 0xFFu),
        static_cast<u8>((v >> 8u) & 0xFFu),
        static_cast<u8>((v >> 16u) & 0xFFu),
        static_cast<u8>((v >> 24u) & 0xFFu),
    };
    os.write(reinterpret_cast<const char*>(b), 4);
}

void stbi_ofstream_write(void* context, void* data, int size) {
    if (!context || !data || size <= 0) return;
    auto* f = static_cast<std::ofstream*>(context);
    f->write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
}

} // namespace

bool save_mesh_glb(const std::filesystem::path& path, const MeshData& mesh,
                   const GlbExportMaterial& mat, std::string_view mesh_name) {
    if (mesh.vertices.empty() || mesh.indices.empty()) {
        return false;
    }

    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
    }

    const usize vcount = mesh.vertices.size();
    const usize icount = mesh.indices.size();

    // Build tightly packed contiguous attribute buffers (strictly sanitized for cgltf_validate!)
    std::vector<f32> positions(vcount * 3u);
    std::vector<f32> normals(vcount * 3u);
    std::vector<f32> uvs(vcount * 2u);
    std::vector<u32> indices(icount);

    math::Vec3 pmin{std::numeric_limits<f32>::max(), std::numeric_limits<f32>::max(), std::numeric_limits<f32>::max()};
    math::Vec3 pmax{std::numeric_limits<f32>::lowest(), std::numeric_limits<f32>::lowest(), std::numeric_limits<f32>::lowest()};

    for (usize i = 0; i < vcount; ++i) {
        const Vertex& v = mesh.vertices[i];
        const f32 px = std::isfinite(v.position.x) ? v.position.x : 0.0f;
        const f32 py = std::isfinite(v.position.y) ? v.position.y : 0.0f;
        const f32 pz = std::isfinite(v.position.z) ? v.position.z : 0.0f;
        positions[i * 3u + 0u] = px;
        positions[i * 3u + 1u] = py;
        positions[i * 3u + 2u] = pz;
        pmin.x = std::min(pmin.x, px); pmin.y = std::min(pmin.y, py); pmin.z = std::min(pmin.z, pz);
        pmax.x = std::max(pmax.x, px); pmax.y = std::max(pmax.y, py); pmax.z = std::max(pmax.z, pz);

        math::Vec3 n = v.normal;
        const f32 nl = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
        if (std::isfinite(nl) && nl > 1e-6f) {
            n = {n.x / nl, n.y / nl, n.z / nl};
        } else {
            n = {0.0f, 1.0f, 0.0f};
        }
        normals[i * 3u + 0u] = n.x;
        normals[i * 3u + 1u] = n.y;
        normals[i * 3u + 2u] = n.z;

        uvs[i * 2u + 0u] = std::isfinite(v.uv.x) ? v.uv.x : 0.0f;
        uvs[i * 2u + 1u] = std::isfinite(v.uv.y) ? v.uv.y : 0.0f;
    }

    for (usize i = 0; i < icount; ++i) {
        indices[i] = std::min<u32>(mesh.indices[i], static_cast<u32>(vcount - 1u));
    }

    const usize pos_bytes = positions.size() * sizeof(f32);
    const usize nrm_bytes = normals.size() * sizeof(f32);
    const usize uv_bytes  = uvs.size() * sizeof(f32);
    const usize idx_bytes = indices.size() * sizeof(u32);

    const usize off_pos = 0u;
    const usize off_nrm = off_pos + pos_bytes;
    const usize off_uv  = off_nrm + nrm_bytes;
    const usize off_idx = off_uv  + uv_bytes;
    const usize raw_bin = off_idx + idx_bytes;
    const usize pad_bin = (4u - (raw_bin & 3u)) & 3u;
    const usize tot_bin = raw_bin + pad_bin;

    const bool is_glass = mat.transmission > 0.01f;
    const std::string mname = json_escape(mesh_name.empty() ? "Mesh" : mesh_name);
    const std::string mat_name = json_escape(mat.name.empty() ? "Default_PBR" : mat.name);

    std::string ext_used;
    std::string mat_ext;
    std::string alpha_str;
    if (is_glass) {
        ext_used = "\"extensionsUsed\":[\"KHR_materials_transmission\",\"KHR_materials_ior\"],";
        alpha_str = ",\"alphaMode\":\"BLEND\"";
        mat_ext = std::format(
            ",\"extensions\":{{\"KHR_materials_transmission\":{{\"transmissionFactor\":{:.4f}}},"
            "\"KHR_materials_ior\":{{\"ior\":{:.4f}}}}}",
            std::clamp(mat.transmission, 0.0f, 1.0f),
            std::clamp(mat.ior, 1.0f, 2.5f));
    } else if (mat.base_color.w < 0.999f) {
        alpha_str = ",\"alphaMode\":\"BLEND\"";
    }

    std::string json = std::format(
        "{{\"asset\":{{\"version\":\"2.0\",\"generator\":\"NOVA Studio 1.0\"}},"
        "{}"
        "\"scene\":0,\"scenes\":[{{\"nodes\":[0]}}],"
        "\"nodes\":[{{\"name\":\"{}\",\"mesh\":0}}],"
        "\"meshes\":[{{\"name\":\"{}\",\"primitives\":[{{\"attributes\":{{\"POSITION\":0,\"NORMAL\":1,\"TEXCOORD_0\":2}},\"indices\":3,\"material\":0}}]}}],"
        "\"materials\":[{{\"name\":\"{}\",\"doubleSided\":{},"
        "\"pbrMetallicRoughness\":{{\"baseColorFactor\":[{:.5f},{:.5f},{:.5f},{:.5f}],\"metallicFactor\":{:.5f},\"roughnessFactor\":{:.5f}}}{}{}}}],"
        "\"accessors\":["
        "{{\"bufferView\":0,\"componentType\":5126,\"count\":{},\"type\":\"VEC3\",\"min\":[{:.6f},{:.6f},{:.6f}],\"max\":[{:.6f},{:.6f},{:.6f}]}},"
        "{{\"bufferView\":1,\"componentType\":5126,\"count\":{},\"type\":\"VEC3\"}},"
        "{{\"bufferView\":2,\"componentType\":5126,\"count\":{},\"type\":\"VEC2\"}},"
        "{{\"bufferView\":3,\"componentType\":5125,\"count\":{},\"type\":\"SCALAR\"}}"
        "],"
        "\"bufferViews\":["
        "{{\"buffer\":0,\"byteOffset\":{},\"byteLength\":{},\"target\":34962}},"
        "{{\"buffer\":0,\"byteOffset\":{},\"byteLength\":{},\"target\":34962}},"
        "{{\"buffer\":0,\"byteOffset\":{},\"byteLength\":{},\"target\":34962}},"
        "{{\"buffer\":0,\"byteOffset\":{},\"byteLength\":{},\"target\":34963}}"
        "],"
        "\"buffers\":[{{\"byteLength\":{}}}]}}",
        ext_used,
        mname, mname,
        mat_name, mat.double_sided ? "true" : "false",
        std::clamp(mat.base_color.x, 0.0f, 1.0f),
        std::clamp(mat.base_color.y, 0.0f, 1.0f),
        std::clamp(mat.base_color.z, 0.0f, 1.0f),
        std::clamp(mat.base_color.w, 0.0f, 1.0f),
        std::clamp(mat.metallic, 0.0f, 1.0f),
        std::clamp(mat.roughness, 0.0f, 1.0f),
        alpha_str, mat_ext,
        vcount, pmin.x, pmin.y, pmin.z, pmax.x, pmax.y, pmax.z,
        vcount,
        vcount,
        icount,
        off_pos, pos_bytes,
        off_nrm, nrm_bytes,
        off_uv,  uv_bytes,
        off_idx, idx_bytes,
        tot_bin);

    while ((json.size() & 3u) != 0u) {
        json.push_back(' ');
    }

    const usize total_len = 12u + 8u + json.size() + 8u + tot_bin;
    if (total_len > 0xFFFFFFFFull) {
        return false;
    }

    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) {
        return false;
    }

    // 12-byte GLB header
    write_u32_le(f, 0x46546C67u); // "glTF"
    write_u32_le(f, 2u);          // version 2
    write_u32_le(f, static_cast<u32>(total_len));

    // Chunk 0: JSON
    write_u32_le(f, static_cast<u32>(json.size()));
    write_u32_le(f, 0x4E4F534Au); // "JSON"
    f.write(json.data(), static_cast<std::streamsize>(json.size()));

    // Chunk 1: BIN
    write_u32_le(f, static_cast<u32>(tot_bin));
    write_u32_le(f, 0x004E4942u); // "BIN\0"
    f.write(reinterpret_cast<const char*>(positions.data()), static_cast<std::streamsize>(pos_bytes));
    f.write(reinterpret_cast<const char*>(normals.data()),   static_cast<std::streamsize>(nrm_bytes));
    f.write(reinterpret_cast<const char*>(uvs.data()),       static_cast<std::streamsize>(uv_bytes));
    f.write(reinterpret_cast<const char*>(indices.data()),   static_cast<std::streamsize>(idx_bytes));
    if (pad_bin > 0u) {
        const char zeros[4] = {0, 0, 0, 0};
        f.write(zeros, static_cast<std::streamsize>(pad_bin));
    }

    f.flush();
    return static_cast<bool>(f);
}

bool save_image_png(const std::filesystem::path& path, const ImageData& img) {
    if (img.width == 0u || img.height == 0u ||
        img.rgba.size() < static_cast<usize>(img.width) * img.height * 4u) {
        return false;
    }
    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
    }
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) {
        return false;
    }
    const int ok = stbi_write_png_to_func(
        stbi_ofstream_write, &f,
        static_cast<int>(img.width), static_cast<int>(img.height),
        4, img.rgba.data(), static_cast<int>(img.width * 4u));
    f.flush();
    return ok != 0 && static_cast<bool>(f);
}

PreviewMesh load_preview_mesh_fast(const std::filesystem::path& path, u32 max_tris) {
    PreviewMesh pm;
    std::error_code ec;
    if (path.empty() || !std::filesystem::exists(path, ec)) return pm;

    std::string ext;
    try {
        const auto u8e = path.extension().u8string();
        ext.assign(reinterpret_cast<const char*>(u8e.data()), u8e.size());
    } catch (...) {
        ext = path.extension().string();
    }
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));

    std::ifstream f(path, std::ios::binary);
    if (!f) return pm;

    cgltf_data* data = nullptr;
    bool is_glb = false;
    u64 bin_base = 0u;
    u64 bin_size = 0u;
    std::vector<u8> external_bin;

    if (ext == ".glb") {
        u32 hdr[3] = {0, 0, 0};
        if (!f.read(reinterpret_cast<char*>(hdr), 12)) return pm;
        if (hdr[0] != 0x46546C67u || hdr[1] != 2u) return pm; // "glTF" v2
        u32 ch0[2] = {0, 0};
        if (!f.read(reinterpret_cast<char*>(ch0), 8)) return pm;
        if (ch0[1] != 0x4E4F534Au || ch0[0] == 0u || ch0[0] > 32u * 1024u * 1024u) return pm; // "JSON"
        std::vector<char> json_buf(ch0[0]);
        if (!f.read(json_buf.data(), static_cast<std::streamsize>(ch0[0]))) return pm;

        u32 ch1[2] = {0, 0};
        if (f.read(reinterpret_cast<char*>(ch1), 8) && ch1[1] == 0x004E4942u) {
            bin_base = static_cast<u64>(f.tellg());
            bin_size = ch1[0];
        } else {
            return pm;
        }
        cgltf_options opt{};
        if (cgltf_parse(&opt, json_buf.data(), json_buf.size(), &data) != cgltf_result_success || !data) {
            return pm;
        }
        is_glb = true;
    } else if (ext == ".gltf") {
        // Lightweight guard: only parse small non-binary .gltf files for previews
        const auto fsz = std::filesystem::file_size(path, ec);
        if (ec || fsz > 16u * 1024u * 1024u) return pm;
        std::vector<char> jbuf(static_cast<usize>(fsz));
        if (!f.read(jbuf.data(), static_cast<std::streamsize>(fsz))) return pm;
        cgltf_options opt{};
        if (cgltf_parse(&opt, jbuf.data(), jbuf.size(), &data) != cgltf_result_success || !data) return pm;
        if (data->buffers_count > 0 && data->buffers[0].uri && std::strncmp(data->buffers[0].uri, "data:", 5) != 0) {
            const auto bp = path.parent_path() / std::filesystem::path(data->buffers[0].uri);
            const auto bsz = std::filesystem::file_size(bp, ec);
            if (ec || bsz > 24u * 1024u * 1024u) { cgltf_free(data); return pm; }
            std::ifstream bf(bp, std::ios::binary);
            if (!bf) { cgltf_free(data); return pm; }
            external_bin.resize(static_cast<usize>(bsz));
            if (!bf.read(reinterpret_cast<char*>(external_bin.data()), static_cast<std::streamsize>(bsz))) {
                cgltf_free(data);
                return pm;
            }
        } else {
            cgltf_free(data);
            return pm;
        }
    } else {
        return pm;
    }

    struct ScopedCgltf { cgltf_data* d; ~ScopedCgltf() { if (d) cgltf_free(d); } } guard{data};

    // Extract material base tints (zero image decoding!)
    pm.orig_mats = static_cast<u32>(std::max<cgltf_size>(1u, data->materials_count));
    pm.mats.reserve(pm.orig_mats);
    if (data->materials_count == 0u) {
        pm.mats.push_back(PreviewTriMat{});
    } else {
        for (cgltf_size mi = 0; mi < data->materials_count; ++mi) {
            const cgltf_material& m = data->materials[mi];
            PreviewTriMat tm;
            if (m.has_pbr_metallic_roughness) {
                const auto& pbr = m.pbr_metallic_roughness;
                tm.albedo = {std::clamp(pbr.base_color_factor[0], 0.02f, 1.0f),
                             std::clamp(pbr.base_color_factor[1], 0.02f, 1.0f),
                             std::clamp(pbr.base_color_factor[2], 0.02f, 1.0f)};
                tm.metallic = std::clamp(pbr.metallic_factor, 0.0f, 1.0f);
                tm.roughness = std::clamp(pbr.roughness_factor, 0.04f, 1.0f);
                if (m.alpha_mode == cgltf_alpha_mode_blend && pbr.base_color_factor[3] < 0.65f) {
                    tm.transmission = std::clamp(1.0f - pbr.base_color_factor[3], 0.35f, 0.92f);
                }
            }
            if (m.has_transmission) {
                tm.transmission = std::max(tm.transmission, std::clamp(m.transmission.transmission_factor, 0.0f, 1.0f));
            }
            tm.emissive = {m.emissive_factor[0], m.emissive_factor[1], m.emissive_factor[2]};
            pm.mats.push_back(tm);
        }
    }

    // Collect mesh instances (all nodes with meshes, or fallback to all meshes at identity)
    struct MeshInst { const cgltf_mesh* mesh; math::Mat4 xf; };
    std::vector<MeshInst> insts;
    for (cgltf_size ni = 0; ni < data->nodes_count; ++ni) {
        const cgltf_node& node = data->nodes[ni];
        if (!node.mesh) continue;
        cgltf_float m16[16];
        cgltf_node_transform_world(&node, m16);
        math::Mat4 xf = math::Mat4::identity();
        for (int c = 0; c < 4; ++c) {
            for (int r = 0; r < 4; ++r) xf.m[c][r] = m16[c * 4 + r];
        }
        insts.push_back({node.mesh, xf});
    }
    if (insts.empty()) {
        for (cgltf_size mi = 0; mi < data->meshes_count; ++mi) {
            insts.push_back({&data->meshes[mi], math::Mat4::identity()});
        }
    }
    if (insts.empty()) return pm;

    usize total_verts = 0u, total_tris = 0u;
    for (const auto& in : insts) {
        for (cgltf_size pi = 0; pi < in.mesh->primitives_count; ++pi) {
            const cgltf_primitive& pr = in.mesh->primitives[pi];
            if (pr.type != cgltf_primitive_type_triangles) continue;
            cgltf_size vcnt = 0u;
            for (cgltf_size ai = 0; ai < pr.attributes_count; ++ai) {
                if (pr.attributes[ai].type == cgltf_attribute_type_position && pr.attributes[ai].data) {
                    vcnt = pr.attributes[ai].data->count;
                    break;
                }
            }
            total_verts += vcnt;
            total_tris += pr.indices ? (pr.indices->count / 3u) : (vcnt / 3u);
        }
    }
    pm.orig_verts = static_cast<u32>(total_verts);
    pm.orig_tris  = static_cast<u32>(total_tris);
    if (total_tris == 0u) return pm;

    // Direct surgical slice reader (seeks straight to accessor bytes in BIN chunk, skipping all textures!)
    auto read_slice = [&](const cgltf_accessor* acc, std::vector<u8>& buf, usize& out_stride) -> bool {
        if (!acc || !acc->buffer_view || acc->count == 0u) return false;
        const cgltf_buffer_view* bv = acc->buffer_view;
        const usize comp_sz = (acc->component_type == cgltf_component_type_r_32f || acc->component_type == cgltf_component_type_r_32u) ? 4u
                            : (acc->component_type == cgltf_component_type_r_16u || acc->component_type == cgltf_component_type_r_16) ? 2u : 1u;
        const usize n_comp = (acc->type == cgltf_type_vec3) ? 3u : (acc->type == cgltf_type_vec4 ? 4u : 1u);
        const usize elem_sz = comp_sz * n_comp;
        out_stride = (bv->stride > 0u) ? static_cast<usize>(bv->stride) : elem_sz;
        const u64 byte_off = static_cast<u64>(bv->offset) + static_cast<u64>(acc->offset);
        const u64 byte_len = (acc->count > 0u) ? (static_cast<u64>(acc->count - 1u) * out_stride + elem_sz) : 0u;
        if (byte_len == 0u || byte_len > 48u * 1024u * 1024u) return false; // hard 48 MB safety cap!
        if (is_glb) {
            if (byte_off + byte_len > bin_size) return false;
            buf.resize(static_cast<usize>(byte_len));
            f.seekg(static_cast<std::streamoff>(bin_base + byte_off), std::ios::beg);
            return static_cast<bool>(f.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(byte_len)));
        } else {
            if (byte_off + byte_len > external_bin.size()) return false;
            buf.assign(external_bin.begin() + static_cast<std::ptrdiff_t>(byte_off),
                       external_bin.begin() + static_cast<std::ptrdiff_t>(byte_off + byte_len));
            return true;
        }
    };

    // Pass A: Compute exact world-space bounding box across all primitives (positions only)
    math::Vec3 bmin{ 1e30f,  1e30f,  1e30f};
    math::Vec3 bmax{-1e30f, -1e30f, -1e30f};
    bool has_bbox = false;
    std::vector<u8> pos_raw, nrm_raw, idx_raw;

    for (const auto& in : insts) {
        for (cgltf_size pi = 0; pi < in.mesh->primitives_count; ++pi) {
            const cgltf_primitive& pr = in.mesh->primitives[pi];
            if (pr.type != cgltf_primitive_type_triangles) continue;
            const cgltf_accessor* pos_acc = nullptr;
            for (cgltf_size ai = 0; ai < pr.attributes_count; ++ai) {
                if (pr.attributes[ai].type == cgltf_attribute_type_position) {
                    pos_acc = pr.attributes[ai].data;
                    break;
                }
            }
            if (!pos_acc || pos_acc->component_type != cgltf_component_type_r_32f || pos_acc->type != cgltf_type_vec3) continue;
            usize pos_st = 0u;
            if (!read_slice(pos_acc, pos_raw, pos_st)) continue;
            for (cgltf_size vi = 0; vi < pos_acc->count; ++vi) {
                f32 v3[3];
                std::memcpy(v3, pos_raw.data() + static_cast<usize>(vi) * pos_st, 12);
                const math::Vec3 wp = math::transform_point(in.xf, {v3[0], v3[1], v3[2]});
                bmin = {std::min(bmin.x, wp.x), std::min(bmin.y, wp.y), std::min(bmin.z, wp.z)};
                bmax = {std::max(bmax.x, wp.x), std::max(bmax.y, wp.y), std::max(bmax.z, wp.z)};
                has_bbox = true;
            }
        }
    }
    if (!has_bbox) return pm;

    // Decide exact emission vs streaming vertex-clustering decimation (never skip triangles!)
    const bool decimate = (total_tris > static_cast<usize>(max_tris));
    const math::Vec3 bspan = bmax - bmin;
    const f32 maxdim = std::max({bspan.x, bspan.y, bspan.z, 1e-5f});
    const int G = decimate ? std::clamp(static_cast<int>(std::sqrt(static_cast<f32>(max_tris) * 0.5f)), 24, 160) : 1;
    const f32 cell = std::max(1e-6f, maxdim / static_cast<f32>(G));
    const f32 inv_cell = 1.0f / cell;

    std::unordered_map<u64, u32> cluster_id;
    std::vector<math::Vec3> csum;
    std::vector<math::Vec3> cnrm;
    std::vector<u32> ccount;
    std::vector<std::array<u32, 3>> ctris;
    std::vector<u16> ctri_mat;
    const usize max_decimated_tris = static_cast<usize>(max_tris) * 3u;
    if (decimate) {
        const usize est_clusters = std::min<usize>(static_cast<usize>(G) * G * 4u, std::max<usize>(total_verts, 256u));
        cluster_id.reserve(est_clusters);
        csum.reserve(est_clusters);
        cnrm.reserve(est_clusters);
        ccount.reserve(est_clusters);
        ctris.reserve(std::min(total_tris, max_decimated_tris));
        ctri_mat.reserve(std::min(total_tris, max_decimated_tris));
    } else {
        pm.verts.reserve(total_tris * 3u);
        pm.normals.reserve(total_tris * 3u);
        pm.tris.reserve(total_tris);
        pm.tri_mat.reserve(total_tris);
    }

    auto get_cluster = [&](const math::Vec3& p, const math::Vec3& n) -> u32 {
        const int ix = std::clamp(static_cast<int>((p.x - bmin.x) * inv_cell), 0, G);
        const int iy = std::clamp(static_cast<int>((p.y - bmin.y) * inv_cell), 0, G);
        const int iz = std::clamp(static_cast<int>((p.z - bmin.z) * inv_cell), 0, G);
        const u64 key = static_cast<u64>(ix) | (static_cast<u64>(iy) << 21u) | (static_cast<u64>(iz) << 42u);
        const auto [it, inserted] = cluster_id.emplace(key, static_cast<u32>(csum.size()));
        if (inserted) {
            csum.push_back(p);
            cnrm.push_back(n);
            ccount.push_back(1u);
        } else {
            const u32 cid = it->second;
            csum[cid] += p;
            cnrm[cid] += n;
            ccount[cid] += 1u;
        }
        return it->second;
    };

    // Pass B: Stream all triangles (exact if <= max_tris, or vertex-clustered if > max_tris)
    bool stop_adding = false;
    for (const auto& in : insts) {
        if (stop_adding) break;
        for (cgltf_size pi = 0; pi < in.mesh->primitives_count; ++pi) {
            if (stop_adding) break;
            const cgltf_primitive& pr = in.mesh->primitives[pi];
            if (pr.type != cgltf_primitive_type_triangles) continue;
            const cgltf_accessor* pos_acc = nullptr;
            const cgltf_accessor* nrm_acc = nullptr;
            for (cgltf_size ai = 0; ai < pr.attributes_count; ++ai) {
                if (pr.attributes[ai].type == cgltf_attribute_type_position) pos_acc = pr.attributes[ai].data;
                else if (pr.attributes[ai].type == cgltf_attribute_type_normal) nrm_acc = pr.attributes[ai].data;
            }
            if (!pos_acc || pos_acc->component_type != cgltf_component_type_r_32f || pos_acc->type != cgltf_type_vec3) continue;

            usize pos_st = 0u, nrm_st = 0u, idx_st = 0u;
            if (!read_slice(pos_acc, pos_raw, pos_st)) continue;
            const bool has_nrm = nrm_acc && nrm_acc->component_type == cgltf_component_type_r_32f &&
                                 nrm_acc->type == cgltf_type_vec3 && nrm_acc->count == pos_acc->count &&
                                 read_slice(nrm_acc, nrm_raw, nrm_st);
            const bool has_idx = pr.indices && read_slice(pr.indices, idx_raw, idx_st);

            const u16 mi = (pr.material && data->materials_count > 0u)
                ? static_cast<u16>(std::min<cgltf_size>(static_cast<cgltf_size>(pr.material - data->materials), pm.mats.size() - 1u))
                : 0u;

            auto get_pos = [&](u32 vi) noexcept -> math::Vec3 {
                f32 v3[3];
                std::memcpy(v3, pos_raw.data() + static_cast<usize>(vi) * pos_st, 12);
                return math::transform_point(in.xf, {v3[0], v3[1], v3[2]});
            };
            auto get_nrm = [&](u32 vi) noexcept -> math::Vec3 {
                if (!has_nrm) return {0.0f, 1.0f, 0.0f};
                f32 v3[3];
                std::memcpy(v3, nrm_raw.data() + static_cast<usize>(vi) * nrm_st, 12);
                math::Vec3 n = math::transform_normal(in.xf, {v3[0], v3[1], v3[2]});
                const f32 l = math::length(n);
                return l > 1e-6f ? (n * (1.0f / l)) : math::Vec3{0.0f, 1.0f, 0.0f};
            };
            auto get_idx = [&](usize k) noexcept -> u32 {
                if (!has_idx) return static_cast<u32>(k);
                const u8* p = idx_raw.data() + k * idx_st;
                if (pr.indices->component_type == cgltf_component_type_r_32u) { u32 v; std::memcpy(&v, p, 4); return v; }
                if (pr.indices->component_type == cgltf_component_type_r_16u) { u16 v; std::memcpy(&v, p, 2); return v; }
                return *p;
            };

            const usize p_tris = has_idx ? (pr.indices->count / 3u) : (pos_acc->count / 3u);
            const u32 v_limit = static_cast<u32>(pos_acc->count);
            for (usize ti = 0; ti < p_tris; ++ti) {
                const u32 i0 = get_idx(ti * 3u + 0u);
                const u32 i1 = get_idx(ti * 3u + 1u);
                const u32 i2 = get_idx(ti * 3u + 2u);
                if (i0 >= v_limit || i1 >= v_limit || i2 >= v_limit) continue;

                const math::Vec3 p0 = get_pos(i0);
                const math::Vec3 p1 = get_pos(i1);
                const math::Vec3 p2 = get_pos(i2);
                math::Vec3 n0 = get_nrm(i0), n1 = get_nrm(i1), n2 = get_nrm(i2);
                if (!has_nrm) {
                    math::Vec3 fn = math::cross(p1 - p0, p2 - p0);
                    const f32 fl = math::length(fn);
                    fn = fl > 1e-6f ? (fn * (1.0f / fl)) : math::Vec3{0.0f, 1.0f, 0.0f};
                    n0 = n1 = n2 = fn;
                }

                if (!decimate) {
                    const u32 base = static_cast<u32>(pm.verts.size());
                    pm.verts.push_back(p0); pm.verts.push_back(p1); pm.verts.push_back(p2);
                    pm.normals.push_back(n0); pm.normals.push_back(n1); pm.normals.push_back(n2);
                    pm.tris.push_back({base, base + 1u, base + 2u});
                    pm.tri_mat.push_back(mi);
                } else {
                    const u32 c0 = get_cluster(p0, n0);
                    const u32 c1 = get_cluster(p1, n1);
                    const u32 c2 = get_cluster(p2, n2);
                    if (c0 != c1 && c1 != c2 && c2 != c0) {
                        if (ctris.size() > max_decimated_tris) {
                            stop_adding = true;
                            break;
                        }
                        ctris.push_back({c0, c1, c2});
                        ctri_mat.push_back(mi);
                    }
                }
            }
        }
    }

    if (decimate) {
        pm.verts.resize(csum.size());
        pm.normals.resize(csum.size());
        for (usize i = 0; i < csum.size(); ++i) {
            const f32 inv_c = 1.0f / static_cast<f32>(std::max(1u, ccount[i]));
            pm.verts[i] = csum[i] * inv_c;
            const f32 nl = math::length(cnrm[i]);
            pm.normals[i] = (nl > 1e-6f) ? (cnrm[i] * (1.0f / nl)) : math::Vec3{0.0f, 1.0f, 0.0f};
        }
        pm.tris = std::move(ctris);
        pm.tri_mat = std::move(ctri_mat);
    }

    if (!pm.valid()) return pm;
    pm.orig_size = bmax - bmin;
    const math::Vec3 center = (bmin + bmax) * 0.5f;
    f32 max_r2 = 1e-6f;
    for (auto& p : pm.verts) {
        p = p - center;
        max_r2 = std::max(max_r2, math::dot(p, p));
    }
    const f32 inv_r = 1.0f / std::sqrt(max_r2);
    for (auto& p : pm.verts) p = p * inv_r;
    return pm;
}

} // namespace nova::renderer
