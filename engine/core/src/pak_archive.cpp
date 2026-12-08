#include "nova/core/pak_archive.hpp"

#include <zstd.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <fstream>

namespace nova::pak {

namespace {

constexpr u32 kPakMagic = 0x4B41504Eu; // "NPAK"
constexpr u32 kPakVersion = 1u;
constexpr u32 kFlagZstd = 1u << 0u;

struct PakHeader {
    u32 magic = kPakMagic;
    u32 version = kPakVersion;
    u64 entry_count = 0;
    u64 toc_offset = 0;
    u64 total_raw_bytes = 0;
    u64 total_packed_bytes = 0;
};

u64 fnv1a64(const u8* data, usize len) noexcept {
    u64 h = 14695981039346656037ull;
    for (usize i = 0; i < len; ++i) {
        h ^= static_cast<u64>(data[i]);
        h *= 1099511628211ull;
    }
    return h;
}

bool is_precompressed_ext(const std::filesystem::path& p) {
    std::string ext = p.extension().string();
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return ext == ".ntex" || ext == ".jpg" || ext == ".jpeg" || ext == ".png" ||
           ext == ".mp4" || ext == ".ogg" || ext == ".zip" || ext == ".zst";
}

} // namespace

std::string PakArchive::normalize_key(std::string_view p) {
    std::string s;
    s.reserve(p.size());
    for (char c : p) {
        if (c == '\\') s.push_back('/');
        else s.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    while (!s.empty() && s.front() == '/') s.erase(s.begin());
    if (s.rfind("./", 0) == 0) s.erase(0, 2);
    return s;
}

Result<void> PakArchive::mount(const std::filesystem::path& pak_path) {
    std::lock_guard lock(mutex_);
    mounted_ = false;
    toc_.clear();
    total_raw_bytes_ = 0;
    total_packed_bytes_ = 0;
    const std::string ctx = pak_path.string();

    std::error_code ec;
    if (!std::filesystem::exists(pak_path, ec)) {
        return fail(Errc::NotFound, "no .npak archive at this path", ctx);
    }
    std::ifstream in(pak_path, std::ios::binary);
    if (!in.is_open()) {
        return fail(Errc::Io, "could not open .npak archive", ctx);
    }

    PakHeader hdr{};
    in.read(reinterpret_cast<char*>(&hdr), sizeof(hdr));
    if (!in.good() || hdr.magic != kPakMagic) {
        return fail(Errc::Parse, "invalid .npak header", ctx);
    }
    if (hdr.version != kPakVersion) {
        return fail(Errc::Version, "unsupported .npak version " + std::to_string(hdr.version), ctx);
    }

    in.seekg(static_cast<std::streamoff>(hdr.toc_offset), std::ios::beg);
    if (!in.good()) {
        return fail(Errc::Parse, "corrupt .npak TOC offset", ctx);
    }

    toc_.reserve(static_cast<usize>(hdr.entry_count));
    for (u64 i = 0; i < hdr.entry_count; ++i) {
        u32 path_len = 0;
        in.read(reinterpret_cast<char*>(&path_len), sizeof(path_len));
        if (!in.good() || path_len == 0 || path_len > 4096u) {
            toc_.clear();
            return fail(Errc::Parse, "corrupt .npak entry path length", ctx + " entry " + std::to_string(i));
        }
        std::string rel(path_len, '\0');
        in.read(rel.data(), static_cast<std::streamsize>(path_len));

        PakEntryInfo e{};
        e.rel_path = rel;
        in.read(reinterpret_cast<char*>(&e.offset), sizeof(e.offset));
        in.read(reinterpret_cast<char*>(&e.compressed_size), sizeof(e.compressed_size));
        in.read(reinterpret_cast<char*>(&e.raw_size), sizeof(e.raw_size));
        in.read(reinterpret_cast<char*>(&e.hash64), sizeof(e.hash64));
        in.read(reinterpret_cast<char*>(&e.flags), sizeof(e.flags));
        if (!in.good()) {
            toc_.clear();
            return fail(Errc::Parse, "truncated .npak TOC", ctx + " entry " + std::to_string(i));
        }
        toc_.emplace(normalize_key(rel), std::move(e));
    }

    path_ = pak_path;
    total_raw_bytes_ = hdr.total_raw_bytes;
    total_packed_bytes_ = hdr.total_packed_bytes;
    mounted_ = true;
    return {};
}

bool PakArchive::mount(const std::filesystem::path& pak_path, std::string* out_err) {
    auto r = mount(pak_path);
    if (!r && out_err) *out_err = r.error().describe();
    return r.has_value();
}

void PakArchive::unmount() {
    std::lock_guard lock(mutex_);
    mounted_ = false;
    path_.clear();
    toc_.clear();
    total_raw_bytes_ = 0;
    total_packed_bytes_ = 0;
}

bool PakArchive::is_mounted() const noexcept {
    std::lock_guard lock(mutex_);
    return mounted_;
}

std::filesystem::path PakArchive::mounted_path() const {
    std::lock_guard lock(mutex_);
    return path_;
}

usize PakArchive::entry_count() const noexcept {
    std::lock_guard lock(mutex_);
    return toc_.size();
}

bool PakArchive::exists(std::string_view rel_path) const {
    std::lock_guard lock(mutex_);
    return mounted_ && toc_.contains(normalize_key(rel_path));
}

Result<std::vector<u8>> PakArchive::read_file(std::string_view rel_path) const {
    PakEntryInfo e{};
    std::filesystem::path p;
    const std::string key = normalize_key(rel_path);
    {
        std::lock_guard lock(mutex_);
        if (!mounted_) return fail(Errc::InvalidArgument, "no .npak archive mounted", key);
        const auto it = toc_.find(key);
        if (it == toc_.end()) return fail(Errc::NotFound, "entry not in .npak archive", key);
        e = it->second;
        p = path_;
    }
    const std::string ctx = p.string() + ":" + key;

    std::ifstream in(p, std::ios::binary);
    if (!in.is_open()) return fail(Errc::Io, "could not reopen .npak archive", ctx);
    in.seekg(static_cast<std::streamoff>(e.offset), std::ios::beg);
    if (!in.good()) return fail(Errc::Parse, "entry offset past end of archive", ctx);

    std::vector<u8> out(static_cast<usize>(e.raw_size));
    if ((e.flags & kFlagZstd) != 0u) {
        std::vector<u8> comp(static_cast<usize>(e.compressed_size));
        in.read(reinterpret_cast<char*>(comp.data()), static_cast<std::streamsize>(comp.size()));
        if (!in.good()) return fail(Errc::Parse, "truncated compressed entry", ctx);
        const size_t dec = ZSTD_decompress(out.data(), out.size(), comp.data(), comp.size());
        if (ZSTD_isError(dec) || dec != out.size()) {
            return fail(Errc::Parse, "zstd decompression failed", ctx);
        }
    } else {
        in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size()));
        if (!in.good()) return fail(Errc::Parse, "truncated entry", ctx);
    }
    return out;
}

