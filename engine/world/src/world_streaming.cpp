#include "nova/world/world_streaming.hpp"
#include "nova/core/pak_archive.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>

namespace nova::world {

WorldStreamingSystem::~WorldStreamingSystem() {
    {
        std::lock_guard lock(io_mtx_);
        io_stop_ = true;
    }
    io_cv_.notify_all();
    if (io_thread_.joinable()) io_thread_.join();
}

void WorldStreamingSystem::set_assets_root(const std::filesystem::path& root) {
    std::lock_guard lock(io_mtx_);
    assets_root_ = root;
}

void WorldStreamingSystem::ensure_io_worker() {
    if (io_running_) return;
    io_running_ = true;
    io_stop_ = false;
    io_thread_ = std::thread([this]() { io_worker_loop(); });
}

void WorldStreamingSystem::enqueue_prefetch(std::string_view rel_path) {
    if (rel_path.empty() || !config.async_disk_prefetch) return;
    std::string key(rel_path);
    {
        std::lock_guard lock(io_mtx_);
        if (auto it = io_cache_.find(key); it != io_cache_.end()) {
            it->second.last_touch = ++io_touch_seq_;
            return;
        }
        if (io_queued_set_.contains(key)) return;
        ensure_io_worker();
        io_queued_set_.insert(key);
        io_queue_.push_back(std::move(key));
    }
    io_cv_.notify_one();
}

bool WorldStreamingSystem::fetch_prefetched_bytes(std::string_view rel_path, std::vector<u8>& out_bytes) {
    std::lock_guard lock(io_mtx_);
    const auto it = io_cache_.find(std::string(rel_path));
    if (it == io_cache_.end()) return false;
    it->second.last_touch = ++io_touch_seq_;
    out_bytes = it->second.bytes;
    return true;
}

void WorldStreamingSystem::evict_io_cache_to_budget() {
    std::lock_guard lock(io_mtx_);
    const u64 max_bytes = static_cast<u64>(std::clamp(config.io_budget_mb, 32u, 4096u)) * 1024ull * 1024ull;
    while (io_cache_bytes_ > max_bytes && !io_cache_.empty()) {
        auto victim = io_cache_.begin();
        for (auto it = io_cache_.begin(); it != io_cache_.end(); ++it) {
            if (it->second.last_touch < victim->second.last_touch) victim = it;
        }
        io_cache_bytes_ -= static_cast<u64>(victim->second.bytes.size());
        io_cache_.erase(victim);
        ++io_evictions_;
    }
}

void WorldStreamingSystem::io_worker_loop() {
    for (;;) {
        std::string req;
        std::filesystem::path root;
        {
            std::unique_lock lock(io_mtx_);
            io_cv_.wait(lock, [this]() { return io_stop_ || !io_queue_.empty(); });
            if (io_stop_) break;
            req = std::move(io_queue_.front());
            io_queue_.pop_front();
            root = assets_root_;
        }

        std::vector<u8> bytes;
        bool from_pak = false;
        bool loaded = false;
        Result<std::vector<u8>> pak_bytes = nova::fail(Errc::NotFound, "no archive mounted");
        if (nova::pak::global_pak().is_mounted()) pak_bytes = nova::pak::global_pak().read_file(req);
        if (pak_bytes) {
            bytes = std::move(*pak_bytes);
            from_pak = true;
            loaded = true;
        } else {
            std::filesystem::path p(req);
            std::error_code ec;
            if (!p.is_absolute() && !root.empty()) p = root / p;
            if (std::filesystem::exists(p, ec) && std::filesystem::is_regular_file(p, ec)) {
                const u64 fsz = std::filesystem::file_size(p, ec);
                if (!ec && fsz > 0 && fsz <= (64ull << 20)) {
                    std::ifstream ifs(p, std::ios::binary);
                    if (ifs) {
                        bytes.resize(static_cast<usize>(fsz));
                        ifs.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(fsz));
                        loaded = ifs.good();
                    }
                }
            }
        }

        {
            std::lock_guard lock(io_mtx_);
            io_queued_set_.erase(req);
            if (loaded) {
                const u64 sz = static_cast<u64>(bytes.size());
                io_cache_[req] = CachedAsset{std::move(bytes), ++io_touch_seq_};
                io_cache_bytes_ += sz;
                if (from_pak) ++io_pak_hits_;
                else ++io_disk_hits_;
            }
        }
        evict_io_cache_to_budget();
    }
}

