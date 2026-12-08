#pragma once

// ============================================================================
// NOVA Asset Cook — dependency-driven export of a game's assets.
//
// The exporter copies the small "always" folders (ui, audio, scripts, materials...) as before and
// leaves the heavy content folders (Models, Imported, Environment, viewmodels, Scenes) and HDR/EXR
// skies to the cook. The cook starts from the saved start scene and the scene references, reads
// every text asset it copies (scenes, materials, prefabs, Lua, HTML/UI, glTF, the JSON chunk of
// GLB) and follows each string that names an existing file, recursively. Only what is reached
// ships.
//
// Rules:
//  - A reference into Models/<pkg>/ or Imported/<pkg>/ brings the whole package (Model, Materials,
//    Textures), because packages load their materials and textures by convention, not by string.
//  - A model brings its "<file>.vgeo" sidecar when one exists.
//  - Absolute paths and project-relative "Assets/..." paths are rewritten, in the exported copies
//    only, to paths relative to the game's assets/ folder, so the game runs on any PC.
//  - Strings that look like asset paths but resolve nowhere are reported in cook_report.txt.
// ============================================================================

#include "nova/core/types.hpp"

#include <algorithm>
#include <cctype>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace guerrilla::cook {

using nova::u32;
using nova::u64;
using nova::usize;

inline std::string to_lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

// Lower-case extension of the last path component, without the dot ("" when none).
inline std::string ext_of(std::string_view s) {
    const usize slash = s.find_last_of("/\\");
    const std::string_view name = slash == std::string_view::npos ? s : s.substr(slash + 1);
    const usize dot = name.find_last_of('.');
    if (dot == std::string_view::npos || dot + 1 >= name.size()) return {};
    return to_lower(name.substr(dot + 1));
}

inline bool is_asset_ext(std::string_view e) {
    static constexpr std::string_view kExt[] = {
        "glb", "gltf", "fbx", "obj", "vgeo", "bin", "png", "jpg", "jpeg", "tga", "bmp", "hdr", "exr", "ktx",
        "ktx2", "dds", "ntex", "wav", "ogg", "mp3", "flac", "lua", "json", "nscene", "html", "htm", "css",
        "js", "ttf", "otf", "woff", "woff2", "mp4", "webm", "nui"};
    return std::find(std::begin(kExt), std::end(kExt), e) != std::end(kExt);
}

// Text assets whose strings are followed.
inline bool is_scannable_ext(std::string_view e) {
    static constexpr std::string_view kExt[] = {"json", "nscene", "lua", "html", "htm", "css", "js", "gltf", "nui"};
    return std::find(std::begin(kExt), std::end(kExt), e) != std::end(kExt);
}

// Top-level folders (case-insensitive) that ship only when referenced.
inline bool is_cooked_top_dir(std::string_view name) {
    const std::string n = to_lower(name);
    return n == "models" || n == "imported" || n == "environment" || n == "viewmodels" || n == "scenes";
}

// Files that ship only when referenced, wherever they are (HDR skies run to hundreds of MB).
inline bool is_cooked_file_ext(std::string_view e) { return e == "hdr" || e == "exr"; }

inline std::string json_unescape(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (usize i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 1 < s.size()) {
            const char n = s[++i];
            switch (n) {
            case 'n': out += '\n'; break;
            case 't': out += '\t'; break;
            case 'r': out += '\r'; break;
            default: out += n; break; // \\ \" \/ and anything else
            }
        } else {
            out += s[i];
        }
    }
    return out;
}

struct Literal {
    std::string raw;   // exactly as written between the quotes (escapes kept)
    std::string value; // unescaped, '\' turned into '/'
    char quote = '"';
};

