#include "nova/editor/asset_vfs.hpp"

#include "nova/core/log.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <fstream>
#include <random>
#include <sstream>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#endif

namespace nova::editor {
namespace {

// Zero-throw UTF-8 path conversion (prevents Windows MSVC ANSI codepage std::system_error crashes on Arabic/Unicode filenames!)
std::string path_utf8(const std::filesystem::path& p) noexcept {
    try {
        const auto u8 = p.u8string();
        return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
    } catch (...) {
        return {};
    }
}

std::string path_generic_utf8(const std::filesystem::path& p) noexcept {
    try {
        const auto u8 = p.generic_u8string();
        return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
    } catch (...) {
        return {};
    }
}

std::string to_lower_ascii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        out.push_back(static_cast<char>(std::tolower(c)));
    }
    return out;
}

bool ends_with_ci(std::string_view str, std::string_view suffix) noexcept {
    if (str.size() < suffix.size()) return false;
    const usize off = str.size() - suffix.size();
    for (usize i = 0; i < suffix.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(str[off + i])) !=
            std::tolower(static_cast<unsigned char>(suffix[i]))) {
            return false;
        }
    }
    return true;
}

bool is_hidden_or_internal(const std::filesystem::path& p) {
    const std::string name = path_utf8(p.filename());
    if (name.empty()) return true;
    if (name[0] == '.') return true; // .git, .nova_cache, etc.
    if (ends_with_ci(name, ".vgeo")) return true; // compiled binary geometry sidecar
    if (ends_with_ci(name, ".nova.meta")) return true;
    return false;
}

u64 generate_guid(std::string_view seed_path) {
    // 64-bit FNV-1a mixed with steady_clock + random entropy for collision-free GUIDs
    u64 h = 14695981039346656037ull;
    for (unsigned char c : seed_path) {
        h ^= static_cast<u64>(c);
        h *= 1099511628211ull;
    }
    static std::atomic<u64> seq{1};
    const u64 t = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
    h ^= (t + seq.fetch_add(1, std::memory_order_relaxed) * 0x9e3779b97f4a7c15ull);
    h ^= (h >> 30);
    h *= 0xbf58476d1ce4e5b9ull;
    h ^= (h >> 27);
    h *= 0x94d049bb133111ebull;
    h ^= (h >> 31);
    return h == 0 ? 1ull : h;
}

i64 file_time_to_unix_sec(std::filesystem::file_time_type ft) noexcept {
    using namespace std::chrono;
    return duration_cast<seconds>(ft.time_since_epoch()).count();
}

} // namespace

const char* asset_type_label(AssetType t) noexcept {
    switch (t) {
    case AssetType::Folder:    return "Folder";
    case AssetType::Model:     return "3D Model";
    case AssetType::Texture:   return "Texture";
    case AssetType::Material:  return "Material";
    case AssetType::Audio:     return "Audio";
    case AssetType::Scene:     return "Scene";
    case AssetType::Prefab:    return "Prefab";
    case AssetType::Animation: return "Animation";
    case AssetType::Script:    return "Script";
    case AssetType::Other:
    default:                   return "Asset";
    }
}

AssetType classify_asset_path(const std::filesystem::path& p, bool is_dir) noexcept {
    if (is_dir) return AssetType::Folder;
    const std::string fn = path_utf8(p.filename());
    if (ends_with_ci(fn, ".nova.mat.json"))    return AssetType::Material;
    if (ends_with_ci(fn, ".nova.actor.json") || ends_with_ci(fn, ".nova.prefab.json")) return AssetType::Prefab;
    if (ends_with_ci(fn, ".nova.anim.json"))   return AssetType::Animation;
    if (ends_with_ci(fn, ".nova.json"))        return AssetType::Scene;
    if (ends_with_ci(fn, ".nscene"))           return AssetType::Scene;

    const std::string ext = to_lower_ascii(path_utf8(p.extension()));
    if (ext == ".glb" || ext == ".gltf" || ext == ".obj" || ext == ".fbx") return AssetType::Model;
    if (ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".tga" ||
        ext == ".bmp" || ext == ".hdr" || ext == ".hdri" || ext == ".exr" ||
        ext == ".pfm" || ext == ".rgbe" || ext == ".pic" || ext == ".dds") return AssetType::Texture;
    if (ext == ".wav" || ext == ".ogg" || ext == ".mp3" || ext == ".flac") return AssetType::Audio;
    if (ext == ".lua" || ext == ".py" || ext == ".js" || ext == ".ts" ||
        ext == ".slang" || ext == ".glsl" || ext == ".hlsl") return AssetType::Script;
    return AssetType::Other;
}

const std::vector<AssetEntry>& AssetSnapshot::entries_in(std::string_view folder_rel) const noexcept {
    static const std::vector<AssetEntry> kEmpty;
    const auto it = entries_by_folder.find(std::string(folder_rel));
    return it != entries_by_folder.end() ? it->second : kEmpty;
}

