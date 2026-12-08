#include "nova/renderer/mesh_cache.hpp"

#include <zstd.h>

#include <algorithm>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <mutex>

namespace nova::renderer::meshcache {

namespace {

constexpr u32 kMagic = 0x48534D4Eu; // 'NMSH'
constexpr u32 kVersion = 1u;
constexpr u32 kMaxLevels = 16u;

struct Header {
    u32 magic = kMagic;
    u32 version = kVersion;
    u32 levels = 0;          // 1 + LOD count
    u32 vertex_size = sizeof(Vertex);
    u64 raw_bytes = 0;       // decompressed payload
    u64 compressed_bytes = 0;
    u64 checksum = 0;        // FNV-1a 64 of the compressed payload
};

struct LevelInfo {
    u32 vertex_count = 0;
    u32 index_count = 0;
    f32 geometric_error = 0.0f;
    u32 pad = 0;
};

u64 fnv64(const u8* p, usize n) noexcept {
    u64 h = 0xcbf29ce484222325ull;
    for (usize i = 0; i < n; ++i) {
        h ^= p[i];
        h *= 0x100000001b3ull;
    }
    return h;
}

void mix(u64& h, const void* data, usize n) noexcept {
    // FNV over 8-byte words (fast enough for multi-MB meshes; called once per upload).
    const auto* p = static_cast<const u8*>(data);
    usize i = 0;
    for (; i + 8u <= n; i += 8u) {
        u64 w = 0;
        std::memcpy(&w, p + i, 8u);
        h ^= w;
        h *= 0x100000001b3ull;
        h ^= h >> 29;
    }
    for (; i < n; ++i) {
        h ^= p[i];
        h *= 0x100000001b3ull;
    }
}

} // namespace

u64 content_hash(const MeshData& lod0, std::span<const MeshLod> lods) noexcept {
    u64 h = 0xcbf29ce484222325ull;
    const u64 counts[2] = {lod0.vertices.size(), lod0.indices.size()};
    mix(h, counts, sizeof(counts));
    mix(h, lod0.vertices.data(), lod0.vertices.size() * sizeof(Vertex));
    mix(h, lod0.indices.data(), lod0.indices.size() * sizeof(u32));
    for (const MeshLod& l : lods) {
        const u64 c[2] = {l.mesh.vertices.size(), l.mesh.indices.size()};
        mix(h, c, sizeof(c));
        mix(h, &l.geometric_error, sizeof(l.geometric_error));
        mix(h, l.mesh.vertices.data(), l.mesh.vertices.size() * sizeof(Vertex));
        mix(h, l.mesh.indices.data(), l.mesh.indices.size() * sizeof(u32));
    }
    return h == 0 ? 1u : h;
}

const std::filesystem::path& cache_dir() {
    static std::once_flag once;
    static std::filesystem::path dir;
    std::call_once(once, [] {
#if defined(_WIN32)
        if (const char* appdata = std::getenv("LOCALAPPDATA"); appdata && *appdata) {
            dir = std::filesystem::path(appdata) / "NOVA-LuminaRT" / "mesh_cache_v1";
        }
#endif
        if (dir.empty()) {
            std::error_code ec;
            dir = std::filesystem::temp_directory_path(ec) / "NOVA-LuminaRT" / "mesh_cache_v1";
        }
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
    });
    return dir;
}

std::filesystem::path path_for(u64 hash) {
    char name[32];
    std::snprintf(name, sizeof(name), "%016llx.nmesh", static_cast<unsigned long long>(hash));
    return cache_dir() / name;
}

bool write(const std::filesystem::path& path, const MeshData& lod0, std::span<const MeshLod> lods, int zstd_level) {
    const usize levels = 1u + lods.size();
    if (levels > kMaxLevels || lod0.vertices.empty() || lod0.indices.empty()) return false;
    std::vector<LevelInfo> table(levels);
    usize raw = 0;
    for (usize i = 0; i < levels; ++i) {
        const MeshData& m = i == 0 ? lod0 : lods[i - 1].mesh;
        table[i].vertex_count = static_cast<u32>(m.vertices.size());
        table[i].index_count = static_cast<u32>(m.indices.size());
        table[i].geometric_error = i == 0 ? 0.0f : lods[i - 1].geometric_error;
        raw += m.vertices.size() * sizeof(Vertex) + m.indices.size() * sizeof(u32);
    }
    std::vector<u8> payload(raw);
    usize off = 0;
    for (usize i = 0; i < levels; ++i) {
        const MeshData& m = i == 0 ? lod0 : lods[i - 1].mesh;
        const usize vb = m.vertices.size() * sizeof(Vertex), ib = m.indices.size() * sizeof(u32);
        if (vb) std::memcpy(payload.data() + off, m.vertices.data(), vb);
        off += vb;
        if (ib) std::memcpy(payload.data() + off, m.indices.data(), ib);
        off += ib;
    }
    std::vector<u8> comp(ZSTD_compressBound(raw));
    const usize cn = ZSTD_compress(comp.data(), comp.size(), payload.data(), raw, std::clamp(zstd_level, 1, 19));
    if (ZSTD_isError(cn)) return false;
    comp.resize(cn);

    Header h;
    h.levels = static_cast<u32>(levels);
    h.raw_bytes = raw;
    h.compressed_bytes = cn;
    h.checksum = fnv64(comp.data(), cn);

    const std::filesystem::path tmp = path.string() + ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return false;
        f.write(reinterpret_cast<const char*>(&h), sizeof(h));
        f.write(reinterpret_cast<const char*>(table.data()), static_cast<std::streamsize>(table.size() * sizeof(LevelInfo)));
        f.write(reinterpret_cast<const char*>(comp.data()), static_cast<std::streamsize>(comp.size()));
        if (!f) {
            f.close();
            std::error_code ec;
            std::filesystem::remove(tmp, ec);
            return false;
        }
    }
    std::error_code ec;
    std::filesystem::rename(tmp, path, ec);
    if (ec) {
        // Another writer may have produced the same content-addressed file first: that one is just as good.
        std::filesystem::remove(tmp, ec);
        return std::filesystem::exists(path, ec);
    }
    return true;
}