StreamingCellCoord WorldStreamingSystem::cell_of(const math::Vec3& pos) const noexcept {
    const f32 cs = std::max(8.0f, config.cell_size_m);
    return StreamingCellCoord{
        static_cast<i32>(std::floor(pos.x / cs)),
        static_cast<i32>(std::floor(pos.z / cs)),
    };
}

void WorldStreamingSystem::clear_state() noexcept {
    cell_loaded_.clear();
    cells_snapshot_.clear();
    stats_ = {};
}

void WorldStreamingSystem::clear_depth() noexcept {
    depth_.fill(1.0f);
}

void WorldStreamingSystem::rasterize_occluder(const StreamingItemProxy& occ, const math::Mat4& view_proj) noexcept {
    // Conservative inner-box projection (shrink by 15% to guarantee zero false occlusion on rotated/chamfered walls)
    const math::Vec3 he = occ.half_extents * 0.85f;
    if (he.x < 0.25f || he.y < 0.25f || he.z < 0.25f) return;

    f32 min_nx = 2.0f, max_nx = -2.0f;
    f32 min_ny = 2.0f, max_ny = -2.0f;
    f32 max_ndc_z = 0.0f;
    int valid_corners = 0;

    for (int i = 0; i < 8; ++i) {
        const math::Vec3 c{
            occ.center.x + ((i & 1) ? he.x : -he.x),
            occ.center.y + ((i & 2) ? he.y : -he.y),
            occ.center.z + ((i & 4) ? he.z : -he.z),
        };
        const math::Vec4 clip = view_proj * math::Vec4{c.x, c.y, c.z, 1.0f};
        if (clip.w <= 0.1f) return; // Intersects near plane: skip conservative occluder rasterization
        const f32 inv_w = 1.0f / clip.w;
        const f32 nx = clip.x * inv_w;
        const f32 ny = clip.y * inv_w;
        const f32 nz = clip.z * inv_w;
        min_nx = std::min(min_nx, nx);
        max_nx = std::max(max_nx, nx);
        min_ny = std::min(min_ny, ny);
        max_ny = std::max(max_ny, ny);
        max_ndc_z = std::max(max_ndc_z, nz);
        ++valid_corners;
    }
    if (valid_corners < 8 || max_ndc_z >= 1.0f || max_ndc_z <= 0.0f) return;

    // Conservative inner screen rect (inset by 1 cell so silhouette edges never falsely occlude)
    const int x0 = std::clamp(static_cast<int>(std::ceil((min_nx * 0.5f + 0.5f) * kOccW)) + 1, 0, kOccW - 1);
    const int x1 = std::clamp(static_cast<int>(std::floor((max_nx * 0.5f + 0.5f) * kOccW)) - 1, 0, kOccW - 1);
    const int y0 = std::clamp(static_cast<int>(std::ceil((min_ny * 0.5f + 0.5f) * kOccH)) + 1, 0, kOccH - 1);
    const int y1 = std::clamp(static_cast<int>(std::floor((max_ny * 0.5f + 0.5f) * kOccH)) - 1, 0, kOccH - 1);
    if (x0 > x1 || y0 > y1) return;

    for (int y = y0; y <= y1; ++y) {
        f32* row = depth_.data() + y * kOccW;
        for (int x = x0; x <= x1; ++x) {
            if (max_ndc_z < row[x]) row[x] = max_ndc_z;
        }
    }
    ++stats_.occluders_rasterized;
}