std::vector<const AssetEntry*> AssetSnapshot::search(std::string_view query,
                                                     std::string_view folder_scope,
                                                     bool recursive) const {
    std::vector<const AssetEntry*> out;
    const std::string q = to_lower_ascii(query);
    if (q.empty()) {
        const auto& list = entries_in(folder_scope);
        out.reserve(list.size());
        for (const auto& e : list) out.push_back(&e);
        return out;
    }

    if (!recursive) {
        const auto& list = entries_in(folder_scope);
        for (const auto& e : list) {
            if (e.name_lower.find(q) != std::string::npos) out.push_back(&e);
        }
        return out;
    }

    const std::string prefix = folder_scope.empty() ? std::string{} : (std::string(folder_scope) + "/");
    for (const auto& e : all_entries) {
        if (!prefix.empty() && !e.rel_path.starts_with(prefix)) continue;
        if (e.name_lower.find(q) != std::string::npos || e.ext_lower.find(q) != std::string::npos) {
            out.push_back(&e);
        }
    }
    return out;
}

AssetVfs::AssetVfs() {
    auto empty = std::make_shared<AssetSnapshot>();
    empty->folders.push_back({"Assets", "", {}, -1, 0, 0, {}});
    empty->folder_by_rel[""] = 0;
    snapshot_ = std::move(empty);
}

AssetVfs::~AssetVfs() {
    shutdown();
}

void AssetVfs::stop_threads() {
    {
        std::lock_guard lock(worker_mtx_);
        stop_worker_ = true;
    }
    worker_cv_.notify_all();
    if (indexer_thread_.joinable()) indexer_thread_.join();

    stop_watcher_.store(true, std::memory_order_release);
#ifdef _WIN32
    if (void* h = win_dir_handle_.exchange(nullptr, std::memory_order_acq_rel)) {
        CancelIoEx(static_cast<HANDLE>(h), nullptr);
        CloseHandle(static_cast<HANDLE>(h));
    }
#endif
    if (watcher_thread_.joinable()) watcher_thread_.join();
}

void AssetVfs::shutdown() {
    stop_threads();
    std::lock_guard lock(state_mtx_);
    if (!cache_dir_.empty()) {
        save_registry_locked(cache_dir_);
    }
}

std::string AssetVfs::normalize_rel(const std::filesystem::path& rel) {
    std::string s = path_generic_utf8(rel);
    while (!s.empty() && s.front() == '/') s.erase(s.begin());
    while (!s.empty() && s.back() == '/') s.pop_back();
    if (s == ".") s.clear();
    return s;
}

std::string AssetVfs::sanitize_filename(std::string_view raw) {
    std::string out;
    out.reserve(raw.size());
    for (unsigned char c : raw) {
        if (c < 32u || c == '\\' || c == '/' || c == ':' || c == '*' ||
            c == '?' || c == '"' || c == '<' || c == '>' || c == '|') {
            continue;
        }
        out.push_back(static_cast<char>(c));
    }
    while (!out.empty() && (out.front() == ' ' || out.front() == '.')) out.erase(out.begin());
    while (!out.empty() && (out.back() == ' ' || out.back() == '.')) out.pop_back();
    return out;
}

bool AssetVfs::is_inside_root(const std::filesystem::path& candidate) const {
    std::filesystem::path root_copy;
    {
        std::lock_guard lock(state_mtx_);
        root_copy = root_;
    }
    if (root_copy.empty()) return false;
    std::error_code ec;
    const auto norm_root = std::filesystem::weakly_canonical(root_copy, ec);
    if (ec) return false;
    const auto norm_cand = std::filesystem::weakly_canonical(candidate, ec);
    if (ec) return false;
    auto it_r = norm_root.begin();
    auto it_c = norm_cand.begin();
    for (; it_r != norm_root.end(); ++it_r, ++it_c) {
        if (it_c == norm_cand.end()) return false;
#ifdef _WIN32
        if (to_lower_ascii(it_r->string()) != to_lower_ascii(it_c->string())) return false;
#else
        if (*it_r != *it_c) return false;
#endif
    }
    return true;
}

void AssetVfs::set_root(const std::filesystem::path& root_dir,
                        std::string root_label,
                        bool scaffold_default_folders,
                        bool enable_watcher) {
    stop_threads();

    std::error_code ec;
    std::filesystem::path abs_root = std::filesystem::absolute(root_dir, ec).lexically_normal();
    if (ec) abs_root = root_dir;
    std::filesystem::create_directories(abs_root, ec);

    if (scaffold_default_folders) {
        constexpr std::array<const char*, 8> kDefaultFolders = {
            "Environment", "Models", "Materials", "Textures",
            "Prefabs", "Animations", "Audio", "Scripts",
        };
        for (const char* f : kDefaultFolders) {
            std::filesystem::create_directories(abs_root / f, ec);
        }
    }

    const std::filesystem::path cache_root =
        (abs_root.parent_path().empty() ? abs_root : abs_root.parent_path()) / ".nova_cache";
    std::filesystem::create_directories(cache_root, ec);

    {
        std::lock_guard lock(state_mtx_);
        root_ = abs_root;
        cache_dir_ = cache_root;
        root_label_ = root_label.empty() ? "Assets" : std::move(root_label);
        path_to_guid_.clear();
        guid_to_path_.clear();
        load_registry_locked(cache_dir_);
        snapshot_ = build_snapshot_locked(root_, root_label_);
        save_registry_locked(cache_dir_);
    }

    {
        std::lock_guard lock(worker_mtx_);
        stop_worker_ = false;
        rescan_requested_ = false;
    }
    indexer_thread_ = std::thread(&AssetVfs::indexer_loop, this);

    if (enable_watcher) {
        stop_watcher_.store(false, std::memory_order_release);
        const u64 token = watcher_session_.fetch_add(1, std::memory_order_acq_rel) + 1;
        watcher_thread_ = std::thread(&AssetVfs::watcher_loop, this, abs_root, token);
    }
}

