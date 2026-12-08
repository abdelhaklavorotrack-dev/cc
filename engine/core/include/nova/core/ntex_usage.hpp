#pragma once

// Names of the GPU texture-cache files (.ntex, content-addressed) that this process has used.
// The RHI records every texture it uploads through the cache; the game exporter ships only these,
// instead of the whole %LOCALAPPDATA%\NOVA-LuminaRT\tex_cache_v1 folder (which holds every texture of
// every project ever opened). A texture missing from the bundle is simply built on the player's first run.

#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace nova::ntex_usage {

inline std::mutex& usage_mutex() {
    static std::mutex m;
    return m;
}

inline std::set<std::string>& usage_names() {
    static std::set<std::string> s;
    return s;
}

inline void record(std::string file_name) {
    const std::lock_guard<std::mutex> lock(usage_mutex());
    usage_names().insert(std::move(file_name));
}

[[nodiscard]] inline std::vector<std::string> snapshot() {
    const std::lock_guard<std::mutex> lock(usage_mutex());
    return {usage_names().begin(), usage_names().end()};
}

} // namespace nova::ntex_usage
