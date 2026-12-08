#pragma once

// Crash-safe file replacement shared by every NOVA writer (scenes, actors, prefabs, materials, project).
// Sequence: write <path>.tmp -> flush -> optionally copy old file to <path>.bak -> rename tmp over target.
// A crash or full disk at any point leaves either the old file or the new file intact, never a truncated one.

#include "nova/core/result.hpp"

#include <filesystem>
#include <span>
#include <string>
#include <string_view>

namespace nova::core {

struct AtomicWriteOptions {
    bool keep_backup = false;        // copy the previous file to <path>.bak before replacing it
    bool create_parent_dirs = true;
};

// InvalidArgument for an empty path; Io when the temp file cannot be written or the rename fails.
[[nodiscard]] Result<void> write_file_atomic(const std::filesystem::path& path, std::span<const std::byte> bytes,
                                             const AtomicWriteOptions& opts = {});

[[nodiscard]] inline Result<void> write_file_atomic(const std::filesystem::path& path, std::string_view text,
                                                    const AtomicWriteOptions& opts = {}) {
    return write_file_atomic(path, std::as_bytes(std::span<const char>(text.data(), text.size())), opts);
}

// Transitional bool + out-string form; removed once callers outside the engine have migrated.
[[deprecated("use the Result-returning write_file_atomic")]] [[nodiscard]] inline bool write_file_atomic(
    const std::filesystem::path& path, std::span<const std::byte> bytes, const AtomicWriteOptions& opts,
    std::string* out_error) {
    auto r = write_file_atomic(path, bytes, opts);
    if (!r && out_error) *out_error = r.error().describe();
    return r.has_value();
}

[[deprecated("use the Result-returning write_file_atomic")]] [[nodiscard]] inline bool write_file_atomic(
    const std::filesystem::path& path, std::string_view text, const AtomicWriteOptions& opts,
    std::string* out_error) {
    auto r = write_file_atomic(path, text, opts);
    if (!r && out_error) *out_error = r.error().describe();
    return r.has_value();
}

} // namespace nova::core
