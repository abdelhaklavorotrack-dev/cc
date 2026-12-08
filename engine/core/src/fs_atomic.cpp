#include "nova/core/fs_atomic.hpp"

#include <fstream>
#include <system_error>
#include <thread>
#include <chrono>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace nova::core {

namespace {
[[nodiscard]] std::string path_name_utf8(const std::filesystem::path& p) noexcept {
    const auto u8 = p.filename().u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}
} // namespace

Result<void> write_file_atomic(const std::filesystem::path& path, std::span<const std::byte> bytes,
                               const AtomicWriteOptions& opts) {
    const auto full_u8 = path.u8string();
    const std::string ctx(reinterpret_cast<const char*>(full_u8.data()), full_u8.size());
    auto fail = [&](std::string msg) { return nova::fail(Errc::Io, std::move(msg), ctx); };
    if (path.empty()) return nova::fail(Errc::InvalidArgument, "empty path");

    std::error_code ec;
    if (opts.create_parent_dirs && path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
        ec.clear();
    }

    std::filesystem::path tmp = path;
    tmp += L".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return fail("cannot write " + path_name_utf8(tmp));
        if (!bytes.empty()) {
            f.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        }
        f.flush();
        if (!f) {
            f.close();
            std::filesystem::remove(tmp, ec);
            return fail("disk full or write error");
        }
    }

    if (opts.keep_backup && std::filesystem::exists(path, ec)) {
        std::filesystem::path bak = path;
        bak += L".bak";
        std::filesystem::copy_file(path, bak, std::filesystem::copy_options::overwrite_existing, ec);
        ec.clear(); // a failed backup must not block the save itself
    }

#ifdef _WIN32
    // Use MoveFileExW with brief retries so transient Windows Defender / Explorer locks never fail a scene save!
    bool moved = false;
    DWORD last_err = 0;
    for (int attempt = 0; attempt < 6; ++attempt) {
        if (MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            moved = true;
            break;
        }
        last_err = GetLastError();
        if (last_err != ERROR_SHARING_VIOLATION && last_err != ERROR_ACCESS_DENIED) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(15 * (attempt + 1)));
    }
    if (!moved) {
        const std::string msg = "could not replace " + path_name_utf8(path) + " (win32 err " + std::to_string(last_err) + ")";
        std::filesystem::remove(tmp, ec);
        return fail(msg);
    }
#else
    std::filesystem::rename(tmp, path, ec);
    if (ec) {
        const std::string msg = "could not replace " + path_name_utf8(path) + ": " + ec.message();
        std::filesystem::remove(tmp, ec);
        return fail(msg);
    }
#endif
    return {};
}

} // namespace nova::core
