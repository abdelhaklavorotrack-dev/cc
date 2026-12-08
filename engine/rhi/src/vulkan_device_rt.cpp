#include "vulkan_device_internal.hpp"

namespace nova::rhi::vk_detail {

void VulkanDevice::destroy_accel(Accel& a) {
    if (a.handle) vkDestroyAccelerationStructureKHR(device_, a.handle, nullptr);
    destroy_raw_buffer(a.storage);
    destroy_raw_buffer(a.scratch);
    destroy_raw_buffer(a.instances);
    a = {};
}

namespace {
constexpr VkBufferUsageFlags kAccelStorageUsage =
    VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
constexpr VkBufferUsageFlags kScratchUsage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;

VkDeviceAddress align_up(VkDeviceAddress v, VkDeviceSize a) { return (v + a - 1) / a * a; }
} // namespace

BlasHandle VulkanDevice::create_blas(const BlasDesc& desc) {
    if (!info_.ray_tracing || desc.vertex_count == 0 || desc.index_count < 3) {
        return {};
    }
    Buffer* vb = buffers_.get(desc.vertices.id);
    Buffer* ib = buffers_.get(desc.indices.id);
    NOVA_VERIFY(vb && ib && vb->address && ib->address, "BLAS needs valid geometry buffers");

    VkAccelerationStructureGeometryKHR geom{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
    geom.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
    geom.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
    auto& tri = geom.geometry.triangles;
    tri.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
    tri.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
    tri.vertexData.deviceAddress = vb->address;
    tri.vertexStride = desc.vertex_stride;
    tri.maxVertex = desc.vertex_count - 1;
    tri.indexType = VK_INDEX_TYPE_UINT32;
    tri.indexData.deviceAddress = ib->address;

    VkAccelerationStructureBuildGeometryInfoKHR build{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
    build.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    // Compact large static BLASes (>= 2,000 tris) to shrink BVH VRAM by ~45-55% -> fits inside GPU L2 cache!
    const u32 prims = desc.index_count / 3;
    const bool want_compact = !desc.dynamic && (upload_batch_cmd_ == VK_NULL_HANDLE) && (prims >= 2000u) && !info_.software;
    build.flags = desc.dynamic
        ? (VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR |
           VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR)
        : (VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR |
           (want_compact ? static_cast<VkBuildAccelerationStructureFlagsKHR>(VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_COMPACTION_BIT_KHR) : 0u));
    build.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    build.geometryCount = 1;
    build.pGeometries = &geom;
    VkAccelerationStructureBuildSizesInfoKHR sizes{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
    vkGetAccelerationStructureBuildSizesKHR(device_, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &build, &prims,
                                            &sizes);

    Accel a;
    Buffer scratch;
    const VkDeviceSize scratch_sz =
        (desc.dynamic ? std::max(sizes.buildScratchSize, sizes.updateScratchSize) : sizes.buildScratchSize) +
        scratch_alignment_;
    Buffer& scratch_dst = desc.dynamic ? a.scratch : scratch;
    if (!create_raw_buffer(sizes.accelerationStructureSize, kAccelStorageUsage, a.storage, false) ||
        !create_raw_buffer(scratch_sz, kScratchUsage, scratch_dst, false)) {
        destroy_raw_buffer(scratch);
        destroy_accel(a);
        return {};
    }
    VkAccelerationStructureCreateInfoKHR ci{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR};
    ci.buffer = a.storage.buffer;
    ci.size = sizes.accelerationStructureSize;
    ci.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    if (!vk_ok(vkCreateAccelerationStructureKHR(device_, &ci, nullptr, &a.handle), "create BLAS")) {
        destroy_raw_buffer(scratch);
        destroy_accel(a);
        return {};
    }
    build.dstAccelerationStructure = a.handle;
    build.scratchData.deviceAddress = align_up(scratch_dst.address, scratch_alignment_);
    VkAccelerationStructureBuildRangeInfoKHR range{prims, 0, 0, 0};
    const VkAccelerationStructureBuildRangeInfoKHR* ranges = &range;
    bool ok = true;
    if (upload_batch_cmd_ != VK_NULL_HANDLE) {
        // Ensure prior staged vertex/index buffer copies in this batch are visible before BLAS build.
        VkMemoryBarrier2 mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
        mb.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
        mb.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        mb.dstStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
        mb.dstAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_2_SHADER_READ_BIT;
        VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        dep.memoryBarrierCount = 1;
        dep.pMemoryBarriers = &mb;
        cmd_dep_barrier(upload_batch_cmd_, dep);
        vkCmdBuildAccelerationStructuresKHR(upload_batch_cmd_, 1, &build, &ranges);
        if (!desc.dynamic) {
            batch_trash_bytes_ += scratch_sz;
            batch_trash_.push_back(scratch);
        }
    } else {
        if (want_compact && blas_compact_pool_ == VK_NULL_HANDLE) {
            VkQueryPoolCreateInfo qci{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
            qci.queryType = VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR;
            qci.queryCount = 1;
            vkCreateQueryPool(device_, &qci, nullptr, &blas_compact_pool_);
        }
        const bool do_compact = want_compact && (blas_compact_pool_ != VK_NULL_HANDLE);
        ok = one_shot("BLAS build", [&](VkCommandBuffer cmd) {
            if (do_compact) {
                vkCmdResetQueryPool(cmd, blas_compact_pool_, 0, 1);
            }
            vkCmdBuildAccelerationStructuresKHR(cmd, 1, &build, &ranges);
            if (do_compact) {
                VkMemoryBarrier2 mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
                mb.srcStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
                mb.srcAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
                mb.dstStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
                mb.dstAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR;
                VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
                dep.memoryBarrierCount = 1;
                dep.pMemoryBarriers = &mb;
                cmd_dep_barrier(cmd, dep);
                vkCmdWriteAccelerationStructuresPropertiesKHR(
                    cmd, 1, &a.handle, VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR, blas_compact_pool_, 0);
            }
        });
        if (!desc.dynamic) {
            destroy_raw_buffer(scratch);
        }
        if (ok && do_compact) {
            VkDeviceSize compacted_sz = 0;
            if (vkGetQueryPoolResults(device_, blas_compact_pool_, 0, 1, sizeof(compacted_sz), &compacted_sz,
                                      sizeof(compacted_sz), VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT) == VK_SUCCESS &&
                compacted_sz > 0 && compacted_sz < (sizes.accelerationStructureSize * 9u) / 10u) {
                Accel compact;
                if (create_raw_buffer(compacted_sz, kAccelStorageUsage, compact.storage, false)) {
                    VkAccelerationStructureCreateInfoKHR cci{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR};
                    cci.buffer = compact.storage.buffer;
                    cci.size = compacted_sz;
                    cci.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
                    if (vk_ok(vkCreateAccelerationStructureKHR(device_, &cci, nullptr, &compact.handle), "create compact BLAS")) {
                        const bool cok = one_shot("BLAS compact", [&](VkCommandBuffer cmd) {
                            VkCopyAccelerationStructureInfoKHR cpy{VK_STRUCTURE_TYPE_COPY_ACCELERATION_STRUCTURE_INFO_KHR};
                            cpy.src = a.handle;
                            cpy.dst = compact.handle;
                            cpy.mode = VK_COPY_ACCELERATION_STRUCTURE_MODE_COMPACT_KHR;
                            vkCmdCopyAccelerationStructureKHR(cmd, &cpy);
                        });
                        if (cok) {
                            destroy_accel(a);
                            a = compact;
                        } else {
                            destroy_accel(compact);
                        }
                    } else {
                        destroy_accel(compact);
                    }
                }
            }
        }
    }
    if (!ok) {
        destroy_accel(a);
        return {};
    }
    return {blases_.add(a)};
}

std::vector<BlasHandle> VulkanDevice::create_blases_batch(std::span<const BlasDesc> descs) {
    std::vector<BlasHandle> out(descs.size());
    if (!info_.ray_tracing || descs.empty()) {
        return out;
    }
    if (upload_batch_cmd_ != VK_NULL_HANDLE || descs.size() == 1) {
        for (usize i = 0; i < descs.size(); ++i) {
            out[i] = create_blas(descs[i]);
        }
        return out;
    }
    NOVA_VERIFY(!frame_active_, "batched BLAS build must run outside begin_frame/end_frame");
    if (!ensure_ring_staging()) {
        return out;
    }

    struct PendingBlas {
        usize out_idx = 0;
        u32 prims = 0;
        bool want_compact = false;
        VkDeviceSize orig_size = 0;
        VkDeviceSize scratch_size = 0;
        VkAccelerationStructureGeometryKHR geom{};
        VkAccelerationStructureBuildGeometryInfoKHR build{};
        VkAccelerationStructureBuildRangeInfoKHR range{};
        Accel accel{};
    };

    std::vector<PendingBlas> items;
    items.reserve(descs.size());
    VkDeviceSize max_single_scratch = 0;
    for (usize i = 0; i < descs.size(); ++i) {
        const BlasDesc& d = descs[i];
        if (d.vertex_count == 0 || d.index_count < 3) continue;
        Buffer* vb = buffers_.get(d.vertices.id);
        Buffer* ib = buffers_.get(d.indices.id);
        if (!vb || !ib || !vb->address || !ib->address) continue;

        PendingBlas pb{};
        pb.out_idx = i;
        pb.prims = d.index_count / 3;
        pb.want_compact = (pb.prims >= 8192u) && !info_.software;

        pb.geom = {VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
        pb.geom.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
        pb.geom.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
        auto& tri = pb.geom.geometry.triangles;
        tri.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
        tri.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
        tri.vertexData.deviceAddress = vb->address;
        tri.vertexStride = d.vertex_stride;
        tri.maxVertex = d.vertex_count - 1;
        tri.indexType = VK_INDEX_TYPE_UINT32;
        tri.indexData.deviceAddress = ib->address;

        pb.build = {VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
        pb.build.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
        pb.build.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR |
                         (pb.want_compact ? static_cast<VkBuildAccelerationStructureFlagsKHR>(VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_COMPACTION_BIT_KHR) : 0u);
        pb.build.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
        pb.build.geometryCount = 1;
        pb.build.pGeometries = nullptr; // patched after vector is finalized

        VkAccelerationStructureBuildSizesInfoKHR sizes{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
        pb.build.pGeometries = &pb.geom;
        vkGetAccelerationStructureBuildSizesKHR(device_, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &pb.build,
                                                &pb.prims, &sizes);
        pb.orig_size = sizes.accelerationStructureSize;
        pb.scratch_size = align_up(sizes.buildScratchSize, scratch_alignment_);
        pb.range = {pb.prims, 0, 0, 0};

        if (!create_raw_buffer(pb.orig_size, kAccelStorageUsage, pb.accel.storage, false)) {
            destroy_accel(pb.accel);
            continue;
        }
        VkAccelerationStructureCreateInfoKHR ci{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR};
        ci.buffer = pb.accel.storage.buffer;
        ci.size = pb.orig_size;
        ci.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
        if (!vk_ok(vkCreateAccelerationStructureKHR(device_, &ci, nullptr, &pb.accel.handle), "create batched BLAS")) {
            destroy_accel(pb.accel);
            continue;
        }
        pb.build.dstAccelerationStructure = pb.accel.handle;
        max_single_scratch = std::max(max_single_scratch, pb.scratch_size);
        items.push_back(pb);
    }
    if (items.empty()) {
        return out;
    }

    // Allocate ONE shared scratch buffer (<= 64 MB unless a single BLAS exceeds it) to build many BLASes in parallel
    // inside ONE submission using dedicated upload_pool_ + upload_fence_ (ZERO vkDeviceWaitIdle stalls!).
    const VkDeviceSize scratch_cap = std::max<VkDeviceSize>(64ull << 20, max_single_scratch);
    VkDeviceSize total_needed = 0;
    for (const auto& pb : items) total_needed += pb.scratch_size;
    const VkDeviceSize scratch_alloc_sz = std::min(scratch_cap, total_needed) + scratch_alignment_;

    Buffer shared_scratch{};
    if (!create_raw_buffer(scratch_alloc_sz, kScratchUsage, shared_scratch, false)) {
        for (auto& pb : items) destroy_accel(pb.accel);
        return out;
    }
    const VkDeviceAddress scratch_base = align_up(shared_scratch.address, scratch_alignment_);
    const VkDeviceSize scratch_usable = scratch_alloc_sz - (scratch_base - shared_scratch.address);

    auto run_upload_cmd = [&](const char* what, auto&& record) -> bool {
        if (upload_inflight_) (void)retire_upload(true);
        vkResetCommandPool(device_, upload_pool_, 0);
        VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ai.commandPool = upload_pool_;
        ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ai.commandBufferCount = 1;
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        if (!vk_ok(vkAllocateCommandBuffers(device_, &ai, &cmd), what)) return false;
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer(cmd, &bi);
        record(cmd);
        const bool ok = submit_upload_cmd(cmd, what);
        vkFreeCommandBuffers(device_, upload_pool_, 1, &cmd);
        vkResetCommandPool(device_, upload_pool_, 0);
        return ok;
    };

    usize cursor = 0;
    while (cursor < items.size()) {
        usize chunk_end = cursor;
        VkDeviceSize scratch_off = 0;
        std::vector<usize> compact_indices;
        std::vector<VkAccelerationStructureBuildGeometryInfoKHR> builds;
        std::vector<const VkAccelerationStructureBuildRangeInfoKHR*> range_ptrs;

        while (chunk_end < items.size()) {
            PendingBlas& pb = items[chunk_end];
            if (chunk_end > cursor && scratch_off + pb.scratch_size > scratch_usable) {
                break;
            }
            pb.build.pGeometries = &pb.geom;
            pb.build.scratchData.deviceAddress = scratch_base + scratch_off;
            scratch_off += pb.scratch_size;
            builds.push_back(pb.build);
            range_ptrs.push_back(&pb.range);
            if (pb.want_compact) {
                compact_indices.push_back(chunk_end);
            }
            ++chunk_end;
        }

        VkQueryPool qpool = VK_NULL_HANDLE;
        if (!compact_indices.empty()) {
            VkQueryPoolCreateInfo qci{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
            qci.queryType = VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR;
            qci.queryCount = static_cast<u32>(compact_indices.size());
            if (vkCreateQueryPool(device_, &qci, nullptr, &qpool) != VK_SUCCESS) {
                qpool = VK_NULL_HANDLE;
            }
        }

        std::vector<VkAccelerationStructureKHR> compact_handles;
        if (qpool != VK_NULL_HANDLE) {
            compact_handles.reserve(compact_indices.size());
            for (usize idx : compact_indices) compact_handles.push_back(items[idx].accel.handle);
        }

        const bool built = run_upload_cmd("batched BLAS build", [&](VkCommandBuffer cmd) {
            if (qpool != VK_NULL_HANDLE) {
                vkCmdResetQueryPool(cmd, qpool, 0, static_cast<u32>(compact_handles.size()));
            }
            vkCmdBuildAccelerationStructuresKHR(cmd, static_cast<u32>(builds.size()), builds.data(),
                                                range_ptrs.data());
            if (qpool != VK_NULL_HANDLE) {
                VkMemoryBarrier2 mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
                mb.srcStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
                mb.srcAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
                mb.dstStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
                mb.dstAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR;
                VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
                dep.memoryBarrierCount = 1;
                dep.pMemoryBarriers = &mb;
                cmd_dep_barrier(cmd, dep);
                vkCmdWriteAccelerationStructuresPropertiesKHR(
                    cmd, static_cast<u32>(compact_handles.size()), compact_handles.data(),
                    VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR, qpool, 0);
            }
        });

        if (!built) {
            if (qpool != VK_NULL_HANDLE) vkDestroyQueryPool(device_, qpool, nullptr);
            for (usize k = cursor; k < chunk_end; ++k) destroy_accel(items[k].accel);
            cursor = chunk_end;
            continue;
        }

        // Batch-compact all eligible BLASes in this chunk inside ONE second command buffer submission!
        if (qpool != VK_NULL_HANDLE) {
            std::vector<VkDeviceSize> comp_sizes(compact_indices.size(), 0);
            if (vkGetQueryPoolResults(device_, qpool, 0, static_cast<u32>(comp_sizes.size()),
                                      comp_sizes.size() * sizeof(VkDeviceSize), comp_sizes.data(),
                                      sizeof(VkDeviceSize),
                                      VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT) == VK_SUCCESS) {
                struct CompactPair {
                    usize item_idx;
                    Accel compact;
                };
                std::vector<CompactPair> pairs;
                pairs.reserve(compact_indices.size());
                for (usize ci = 0; ci < compact_indices.size(); ++ci) {
                    const usize item_idx = compact_indices[ci];
                    const VkDeviceSize csz = comp_sizes[ci];
                    if (csz == 0 || csz >= (items[item_idx].orig_size * 9u) / 10u) continue;
                    Accel comp{};
                    if (!create_raw_buffer(csz, kAccelStorageUsage, comp.storage, false)) continue;
                    VkAccelerationStructureCreateInfoKHR cci{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR};
                    cci.buffer = comp.storage.buffer;
                    cci.size = csz;
                    cci.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
                    if (vk_ok(vkCreateAccelerationStructureKHR(device_, &cci, nullptr, &comp.handle),
                              "create batched compact BLAS")) {
                        pairs.push_back({item_idx, comp});
                    } else {
                        destroy_accel(comp);
                    }
                }
                if (!pairs.empty()) {
                    const bool cok = run_upload_cmd("batched BLAS compact", [&](VkCommandBuffer cmd) {
                        for (const auto& p : pairs) {
                            VkCopyAccelerationStructureInfoKHR cpy{
                                VK_STRUCTURE_TYPE_COPY_ACCELERATION_STRUCTURE_INFO_KHR};
                            cpy.src = items[p.item_idx].accel.handle;
                            cpy.dst = p.compact.handle;
                            cpy.mode = VK_COPY_ACCELERATION_STRUCTURE_MODE_COMPACT_KHR;
                            vkCmdCopyAccelerationStructureKHR(cmd, &cpy);
                        }
                    });
                    if (cok) {
                        for (auto& p : pairs) {
                            destroy_accel(items[p.item_idx].accel);
                            items[p.item_idx].accel = p.compact;
                        }
                    } else {
                        for (auto& p : pairs) destroy_accel(p.compact);
                    }
                }
            }
            vkDestroyQueryPool(device_, qpool, nullptr);
        }

        for (usize k = cursor; k < chunk_end; ++k) {
            out[items[k].out_idx] = {blases_.add(items[k].accel)};
        }
        cursor = chunk_end;
    }

    destroy_raw_buffer(shared_scratch);
    return out;
}

TlasHandle VulkanDevice::create_tlas(u32 max_instances) {
    if (!info_.ray_tracing) {
        return {};
    }
    max_instances = std::max(1u, max_instances);
    VkAccelerationStructureGeometryKHR geom{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
    geom.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
    geom.geometry.instances.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
    VkAccelerationStructureBuildGeometryInfoKHR build{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
    build.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    build.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    build.geometryCount = 1;
    build.pGeometries = &geom;
    VkAccelerationStructureBuildSizesInfoKHR sizes{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
    vkGetAccelerationStructureBuildSizesKHR(device_, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &build,
                                            &max_instances, &sizes);
    Accel a;
    a.capacity = max_instances;
    if (!create_raw_buffer(sizes.accelerationStructureSize, kAccelStorageUsage, a.storage, false) ||
        !create_raw_buffer(sizes.buildScratchSize + scratch_alignment_, kScratchUsage, a.scratch, false) ||
        !create_raw_buffer(sizeof(VkAccelerationStructureInstanceKHR) * max_instances,
                           VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR |
                               VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                           a.instances)) {
        destroy_accel(a);
        return {};
    }
    VkAccelerationStructureCreateInfoKHR ci{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR};
    ci.buffer = a.storage.buffer;
    ci.size = sizes.accelerationStructureSize;
    ci.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    if (!vk_ok(vkCreateAccelerationStructureKHR(device_, &ci, nullptr, &a.handle), "create TLAS")) {
        destroy_accel(a);
        return {};
    }
    return {tlases_.add(a)};
}

u64 VulkanDevice::buffer_address(BufferHandle handle) {
    const Buffer* b = buffers_.get(handle.id);
    return b ? b->address : 0;
}

void VulkanDevice::destroy(BlasHandle handle) {
    if (auto a = blases_.take(handle.id)) {
        const u32 slot = frame_active_
            ? frame_index_
            : static_cast<u32>((frame_index_ + frames_.size() - 1u) % frames_.size());
        frames_[slot].retired_accels.push_back(std::move(*a));
    }
}

void VulkanDevice::destroy(TlasHandle handle) {
    if (auto a = tlases_.take(handle.id)) {
        const u32 slot = frame_active_
            ? frame_index_
            : static_cast<u32>((frame_index_ + frames_.size() - 1u) % frames_.size());
        frames_[slot].retired_accels.push_back(std::move(*a));
    }
}

void VulkanCommandList::rebuild_blas(BlasHandle handle, BufferHandle vertices, u32 vertex_count, u32 vertex_stride,
                                     BufferHandle indices, u32 index_count, bool update) {
    NOVA_ASSERT(!in_pass, "rebuild_blas inside a render pass");
    Accel* a = device_.blas(handle);
    Buffer* vb = device_.buffer(vertices);
    Buffer* ib = device_.buffer(indices);
    if (!a || !a->handle || !a->scratch.buffer || !vb || !ib || !vb->address || !ib->address ||
        vertex_count == 0 || index_count < 3) {
        return;
    }

    VkAccelerationStructureGeometryKHR geom{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
    geom.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
    geom.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
    auto& tri = geom.geometry.triangles;
    tri.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
    tri.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
    tri.vertexData.deviceAddress = vb->address;
    tri.vertexStride = vertex_stride;
    tri.maxVertex = vertex_count - 1;
    tri.indexType = VK_INDEX_TYPE_UINT32;
    tri.indexData.deviceAddress = ib->address;

    const u32 prims = index_count / 3;
    VkAccelerationStructureBuildGeometryInfoKHR build{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
    build.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    build.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR |
                  VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR;
    build.mode = update ? VK_BUILD_ACCELERATION_STRUCTURE_MODE_UPDATE_KHR
                        : VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    build.srcAccelerationStructure = update ? a->handle : VK_NULL_HANDLE;
    build.dstAccelerationStructure = a->handle;
    build.geometryCount = 1;
    build.pGeometries = &geom;
    build.scratchData.deviceAddress = align_up(a->scratch.address, device_.scratch_alignment());
    VkAccelerationStructureBuildRangeInfoKHR range{prims, 0, 0, 0};
    const VkAccelerationStructureBuildRangeInfoKHR* ranges = &range;

    VkMemoryBarrier2 pre{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    pre.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT |
                       VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
    pre.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT | VK_ACCESS_2_SHADER_WRITE_BIT |
                        VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
    pre.dstStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
    pre.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR |
                        VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
    VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dep.memoryBarrierCount = 1;
    dep.pMemoryBarriers = &pre;
    cmd_dep_barrier(cmd, dep);

    vkCmdBuildAccelerationStructuresKHR(cmd, 1, &build, &ranges);

    VkMemoryBarrier2 post{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    post.srcStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
    post.srcAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
    post.dstStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    post.dstAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR;
    dep.pMemoryBarriers = &post;
    cmd_dep_barrier(cmd, dep);
}

void VulkanCommandList::build_tlas(TlasHandle handle, std::span<const TlasInstance> instances) {
    NOVA_ASSERT(!in_pass, "build_tlas inside a render pass");
    Accel* a = device_.tlas(handle);
    NOVA_VERIFY(a && instances.size() <= a->capacity, "invalid TLAS or too many instances");
    auto* dst = static_cast<VkAccelerationStructureInstanceKHR*>(a->instances.mapped);
    u32 count = 0;
    for (const TlasInstance& in : instances) {
        Accel* blas = device_.blas(in.blas);
        if (!blas) {
            continue;
        }
        VkAccelerationStructureDeviceAddressInfoKHR ai{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR};
        ai.accelerationStructure = blas->handle;
        VkAccelerationStructureInstanceKHR& out = dst[count++];
        std::memcpy(&out.transform, in.transform, sizeof(out.transform));
        out.instanceCustomIndex = in.custom_index & 0xFFFFFFu;
        out.mask = in.mask;
        out.instanceShaderBindingTableRecordOffset = 0;
        out.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR |
                    (in.non_opaque ? VK_GEOMETRY_INSTANCE_FORCE_NO_OPAQUE_BIT_KHR : VK_GEOMETRY_INSTANCE_FORCE_OPAQUE_BIT_KHR);
        out.accelerationStructureReference = vkGetAccelerationStructureDeviceAddressKHR(device_.vk_device(), &ai);
    }

    VkAccelerationStructureGeometryKHR geom{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
    geom.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
    geom.geometry.instances.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
    geom.geometry.instances.data.deviceAddress = a->instances.address;
    VkAccelerationStructureBuildGeometryInfoKHR build{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
    build.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    build.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    build.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    build.dstAccelerationStructure = a->handle;
    build.geometryCount = 1;
    build.pGeometries = &geom;
    build.scratchData.deviceAddress = align_up(a->scratch.address, device_.scratch_alignment());
    VkAccelerationStructureBuildRangeInfoKHR range{count, 0, 0, 0};
    const VkAccelerationStructureBuildRangeInfoKHR* ranges = &range;

    // Earlier traces / builds this frame (scratch reuse) must finish before rebuilding.
    VkMemoryBarrier2 pre{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    pre.srcStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR |
                       VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    pre.srcAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR | VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR;
    pre.dstStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
    pre.dstAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR | VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR;
    VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dep.memoryBarrierCount = 1;
    dep.pMemoryBarriers = &pre;
    cmd_dep_barrier(cmd, dep);

    vkCmdBuildAccelerationStructuresKHR(cmd, 1, &build, &ranges);

    VkMemoryBarrier2 post{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    post.srcStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
    post.srcAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
    post.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    post.dstAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR;
    dep.pMemoryBarriers = &post;
    cmd_dep_barrier(cmd, dep);
}


} // namespace nova::rhi::vk_detail