// Quoted string literals ("..." or '...') on one line, up to 512 chars, that end in an asset extension.
inline void extract_literals(std::string_view text, std::vector<Literal>& out) {
    const usize n = text.size();
    for (usize i = 0; i < n; ++i) {
        const char q = text[i];
        if (q != '"' && q != '\'') continue;
        usize j = i + 1;
        bool ok = false;
        while (j < n && j - i <= 512) {
            const char c = text[j];
            if (c == '\n' || c == '\r') break;
            if (c == '\\') { j += 2; continue; }
            if (c == q) { ok = true; break; }
            ++j;
        }
        if (!ok) continue;
        const std::string_view raw = text.substr(i + 1, j - i - 1);
        i = j; // continue after the closing quote
        if (raw.size() < 3) continue;
        std::string v = json_unescape(raw);
        std::replace(v.begin(), v.end(), '\\', '/');
        while (!v.empty() && std::isspace(static_cast<unsigned char>(v.back()))) v.pop_back();
        if (v.find("://") != std::string::npos || v.rfind("data:", 0) == 0) continue;
        if (!is_asset_ext(ext_of(v))) continue;
        out.push_back({std::string(raw), std::move(v), q});
    }
}

// JSON chunk of a binary glTF (.glb), where external URIs live.
inline std::string glb_json_chunk(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return {};
    unsigned char hdr[20]{};
    f.read(reinterpret_cast<char*>(hdr), 20);
    if (!f || hdr[0] != 'g' || hdr[1] != 'l' || hdr[2] != 'T' || hdr[3] != 'F') return {};
    const u32 len = u32(hdr[12]) | (u32(hdr[13]) << 8) | (u32(hdr[14]) << 16) | (u32(hdr[15]) << 24);
    if (hdr[16] != 'J' || hdr[17] != 'S' || hdr[18] != 'O' || hdr[19] != 'N' || len == 0 || len > (64u << 20)) return {};
    std::string json(len, '\0');
    f.read(json.data(), len);
    return f ? json : std::string{};
}

struct CookResult {
    u64 cooked_files = 0;
    u64 cooked_bytes = 0;
    u64 rewritten_files = 0;
    std::vector<std::string> missing;  // "<referencing file>: <reference>"
    std::vector<std::string> cooked;   // relative paths brought in by the cook
};

class AssetCooker {
public:
    // project_assets: the project's Assets folder (may be empty). engine_assets: the engine's assets folder.
    // dst_assets: the game's assets folder being built.
    AssetCooker(std::filesystem::path project_assets, std::filesystem::path engine_assets,
                std::filesystem::path dst_assets)
        : project_(std::move(project_assets)), engine_(std::move(engine_assets)), dst_(std::move(dst_assets)) {}

    // A reference from code (scene entity fields, sky, pawn...), not from a file.
    void add_reference(const std::string& ref) {
        std::string v = ref;
        std::replace(v.begin(), v.end(), '\\', '/');
        if (!v.empty()) (void)bring(v, {}, "<scene>");
    }

    // Queue a file already in dst_assets for scanning.
    void scan_later(const std::filesystem::path& dst_file) { queue_.push_back(dst_file); }

    // Queue every scannable file already copied into dst_assets.
    void scan_existing_tree() {
        std::error_code ec;
        for (std::filesystem::recursive_directory_iterator it(dst_, ec), end; !ec && it != end; it.increment(ec)) {
            if (it->is_regular_file(ec) && is_scannable_ext(ext_of(it->path().filename().string()))) {
                queue_.push_back(it->path());
            }
        }
    }

    CookResult run() {
        while (!queue_.empty()) {
            const std::filesystem::path f = queue_.front();
            queue_.pop_front();
            scan_file(f);
        }
        rewrite_paths();
        std::sort(res_.missing.begin(), res_.missing.end());
        res_.missing.erase(std::unique(res_.missing.begin(), res_.missing.end()), res_.missing.end());
        return res_;
    }

    // Human-readable report written next to the game.
    static bool write_report(const std::filesystem::path& path, const CookResult& r) {
        std::ofstream o(path, std::ios::binary | std::ios::trunc);
        if (!o) return false;
        o << "NOVA Asset Cook report\r\n"
          << "Cooked files: " << r.cooked_files << "  (" << (r.cooked_bytes / (1024 * 1024)) << " MB)\r\n"
          << "Files with paths made portable: " << r.rewritten_files << "\r\n"
          << "Missing references: " << r.missing.size() << "\r\n\r\n";
        o << "== MISSING (referenced but not found; the game may fail to load these) ==\r\n";
        for (const auto& m : r.missing) o << m << "\r\n";
        o << "\r\n== COOKED (brought in because something references them) ==\r\n";
        for (const auto& c : r.cooked) o << c << "\r\n";
        return o.good();
    }

private:
    struct Found {
        std::filesystem::path src;
        std::filesystem::path rel; // relative to the assets root
        std::filesystem::path root;
    };

