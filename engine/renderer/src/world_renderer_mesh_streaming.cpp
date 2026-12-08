// Mesh streaming (render item 6).
//
// Big static meshes have two residency states:
//   Full  - LOD0 + every LOD in VRAM, BLAS built on LOD0 (what upload_mesh creates).
//   Proxy - only the coarsest LOD in VRAM, BLAS built on it.
// A state change rewrites the GpuMesh in place (buffers, counts, LOD list, BLAS), so every consumer (raster, LOD
// selection, shadows, TLAS, RT hit fetch, NextGen) keeps working unchanged: a proxy mesh simply looks like a mesh
// without LODs. The full chain lives in a content-addressed .nmesh file (mesh_cache.hpp) written on a worker thread
// at upload, and read back on that thread when the camera comes close.
//
// Released (render item 7): a mesh that nothing drew or hinted for `evict_frames` (its world cell is unloaded) frees
// everything, proxy and BLAS included. Its draws are dropped (filter_released_items) until the .nmesh read lands;
// the world partition hints approaching cells early, so that normally happens before they become visible.
//
// When is the full chain needed? Exactly when the LOD selector would pick something finer than the coarsest LOD:
// the coarsest LOD's geometric error, projected to pixels at the mesh's distance, exceeds lod_pixel_error. Promotion
// starts earlier (promote_margin) so the data is there before the selector wants it.

#include "world_renderer_internal.hpp"

#include "nova/core/cpu_profiler.hpp"
#include "nova/renderer/mesh_cache.hpp"

#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

namespace nova::renderer {

namespace {

constexpr u32 kDemoteAfterFrames = 90u;           // must not need the full chain this long before it is dropped
constexpr u64 kMaxQueuedWriteBytes = 768ull << 20; // RAM held by pending cache writes; beyond it meshes stay whole
constexpr u64 kMinPoolBytes = 256ull << 20;

[[nodiscard]] f32 max_axis_scale(const math::Mat4& m) noexcept {
    const auto len = [&](int c) {
        const f32 x = m.m[c][0], y = m.m[c][1], z = m.m[c][2];
        return std::sqrt(x * x + y * y + z * z);
    };
    return std::max({len(0), len(1), len(2), 1e-6f});
}

[[nodiscard]] u64 mesh_bytes(const MeshData& m) noexcept {
    return static_cast<u64>(m.vertices.size()) * sizeof(Vertex) + static_cast<u64>(m.indices.size()) * sizeof(u32);
}

} // namespace

// ---- worker: writes .nmesh files at upload, reads them back for promotion ----
struct WorldRenderer::MeshStreamIo {
    struct WriteJob {
        u32 mesh = 0;
        u64 serial = 0;
        std::filesystem::path path;
        MeshData lod0;
        std::vector<MeshLod> lods;
        u64 bytes = 0;
    };
    struct ReadJob {
        u32 mesh = 0;
        u64 serial = 0;
        std::filesystem::path path;
    };
    struct Done {
        u32 mesh = 0;
        u64 serial = 0;
        bool is_read = false;
        bool ok = false;
        MeshData lod0;
        std::vector<MeshLod> lods;
        u64 file_bytes = 0;
    };

    std::mutex mtx;
    std::condition_variable cv;
    std::thread thread;
    bool stop = false;
    std::deque<WriteJob> writes;
    std::deque<ReadJob> reads;
    std::deque<Done> done;
    u64 queued_write_bytes = 0;

    MeshStreamIo() {
        thread = std::thread([this] { run(); });
    }
    ~MeshStreamIo() {
        {
            std::lock_guard<std::mutex> lk(mtx);
            stop = true;
        }
        cv.notify_all();
        if (thread.joinable()) thread.join();
    }

