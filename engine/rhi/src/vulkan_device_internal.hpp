#pragma once

// Vulkan 1.3 backend for the RHI: dynamic rendering + synchronization2, volk-loaded entry points.
// Simplifications to revisit with profiling (ADR 0008): one allocation per resource, host-visible
// buffers, destruction via wait-idle.

#include "nova/rhi/rhi.hpp"

#include "nova/core/assert.hpp"
#include "nova/core/log.hpp"
#include "nova/platform/vulkan.hpp"
#include "nova/platform/window.hpp"

#include <volk.h>

#if defined(NOVA_HAS_DLSS)
#include <nvsdk_ngx_vk.h>
#include <nvsdk_ngx_helpers_vk.h>
#include <nvsdk_ngx_helpers_dlssd_vk.h>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <string_view>
#include <thread>

namespace nova::rhi::vk_detail {

constexpr u32 kFramesInFlight = 2;
constexpr VkFormat kDepthFormat = VK_FORMAT_D32_SFLOAT;
constexpr VkFormat kOffscreenFormat = VK_FORMAT_R8G8B8A8_SRGB;
constexpr const char* kValidationLayer = "VK_LAYER_KHRONOS_validation";

inline bool vk_ok(VkResult r, const char* what) {
    if (r == VK_SUCCESS) {
        return true;
    }
    NOVA_ERROR("RHI", "{} failed (VkResult {})", what, static_cast<int>(r));
    return false;
}

inline std::string version_string(u32 v) {
    return std::format("{}.{}.{}", VK_API_VERSION_MAJOR(v), VK_API_VERSION_MINOR(v), VK_API_VERSION_PATCH(v));
}

// Dense slot storage behind typed handles (id = index + 1).
template <typename T>
class SlotPool {
public:
    u32 add(T value) {
        if (!free_.empty()) {
            const u32 i = free_.back();
            free_.pop_back();
            slots_[i] = std::move(value);
            return i + 1;
        }
        slots_.push_back(std::move(value));
        return static_cast<u32>(slots_.size());
    }
    T* get(u32 id) {
        return (id == 0 || id > slots_.size() || !slots_[id - 1]) ? nullptr : &*slots_[id - 1];
    }
    std::optional<T> take(u32 id) {
        T* p = get(id);
        if (!p) {
            return std::nullopt;
        }
        std::optional<T> out = std::move(slots_[id - 1]);
        slots_[id - 1].reset();
        free_.push_back(id - 1);
        return out;
    }
    template <typename F>
    void for_each(F&& f) {
        for (auto& s : slots_) {
            if (s) {
                f(*s);
            }
        }
    }
    template <typename F>
    void for_each(F&& f) const {
        for (const auto& s : slots_) {
            if (s) {
                f(*s);
            }
        }
    }

    void reserve(usize n) { slots_.reserve(n); }

private:
    std::vector<std::optional<T>> slots_;
    std::vector<u32> free_;
};

struct GpuAlloc {
    u32 block = ~0u;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkDeviceSize offset = 0;
    VkDeviceSize size = 0;
    void* mapped = nullptr;
};

// Lightweight slab/block sub-allocator to avoid per-resource vkAllocateMemory calls
// (which hit NVIDIA's 4096 maxMemoryAllocationCount on large GLB imports) and to
// cleanly recycle/reclaim VRAM and host-visible staging memory.
class GpuMemoryPool {
public:
    void set_low_vram(bool v) noexcept { low_vram_ = v; }

    bool allocate(VkDevice device, VkDeviceSize size, VkDeviceSize alignment, u32 memory_type, bool host_visible,
                  bool device_address, bool is_image, GpuAlloc& out, bool force_dedicated = false) {
        out = {};
        if (size == 0) return false;
        alignment = std::max<VkDeviceSize>(alignment, 256);
        const VkDeviceSize slab_size = low_vram_ ? (host_visible ? (8ull << 20) : (16ull << 20))
                                                 : (host_visible ? (32ull << 20) : (64ull << 20));
        const bool try_suballoc = !force_dedicated && (size < slab_size / 2);

        if (try_suballoc) {
            for (u32 bi = 0; bi < blocks_.size(); ++bi) {
                Block& b = blocks_[bi];
                if (!b.memory || b.dedicated || b.memory_type != memory_type || b.host_visible != host_visible ||
                    b.device_address != device_address || b.is_image != is_image) {
                    continue;
                }
                for (usize si = 0; si < b.free_spans.size(); ++si) {
                    const Span sp = b.free_spans[si];
                    const VkDeviceSize aligned = (sp.offset + alignment - 1) / alignment * alignment;
                    const VkDeviceSize end = aligned + size;
                    if (end <= sp.offset + sp.size) {
                        const VkDeviceSize lead = aligned - sp.offset;
                        const VkDeviceSize tail = (sp.offset + sp.size) - end;
                        b.free_spans.erase(b.free_spans.begin() + static_cast<std::ptrdiff_t>(si));
                        if (tail > 0) {
                            b.free_spans.insert(b.free_spans.begin() + static_cast<std::ptrdiff_t>(si), {end, tail});
                        }
                        if (lead > 0) {
                            b.free_spans.insert(b.free_spans.begin() + static_cast<std::ptrdiff_t>(si), {sp.offset, lead});
                        }
                        out.block = bi;
                        out.memory = b.memory;
                        out.offset = aligned;
                        out.size = size;
                        out.mapped = b.mapped ? static_cast<std::byte*>(b.mapped) + aligned : nullptr;
                        return true;
                    }
                }
            }
        }

        bool dedicated = !try_suballoc;
        VkDeviceSize block_size = dedicated ? size : slab_size;
        VkMemoryAllocateFlagsInfo flags{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO};
        flags.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;
        VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, device_address ? &flags : nullptr};
        mai.allocationSize = block_size;
        mai.memoryTypeIndex = memory_type;

        VkDeviceMemory mem = VK_NULL_HANDLE;
        VkResult res = vkAllocateMemory(device, &mai, nullptr, &mem);
        if (res != VK_SUCCESS && !dedicated) {
            // Fall back to exact-size dedicated allocation if a full slab cannot fit.
            dedicated = true;
            block_size = size;
            mai.allocationSize = block_size;
            res = vkAllocateMemory(device, &mai, nullptr, &mem);
        }
        if (res != VK_SUCCESS) {
            return false;
        }
        void* mapped = nullptr;
        if (host_visible && vkMapMemory(device, mem, 0, VK_WHOLE_SIZE, 0, &mapped) != VK_SUCCESS) {
            vkFreeMemory(device, mem, nullptr);
            return false;
        }

