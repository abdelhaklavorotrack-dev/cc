#pragma once

// =====================================================================================
//  NOVA PRISM :: nova::core :: Automatic Crash Reporter & Diagnostic Bundles (Phase J)
//  Installs an OS unhandled-exception filter (Windows SEH) that writes:
//    1. crashes/nova_crash_<timestamp>.txt  (exception code, address, stack trace, memory)
//    2. crashes/nova_crash_<timestamp>.dmp  (Windows MiniDump for Visual Studio / WinDbg)
//  Also supports on-demand diagnostic report export from the Studio UI.
// =====================================================================================

#include <filesystem>
#include <string>
#include <string_view>

namespace nova::crash {

void install_crash_handler(const std::filesystem::path& crash_dir = "crashes",
                           std::string_view app_name = "NOVA Studio 1.0");

[[nodiscard]] std::filesystem::path crash_directory();

// Exports an on-demand diagnostic text snapshot into crash_dir/nova_diag_<timestamp>.txt.
[[nodiscard]] std::filesystem::path write_diagnostic_snapshot(std::string_view summary_block);

} // namespace nova::crash