    void run() {
        for (;;) {
            ReadJob rj;
            WriteJob wj;
            bool is_read = false;
            {
                std::unique_lock<std::mutex> lk(mtx);
                cv.wait(lk, [&] { return stop || !reads.empty() || !writes.empty(); });
                if (stop) return;
                if (!reads.empty()) { // the camera is waiting on reads: they go first
                    rj = std::move(reads.front());
                    reads.pop_front();
                    is_read = true;
                } else {
                    wj = std::move(writes.front());
                    writes.pop_front();
                }
            }
            Done d;
            d.is_read = is_read;
            if (is_read) {
                d.mesh = rj.mesh;
                d.serial = rj.serial;
                d.ok = meshcache::read(rj.path, d.lod0, d.lods);
                std::error_code ec;
                d.file_bytes = d.ok ? static_cast<u64>(std::filesystem::file_size(rj.path, ec)) : 0u;
            } else {
                d.mesh = wj.mesh;
                d.serial = wj.serial;
                std::error_code ec;
                d.ok = std::filesystem::exists(wj.path, ec) || meshcache::write(wj.path, wj.lod0, wj.lods);
            }
            std::lock_guard<std::mutex> lk(mtx);
            if (!is_read) queued_write_bytes -= std::min(queued_write_bytes, wj.bytes);
            done.push_back(std::move(d));
        }
    }
};

void WorldRenderer::destroy_mesh_io(MeshStreamIo* io) { delete io; }

void WorldRenderer::set_mesh_streaming(const MeshStreamingSettings& s) {
    mesh_stream_settings_ = s;
    mesh_stream_settings_.promote_margin = std::clamp(s.promote_margin, 0.1f, 1.0f);
    if (s.enabled && !mesh_io_) {
        mesh_io_ = std::unique_ptr<MeshStreamIo, void (*)(MeshStreamIo*)>(new MeshStreamIo(), &destroy_mesh_io);
    }
}

void WorldRenderer::register_streamable_mesh(u32 index, const MeshData& mesh, const std::vector<MeshLod>& lods) {
    const MeshStreamingSettings& cfg = mesh_stream_settings_;
    if (!cfg.enabled || !mesh_io_ || index >= meshes_.size()) return;
    const GpuMesh& gm = meshes_[index];
    // Water, glass and liquids have special cases all over the frame code; LOD-less meshes have no proxy.
    if (gm.has_water || gm.has_dielectric || gm.gpu_owned || !gm.dynamic.empty() || gm.lods.empty()) return;
    if (mesh_bytes(mesh) < static_cast<u64>(cfg.min_mesh_kb) * 1024u) return;
    // The proxy is gm.lods.back(): find the source level it came from (upload_mesh skips empty LODs).
    const MeshLod* coarsest = nullptr;
    u64 full = mesh_bytes(mesh);
    for (const MeshLod& l : lods) {
        if (l.mesh.vertices.empty() || l.mesh.indices.empty()) continue;
        coarsest = &l;
        full += mesh_bytes(l.mesh);
    }
    if (!coarsest || coarsest->mesh.indices.size() != gm.lods.back().index_count) return;

    MeshStreamIo::WriteJob job;
    {
        std::lock_guard<std::mutex> lk(mesh_io_->mtx);
        if (mesh_io_->queued_write_bytes + full > kMaxQueuedWriteBytes) return; // stays whole, never wrong
        mesh_io_->queued_write_bytes += full;
    }
    if (mesh_stream_.size() < meshes_.size()) mesh_stream_.resize(meshes_.size());
    MeshStreamState& st = mesh_stream_[index];
    st = {};
    st.streamable = true;
    st.serial = ++mesh_stream_serial_;
    st.had_blas = gm.blas.valid();
    st.full_bytes = full;
    st.proxy_bytes = mesh_bytes(coarsest->mesh);
    st.proxy_vertex_count = static_cast<u32>(coarsest->mesh.vertices.size());
    st.proxy_index_count = static_cast<u32>(coarsest->mesh.indices.size());
    st.coarsest_error = coarsest->geometric_error;
    st.hash = meshcache::content_hash(mesh, lods);
    st.path = meshcache::path_for(st.hash);

    job.mesh = index;
    job.serial = st.serial;
    job.path = st.path;
    job.lod0 = mesh;
    job.lods.reserve(lods.size());
    for (const MeshLod& l : lods) {
        if (!l.mesh.vertices.empty() && !l.mesh.indices.empty()) job.lods.push_back(l);
    }
    job.bytes = full;
    {
        std::lock_guard<std::mutex> lk(mesh_io_->mtx);
        mesh_io_->writes.push_back(std::move(job));
    }
    mesh_io_->cv.notify_one();
}

void WorldRenderer::drop_mesh_streaming(u32 index) {
    if (index < mesh_stream_.size()) {
        mesh_stream_[index] = {}; // pending I/O for the old serial is ignored when it lands
        mesh_stream_[index].serial = ++mesh_stream_serial_;
    }
}

bool WorldRenderer::demote_mesh(u32 index) {
    GpuMesh& gm = meshes_[index];
    MeshStreamState& st = mesh_stream_[index];
    if (gm.lods.empty()) return false;
    const GpuMesh::LodLevel proxy = gm.lods.back();
    rhi::BlasHandle proxy_blas{};
    if (st.had_blas && gm.blas.valid()) {
        proxy_blas = device_.create_blas(
            {proxy.vertices, st.proxy_vertex_count, sizeof(Vertex), proxy.indices, proxy.index_count});
        if (!proxy_blas.valid()) return false; // keep the full chain rather than lose ray-traced shadows
    }
    device_.destroy(gm.vertices);
    device_.destroy(gm.indices);
    if (gm.blas.valid()) device_.destroy(gm.blas);
    for (usize i = 0; i + 1 < gm.lods.size(); ++i) {
        device_.destroy(gm.lods[i].vertices);
        device_.destroy(gm.lods[i].indices);
    }
    gm.vertices = proxy.vertices;
    gm.indices = proxy.indices;
    gm.vertex_count = st.proxy_vertex_count;
    gm.index_count = proxy.index_count;
    gm.blas = proxy_blas;
    gm.lods.clear();
    st.proxy = true;
    return true;
}

// Uploads LOD0 + the LOD chain (full) or only the coarsest level (proxy) into `out`. All or nothing.
bool WorldRenderer::upload_mesh_chain(u32 index, const MeshData& lod0, const std::vector<MeshLod>& lods, bool full,
                                      GpuMesh& out) {
    const MeshStreamState& st = mesh_stream_[index];
    const MeshData& base = full ? lod0 : lods.back().mesh;
    out.vertices = device_.create_buffer(
        {base.vertices.size() * sizeof(Vertex), rhi::BufferUsage::Vertex, base.vertices.data(), /*device_local=*/true});
    out.indices = device_.create_buffer(
        {base.indices.size() * sizeof(u32), rhi::BufferUsage::Index, base.indices.data(), /*device_local=*/true});
    out.vertex_count = static_cast<u32>(base.vertices.size());
    out.index_count = static_cast<u32>(base.indices.size());
    bool ok = out.vertices.valid() && out.indices.valid();
    for (usize i = 0; full && ok && i < lods.size(); ++i) {
        GpuMesh::LodLevel lvl;
        lvl.vertices = device_.create_buffer({lods[i].mesh.vertices.size() * sizeof(Vertex), rhi::BufferUsage::Vertex,
                                              lods[i].mesh.vertices.data(), /*device_local=*/true});
        lvl.indices = device_.create_buffer({lods[i].mesh.indices.size() * sizeof(u32), rhi::BufferUsage::Index,
                                             lods[i].mesh.indices.data(), /*device_local=*/true});
        lvl.index_count = static_cast<u32>(lods[i].mesh.indices.size());
        lvl.geometric_error = lods[i].geometric_error;
        ok = lvl.vertices.valid() && lvl.indices.valid();
        out.lods.push_back(lvl);
    }
    if (ok && st.had_blas && (rt_ || rt_async_active_.load(std::memory_order_relaxed))) {
        out.blas = device_.create_blas({out.vertices, out.vertex_count, sizeof(Vertex), out.indices, out.index_count});
        ok = out.blas.valid();
    }
    if (!ok) {
        device_.destroy(out.vertices);
        device_.destroy(out.indices);
        for (const auto& l : out.lods) {
            device_.destroy(l.vertices);
            device_.destroy(l.indices);
        }
        if (out.blas.valid()) device_.destroy(out.blas);
        out = {};
    }
    return ok;
}

bool WorldRenderer::promote_mesh(u32 index, const MeshData& lod0, const std::vector<MeshLod>& lods) {
    GpuMesh& gm = meshes_[index];
    MeshStreamState& st = mesh_stream_[index];
    if (!st.proxy || lods.empty() || lods.back().mesh.indices.size() != st.proxy_index_count) return false;
    GpuMesh fresh;
    if (!upload_mesh_chain(index, lod0, lods, /*full=*/true, fresh)) return false;
    // The proxy's buffers were the coarsest LOD; the freshly uploaded chain carries its own copy.
    device_.destroy(gm.vertices);
    device_.destroy(gm.indices);
    if (gm.blas.valid()) device_.destroy(gm.blas);
    gm.vertices = fresh.vertices;
    gm.indices = fresh.indices;
    gm.vertex_count = fresh.vertex_count;
    gm.index_count = fresh.index_count;
    gm.lods = std::move(fresh.lods);
    gm.blas = fresh.blas;
    st.proxy = false;
    return true;
}

bool WorldRenderer::evict_mesh(u32 index) {
    GpuMesh& gm = meshes_[index];
    MeshStreamState& st = mesh_stream_[index];
    if (st.released) return false;
    device_.destroy(gm.vertices);
    device_.destroy(gm.indices);
    if (gm.blas.valid()) device_.destroy(gm.blas);
    for (const auto& l : gm.lods) {
        device_.destroy(l.vertices);
        device_.destroy(l.indices);
    }
    gm.vertices = {};
    gm.indices = {};
    gm.blas = {};
    gm.lods.clear();
    gm.vertex_count = 0;
    gm.index_count = 0;
    st.released = true;
    st.proxy = false;
    ++released_mesh_count_;
    return true;
}

bool WorldRenderer::restore_mesh(u32 index, const MeshData& lod0, const std::vector<MeshLod>& lods, bool full) {
    GpuMesh& gm = meshes_[index];
    MeshStreamState& st = mesh_stream_[index];
    if (!st.released || lods.empty() || lods.back().mesh.indices.size() != st.proxy_index_count) return false;
    GpuMesh fresh;
    if (!upload_mesh_chain(index, lod0, lods, full, fresh)) return false;
    gm.vertices = fresh.vertices;
    gm.indices = fresh.indices;
    gm.vertex_count = fresh.vertex_count;
    gm.index_count = fresh.index_count;
    gm.lods = std::move(fresh.lods);
    gm.blas = fresh.blas;
    st.released = false;
    st.proxy = !full;
    if (released_mesh_count_ > 0) --released_mesh_count_;
    return true;
}

std::span<const WorldDrawItem> WorldRenderer::filter_released_items(std::span<const WorldDrawItem> items) {
    mesh_stream_stats_.dropped_draws = 0;
    if (released_mesh_count_ == 0u) return items;
    stream_filtered_items_.clear();
    u32 dropped = 0;
    for (const WorldDrawItem& it : items) {
        if (!it.vgeo.valid() && it.mesh.id != 0 && it.mesh.id <= mesh_stream_.size() &&
            mesh_stream_[it.mesh.id - 1].released) {
            ++dropped;
            continue;
        }
        stream_filtered_items_.push_back(it);
    }
    mesh_stream_stats_.dropped_draws = dropped;
    if (dropped == 0u) return items;
    return stream_filtered_items_;
}

void WorldRenderer::update_mesh_streaming(const Camera& camera, f32 screen_h, f32 lod_pixel_error,
                                          std::span<const WorldDrawItem> items) {
    MeshStreamingStats& stats = mesh_stream_stats_;
    const MeshStreamingSettings& cfg = mesh_stream_settings_;
    if (!mesh_io_ || mesh_stream_.empty()) {
        stats.enabled = cfg.enabled;
        return;
    }
    ++mesh_stream_frame_;
    if (mesh_stream_.size() < meshes_.size()) mesh_stream_.resize(meshes_.size());

    // ---- 1. Demand: does anything drawn this frame need a mesh's full chain? ----
    const f32 proj_scale = screen_h / std::max(2.0f * std::tan(camera.fov_y * 0.5f), 1e-4f);
    const f32 thr = lod_pixel_error * cfg.promote_margin;
    for (const WorldDrawItem& item : items) {
        if (item.vgeo.valid() || item.mesh.id == 0 || item.mesh.id > meshes_.size()) continue;
        MeshStreamState& st = mesh_stream_[item.mesh.id - 1];
        if (!st.streamable) continue;
        const GpuMesh& gm = meshes_[item.mesh.id - 1];
        const f32 scale = max_axis_scale(item.transform);
        const math::Vec3 wc = math::transform_point(item.transform, gm.bounds_center);
        const f32 dist = std::max(math::length(camera.position - wc) - gm.bounds_radius * scale, 0.25f);
        // LODs off (lod_pixel_error <= 0) or close enough that a finer LOD would be drawn -> full chain needed.
        const bool need = !(lod_pixel_error > 0.0f) || !cfg.enabled ||
                          st.coarsest_error * scale * (proj_scale / dist) > thr;
        if (st.seen_frame != mesh_stream_frame_) {
            st.seen_frame = mesh_stream_frame_;
            st.need_full = need;
            st.min_dist = dist;
        } else {
            st.need_full = st.need_full || need;
            st.min_dist = std::min(st.min_dist, dist);
        }
    }

    // ---- 2. Finished I/O ----
    const u64 upload_cap = static_cast<u64>(std::max(1u, cfg.upload_mb_per_frame)) << 20;
    std::deque<MeshStreamIo::Done> landed;
    {
        std::lock_guard<std::mutex> lk(mesh_io_->mtx);
        landed.swap(mesh_io_->done);
    }
    std::deque<MeshStreamIo::Done> later;
    u64 uploaded = 0;
    bool batch_open = false;
    auto open_batch = [&] {
        if (!batch_open) {
            device_.begin_upload_batch();
            batch_open = true;
        }
    };
    bool geometry_changed = false;
    for (MeshStreamIo::Done& d : landed) {
        if (d.mesh >= mesh_stream_.size()) continue;
        MeshStreamState& st = mesh_stream_[d.mesh];
        if (st.serial != d.serial || !st.streamable) continue; // mesh replaced or streaming dropped meanwhile
        if (!d.is_read) {
            st.cache_state = d.ok ? 1u : 2u;
            if (d.ok) ++stats.cache_writes; else ++stats.cache_failures;
            continue;
        }
        st.loading = false;
        if (!d.ok) {
            st.cache_state = 2u; // file gone or corrupt: this mesh stays as it is from now on
            ++stats.cache_failures;
            continue;
        }
        stats.disk_bytes_read += d.file_bytes;
        if (st.released) {
            // Back from a released state: proxy unless the camera is already close enough for the full chain.
            const bool full = st.seen_frame == mesh_stream_frame_ && st.need_full;
            open_batch();
            if (restore_mesh(d.mesh, d.lod0, d.lods, full)) {
                ++stats.restored_total;
                geometry_changed = true;
            }
            continue;
        }
        if (!st.proxy) continue;
        const u64 bytes = mesh_bytes(d.lod0) + [&] {
            u64 b = 0;
            for (const MeshLod& l : d.lods) b += mesh_bytes(l.mesh);
            return b;
        }();
        if (uploaded > 0 && uploaded + bytes > upload_cap) {
            st.loading = true; // keep it marked in flight; retried next frame
            later.push_back(std::move(d));
            continue;
        }
        open_batch();
        if (promote_mesh(d.mesh, d.lod0, d.lods)) {
            uploaded += bytes;
            ++stats.promoted_total;
            geometry_changed = true;
        }
    }
    if (!later.empty()) {
        std::lock_guard<std::mutex> lk(mesh_io_->mtx);
        for (auto it = later.rbegin(); it != later.rend(); ++it) mesh_io_->done.push_front(std::move(*it));
    }

    // ---- 3. Pool: full chains resident vs budget ----
    if (cfg.budget_mb > 0u) {
        mesh_pool_bytes_ = static_cast<u64>(cfg.budget_mb) << 20;
    } else if (mesh_pool_bytes_ == 0u || (mesh_stream_frame_ % 30u) == 0u) {
        const rhi::Device::VramStats vr = device_.vram_stats();
        const u64 budget = vr.budget_bytes ? vr.budget_bytes : vr.total_bytes;
        mesh_pool_bytes_ = std::max(budget / 100u * 35u, kMinPoolBytes);
    }
    u64 full_resident = 0;
    for (const MeshStreamState& st : mesh_stream_) {
        if (st.streamable && !st.released && (!st.proxy || st.loading)) full_resident += st.full_bytes;
    }
    const bool over = full_resident > mesh_pool_bytes_;

    // ---- 4. Decide: promote what is needed (nearest first), demote what has not been needed for a while ----
    struct Cand {
        u32 index;
        f32 dist;
    };
    std::vector<Cand> promote, demote, restore;
    std::vector<u32> evict;
    for (u32 i = 0; i < static_cast<u32>(mesh_stream_.size()); ++i) {
        MeshStreamState& st = mesh_stream_[i];
        if (!st.streamable || st.cache_state != 1u) continue;
        const bool seen = st.seen_frame == mesh_stream_frame_;
        const bool unseen_long = !seen && (mesh_stream_frame_ - st.seen_frame) > cfg.unused_frames;
        if (st.released) {
            if ((seen || !cfg.enabled) && !st.loading) restore.push_back({i, seen ? st.min_dist : 1e30f});
            continue;
        }
        // Nothing drew or hinted it for evict_frames: its cell is unloaded -> release everything.
        if (cfg.enabled && cfg.evict_frames > 0u && !seen && !st.loading &&
            (mesh_stream_frame_ - st.seen_frame) > cfg.evict_frames) {
            evict.push_back(i);
            continue;
        }
        // Streaming turned off: everything goes back to full. Briefly unseen: keep as is.
        const bool needed = !cfg.enabled || (seen ? st.need_full : !unseen_long && !st.proxy);
        if (needed) {
            st.coarse_frames = 0;
            if (st.proxy && !st.loading) promote.push_back({i, seen ? st.min_dist : 1e30f});
        } else if (!st.proxy) {
            ++st.coarse_frames;
            if (st.coarse_frames >= kDemoteAfterFrames || unseen_long || over) {
                demote.push_back({i, seen ? st.min_dist : 1e30f});
            }
        }
    }
    // Over budget: farthest first. Otherwise the order does not matter.
    std::sort(demote.begin(), demote.end(), [](const Cand& a, const Cand& b) { return a.dist > b.dist; });
    for (const Cand& c : demote) {
        open_batch();
        if (demote_mesh(c.index)) {
            ++stats.demoted_total;
            geometry_changed = true;
            full_resident -= std::min(full_resident, mesh_stream_[c.index].full_bytes);
        }
    }
    for (u32 i : evict) {
        open_batch();
        if (evict_mesh(i)) {
            ++stats.released_total;
            geometry_changed = true;
        }
    }
    std::sort(promote.begin(), promote.end(), [](const Cand& a, const Cand& b) { return a.dist < b.dist; });
    std::sort(restore.begin(), restore.end(), [](const Cand& a, const Cand& b) { return a.dist < b.dist; });
    u32 queued = 0;
    {
        std::lock_guard<std::mutex> lk(mesh_io_->mtx);
        // Released meshes that came back into view first: until they land their draws are dropped.
        for (auto rit = restore.rbegin(); rit != restore.rend(); ++rit) { // push_front: nearest ends up first
            const Cand& c = *rit;
            MeshStreamState& st = mesh_stream_[c.index];
            st.loading = true;
            mesh_io_->reads.push_front({c.index, st.serial, st.path});
            ++queued;
        }
        for (const Cand& c : promote) {
            MeshStreamState& st = mesh_stream_[c.index];
            if (full_resident + st.full_bytes > mesh_pool_bytes_ && full_resident > 0) break; // nearest got in
            full_resident += st.full_bytes;
            st.loading = true;
            mesh_io_->reads.push_back({c.index, st.serial, st.path});
            ++queued;
        }
    }
    if (queued) mesh_io_->cv.notify_one();
    if (batch_open) device_.end_upload_batch();
    if (geometry_changed) invalidate_shadows(); // cached shadow maps were drawn with the old geometry

    // ---- 5. Stats ----
    stats.enabled = cfg.enabled;
    stats.streamable = stats.full = stats.proxy = stats.loading = stats.released = 0;
    stats.full_bytes = stats.proxy_bytes = stats.saved_bytes = 0;
    for (const MeshStreamState& st : mesh_stream_) {
        if (!st.streamable) continue;
        ++stats.streamable;
        if (st.loading) ++stats.loading;
        if (st.released) {
            ++stats.released;
            stats.saved_bytes += st.full_bytes;
        } else if (st.proxy) {
            ++stats.proxy;
            stats.proxy_bytes += st.proxy_bytes;
            stats.saved_bytes += st.full_bytes - std::min(st.full_bytes, st.proxy_bytes);
        } else {
            ++stats.full;
            stats.full_bytes += st.full_bytes;
        }
    }
    stats.pool_bytes = mesh_pool_bytes_;
}

} // namespace nova::renderer