bool read(const std::filesystem::path& path, MeshData& lod0, std::vector<MeshLod>& lods) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) return false;
    const std::streamoff size = f.tellg();
    if (size < static_cast<std::streamoff>(sizeof(Header))) return false;
    f.seekg(0, std::ios::beg);
    Header h;
    f.read(reinterpret_cast<char*>(&h), sizeof(h));
    if (!f || h.magic != kMagic || h.version != kVersion || h.vertex_size != sizeof(Vertex) || h.levels == 0 ||
        h.levels > kMaxLevels || h.raw_bytes == 0 || h.raw_bytes > (4ull << 30) || h.compressed_bytes == 0) {
        return false;
    }
    std::vector<LevelInfo> table(h.levels);
    f.read(reinterpret_cast<char*>(table.data()), static_cast<std::streamsize>(table.size() * sizeof(LevelInfo)));
    const u64 expect = sizeof(Header) + table.size() * sizeof(LevelInfo) + h.compressed_bytes;
    if (!f || static_cast<u64>(size) != expect) return false;
    u64 raw = 0;
    for (const LevelInfo& l : table) {
        if (l.vertex_count == 0 || l.index_count == 0 || l.index_count % 3u != 0u) return false;
        raw += static_cast<u64>(l.vertex_count) * sizeof(Vertex) + static_cast<u64>(l.index_count) * sizeof(u32);
    }
    if (raw != h.raw_bytes) return false;
    std::vector<u8> comp(static_cast<usize>(h.compressed_bytes));
    f.read(reinterpret_cast<char*>(comp.data()), static_cast<std::streamsize>(comp.size()));
    if (!f || fnv64(comp.data(), comp.size()) != h.checksum) return false;
    std::vector<u8> payload(static_cast<usize>(raw));
    const usize dn = ZSTD_decompress(payload.data(), payload.size(), comp.data(), comp.size());
    if (ZSTD_isError(dn) || dn != payload.size()) return false;

    lods.clear();
    lods.resize(table.size() - 1u);
    usize off = 0;
    for (usize i = 0; i < table.size(); ++i) {
        MeshData& m = i == 0 ? lod0 : lods[i - 1].mesh;
        m.vertices.resize(table[i].vertex_count);
        m.indices.resize(table[i].index_count);
        const usize vb = m.vertices.size() * sizeof(Vertex), ib = m.indices.size() * sizeof(u32);
        std::memcpy(m.vertices.data(), payload.data() + off, vb);
        off += vb;
        std::memcpy(m.indices.data(), payload.data() + off, ib);
        off += ib;
        for (u32 idx : m.indices) {
            if (idx >= table[i].vertex_count) return false; // corrupt: never hand out-of-range indices to the GPU
        }
        if (i > 0) lods[i - 1].geometric_error = table[i].geometric_error;
    }
    return true;
}

} // namespace nova::renderer::meshcache
