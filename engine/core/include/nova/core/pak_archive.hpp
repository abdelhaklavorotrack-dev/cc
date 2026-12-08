#pragma once

// =====================================================================================
//  NOVA PRISM :: nova::pak :: Zstd-Compressed Packed Asset Archive (.npak v1)
//  - Single binary shipping container with O(1) TOC random access and FNV-1a64 integrity
//  - Automatically skips re-compression on already-compressed assets (.ntex/.jpg/.mp4)
//  - Thread-safe concurrent reads for Async World Streaming & GPU .ntex Cache loading
// =====================================================================================

#include "nova/core/result.hpp"
#include "nova/core/types.hpp"

#include <filesystem>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace nova::pak {

struct PakEntryInfo {
    std::string rel_path{};
    u64 offset = 0;
    u64 compressed_size = 0;
    u64 raw_size = 0;
    u64 hash64 = 0;
    u32 flags = 0; // bit 0 = Zstd compressed
};

struct PakWriteStats {
    bool ok = false;
    u64 files_packed = 0;
    u64 raw_bytes = 0;
    u64 packed_bytes = 0;
    f64 elapsed_ms = 0.0;
    std::string error{};
};

class PakArchive {
public:
    PakArchive() = default;
    ~PakArchive() = default;

    // NotFound when the file is missing; Parse/Version when the header or TOC is invalid.
    [[nodiscard]] Result<void> mount(const std::filesystem::path& pak_path);
    [[deprecated("use the Result-returning mount(path)")]] [[nodiscard]] bool mount(
        const std::filesystem::path& pak_path, std::string* out_err);
    void unmount();

    [[nodiscard]] bool is_mounted() const noexcept;
    [[nodiscard]] std::filesystem::path mounted_path() const;
    [[nodiscard]] usize entry_count() const noexcept;
    [[nodiscard]] u64 total_raw_bytes() const noexcept { return total_raw_bytes_; }
    [[nodiscard]] u64 total_packed_bytes() const noexcept { return total_packed_bytes_; }

    [[nodiscard]] bool exists(std::string_view rel_path) const;
    // NotFound for an unknown entry, InvalidArgument when nothing is mounted, Parse for corrupt data.
    [[nodiscard]] Result<std::vector<u8>> read_file(std::string_view rel_path) const;
    [[deprecated("use the Result-returning read_file(rel_path)")]] [[nodiscard]] bool read_file(
        std::string_view rel_path, std::vector<u8>& out_bytes) const;
    [[nodiscard]] std::vector<std::string> list_paths() const;

private:
    static std::string normalize_key(std::string_view p);

    mutable std::mutex mutex_{};
    std::filesystem::path path_{};
    bool mounted_ = false;
    u64 total_raw_bytes_ = 0;
    u64 total_packed_bytes_ = 0;
    std::unordered_map<std::string, PakEntryInfo> toc_{};
};

// Packs every regular file inside `source_dir` into a single Zstd-compressed `.npak` file.
[[nodiscard]] PakWriteStats pack_directory(const std::filesystem::path& source_dir,
                                           const std::filesystem::path& out_pak_path,
                                           int zstd_level = 3);

// Global mounted archive (auto-mounted at startup when `assets.npak` sits next to the .exe).
[[nodiscard]] PakArchive& global_pak() noexcept;

} // namespace nova::pak
