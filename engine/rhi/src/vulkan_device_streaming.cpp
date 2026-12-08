// Texture mip streaming (render item 4.B).
//
// A streamable texture is a BC asset texture whose full mip chain sits in the GACL .ntex cache. Only mips
// [first_mip, mip_levels) of the chain are in VRAM. Changing that range reallocates the image:
//   - drop mips: allocate a smaller image, copy the levels it keeps GPU-side;
//   - add mips:  a worker thread reads the missing levels from the .ntex file, then the image is reallocated
//                larger, the kept levels are copied GPU-side and the new ones uploaded from staging.
// The copy is recorded into an upload batch, so it costs no CPU wait. The texture handle (and so its bindless
// index) never changes: the new image is written into each frame-in-flight bindless set only after that frame's
// fence (apply_bindless_swaps), and the old image is freed once no set and no pending submission can read it.

#include "vulkan_device_internal.hpp"

namespace nova::rhi::vk_detail {

namespace {

constexpr u32 kAllSlotsMask = (1u << kFramesInFlight) - 1u;

} // namespace

void VulkanDevice::set_texture_streaming(bool enabled, u32 tail_px) {
    stream_enabled_ = enabled;
    stream_tail_px_ = std::clamp(tail_px, 16u, 4096u);
}

Device::TextureStreamInfo VulkanDevice::texture_stream_info(TextureHandle handle) const noexcept {
    TextureStreamInfo out{};
    const Texture* t = const_cast<SlotPool<Texture>&>(textures_).get(handle.id);
    if (!t || !t->stream) return out;
    const Texture::StreamSource& s = *t->stream;
    out.streamable = t->source_state != 2u;
    out.full_width = s.width;
    out.full_height = s.height;
    out.mip_levels = s.mip_levels;
    out.resident_first_mip = t->first_mip;
    out.target_first_mip = t->target_first_mip;
    out.tail_first_mip = stream_tail_first_mip(s.width, s.height, s.mip_levels, stream_tail_px_);
    out.block_bytes = s.bpb;
    out.busy = t->loading_first_mip != ~0u || t->swap_pending;
    return out;
}

bool VulkanDevice::stream_source_ready(Texture& t) {
    if (!t.stream) return false;
    if (t.source_state == 1u) return true;
    // Missing last time: a cache save may have finished since, but do not stat the disk every frame.
    if (t.source_state == 2u && (stream_pump_counter_ % 120u) != 0u) return false;
    const bool ok = ntex_source_exists(*t.stream);
    if (!ok && t.source_state != 2u) ++stream_missing_sources_;
    t.source_state = ok ? 1u : 2u;
    return ok;
}

void VulkanDevice::request_texture_mips(TextureHandle handle, u32 first_mip) {
    Texture* t = textures_.get(handle.id);
    if (!t || !t->stream) return;
    const Texture::StreamSource& s = *t->stream;
    const u32 tail = stream_tail_first_mip(s.width, s.height, s.mip_levels, stream_tail_px_);
    const u32 target = std::min(first_mip, tail);
    const bool changed = target != t->target_first_mip;
    t->target_first_mip = target;
    // Duplicates are removed by the pump; a texture mid-load is re-queued when its result lands.
    if (target != t->first_mip && (changed || t->loading_first_mip == ~0u)) {
        stream_dirty_.push_back(handle.id);
    }
}

void VulkanDevice::start_stream_worker() {
    if (stream_thread_.joinable()) return;
    stream_stop_ = false;
    stream_thread_ = std::thread([this]() {
        for (;;) {
            StreamJob job;
            {
                std::unique_lock<std::mutex> lk(stream_mtx_);
                stream_cv_.wait(lk, [&]() { return stream_stop_ || !stream_jobs_.empty(); });
                if (stream_stop_) break;
                job = std::move(stream_jobs_.front());
                stream_jobs_.pop_front();
            }
            StreamResult r;
            r.id = job.id;
            r.serial = job.serial;
            r.first = job.first;
            r.last = job.last;
            usize disk = 0;
            r.ok = job.src && ntex_read_mips(*job.src, job.first, job.last, r.blocks, disk);
            stream_disk_bytes_.fetch_add(disk, std::memory_order_relaxed);
            {
                std::lock_guard<std::mutex> lk(stream_mtx_);
                stream_results_.push_back(std::move(r));
            }
        }
    });
}

void VulkanDevice::stop_stream_worker() {
    {
        std::lock_guard<std::mutex> lk(stream_mtx_);
        stream_stop_ = true;
        stream_jobs_.clear();
    }
    stream_cv_.notify_all();
    if (stream_thread_.joinable()) stream_thread_.join();
    std::lock_guard<std::mutex> lk(stream_mtx_);
    stream_results_.clear();
    stream_loads_in_flight_ = 0;
}

bool VulkanDevice::stream_reallocate(u32 id, Texture& t, u32 new_first, const u8* blocks, usize block_bytes) {
    const Texture::StreamSource& s = *t.stream;
    if (new_first >= s.mip_levels || new_first == t.first_mip) return false;
    const u32 levels = s.mip_levels - new_first;
    const VkExtent2D ext{std::max(1u, s.width >> new_first), std::max(1u, s.height >> new_first)};
    const u32 add_end = std::min(t.first_mip, s.mip_levels); // new mips come from `blocks`: [new_first, add_end)
    if (new_first < add_end) {
        const u64 need = (bc_block_offset(s.width, s.height, add_end) - bc_block_offset(s.width, s.height, new_first)) *
                         s.bpb;
        if (!blocks || block_bytes < need) return false;
        block_bytes = static_cast<usize>(need);
    } else {
        block_bytes = 0;
    }

    // Staging first: ring_alloc may flush and reopen the batch, which replaces upload_batch_cmd_.
    VkBuffer sbuf = VK_NULL_HANDLE;
    usize soff = 0;
    Buffer fallback{};
    if (block_bytes > 0) {
        void* sptr = nullptr;
        if (block_bytes <= ring_staging_.size && ring_alloc(block_bytes, 16u, sbuf, soff, sptr)) {
            std::memcpy(sptr, blocks, block_bytes);
        } else {
            if (!create_raw_buffer(block_bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, fallback, true)) return false;
            std::memcpy(fallback.mapped, blocks, block_bytes);
            sbuf = fallback.buffer;
            soff = 0;
        }
    }
    VkCommandBuffer cmd = upload_batch_cmd_;
    Image img{};
    if (cmd == VK_NULL_HANDLE ||
        !allocate_image(t.format,
                        VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                        t.aspect, ext, img, levels)) {
        destroy_image(img);
        destroy_raw_buffer(fallback);
        return false;
    }

    constexpr VkPipelineStageFlags2 kAll = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    constexpr VkPipelineStageFlags2 kXfer = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    VkImageMemoryBarrier2 pre[2] = {
        image_barrier(t.image.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                      VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, kAll, VK_ACCESS_2_NONE, kXfer,
                      VK_ACCESS_2_TRANSFER_READ_BIT),
        image_barrier(img.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                      VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE, kXfer,
                      VK_ACCESS_2_TRANSFER_WRITE_BIT),
    };
    pre[0].subresourceRange.levelCount = t.mip_levels;
    pre[1].subresourceRange.levelCount = levels;
    cmd_barriers(cmd, {pre, 2});

    // Levels both images hold: GPU copy.
    std::vector<VkImageCopy> icopies;
    for (u32 m = std::max(new_first, t.first_mip); m < s.mip_levels; ++m) {
        VkImageCopy c{};
        c.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, m - t.first_mip, 0, 1};
        c.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, m - new_first, 0, 1};
        c.extent = {std::max(1u, s.width >> m), std::max(1u, s.height >> m), 1};
        icopies.push_back(c);
    }
    if (!icopies.empty()) {
        vkCmdCopyImage(cmd, t.image.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, img.image,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, static_cast<u32>(icopies.size()), icopies.data());
    }
    // Sharper levels: from the .ntex blocks.
    if (block_bytes > 0) {
        std::vector<VkBufferImageCopy> bcopies;
        usize off = soff;
        for (u32 m = new_first; m < add_end; ++m) {
            VkBufferImageCopy c{};
            c.bufferOffset = off;
            c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, m - new_first, 0, 1};
            c.imageExtent = {std::max(1u, s.width >> m), std::max(1u, s.height >> m), 1};
            bcopies.push_back(c);
            off += static_cast<usize>(bc_mip_blocks(s.width, s.height, m) * s.bpb);
        }
        vkCmdCopyBufferToImage(cmd, sbuf, img.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                               static_cast<u32>(bcopies.size()), bcopies.data());
    }

    VkImageMemoryBarrier2 post[2] = {
        image_barrier(t.image.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                      VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, kXfer, VK_ACCESS_2_NONE, kAll,
                      VK_ACCESS_2_SHADER_SAMPLED_READ_BIT),
        image_barrier(img.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                      VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, kXfer, VK_ACCESS_2_TRANSFER_WRITE_BIT, kAll,
                      VK_ACCESS_2_SHADER_SAMPLED_READ_BIT),
    };
    post[0].subresourceRange.levelCount = t.mip_levels;
    post[1].subresourceRange.levelCount = levels;
    cmd_barriers(cmd, {post, 2});

    if (fallback.buffer) {
        batch_trash_bytes_ += block_bytes;
        batch_trash_.push_back(fallback);
    }

    // Frames already submitted (and the set of the frame about to start) still show the old image.
    BindlessSwap swap;
    swap.id = id;
    swap.serial = t.stream_serial;
    swap.slots_left = kAllSlotsMask;
    swap.old_image = t.image;
    bindless_swaps_.push_back(std::move(swap));

    t.image = img;
    t.extent = ext;
    t.mip_levels = levels;
    t.first_mip = new_first;
    t.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    t.swap_pending = true;
    return true;
}