        Block nb;
        nb.memory = mem;
        nb.size = block_size;
        nb.memory_type = memory_type;
        nb.host_visible = host_visible;
        nb.device_address = device_address;
        nb.is_image = is_image;
        nb.dedicated = dedicated;
        nb.mapped = mapped;
        if (size < block_size) {
            nb.free_spans.push_back({size, block_size - size});
        }

        u32 slot = ~0u;
        for (u32 bi = 0; bi < blocks_.size(); ++bi) {
            if (!blocks_[bi].memory) {
                blocks_[bi] = std::move(nb);
                slot = bi;
                break;
            }
        }
        if (slot == ~0u) {
            slot = static_cast<u32>(blocks_.size());
            blocks_.push_back(std::move(nb));
        }

        out.block = slot;
        out.memory = mem;
        out.offset = 0;
        out.size = size;
        out.mapped = mapped;
        ++total_allocs_;
        return true;
    }

    void free(VkDevice device, GpuAlloc& a) {
        if (!a.memory || a.block >= blocks_.size()) {
            a = {};
            return;
        }
        Block& b = blocks_[a.block];
        if (!b.memory) {
            a = {};
            return;
        }
        if (b.dedicated) {
            vkFreeMemory(device, b.memory, nullptr);
            b = {};
            a = {};
            return;
        }
        auto it = std::lower_bound(b.free_spans.begin(), b.free_spans.end(), a.offset,
                                   [](const Span& s, VkDeviceSize off) { return s.offset < off; });
        it = b.free_spans.insert(it, {a.offset, a.size});
        // Coalesce with next span
        if (it + 1 != b.free_spans.end() && it->offset + it->size == (it + 1)->offset) {
            it->size += (it + 1)->size;
            b.free_spans.erase(it + 1);
        }
        // Coalesce with previous span
        if (it != b.free_spans.begin() && (it - 1)->offset + (it - 1)->size == it->offset) {
            (it - 1)->size += it->size;
            b.free_spans.erase(it);
        }
        // Reclaim completely empty slab if another warm slab of the same bucket exists.
        if (b.free_spans.size() == 1 && b.free_spans[0].offset == 0 && b.free_spans[0].size == b.size) {
            u32 peers = 0;
            for (u32 bi = 0; bi < blocks_.size(); ++bi) {
                if (bi == a.block) continue;
                const Block& o = blocks_[bi];
                if (o.memory && !o.dedicated && o.memory_type == b.memory_type && o.host_visible == b.host_visible &&
                    o.device_address == b.device_address && o.is_image == b.is_image) {
                    ++peers;
                }
            }
            if (peers > 0) {
                vkFreeMemory(device, b.memory, nullptr);
                b = {};
            }
        }
        a = {};
    }

    void destroy_all(VkDevice device) {
        for (Block& b : blocks_) {
            if (b.memory) {
                vkFreeMemory(device, b.memory, nullptr);
                b = {};
            }
        }
        blocks_.clear();
    }

    u32 live_block_count() const noexcept {
        u32 n = 0;
        for (const Block& b : blocks_) {
            if (b.memory) ++n;
        }
        return n;
    }

private:
    struct Span {
        VkDeviceSize offset = 0;
        VkDeviceSize size = 0;
    };
    struct Block {
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkDeviceSize size = 0;
        u32 memory_type = 0;
        bool host_visible = false;
        bool device_address = false;
        bool is_image = false;
        bool dedicated = false;
        void* mapped = nullptr;
        std::vector<Span> free_spans;
    };
    std::vector<Block> blocks_;
    u32 total_allocs_ = 0;
    bool low_vram_ = false;
};

struct Buffer {
    VkBuffer buffer = VK_NULL_HANDLE;
    GpuAlloc alloc;
    void* mapped = nullptr;
    usize size = 0;
    VkDeviceAddress address = 0; // ray-tracing devices only
    u8 usage_kind = 255;         // BufferUsage of create_buffer (255 = internal buffer)
};

// Acceleration structure with its own storage; TLASes also own scratch + a host-visible instance array.
struct Accel {
    VkAccelerationStructureKHR handle = VK_NULL_HANDLE;
    Buffer storage;
    Buffer scratch;
    Buffer instances;
    u32 capacity = 0;
};

struct Shader {
    VkShaderModule module = VK_NULL_HANDLE;
    ShaderStage stage{};
    std::string entry;
};

struct Pipeline {
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
    std::vector<BindingDesc> bindings;
    u32 push_constant_size = 0;
    bool is_compute = false;
    bool is_mesh = false;
    bool uses_bindless = false;
};

struct Image {
    VkImage image = VK_NULL_HANDLE;
    GpuAlloc alloc;
    VkImageView view = VK_NULL_HANDLE;
};

struct Texture {
    Image image;
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkImageAspectFlags aspect = 0;
    VkExtent2D extent{};
    u32 array_layers = 1;
    u32 depth = 1;
    bool sampled = false;
    bool asset = false;   // created from initial_data (immutable sampled asset -> mip-streaming candidate)
    u32 mip_levels = 1;   // levels in `image` (the resident part of the chain when streamed)
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;

    // ---- Mip streaming (render item 4.B) ----
    // Where the full BC chain lives on disk; null = not streamable. `extent`/`mip_levels` above describe the
    // image as it is now: full-chain mip `first_mip` is its level 0.
    struct StreamSource {
        std::filesystem::path ntex_path;
        u32 width = 0;        // full chain
        u32 height = 0;
        u32 mip_levels = 0;
        u32 bc_mode = 0;
        u32 vk_format = 0;
        u32 total_blocks = 0;
        u32 bpb = 16;
    };
    std::shared_ptr<const StreamSource> stream;
    u32 first_mip = 0;              // full-chain index of image level 0
    u32 target_first_mip = 0;       // latest request
    u32 loading_first_mip = ~0u;    // disk load in flight towards this mip (~0 = none)
    bool swap_pending = false;      // old image still referenced by a bindless set of an in-flight frame
    u64 stream_serial = 0;          // identifies this texture across SlotPool id reuse
    u8 source_state = 0;            // 0 = not checked, 1 = .ntex present, 2 = missing
};

