#pragma once

// Crash-safe file replacement shared by every NOVA writer (scenes, actors, prefabs, materials, project).
// Sequence: write <path>.tmp -> flush -> optionally copy old file to <path>.bak -> rename tmp over target.
// A crash or full disk at any point leaves either the old file or the new file intact, never a truncated one.

#include <filesystem>
#include <span>
#include <string>
#include <string_view>

namespace nova::core {

struct AtomicWriteOptions {
    bool keep_backup = false;        // copy the previous file to <path>.bak before replacing it
    bool create_parent_dirs = true;
};

[[nodiscard]] bool write_file_atomic(const std::filesystem::path& path, std::span<const std::byte> bytes,
                                     const AtomicWriteOptions& opts = {}, std::string* out_error = nullptr);

[[nodiscard]] inline bool write_file_atomic(const std::filesystem::path& path, std::string_view text,
                                            const AtomicWriteOptions& opts = {}, std::string* out_error = nullptr) {
    return write_file_atomic(path, std::as_bytes(std::span<const char>(text.data(), text.size())), opts, out_error);
}

} // namespace nova::core
