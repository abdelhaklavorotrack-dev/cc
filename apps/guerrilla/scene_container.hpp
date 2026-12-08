#pragma once
// ============================================================================
// NOVA Scene Container (.nscene) - the engine's own scene file format.
//
//   magic "NOVASCN1" | u32 version | u32 chunk_count | chunks...
//   chunk: u32 tag | u64 size | u32 crc32 | bytes
//
// - Binary, chunked and self-checking (CRC32 per chunk): a damaged chunk is detected, never half-loaded.
// - Crash-safe save: write <file>.tmp -> flush -> keep the previous file as <file>.bak -> atomic rename.
//   If a save is interrupted the old scene is still intact; if the main file is ever damaged, loading falls
//   back to the .bak automatically.
// - Forward compatible: unknown chunk tags are skipped, so newer engines can add data without breaking
//   older scenes (and vice versa).
// - Editable meshes (modelled / retopologised / converted) are stored in binary in the PMSH chunk, so mesh
//   edits survive a save + reload.
// ============================================================================

#include "nova/core/fs_atomic.hpp"
#include "nova/core/types.hpp"
#include "nova/math/math.hpp"
#include "nova/renderer/poly_mesh.hpp"

#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <unordered_map>
#include <vector>

namespace guerrilla::scnio {

using nova::u8;
using nova::u32;
using nova::u64;
using nova::f32;
using nova::usize;

constexpr u32 make_tag(char a, char b, char c, char d) noexcept {
    return static_cast<u32>(static_cast<u8>(a)) | (static_cast<u32>(static_cast<u8>(b)) << 8) |
           (static_cast<u32>(static_cast<u8>(c)) << 16) | (static_cast<u32>(static_cast<u8>(d)) << 24);
}
inline constexpr u32 kTagSceneGraph = make_tag('S', 'C', 'N', 'T'); // scene graph / settings (versioned record text)
inline constexpr u32 kTagPolyMeshes = make_tag('P', 'M', 'S', 'H'); // editable meshes (binary)
inline constexpr u32 kTagInfo       = make_tag('I', 'N', 'F', 'O'); // engine + save time
inline constexpr u32 kTagEntities   = make_tag('E', 'N', 'T', 'X'); // every entity field, binary key/value records
inline constexpr u32 kTagSettings   = make_tag('S', 'E', 'T', 'X'); // sky, grade, render, lens (key/value record)
inline constexpr u32 kTagTerrains   = make_tag('T', 'E', 'R', 'R'); // sculpted terrain heightfields + splatmaps (binary)
inline constexpr u32 kTagPolyGuids  = make_tag('P', 'M', 'G', 'D'); // u32 n + u64 entity GUID per PMSH record (same order)
inline constexpr char kMagic[8] = {'N', 'O', 'V', 'A', 'S', 'C', 'N', '1'};
inline constexpr u32 kVersion = 1;

inline u32 crc32(const u8* data, usize n) noexcept {
    static const std::array<u32, 256> table = [] {
        std::array<u32, 256> t{};
        for (u32 i = 0; i < 256; ++i) {
            u32 c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            t[i] = c;
        }
        return t;
    }();
    u32 c = 0xFFFFFFFFu;
    for (usize i = 0; i < n; ++i) c = table[(c ^ data[i]) & 0xFFu] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

// ---- little-endian byte writer / reader
struct Writer {
    std::vector<u8> buf;
    void raw(const void* p, usize n) {
        const u8* b = static_cast<const u8*>(p);
        buf.insert(buf.end(), b, b + n);
    }
    void u8v(u8 v) { buf.push_back(v); }
    void u32v(u32 v) { raw(&v, 4); }
    void u64v(u64 v) { raw(&v, 8); }
    void f32v(f32 v) { raw(&v, 4); }
    void str(std::string_view s) { u32v(static_cast<u32>(s.size())); raw(s.data(), s.size()); }
    void vec2(const nova::math::Vec2& v) { f32v(v.x); f32v(v.y); }
    void vec3(const nova::math::Vec3& v) { f32v(v.x); f32v(v.y); f32v(v.z); }
    void vec4(const nova::math::Vec4& v) { f32v(v.x); f32v(v.y); f32v(v.z); f32v(v.w); }
};

struct Reader {
    const u8* p = nullptr;
    usize n = 0;
    usize at = 0;
    bool ok = true;
    bool take(void* out, usize k) {
        if (!ok || at + k > n) { ok = false; return false; }
        std::memcpy(out, p + at, k);
        at += k;
        return true;
    }
    u8 u8v() { u8 v = 0; take(&v, 1); return v; }
    u32 u32v() { u32 v = 0; take(&v, 4); return v; }
    u64 u64v() { u64 v = 0; take(&v, 8); return v; }
    f32 f32v() { f32 v = 0; take(&v, 4); return v; }
    std::string str() {
        const u32 len = u32v();
        if (!ok || at + len > n || len > (64u << 20)) { ok = false; return {}; }
        std::string s(reinterpret_cast<const char*>(p + at), len);
        at += len;
        return s;
    }
    nova::math::Vec2 vec2() { const f32 x = f32v(); const f32 y = f32v(); return {x, y}; }
    nova::math::Vec3 vec3() { const f32 x = f32v(); const f32 y = f32v(); const f32 z = f32v(); return {x, y, z}; }
    nova::math::Vec4 vec4() { const f32 x = f32v(); const f32 y = f32v(); const f32 z = f32v(); const f32 w = f32v(); return {x, y, z, w}; }
    // guard against absurd counts in a damaged file before allocating
    bool count_ok(u32 c, usize min_bytes_each) const { return ok && static_cast<u64>(c) * min_bytes_each <= (n - at); }
};

struct Chunk {
    u32 tag = 0;
    std::vector<u8> data;
};

// ---- Self-describing key/value records: every field is stored as (name, type, value).
// Adding a field = one line in the visitor list; removed / renamed fields are simply ignored on load and
// missing ones keep their default, so old and new scenes always load.
enum : u8 { kF32 = 1, kI32 = 2, kU64 = 3, kBool = 4, kStr = 5, kV2 = 6, kV3 = 7, kV4 = 8 };

struct RecordWriter {
    Writer body;
    u32 count = 0;
    void key(std::string_view k, u8 type) { body.str(k); body.u8v(type); ++count; }
    void put(std::string_view k, f32 v) { key(k, kF32); body.f32v(v); }
    void put(std::string_view k, int v) { key(k, kI32); u32 u; std::memcpy(&u, &v, 4); body.u32v(u); }
    void put(std::string_view k, u32 v) { key(k, kU64); body.u64v(v); }
    void put(std::string_view k, u64 v) { key(k, kU64); body.u64v(v); }
    void put(std::string_view k, bool v) { key(k, kBool); body.u8v(v ? 1 : 0); }
    void put(std::string_view k, const std::string& v) { key(k, kStr); body.str(v); }
    void put(std::string_view k, const nova::math::Vec2& v) { key(k, kV2); body.vec2(v); }
    void put(std::string_view k, const nova::math::Vec3& v) { key(k, kV3); body.vec3(v); }
    void put(std::string_view k, const nova::math::Vec4& v) { key(k, kV4); body.vec4(v); }
    template <class E> requires std::is_enum_v<E>
    void put(std::string_view k, E v) { put(k, static_cast<int>(v)); }
    void finish_into(Writer& out) const { out.u32v(count); out.raw(body.buf.data(), body.buf.size()); }
};

struct RecordReader {
    struct Field { u8 type = 0; usize at = 0; };
    const u8* base = nullptr;
    std::unordered_map<std::string, Field> fields;
    // Parses one record from `r` (records are stored back to back in a chunk).
    bool parse(Reader& r) {
        fields.clear();
        base = r.p;
        const u32 n = r.u32v();
        if (!r.count_ok(n, 6)) return false;
        for (u32 i = 0; i < n && r.ok; ++i) {
            std::string k = r.str();
            const u8 t = r.u8v();
            const usize at = r.at;
            switch (t) {
                case kF32: case kI32: r.at += 4; break;
                case kU64: r.at += 8; break;
                case kBool: r.at += 1; break;
                case kStr: { const u32 len = r.u32v(); r.at += len; break; }
                case kV2: r.at += 8; break;
                case kV3: r.at += 12; break;
                case kV4: r.at += 16; break;
                default: r.ok = false; break; // unknown type: stop safely
            }
            if (r.at > r.n) r.ok = false;
            if (r.ok) fields[std::move(k)] = Field{t, at};
        }
        return r.ok;
    }
    [[nodiscard]] const Field* find(std::string_view k, u8 type) const {
        const auto it = fields.find(std::string(k));
        return (it != fields.end() && it->second.type == type) ? &it->second : nullptr;
    }
    template <class T> void rd(const Field* f, T& out) const { std::memcpy(&out, base + f->at, sizeof(T)); }
    bool get(std::string_view k, f32& v) const { if (auto* f = find(k, kF32)) { rd(f, v); return true; } return false; }
    bool get(std::string_view k, int& v) const { if (auto* f = find(k, kI32)) { rd(f, v); return true; } return false; }
    bool get(std::string_view k, u64& v) const { if (auto* f = find(k, kU64)) { rd(f, v); return true; } return false; }
    bool get(std::string_view k, u32& v) const { u64 t = 0; if (get(k, t)) { v = static_cast<u32>(t); return true; } return false; }
    bool get(std::string_view k, bool& v) const { if (auto* f = find(k, kBool)) { v = base[f->at] != 0; return true; } return false; }
    bool get(std::string_view k, std::string& v) const {
        if (auto* f = find(k, kStr)) { u32 len = 0; std::memcpy(&len, base + f->at, 4);
            v.assign(reinterpret_cast<const char*>(base + f->at + 4), len); return true; }
        return false;
    }
    void rdf(const Field* f, f32* out, int n) const { std::memcpy(out, base + f->at, sizeof(f32) * static_cast<usize>(n)); }
    bool get(std::string_view k, nova::math::Vec2& v) const { if (auto* f = find(k, kV2)) { f32 a[2]; rdf(f, a, 2); v = {a[0], a[1]}; return true; } return false; }
    bool get(std::string_view k, nova::math::Vec3& v) const { if (auto* f = find(k, kV3)) { f32 a[3]; rdf(f, a, 3); v = {a[0], a[1], a[2]}; return true; } return false; }
    bool get(std::string_view k, nova::math::Vec4& v) const { if (auto* f = find(k, kV4)) { f32 a[4]; rdf(f, a, 4); v = {a[0], a[1], a[2], a[3]}; return true; } return false; }
    template <class E> requires std::is_enum_v<E>
    bool get(std::string_view k, E& v) const { int t = 0; if (get(k, t)) { v = static_cast<E>(t); return true; } return false; }
};

// One visitor list serves both directions: io("key", field) writes when saving and assigns when loading.
struct KvIO {
    RecordWriter* w = nullptr;
    const RecordReader* r = nullptr;
    template <class T> void operator()(std::string_view k, T& v) {
        if (w) w->put(k, v);
        else if (r) (void)r->get(k, v);
    }
};

// ---- editable mesh (de)serialisation
inline void write_poly_mesh(Writer& w, const nova::renderer::PolyMesh& m) {
    w.u32v(static_cast<u32>(m.vertices.size()));
    for (const auto& v : m.vertices) w.vec3(v);
    w.u32v(static_cast<u32>(m.faces.size()));
    for (const auto& f : m.faces) {
        w.u32v(f.material_slot);
        w.u32v(static_cast<u32>(f.verts.size()));
        for (u32 vi : f.verts) w.u32v(vi);
        const bool uv = f.has_uvs();
        w.u8v(uv ? 1 : 0);
        if (uv) for (const auto& t : f.uvs) w.vec2(t);
    }
    w.u8v(m.smooth_shading ? 1 : 0);
    w.f32v(m.auto_smooth_angle_deg);
    w.u8v(m.weighted_normals ? 1 : 0);
    w.u32v(m.subdivision_levels);
    w.u32v(static_cast<u32>(m.sharp_edges.size()));
    for (const auto& e : m.sharp_edges) { w.u32v(e.a); w.u32v(e.b); }
}

inline bool read_poly_mesh(Reader& r, nova::renderer::PolyMesh& m) {
    m = {};
    const u32 nv = r.u32v();
    if (!r.count_ok(nv, 12)) return false;
    m.vertices.resize(nv);
    for (auto& v : m.vertices) v = r.vec3();
    const u32 nf = r.u32v();
    if (!r.count_ok(nf, 9)) return false;
    m.faces.resize(nf);
    for (auto& f : m.faces) {
        f.material_slot = r.u32v();
        const u32 k = r.u32v();
        if (!r.count_ok(k, 4)) return false;
        f.verts.resize(k);
        for (auto& vi : f.verts) {
            vi = r.u32v();
            if (vi >= nv) return false; // corrupt index
        }
        if (r.u8v() != 0) {
            f.uvs.resize(k);
            for (auto& t : f.uvs) t = r.vec2();
        }
    }
    m.smooth_shading = r.u8v() != 0;
    m.auto_smooth_angle_deg = r.f32v();
    m.weighted_normals = r.u8v() != 0;
    m.subdivision_levels = r.u32v();
    const u32 ns = r.u32v();
    if (!r.count_ok(ns, 8)) return false;
    m.sharp_edges.resize(ns);
    for (auto& e : m.sharp_edges) { e.a = r.u32v(); e.b = r.u32v(); }
    return r.ok;
}

// ---- file level
[[nodiscard]] inline bool is_container(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    char m[8]{};
    if (!f.read(m, 8)) return false;
    return std::memcmp(m, kMagic, 8) == 0;
}

// Crash-safe write: tmp -> flush -> previous file becomes .bak -> rename tmp over the target.
[[nodiscard]] inline bool write_file_atomic(const std::filesystem::path& path, const std::vector<Chunk>& chunks,
                                            std::string& err) {
    Writer w;
    w.raw(kMagic, 8);
    w.u32v(kVersion);
    w.u32v(static_cast<u32>(chunks.size()));
    for (const auto& c : chunks) {
        w.u32v(c.tag);
        w.u64v(static_cast<u64>(c.data.size()));
        w.u32v(crc32(c.data.data(), c.data.size()));
        w.raw(c.data.data(), c.data.size());
    }
    auto r = ::nova::core::write_file_atomic(path, std::as_bytes(std::span<const u8>(w.buf)),
                                             ::nova::core::AtomicWriteOptions{.keep_backup = true});
    if (!r) err = r.error().describe();
    return r.has_value();
}

[[nodiscard]] inline bool read_file_once(const std::filesystem::path& path, std::vector<Chunk>& out, std::string& err) {
    out.clear();
    std::ifstream f(path, std::ios::binary);
    if (!f) { err = "cannot open"; return false; }
    std::vector<u8> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    Reader r{bytes.data(), bytes.size()};
    char m[8]{};
    r.take(m, 8);
    if (!r.ok || std::memcmp(m, kMagic, 8) != 0) { err = "not a NOVA scene"; return false; }
    const u32 ver = r.u32v();
    if (ver > kVersion) { err = "scene was saved by a newer engine"; return false; }
    const u32 count = r.u32v();
    if (!r.count_ok(count, 16)) { err = "damaged header"; return false; }
    for (u32 i = 0; i < count; ++i) {
        Chunk c;
        c.tag = r.u32v();
        const u64 size = r.u64v();
        const u32 crc = r.u32v();
        if (!r.ok || size > r.n - r.at) { err = "truncated file"; return false; }
        c.data.assign(r.p + r.at, r.p + r.at + size);
        r.at += static_cast<usize>(size);
        if (crc32(c.data.data(), c.data.size()) != crc) { err = "checksum mismatch (damaged file)"; return false; }
        out.push_back(std::move(c));
    }
    return true;
}

// Reads the scene; if it is damaged, transparently falls back to the .bak written by the previous save.
[[nodiscard]] inline bool read_file(const std::filesystem::path& path, std::vector<Chunk>& out, std::string& err,
                                    bool& used_backup) {
    used_backup = false;
    if (read_file_once(path, out, err)) return true;
    std::filesystem::path bak = path;
    bak += ".bak";
    std::string err2;
    std::error_code ec;
    if (std::filesystem::exists(bak, ec) && read_file_once(bak, out, err2)) {
        used_backup = true;
        return true;
    }
    return false;
}

[[nodiscard]] inline const Chunk* find_chunk(const std::vector<Chunk>& chunks, u32 tag) {
    for (const auto& c : chunks) if (c.tag == tag) return &c;
    return nullptr;
}

} // namespace guerrilla::scnio