bool WorldStreamingSystem::is_occluded(const StreamingItemProxy& item, const math::Mat4& view_proj) const noexcept {
    f32 min_nx = 2.0f, max_nx = -2.0f;
    f32 min_ny = 2.0f, max_ny = -2.0f;
    f32 min_ndc_z = 1.0f;

    for (int i = 0; i < 8; ++i) {
        const math::Vec3 c{
            item.center.x + ((i & 1) ? item.half_extents.x : -item.half_extents.x),
            item.center.y + ((i & 2) ? item.half_extents.y : -item.half_extents.y),
            item.center.z + ((i & 4) ? item.half_extents.z : -item.half_extents.z),
        };
        const math::Vec4 clip = view_proj * math::Vec4{c.x, c.y, c.z, 1.0f};
        if (clip.w <= 0.1f) return false; // Straddles near plane -> visible
        const f32 inv_w = 1.0f / clip.w;
        min_nx = std::min(min_nx, clip.x * inv_w);
        max_nx = std::max(max_nx, clip.x * inv_w);
        min_ny = std::min(min_ny, clip.y * inv_w);
        max_ny = std::max(max_ny, clip.y * inv_w);
        min_ndc_z = std::min(min_ndc_z, clip.z * inv_w);
    }
    if (max_nx < -1.0f || min_nx > 1.0f || max_ny < -1.0f || min_ny > 1.0f) return false;

    const int x0 = std::clamp(static_cast<int>(std::floor((min_nx * 0.5f + 0.5f) * kOccW)), 0, kOccW - 1);
    const int x1 = std::clamp(static_cast<int>(std::ceil((max_nx * 0.5f + 0.5f) * kOccW)), 0, kOccW - 1);
    const int y0 = std::clamp(static_cast<int>(std::floor((min_ny * 0.5f + 0.5f) * kOccH)), 0, kOccH - 1);
    const int y1 = std::clamp(static_cast<int>(std::ceil((max_ny * 0.5f + 0.5f) * kOccH)), 0, kOccH - 1);

    // Every covered pixel in the 64x36 buffer must be strictly closer than this object's nearest corner
    const f32 test_z = min_ndc_z - 1e-4f;
    for (int y = y0; y <= y1; ++y) {
        const f32* row = depth_.data() + y * kOccW;
        for (int x = x0; x <= x1; ++x) {
            if (test_z <= row[x]) return false; // At least one pixel is unoccluded
        }
    }
    return true;
}

