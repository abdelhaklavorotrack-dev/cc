#pragma once

// =====================================================================================
//  NOVA PRISM :: nova::world :: World Partition Streaming & Occlusion Budget (Phase J)
//  - 2D Spatial Grid World Partition with hysteresis load/unload radii & landmark rules
//  - Conservative 64x36 L1-resident CPU Software Occlusion Depth Buffer (Hi-Z)
//  - Screen-size sub-pixel culling & Dynamic Frame-Budget Auto-LOD controller
// =====================================================================================

#include "nova/core/types.hpp"
#include "nova/math/math.hpp"

#include <array>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <map>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace nova::world {

struct WorldStreamingConfig {
    bool enabled = false;                 // Master World Partition Streaming switch
    f32 cell_size_m = 48.0f;              // Spatial partition cell size (meters)
    f32 load_radius_m = 120.0f;           // Distance from camera/player where cells stream in
    f32 unload_margin_m = 24.0f;          // Hysteresis ring to prevent load/unload thrashing
    f32 always_loaded_radius_m = 22.0f;   // Huge landmarks (bounding radius >= this) stay resident

    bool async_disk_prefetch = true;      // Background I/O thread pre-reads upcoming cell assets (disk / .npak)
    f32 prefetch_margin_m = 48.0f;        // Extra ring ahead of load_radius_m for async prefetch
    u32 io_budget_mb = 256u;              // LRU cap (MB) for resident async staging cache

    bool occlusion_culling = true;        // 64x36 conservative software depth occluder test
    u32 max_occluders = 24u;              // Top N largest nearby opaque occluders rasterized
    f32 min_occluder_radius_m = 1.8f;     // Minimum object radius to qualify as a wall/building occluder

    bool screen_size_culling = true;      // Cull tiny distant props below min_screen_px
    f32 min_screen_px = 3.0f;             // Minimum projected pixel diameter to draw

    bool auto_lod_budget = false;         // Dynamically adapt lod_pixel_error to hold target_fps
    f32 target_fps = 60.0f;
};

struct StreamingCellCoord {
    i32 x = 0;
    i32 z = 0;
    auto operator<=>(const StreamingCellCoord&) const = default;
};

struct StreamingCellInfo {
    StreamingCellCoord coord{};
    bool loaded = false;
    u32 entity_count = 0u;
    f32 dist_m = 0.0f;
};

struct StreamingItemProxy {
    u32 entity_index = 0u;
    math::Vec3 center{0.0f, 0.0f, 0.0f};
    math::Vec3 half_extents{0.5f, 0.5f, 0.5f};
    f32 radius = 0.866f;
    bool always_loaded = false;   // Terrain, water, sky, player, lights, selected objects
    bool can_occlude = false;     // Solid opaque box/building/wall suitable as conservative occluder
    std::string asset_rel_path{}; // Optional asset path for background Disk/.npak prefetch
};

struct StreamingStats {
    u32 total_cells = 0u;
    u32 loaded_cells = 0u;
    u32 unloaded_cells = 0u;
    u32 total_entities = 0u;
    u32 visible_entities = 0u;
    u32 streamed_out = 0u;
    u32 screen_size_culled = 0u;
    u32 occluded_culled = 0u;
    u32 occluders_rasterized = 0u;
    u32 prefetched_assets = 0u;
    u32 io_queue_depth = 0u;
    u32 evicted_assets = 0u;
    u32 pak_hits = 0u;
    u32 disk_hits = 0u;
    f32 io_cache_mb = 0.0f;
    f32 eval_ms = 0.0f;
};

class WorldStreamingSystem {
public:
    static constexpr int kOccW = 64;
    static constexpr int kOccH = 36;

    WorldStreamingConfig config{};

    WorldStreamingSystem() = default;
    ~WorldStreamingSystem();
    WorldStreamingSystem(const WorldStreamingSystem&) = delete;
    WorldStreamingSystem& operator=(const WorldStreamingSystem&) = delete;

    void set_assets_root(const std::filesystem::path& root);
    void enqueue_prefetch(std::string_view rel_path);
    [[nodiscard]] bool fetch_prefetched_bytes(std::string_view rel_path, std::vector<u8>& out_bytes);
    void evict_io_cache_to_budget();

    // Evaluates cell residency, rasterizes top large occluders into the 64x36 conservative depth buffer,
    // and fills `out_visible_mask` (1 = render, 0 = streamed out / occluded / sub-pixel culled).
    // `out_resident_mask` (optional): 1 = keep this entity's GPU data (it is drawn, hidden only by occlusion /
    // sub-pixel culling, exempt, or inside the prefetch ring of an unloaded cell); 0 = its cell is unloaded and it is
    // beyond the prefetch ring, so its meshes may be released (render item 7).
    void evaluate(const math::Vec3& focus_pos,
                  const math::Mat4& view_proj,
                  f32 viewport_w,
                  f32 viewport_h,
                  f32 fov_y_rad,
                  std::span<const StreamingItemProxy> items,
                  std::vector<u8>& out_visible_mask,
                  std::vector<u8>* out_resident_mask = nullptr);

    // Optional Dynamic Frame-Budget Auto-LOD adjuster (returns smoothed recommended lod_pixel_error).
    [[nodiscard]] f32 step_auto_lod(f32 current_lod_error, f64 gpu_ms, f32 dt) noexcept;

    [[nodiscard]] const StreamingStats& stats() const noexcept { return stats_; }
    [[nodiscard]] const std::vector<StreamingCellInfo>& cells() const noexcept { return cells_snapshot_; }
    [[nodiscard]] StreamingCellCoord cell_of(const math::Vec3& pos) const noexcept;
    void clear_state() noexcept;

private:
    void clear_depth() noexcept;
    void rasterize_occluder(const StreamingItemProxy& occ, const math::Mat4& view_proj) noexcept;
    [[nodiscard]] bool is_occluded(const StreamingItemProxy& item, const math::Mat4& view_proj) const noexcept;

    std::array<f32, kOccW * kOccH> depth_{};
    std::map<StreamingCellCoord, bool> cell_loaded_{};
    std::vector<StreamingCellInfo> cells_snapshot_{};
    StreamingStats stats_{};

    // Async background Disk / .npak prefetch worker + LRU staging cache
    struct CachedAsset {
        std::vector<u8> bytes{};
        u64 last_touch = 0;
    };
    void ensure_io_worker();
    void io_worker_loop();

    mutable std::mutex io_mtx_{};
    std::condition_variable io_cv_{};
    std::thread io_thread_{};
    bool io_running_ = false;
    bool io_stop_ = false;
    std::filesystem::path assets_root_{};
    std::deque<std::string> io_queue_{};
    std::unordered_set<std::string> io_queued_set_{};
    std::unordered_map<std::string, CachedAsset> io_cache_{};
    u64 io_cache_bytes_ = 0;
    u64 io_touch_seq_ = 0;
    u32 io_evictions_ = 0;
    u32 io_pak_hits_ = 0;
    u32 io_disk_hits_ = 0;
};

} // namespace nova::world
