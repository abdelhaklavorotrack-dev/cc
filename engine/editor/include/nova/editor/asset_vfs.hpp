#pragma once

// NOVA Studio 1.0 — Asynchronous Virtual File System (AssetVfs)
// - Zero-stall background directory indexer producing immutable AssetSnapshot objects
// - Real-time Windows OS watcher (ReadDirectoryChangesW) with 150ms event debounce
// - Stable 64-bit GUID registry persisted across renames/moves (.nova_cache/asset_index.tsv)
// - Safe, path-confined file operations (New Folder, Rename, Move, Duplicate, Recycle Bin Delete, Import)

#include "nova/core/types.hpp"

#include <atomic>
#include <condition_variable>
#include <filesystem>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

namespace nova::editor {

enum class AssetType : u8 {
    Folder = 0,
    Model,      // .glb, .gltf
    Texture,    // .png, .jpg, .jpeg, .tga, .bmp, .hdr
    Material,   // .nova.mat.json
    Audio,      // .wav, .ogg, .mp3
    Scene,      // .nova.json
    Prefab,     // .nova.prefab.json
    Animation,  // .nova.anim.json
    Script,     // .lua, .py, .js, .txt
    Other,
};

[[nodiscard]] const char* asset_type_label(AssetType t) noexcept;
[[nodiscard]] AssetType classify_asset_path(const std::filesystem::path& p, bool is_dir) noexcept;

struct AssetEntry {
    u64 guid = 0;
    std::string name;
    std::string name_lower;
    std::string ext_lower;
    std::string rel_path; // POSIX forward-slash relative to root ("" for root)
    std::filesystem::path abs_path;
    AssetType type = AssetType::Other;
    u64 size_bytes = 0;
    i64 mtime_sec = 0;
    u32 child_count = 0;       // for folders
    bool has_vgeo_cache = false;
    u64 vgeo_size_bytes = 0;
};

struct FolderNode {
    std::string name;
    std::string rel_path; // "" for root ("Assets")
    std::filesystem::path abs_path;
    i32 parent = -1;
    u32 depth = 0;
    u32 item_count = 0;
    std::vector<u32> children;
};

struct AssetSnapshot {
    std::filesystem::path root;
    std::string root_label = "Assets";
    std::vector<FolderNode> folders; // index 0 is always root
    std::unordered_map<std::string, u32> folder_by_rel;
    std::unordered_map<std::string, std::vector<AssetEntry>> entries_by_folder;
    std::vector<AssetEntry> all_entries;
    u64 generation = 0;

    [[nodiscard]] const std::vector<AssetEntry>& entries_in(std::string_view folder_rel) const noexcept;
    [[nodiscard]] std::vector<const AssetEntry*> search(std::string_view query,
                                                        std::string_view folder_scope = {},
                                                        bool recursive = true) const;
};

class AssetVfs {
public:
    AssetVfs();
    ~AssetVfs();
    AssetVfs(const AssetVfs&) = delete;
    AssetVfs& operator=(const AssetVfs&) = delete;

    // Binds VFS to `root_dir`, optionally scaffolding standard NOVA Studio folders
    // (Environment, Models, Materials, Textures, Prefabs, Animations, Audio, Scripts).
    // Performs one fast initial snapshot synchronously so UI has data immediately, then
    // hands all future scans & OS watching to background threads.
    void set_root(const std::filesystem::path& root_dir,
                  std::string root_label = "Assets",
                  bool scaffold_default_folders = false,
                  bool enable_watcher = true);

    void shutdown();

    [[nodiscard]] std::filesystem::path root() const;
    [[nodiscard]] std::shared_ptr<const AssetSnapshot> snapshot() const;

    // Non-blocking wakeup for background indexer.
    void request_rescan();
    // Synchronous rebuild (used by unit tests and immediately after user file ops).
    void rescan_now();

    // ---- Security & Path helpers
    [[nodiscard]] bool is_inside_root(const std::filesystem::path& candidate) const;
    [[nodiscard]] static std::string sanitize_filename(std::string_view raw);
    [[nodiscard]] static std::string normalize_rel(const std::filesystem::path& rel);

    // ---- Safe Atomic File Operations (all confined strictly within root)
    [[nodiscard]] std::string create_folder(std::string_view parent_rel,
                                            std::string_view base_name = "New Folder");
    [[nodiscard]] bool rename_entry(std::string_view rel_path, std::string_view new_name,
                                    std::string* out_new_rel = nullptr);
    [[nodiscard]] bool move_entry(std::string_view src_rel, std::string_view dst_folder_rel,
                                  std::string* out_new_rel = nullptr);
    [[nodiscard]] std::string duplicate_entry(std::string_view rel_path);
    [[nodiscard]] bool delete_entry(std::string_view rel_path, bool to_recycle_bin = true);
    [[nodiscard]] std::vector<std::filesystem::path> import_files_into(
        std::string_view folder_rel, std::span<const std::filesystem::path> src_files,
        bool auto_categorize = false);
    [[nodiscard]] std::string create_material_asset(std::string_view folder_rel,
                                                    std::string_view base_name = "New_Material");
    void reveal_in_explorer(std::string_view rel_path) const;

    // ---- Persistent GUID Registry (survives renames & moves!)
    [[nodiscard]] u64 guid_for_path(std::string_view rel_path) const;
    [[nodiscard]] std::string path_for_guid(u64 guid) const;
    [[nodiscard]] std::filesystem::path cache_dir() const;

private:
    std::shared_ptr<AssetSnapshot> build_snapshot_locked(const std::filesystem::path& root_copy,
                                                         const std::string& label_copy);
    void load_registry_locked(const std::filesystem::path& cache_root);
    void save_registry_locked(const std::filesystem::path& cache_root) const;
    u64 ensure_guid_locked(const std::string& rel_path);
    void update_guid_prefix_locked(const std::string& old_rel, const std::string& new_rel);

    void indexer_loop();
    void watcher_loop(std::filesystem::path watch_root, u64 session_token);
    void stop_threads();

    mutable std::mutex state_mtx_;
    std::filesystem::path root_;
    std::filesystem::path cache_dir_;
    std::string root_label_ = "Assets";
    std::shared_ptr<const AssetSnapshot> snapshot_;
    u64 generation_ = 0;

    // GUID <-> rel_path registry (protected by state_mtx_)
    std::unordered_map<std::string, u64> path_to_guid_;
    std::unordered_map<u64, std::string> guid_to_path_;

    // Background indexer coordination
    std::mutex worker_mtx_;
    std::condition_variable worker_cv_;
    bool stop_worker_ = false;
    bool rescan_requested_ = false;
    std::thread indexer_thread_;

    // OS directory watcher coordination
    std::atomic<u64> watcher_session_{0};
    std::atomic<bool> stop_watcher_{false};
    std::thread watcher_thread_;
#ifdef _WIN32
    std::atomic<void*> win_dir_handle_{nullptr};
#endif
};

} // namespace nova::editor
