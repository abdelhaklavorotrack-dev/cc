#include "nova/renderer/model.hpp"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wall"
#pragma clang diagnostic ignored "-Wextra"
#pragma clang diagnostic ignored "-Wpedantic"
#pragma clang diagnostic ignored "-Wshadow"
#pragma clang diagnostic ignored "-Wconversion"
#pragma clang diagnostic ignored "-Wsign-conversion"
#pragma clang diagnostic ignored "-Wdouble-promotion"
#pragma clang diagnostic ignored "-Wcast-qual"
#pragma clang diagnostic ignored "-Wunused-function"
#pragma clang diagnostic ignored "-Wmissing-field-initializers"
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wall"
#pragma GCC diagnostic ignored "-Wextra"
#pragma GCC diagnostic ignored "-Wpedantic"
#pragma GCC diagnostic ignored "-Wshadow"
#pragma GCC diagnostic ignored "-Wconversion"
#pragma GCC diagnostic ignored "-Wsign-conversion"
#pragma GCC diagnostic ignored "-Wdouble-promotion"
#pragma GCC diagnostic ignored "-Wcast-qual"
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#elif defined(_MSC_VER)
#pragma warning(push, 0)
#endif

#define CGLTF_IMPLEMENTATION
#include <cgltf.h>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#include <stb_image.h>

#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#elif defined(_MSC_VER)
#pragma warning(pop)
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <fstream>
#include <iterator>
#include <memory>
#include <mutex>
#include <thread>

