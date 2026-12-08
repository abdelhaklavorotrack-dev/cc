#pragma once

// ============================================================================
// NOVA PRISM — Standalone Game Manifest & Self-Contained Game Exporter
// Packages a playable Windows standalone folder:
//   <OutDir>/<GameTitle>/
//     ├── <GameTitle>.exe          (standalone runtime, zero Editor UI!)
//     ├── nova_game.json           (auto-detected launch manifest)
//     ├── msvcp140.dll / vcruntime*.dll (+ optional nvngx_dlss*.dll)
//     ├── Play.bat / Play_Legacy_GPU.bat
//     └── assets/                  (start .nscene + scripts + models + audio + UI)
// ============================================================================

#include "nova/core/types.hpp"
#include "nova/core/ntex_usage.hpp"
#include "nova/core/pak_archive.hpp"
#include "asset_cook.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace guerrilla {

using nova::u32;
using nova::u64;
using nova::usize;

struct GameExportConfig {
    std::string title = "My NOVA Game";
    std::string exe_name = "My_NOVA_Game.exe";
    std::string version = "1.0.0";
    std::string start_scene = "Scenes/MainLevel.nscene";
    std::string assets_root = "assets";
    std::string hud_ui = "ui/hud.nui.json";
    std::string menu_ui = "ui/ww2_main_menu.nui.json";
    u32 width = 1920;
    u32 height = 1080;
    bool fullscreen = true;
    bool vsync = true;
    bool include_dlss = true;
    bool include_legacy_launcher = true;
    bool smart_trim_assets = true; // skips unused huge Models/ files not referenced by the scene!
    bool pack_npak = true;         // packs assets/ into a single Zstd-compressed assets.npak archive
    bool bundle_ntex_cache = true; // bundles pre-cooked GPU BC7/BC5/BC1 GACL .ntex textures for zero-stutter boot
};

struct GameExportResult {
    bool ok = false;
    std::filesystem::path output_dir{};
    std::filesystem::path exe_path{};
    std::filesystem::path manifest_path{};
    u64 files_copied = 0;
    u64 total_bytes = 0;
    u64 pak_raw_bytes = 0;
    u64 pak_packed_bytes = 0;
    u64 ntex_files = 0;            // GPU texture-cache files bundled (only those this session used)
    u64 cooked_files = 0;          // files the cook brought in because something references them
    u64 missing_refs = 0;          // references that resolve nowhere (listed in cook_report.txt)
    u64 rewritten_files = 0;       // exported copies whose absolute / "Assets/" paths were made portable
    std::filesystem::path report_path{};
    bool runtime_is_editor_binary = false; // true when nova_game.exe was not found and the Studio exe was copied instead
    std::string error{};
};

// The shipping runtime (target nova_game) is built next to the Studio exe. Exports use it so a shipped
// game cannot be reopened as the Studio. Falls back to the Studio exe only when it is missing.
inline std::filesystem::path find_shipping_runtime(const std::filesystem::path& studio_exe, bool& is_editor_binary) {
    std::error_code ec;
    const std::filesystem::path rt = studio_exe.parent_path() / "nova_game.exe";
    if (!studio_exe.empty() && std::filesystem::is_regular_file(rt, ec)) {
        is_editor_binary = false;
        return rt;
    }
    is_editor_binary = true;
    return studio_exe;
}

inline std::string sanitize_game_filename(std::string_view raw) {
    std::string out;
    out.reserve(raw.size());
    for (unsigned char c : raw) {
        if (std::isalnum(c) || c == '_' || c == '-') {
            out.push_back(static_cast<char>(c));
        } else if (c == ' ') {
            if (!out.empty() && out.back() != '_') out.push_back('_');
        }
    }
    while (!out.empty() && out.back() == '_') out.pop_back();
    if (out.empty()) out = "NOVA_Game";
    return out;
}

inline std::string json_escape_manifest(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
        if (c == '\\') out += "\\\\";
        else if (c == '"') out += "\\\"";
        else if (c != '\r' && c != '\n') out += c;
    }
    return out;
}

inline bool save_game_manifest(const std::filesystem::path& path, const GameExportConfig& cfg) {
    std::error_code ec;
    if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    if (!ofs) return false;
    ofs << "{\n"
        << "  \"format\": \"nova_game_v1\",\n"
        << "  \"title\": \"" << json_escape_manifest(cfg.title) << "\",\n"
        << "  \"exe_name\": \"" << json_escape_manifest(cfg.exe_name) << "\",\n"
        << "  \"version\": \"" << json_escape_manifest(cfg.version) << "\",\n"
        << "  \"start_scene\": \"" << json_escape_manifest(cfg.start_scene) << "\",\n"
        << "  \"assets_root\": \"" << json_escape_manifest(cfg.assets_root) << "\",\n"
        << "  \"hud_ui\": \"" << json_escape_manifest(cfg.hud_ui) << "\",\n"
        << "  \"menu_ui\": \"" << json_escape_manifest(cfg.menu_ui) << "\",\n"
        << "  \"width\": " << cfg.width << ",\n"
        << "  \"height\": " << cfg.height << ",\n"
        << "  \"fullscreen\": " << (cfg.fullscreen ? "true" : "false") << ",\n"
        << "  \"vsync\": " << (cfg.vsync ? "true" : "false") << "\n"
        << "}\n";
    return ofs.good();
}