std::filesystem::path AssetVfs::root() const {
    std::lock_guard lock(state_mtx_);
    return root_;
}

std::filesystem::path AssetVfs::cache_dir() const {
    std::lock_guard lock(state_mtx_);
    return cache_dir_;
}

std::shared_ptr<const AssetSnapshot> AssetVfs::snapshot() const {
    std::lock_guard lock(state_mtx_);
    return snapshot_;
}

void AssetVfs::request_rescan() {
    {
        std::lock_guard lock(worker_mtx_);
        rescan_requested_ = true;
    }
    worker_cv_.notify_one();
}

void AssetVfs::rescan_now() {
    std::lock_guard lock(state_mtx_);
    if (root_.empty()) return;
    auto snap = build_snapshot_locked(root_, root_label_);
    snapshot_ = std::move(snap);
    if (!cache_dir_.empty()) save_registry_locked(cache_dir_);
}

void AssetVfs::load_registry_locked(const std::filesystem::path& cache_root) {
    const auto idx_file = cache_root / "asset_index.tsv";
    std::ifstream f(idx_file, std::ios::binary);
    if (!f) return;
    std::string line;
    while (std::getline(f, line)) {
        const usize tab = line.find('\t');
        if (tab == std::string::npos || tab == 0) continue;
        try {
            const u64 guid = std::stoull(line.substr(0, tab));
            std::string rel = line.substr(tab + 1);
            while (!rel.empty() && (rel.back() == '\r' || rel.back() == '\n')) rel.pop_back();
            if (guid != 0 && !rel.empty()) {
                path_to_guid_[rel] = guid;
                guid_to_path_[guid] = rel;
            }
        } catch (...) {
            continue;
        }
    }
}

void AssetVfs::save_registry_locked(const std::filesystem::path& cache_root) const {
    if (cache_root.empty()) return;
    std::error_code ec;
    std::filesystem::create_directories(cache_root, ec);
    const auto tmp = cache_root / "asset_index.tsv.tmp";
    const auto dst = cache_root / "asset_index.tsv";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return;
        for (const auto& [rel, guid] : path_to_guid_) {
            f << guid << '\t' << rel << '\n';
        }
    }
    std::filesystem::rename(tmp, dst, ec);
    if (ec) {
        std::filesystem::copy_file(tmp, dst, std::filesystem::copy_options::overwrite_existing, ec);
        std::filesystem::remove(tmp, ec);
    }
}

u64 AssetVfs::ensure_guid_locked(const std::string& rel_path) {
    if (const auto it = path_to_guid_.find(rel_path); it != path_to_guid_.end()) {
        return it->second;
    }
    u64 g = generate_guid(rel_path);
    while (guid_to_path_.contains(g)) g = generate_guid(rel_path);
    path_to_guid_[rel_path] = g;
    guid_to_path_[g] = rel_path;
    return g;
}

void AssetVfs::update_guid_prefix_locked(const std::string& old_rel, const std::string& new_rel) {
    std::vector<std::pair<std::string, u64>> moved;
    const std::string old_prefix = old_rel + "/";
    for (auto it = path_to_guid_.begin(); it != path_to_guid_.end(); ) {
        if (it->first == old_rel) {
            moved.emplace_back(new_rel, it->second);
            it = path_to_guid_.erase(it);
        } else if (it->first.starts_with(old_prefix)) {
            std::string updated = new_rel + it->first.substr(old_rel.size());
            moved.emplace_back(std::move(updated), it->second);
            it = path_to_guid_.erase(it);
        } else {
            ++it;
        }
    }
    for (auto& [rel, guid] : moved) {
        path_to_guid_[rel] = guid;
        guid_to_path_[guid] = rel;
    }
}