void WorldStreamingSystem::evaluate(const math::Vec3& focus_pos,
                                    const math::Mat4& view_proj,
                                    f32 viewport_w,
                                    f32 viewport_h,
                                    f32 fov_y_rad,
                                    std::span<const StreamingItemProxy> items,
                                    std::vector<u8>& out_visible_mask,
                                    std::vector<u8>* out_resident_mask) {
    const auto t0 = std::chrono::steady_clock::now();
    stats_ = {};
    stats_.total_entities = static_cast<u32>(items.size());
    out_visible_mask.assign(items.size(), 1u);
    if (out_resident_mask) out_resident_mask->assign(items.size(), 1u);

    // 1. Spatial Grid Partition & Hysteresis Residency Update
    const f32 cs = std::max(8.0f, config.cell_size_m);
    const f32 load_r = std::max(cs, config.load_radius_m);
    const f32 unload_r = load_r + std::max(4.0f, config.unload_margin_m);

    std::map<StreamingCellCoord, u32> cell_counts;
    for (const auto& it : items) {
        ++cell_counts[cell_of(it.center)];
    }

    cells_snapshot_.clear();
    cells_snapshot_.reserve(cell_counts.size());
    for (const auto& [coord, cnt] : cell_counts) {
        const f32 cx = (static_cast<f32>(coord.x) + 0.5f) * cs;
        const f32 cz = (static_cast<f32>(coord.z) + 0.5f) * cs;
        const f32 dist = std::hypot(cx - focus_pos.x, cz - focus_pos.z);
        bool& loaded = cell_loaded_[coord];
        if (!config.enabled) {
            loaded = true;
        } else if (loaded) {
            if (dist > unload_r) loaded = false;
        } else {
            if (dist <= load_r) loaded = true;
        }
        cells_snapshot_.push_back(StreamingCellInfo{coord, loaded, cnt, dist});
        if (loaded) ++stats_.loaded_cells;
        else ++stats_.unloaded_cells;
    }
    stats_.total_cells = static_cast<u32>(cells_snapshot_.size());

    // 2. Rasterize Top N Largest Nearby Solid Occluders into 64x36 Conservative Depth Buffer
    const bool do_occ = config.occlusion_culling && viewport_w > 64.0f && viewport_h > 64.0f;
    if (do_occ) {
        clear_depth();
        struct OccCand { usize idx; f32 score; };
        std::vector<OccCand> cands;
        cands.reserve(32u);
        for (usize i = 0; i < items.size(); ++i) {
            const auto& it = items[i];
            if (!it.can_occlude || it.radius < config.min_occluder_radius_m) continue;
            const f32 dist = std::max(0.5f, math::length(it.center - focus_pos));
            const f32 ang = it.radius / dist;
            if (ang < 0.06f) continue;
            cands.push_back({i, ang});
        }
        std::sort(cands.begin(), cands.end(), [](const OccCand& a, const OccCand& b) { return a.score > b.score; });
        const usize n_occ = std::min(cands.size(), static_cast<usize>(config.max_occluders));
        for (usize oi = 0; oi < n_occ; ++oi) {
            rasterize_occluder(items[cands[oi].idx], view_proj);
        }
    }

    // 3. Per-Entity Streaming + Async Prefetch + Screen-Size + Software Occlusion Pass
    const f32 tan_half = std::max(0.1f, std::tan(std::clamp(fov_y_rad, 0.1f, 2.8f) * 0.5f));
    const f32 proj_scale = (viewport_h * 0.5f) / tan_half;
    const f32 prefetch_r = load_r + std::max(8.0f, config.prefetch_margin_m);

    for (usize i = 0; i < items.size(); ++i) {
        const auto& it = items[i];
        const bool exempt = it.always_loaded || (it.radius >= config.always_loaded_radius_m);

        // Background Disk / .npak prefetch for entities approaching the load boundary
        if (config.enabled && config.async_disk_prefetch && !it.asset_rel_path.empty()) {
            const f32 d2d = std::hypot(it.center.x - focus_pos.x, it.center.z - focus_pos.z);
            if (d2d <= prefetch_r) {
                enqueue_prefetch(it.asset_rel_path);
            }
        }

        // (a) World Partition Grid Streaming
        if (config.enabled && !exempt) {
            const auto coord = cell_of(it.center);
            const auto cit = cell_loaded_.find(coord);
            if (cit != cell_loaded_.end() && !cit->second) {
                out_visible_mask[i] = 0u;
                ++stats_.streamed_out;
                // Approaching cells keep (or start loading) their GPU data before they become visible.
                if (out_resident_mask &&
                    std::hypot(it.center.x - focus_pos.x, it.center.z - focus_pos.z) > prefetch_r + it.radius) {
                    (*out_resident_mask)[i] = 0u;
                }
                continue;
            }
        }

        // (b) Sub-Pixel Screen-Size Culling
        if (config.screen_size_culling && !exempt && viewport_h > 64.0f) {
            const f32 dist = math::length(it.center - focus_pos);
            if (dist > it.radius * 2.0f) {
                const f32 px_diam = (2.0f * it.radius / std::max(dist, 0.1f)) * proj_scale;
                if (px_diam < config.min_screen_px) {
                    out_visible_mask[i] = 0u;
                    ++stats_.screen_size_culled;
                    continue;
                }
            }
        }

        // (c) Conservative 64x36 Software Occlusion Culling
        if (do_occ && !exempt && stats_.occluders_rasterized > 0u) {
            if (is_occluded(it, view_proj)) {
                out_visible_mask[i] = 0u;
                ++stats_.occluded_culled;
                continue;
            }
        }

        ++stats_.visible_entities;
    }

    {
        std::lock_guard lock(io_mtx_);
        stats_.prefetched_assets = static_cast<u32>(io_cache_.size());
        stats_.io_queue_depth = static_cast<u32>(io_queue_.size());
        stats_.evicted_assets = io_evictions_;
        stats_.pak_hits = io_pak_hits_;
        stats_.disk_hits = io_disk_hits_;
        stats_.io_cache_mb = static_cast<f32>(static_cast<f64>(io_cache_bytes_) / (1024.0 * 1024.0));
    }

    const auto t1 = std::chrono::steady_clock::now();
    stats_.eval_ms = std::chrono::duration<f32, std::milli>(t1 - t0).count();
}

f32 WorldStreamingSystem::step_auto_lod(f32 current_lod_error, f64 gpu_ms, f32 dt) noexcept {
    if (!config.auto_lod_budget || gpu_ms <= 0.05) return current_lod_error;
    const f64 budget_ms = 1000.0 / std::clamp(static_cast<f64>(config.target_fps), 30.0, 240.0);
    f32 target = current_lod_error;
    if (gpu_ms > budget_ms * 1.04) {
        target = std::min(4.2f, current_lod_error + 0.65f * dt);
    } else if (gpu_ms < budget_ms * 0.80) {
        target = std::max(0.55f, current_lod_error - 0.35f * dt);
    }
    return std::clamp(target, 0.55f, 4.2f);
}

} // namespace nova::world