bool PakArchive::read_file(std::string_view rel_path, std::vector<u8>& out_bytes) const {
    auto r = read_file(rel_path);
    if (!r) {
        out_bytes.clear();
        return false;
    }
    out_bytes = std::move(*r);
    return true;
}

std::vector<std::string> PakArchive::list_paths() const {
    std::lock_guard lock(mutex_);
    std::vector<std::string> out;
    out.reserve(toc_.size());
    for (const auto& [k, e] : toc_) out.push_back(e.rel_path);
    std::sort(out.begin(), out.end());
    return out;
}

PakWriteStats pack_directory(const std::filesystem::path& source_dir,
                             const std::filesystem::path& out_pak_path,
                             int zstd_level) {
    const auto t0 = std::chrono::steady_clock::now();
    PakWriteStats st{};
    std::error_code ec;
    if (!std::filesystem::exists(source_dir, ec)) {
        st.error = "Source directory does not exist: " + source_dir.string();
        return st;
    }
    if (out_pak_path.has_parent_path()) std::filesystem::create_directories(out_pak_path.parent_path(), ec);

    std::ofstream out(out_pak_path, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
        st.error = "Cannot create .npak output file: " + out_pak_path.string();
        return st;
    }

    PakHeader hdr{};
    out.write(reinterpret_cast<const char*>(&hdr), sizeof(hdr));

    std::vector<PakEntryInfo> entries;
    std::vector<u8> raw_buf;
    std::vector<u8> comp_buf;
    const auto canon_out = std::filesystem::weakly_canonical(out_pak_path, ec);

    for (std::filesystem::recursive_directory_iterator it(source_dir, std::filesystem::directory_options::skip_permission_denied, ec), end;
         it != end; it.increment(ec)) {
        if (ec) { ec.clear(); continue; }
        if (!it->is_regular_file(ec)) continue;
        if (std::filesystem::weakly_canonical(it->path(), ec) == canon_out) continue;

        const auto rel = std::filesystem::relative(it->path(), source_dir, ec);
        if (ec || rel.empty()) continue;

        const u64 fsz = std::filesystem::file_size(it->path(), ec);
        if (ec) continue;
        raw_buf.resize(static_cast<usize>(fsz));
        if (fsz > 0) {
            std::ifstream in(it->path(), std::ios::binary);
            if (!in.is_open()) continue;
            in.read(reinterpret_cast<char*>(raw_buf.data()), static_cast<std::streamsize>(fsz));
            if (!in.good()) continue;
        }

        PakEntryInfo e{};
        e.rel_path = rel.generic_string();
        e.offset = static_cast<u64>(out.tellp());
        e.raw_size = fsz;
        e.hash64 = fnv1a64(raw_buf.data(), raw_buf.size());

        bool use_zstd = false;
        if (fsz >= 128u && !is_precompressed_ext(it->path())) {
            const size_t bound = ZSTD_compressBound(raw_buf.size());
            if (comp_buf.size() < bound) comp_buf.resize(bound);
            const size_t csz = ZSTD_compress(comp_buf.data(), comp_buf.size(),
                                             raw_buf.data(), raw_buf.size(),
                                             std::clamp(zstd_level, 1, 12));
            if (!ZSTD_isError(csz) && csz < (raw_buf.size() * 96u) / 100u) {
                e.compressed_size = static_cast<u64>(csz);
                e.flags = kFlagZstd;
                out.write(reinterpret_cast<const char*>(comp_buf.data()), static_cast<std::streamsize>(csz));
                use_zstd = true;
            }
        }
        if (!use_zstd) {
            e.compressed_size = fsz;
            e.flags = 0u;
            if (fsz > 0) out.write(reinterpret_cast<const char*>(raw_buf.data()), static_cast<std::streamsize>(fsz));
        }

        hdr.total_raw_bytes += e.raw_size;
        hdr.total_packed_bytes += e.compressed_size;
        entries.push_back(std::move(e));
    }

    // Write TOC at end of file
    hdr.entry_count = static_cast<u64>(entries.size());
    hdr.toc_offset = static_cast<u64>(out.tellp());
    for (const auto& e : entries) {
        const u32 plen = static_cast<u32>(e.rel_path.size());
        out.write(reinterpret_cast<const char*>(&plen), sizeof(plen));
        out.write(e.rel_path.data(), static_cast<std::streamsize>(plen));
        out.write(reinterpret_cast<const char*>(&e.offset), sizeof(e.offset));
        out.write(reinterpret_cast<const char*>(&e.compressed_size), sizeof(e.compressed_size));
        out.write(reinterpret_cast<const char*>(&e.raw_size), sizeof(e.raw_size));
        out.write(reinterpret_cast<const char*>(&e.hash64), sizeof(e.hash64));
        out.write(reinterpret_cast<const char*>(&e.flags), sizeof(e.flags));
    }

    // Backpatch header
    out.seekp(0, std::ios::beg);
    out.write(reinterpret_cast<const char*>(&hdr), sizeof(hdr));
    out.flush();

    const auto t1 = std::chrono::steady_clock::now();
    st.ok = out.good();
    st.files_packed = hdr.entry_count;
    st.raw_bytes = hdr.total_raw_bytes;
    st.packed_bytes = static_cast<u64>(std::filesystem::file_size(out_pak_path, ec));
    st.elapsed_ms = std::chrono::duration<f64, std::milli>(t1 - t0).count();
    if (!st.ok) st.error = "Write error finalizing .npak archive";
    return st;
}

PakArchive& global_pak() noexcept {
    static PakArchive s_pak{};
    return s_pak;
}

} // namespace nova::pak