std::shared_ptr<AssetSnapshot> AssetVfs::build_snapshot_locked(const std::filesystem::path& root_copy,
                                                               const std::string& label_copy) {
    auto snap = std::make_shared<AssetSnapshot>();
    snap->root = root_copy;
    snap->root_label = label_copy;

    snap->folders.push_back({label_copy, "", root_copy, -1, 0, 0, {}});
    snap->folder_by_rel[""] = 0;

    std::error_code ec;
    if (!std::filesystem::exists(root_copy, ec) || ec) {
        snap->generation = ++generation_;
        return snap;
    }

    // Breadth-first directory walk (clean, deterministic depth ordering)
    std::vector<u32> queue = {0};
    for (usize qi = 0; qi < queue.size(); ++qi) {
        const u32 f_idx = queue[qi];
        const std::filesystem::path dir_path = snap->folders[f_idx].abs_path;
        const std::string dir_rel = snap->folders[f_idx].rel_path;
        const u32 dir_depth = snap->folders[f_idx].depth;

        std::vector<AssetEntry> entries;
        std::filesystem::directory_iterator it(dir_path, std::filesystem::directory_options::skip_permission_denied, ec);
        if (ec) {
            ec.clear();
            continue;
        }
        for (const auto& de : it) {
            const auto p = de.path();
            if (is_hidden_or_internal(p)) continue;

            std::error_code sec;
            const bool is_dir = de.is_directory(sec);
            if (sec) continue;

            AssetEntry e;
            e.abs_path = p;
            e.name = path_utf8(p.filename());
            e.name_lower = to_lower_ascii(e.name);
            e.ext_lower = is_dir ? std::string{} : to_lower_ascii(path_utf8(p.extension()));
            const std::filesystem::path rel_fs = std::filesystem::relative(p, root_copy, sec);
            e.rel_path = sec ? e.name : normalize_rel(rel_fs);
            e.type = classify_asset_path(p, is_dir);
            e.mtime_sec = file_time_to_unix_sec(de.last_write_time(sec));

            if (!is_dir) {
                e.size_bytes = de.file_size(sec);
                if (e.type == AssetType::Model) {
                    std::filesystem::path vgeo_p = p;
                    vgeo_p += ".vgeo";
                    std::error_code vec;
                    if (std::filesystem::exists(vgeo_p, vec) && !vec) {
                        e.has_vgeo_cache = true;
                        e.vgeo_size_bytes = std::filesystem::file_size(vgeo_p, vec);
                    }
                }
            }
            entries.push_back(std::move(e));
        }

        // Sort: Folders first (A-Z), then Files (A-Z)
        std::sort(entries.begin(), entries.end(), [](const AssetEntry& a, const AssetEntry& b) {
            const bool af = (a.type == AssetType::Folder);
            const bool bf = (b.type == AssetType::Folder);
            if (af != bf) return af > bf;
            return a.name_lower < b.name_lower;
        });

        // Assign stable GUIDs (short lock only if called off-lock; caller already guards or we assign cleanly)
        for (auto& e : entries) {
            e.guid = ensure_guid_locked(e.rel_path);
        }

        snap->folders[f_idx].item_count = static_cast<u32>(entries.size());

        // Register child folders
        for (const auto& e : entries) {
            if (e.type == AssetType::Folder) {
                const u32 child_idx = static_cast<u32>(snap->folders.size());
                snap->folders.push_back({e.name, e.rel_path, e.abs_path,
                                         static_cast<i32>(f_idx), dir_depth + 1, 0, {}});
                snap->folder_by_rel[e.rel_path] = child_idx;
                snap->folders[f_idx].children.push_back(child_idx);
                queue.push_back(child_idx);
            }
            snap->all_entries.push_back(e);
        }
        snap->entries_by_folder[dir_rel] = std::move(entries);
    }

    // Back-fill child_count onto folder entries so folder cards can display item counts
    for (auto& [frel, list] : snap->entries_by_folder) {
        (void)frel;
        for (auto& e : list) {
            if (e.type == AssetType::Folder) {
                if (const auto fit = snap->folder_by_rel.find(e.rel_path); fit != snap->folder_by_rel.end()) {
                    e.child_count = snap->folders[fit->second].item_count;
                }
            }
        }
    }

    snap->generation = ++generation_;
    return snap;
}

void AssetVfs::indexer_loop() {
    while (true) {
        {
            std::unique_lock lock(worker_mtx_);
            worker_cv_.wait(lock, [&] { return stop_worker_ || rescan_requested_; });
            if (stop_worker_) return;
            rescan_requested_ = false;
        }
        // Debounce burst OS events (e.g. copying 50 textures at once)
        std::this_thread::sleep_for(std::chrono::milliseconds(140));
        {
            std::lock_guard lock(worker_mtx_);
            if (stop_worker_) return;
            rescan_requested_ = false;
        }

        std::filesystem::path root_copy;
        std::string label_copy;
        {
            std::lock_guard lock(state_mtx_);
            root_copy = root_;
            label_copy = root_label_;
        }
        if (root_copy.empty()) continue;

        // Build snapshot outside the main UI render path
        std::lock_guard lock(state_mtx_);
        if (root_ == root_copy) {
            snapshot_ = build_snapshot_locked(root_copy, label_copy);
            if (!cache_dir_.empty()) save_registry_locked(cache_dir_);
        }
    }
}

void AssetVfs::watcher_loop(std::filesystem::path watch_root, u64 session_token) {
#ifdef _WIN32
    HANDLE dir = CreateFileW(
        watch_root.c_str(),
        FILE_LIST_DIRECTORY,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS,
        nullptr);
    if (dir == INVALID_HANDLE_VALUE) {
        return;
    }
    win_dir_handle_.store(dir, std::memory_order_release);

    std::vector<u8> buffer(64 * 1024);
    while (!stop_watcher_.load(std::memory_order_acquire) &&
           watcher_session_.load(std::memory_order_acquire) == session_token) {
        DWORD bytes_returned = 0;
        const BOOL ok = ReadDirectoryChangesW(
            dir,
            buffer.data(),
            static_cast<DWORD>(buffer.size()),
            TRUE, // watch subtree
            FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME |
                FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_LAST_WRITE,
            &bytes_returned,
            nullptr,
            nullptr);
        if (!ok) break;
        if (bytes_returned > 0) {
            request_rescan();
        }
    }

    if (void* expected = dir; win_dir_handle_.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel)) {
        CloseHandle(dir);
    }
#else
    (void)watch_root;
    (void)session_token;
#endif
}