Device::TextureStreamPump VulkanDevice::pump_texture_streaming(u64 max_upload_bytes) {
    TextureStreamPump out{};
    NOVA_VERIFY(!frame_active_, "pump_texture_streaming must run outside begin_frame/end_frame");
    if (device_lost_) return out;
    ++stream_pump_counter_;

    // 1. Finished disk loads that fit this call's upload budget.
    std::vector<StreamResult> ready;
    {
        std::lock_guard<std::mutex> lk(stream_mtx_);
        u64 bytes = 0;
        while (!stream_results_.empty()) {
            const usize sz = stream_results_.front().blocks.size();
            if (!ready.empty() && bytes + sz > max_upload_bytes) break;
            bytes += sz;
            ready.push_back(std::move(stream_results_.front()));
            stream_results_.pop_front();
        }
    }

    // 2. Decide what to do with the dirty textures (promotions are queued to the worker, drops recorded below).
    std::vector<u32> drops;
    std::vector<StreamJob> jobs;
    {
        std::vector<u32> keep;
        std::sort(stream_dirty_.begin(), stream_dirty_.end());
        stream_dirty_.erase(std::unique(stream_dirty_.begin(), stream_dirty_.end()), stream_dirty_.end());
        for (u32 id : stream_dirty_) {
            Texture* t = textures_.get(id);
            if (!t || !t->stream || t->target_first_mip == t->first_mip) continue;
            if (t->loading_first_mip != ~0u) continue; // re-dirtied when its result lands
            if (t->swap_pending) {
                keep.push_back(id); // previous reallocation still waiting for in-flight frames
                continue;
            }
            if (t->target_first_mip > t->first_mip) {
                drops.push_back(id);
            } else if (stream_source_ready(*t)) {
                StreamJob j;
                j.id = id;
                j.serial = t->stream_serial;
                j.first = t->target_first_mip;
                j.last = t->first_mip;
                j.src = t->stream;
                t->loading_first_mip = j.first;
                jobs.push_back(std::move(j));
            } else {
                t->target_first_mip = t->first_mip; // nothing to load from: stay as is
            }
        }
        stream_dirty_ = std::move(keep);
    }
    if (!jobs.empty()) {
        start_stream_worker();
        {
            std::lock_guard<std::mutex> lk(stream_mtx_);
            for (StreamJob& j : jobs) stream_jobs_.push_back(std::move(j));
            stream_loads_in_flight_ += static_cast<u32>(jobs.size());
        }
        stream_cv_.notify_one();
    }

    // 3. Record the reallocations into one deferred upload batch.
    if (!ready.empty() || !drops.empty()) {
        begin_upload_batch();
        for (StreamResult& r : ready) {
            {
                std::lock_guard<std::mutex> lk(stream_mtx_);
                if (stream_loads_in_flight_ > 0) --stream_loads_in_flight_;
            }
            Texture* t = textures_.get(r.id);
            if (!t || t->stream_serial != r.serial || !t->stream) continue; // destroyed (id maybe reused)
            t->loading_first_mip = ~0u;
            if (!r.ok) {
                t->source_state = 2u;
                ++stream_missing_sources_;
                t->target_first_mip = t->first_mip;
                continue;
            }
            if (t->first_mip == r.last) {
                // The request may have moved while the load ran: apply what is still wanted.
                const u32 apply = std::clamp(t->target_first_mip, r.first, r.last);
                if (apply < r.last) {
                    const usize skip = static_cast<usize>(
                        (bc_block_offset(t->stream->width, t->stream->height, apply) -
                         bc_block_offset(t->stream->width, t->stream->height, r.first)) * t->stream->bpb);
                    if (skip < r.blocks.size() &&
                        stream_reallocate(r.id, *t, apply, r.blocks.data() + skip, r.blocks.size() - skip)) {
                        ++out.promoted;
                        out.uploaded_bytes += r.blocks.size() - skip;
                    }
                }
            }
            if (t->target_first_mip != t->first_mip) stream_dirty_.push_back(r.id);
        }
        for (u32 id : drops) {
            Texture* t = textures_.get(id);
            if (!t || !t->stream || t->swap_pending || t->target_first_mip <= t->first_mip) continue;
            // Dropping is free to undo only if the chain can be read back: never drop without the .ntex.
            if (!stream_source_ready(*t)) {
                t->target_first_mip = t->first_mip;
                continue;
            }
            if (stream_reallocate(id, *t, t->target_first_mip, nullptr, 0)) ++out.evicted;
        }
        end_upload_batch();
    }

    {
        std::lock_guard<std::mutex> lk(stream_mtx_);
        out.loads_in_flight = stream_loads_in_flight_;
    }
    out.swaps_pending = static_cast<u32>(bindless_swaps_.size());
    out.disk_bytes_read = stream_disk_bytes_.load(std::memory_order_relaxed);
    out.missing_sources = stream_missing_sources_;
    return out;
}

} // namespace nova::rhi::vk_detail