inline bool load_game_manifest(const std::filesystem::path& path, GameExportConfig& out) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) return false;
    std::ostringstream ss;
    ss << ifs.rdbuf();
    const std::string text = ss.str();
    const std::string_view sv(text);

    auto find_val = [&](std::string_view key) -> std::string_view {
        const std::string needle = "\"" + std::string(key) + "\"";
        const usize kp = sv.find(needle);
        if (kp == std::string_view::npos) return {};
        usize colon = sv.find(':', kp + needle.size());
        if (colon == std::string_view::npos) return {};
        ++colon;
        while (colon < sv.size() && (sv[colon] == ' ' || sv[colon] == '\t')) ++colon;
        return sv.substr(colon);
    };
    auto read_str = [&](std::string_view key, std::string& dst) {
        std::string_view v = find_val(key);
        if (v.empty() || v.front() != '"') return;
        std::string res;
        for (usize i = 1; i < v.size(); ++i) {
            if (v[i] == '\\' && i + 1 < v.size()) {
                res.push_back(v[++i]);
            } else if (v[i] == '"') {
                dst = std::move(res);
                return;
            } else {
                res.push_back(v[i]);
            }
        }
    };
    auto read_u32 = [&](std::string_view key, u32& dst) {
        std::string_view v = find_val(key);
        if (v.empty()) return;
        u32 acc = 0;
        bool any = false;
        for (char c : v) {
            if (c >= '0' && c <= '9') {
                acc = acc * 10u + static_cast<u32>(c - '0');
                any = true;
            } else break;
        }
        if (any) dst = acc;
    };
    auto read_bool = [&](std::string_view key, bool& dst) {
        std::string_view v = find_val(key);
        if (v.starts_with("true")) dst = true;
        else if (v.starts_with("false")) dst = false;
    };

    std::string fmt;
    read_str("format", fmt);
    if (fmt != "nova_game_v1") return false;

    read_str("title", out.title);
    read_str("exe_name", out.exe_name);
    read_str("version", out.version);
    read_str("start_scene", out.start_scene);
    read_str("assets_root", out.assets_root);
    read_str("hud_ui", out.hud_ui);
    read_str("menu_ui", out.menu_ui);
    read_u32("width", out.width);
    read_u32("height", out.height);
    read_bool("fullscreen", out.fullscreen);
    read_bool("vsync", out.vsync);
    out.width = std::clamp(out.width, 640u, 7680u);
    out.height = std::clamp(out.height, 480u, 4320u);
    if (out.assets_root.empty()) out.assets_root = "assets";
    return true;
}