std::string AssetVfs::create_folder(std::string_view parent_rel, std::string_view base_name) {
    const std::string clean_base = sanitize_filename(base_name.empty() ? "New Folder" : base_name);
    if (clean_base.empty()) return {};

    std::filesystem::path base_dir;
    {
        std::lock_guard lock(state_mtx_);
        base_dir = parent_rel.empty() ? root_ : (root_ / std::filesystem::path(parent_rel));
    }
    if (!is_inside_root(base_dir)) return {};

    std::error_code ec;
    std::filesystem::path target = base_dir / clean_base;
    for (int n = 2; std::filesystem::exists(target, ec) && n < 1000; ++n) {
        target = base_dir / (clean_base + " (" + std::to_string(n) + ")");
    }
    if (!is_inside_root(target)) return {};
    if (!std::filesystem::create_directories(target, ec) && !std::filesystem::exists(target, ec)) {
        return {};
    }

    std::string new_rel;
    {
        std::lock_guard lock(state_mtx_);
        new_rel = normalize_rel(std::filesystem::relative(target, root_, ec));
        (void)ensure_guid_locked(new_rel);
        snapshot_ = build_snapshot_locked(root_, root_label_);
        save_registry_locked(cache_dir_);
    }
    return new_rel;
}

bool AssetVfs::rename_entry(std::string_view rel_path, std::string_view new_name, std::string* out_new_rel) {
    const std::string clean = sanitize_filename(new_name);
    if (clean.empty() || rel_path.empty()) return false;

    std::filesystem::path src;
    std::filesystem::path root_copy;
    {
        std::lock_guard lock(state_mtx_);
        root_copy = root_;
        src = root_ / std::filesystem::path(rel_path);
    }
    if (!is_inside_root(src)) return false;

    std::error_code ec;
    if (!std::filesystem::exists(src, ec)) return false;
    const std::filesystem::path dst = src.parent_path() / clean;
    if (!is_inside_root(dst)) return false;
    if (src == dst) {
        if (out_new_rel) *out_new_rel = std::string(rel_path);
        return true;
    }
    if (std::filesystem::exists(dst, ec)) return false;

    std::filesystem::rename(src, dst, ec);
    if (ec) return false;

    // Move .vgeo cache alongside renamed model if present
    std::filesystem::path old_vgeo = src; old_vgeo += ".vgeo";
    std::filesystem::path new_vgeo = dst; new_vgeo += ".vgeo";
    if (std::filesystem::exists(old_vgeo, ec)) {
        std::filesystem::rename(old_vgeo, new_vgeo, ec);
    }

    const std::string old_rel = normalize_rel(std::filesystem::path(rel_path));
    const std::string new_rel = normalize_rel(std::filesystem::relative(dst, root_copy, ec));
    {
        std::lock_guard lock(state_mtx_);
        update_guid_prefix_locked(old_rel, new_rel);
        snapshot_ = build_snapshot_locked(root_, root_label_);
        save_registry_locked(cache_dir_);
    }
    if (out_new_rel) *out_new_rel = new_rel;
    return true;
}

bool AssetVfs::move_entry(std::string_view src_rel, std::string_view dst_folder_rel, std::string* out_new_rel) {
    if (src_rel.empty()) return false;
    const std::string old_rel = normalize_rel(std::filesystem::path(src_rel));
    const std::string dst_f   = normalize_rel(std::filesystem::path(dst_folder_rel));
    if (old_rel == dst_f || dst_f.starts_with(old_rel + "/")) return false; // cannot move folder into itself

    std::filesystem::path root_copy;
    {
        std::lock_guard lock(state_mtx_);
        root_copy = root_;
    }
    const std::filesystem::path src = root_copy / std::filesystem::path(old_rel);
    const std::filesystem::path dst_dir = dst_f.empty() ? root_copy : (root_copy / std::filesystem::path(dst_f));
    if (!is_inside_root(src) || !is_inside_root(dst_dir)) return false;

    std::error_code ec;
    if (!std::filesystem::exists(src, ec) || !std::filesystem::is_directory(dst_dir, ec)) return false;

    const std::filesystem::path dst = dst_dir / src.filename();
    if (src == dst) return true;
    if (std::filesystem::exists(dst, ec)) return false;

    std::filesystem::rename(src, dst, ec);
    if (ec) return false;

    std::filesystem::path old_vgeo = src; old_vgeo += ".vgeo";
    std::filesystem::path new_vgeo = dst; new_vgeo += ".vgeo";
    if (std::filesystem::exists(old_vgeo, ec)) {
        std::filesystem::rename(old_vgeo, new_vgeo, ec);
    }

    const std::string new_rel = normalize_rel(std::filesystem::relative(dst, root_copy, ec));
    {
        std::lock_guard lock(state_mtx_);
        update_guid_prefix_locked(old_rel, new_rel);
        snapshot_ = build_snapshot_locked(root_, root_label_);
        save_registry_locked(cache_dir_);
    }
    if (out_new_rel) *out_new_rel = new_rel;
    return true;
}

