#pragma once

// Single place that decides where the asset tree lives, so no call site has to hard-code a machine path.
// Root search order:
//   1. set_assets_dir_override()  (apps wire this to --assets-dir)
//   2. NOVA_ASSETS_DIR environment variable
//   3. <exe dir>/assets, <exe dir>/../Resources/assets (macOS bundle), then up to 4 ancestors of the exe dir
//   4. <cwd>/assets, then up to 4 ancestors of the cwd
// Override and environment roots are used as given; the rest only count when an `assets` folder exists.

#include <filesystem>
#include <optional>
#include <vector>

namespace nova::core {

// Empty path clears the override.
void set_assets_dir_override(const std::filesystem::path& dir);

// Directory of the running executable; empty if the platform cannot report it.
[[nodiscard]] std::filesystem::path executable_dir();

// Ordered, de-duplicated list of asset roots per the search order above.
[[nodiscard]] std::vector<std::filesystem::path> asset_root_candidates();

// First `<root>/<relative>` that exists on disk.
[[nodiscard]] std::optional<std::filesystem::path> resolve_asset(const std::filesystem::path& relative);

// First candidate root, or "assets" (cwd-relative) when none exists.
[[nodiscard]] std::filesystem::path asset_root();

// Writable folder for debug dumps: NOVA_DIAG_DIR if set, else <temp>/nova_diagnostics. Created on demand.
[[nodiscard]] std::filesystem::path diagnostics_dir();

} // namespace nova::core