    static bool inside(const std::filesystem::path& p, const std::filesystem::path& root, std::filesystem::path& rel) {
        if (root.empty()) return false;
        const auto r = p.lexically_normal().lexically_relative(root.lexically_normal());
        if (r.empty() || *r.begin() == "..") return false;
        rel = r;
        return true;
    }

    static bool is_file(const std::filesystem::path& p) {
        std::error_code ec;
        return std::filesystem::is_regular_file(p, ec);
    }

    // Resolve a reference written in a file at `referrer_rel_dir` (relative to the assets root).
    bool resolve(const std::string& v, const std::filesystem::path& referrer_rel_dir, Found& out) const {
        const std::filesystem::path p(v);
        if (p.is_absolute()) {
            if (!is_file(p)) return false;
            std::filesystem::path rel;
            if (inside(p, project_, rel)) { out = {p, rel, project_}; return true; }
            if (inside(p, engine_, rel)) { out = {p, rel, engine_}; return true; }
            out = {p, std::filesystem::path("External") / p.filename(), {}};
            return true;
        }
        std::vector<std::filesystem::path> forms{p.lexically_normal()};
        std::string s = v;
        while (s.rfind("./", 0) == 0) s.erase(0, 2);
        const std::string ls = to_lower(s);
        if (ls.rfind("assets/", 0) == 0) forms.emplace_back(std::filesystem::path(s.substr(7)).lexically_normal());
        if (!referrer_rel_dir.empty()) forms.push_back((referrer_rel_dir / p).lexically_normal());
        for (const auto& f : forms) {
            if (f.empty() || *f.begin() == "..") continue;
            for (const auto* root : {&project_, &engine_}) {
                if (root->empty()) continue;
                const auto cand = *root / f;
                if (is_file(cand)) { out = {cand, f, *root}; return true; }
            }
        }
        return false;
    }

    void copy_in(const std::filesystem::path& src, const std::filesystem::path& rel) {
        const std::string key = to_lower(rel.generic_string());
        if (!done_.insert(key).second) return;
        const auto dst = dst_ / rel;
        std::error_code ec;
        if (!std::filesystem::exists(dst, ec)) {
            std::filesystem::create_directories(dst.parent_path(), ec);
            if (!std::filesystem::copy_file(src, dst, std::filesystem::copy_options::overwrite_existing, ec)) return;
            ++res_.cooked_files;
            const auto bytes = std::filesystem::file_size(dst, ec);
            if (!ec) res_.cooked_bytes += bytes;
            res_.cooked.push_back(rel.generic_string());
        }
        const std::string e = ext_of(rel.filename().string());
        if (is_scannable_ext(e) || e == "glb") queue_.push_back(dst);
    }