inline GameExportResult package_standalone_game(
    const GameExportConfig& in_cfg,
    const std::filesystem::path& output_parent_dir,
    const std::filesystem::path& source_exe,
    const std::filesystem::path& engine_assets_dir,
    const std::filesystem::path& project_assets_dir,
    const std::function<bool(const std::filesystem::path&)>& save_start_scene_fn,
    const std::vector<std::filesystem::path>& referenced_files = {}) {
    GameExportResult res{};
    GameExportConfig cfg = in_cfg;
    const std::string safe_name = sanitize_game_filename(cfg.title);
    if (cfg.exe_name.empty()) cfg.exe_name = safe_name + ".exe";
    if (cfg.exe_name.size() < 4 || cfg.exe_name.substr(cfg.exe_name.size() - 4) != ".exe") {
        cfg.exe_name += ".exe";
    }
    if (cfg.start_scene.empty()) cfg.start_scene = "Scenes/MainLevel.nscene";
    if (cfg.assets_root.empty()) cfg.assets_root = "assets";

    std::error_code ec;
    const std::filesystem::path game_dir = output_parent_dir / safe_name;
    std::filesystem::create_directories(game_dir, ec);
    if (ec) {
        res.error = "Cannot create export directory: " + game_dir.string();
        return res;
    }

    auto copy_one = [&](const std::filesystem::path& src, const std::filesystem::path& dst) -> bool {
        std::error_code cec;
        if (!std::filesystem::exists(src, cec) || !std::filesystem::is_regular_file(src, cec)) return false;
        if (dst.has_parent_path()) std::filesystem::create_directories(dst.parent_path(), cec);
        if (!std::filesystem::copy_file(src, dst, std::filesystem::copy_options::overwrite_existing, cec)) {
            return false;
        }
        ++res.files_copied;
        res.total_bytes += std::filesystem::file_size(dst, cec);
        return true;
    };

    // 1. Copy standalone runtime executable
    const std::filesystem::path dst_exe = game_dir / cfg.exe_name;
    if (!copy_one(source_exe, dst_exe)) {
        res.error = "Failed to copy runtime executable from: " + source_exe.string();
        return res;
    }

    // 2. Copy required MSVC CRT DLLs (and optional NVIDIA DLSS DLLs) from exe directory
    const std::filesystem::path exe_dir = source_exe.parent_path();
    static constexpr const char* kCoreDlls[] = {
        "msvcp140.dll", "vcruntime140.dll", "vcruntime140_1.dll", "SDL3.dll"
    };
    for (const char* dll : kCoreDlls) {
        (void)copy_one(exe_dir / dll, game_dir / dll);
    }
    if (cfg.include_dlss) {
        static constexpr const char* kDlssDlls[] = {
            "nvngx_dlss.dll", "nvngx_dlssd.dll", "nvngx_dlssg.dll"
        };
        for (const char* dll : kDlssDlls) {
            (void)copy_one(exe_dir / dll, game_dir / dll);
        }
    }

    // 3. Copy engine + project assets recursively (skipping caches, autosaves, saves, git, and huge raw sources)
    const std::filesystem::path dst_assets = game_dir / cfg.assets_root;
    std::filesystem::create_directories(dst_assets, ec);

    auto should_skip_dir = [&](const std::filesystem::path& p, const std::filesystem::path& src_root) -> bool {
        const std::string name = p.filename().string();
        if (name == ".nova_cache" || name == "Autosave" || name == "Saves" ||
            name == ".git" || name == "__pycache__") {
            return true;
        }
        // Smart Trim: heavy content folders (Models, Imported, Environment, viewmodels, Scenes) ship only
        // through the asset cook (step 4.2), i.e. only what the game references.
        if (cfg.smart_trim_assets) {
            std::error_code rec;
            const auto rel = std::filesystem::relative(p, src_root, rec);
            const std::string r0 = (!rec && !rel.empty()) ? rel.begin()->string() : name;
            if (cook::is_cooked_top_dir(r0)) return true;
        }
        return false;
    };

    auto copy_assets_tree = [&](const std::filesystem::path& src_root) {
        std::error_code rec;
        if (src_root.empty() || !std::filesystem::exists(src_root, rec)) return;
        const auto canon_dst = std::filesystem::weakly_canonical(game_dir, rec);
        for (std::filesystem::recursive_directory_iterator it(src_root, std::filesystem::directory_options::skip_permission_denied, rec), end;
             it != end; it.increment(rec)) {
            if (rec) { rec.clear(); continue; }
            const auto& entry = *it;
            if (entry.is_directory(rec)) {
                const auto canon_cur = std::filesystem::weakly_canonical(entry.path(), rec);
                if (should_skip_dir(entry.path(), src_root) || canon_cur == canon_dst) {
                    it.disable_recursion_pending();
                }
                continue;
            }
            if (!entry.is_regular_file(rec)) continue;
            if (cfg.smart_trim_assets && cook::is_cooked_file_ext(cook::ext_of(entry.path().filename().string()))) {
                continue; // HDR/EXR skies ship only when referenced (step 4.2)
            }
            const auto rel = std::filesystem::relative(entry.path(), src_root, rec);
            if (rec || rel.empty()) continue;
            (void)copy_one(entry.path(), dst_assets / rel);
        }
    };

    copy_assets_tree(engine_assets_dir);
    if (!project_assets_dir.empty() &&
        std::filesystem::weakly_canonical(project_assets_dir, ec) !=
            std::filesystem::weakly_canonical(engine_assets_dir, ec)) {
        copy_assets_tree(project_assets_dir);
    }

    // 4. Save active level into <game_dir>/<assets_root>/<start_scene>
    const std::filesystem::path dst_scene = dst_assets / cfg.start_scene;
    if (dst_scene.has_parent_path()) std::filesystem::create_directories(dst_scene.parent_path(), ec);
    if (save_start_scene_fn) {
        if (!save_start_scene_fn(dst_scene)) {
            res.error = "Failed to save start scene: " + dst_scene.string();
            return res;
        }
        ++res.files_copied;
        res.total_bytes += std::filesystem::file_size(dst_scene, ec);
    }

    // 4.2 Asset cook: follow the references of the start scene, the scene's entities and every text
    // asset already copied (materials, prefabs, scripts, UI), and ship only what is reached.
    {
        cook::AssetCooker cooker(project_assets_dir, engine_assets_dir, dst_assets);
        for (const std::filesystem::path& ref : referenced_files) {
            if (!ref.empty()) cooker.add_reference(ref.generic_string());
        }
        cooker.scan_later(dst_scene);
        cooker.scan_existing_tree();
        const cook::CookResult cr = cooker.run();
        res.files_copied += cr.cooked_files;
        res.total_bytes += cr.cooked_bytes;
        res.cooked_files = cr.cooked_files;
        res.missing_refs = cr.missing.size();
        res.rewritten_files = cr.rewritten_files;
        res.report_path = game_dir / "cook_report.txt";
        (void)cook::AssetCooker::write_report(res.report_path, cr);
    }

    // 4.5 Bundle pre-cooked GPU GACL BC7/BC5/BC1 .ntex texture cache (if present) for instant zero-stutter loading
    if (cfg.bundle_ntex_cache) {
        std::filesystem::path ntex_src;
#if defined(_WIN32)
        if (const char* appdata = std::getenv("LOCALAPPDATA"); appdata && *appdata) {
            ntex_src = std::filesystem::path(appdata) / "NOVA-LuminaRT" / "tex_cache_v1";
        }
#endif
        if (!ntex_src.empty() && std::filesystem::exists(ntex_src, ec)) {
            // Only the cache files of textures uploaded in this session (the open level and whatever was
            // loaded before it). The folder itself holds every texture of every project ever opened.
            const std::filesystem::path ntex_dst = dst_assets / "tex_cache_v1";
            for (const std::string& name : nova::ntex_usage::snapshot()) {
                if (copy_one(ntex_src / name, ntex_dst / name)) ++res.ntex_files;
            }
        }
    }

    // 4.6 Pack the GPU texture cache into assets.npak.
    // Only tex_cache_v1/ goes in: the texture loader and world-streaming prefetch are the readers of the
    // archive, every other loader reads loose files. Packing the whole assets/ tree used to ship every asset
    // twice (loose + inside the archive). The loose tex_cache_v1/ is removed once the archive is written.
    if (cfg.pack_npak) {
        const std::filesystem::path loose_tex = dst_assets / "tex_cache_v1";
        const std::filesystem::path stage_root = game_dir / "_npak_stage";
        std::error_code pec;
        std::filesystem::remove_all(stage_root, pec);
        pec.clear();
        if (std::filesystem::is_directory(loose_tex, pec)) {
            std::filesystem::create_directories(stage_root, pec);
            std::filesystem::rename(loose_tex, stage_root / "tex_cache_v1", pec);
            if (!pec) {
                std::filesystem::remove(game_dir / "assets.npak", pec);
                const auto pst = nova::pak::pack_directory(stage_root, game_dir / "assets.npak", 3);
                if (pst.ok) {
                    res.pak_raw_bytes = pst.raw_bytes;
                    res.pak_packed_bytes = pst.packed_bytes;
                    ++res.files_copied;
                    res.total_bytes += pst.packed_bytes;
                    if (res.total_bytes >= pst.raw_bytes) res.total_bytes -= pst.raw_bytes; // loose copies now live in the archive
                    std::filesystem::remove_all(stage_root, pec);
                } else {
                    // Packing failed: put the loose cache back so the game still boots without stutter.
                    std::filesystem::rename(stage_root / "tex_cache_v1", loose_tex, pec);
                    std::filesystem::remove_all(stage_root, pec);
                }
            }
        }
    }

    // 5. Write standalone launch manifest `nova_game.json`
    const std::filesystem::path manifest_path = game_dir / "nova_game.json";
    if (!save_game_manifest(manifest_path, cfg)) {
        res.error = "Failed to write nova_game.json";
        return res;
    }
    ++res.files_copied;
    res.total_bytes += std::filesystem::file_size(manifest_path, ec);

    // 6. Write convenience launchers (standard + Legacy GPU fallback for GT 740 / low VRAM)
    {
        std::ofstream bat(game_dir / "Play.bat", std::ios::binary | std::ios::trunc);
        if (bat) {
            bat << "@echo off\r\n"
                << "cd /d \"%~dp0\"\r\n"
                << "start \"\" \"" << cfg.exe_name << "\"\r\n";
            ++res.files_copied;
        }
    }
    if (cfg.include_legacy_launcher) {
        std::ofstream lbat(game_dir / "Play_Legacy_GPU.bat", std::ios::binary | std::ios::trunc);
        if (lbat) {
            lbat << "@echo off\r\n"
                 << "cd /d \"%~dp0\"\r\n"
                 << "set NOVA_LEGACY_VK=1\r\n"
                 << "start \"\" \"" << cfg.exe_name << "\" --no-rt\r\n";
            ++res.files_copied;
        }
    }

    res.ok = true;
    res.output_dir = game_dir;
    res.exe_path = dst_exe;
    res.manifest_path = manifest_path;
    return res;
}

} // namespace guerrilla