std::string AssetVfs::duplicate_entry(std::string_view rel_path) {
    if (rel_path.empty()) return {};
    std::filesystem::path root_copy;
    {
        std::lock_guard lock(state_mtx_);
        root_copy = root_;
    }
    const std::filesystem::path src = root_copy / std::filesystem::path(rel_path);
    if (!is_inside_root(src)) return {};

    std::error_code ec;
    if (!std::filesystem::exists(src, ec)) return {};

    const std::string stem = path_utf8(src.stem());
    const std::string ext  = path_utf8(src.extension());
    std::filesystem::path dst = src.parent_path() / (stem + "_Copy" + ext);
    for (int n = 2; std::filesystem::exists(dst, ec) && n < 1000; ++n) {
        dst = src.parent_path() / (stem + "_Copy" + std::to_string(n) + ext);
    }
    if (!is_inside_root(dst)) return {};

    std::filesystem::copy(src, dst, std::filesystem::copy_options::recursive, ec);
    if (ec) return {};

    std::string new_rel;
    {
        std::lock_guard lock(state_mtx_);
        new_rel = normalize_rel(std::filesystem::relative(dst, root_copy, ec));
        (void)ensure_guid_locked(new_rel);
        snapshot_ = build_snapshot_locked(root_, root_label_);
        save_registry_locked(cache_dir_);
    }
    return new_rel;
}

bool AssetVfs::delete_entry(std::string_view rel_path, bool to_recycle_bin) {
    if (rel_path.empty()) return false;
    std::filesystem::path root_copy;
    {
        std::lock_guard lock(state_mtx_);
        root_copy = root_;
    }
    const std::filesystem::path target = root_copy / std::filesystem::path(rel_path);
    if (!is_inside_root(target) || target == root_copy) return false;

    std::error_code ec;
    if (!std::filesystem::exists(target, ec)) return false;

    bool ok = false;
#ifdef _WIN32
    if (to_recycle_bin) {
        std::wstring wpath = target.wstring();
        wpath.push_back(L'\0');
        wpath.push_back(L'\0'); // double-null terminated for SHFileOperationW
        SHFILEOPSTRUCTW op{};
        op.wFunc = FO_DELETE;
        op.pFrom = wpath.c_str();
        op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_SILENT;
        ok = (SHFileOperationW(&op) == 0 && !op.fAnyOperationsAborted);
    }
#else
    (void)to_recycle_bin;
#endif
    if (!ok) {
        std::filesystem::remove_all(target, ec);
        ok = !ec;
    }
    if (!ok) return false;

    const std::string norm = normalize_rel(std::filesystem::path(rel_path));
    {
        std::lock_guard lock(state_mtx_);
        const std::string prefix = norm + "/";
        for (auto it = path_to_guid_.begin(); it != path_to_guid_.end(); ) {
            if (it->first == norm || it->first.starts_with(prefix)) {
                guid_to_path_.erase(it->second);
                it = path_to_guid_.erase(it);
            } else {
                ++it;
            }
        }
        snapshot_ = build_snapshot_locked(root_, root_label_);
        save_registry_locked(cache_dir_);
    }
    return true;
}