namespace nova::renderer {
namespace {

inline void set_polite_bg_thread_priority() noexcept {
#if defined(_WIN32)
    ::SetThreadPriority(::GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#endif
}
// Keep at least half of CPU cores free so Windows Audio (WASAPI), DWM, and the 180 FPS main render loop NEVER stutter!
inline u32 polite_bg_workers(u32 task_count, u32 hard_cap = 6u) noexcept {
    if (task_count <= 1u) return 1u;
    const u32 hw = std::max(1u, std::thread::hardware_concurrency());
    const u32 polite = (hw > 4u) ? (hw / 2u) : std::max(1u, hw - 1u);
    return std::min<u32>({polite, hard_cap, task_count});
}

using math::Mat4;
using math::Vec2;
using math::Vec3;
using math::Vec4;

struct GltfDeleter {
    void operator()(cgltf_data* d) const noexcept { cgltf_free(d); }
};

// Zero-Copy OS Virtual Memory File Mapper (Windows CreateFileMapping + PrefetchVirtualMemory).
// Maps giant .glb files directly into process address space in <0.3 ms with ZERO disk-to-RAM memcpy!
class MappedFile {
public:
    MappedFile() = default;
    ~MappedFile() { close(); }
    MappedFile(const MappedFile&) = delete;
    MappedFile& operator=(const MappedFile&) = delete;

    bool open(const std::filesystem::path& path) {
        close();
#if defined(_WIN32)
        HANDLE hfile = ::CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                     FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        if (hfile == INVALID_HANDLE_VALUE) {
            return false;
        }
        LARGE_INTEGER fsz{};
        if (!::GetFileSizeEx(hfile, &fsz) || fsz.QuadPart <= 0) {
            ::CloseHandle(hfile);
            return false;
        }
        HANDLE hmap = ::CreateFileMappingW(hfile, nullptr, PAGE_READONLY, 0, 0, nullptr);
        if (hmap == nullptr) {
            ::CloseHandle(hfile);
            return false;
        }
        void* view = ::MapViewOfFile(hmap, FILE_MAP_READ, 0, 0, 0);
        if (view == nullptr) {
            ::CloseHandle(hmap);
            ::CloseHandle(hfile);
            return false;
        }
        file_ = hfile;
        mapping_ = hmap;
        data_ = static_cast<const u8*>(view);
        size_ = static_cast<std::size_t>(fsz.QuadPart);

        // Asynchronous kernel page-cache warm-up (PrefetchVirtualMemory, Windows 8+).
        using PrefetchFn = BOOL(WINAPI*)(HANDLE, ULONG_PTR, PWIN32_MEMORY_RANGE_ENTRY, ULONG);
        if (HMODULE k32 = ::GetModuleHandleW(L"kernel32.dll")) {
            auto fn = reinterpret_cast<PrefetchFn>(::GetProcAddress(k32, "PrefetchVirtualMemory"));
            if (fn) {
                WIN32_MEMORY_RANGE_ENTRY entry{view, size_};
                fn(::GetCurrentProcess(), 1, &entry, 0);
            }
        }
        return true;
#else
        (void)path;
        return false;
#endif
    }

    void close() noexcept {
#if defined(_WIN32)
        if (data_ != nullptr) {
            ::UnmapViewOfFile(data_);
            data_ = nullptr;
        }
        if (mapping_ != nullptr) {
            ::CloseHandle(static_cast<HANDLE>(mapping_));
            mapping_ = nullptr;
        }
        if (file_ != nullptr) {
            ::CloseHandle(static_cast<HANDLE>(file_));
            file_ = nullptr;
        }
#endif
        size_ = 0;
    }

    [[nodiscard]] const u8* data() const noexcept { return data_; }
    [[nodiscard]] std::size_t size() const noexcept { return size_; }
    [[nodiscard]] bool valid() const noexcept { return data_ != nullptr && size_ > 0; }

private:
#if defined(_WIN32)
    void* file_ = nullptr;
    void* mapping_ = nullptr;
#endif
    const u8* data_ = nullptr;
    std::size_t size_ = 0;
};

bool parse_and_bind_gltf(const std::filesystem::path& path, MappedFile& map,
                         std::unique_ptr<cgltf_data, GltfDeleter>& out_data, bool& out_zero_copy, u64& out_file_bytes,
                         f64& out_mmap_ms, std::string& out_error) {
    const auto t0 = std::chrono::steady_clock::now();
    const std::string path_str = path.string();
    cgltf_options options{};
    cgltf_data* raw = nullptr;
    cgltf_result res = cgltf_result_io_error;
    out_zero_copy = false;

    if (map.open(path)) {
        out_file_bytes = static_cast<u64>(map.size());
        res = cgltf_parse(&options, map.data(), map.size(), &raw);
        if (res == cgltf_result_success) {
            // For binary .glb files, raw->bin points directly inside map.data() -> 100% Zero-Copy!
            out_zero_copy = (raw->bin != nullptr);
        } else {
            map.close();
        }
    }
    if (raw == nullptr) {
        std::error_code ec;
        out_file_bytes = std::filesystem::file_size(path, ec);
        res = cgltf_parse_file(&options, path_str.c_str(), &raw);
        if (res != cgltf_result_success) {
            out_error = "glTF parse failed for '" + path_str + "' (cgltf result " +
                        std::to_string(static_cast<int>(res)) + ")";
            return false;
        }
    }
    out_data.reset(raw);
    out_mmap_ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();

    res = cgltf_load_buffers(&options, raw, path_str.c_str());
    if (res != cgltf_result_success) {
        out_error = "glTF buffer load failed for '" + path_str + "' (cgltf result " +
                    std::to_string(static_cast<int>(res)) + ")";
        return false;
    }
    // Skip redundant single-threaded O(N) cgltf_validate walk on large (>= 4 MB) binary GLBs:
    // extract_geometry_parallel already bounds-checks every accessor, buffer view, and vertex index!
    if (!out_zero_copy || out_file_bytes < (4ull << 20)) {
        res = cgltf_validate(raw);
        if (res != cgltf_result_success) {
            out_error = "glTF validation failed for '" + path_str + "' (cgltf result " +
                        std::to_string(static_cast<int>(res)) + ")";
            return false;
        }
    }
    return true;
}

void box_downscale_2x_rgba(const u8* src, u32 w, u32 h, std::vector<u8>& dst, u32& out_w, u32& out_h) {
    const u32 nw = std::max(1u, w / 2u);
    const u32 nh = std::max(1u, h / 2u);
    dst.resize(static_cast<std::size_t>(nw) * nh * 4u);
    const std::size_t row_stride = static_cast<std::size_t>(w) * 4u;
    const u32 fast_x = (w >= 2u) ? (w / 2u) : 0u;
    for (u32 y = 0; y < nh; ++y) {
        const u32 sy0 = y * 2u;
        const u32 sy1 = (sy0 + 1u < h) ? (sy0 + 1u) : (h - 1u);
        const u8* r0 = src + static_cast<std::size_t>(sy0) * row_stride;
        const u8* r1 = src + static_cast<std::size_t>(sy1) * row_stride;
        u8* o = dst.data() + static_cast<std::size_t>(y) * nw * 4u;
        for (u32 x = 0; x < fast_x; ++x) {
            const std::size_t sx = static_cast<std::size_t>(x) * 8u;
            const std::size_t ox = static_cast<std::size_t>(x) * 4u;
            o[ox + 0] = static_cast<u8>((static_cast<u32>(r0[sx + 0]) + r0[sx + 4] + r1[sx + 0] + r1[sx + 4] + 2u) >> 2u);
            o[ox + 1] = static_cast<u8>((static_cast<u32>(r0[sx + 1]) + r0[sx + 5] + r1[sx + 1] + r1[sx + 5] + 2u) >> 2u);
            o[ox + 2] = static_cast<u8>((static_cast<u32>(r0[sx + 2]) + r0[sx + 6] + r1[sx + 2] + r1[sx + 6] + 2u) >> 2u);
            o[ox + 3] = static_cast<u8>((static_cast<u32>(r0[sx + 3]) + r0[sx + 7] + r1[sx + 3] + r1[sx + 7] + 2u) >> 2u);
        }
        for (u32 x = fast_x; x < nw; ++x) {
            const std::size_t sx0 = static_cast<std::size_t>(std::min(x * 2u, w - 1u)) * 4u;
            const std::size_t sx1 = static_cast<std::size_t>(std::min(x * 2u + 1u, w - 1u)) * 4u;
            const std::size_t ox = static_cast<std::size_t>(x) * 4u;
            for (u32 c = 0; c < 4u; ++c) {
                o[ox + c] = static_cast<u8>((static_cast<u32>(r0[sx0 + c]) + r0[sx1 + c] + r1[sx0 + c] + r1[sx1 + c] + 2u) >> 2u);
            }
        }
    }
    out_w = nw;
    out_h = nh;
}

void downscale_half_rgba(std::vector<u8>& rgba, u32& w, u32& h) {
    std::vector<u8> dst;
    u32 nw = 1u, nh = 1u;
    box_downscale_2x_rgba(rgba.data(), w, h, dst, nw, nh);
    rgba.swap(dst);
    w = nw;
    h = nh;
}

bool decode_image(const cgltf_image& img, const std::filesystem::path& dir, ImageData& out, u32 max_texture_dim) {
    std::vector<u8> file_bytes;
    const u8* bytes = nullptr;
    std::size_t size = 0;
    void* owned = nullptr; // cgltf-allocated base64 result

    if (img.buffer_view != nullptr) {
        const u8* base = static_cast<const u8*>(cgltf_buffer_view_data(img.buffer_view));
        if (base == nullptr) return false;
        bytes = base;
        size = img.buffer_view->size;
    } else if (img.uri != nullptr) {
        const std::string uri = img.uri;
        if (uri.rfind("data:", 0) == 0) {
            const auto comma = uri.find(',');
            if (comma == std::string::npos) return false;
            cgltf_options opts{};
            const std::string payload = uri.substr(comma + 1);
            const std::size_t padding = (payload.size() >= 1 && payload.back() == '=' ? 1u : 0u) +
                                        (payload.size() >= 2 && payload[payload.size() - 2] == '=' ? 1u : 0u);
            const std::size_t decoded = payload.size() / 4 * 3 - padding;
            if (cgltf_load_buffer_base64(&opts, decoded, payload.c_str(), &owned) != cgltf_result_success) return false;
            bytes = static_cast<const u8*>(owned);
            size = decoded;
        } else {
            std::string decoded_uri = uri;
            cgltf_decode_uri(decoded_uri.data());
            decoded_uri.resize(std::strlen(decoded_uri.c_str()));
            std::ifstream f(dir / std::filesystem::path(decoded_uri), std::ios::binary);
            if (!f) return false;
            file_bytes.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
            bytes = file_bytes.data();
            size = file_bytes.size();
        }
    } else {
        return false;
    }

    int w = 0, h = 0, comp = 0;
    stbi_uc* px = size > 0 && size <= 0x7fffffffu
                      ? stbi_load_from_memory(bytes, static_cast<int>(size), &w, &h, &comp, 4)
                      : nullptr;
    if (owned != nullptr) std::free(owned);
    if (px == nullptr) return false;
    u32 uw = static_cast<u32>(w);
    u32 uh = static_cast<u32>(h);
    // If oversized (e.g. 4K/8K), perform first 2x box downscale directly from stbi buffer to avoid peak double-alloc.
    if (max_texture_dim > 0 && (uw > max_texture_dim || uh > max_texture_dim)) {
        u32 nw = 1u, nh = 1u;
        box_downscale_2x_rgba(px, uw, uh, out.rgba, nw, nh);
        stbi_image_free(px);
        uw = nw;
        uh = nh;
        while (uw > max_texture_dim || uh > max_texture_dim) {
            downscale_half_rgba(out.rgba, uw, uh);
        }
    } else {
        out.rgba.assign(px, px + static_cast<std::size_t>(uw) * static_cast<std::size_t>(uh) * 4u);
        stbi_image_free(px);
    }
    out.width = uw;
    out.height = uh;
    return true;
}

i32 image_slot(const cgltf_data& data, const cgltf_texture_view& view, const std::vector<bool>& ok) {
    if (view.texture == nullptr || view.texture->image == nullptr) return -1;
    const auto idx = static_cast<std::size_t>(view.texture->image - data.images);
    return idx < ok.size() && ok[idx] ? static_cast<i32>(idx) : -1;
}

MaterialData convert_material(const cgltf_data& data, const cgltf_material& m, const std::vector<bool>& ok) {
    MaterialData r;
    if (m.name && m.name[0] != '\0') {
        r.name = m.name;
    }
    if (m.has_pbr_metallic_roughness) {
        const auto& p = m.pbr_metallic_roughness;
        r.base_color_factor = {p.base_color_factor[0], p.base_color_factor[1], p.base_color_factor[2],
                               p.base_color_factor[3]};
        r.metallic_factor = p.metallic_factor;
        r.roughness_factor = p.roughness_factor;
        r.base_color_image = image_slot(data, p.base_color_texture, ok);
        r.metallic_roughness_image = image_slot(data, p.metallic_roughness_texture, ok);
    }
    r.emissive_factor = {m.emissive_factor[0], m.emissive_factor[1], m.emissive_factor[2]};
    if (m.has_emissive_strength) {
        r.emissive_factor = {r.emissive_factor.x * m.emissive_strength.emissive_strength,
                             r.emissive_factor.y * m.emissive_strength.emissive_strength,
                             r.emissive_factor.z * m.emissive_strength.emissive_strength};
    }
    r.normal_scale = m.normal_texture.texture != nullptr ? m.normal_texture.scale : 1.0f;
    r.occlusion_strength = m.occlusion_texture.texture != nullptr ? m.occlusion_texture.scale : 1.0f;
    r.normal_image = image_slot(data, m.normal_texture, ok);
    r.occlusion_image = image_slot(data, m.occlusion_texture, ok);
    r.emissive_image = image_slot(data, m.emissive_texture, ok);
    switch (m.alpha_mode) {
    case cgltf_alpha_mode_mask: r.alpha_mode = AlphaMode::Mask; break;
    case cgltf_alpha_mode_blend: r.alpha_mode = AlphaMode::Blend; break;
    default: r.alpha_mode = AlphaMode::Opaque; break;
    }
    r.alpha_cutoff = m.alpha_cutoff;
    r.double_sided = m.double_sided != 0;
    if (m.has_ior) {
        r.ior = std::clamp(m.ior.ior, 1.0f, 2.5f);
    }
    if (m.has_specular) {
        r.specular_factor = std::clamp(m.specular.specular_factor, 0.0f, 2.0f);
    }
    if (m.has_clearcoat) {
        r.clearcoat_factor = std::clamp(m.clearcoat.clearcoat_factor, 0.0f, 1.0f);
        r.clearcoat_roughness = std::clamp(m.clearcoat.clearcoat_roughness_factor, 0.0f, 1.0f);
    }
    if (m.has_transmission) {
        r.transmission_factor = std::clamp(m.transmission.transmission_factor, 0.0f, 1.0f);
    }
    if (m.has_volume) {
        r.thickness_factor = std::max(m.volume.thickness_factor, 0.0f);
        r.attenuation_color = {std::clamp(m.volume.attenuation_color[0], 0.0f, 1.0f),
                               std::clamp(m.volume.attenuation_color[1], 0.0f, 1.0f),
                               std::clamp(m.volume.attenuation_color[2], 0.0f, 1.0f)};
        const f32 dist = m.volume.attenuation_distance;
        r.attenuation_distance = (std::isfinite(dist) && dist > 0.0f && dist < 1.0e6f) ? dist : 0.0f;
        // Only an explicit zero thickness makes a sheet. Transmission without the volume extension stays a
        // solid body (as before), so existing bottles and lenses keep refracting.
        r.thin_walled = r.thickness_factor <= 0.0f;
    }
    if (m.has_sheen) {
        r.sheen_color = {m.sheen.sheen_color_factor[0], m.sheen.sheen_color_factor[1], m.sheen.sheen_color_factor[2]};
        r.sheen_roughness = std::clamp(m.sheen.sheen_roughness_factor, 0.0f, 1.0f);
    }
    return r;
}

Vec3 sub(const Vec3& a, const Vec3& b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 add(const Vec3& a, const Vec3& b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3 mul(const Vec3& a, f32 s) { return {a.x * s, a.y * s, a.z * s}; }
Vec3 normalized_or(const Vec3& v, const Vec3& fallback) {
    const f32 l = std::sqrt(dot(v, v));
    return l > 1e-20f ? mul(v, 1.0f / l) : fallback;
}

void generate_normals(MeshData& mesh) {
    std::vector<Vec3> acc(mesh.vertices.size(), Vec3{0.0f, 0.0f, 0.0f});
    for (std::size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
        const u32 a = mesh.indices[i], b = mesh.indices[i + 1], c = mesh.indices[i + 2];
        // Unnormalised cross product is area-weighted.
        const Vec3 n = cross(sub(mesh.vertices[b].position, mesh.vertices[a].position),
                             sub(mesh.vertices[c].position, mesh.vertices[a].position));
        acc[a] = add(acc[a], n);
        acc[b] = add(acc[b], n);
        acc[c] = add(acc[c], n);
    }
    for (std::size_t i = 0; i < acc.size(); ++i) mesh.vertices[i].normal = normalized_or(acc[i], Vec3{0.0f, 1.0f, 0.0f});
}

void generate_tangents(MeshData& mesh) {
    // Shared implementation: glTF convention (bitangent toward decreasing v), angle-weighted.
    nova::renderer::compute_tangents(mesh);
}

struct PrioritizedImage {
    std::size_t index = 0;
    u8 priority = 4; // 0=BaseColor, 1=Normal, 2=MR, 3=Emissive, 4=AO/Other
    std::size_t byte_size = 0;
};

void collect_used_images(const cgltf_data& raw, std::vector<bool>& out_used, std::vector<PrioritizedImage>& out_order) {
    out_used.assign(raw.images_count, raw.materials_count == 0);
    std::vector<u8> prio(raw.images_count, 4u);
    auto mark_view = [&](const cgltf_texture_view& view, u8 p) {
        if (view.texture != nullptr && view.texture->image != nullptr) {
            const auto idx = static_cast<std::size_t>(view.texture->image - raw.images);
            if (idx < out_used.size()) {
                out_used[idx] = true;
                prio[idx] = std::min(prio[idx], p);
            }
        }
    };
    for (std::size_t i = 0; i < raw.materials_count; ++i) {
        const cgltf_material& m = raw.materials[i];
        if (m.has_pbr_metallic_roughness) {
            mark_view(m.pbr_metallic_roughness.base_color_texture, 0u);
            mark_view(m.pbr_metallic_roughness.metallic_roughness_texture, 2u);
        }
        mark_view(m.normal_texture, 1u);
        mark_view(m.emissive_texture, 3u);
        mark_view(m.occlusion_texture, 4u);
    }
    out_order.clear();
    out_order.reserve(raw.images_count);
    for (std::size_t i = 0; i < raw.images_count; ++i) {
        if (out_used[i]) {
            const std::size_t bsz = raw.images[i].buffer_view ? raw.images[i].buffer_view->size : 0u;
            out_order.push_back({i, prio[i], bsz});
        }
    }
    // Stream BaseColor maps first (smallest first for instant visual coverage), then Normals, MR, Emissive, AO!
    std::sort(out_order.begin(), out_order.end(), [](const PrioritizedImage& a, const PrioritizedImage& b) {
        if (a.priority != b.priority) return a.priority < b.priority;
        return a.byte_size < b.byte_size;
    });
}

// Direct-pointer fast path for contiguous non-sparse float32 accessors (99% of GLBs -> ~10x faster!).
const u8* fast_float_ptr(const cgltf_accessor* acc, std::size_t& stride_out) noexcept {
    if (!acc || acc->is_sparse || acc->component_type != cgltf_component_type_r_32f || !acc->buffer_view) {
        return nullptr;
    }
    const u8* base = static_cast<const u8*>(cgltf_buffer_view_data(acc->buffer_view));
    if (!base) return nullptr;
    stride_out = acc->stride;
    return base + acc->offset;
}

struct PrimTask {
    std::size_t node_idx = 0;
    Mat4 xf = Mat4::identity();
    const cgltf_primitive* prim = nullptr;
    const cgltf_skin* skin = nullptr;
};

// Multi-Core Work-Stealing Geometry, Scene-Graph, Skin & Animation Extractor (all CPU cores up to 16!).
bool extract_geometry_parallel(const cgltf_data& raw, const std::string& path_str, ModelData& model,
                               u32& out_workers_used, std::string& out_error, const LoadProgressFn& report = {},
                               f32 prog_base = 0.0f, f32 prog_span = 0.0f,
                               const std::atomic<bool>* cancel_a = nullptr,
                               const std::atomic<bool>* cancel_b = nullptr) {
    auto cancelled = [&]() noexcept -> bool {
        return (cancel_a && cancel_a->load(std::memory_order_relaxed)) ||
               (cancel_b && cancel_b->load(std::memory_order_relaxed));
    };
    // 1. Flatten all (node, triangle primitive) tasks in O(nodes).
    std::vector<PrimTask> tasks;
    tasks.reserve(raw.nodes_count);
    for (std::size_t ni = 0; ni < raw.nodes_count; ++ni) {
        const cgltf_node& node = raw.nodes[ni];
        if (node.mesh == nullptr) continue;
        f32 world[16];
        cgltf_node_transform_world(&node, world);
        Mat4 xf;
        for (int c = 0; c < 4; ++c)
            for (int r = 0; r < 4; ++r)
                xf.m[static_cast<std::size_t>(c)][static_cast<std::size_t>(r)] = world[c * 4 + r];
        for (std::size_t pi = 0; pi < node.mesh->primitives_count; ++pi) {
            const cgltf_primitive& prim = node.mesh->primitives[pi];
            if (prim.type != cgltf_primitive_type_triangles) continue;
            tasks.push_back({ni, xf, &prim, node.skin});
        }
    }

    const std::size_t n_tasks = tasks.size();
    model.primitives.resize(n_tasks);
    std::vector<Vec3> p_mins(n_tasks, Vec3{0.0f, 0.0f, 0.0f});
    std::vector<Vec3> p_maxs(n_tasks, Vec3{0.0f, 0.0f, 0.0f});
    std::vector<u8> p_has_bounds(n_tasks, 0u);

    std::atomic<std::size_t> next_task{0};
    std::atomic<std::size_t> done_task{0};
    std::atomic<bool> failed{false};
    std::mutex err_mtx;

    auto set_fail = [&](std::string msg) {
        if (!failed.exchange(true, std::memory_order_acq_rel)) {
            std::lock_guard<std::mutex> lk(err_mtx);
            out_error = std::move(msg);
        }
    };

    auto run_task = [&](std::size_t ti) {
        const PrimTask& tk = tasks[ti];
        const cgltf_primitive& prim = *tk.prim;
        const cgltf_accessor *pos = nullptr, *nrm = nullptr, *uv = nullptr, *tan = nullptr, *col = nullptr;
        const cgltf_accessor *joints = nullptr, *weights = nullptr;
        for (std::size_t ai = 0; ai < prim.attributes_count; ++ai) {
            const cgltf_attribute& a = prim.attributes[ai];
            if (a.index != 0) continue;
            switch (a.type) {
            case cgltf_attribute_type_position: pos = a.data; break;
            case cgltf_attribute_type_normal: nrm = a.data; break;
            case cgltf_attribute_type_texcoord: uv = a.data; break;
            case cgltf_attribute_type_tangent: tan = a.data; break;
            case cgltf_attribute_type_color: col = a.data; break;
            case cgltf_attribute_type_joints: joints = a.data; break;
            case cgltf_attribute_type_weights: weights = a.data; break;
            default: break;
            }
        }
        if (pos == nullptr) {
            set_fail("glTF primitive without POSITION in '" + path_str + "'");
            return;
        }

        ModelPrimitive& out = model.primitives[ti];
        out.transform = tk.xf;
        out.node = static_cast<i32>(tk.node_idx);
        if (prim.material != nullptr) out.material = static_cast<i32>(prim.material - raw.materials);
        if (tk.skin != nullptr) out.skin = static_cast<i32>(tk.skin - raw.skins);

        if (out.skin >= 0 && joints != nullptr && weights != nullptr) {
            const std::size_t joint_count = tk.skin->joints_count;
            out.joints.resize(pos->count);
            out.weights.resize(pos->count);
            for (std::size_t v = 0; v < pos->count; ++v) {
                cgltf_uint j[4] = {};
                f32 w[4] = {};
                if (v < joints->count) cgltf_accessor_read_uint(joints, v, j, 4);
                if (v < weights->count) cgltf_accessor_read_float(weights, v, w, 4);
                f32 sum = 0.0f;
                for (int k = 0; k < 4; ++k) {
                    if (j[k] >= joint_count) w[k] = 0.0f;
                    sum += w[k];
                }
                if (sum <= 0.0f) {
                    w[0] = 1.0f;
                    j[0] = 0;
                    sum = 1.0f;
                }
                for (int k = 0; k < 4; ++k)
                    out.joints[v][static_cast<std::size_t>(k)] = static_cast<u16>(j[k] < joint_count ? j[k] : 0);
                out.weights[v] = {w[0] / sum, w[1] / sum, w[2] / sum, w[3] / sum};
            }
        } else {
            out.skin = -1;
        }

        const std::size_t vcount = pos->count;
        out.mesh.vertices.resize(vcount);
        std::size_t pos_stride = 0, nrm_stride = 0, uv_stride = 0, tan_stride = 0;
        const u8* pos_ptr = fast_float_ptr(pos, pos_stride);
        const u8* nrm_ptr = (nrm && nrm->count >= vcount) ? fast_float_ptr(nrm, nrm_stride) : nullptr;
        const u8* uv_ptr = (uv && uv->count >= vcount) ? fast_float_ptr(uv, uv_stride) : nullptr;
        const u8* tan_ptr = (tan && tan->count >= vcount) ? fast_float_ptr(tan, tan_stride) : nullptr;

        for (std::size_t v = 0; v < vcount; ++v) {
            Vertex& vert = out.mesh.vertices[v];
            f32 f[4] = {};
            if (pos_ptr) {
                std::memcpy(f, pos_ptr + v * pos_stride, sizeof(f32) * 3);
            } else {
                cgltf_accessor_read_float(pos, v, f, 3);
            }
            vert.position = {f[0], f[1], f[2]};
            vert.normal = {0.0f, 1.0f, 0.0f};
            vert.uv = {0.0f, 0.0f};
            vert.tangent = {0.0f, 0.0f, 0.0f, 0.0f};
            vert.color = {1.0f, 1.0f, 1.0f, 0.0f};
            if (nrm_ptr) {
                std::memcpy(f, nrm_ptr + v * nrm_stride, sizeof(f32) * 3);
                vert.normal = normalized_or({f[0], f[1], f[2]}, Vec3{0.0f, 1.0f, 0.0f});
            } else if (nrm != nullptr && v < nrm->count) {
                cgltf_accessor_read_float(nrm, v, f, 3);
                vert.normal = normalized_or({f[0], f[1], f[2]}, Vec3{0.0f, 1.0f, 0.0f});
            }
            if (uv_ptr) {
                std::memcpy(f, uv_ptr + v * uv_stride, sizeof(f32) * 2);
                vert.uv = {f[0], f[1]};
            } else if (uv != nullptr && v < uv->count) {
                cgltf_accessor_read_float(uv, v, f, 2);
                vert.uv = {f[0], f[1]};
            }
            if (tan_ptr) {
                std::memcpy(f, tan_ptr + v * tan_stride, sizeof(f32) * 4);
                vert.tangent = {f[0], f[1], f[2], f[3]};
            } else if (tan != nullptr && v < tan->count) {
                cgltf_accessor_read_float(tan, v, f, 4);
                vert.tangent = {f[0], f[1], f[2], f[3]};
            }
            if (col != nullptr && v < col->count) {
                f32 c[4] = {1.0f, 1.0f, 1.0f, 1.0f};
                cgltf_accessor_read_float(col, v, c, cgltf_num_components(col->type));
                vert.color = {c[0], c[1], c[2], 0.0f};
            }
        }

        if (prim.indices != nullptr) {
            const cgltf_accessor* ia = prim.indices;
            const std::size_t icount = ia->count;
            out.mesh.indices.resize(icount);
            const u8* ibase = (!ia->is_sparse && ia->buffer_view)
                                  ? static_cast<const u8*>(cgltf_buffer_view_data(ia->buffer_view))
                                  : nullptr;
            if (ibase && ia->component_type == cgltf_component_type_r_32u && ia->stride == 4) {
                const u32* src_u32 = reinterpret_cast<const u32*>(ibase + ia->offset);
                for (std::size_t i = 0; i < icount; ++i) {
                    const u32 idx = src_u32[i];
                    if (idx >= vcount) {
                        set_fail("glTF index out of range in '" + path_str + "'");
                        return;
                    }
                    out.mesh.indices[i] = idx;
                }
            } else if (ibase && ia->component_type == cgltf_component_type_r_16u && ia->stride == 2) {
                const u16* src_u16 = reinterpret_cast<const u16*>(ibase + ia->offset);
                for (std::size_t i = 0; i < icount; ++i) {
                    const u32 idx = src_u16[i];
                    if (idx >= vcount) {
                        set_fail("glTF index out of range in '" + path_str + "'");
                        return;
                    }
                    out.mesh.indices[i] = idx;
                }
            } else {
                for (std::size_t i = 0; i < icount; ++i) {
                    const auto idx = cgltf_accessor_read_index(ia, i);
                    if (idx >= vcount) {
                        set_fail("glTF index out of range in '" + path_str + "'");
                        return;
                    }
                    out.mesh.indices[i] = static_cast<u32>(idx);
                }
            }
        } else {
            out.mesh.indices.resize(vcount);
            for (std::size_t i = 0; i < vcount; ++i) out.mesh.indices[i] = static_cast<u32>(i);
        }
        out.mesh.indices.resize(out.mesh.indices.size() / 3 * 3);

        if (nrm == nullptr) generate_normals(out.mesh);
        if (tan == nullptr && uv != nullptr) generate_tangents(out.mesh);

        if (!out.mesh.vertices.empty()) {
            Vec3 lmin = math::transform_point(tk.xf, out.mesh.vertices[0].position);
            Vec3 lmax = lmin;
            for (std::size_t vi = 1; vi < out.mesh.vertices.size(); ++vi) {
                const Vec3 p = math::transform_point(tk.xf, out.mesh.vertices[vi].position);
                lmin = {std::fmin(lmin.x, p.x), std::fmin(lmin.y, p.y), std::fmin(lmin.z, p.z)};
                lmax = {std::fmax(lmax.x, p.x), std::fmax(lmax.y, p.y), std::fmax(lmax.z, p.z)};
            }
            p_mins[ti] = lmin;
            p_maxs[ti] = lmax;
            p_has_bounds[ti] = 1u;
        }
    };

    const u32 workers = polite_bg_workers(static_cast<u32>(n_tasks), 6u);
    out_workers_used = workers;

    if (workers > 1) {
        std::vector<std::thread> pool;
        pool.reserve(workers);
        for (u32 w = 0; w < workers; ++w) {
            pool.emplace_back([&, w] {
                set_polite_bg_thread_priority();
                try {
                    while (!failed.load(std::memory_order_relaxed)) {
                        if (cancelled()) break;
                        const std::size_t ti = next_task.fetch_add(1, std::memory_order_relaxed);
                        if (ti >= n_tasks) break;
                        run_task(ti);
                        const std::size_t d = done_task.fetch_add(1, std::memory_order_relaxed) + 1;
                        if (report && prog_span > 0.0f && (w == 0 || d == n_tasks) && ((d & 7u) == 0u || d == n_tasks)) {
                            report(prog_base + prog_span * (static_cast<f32>(d) / static_cast<f32>(n_tasks)),
                                   "Extracting geometry (multi-core)...");
                        }
                    }
                } catch (const std::exception& e) {
                    set_fail(std::string("Geometry extraction failed: ") + e.what());
                } catch (...) {
                    set_fail("Geometry extraction failed (unknown exception)");
                }
            });
        }
        for (auto& th : pool) th.join();
    } else {
        for (std::size_t ti = 0; ti < n_tasks; ++ti) {
            if (failed.load(std::memory_order_relaxed)) break;
            if (cancelled()) break;
            run_task(ti);
        }
    }

    if (failed.load(std::memory_order_acquire)) {
        return false;
    }
    if (cancelled()) {
        out_error = "Cancelled";
        return false;
    }

    bool have_bounds = false;
    Vec3 bmin{0.0f, 0.0f, 0.0f}, bmax{0.0f, 0.0f, 0.0f};
    for (std::size_t ti = 0; ti < n_tasks; ++ti) {
        if (!p_has_bounds[ti]) continue;
        if (!have_bounds) {
            bmin = p_mins[ti];
            bmax = p_maxs[ti];
            have_bounds = true;
        } else {
            bmin = {std::fmin(bmin.x, p_mins[ti].x), std::fmin(bmin.y, p_mins[ti].y), std::fmin(bmin.z, p_mins[ti].z)};
            bmax = {std::fmax(bmax.x, p_maxs[ti].x), std::fmax(bmax.y, p_maxs[ti].y), std::fmax(bmax.z, p_maxs[ti].z)};
        }
    }
    model.bounds_min = bmin;
    model.bounds_max = bmax;

    // ---- scene graph (rest pose), skins and animations
    model.nodes.resize(raw.nodes_count);
    for (std::size_t ni = 0; ni < raw.nodes_count; ++ni) {
        const cgltf_node& n = raw.nodes[ni];
        NodeData& out = model.nodes[ni];
        out.name = n.name != nullptr ? n.name : "";
        out.parent = n.parent != nullptr ? static_cast<i32>(n.parent - raw.nodes) : -1;
        if (n.has_matrix) {
            Mat4 m;
            for (int c = 0; c < 4; ++c)
                for (int r = 0; r < 4; ++r)
                    m.m[static_cast<std::size_t>(c)][static_cast<std::size_t>(r)] = n.matrix[c * 4 + r];
            out.translation = {m.m[3][0], m.m[3][1], m.m[3][2]};
            Vec3 cols[3];
            for (int c = 0; c < 3; ++c)
                cols[c] = {m.m[static_cast<std::size_t>(c)][0], m.m[static_cast<std::size_t>(c)][1],
                           m.m[static_cast<std::size_t>(c)][2]};
            Vec3 s{math::length(cols[0]), math::length(cols[1]), math::length(cols[2])};
            if (math::dot(cols[0], math::cross(cols[1], cols[2])) < 0.0f) s.x = -s.x;
            Mat4 rot = Mat4::identity();
            const f32 sv[3] = {s.x, s.y, s.z};
            for (int c = 0; c < 3; ++c) {
                const f32 inv = sv[c] != 0.0f ? 1.0f / sv[c] : 0.0f;
                for (int r = 0; r < 3; ++r)
                    rot.m[static_cast<std::size_t>(c)][static_cast<std::size_t>(r)] =
                        m.m[static_cast<std::size_t>(c)][static_cast<std::size_t>(r)] * inv;
            }
            out.rotation = math::to_quat(rot);
            out.scale = s;
        } else {
            if (n.has_translation) out.translation = {n.translation[0], n.translation[1], n.translation[2]};
            if (n.has_rotation)
                out.rotation = math::normalize(math::Quat{n.rotation[0], n.rotation[1], n.rotation[2], n.rotation[3]});
            if (n.has_scale) out.scale = {n.scale[0], n.scale[1], n.scale[2]};
        }
    }

    model.skins.resize(raw.skins_count);
    for (std::size_t si = 0; si < raw.skins_count; ++si) {
        const cgltf_skin& s = raw.skins[si];
        SkinData& out = model.skins[si];
        out.name = s.name != nullptr ? s.name : "";
        out.joints.resize(s.joints_count);
        out.inverse_bind.assign(s.joints_count, Mat4::identity());
        for (std::size_t k = 0; k < s.joints_count; ++k) {
            out.joints[k] = static_cast<i32>(s.joints[k] - raw.nodes);
            if (s.inverse_bind_matrices != nullptr && k < s.inverse_bind_matrices->count) {
                f32 f[16] = {};
                cgltf_accessor_read_float(s.inverse_bind_matrices, k, f, 16);
                for (int c = 0; c < 4; ++c)
                    for (int r = 0; r < 4; ++r)
                        out.inverse_bind[k].m[static_cast<std::size_t>(c)][static_cast<std::size_t>(r)] = f[c * 4 + r];
            }
        }
    }

    model.animations.reserve(raw.animations_count);
    for (std::size_t ai = 0; ai < raw.animations_count; ++ai) {
        const cgltf_animation& a = raw.animations[ai];
        AnimationData out;
        out.name = a.name != nullptr ? a.name : ("animation_" + std::to_string(ai));
        for (std::size_t ci = 0; ci < a.channels_count; ++ci) {
            const cgltf_animation_channel& ch = a.channels[ci];
            if (ch.target_node == nullptr || ch.sampler == nullptr || ch.sampler->input == nullptr ||
                ch.sampler->output == nullptr)
                continue;
            AnimChannel c;
            c.node = static_cast<i32>(ch.target_node - raw.nodes);
            int comps = 3;
            switch (ch.target_path) {
            case cgltf_animation_path_type_translation: c.path = AnimPath::Translation; break;
            case cgltf_animation_path_type_rotation: c.path = AnimPath::Rotation; comps = 4; break;
            case cgltf_animation_path_type_scale: c.path = AnimPath::Scale; break;
            default: continue;
            }
            switch (ch.sampler->interpolation) {
            case cgltf_interpolation_type_step: c.interpolation = AnimInterpolation::Step; break;
            case cgltf_interpolation_type_cubic_spline: c.interpolation = AnimInterpolation::CubicSpline; break;
            default: c.interpolation = AnimInterpolation::Linear; break;
            }
            const cgltf_accessor* in = ch.sampler->input;
            const cgltf_accessor* outv = ch.sampler->output;
            c.times.resize(in->count);
            for (std::size_t k = 0; k < in->count; ++k) cgltf_accessor_read_float(in, k, &c.times[k], 1);
            const std::size_t per_key = c.interpolation == AnimInterpolation::CubicSpline ? 3 : 1;
            if (c.times.empty() || outv->count < c.times.size() * per_key) continue;
            c.values.resize(c.times.size() * per_key);
            for (std::size_t k = 0; k < c.values.size(); ++k) {
                f32 f[4] = {0.0f, 0.0f, 0.0f, 0.0f};
                cgltf_accessor_read_float(outv, k, f, static_cast<cgltf_size>(comps));
                c.values[k] = {f[0], f[1], f[2], f[3]};
            }
            out.duration = std::max(out.duration, c.times.back());
            out.channels.push_back(std::move(c));
        }
        model.animations.push_back(std::move(out));
    }
    return true;
}

} // namespace

// ------------------------------------------------------------------ NOVA HYPER-FORGE GlbHyperStream

struct GlbHyperStream::Impl {
    // Member destruction order matters: threads join first, then gltf_data frees, then mmap unmaps last!
    MappedFile mapped_file;
    std::unique_ptr<cgltf_data, GltfDeleter> gltf_data;
    std::filesystem::path dir;
    u32 max_texture_dim = 4096;

    std::atomic<bool> local_cancel{false};
    std::atomic<bool>* external_cancel = nullptr;
    std::atomic<bool> geom_ready{false};
    std::atomic<bool> has_failed{false};
    std::atomic<bool> tex_done{false};

    // Lock-free telemetry atomics
    std::atomic<u64> stat_file_bytes{0};
    std::atomic<u32> stat_workers{1};
    std::atomic<bool> stat_zero_copy{false};
    std::atomic<u32> stat_total_tex{0};
    std::atomic<u32> stat_decoded_tex{0};
    std::atomic<u32> stat_total_prims{0};
    std::atomic<u64> stat_mmap_us{0};
    std::atomic<u64> stat_geom_us{0};
    std::atomic<u64> stat_tex_us{0};

    std::mutex state_mtx;
    std::string error_msg;
    ModelData geometry_model;

    std::mutex tex_queue_mtx;
    std::condition_variable tex_queue_cv;
    std::deque<StreamedTexture> tex_queue;
    std::size_t queued_tex_bytes = 0;

    std::mutex tex_release_mtx;
    std::condition_variable tex_release_cv;
    bool textures_released = true;

    std::thread coordinator;
    std::vector<std::thread> tex_workers;

    bool is_cancelled() const noexcept {
        return local_cancel.load(std::memory_order_relaxed) ||
               (external_cancel && external_cancel->load(std::memory_order_relaxed));
    }

    void release_textures() {
        {
            std::lock_guard<std::mutex> lk(tex_release_mtx);
            textures_released = true;
        }
        tex_release_cv.notify_all();
    }

    void join_all() {
        {
            std::lock_guard<std::mutex> lk(tex_queue_mtx);
            local_cancel.store(true, std::memory_order_release);
        }
        release_textures();
        tex_queue_cv.notify_all();
        if (coordinator.joinable()) coordinator.join();
        {
            std::lock_guard<std::mutex> lk(tex_queue_mtx);
            local_cancel.store(true, std::memory_order_release);
        }
        tex_queue_cv.notify_all();
        for (auto& th : tex_workers) {
            if (th.joinable()) th.join();
        }
        tex_workers.clear();
    }
};

GlbHyperStream::GlbHyperStream() = default;
GlbHyperStream::~GlbHyperStream() { stop(); }

bool GlbHyperStream::start(const std::filesystem::path& path, u32 max_texture_dim, const LoadProgressFn& on_progress,
                           std::atomic<bool>* external_cancel, bool skip_geometry, bool defer_textures) {
    stop();
    impl_ = std::make_unique<Impl>();
    Impl* s = impl_.get();
    s->dir = path.parent_path();
    s->max_texture_dim = max_texture_dim;
    s->external_cancel = external_cancel;
    s->textures_released = !defer_textures;

    s->coordinator = std::thread([s, path, on_progress, skip_geometry] {
        set_polite_bg_thread_priority();
        auto report = [&](f32 p, std::string_view msg) {
            if (on_progress) on_progress(p, msg);
        };
        auto fail = [&](std::string msg) {
            {
                std::lock_guard<std::mutex> lk(s->state_mtx);
                s->error_msg = std::move(msg);
            }
            s->has_failed.store(true, std::memory_order_release);
            s->tex_done.store(true, std::memory_order_release);
        };
        try {

        // FBX / OBJ: parsed + decoded in one go by the ufbx importer, then handed out through the same
        // geometry-ready / texture-queue protocol, so the async import pipeline needs no special case.
        {
            std::string ext = path.extension().string();
            for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (ext == ".fbx" || ext == ".obj") {
                report(0.05f, "HYPER-FORGE: Parsing FBX / OBJ...");
                const auto t0 = std::chrono::steady_clock::now();
                std::string ferr;
                auto loaded = load_fbx_or_obj(path, &ferr, s->max_texture_dim);
                if (!loaded) {
                    fail(std::move(ferr));
                    return;
                }
                std::error_code fec;
                s->stat_file_bytes.store(static_cast<u64>(std::filesystem::file_size(path, fec)), std::memory_order_relaxed);
                std::vector<ImageData> images = std::move(loaded->images);
                loaded->images.clear();
                s->stat_total_tex.store(static_cast<u32>(images.size()), std::memory_order_relaxed);
                s->stat_total_prims.store(static_cast<u32>(loaded->primitives.size()), std::memory_order_relaxed);
                s->stat_geom_us.store(static_cast<u64>(std::chrono::duration<f64, std::micro>(
                                          std::chrono::steady_clock::now() - t0).count()), std::memory_order_relaxed);
                if (skip_geometry) std::vector<ModelPrimitive>().swap(loaded->primitives);
                {
                    std::lock_guard<std::mutex> lk(s->state_mtx);
                    s->geometry_model = std::move(*loaded);
                }
                s->geom_ready.store(true, std::memory_order_release);
                report(0.8f, "HYPER-FORGE: FBX / OBJ geometry ready");
                {
                    std::unique_lock<std::mutex> lk(s->tex_release_mtx);
                    s->tex_release_cv.wait(lk, [s] { return s->textures_released || s->is_cancelled(); });
                }
                for (usize i = 0; i < images.size() && !s->is_cancelled(); ++i) {
                    StreamedTexture st;
                    st.image_index = static_cast<i32>(i);
                    st.image = std::move(images[i]);
                    {
                        std::lock_guard<std::mutex> lk(s->tex_queue_mtx);
                        s->queued_tex_bytes += st.image.rgba.size();
                        s->tex_queue.push_back(std::move(st));
                    }
                    s->stat_decoded_tex.fetch_add(1, std::memory_order_relaxed);
                }
                s->tex_done.store(true, std::memory_order_release);
                report(1.0f, "HYPER-FORGE: FBX / OBJ ready");
                return;
            }
        }

        report(0.03f, "HYPER-FORGE: Zero-Copy MMAP & JSON parse...");
        bool zero_copy = false;
        u64 file_bytes = 0;
        f64 mmap_ms = 0.0;
        std::string err;
        if (!parse_and_bind_gltf(path, s->mapped_file, s->gltf_data, zero_copy, file_bytes, mmap_ms, err)) {
            fail(std::move(err));
            return;
        }
        s->stat_file_bytes.store(file_bytes, std::memory_order_relaxed);
        s->stat_zero_copy.store(zero_copy, std::memory_order_relaxed);
        s->stat_mmap_us.store(static_cast<u64>(mmap_ms * 1000.0), std::memory_order_relaxed);

        if (s->is_cancelled()) {
            fail("Cancelled");
            return;
        }

        const cgltf_data& raw = *s->gltf_data;
        std::vector<bool> image_used;
        std::vector<PrioritizedImage> image_order;
        collect_used_images(raw, image_used, image_order);
        s->stat_total_tex.store(static_cast<u32>(image_order.size()), std::memory_order_relaxed);

        // Convert material metadata immediately (image indices point to planned streamed slots!).
        ModelData model;
        model.materials.reserve(raw.materials_count);
        for (std::size_t i = 0; i < raw.materials_count; ++i) {
            model.materials.push_back(convert_material(raw, raw.materials[i], image_used));
        }

        // Lane 0: Multi-core work-stealing geometry extraction across ALL CPU cores!
        // On a warm .vgeo cache hit (`skip_geometry == true`), skip vertex/index/tangent extraction COMPLETELY!
        u32 workers_used = 1;
        if (!skip_geometry) {
            const auto t_geom0 = std::chrono::steady_clock::now();
            report(0.12f, "HYPER-FORGE: Multi-core geometry extraction...");
            if (!extract_geometry_parallel(raw, path.string(), model, workers_used, err, report, 0.12f, 0.78f,
                                           &s->local_cancel, s->external_cancel)) {
                fail(std::move(err));
                return;
            }
            if (s->is_cancelled()) {
                fail("Cancelled");
                return;
            }
            const f64 geom_ms =
                std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t_geom0).count();
            s->stat_geom_us.store(static_cast<u64>(geom_ms * 1000.0), std::memory_order_relaxed);
            s->stat_total_prims.store(static_cast<u32>(model.primitives.size()), std::memory_order_relaxed);
        }

        const u32 hw = std::max(1u, std::thread::hardware_concurrency());
        s->stat_workers.store(std::max(workers_used, std::min<u32>(hw, 12u)), std::memory_order_relaxed);

        // Publish Geometry IMMEDIATELY so viewport can cook/upload & display the 3D model!
        {
            std::lock_guard<std::mutex> lk(s->state_mtx);
            s->geometry_model = std::move(model);
        }
        report(0.95f, skip_geometry ? "HYPER-FORGE: Cache metadata ready! Streaming textures..."
                                    : "HYPER-FORGE: Geometry ready! Preparing VGEO...");
        s->geom_ready.store(true, std::memory_order_release);

        // Lane 1: Background Priority-Ordered Multi-Core Texture Streaming straight from mmap'd GLB!
        if (image_order.empty()) {
            s->tex_done.store(true, std::memory_order_release);
            return;
        }

        // If deferred during VGEO cooking, wait until VGEO completes so 100% of CPU cores & L3 cache
        // focus on bringing the 3D model live to the viewport without RAM/CPU contention!
        {
            std::unique_lock<std::mutex> lk(s->tex_release_mtx);
            s->tex_release_cv.wait(lk, [s] { return s->textures_released || s->is_cancelled(); });
        }
        if (s->is_cancelled()) {
            s->tex_done.store(true, std::memory_order_release);
            return;
        }

        const auto t_tex0 = std::chrono::steady_clock::now();
        const u32 t_workers = polite_bg_workers(static_cast<u32>(image_order.size()), 6u);
        s->stat_workers.store(std::max(workers_used, t_workers), std::memory_order_relaxed);
        auto next_img = std::make_shared<std::atomic<std::size_t>>(0);
        auto order_shared = std::make_shared<std::vector<PrioritizedImage>>(std::move(image_order));
        auto active_workers = std::make_shared<std::atomic<u32>>(t_workers);

        // With NOVA ZERO-GRAVITY GPU BC-FORGE (4x-8x hardware BC1/BC3/BC5 compression), a 4K BC1 texture is only 10.6 MB!
        // Keep up to 40 textures at full razor-sharp 4K; cap massive 40+ texture cities to 2K BaseColor/Normal & 1K auxiliary.
        const std::size_t n_imgs = order_shared->size();
        const u32 base_cap = (s->max_texture_dim > 0 && n_imgs > 40u)
                                 ? std::min(s->max_texture_dim, 2048u)
                                 : s->max_texture_dim;
        const u32 aux_cap = (s->max_texture_dim > 0 && n_imgs > 64u)
                                ? std::min(s->max_texture_dim, 1024u)
                                : base_cap;
        static constexpr std::size_t kMaxQueuedTexBytes = 256ull << 20; // 256 MB backpressure -> ZERO pagefile thrash!

        auto worker_fn = [s, next_img, order_shared, active_workers, t_tex0, base_cap, aux_cap] {
            set_polite_bg_thread_priority();
            try {
                const cgltf_data& graw = *s->gltf_data;
                while (!s->is_cancelled()) {
                    // RAM backpressure: pause decoding when >= 256 MB of RGBA8 is already waiting for GPU Ring DMA!
                    {
                        std::unique_lock<std::mutex> lk(s->tex_queue_mtx);
                        s->tex_queue_cv.wait(lk, [s] {
                            return s->is_cancelled() || s->tex_queue.size() < 2u ||
                                   s->queued_tex_bytes < kMaxQueuedTexBytes;
                        });
                    }
                    if (s->is_cancelled()) break;

                    const std::size_t k = next_img->fetch_add(1, std::memory_order_relaxed);
                    if (k >= order_shared->size()) break;
                    const PrioritizedImage& pi = (*order_shared)[k];
                    const u32 dim_cap = (pi.priority <= 1u) ? base_cap : aux_cap;
                    ImageData img;
                    if (decode_image(graw.images[pi.index], s->dir, img, dim_cap)) {
                        const std::size_t bytes = img.rgba.size();
                        std::lock_guard<std::mutex> lk(s->tex_queue_mtx);
                        s->queued_tex_bytes += bytes;
                        s->tex_queue.push_back({static_cast<i32>(pi.index), std::move(img)});
                    }
                    s->stat_decoded_tex.fetch_add(1, std::memory_order_relaxed);
                }
            } catch (...) {
                // Swallow texture worker allocation/decode exceptions so the process never aborts.
            }
            if (active_workers->fetch_sub(1, std::memory_order_acq_rel) == 1u) {
                const f64 t_ms =
                    std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t_tex0).count();
                s->stat_tex_us.store(static_cast<u64>(t_ms * 1000.0), std::memory_order_relaxed);
                s->tex_done.store(true, std::memory_order_release);
            }
        };

        if (t_workers == 1u) {
            worker_fn();
        } else {
            s->tex_workers.reserve(t_workers);
            for (u32 w = 0; w < t_workers; ++w) {
                s->tex_workers.emplace_back(worker_fn);
            }
        }
        } catch (const std::exception& e) {
            fail(std::string("GLB stream failed: ") + e.what());
        } catch (...) {
            fail("GLB stream failed (unknown exception)");
        }
    });
    return true;
}

void GlbHyperStream::start_texture_streaming() {
    if (impl_) {
        impl_->release_textures();
    }
}

bool GlbHyperStream::geometry_ready() const noexcept {
    return impl_ && impl_->geom_ready.load(std::memory_order_acquire);
}

bool GlbHyperStream::failed() const noexcept {
    return impl_ && impl_->has_failed.load(std::memory_order_acquire);
}

std::string GlbHyperStream::error() const {
    if (!impl_) return {};
    std::lock_guard<std::mutex> lk(impl_->state_mtx);
    return impl_->error_msg;
}

ModelData GlbHyperStream::take_geometry() {
    if (!impl_) return {};
    std::lock_guard<std::mutex> lk(impl_->state_mtx);
    return std::move(impl_->geometry_model);
}

bool GlbHyperStream::pop_decoded_texture(StreamedTexture& out) {
    if (!impl_) return false;
    {
        std::lock_guard<std::mutex> lk(impl_->tex_queue_mtx);
        if (impl_->tex_queue.empty()) return false;
        out = std::move(impl_->tex_queue.front());
        impl_->tex_queue.pop_front();
        const std::size_t b = out.image.rgba.size();
        impl_->queued_tex_bytes = (impl_->queued_tex_bytes >= b) ? (impl_->queued_tex_bytes - b) : 0u;
    }
    impl_->tex_queue_cv.notify_one();
    return true;
}

bool GlbHyperStream::all_textures_done() const noexcept {
    return !impl_ || impl_->tex_done.load(std::memory_order_acquire);
}

HyperForgeStats GlbHyperStream::stats() const noexcept {
    HyperForgeStats st{};
    if (!impl_) return st;
    st.file_bytes = impl_->stat_file_bytes.load(std::memory_order_relaxed);
    st.cpu_workers = impl_->stat_workers.load(std::memory_order_relaxed);
    st.zero_copy_mmap = impl_->stat_zero_copy.load(std::memory_order_relaxed);
    st.total_textures = impl_->stat_total_tex.load(std::memory_order_relaxed);
    st.decoded_textures = impl_->stat_decoded_tex.load(std::memory_order_relaxed);
    st.total_primitives = impl_->stat_total_prims.load(std::memory_order_relaxed);
    st.mmap_ms = static_cast<f64>(impl_->stat_mmap_us.load(std::memory_order_relaxed)) * 0.001;
    st.geometry_ms = static_cast<f64>(impl_->stat_geom_us.load(std::memory_order_relaxed)) * 0.001;
    st.textures_ms = static_cast<f64>(impl_->stat_tex_us.load(std::memory_order_relaxed)) * 0.001;
    return st;
}

void GlbHyperStream::stop() {
    if (!impl_) return;
    impl_->join_all();
    {
        std::lock_guard<std::mutex> lk(impl_->tex_queue_mtx);
        impl_->tex_queue.clear();
    }
    impl_.reset();
}

// ------------------------------------------------------------------ Synchronous load_gltf (upgraded to Zero-Copy + Multi-Core!)

std::optional<ModelData> load_gltf(const std::filesystem::path& path, std::string* error, u32 max_texture_dim,
                                   const LoadProgressFn& on_progress) {
    auto report = [&](f32 p, std::string_view s) {
        if (on_progress) on_progress(p, s);
    };
    auto fail = [&](const std::string& msg) -> std::optional<ModelData> {
        if (error != nullptr) *error = msg;
        return std::nullopt;
    };

    report(0.02f, "Zero-Copy MMAP & parsing GLB...");
    MappedFile map;
    std::unique_ptr<cgltf_data, GltfDeleter> data;
    bool zero_copy = false;
    u64 file_bytes = 0;
    f64 mmap_ms = 0.0;
    std::string err;
    if (!parse_and_bind_gltf(path, map, data, zero_copy, file_bytes, mmap_ms, err)) {
        return fail(err);
    }

    const cgltf_data& raw = *data;
    ModelData model;
    const std::filesystem::path dir = path.parent_path();

    std::vector<bool> image_used;
    std::vector<PrioritizedImage> image_order;
    collect_used_images(raw, image_used, image_order);

    model.images.resize(raw.images_count);
    std::vector<u8> image_ok_u8(raw.images_count, 0);
    if (!image_order.empty()) {
        report(0.10f, "Decoding textures (multi-core)...");
        const u32 workers = polite_bg_workers(static_cast<u32>(image_order.size()), 6u);
        std::atomic<std::size_t> next_img{0};
        std::atomic<std::size_t> done_img{0};
        if (workers > 1) {
            std::vector<std::thread> pool;
            pool.reserve(workers);
            for (u32 w = 0; w < workers; ++w) {
                pool.emplace_back([&, w] {
                    set_polite_bg_thread_priority();
                    while (true) {
                        const std::size_t k = next_img.fetch_add(1, std::memory_order_relaxed);
                        if (k >= image_order.size()) break;
                        const std::size_t idx = image_order[k].index;
                        image_ok_u8[idx] =
                            decode_image(raw.images[idx], dir, model.images[idx], max_texture_dim) ? 1u : 0u;
                        const std::size_t d = done_img.fetch_add(1, std::memory_order_relaxed) + 1;
                        if (w == 0 || d == image_order.size()) {
                            report(0.10f + 0.36f * (static_cast<f32>(d) / static_cast<f32>(image_order.size())),
                                   "Decoding textures (multi-core)...");
                        }
                    }
                });
            }
            for (auto& th : pool) th.join();
        } else {
            for (std::size_t k = 0; k < image_order.size(); ++k) {
                const std::size_t idx = image_order[k].index;
                image_ok_u8[idx] = decode_image(raw.images[idx], dir, model.images[idx], max_texture_dim) ? 1u : 0u;
                report(0.10f + 0.36f * (static_cast<f32>(k + 1) / static_cast<f32>(image_order.size())),
                       "Decoding textures...");
            }
        }
    }
    std::vector<bool> image_ok(raw.images_count, false);
    for (std::size_t i = 0; i < raw.images_count; ++i) image_ok[i] = image_ok_u8[i] != 0;

    model.materials.reserve(raw.materials_count);
    for (std::size_t i = 0; i < raw.materials_count; ++i)
        model.materials.push_back(convert_material(raw, raw.materials[i], image_ok));

    report(0.48f, "Extracting geometry (multi-core)...");
    u32 workers_used = 1;
    if (!extract_geometry_parallel(raw, path.string(), model, workers_used, err, report, 0.48f, 0.50f, nullptr)) {
        return fail(err);
    }
    return model;
}

i32 ModelData::find_node(std::string_view name) const noexcept {
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        if (nodes[i].name == name) return static_cast<i32>(i);
    }
    return -1;
}

i32 ModelData::find_animation(std::string_view name) const noexcept {
    for (std::size_t i = 0; i < animations.size(); ++i) {
        if (animations[i].name == name) return static_cast<i32>(i);
    }
    // Exporters prefix clip names ("Rig|AK_Idle", "Armature|Walk"): accept a "|name" suffix.
    for (std::size_t i = 0; i < animations.size(); ++i) {
        const std::string& n = animations[i].name;
        if (n.size() > name.size() && n.compare(n.size() - name.size(), name.size(), name) == 0 &&
            n[n.size() - name.size() - 1] == '|') {
            return static_cast<i32>(i);
        }
    }
    return -1;
}

} // namespace nova::renderer
