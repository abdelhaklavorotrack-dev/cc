#include "nova/core/asset_paths.hpp"

#include <algorithm>
#include <cstdlib>
#include <mutex>
#include <system_error>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#include <cstdint>
#endif

namespace nova::core {

namespace fs = std::filesystem;

namespace {

constexpr int kMaxAncestorLevels = 4;

std::mutex& override_mutex() {
    static std::mutex m;
    return m;
}

fs::path& override_storage() {
    static fs::path p;
    return p;
}

fs::path env_path(const char* name) {
    const char* v = std::getenv(name);
    return (v && *v) ? fs::path(v) : fs::path{};
}

bool is_dir(const fs::path& p) {
    std::error_code ec;
    return fs::is_directory(p, ec);
}

void push_unique(std::vector<fs::path>& out, const fs::path& p) {
    if (p.empty()) return;
    std::error_code ec;
    fs::path norm = fs::weakly_canonical(p, ec);
    if (ec) norm = p.lexically_normal();
    if (std::find(out.begin(), out.end(), norm) == out.end()) out.push_back(std::move(norm));
}

// `start/assets`, then `<ancestor>/assets` for each parent up to kMaxAncestorLevels.
void push_existing_with_ancestors(std::vector<fs::path>& out, fs::path start) {
    for (int level = 0; level <= kMaxAncestorLevels && !start.empty(); ++level) {
        if (is_dir(start / "assets")) push_unique(out, start / "assets");
        const fs::path parent = start.parent_path();
        if (parent == start) break;
        start = parent;
    }
}

} // namespace

void set_assets_dir_override(const fs::path& dir) {
    std::lock_guard lock(override_mutex());
    override_storage() = dir;
}

fs::path executable_dir() {
#ifdef _WIN32
    wchar_t buf[4096]{};
    const DWORD len = GetModuleFileNameW(nullptr, buf, 4096);
    if (len == 0 || len >= 4096) return {};
    return fs::path(buf).parent_path();
#elif defined(__APPLE__)
    char buf[4096]{};
    uint32_t sz = sizeof(buf);
    if (_NSGetExecutablePath(buf, &sz) != 0) return {};
    std::error_code ec;
    return fs::weakly_canonical(buf, ec).parent_path();
#else
    std::error_code ec;
    const fs::path exe = fs::read_symlink("/proc/self/exe", ec);
    return ec ? fs::path{} : exe.parent_path();
#endif
}

std::vector<fs::path> asset_root_candidates() {
    std::vector<fs::path> out;
    {
        std::lock_guard lock(override_mutex());
        push_unique(out, override_storage());
    }
    push_unique(out, env_path("NOVA_ASSETS_DIR"));

    if (const fs::path exe = executable_dir(); !exe.empty()) {
        if (is_dir(exe.parent_path() / "Resources" / "assets")) push_unique(out, exe.parent_path() / "Resources" / "assets");
        push_existing_with_ancestors(out, exe);
    }

    std::error_code ec;
    if (const fs::path cwd = fs::current_path(ec); !ec) push_existing_with_ancestors(out, cwd);
    return out;
}

std::optional<fs::path> resolve_asset(const fs::path& relative) {
    for (const fs::path& root : asset_root_candidates()) {
        std::error_code ec;
        const fs::path candidate = root / relative;
        if (fs::exists(candidate, ec)) return candidate;
    }
    return std::nullopt;
}

fs::path asset_root() {
    const auto roots = asset_root_candidates();
    return roots.empty() ? fs::path("assets") : roots.front();
}

fs::path diagnostics_dir() {
    fs::path dir = env_path("NOVA_DIAG_DIR");
    std::error_code ec;
    if (dir.empty()) {
        const fs::path tmp = fs::temp_directory_path(ec);
        dir = (ec ? fs::path(".") : tmp) / "nova_diagnostics";
    }
    fs::create_directories(dir, ec);
    return dir;
}

} // namespace nova::core