std::vector<std::filesystem::path> AssetVfs::import_files_into(
    std::string_view folder_rel, std::span<const std::filesystem::path> src_files, bool auto_categorize) {
    std::vector<std::filesystem::path> imported;
    std::filesystem::path root_copy;
    {
        std::lock_guard lock(state_mtx_);
        root_copy = root_;
    }
    if (root_copy.empty()) return imported;

    std::error_code ec;
    for (const auto& src : src_files) {
        if (src.empty() || !std::filesystem::exists(src, ec)) continue;
        const AssetType t = classify_asset_path(src, false);

        // ---- SMART 3D MODEL PACKAGER:
        // Importing a 3D model (.glb / .gltf) automatically creates a clean self-contained folder:
        //   <Base>/<ModelName>/
        //     ├── Model/<ModelName>.glb
        //     ├── Textures/          (auto-copies sibling textures if present!)
        //     └── Materials/<ModelName>.nova.mat.json  (Smart PBR Material Config!)
        if (t == AssetType::Model) {
            std::filesystem::path base_dir = folder_rel.empty()
                ? (auto_categorize ? (root_copy / "Models") : root_copy)
                : (root_copy / std::filesystem::path(folder_rel));
            const std::string clean_stem = sanitize_filename(path_utf8(src.stem()));
            const std::string pkg_name = clean_stem.empty() ? "Model" : clean_stem;

            // Fast deduplication: if this exact model (same filename, byte size & mtime) is ALREADY packaged
            // under Assets/Models/<pkg_name>[_N]/Model/, reuse it in 0 ms -> ZERO redundant 500MB copy
            // and INSTANT .vgeo disk cache hit!
            std::error_code sec;
            const u64 src_sz = std::filesystem::file_size(src, sec);
            const auto src_mtime = std::filesystem::last_write_time(src, sec);
            bool reused = false;
            if (!sec) {
                for (int n = 1; n < 1000; ++n) {
                    const std::filesystem::path cand_dir =
                        (n == 1) ? (base_dir / pkg_name) : (base_dir / (pkg_name + "_" + std::to_string(n)));
                    if (!std::filesystem::exists(cand_dir, sec)) break;
                    const std::filesystem::path cand_model = cand_dir / "Model" / src.filename();
                    if (std::filesystem::exists(cand_model, sec) && !sec) {
                        const u64 csz = std::filesystem::file_size(cand_model, sec);
                        const auto cmtime = std::filesystem::last_write_time(cand_model, sec);
                        if (!sec && csz == src_sz && cmtime == src_mtime) {
                            imported.push_back(cand_model);
                            reused = true;
                            break;
                        }
                    }
                }
            }
            if (reused) continue;

            std::filesystem::path pkg_dir = base_dir / pkg_name;
            for (int n = 2; std::filesystem::exists(pkg_dir, ec) && n < 1000; ++n) {
                pkg_dir = base_dir / (pkg_name + "_" + std::to_string(n));
            }
            const std::filesystem::path model_dir = pkg_dir / "Model";
            const std::filesystem::path tex_dir   = pkg_dir / "Textures";
            const std::filesystem::path mat_dir   = pkg_dir / "Materials";
            if (!is_inside_root(pkg_dir)) continue;
            std::filesystem::create_directories(model_dir, ec);
            std::filesystem::create_directories(tex_dir, ec);
            std::filesystem::create_directories(mat_dir, ec);

            const std::filesystem::path dst_model = model_dir / src.filename();
            std::filesystem::copy_file(src, dst_model, std::filesystem::copy_options::overwrite_existing, ec);
            if (ec) continue;
            // Preserve source mtime so dedup & .vgeo cache fingerprints match!
            if (!sec) {
                std::error_code tec;
                std::filesystem::last_write_time(dst_model, src_mtime, tec);
            }
            // Carry over any sibling .vgeo cache alongside the source GLB if present!
            {
                std::filesystem::path src_vgeo = src;
                src_vgeo += ".vgeo";
                std::error_code vec;
                if (std::filesystem::exists(src_vgeo, vec) && !vec) {
                    std::filesystem::path dst_vgeo = dst_model;
                    dst_vgeo += ".vgeo";
                    std::filesystem::copy_file(src_vgeo, dst_vgeo, std::filesystem::copy_options::overwrite_existing, vec);
                }
            }
            imported.push_back(dst_model);

            // OBJ: its materials live in .mtl files next to it (referenced by name) -> copy them beside the model.
            {
                std::string mext = to_lower_ascii(path_utf8(src.extension()));
                if (mext == ".obj") {
                    std::error_code mec;
                    for (const auto& de : std::filesystem::directory_iterator(
                             src.parent_path(), std::filesystem::directory_options::skip_permission_denied, mec)) {
                        if (mec) break;
                        if (!de.is_regular_file(mec)) continue;
                        if (to_lower_ascii(path_utf8(de.path().extension())) != ".mtl") continue;
                        std::filesystem::copy_file(de.path(), model_dir / de.path().filename(),
                                                   std::filesystem::copy_options::overwrite_existing, mec);
                        mec.clear();
                    }
                }
            }

            // Copy sibling .bin if .gltf, plus auto-detect & copy sibling PBR textures into Textures/
            std::string tex_albedo, tex_normal, tex_rough, tex_metal, tex_ao;
            const std::filesystem::path src_parent = src.parent_path();
            const std::string stem_lo = to_lower_ascii(path_utf8(src.stem()));
            auto collect_textures_from = [&](const std::filesystem::path& scan_dir, bool require_stem_match) {
                if (!std::filesystem::exists(scan_dir, ec) || !std::filesystem::is_directory(scan_dir, ec)) return;
                for (const auto& de : std::filesystem::directory_iterator(scan_dir, std::filesystem::directory_options::skip_permission_denied, ec)) {
                    if (ec) { ec.clear(); continue; }
                    if (!de.is_regular_file(ec) || ec) { ec.clear(); continue; }
                    const std::filesystem::path p = de.path();
                    const std::string ext_l = to_lower_ascii(path_utf8(p.extension()));
                    if (ext_l == ".bin") {
                        std::filesystem::copy_file(p, model_dir / p.filename(),
                                                   std::filesystem::copy_options::overwrite_existing, ec);
                        continue;
                    }
                    if (classify_asset_path(p, false) != AssetType::Texture) continue;
                    const std::string fn_lo = to_lower_ascii(path_utf8(p.filename()));
                    if (require_stem_match && fn_lo.find(stem_lo) == std::string::npos) continue;
                    const std::filesystem::path dst_tex = tex_dir / p.filename();
                    std::filesystem::copy_file(p, dst_tex, std::filesystem::copy_options::overwrite_existing, ec);
                    if (!ec) {
                        const std::string rel_tex = normalize_rel(std::filesystem::relative(dst_tex, root_copy, ec));
                        if (tex_normal.empty() && (fn_lo.find("norm") != std::string::npos || fn_lo.find("nrm") != std::string::npos)) {
                            tex_normal = rel_tex;
                        } else if (tex_rough.empty() && (fn_lo.find("rough") != std::string::npos || fn_lo.find("rgh") != std::string::npos || fn_lo.find("orm") != std::string::npos)) {
                            tex_rough = rel_tex;
                        } else if (tex_metal.empty() && (fn_lo.find("metal") != std::string::npos || fn_lo.find("met") != std::string::npos)) {
                            tex_metal = rel_tex;
                        } else if (tex_ao.empty() && (fn_lo.find("ao") != std::string::npos || fn_lo.find("occ") != std::string::npos || fn_lo.find("height") != std::string::npos)) {
                            tex_ao = rel_tex;
                        } else if (tex_albedo.empty()) {
                            tex_albedo = rel_tex;
                        }
                    }
                }
            };
            collect_textures_from(src_parent, true);
            collect_textures_from(src_parent / "textures", false);
            collect_textures_from(src_parent / "Textures", false);

            // Generate Smart Material Config (.nova.mat.json) linked to the model & detected textures!
            const std::string rel_model = normalize_rel(std::filesystem::relative(dst_model, root_copy, ec));
            const std::filesystem::path dst_mat = mat_dir / (pkg_name + ".nova.mat.json");
            {
                std::ofstream mf(dst_mat, std::ios::binary | std::ios::trunc);
                if (mf) {
                    mf << "{\n"
                       << "  \"name\": \"" << pkg_name << "\",\n"
                       << "  \"model_ref\": \"" << rel_model << "\",\n"
                       << "  \"albedo\": [0.82, 0.84, 0.88, 1.0],\n"
                       << "  \"metallic\": 0.15,\n"
                       << "  \"roughness\": 0.42,\n"
                       << "  \"normal_scale\": 1.0,\n"
                       << "  \"ao_strength\": 1.0,\n"
                       << "  \"pom_depth\": 0.0,\n"
                       << "  \"uv_tile\": 1.0,\n"
                       << "  \"emissive\": [0.0, 0.0, 0.0],\n"
                       << "  \"textures\": {\n"
                       << "    \"albedo\": \"" << tex_albedo << "\",\n"
                       << "    \"normal\": \"" << tex_normal << "\",\n"
                       << "    \"roughness\": \"" << tex_rough << "\",\n"
                       << "    \"metallic\": \"" << tex_metal << "\",\n"
                       << "    \"ao\": \"" << tex_ao << "\"\n"
                       << "  }\n"
                       << "}\n";
                }
            }
            continue;
        }

        std::filesystem::path dst_dir = folder_rel.empty() ? root_copy : (root_copy / std::filesystem::path(folder_rel));
        if (auto_categorize && folder_rel.empty()) {
            switch (t) {
            case AssetType::Model:    dst_dir = root_copy / "Models"; break;
            case AssetType::Texture:  dst_dir = root_copy / "Textures"; break;
            case AssetType::Audio:    dst_dir = root_copy / "Audio"; break;
            case AssetType::Material: dst_dir = root_copy / "Materials"; break;
            case AssetType::Script:   dst_dir = root_copy / "Scripts"; break;
            default: break;
            }
        }
        if (!is_inside_root(dst_dir)) continue;
        std::filesystem::create_directories(dst_dir, ec);

        std::filesystem::path dst = dst_dir / src.filename();
        // If already inside destination, keep as-is
        if (std::filesystem::weakly_canonical(src, ec) == std::filesystem::weakly_canonical(dst, ec)) {
            imported.push_back(dst);
            continue;
        }
        const std::string stem = path_utf8(src.stem());
        const std::string ext  = path_utf8(src.extension());
        for (int n = 2; std::filesystem::exists(dst, ec) && n < 1000; ++n) {
            dst = dst_dir / (stem + "_" + std::to_string(n) + ext);
        }
        std::filesystem::copy_file(src, dst, std::filesystem::copy_options::overwrite_existing, ec);
        if (!ec) {
            imported.push_back(dst);
        }
    }

    if (!imported.empty()) {
        rescan_now();
    }
    return imported;
}