    // Copy one reference (and its package / sidecar). Returns the rel path it shipped under.
    bool bring(const std::string& v, const std::filesystem::path& referrer_rel_dir, const std::string& referrer) {
        Found f;
        if (!resolve(v, referrer_rel_dir, f)) {
            // Report only strings that clearly are paths, not bare names inside prose.
            if (v.find('/') != std::string::npos) res_.missing.push_back(referrer + ": " + v);
            return false;
        }
        copy_in(f.src, f.rel);
        // Packages: Models/<pkg>/... and Imported/<pkg>/... ship whole.
        auto it = f.rel.begin();
        if (!f.root.empty() && it != f.rel.end()) {
            const std::string top = to_lower(it->string());
            auto second = std::next(it);
            if ((top == "models" || top == "imported") && second != f.rel.end() && std::next(second) != f.rel.end()) {
                const auto pkg_rel = std::filesystem::path(*it) / *second;
                const std::string pkg_key = to_lower(pkg_rel.generic_string());
                if (packages_.insert(pkg_key).second) {
                    std::error_code ec;
                    const auto pkg_src = f.root / pkg_rel;
                    for (std::filesystem::recursive_directory_iterator pi(pkg_src, ec), end; !ec && pi != end;
                         pi.increment(ec)) {
                        if (!pi->is_regular_file(ec)) continue;
                        const std::string pe = ext_of(pi->path().filename().string());
                        if (pe == "log" || pe == "bat" || pe == "zip" || pe == "md") continue;
                        copy_in(pi->path(), pkg_rel / pi->path().lexically_relative(pkg_src));
                    }
                }
            }
        }
        // Model sidecar cache.
        const std::string e = ext_of(f.src.filename().string());
        if (e == "glb" || e == "gltf" || e == "fbx" || e == "obj") {
            auto side = f.src;
            side += ".vgeo";
            if (is_file(side)) {
                auto side_rel = f.rel;
                side_rel += ".vgeo";
                copy_in(side, side_rel);
            }
        }
        const std::string shipped = f.rel.generic_string();
        if (shipped != v) renames_[v] = shipped;
        return true;
    }

    void scan_file(const std::filesystem::path& dst_file) {
        const std::string key = to_lower(dst_file.lexically_normal().generic_string());
        if (!scanned_.insert(key).second) return;
        std::error_code ec;
        const auto sz = std::filesystem::file_size(dst_file, ec);
        if (ec || sz > (128ull << 20)) return;
        std::string text;
        if (ext_of(dst_file.filename().string()) == "glb") {
            text = glb_json_chunk(dst_file);
        } else {
            std::ifstream in(dst_file, std::ios::binary);
            std::ostringstream ss;
            ss << in.rdbuf();
            text = ss.str();
        }
        if (text.empty()) return;
        std::filesystem::path rel_dir;
        std::filesystem::path rel_file;
        if (inside(dst_file, dst_, rel_file)) rel_dir = rel_file.parent_path();
        std::vector<Literal> lits;
        extract_literals(text, lits);
        bool needs_rewrite = false;
        for (const auto& l : lits) {
            if (bring(l.value, rel_dir, rel_file.generic_string())) {
                const auto rn = renames_.find(l.value);
                if (rn != renames_.end()) needs_rewrite = true;
            }
        }
        if (needs_rewrite && ext_of(dst_file.filename().string()) != "glb") rewrite_queue_.insert(dst_file);
    }

    // Replace absolute / "Assets/..." references in the exported copies by their shipped relative path.
    void rewrite_paths() {
        for (const auto& f : rewrite_queue_) {
            std::ifstream in(f, std::ios::binary);
            std::ostringstream ss;
            ss << in.rdbuf();
            in.close();
            const std::string text = ss.str();
            std::vector<Literal> lits;
            extract_literals(text, lits);
            std::map<std::string, std::string> repl; // raw literal -> new raw literal
            for (const auto& l : lits) {
                const auto rn = renames_.find(l.value);
                if (rn == renames_.end()) continue;
                // A relative path that already works from this file's folder (glTF buffers) stays as written.
                if (!std::filesystem::path(l.value).is_absolute() && to_lower(l.value).rfind("assets/", 0) != 0) continue;
                repl[std::string(1, l.quote) + l.raw + l.quote] = std::string(1, l.quote) + rn->second + l.quote;
            }
            if (repl.empty()) continue;
            std::string out = text;
            for (const auto& [from, to] : repl) {
                for (usize pos = out.find(from); pos != std::string::npos; pos = out.find(from, pos + to.size())) {
                    out.replace(pos, from.size(), to);
                }
            }
            std::ofstream o(f, std::ios::binary | std::ios::trunc);
            o << out;
            if (o.good()) ++res_.rewritten_files;
        }
    }

    std::filesystem::path project_, engine_, dst_;
    std::deque<std::filesystem::path> queue_;
    std::unordered_set<std::string> done_, scanned_, packages_;
    std::map<std::string, std::string> renames_; // reference as written -> shipped relative path
    std::set<std::filesystem::path> rewrite_queue_;
    CookResult res_;
};

} // namespace guerrilla::cook