// Full-chain mip helpers for 4x4 block-compressed textures.
[[nodiscard]] inline u32 stream_tail_first_mip(u32 w, u32 h, u32 mips, u32 tail_px) noexcept {
    u32 m = 0;
    while (m + 1u < mips && std::max(std::max(1u, w >> m), std::max(1u, h >> m)) > tail_px) ++m;
    return m;
}
[[nodiscard]] inline u64 bc_mip_blocks(u32 w, u32 h, u32 m) noexcept {
    const u64 mw = std::max(1u, w >> m), mh = std::max(1u, h >> m);
    return ((mw + 3u) / 4u) * ((mh + 3u) / 4u);
}
[[nodiscard]] inline u64 bc_block_offset(u32 w, u32 h, u32 m) noexcept { // first block of mip m in the chain
    u64 off = 0;
    for (u32 i = 0; i < m; ++i) off += bc_mip_blocks(w, h, i);
    return off;
}
// Reads mips [first, last) of a GACL .ntex chain and returns them as raw interleaved BC blocks, mip after mip
// (the layout vkCmdCopyBufferToImage wants). Thread-safe; defined next to the .ntex codec.
bool ntex_read_mips(const Texture::StreamSource& src, u32 first, u32 last, std::vector<u8>& out_blocks,
                    usize& out_disk_bytes);
// True if the .ntex file can be found where ntex_read_mips looks (disk, assets/tex_cache_v1, mounted pak).
bool ntex_source_exists(const Texture::StreamSource& src);
// Byte-plane gather used by ntex_read_mips (exposed for tests): planes[p * stride + b] -> out[(b - b0) * bpb + p].
void ntex_gather_blocks(const u8* planes, u32 stride, u32 bpb, u64 b0, u64 b1, u8* out) noexcept;

constexpr u32 kQueriesPerFrame = 64; // 0-1: whole frame, 2..63: up to 31 per-pass scopes

struct PassTimerSlot {
    const char* name = "";
    u32 start_q = 0;
    u32 end_q = 0;
};

struct RetiredPipeline {
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
};

struct Frame {
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    VkSemaphore image_available = VK_NULL_HANDLE;
    std::vector<VkDescriptorPool> descriptor_pools; // growing chain, all reset every frame
    usize active_pool_idx = 0;
    bool timestamps_pending = false;
    u32 next_query = 2;
    std::vector<PassTimerSlot> timers;
    // Per-frame deferred GPU deletion queues (flushed after fence wait — ZERO vkDeviceWaitIdle stalls!)
    std::vector<Image> retired_images;
    std::vector<Buffer> retired_buffers;
    std::vector<RetiredPipeline> retired_pipelines;
    std::vector<Accel> retired_accels;
    std::vector<VkFramebuffer> retired_framebuffers;
};

inline VkFormat to_vk(Format f) {
    switch (f) {
    case Format::RGBA8_sRGB: return VK_FORMAT_R8G8B8A8_SRGB;
    case Format::RGBA8_Unorm: return VK_FORMAT_R8G8B8A8_UNORM;
    case Format::R32_Float: return VK_FORMAT_R32_SFLOAT;
    case Format::RG32_Float: return VK_FORMAT_R32G32_SFLOAT;
    case Format::RG16_Float: return VK_FORMAT_R16G16_SFLOAT;
    case Format::RGBA16_Float: return VK_FORMAT_R16G16B16A16_SFLOAT;
    case Format::R11G11B10_Float: return VK_FORMAT_B10G11R11_UFLOAT_PACK32;
    case Format::RGBA32_Float: return VK_FORMAT_R32G32B32A32_SFLOAT;
    case Format::D32_Float: return VK_FORMAT_D32_SFLOAT;
    case Format::Undefined:
    case Format::BackBuffer: break;
    }
    return VK_FORMAT_UNDEFINED;
}

inline bool is_depth(VkFormat f) { return f == VK_FORMAT_D32_SFLOAT; }

inline VkImageMemoryBarrier2 image_barrier(VkImage image, VkImageAspectFlags aspect, VkImageLayout from, VkImageLayout to,
                                    VkPipelineStageFlags2 src_stage, VkAccessFlags2 src_access,
                                    VkPipelineStageFlags2 dst_stage, VkAccessFlags2 dst_access) {
    VkImageMemoryBarrier2 b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    b.srcStageMask = src_stage;
    b.srcAccessMask = src_access;
    b.dstStageMask = dst_stage;
    b.dstAccessMask = dst_access;
    b.oldLayout = from;
    b.newLayout = to;
    b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image;
    b.subresourceRange = {aspect, 0, 1, 0, 1};
    return b;
}

// Global Sync2 flag toggled per active VulkanDevice (false on Vulkan 1.1/1.2 legacy GPUs like GT 740 Kepler!).
inline bool g_vk_use_sync2 = true;