std::string AssetVfs::create_material_asset(std::string_view folder_rel, std::string_view base_name) {
    const std::string clean = sanitize_filename(base_name.empty() ? "New_Material" : base_name);
    if (clean.empty()) return {};
    std::filesystem::path root_copy;
    {
        std::lock_guard lock(state_mtx_);
        root_copy = root_;
    }
    const std::filesystem::path dir = folder_rel.empty() ? root_copy : (root_copy / std::filesystem::path(folder_rel));
    if (!is_inside_root(dir)) return {};

    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    std::filesystem::path dst = dir / (clean + ".nova.mat.json");
    for (int n = 2; std::filesystem::exists(dst, ec) && n < 1000; ++n) {
        dst = dir / (clean + "_" + std::to_string(n) + ".nova.mat.json");
    }
    {
        std::ofstream f(dst, std::ios::binary | std::ios::trunc);
        if (!f) return {};
        f << "{\n"
          << "  \"name\": \"" << path_utf8(dst.stem()) << "\",\n"
          << "  \"albedo\": [0.78, 0.80, 0.84, 1.0],\n"
          << "  \"metallic\": 0.0,\n"
          << "  \"roughness\": 0.42,\n"
          << "  \"emissive\": [0.0, 0.0, 0.0]\n"
          << "}\n";
    }
    rescan_now();
    return normalize_rel(std::filesystem::relative(dst, root_copy, ec));
}

void AssetVfs::reveal_in_explorer(std::string_view rel_path) const {
    std::filesystem::path target;
    {
        std::lock_guard lock(state_mtx_);
        target = rel_path.empty() ? root_ : (root_ / std::filesystem::path(rel_path));
    }
    if (target.empty()) return;
#ifdef _WIN32
    const std::wstring arg = L"/select,\"" + target.wstring() + L"\"";
    ShellExecuteW(nullptr, L"open", L"explorer.exe", arg.c_str(), nullptr, SW_SHOWNORMAL);
#endif
}

u64 AssetVfs::guid_for_path(std::string_view rel_path) const {
    std::lock_guard lock(state_mtx_);
    const auto it = path_to_guid_.find(std::string(rel_path));
    return it != path_to_guid_.end() ? it->second : 0ull;
}

std::string AssetVfs::path_for_guid(u64 guid) const {
    std::lock_guard lock(state_mtx_);
    const auto it = guid_to_path_.find(guid);
    return it != guid_to_path_.end() ? it->second : std::string{};
}

} // namespace nova::editor