inline VkPipelineStageFlags to_stage1(VkPipelineStageFlags2 s, bool is_src) noexcept {
    if (s == VK_PIPELINE_STAGE_2_NONE) {
        return is_src ? VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT : VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
    }
    VkPipelineStageFlags out = 0;
    if (s & VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT) out |= VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
    if (s & VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT) out |= VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT;
    if (s & VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT) out |= VK_PIPELINE_STAGE_VERTEX_INPUT_BIT;
    if (s & VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT) out |= VK_PIPELINE_STAGE_VERTEX_SHADER_BIT;
    if (s & VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT) out |= VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    if (s & VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT) out |= VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    if (s & VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT) out |= VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    if (s & VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT) out |= VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    if (s & VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT) out |= VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    if (s & (VK_PIPELINE_STAGE_2_TRANSFER_BIT | VK_PIPELINE_STAGE_2_COPY_BIT | VK_PIPELINE_STAGE_2_BLIT_BIT |
             VK_PIPELINE_STAGE_2_CLEAR_BIT)) {
        out |= VK_PIPELINE_STAGE_TRANSFER_BIT;
    }
    if (s & VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT) out |= VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
    if (s & VK_PIPELINE_STAGE_2_HOST_BIT) out |= VK_PIPELINE_STAGE_HOST_BIT;
    if (s & VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT) out |= VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT;
    if (s & VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT) out |= VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    if (s & VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR) {
        out |= VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
    }
    return out ? out : static_cast<VkPipelineStageFlags>(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
}

inline VkAccessFlags to_access1(VkAccessFlags2 a) noexcept {
    VkAccessFlags out = 0;
    if (a & VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT) out |= VK_ACCESS_INDIRECT_COMMAND_READ_BIT;
    if (a & VK_ACCESS_2_INDEX_READ_BIT) out |= VK_ACCESS_INDEX_READ_BIT;
    if (a & VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT) out |= VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT;
    if (a & VK_ACCESS_2_UNIFORM_READ_BIT) out |= VK_ACCESS_UNIFORM_READ_BIT;
    if (a & (VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT)) {
        out |= VK_ACCESS_SHADER_READ_BIT;
    }
    if (a & (VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT)) {
        out |= VK_ACCESS_SHADER_WRITE_BIT;
    }
    if (a & VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT) out |= VK_ACCESS_COLOR_ATTACHMENT_READ_BIT;
    if (a & VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT) out |= VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    if (a & VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT) out |= VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT;
    if (a & VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT) out |= VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    if (a & VK_ACCESS_2_TRANSFER_READ_BIT) out |= VK_ACCESS_TRANSFER_READ_BIT;
    if (a & VK_ACCESS_2_TRANSFER_WRITE_BIT) out |= VK_ACCESS_TRANSFER_WRITE_BIT;
    if (a & VK_ACCESS_2_HOST_READ_BIT) out |= VK_ACCESS_HOST_READ_BIT;
    if (a & VK_ACCESS_2_HOST_WRITE_BIT) out |= VK_ACCESS_HOST_WRITE_BIT;
    if (a & VK_ACCESS_2_MEMORY_READ_BIT) out |= VK_ACCESS_MEMORY_READ_BIT;
    if (a & VK_ACCESS_2_MEMORY_WRITE_BIT) out |= VK_ACCESS_MEMORY_WRITE_BIT;
    if (a & VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR) out |= VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR;
    if (a & VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR) out |= VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
    return out;
}

inline void cmd_dep_barrier(VkCommandBuffer cmd, const VkDependencyInfo& dep) {
    if (g_vk_use_sync2 && vkCmdPipelineBarrier2) {
        vkCmdPipelineBarrier2(cmd, &dep);
        return;
    }
    VkPipelineStageFlags src_stages = 0;
    VkPipelineStageFlags dst_stages = 0;
    std::vector<VkMemoryBarrier> mbs;
    mbs.reserve(dep.memoryBarrierCount);
    for (u32 i = 0; i < dep.memoryBarrierCount; ++i) {
        const auto& m2 = dep.pMemoryBarriers[i];
        src_stages |= to_stage1(m2.srcStageMask, true);
        dst_stages |= to_stage1(m2.dstStageMask, false);
        VkMemoryBarrier m1{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        m1.srcAccessMask = to_access1(m2.srcAccessMask);
        m1.dstAccessMask = to_access1(m2.dstAccessMask);
        mbs.push_back(m1);
    }
    std::vector<VkImageMemoryBarrier> ibs;
    ibs.reserve(dep.imageMemoryBarrierCount);
    for (u32 i = 0; i < dep.imageMemoryBarrierCount; ++i) {
        const auto& b2 = dep.pImageMemoryBarriers[i];
        src_stages |= to_stage1(b2.srcStageMask, true);
        dst_stages |= to_stage1(b2.dstStageMask, false);
        VkImageMemoryBarrier b1{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b1.srcAccessMask = to_access1(b2.srcAccessMask);
        b1.dstAccessMask = to_access1(b2.dstAccessMask);
        b1.oldLayout = (b2.oldLayout == VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL)
                           ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL
                           : b2.oldLayout;
        b1.newLayout = (b2.newLayout == VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL)
                           ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL
                           : b2.newLayout;
        b1.srcQueueFamilyIndex = b2.srcQueueFamilyIndex;
        b1.dstQueueFamilyIndex = b2.dstQueueFamilyIndex;
        b1.image = b2.image;
        b1.subresourceRange = b2.subresourceRange;
        ibs.push_back(b1);
    }
    if (!src_stages) src_stages = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
    if (!dst_stages) dst_stages = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
    vkCmdPipelineBarrier(cmd, src_stages, dst_stages, 0, static_cast<u32>(mbs.size()),
                         mbs.empty() ? nullptr : mbs.data(), 0, nullptr, static_cast<u32>(ibs.size()),
                         ibs.empty() ? nullptr : ibs.data());
}

inline void cmd_barriers(VkCommandBuffer cmd, std::span<const VkImageMemoryBarrier2> barriers) {
    VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dep.imageMemoryBarrierCount = static_cast<u32>(barriers.size());
    dep.pImageMemoryBarriers = barriers.data();
    cmd_dep_barrier(cmd, dep);
}

inline void cmd_write_timestamp_compat(VkCommandBuffer cmd, VkPipelineStageFlags2 stage2, VkQueryPool pool, u32 query) {
    if (g_vk_use_sync2 && vkCmdWriteTimestamp2) {
        vkCmdWriteTimestamp2(cmd, stage2, pool, query);
    } else {
        const VkPipelineStageFlagBits stage1 =
            (stage2 & VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT) ? VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT
                                                           : VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
        vkCmdWriteTimestamp(cmd, stage1, pool, query);
    }
}

inline VkResult submit_single_cmd(VkQueue queue, VkCommandBuffer cmd, VkSemaphore wait_sem,
                           VkPipelineStageFlags2 wait_stage2, VkSemaphore sig_sem, VkFence fence) {
    if (g_vk_use_sync2 && vkQueueSubmit2) {
        VkCommandBufferSubmitInfo cmd_info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
        cmd_info.commandBuffer = cmd;
        VkSemaphoreSubmitInfo wait{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO};
        wait.semaphore = wait_sem;
        wait.stageMask = wait_stage2;
        VkSemaphoreSubmitInfo signal{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO};
        signal.semaphore = sig_sem;
        signal.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        VkSubmitInfo2 submit{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
        submit.commandBufferInfoCount = 1;
        submit.pCommandBufferInfos = &cmd_info;
        if (wait_sem) {
            submit.waitSemaphoreInfoCount = 1;
            submit.pWaitSemaphoreInfos = &wait;
        }
        if (sig_sem) {
            submit.signalSemaphoreInfoCount = 1;
            submit.pSignalSemaphoreInfos = &signal;
        }
        return vkQueueSubmit2(queue, 1, &submit, fence);
    }
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &cmd;
    VkPipelineStageFlags wait_stage1 = to_stage1(wait_stage2, false);
    if (wait_sem) {
        submit.waitSemaphoreCount = 1;
        submit.pWaitSemaphores = &wait_sem;
        submit.pWaitDstStageMask = &wait_stage1;
    }
    if (sig_sem) {
        submit.signalSemaphoreCount = 1;
        submit.pSignalSemaphores = &sig_sem;
    }
    return vkQueueSubmit(queue, 1, &submit, fence);
}

class VulkanDevice;

class VulkanCommandList final : public CommandList {
public:
    explicit VulkanCommandList(VulkanDevice& device) : device_(device) {}
    using CommandList::begin_render_pass;
    void begin_render_pass(const RenderPassDesc& desc) override;
    void end_render_pass() override;
    void bind_pipeline(PipelineHandle pipeline) override;
    void bind_resources(std::span<const ResourceBinding> resources) override;
    void bind_vertex_buffer(BufferHandle buffer, usize offset) override;
    void bind_index_buffer(BufferHandle buffer, usize offset) override;
    void push_constants(const void* data, u32 size) override;
    void set_viewport(f32 x, f32 y, f32 width, f32 height) override;
    void set_scissor(i32 x, i32 y, u32 width, u32 height) override;
    void draw(u32 vertex_count, u32 first_vertex) override;
    void draw_indexed(u32 index_count, u32 first_index, i32 vertex_offset) override;
    void draw_indexed_indirect(BufferHandle buffer, usize offset, u32 draw_count, u32 stride) override;
    void draw_mesh_tasks(u32 group_count_x, u32 group_count_y, u32 group_count_z) override;
    void draw_mesh_tasks_indirect(BufferHandle buffer, usize offset, u32 draw_count, u32 stride) override;
    void rebuild_blas(BlasHandle blas, BufferHandle vertices, u32 vertex_count, u32 vertex_stride,
                      BufferHandle indices, u32 index_count, bool update) override;
    void build_tlas(TlasHandle tlas, std::span<const TlasInstance> instances) override;
    void begin_pass_timer(const char* name) override;
    void end_pass_timer() override;
    bool evaluate_dlss(const DlssEvalDesc& desc) override;
    bool evaluate_dlss_rr(const DlssRREvalDesc& desc) override;
    void dispatch(u32 group_count_x, u32 group_count_y, u32 group_count_z) override;
    void dispatch_indirect(BufferHandle buffer, usize offset) override;
    void compute_barrier() override;
    void copy_texture_to_readback(TextureHandle texture, u32 slot) override;

    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkDescriptorPool descriptors = VK_NULL_HANDLE;
    Pipeline* bound = nullptr;
    bool in_pass = false;
    std::array<Texture*, 2> pass_textures{}; // render-target textures of the open pass

private:
    VulkanDevice& device_;
};

class VulkanDevice final : public Device {
public:
    explicit VulkanDevice(const DeviceDesc& desc) : desc_(desc), cmd_list_(*this) {}
    ~VulkanDevice() override;

    bool init();

    const DeviceInfo& info() const noexcept override { return info_; }
    Extent back_buffer_extent() const noexcept override { return {extent_.width, extent_.height}; }

    BufferHandle create_buffer(const BufferDesc& desc) override;
    void update_buffer(BufferHandle handle, const void* data, usize size, usize offset) override;
    void read_buffer(BufferHandle handle, void* dst, usize size, usize offset) override;
    ShaderHandle create_shader(const ShaderDesc& desc) override;
    PipelineHandle create_graphics_pipeline(const GraphicsPipelineDesc& desc) override;
    PipelineHandle create_compute_pipeline(const ComputePipelineDesc& desc) override;
    void upload_texture_raw(TextureHandle handle, const void* data, usize bytes) override;
    std::vector<PipelineHandle> create_graphics_pipelines_batch(std::span<const GraphicsPipelineDesc> descs,
                                                                PipelineCacheKind kind) override;
    PipelineCacheStats pipeline_cache_stats() const noexcept override { return pso_stats_; }
    void flush_pipeline_cache(PipelineCacheKind kind) override;
    void cancel_pipeline_builds() noexcept override { pso_cancel_.store(true, std::memory_order_relaxed); }
    void reset_pipeline_builds() noexcept override { pso_cancel_.store(false, std::memory_order_relaxed); }
    TextureHandle create_texture(const TextureDesc& desc) override;
    void destroy(BufferHandle handle) override;
    void destroy(ShaderHandle handle) override;
    void destroy(PipelineHandle handle) override;
    void destroy(TextureHandle handle) override;
    BlasHandle create_blas(const BlasDesc& desc) override;
    std::vector<BlasHandle> create_blases_batch(std::span<const BlasDesc> descs) override;
    TlasHandle create_tlas(u32 max_instances) override;
    u64 buffer_address(BufferHandle handle) override;
    void destroy(BlasHandle handle) override;
    void destroy(TlasHandle handle) override;
    u32 frames_in_flight() const noexcept override { return kFramesInFlight; }

    void wait_frame_ready() override {
        if (device_ && !frame_active_ && !device_lost_) {
            if (vkWaitForFences(device_, 1, &frames_[frame_index_].fence, VK_TRUE, UINT64_MAX) == VK_ERROR_DEVICE_LOST) {
                device_lost_ = true;
            }
        }
    }
    CommandList* begin_frame() override;
    void end_frame() override;
    void resize(u32 width, u32 height) override;
    void wait_idle() override {
        if (device_) {
            vkDeviceWaitIdle(device_);
            flush_all_retired();
            apply_bindless_swaps(0, true);
        }
    }
    void begin_upload_batch() override;
    void end_upload_batch() override;

    f64 last_gpu_frame_ms() const noexcept override { return gpu_ms_; }
    std::span<const GpuPassTiming> last_gpu_pass_timings() const noexcept override { return last_pass_timings_; }
    UploadTelemetry upload_telemetry() const noexcept override { return upload_telemetry_; }
    u32 validation_error_count() const noexcept override { return validation_errors_.load(); }
    bool is_device_lost() const noexcept override { return device_lost_; }
    bool read_back(std::vector<u8>& rgba) override;
    VramStats vram_stats() const noexcept override;
    GeometryMemoryStats geometry_memory_stats() const noexcept override;
    u64 buffer_bytes(BufferHandle h) const noexcept override {
        const Buffer* b = const_cast<SlotPool<Buffer>&>(buffers_).get(h.id);
        return b ? static_cast<u64>(b->alloc.size ? b->alloc.size : b->size) : 0u;
    }
    u64 blas_bytes(BlasHandle h) const noexcept override {
        const Accel* a = const_cast<SlotPool<Accel>&>(blases_).get(h.id);
        return a ? static_cast<u64>(a->storage.size + a->scratch.size) : 0u;
    }
    TextureMemoryStats texture_memory_stats() const noexcept override;
    bool readback_texture(TextureHandle texture, std::vector<u8>& bytes,
                          u32& width, u32& height, Format& format) override;
    bool init_async_readback(u32 width, u32 height) override;
    void shutdown_async_readback() override;
    u32 current_frame_slot() const noexcept override { return frame_index_; }
    const u8* map_async_readback(u32 slot, u32& width, u32& height) const noexcept override;
    DlssOptimalSettings dlss_optimal_settings(Extent output_extent, DlssQuality quality) override;
    bool prepare_dlss(Extent render_extent, Extent output_extent, DlssQuality quality) override;
    bool prepare_dlss_rr(Extent render_extent, Extent output_extent, DlssQuality quality) override;

    // Used by VulkanCommandList.
    VkDescriptorSet allocate_frame_descriptor_set(VkDescriptorSetLayout layout);
    bool use_dynamic_rendering() const noexcept { return use_dynamic_rendering_; }
    VkFormat back_buffer_format() const noexcept { return color_format_; }
    VkRenderPass get_or_create_render_pass(VkFormat color_fmt, VkFormat depth_fmt,
                                           VkAttachmentLoadOp color_load, VkAttachmentStoreOp color_store,
                                           VkAttachmentLoadOp depth_load, VkAttachmentStoreOp depth_store);
    VkFramebuffer create_frame_framebuffer(VkRenderPass rp, VkImageView color_v, VkImageView depth_v,
                                           VkExtent2D ext);
    void begin_pass_timer_cmd(VkCommandBuffer cmd, const char* name);
    void end_pass_timer_cmd(VkCommandBuffer cmd);
    bool evaluate_dlss_cmd(VkCommandBuffer cmd, const DlssEvalDesc& desc);
    bool evaluate_dlss_rr_cmd(VkCommandBuffer cmd, const DlssRREvalDesc& desc);
    void copy_texture_to_readback_cmd(VkCommandBuffer cmd, TextureHandle texture, u32 slot);
    Buffer* buffer(BufferHandle h) { return buffers_.get(h.id); }
    Pipeline* pipeline(PipelineHandle h) {
        std::lock_guard<std::mutex> lock(resource_mutex_);
        return pipelines_.get(h.id);
    }
    Texture* texture(TextureHandle h) { return textures_.get(h.id); }
    Accel* tlas(TlasHandle h) { return tlases_.get(h.id); }
    Accel* blas(BlasHandle h) { return blases_.get(h.id); }
    VkDevice vk_device() const { return device_; }
    bool multi_draw_indirect() const noexcept { return multi_draw_indirect_; }
    VkDeviceSize scratch_alignment() const { return scratch_alignment_; }
    VkSampler sampler(Filter f) const {
        return f == Filter::Linear ? linear_sampler_ : (f == Filter::Nearest ? nearest_sampler_ : material_sampler_);
    }
    VkImage back_buffer_image() const { return swapchain_ ? swap_images_[image_index_] : offscreen_.image; }
    VkImageView back_buffer_view() const { return swapchain_ ? swap_views_[image_index_] : offscreen_.view; }
    const Image& depth() const { return depth_; }
    VkExtent2D extent() const { return extent_; }
    // One bindless set per frame in flight: a streamed texture's new image is written into a frame's set only
    // after that frame's fence, so no pending command buffer ever sees its descriptor change.
    VkDescriptorSet bindless_set() const noexcept { return bindless_sets_[frame_index_]; }
    TextureStreamInfo texture_stream_info(TextureHandle texture) const noexcept override;
    void request_texture_mips(TextureHandle texture, u32 first_mip) override;
    TextureStreamPump pump_texture_streaming(u64 max_upload_bytes) override;
    void set_texture_streaming(bool enabled, u32 tail_px) override;
    bool texture_streaming() const noexcept override { return stream_enabled_; }
    void set_vsync(bool on) override {
        if (desc_.vsync == on) return;
        desc_.vsync = on;
        if (swapchain_) swapchain_dirty_ = true;
    }
    bool vsync() const noexcept override { return desc_.vsync; }
    const char* present_mode_name() const noexcept override {
        if (!swapchain_) return "offscreen";
        switch (present_mode_) {
        case VK_PRESENT_MODE_FIFO_KHR: return "FIFO (vsync)";
        case VK_PRESENT_MODE_FIFO_RELAXED_KHR: return "FIFO relaxed";
        case VK_PRESENT_MODE_MAILBOX_KHR: return "MAILBOX (uncapped)";
        case VK_PRESENT_MODE_IMMEDIATE_KHR: return "IMMEDIATE (uncapped, may tear)";
        default: return "other";
        }
    }
    u32 bindless_texture_index(TextureHandle handle) const noexcept override;
    VkImageLayout back_buffer_layout = VK_IMAGE_LAYOUT_UNDEFINED;

private:
    static VKAPI_ATTR VkBool32 VKAPI_CALL debug_callback(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
                                                         VkDebugUtilsMessageTypeFlagsEXT,
                                                         const VkDebugUtilsMessengerCallbackDataEXT* data,
                                                         void* user);

    bool create_instance();
    bool pick_physical_device();
    bool create_device();
    void init_pipeline_cache();
    void ensure_pt_pipeline_cache_locked();
    bool build_graphics_pipeline_raw(const GraphicsPipelineDesc& desc, VkShaderModule vs_mod,
                                     const std::string& vs_entry, VkShaderModule fs_mod,
                                     const std::string& fs_entry, VkShaderModule ts_mod,
                                     const std::string& ts_entry, VkShaderModule ms_mod,
                                     const std::string& ms_entry, VkPipelineCache cache, Pipeline& out);
    bool create_frames();
    bool init_bindless();
    void shutdown_bindless();
    void register_bindless_texture(u32 id, const Texture& t);
    void write_bindless(VkDescriptorSet set, u32 id, const Texture& t);
    void apply_bindless_swaps(u32 slot, bool all_slots);
    // Reallocates texture `id` to hold full-chain mips [new_first, mip_levels): levels it already has are copied
    // GPU-side, levels above them come from `blocks` (mips [new_first, t.first_mip), raw BC). Records into the
    // open upload batch.
    bool stream_reallocate(u32 id, Texture& t, u32 new_first, const u8* blocks, usize block_bytes);
    void start_stream_worker();
    void stop_stream_worker();
    bool stream_source_ready(Texture& t);
    VkDescriptorPool create_frame_descriptor_pool();
    void flush_frame_retired(Frame& f);
    void flush_all_retired();
    void init_dlss();
    void shutdown_dlss();
    bool create_swapchain();
    bool create_offscreen_target();
    bool create_depth();
    void destroy_targets();
    std::optional<u32> find_memory_type(u32 type_bits, VkMemoryPropertyFlags props) const;
    bool ensure_bc_forge();
    void shutdown_bc_forge();
    bool upload_texture(Texture& t, const void* rgba, u32 mip_levels);
    bool upload_texture_bc(Texture& t, VkFormat src_fmt, u32 bc_mode, const void* rgba, u32 mip_levels);
    bool allocate_image(VkFormat format, VkImageUsageFlags usage, VkImageAspectFlags aspect, VkExtent2D extent,
                        Image& out, u32 mip_levels = 1, VkImageCreateFlags flags = 0,
                        u32 array_layers = 1, bool is_array = false, u32 depth = 1);
    void destroy_image(Image& img);
    bool create_raw_buffer(usize size, VkBufferUsageFlags usage, Buffer& out, bool host_visible = true);
    bool ensure_ring_staging();
    bool ring_alloc(usize bytes, usize alignment, VkBuffer& out_buf, usize& out_off, void*& out_ptr);
    bool submit_upload_cmd(VkCommandBuffer cmd, const char* what);
    bool upload_buffer_staged(VkBuffer dst, const void* src, usize size);
    bool flush_upload_batch(bool reopen, bool deferred = false);
    // Completes a deferred upload batch: waits for its fence (normally already signalled), then recycles the
    // upload pool / ring and frees the batch's temporaries. wait = false only retires if the GPU is already done.
    bool retire_upload(bool wait = true);
    void destroy_raw_buffer(Buffer& b);
    bool ray_tracing_supported() const;
    bool mesh_shaders_supported() const;
    void destroy_accel(Accel& a);
    template <typename F>
    bool one_shot(const char* what, F&& record);

    DeviceDesc desc_;
    DeviceInfo info_;
    VulkanCommandList cmd_list_;

    VkInstance instance_ = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT messenger_ = VK_NULL_HANDLE;
    VkSurfaceKHR surface_ = VK_NULL_HANDLE;
    VkPhysicalDevice physical_ = VK_NULL_HANDLE;
    VkPhysicalDeviceMemoryProperties mem_props_{};
    VkDevice device_ = VK_NULL_HANDLE;
    VkQueue queue_ = VK_NULL_HANDLE;
    u32 queue_family_ = 0;
    f64 timestamp_period_ns_ = 0;
    u64 timestamp_mask_ = 0;
    VkQueryPool query_pool_ = VK_NULL_HANDLE;

    std::array<Frame, kFramesInFlight> frames_{};
    u32 frame_index_ = 0;
    bool frame_active_ = false;
    bool device_lost_ = false;
    bool use_dynamic_rendering_ = true;
    bool use_sync2_ = true;
    bool low_vram_ = false;
    bool has_memory_budget_ = false;
    u64 device_local_vram_bytes_ = 0;
    u32 vram_spill_warnings_ = 0;
    u32 selected_api_version_ = VK_API_VERSION_1_3;
    std::unordered_map<u64, VkRenderPass> render_pass_cache_;
    std::mutex rp_cache_mutex_;

    VkSwapchainKHR swapchain_ = VK_NULL_HANDLE;
    VkPresentModeKHR present_mode_ = VK_PRESENT_MODE_FIFO_KHR;
    bool swapchain_logged_ = false;
    VkFormat color_format_ = kOffscreenFormat;
    std::vector<VkImage> swap_images_;
    std::vector<VkImageView> swap_views_;
    std::vector<VkSemaphore> render_finished_; // one per swapchain image
    u32 image_index_ = 0;
    bool swapchain_dirty_ = false;
    Image offscreen_;
    Image depth_;
    VkExtent2D extent_{};

    SlotPool<Buffer> buffers_;
    SlotPool<Shader> shaders_;
    SlotPool<Pipeline> pipelines_;
    SlotPool<Texture> textures_;
    SlotPool<Accel> blases_;
    SlotPool<Accel> tlases_;
    std::array<Buffer, kFramesInFlight> async_rb_bufs_{};
    u32 async_rb_w_ = 0;
    u32 async_rb_h_ = 0;
    GpuMemoryPool mem_pool_;
    VkCommandPool upload_pool_ = VK_NULL_HANDLE;
    VkFence upload_fence_ = VK_NULL_HANDLE;
    VkQueryPool blas_compact_pool_ = VK_NULL_HANDLE;
    VkPipelineCache pipeline_cache_ = VK_NULL_HANDLE;
    std::filesystem::path pipeline_cache_path_;
    // Separate persistent cache for the Path Tracing mega-shaders (lazily created on first PT batch).
    VkPipelineCache pt_pipeline_cache_ = VK_NULL_HANDLE;
    std::filesystem::path pt_pipeline_cache_path_;
    bool pt_cache_loaded_from_disk_ = false;
    usize pt_cache_disk_bytes_ = 0;
    std::vector<u8> pso_initial_blob_;
    u32 pso_vendor_id_ = 0;
    u32 pso_device_id_ = 0;
    u32 pso_driver_version_ = 0;
    std::array<u8, VK_UUID_SIZE> pso_uuid_{};
    PipelineCacheStats pso_stats_{};
    std::atomic<bool> pso_cancel_{false};
    std::mutex pso_mutex_;
    mutable std::mutex resource_mutex_;
    Buffer ring_staging_{};
    usize ring_head_ = 0;
    UploadTelemetry upload_telemetry_{};
    VkCommandBuffer upload_batch_cmd_ = VK_NULL_HANDLE;
    u32 upload_batch_depth_ = 0;
    std::vector<Buffer> batch_trash_;
    std::vector<Image> batch_trash_images_;
    std::vector<VkImageView> batch_trash_views_;
    usize batch_trash_bytes_ = 0;
    VkDeviceSize scratch_alignment_ = 256;
    VkSampler linear_sampler_ = VK_NULL_HANDLE;
    VkSampler nearest_sampler_ = VK_NULL_HANDLE;
    VkSampler material_sampler_ = VK_NULL_HANDLE;
    f32 max_anisotropy_ = 0.0f; // 0 = feature unavailable
    bool multi_draw_indirect_ = false;
    bool fill_mode_non_solid_ = false;
    bool texture_compression_bc_ = false;
    bool fragment_stores_and_atomics_ = false;

    // Vulkan 1.2+ Global Bindless 2D Texture Array (set 1, binding 0)
    static constexpr u32 kBindlessTextureCap = 4096u;
    VkDescriptorSetLayout bindless_set_layout_ = VK_NULL_HANDLE;
    VkDescriptorPool bindless_pool_ = VK_NULL_HANDLE;
    std::array<VkDescriptorSet, kFramesInFlight> bindless_sets_{};
    std::vector<u8> bindless_registered_;

    // ---- Mip streaming (render item 4.B) ----
    struct BindlessSwap {
        u32 id = 0;
        u64 serial = 0;
        u32 slots_left = 0; // bit i: bindless_sets_[i] still shows the old image
        Image old_image;
    };
    std::vector<BindlessSwap> bindless_swaps_;
    struct StreamJob {
        u32 id = 0;
        u64 serial = 0;
        u32 first = 0;
        u32 last = 0; // exclusive: the texture's resident first mip when the job was queued
        std::shared_ptr<const Texture::StreamSource> src;
    };
    struct StreamResult {
        u32 id = 0;
        u64 serial = 0;
        u32 first = 0;
        u32 last = 0;
        bool ok = false;
        std::vector<u8> blocks;
    };
    bool stream_enabled_ = false;
    u32 stream_tail_px_ = 256u;
    u64 stream_serial_counter_ = 0;
    std::vector<u32> stream_dirty_; // texture ids whose target_first_mip differs from first_mip
    std::mutex stream_mtx_;
    std::condition_variable stream_cv_;
    std::thread stream_thread_;
    std::deque<StreamJob> stream_jobs_;
    std::deque<StreamResult> stream_results_;
    bool stream_stop_ = false;
    u32 stream_loads_in_flight_ = 0;
    std::atomic<u64> stream_disk_bytes_{0};
    u32 stream_missing_sources_ = 0;
    u32 stream_pump_counter_ = 0;

    // NOVA ZERO-GRAVITY GPU BC-FORGE (On-GPU Compute Real-Time BC1/BC3/BC5/BC7 Block Compressor + GACL .ntex Cache)
    VkDescriptorSetLayout bc_set_layout_ = VK_NULL_HANDLE;
    VkPipelineLayout bc_pipe_layout_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout bc_unshuffle_set_layout_ = VK_NULL_HANDLE;
    VkPipelineLayout bc_unshuffle_pipe_layout_ = VK_NULL_HANDLE;
    VkDescriptorSet bc_unshuffle_set_ = VK_NULL_HANDLE;
    VkPipeline bc1_pipe_ = VK_NULL_HANDLE;
    VkPipeline bc3_pipe_ = VK_NULL_HANDLE;
    VkPipeline bc5_pipe_ = VK_NULL_HANDLE;
    VkPipeline bc7_pipe_ = VK_NULL_HANDLE;
    VkPipeline bc_unshuffle_pipe_ = VK_NULL_HANDLE;
    VkDescriptorPool bc_desc_pool_ = VK_NULL_HANDLE;
    VkDescriptorPool bc_unshuffle_pool_ = VK_NULL_HANDLE;
    u32 bc_desc_used_ = 0;
    Buffer bc_scratch_buf_{};
    Buffer bc_unshuffle_buf_{};
    std::filesystem::path ntex_cache_dir_;
    bool ntex_cache_enabled_ = false;
    struct PendingNtexSave {
        std::filesystem::path path;
        Buffer readback{};
        u32 width = 0;
        u32 height = 0;
        u32 mip_levels = 0;
        u32 bc_mode = 0;
        u32 vk_format = 0;
        u32 total_blocks = 0;
        u32 bpb = 16;
        usize total_bc_bytes = 0;
    };
    std::vector<PendingNtexSave> pending_ntex_saves_;
    // ---- Deferred upload completion (render item 4.A) ----
    // The batch that ends an upload slice (end_upload_batch) is submitted WITHOUT a CPU wait. Before this, the
    // CPU waited for the copy, which on the shared queue meant waiting for the previous frame's GPU work too:
    // a hitch every time a model or texture streamed in. Its fence is waited only when the upload pool or the
    // ring staging buffer is needed again (retire_upload), and begin_frame retires it for free once signalled.
    // A global memory barrier at the end of the batch makes every write visible to all later submissions.
    // NOVA_SYNC_UPLOAD=1 restores the blocking path.
    bool async_upload_ = std::getenv("NOVA_SYNC_UPLOAD") == nullptr;
    bool upload_inflight_ = false;
    VkCommandBuffer inflight_cmd_ = VK_NULL_HANDLE;
    std::vector<Buffer> inflight_trash_;
    std::vector<Image> inflight_trash_images_;
    std::vector<VkImageView> inflight_trash_views_;
    std::vector<PendingNtexSave> inflight_ntex_saves_;
    bool inflight_reset_bc_desc_ = false;
    struct NtexAsyncJob {
        std::filesystem::path path;
        std::vector<u8> raw_blocks;
        u32 width = 0;
        u32 height = 0;
        u32 mip_levels = 0;
        u32 bc_mode = 0;
        u32 vk_format = 0;
        u32 total_blocks = 0;
        u32 bpb = 16;
    };
    std::mutex ntex_io_mtx_;
    std::condition_variable ntex_io_cv_;
    std::thread ntex_io_thread_;
    std::deque<NtexAsyncJob> ntex_io_queue_;
    usize ntex_io_queued_bytes_ = 0;
    bool ntex_io_running_ = false;
    bool ntex_io_stop_ = false;
    u64 bc_textures_forged_ = 0;
    u64 ntex_cache_hits_ = 0;
    usize bc_raw_bytes_total_ = 0;
    usize bc_comp_bytes_total_ = 0;
    std::atomic<usize> ntex_disk_bytes_total_{0};
    void ensure_ntex_io_worker();
    void stop_ntex_io_worker();
    void flush_pending_ntex_saves();

    f64 gpu_ms_ = -1.0;
    std::vector<GpuPassTiming> last_pass_timings_;
    std::vector<usize> active_timer_stack_;
    std::atomic<u32> validation_errors_{0};

#if defined(NOVA_HAS_DLSS)
    bool dlss_initialized_ = false;
    NVSDK_NGX_Parameter* dlss_params_ = nullptr;
    NVSDK_NGX_Handle* dlss_handle_ = nullptr;
    Extent dlss_render_extent_{};
    Extent dlss_output_extent_{};
    DlssQuality dlss_quality_ = DlssQuality::Quality;
    bool dlss_reset_pending_ = false;
    // DLSS Ray Reconstruction (neural denoiser for path tracing).
    NVSDK_NGX_Handle* dlss_rr_handle_ = nullptr;
    Extent dlss_rr_render_extent_{};
    Extent dlss_rr_output_extent_{};
    DlssQuality dlss_rr_quality_ = DlssQuality::Quality;
    bool dlss_rr_reset_pending_ = false;
#endif
};


template <typename F>
bool VulkanDevice::one_shot(const char* what, F&& record) {
    NOVA_VERIFY(!frame_active_, "one-shot GPU work must run outside begin_frame/end_frame");
    vkDeviceWaitIdle(device_);
    VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ai.commandPool = frames_[frame_index_].pool; // idle after the wait above
    ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ai.commandBufferCount = 1;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    if (!vk_ok(vkAllocateCommandBuffers(device_, &ai, &cmd), what)) {
        return false;
    }
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd, &bi);
    record(cmd);
    vkEndCommandBuffer(cmd);
    const bool ok = vk_ok(submit_single_cmd(queue_, cmd, VK_NULL_HANDLE, 0, VK_NULL_HANDLE, VK_NULL_HANDLE), what) &&
                    vk_ok(vkQueueWaitIdle(queue_), "vkQueueWaitIdle");
    vkFreeCommandBuffers(device_, frames_[frame_index_].pool, 1, &cmd);
    return ok;
}

} // namespace nova::rhi::vk_detail
