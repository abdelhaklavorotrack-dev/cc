#include "vulkan_device_internal.hpp"
#include "bc_compress_spv.hpp"
#include "nova/core/ntex_usage.hpp"
#include "nova/core/pak_archive.hpp"

#include <cstdio>
#include <cstdlib>
#include <fstream>

#include <zstd.h>

namespace nova::rhi::vk_detail {

namespace {

// ============================================================================
// Microsoft GACL-Style .ntex Texture Cache Codec
//   - Byte-Plane Transposition (16 planes for BC7/BC5/BC3, 8 planes for BC1)
//   - Reversible Bytewise Delta Filter on Endpoint Planes (0..7 / 0..3)
//   - Entropy stage: the smaller of a zero-dependency LZ4-block codec and Zstandard (v2 header: codec id)
//   - Reconstructed on GPU in ONE coalesced dispatch via bcUnshuffleCS!
// ============================================================================
constexpr u32 kNtexMagic = 0x5845544Eu; // 'NTEX'
constexpr u32 kNtexVersion = 2u;        // v2: codec id (0 = LZ4 block, 1 = Zstandard); v1 files are ignored and rebuilt
constexpr u32 kNtexCodecLz4 = 0u;
constexpr u32 kNtexCodecZstd = 1u;

struct NtexHeader {
    u32 magic = kNtexMagic;
    u32 version = kNtexVersion;
    u32 width = 0;
    u32 height = 0;
    u32 mip_levels = 0;
    u32 bc_mode = 0;
    u32 vk_format = 0;
    u32 total_blocks = 0;
    u32 bpb = 16;
    u32 plane_stride = 0;
    u32 shuffled_bytes = 0;
    u32 compressed_bytes = 0;
    u32 checksum = 0;
    u32 codec = kNtexCodecLz4;
};

struct NtexSaveStats {
    usize disk_bytes = 0;
    usize lz4_bytes = 0;
    usize zstd_bytes = 0;
    u32 codec = kNtexCodecLz4;
};

inline u32 ntex_fnv32(const u8* data, usize len) noexcept {
    u32 h = 2166136261u;
    for (usize i = 0; i < len; ++i) {
        h ^= static_cast<u32>(data[i]);
        h *= 16777619u;
    }
    return h;
}

inline u64 ntex_content_hash(u32 w, u32 h, u32 mips, u32 bc_mode, u32 vk_fmt, const void* rgba, usize bytes) noexcept {
    u64 x = 0xcbf29ce484222325ull;
    auto mix64 = [&](u64 v) noexcept {
        x ^= v + 0x9e3779b97f4a7c15ull + (x << 6) + (x >> 2);
    };
    mix64((static_cast<u64>(w) << 32) | h);
    mix64((static_cast<u64>(mips) << 32) | (static_cast<u64>(bc_mode) << 16) | vk_fmt);
    const auto* p = static_cast<const u8*>(rgba);
    usize i = 0;
    while (i + 8u <= bytes) {
        u64 word = 0;
        std::memcpy(&word, p + i, 8u);
        mix64(word);
        i += 8u;
    }
    while (i < bytes) {
        mix64(p[i++]);
    }
    x ^= x >> 30;
    x *= 0xbf58476d1ce4e5b9ull;
    x ^= x >> 27;
    x *= 0x94d049bb133111ebull;
    x ^= x >> 31;
    return x;
}

inline u32 ntex_read_u32(const u8* p) noexcept {
    u32 v = 0;
    std::memcpy(&v, p, 4u);
    return v;
}

void ntex_lz_compress(const u8* src, usize src_len, std::vector<u8>& dst) {
    dst.clear();
    dst.reserve(src_len + (src_len >> 4) + 32u);
    auto emit_len = [&](usize extra) {
        while (extra >= 255u) {
            dst.push_back(255u);
            extra -= 255u;
        }
        dst.push_back(static_cast<u8>(extra));
    };

    if (src_len < 16u) {
        const u8 tok = static_cast<u8>((src_len < 15u ? src_len : 15u) << 4);
        dst.push_back(tok);
        if (src_len >= 15u) emit_len(src_len - 15u);
        dst.insert(dst.end(), src, src + src_len);
        return;
    }

    constexpr u32 kHashBits = 13u;
    constexpr u32 kHashSize = 1u << kHashBits;
    std::vector<u32> ht(kHashSize, 0xFFFFFFFFu);

    const usize mf_limit = src_len - 12u;
    const usize match_limit = src_len - 5u;
    usize ip = 0;
    usize anchor = 0;

    while (ip < mf_limit) {
        const u32 seq = ntex_read_u32(src + ip);
        const u32 h = (seq * 2654435761u) >> (32u - kHashBits);
        const u32 ref = ht[h];
        ht[h] = static_cast<u32>(ip);

        if (ref == 0xFFFFFFFFu || ip - ref == 0u || ip - ref > 65535u || ntex_read_u32(src + ref) != seq) {
            ++ip;
            continue;
        }

        usize match_len = 4u;
        while (ip + match_len < match_limit && src[ref + match_len] == src[ip + match_len]) {
            ++match_len;
        }

        const usize lit_len = ip - anchor;
        const usize ml_code = match_len - 4u;
        const u8 tok = static_cast<u8>(((lit_len < 15u ? lit_len : 15u) << 4) | (ml_code < 15u ? ml_code : 15u));
        dst.push_back(tok);
        if (lit_len >= 15u) emit_len(lit_len - 15u);
        dst.insert(dst.end(), src + anchor, src + ip);

        const u16 off = static_cast<u16>(ip - ref);
        dst.push_back(static_cast<u8>(off & 0xFFu));
        dst.push_back(static_cast<u8>((off >> 8u) & 0xFFu));
        if (ml_code >= 15u) emit_len(ml_code - 15u);

        ip += match_len;
        anchor = ip;
        if (ip >= 2u && ip < mf_limit) {
            const u32 prev_seq = ntex_read_u32(src + ip - 2u);
            ht[(prev_seq * 2654435761u) >> (32u - kHashBits)] = static_cast<u32>(ip - 2u);
        }
    }

    const usize tail_lit = src_len - anchor;
    const u8 tok = static_cast<u8>((tail_lit < 15u ? tail_lit : 15u) << 4);
    dst.push_back(tok);
    if (tail_lit >= 15u) emit_len(tail_lit - 15u);
    dst.insert(dst.end(), src + anchor, src + src_len);
}

bool ntex_lz_decompress(const u8* src, usize src_len, u8* dst, usize dst_len) noexcept {
    usize ip = 0;
    usize op = 0;
    while (ip < src_len) {
        const u8 tok = src[ip++];
        usize lit_len = tok >> 4u;
        if (lit_len == 15u) {
            u8 s = 255u;
            while (s == 255u) {
                if (ip >= src_len) return false;
                s = src[ip++];
                lit_len += s;
            }
        }
        if (ip + lit_len > src_len || op + lit_len > dst_len) {
            return false;
        }
        if (lit_len > 0u) {
            std::memcpy(dst + op, src + ip, lit_len);
            ip += lit_len;
            op += lit_len;
        }
        if (ip == src_len) {
            break;
        }
        if (ip + 2u > src_len) {
            return false;
        }
        const usize off = static_cast<usize>(src[ip]) | (static_cast<usize>(src[ip + 1u]) << 8u);
        ip += 2u;
        if (off == 0u || off > op) {
            return false;
        }
        usize match_len = (tok & 0x0Fu) + 4u;
        if ((tok & 0x0Fu) == 15u) {
            u8 s = 255u;
            while (s == 255u) {
                if (ip >= src_len) return false;
                s = src[ip++];
                match_len += s;
            }
        }
        if (op + match_len > dst_len) {
            return false;
        }
        for (usize k = 0; k < match_len; ++k) {
            dst[op + k] = dst[op + k - off];
        }
        op += match_len;
    }
    return op == dst_len;
}

std::filesystem::path resolve_ntex_cache_dir() {
    std::filesystem::path dir;
#if defined(_WIN32)
    if (const char* appdata = std::getenv("LOCALAPPDATA"); appdata && *appdata) {
        dir = std::filesystem::path(appdata) / "NOVA-LuminaRT" / "tex_cache_v1";
    }
#endif
    if (dir.empty()) {
        std::error_code ec;
        dir = std::filesystem::temp_directory_path(ec) / "NOVA-LuminaRT" / "tex_cache_v1";
    }
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return dir;
}

bool ntex_save_gacl(const std::filesystem::path& path, const u8* raw_blocks, u32 width, u32 height, u32 mip_levels,
                    u32 bc_mode, u32 vk_format, u32 total_blocks, u32 bpb, NtexSaveStats& out_stats) {
    if (total_blocks == 0u || (bpb != 8u && bpb != 16u)) return false;
    const u32 stride = (total_blocks + 3u) & ~3u;
    const usize shuffled_bytes = static_cast<usize>(stride) * bpb;
    std::vector<u8> planes(shuffled_bytes, 0u);

    // 1. Microsoft GACL Byte-Plane Transposition (SoA across all 16/8 bytes of each BC block)
    for (u32 b = 0; b < total_blocks; ++b) {
        const u8* blk = raw_blocks + static_cast<usize>(b) * bpb;
        for (u32 p = 0; p < bpb; ++p) {
            planes[static_cast<usize>(p) * stride + b] = blk[p];
        }
    }
    // 2. Reversible bytewise delta filter on mode & endpoint planes (0..7 for BC7/BC5/BC3, 0..3 for BC1)
    const u32 delta_planes = (bpb == 16u) ? 8u : 4u;
    for (u32 p = 0; p < delta_planes; ++p) {
        u8* pl = planes.data() + static_cast<usize>(p) * stride;
        u8 prev = 0;
        for (u32 b = 0; b < total_blocks; ++b) {
            const u8 cur = pl[b];
            pl[b] = static_cast<u8>(cur - prev);
            prev = cur;
        }
    }

    // 3. Fast entropy stage: Zstandard level 3 (~15-20x faster than level 9 with ~1% ratio delta),
    //    avoiding redundant LZ4 passes on the hot import path unless NOVA_NTEX_TRY_LZ4 is requested.
    std::vector<u8> comp;
    NtexSaveStats stats{};
    u32 codec = kNtexCodecZstd;
    {
        int level = 3;
        if (const char* lv = std::getenv("NOVA_NTEX_ZSTD_LEVEL"); lv && *lv) {
            level = std::clamp(std::atoi(lv), 1, ZSTD_maxCLevel());
        }
        std::vector<u8> zbuf(ZSTD_compressBound(planes.size()));
        const usize zn = ZSTD_compress(zbuf.data(), zbuf.size(), planes.data(), planes.size(), level);
        if (!ZSTD_isError(zn) && zn > 0u) {
            zbuf.resize(zn);
            stats.zstd_bytes = zn;
            comp = std::move(zbuf);
            codec = kNtexCodecZstd;
        }
    }
    if (comp.empty() || std::getenv("NOVA_NTEX_TRY_LZ4") != nullptr) {
        std::vector<u8> lzbuf;
        ntex_lz_compress(planes.data(), planes.size(), lzbuf);
        stats.lz4_bytes = lzbuf.size();
        if (comp.empty() || lzbuf.size() < comp.size()) {
            comp = std::move(lzbuf);
            codec = kNtexCodecLz4;
        }
    }

    NtexHeader hdr{};
    hdr.width = width;
    hdr.height = height;
    hdr.mip_levels = mip_levels;
    hdr.bc_mode = bc_mode;
    hdr.vk_format = vk_format;
    hdr.total_blocks = total_blocks;
    hdr.bpb = bpb;
    hdr.plane_stride = stride;
    hdr.shuffled_bytes = static_cast<u32>(shuffled_bytes);
    hdr.compressed_bytes = static_cast<u32>(comp.size());
    hdr.checksum = ntex_fnv32(comp.data(), comp.size());
    hdr.codec = codec;

    const std::filesystem::path tmp = path.string() + ".tmp";
    std::ofstream ofs(tmp, std::ios::binary | std::ios::trunc);
    if (!ofs) return false;
    ofs.write(reinterpret_cast<const char*>(&hdr), sizeof(hdr));
    ofs.write(reinterpret_cast<const char*>(comp.data()), static_cast<std::streamsize>(comp.size()));
    ofs.close();
    if (!ofs) {
        std::error_code ec;
        std::filesystem::remove(tmp, ec);
        return false;
    }
    std::error_code ec;
    std::filesystem::rename(tmp, path, ec);
    if (ec) {
        std::filesystem::remove(path, ec);
        ec.clear();
        std::filesystem::rename(tmp, path, ec);
        if (ec) {
            std::filesystem::remove(tmp, ec);
            return false;
        }
    }
    out_stats = stats;
    out_stats.codec = codec;
    out_stats.disk_bytes = sizeof(hdr) + comp.size();
    return true;
}

bool ntex_decode_gacl_bytes(const u8* buf, usize buf_len, u32 width, u32 height, u32 mip_levels, u32 bc_mode,
                            u32 vk_format, u32 expected_blocks, u32 expected_bpb,
                            std::vector<u8>& out_planes, u32& out_stride, usize& out_disk_bytes) {
    if (!buf || buf_len < sizeof(NtexHeader)) return false;
    NtexHeader hdr{};
    std::memcpy(&hdr, buf, sizeof(hdr));
    if (hdr.magic != kNtexMagic || hdr.version != kNtexVersion ||
        hdr.width != width || hdr.height != height || hdr.mip_levels != mip_levels ||
        hdr.bc_mode != bc_mode || hdr.vk_format != vk_format ||
        hdr.total_blocks != expected_blocks || hdr.bpb != expected_bpb ||
        hdr.compressed_bytes == 0u || hdr.compressed_bytes > (32u << 20) ||
        buf_len < sizeof(NtexHeader) + hdr.compressed_bytes ||
        hdr.shuffled_bytes != static_cast<u32>(static_cast<usize>(hdr.plane_stride) * hdr.bpb)) {
        return false;
    }
    const u8* comp = buf + sizeof(NtexHeader);
    if (ntex_fnv32(comp, hdr.compressed_bytes) != hdr.checksum) {
        return false;
    }
    out_planes.resize(hdr.shuffled_bytes);
    if (hdr.codec == kNtexCodecZstd) {
        const usize dn = ZSTD_decompress(out_planes.data(), out_planes.size(), comp, hdr.compressed_bytes);
        if (ZSTD_isError(dn) || dn != out_planes.size()) {
            return false;
        }
    } else if (hdr.codec == kNtexCodecLz4) {
        if (!ntex_lz_decompress(comp, hdr.compressed_bytes, out_planes.data(), out_planes.size())) {
            return false;
        }
    } else {
        return false;
    }
    const u32 delta_planes = (hdr.bpb == 16u) ? 8u : 4u;
    for (u32 p = 0; p < delta_planes; ++p) {
        u8* pl = out_planes.data() + static_cast<usize>(p) * hdr.plane_stride;
        u8 acc = 0;
        for (u32 b = 0; b < hdr.total_blocks; ++b) {
            acc = static_cast<u8>(acc + pl[b]);
            pl[b] = acc;
        }
    }
    out_stride = hdr.plane_stride;
    out_disk_bytes = sizeof(NtexHeader) + hdr.compressed_bytes;
    return true;
}

bool ntex_load_gacl(const std::filesystem::path& path, u32 width, u32 height, u32 mip_levels, u32 bc_mode,
                    u32 vk_format, u32 expected_blocks, u32 expected_bpb,
                    std::vector<u8>& out_planes, u32& out_stride, usize& out_disk_bytes) {
    // 1. Try direct disk path, 2. Try portable assets/tex_cache_v1/<hex>, 3. Try mounted assets.npak!
    const std::string fname = path.filename().string();
    auto try_disk = [&](const std::filesystem::path& p) -> bool {
        std::ifstream ifs(p, std::ios::binary | std::ios::ate);
        if (!ifs) return false;
        const auto sz = ifs.tellg();
        if (sz <= static_cast<std::streamoff>(sizeof(NtexHeader))) return false;
        std::vector<u8> raw(static_cast<usize>(sz));
        ifs.seekg(0, std::ios::beg);
        ifs.read(reinterpret_cast<char*>(raw.data()), sz);
        if (!ifs) return false;
        return ntex_decode_gacl_bytes(raw.data(), raw.size(), width, height, mip_levels, bc_mode,
                                      vk_format, expected_blocks, expected_bpb, out_planes, out_stride, out_disk_bytes);
    };
    if (try_disk(path)) return true;
    if (!fname.empty()) {
        if (try_disk(std::filesystem::path("assets") / "tex_cache_v1" / fname)) return true;
        if (nova::pak::global_pak().is_mounted()) {
            if (auto pak_read = nova::pak::global_pak().read_file("tex_cache_v1/" + fname)) {
                const std::vector<u8>& pak_bytes = *pak_read;
                if (ntex_decode_gacl_bytes(pak_bytes.data(), pak_bytes.size(), width, height, mip_levels, bc_mode,
                                           vk_format, expected_blocks, expected_bpb, out_planes, out_stride, out_disk_bytes)) {
                    return true;
                }
            }
        }
    }
    return false;
}

} // namespace

void ntex_gather_blocks(const u8* planes, u32 stride, u32 bpb, u64 b0, u64 b1, u8* out) noexcept {
    for (u32 p = 0; p < bpb; ++p) {
        const u8* pl = planes + static_cast<usize>(p) * stride;
        u8* dst = out + p;
        for (u64 b = b0; b < b1; ++b, dst += bpb) *dst = pl[b];
    }
}

bool ntex_read_mips(const Texture::StreamSource& src, u32 first, u32 last, std::vector<u8>& out_blocks,
                    usize& out_disk_bytes) {
    out_blocks.clear();
    out_disk_bytes = 0;
    if (first >= last || last > src.mip_levels) return false;
    // v2 files compress the whole chain as one frame, so the full plane set is decoded and only the
    // wanted mips are gathered (ntex v3 with one frame per mip will make this a partial read).
    std::vector<u8> planes;
    u32 stride = 0;
    if (!ntex_load_gacl(src.ntex_path, src.width, src.height, src.mip_levels, src.bc_mode, src.vk_format,
                        src.total_blocks, src.bpb, planes, stride, out_disk_bytes)) {
        return false;
    }
    const u64 b0 = bc_block_offset(src.width, src.height, first);
    const u64 b1 = bc_block_offset(src.width, src.height, last);
    if (b1 > src.total_blocks || b1 > stride) return false;
    out_blocks.resize(static_cast<usize>((b1 - b0) * src.bpb));
    ntex_gather_blocks(planes.data(), stride, src.bpb, b0, b1, out_blocks.data());
    return true;
}

bool ntex_source_exists(const Texture::StreamSource& src) {
    std::error_code ec;
    if (std::filesystem::exists(src.ntex_path, ec)) return true;
    const std::string fname = src.ntex_path.filename().string();
    if (fname.empty()) return false;
    if (std::filesystem::exists(std::filesystem::path("assets") / "tex_cache_v1" / fname, ec)) return true;
    return nova::pak::global_pak().is_mounted() && nova::pak::global_pak().exists("tex_cache_v1/" + fname);
}

// ---------------------------------------------------------------- resources

bool VulkanDevice::create_raw_buffer(usize size, VkBufferUsageFlags usage, Buffer& out, bool host_visible) {
    VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = size;
    bci.usage = usage;
    bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (!vk_ok(vkCreateBuffer(device_, &bci, nullptr, &out.buffer), "vkCreateBuffer")) {
        return false;
    }
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(device_, out.buffer, &req);
    constexpr VkMemoryPropertyFlags host = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    const VkMemoryPropertyFlags wanted = host_visible ? host : 0;
    const bool is_staging = host_visible && (usage == VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    std::optional<u32> type;
    if (is_staging) {
        // Keep staging buffers out of the small 256 MB BAR heap when possible.
        type = find_memory_type(req.memoryTypeBits, host);
    } else {
        type = find_memory_type(req.memoryTypeBits, wanted | VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (!type) {
            type = find_memory_type(req.memoryTypeBits, wanted);
        }
    }
    if (!type) {
        NOVA_ERROR("RHI", "no suitable memory type for buffer");
        vkDestroyBuffer(device_, out.buffer, nullptr);
        out = {};
        return false;
    }
    const bool device_address = (usage & VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT) != 0;
    bool allocated = mem_pool_.allocate(device_, req.size, req.alignment, *type, host_visible, device_address, false,
                                        out.alloc);
    if (!allocated) {
        auto fallback_type = find_memory_type(req.memoryTypeBits, wanted);
        if (fallback_type && *fallback_type != *type) {
            allocated = mem_pool_.allocate(device_, req.size, req.alignment, *fallback_type, host_visible,
                                           device_address, false, out.alloc);
        }
    }
    if (!allocated || !vk_ok(vkBindBufferMemory(device_, out.buffer, out.alloc.memory, out.alloc.offset),
                             "vkBindBufferMemory")) {
        if (!allocated) {
            NOVA_ERROR("RHI", "GPU buffer allocation failed ({} bytes)", size);
        }
        destroy_raw_buffer(out);
        return false;
    }
    out.mapped = out.alloc.mapped;
    out.size = size;
    if (device_address) {
        VkBufferDeviceAddressInfo ai{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO};
        ai.buffer = out.buffer;
        out.address = vkGetBufferDeviceAddress(device_, &ai);
    }
    return true;
}

bool VulkanDevice::ensure_ring_staging() {
    // Every user of the upload pool or the ring comes through here first: finish a deferred batch before reuse.
    if (upload_inflight_) {
        (void)retire_upload(true);
    }
    if (upload_pool_ == VK_NULL_HANDLE) {
        VkCommandPoolCreateInfo pci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pci.queueFamilyIndex = queue_family_;
        pci.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT | VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        if (!vk_ok(vkCreateCommandPool(device_, &pci, nullptr, &upload_pool_), "create upload command pool")) {
            return false;
        }
    }
    if (upload_fence_ == VK_NULL_HANDLE) {
        VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        if (!vk_ok(vkCreateFence(device_, &fci, nullptr, &upload_fence_), "create upload fence")) {
            return false;
        }
    }
    if (ring_staging_.buffer == VK_NULL_HANDLE) {
        // Persistent pinned GPU Ring Staging Buffer: 128 MB on high-VRAM discrete GPUs,
        // 16 MB on low-VRAM / legacy / software GPUs to avoid exhausting WDDM commit budget.
        const usize cap = (info_.software || low_vram_) ? (16ull << 20) : (128ull << 20);
        if (!create_raw_buffer(cap, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, ring_staging_, true)) {
            return false;
        }
        ring_head_ = 0;
        upload_telemetry_.ring_capacity_bytes = ring_staging_.size;
    }
    return true;
}

bool VulkanDevice::ring_alloc(usize bytes, usize alignment, VkBuffer& out_buf, usize& out_off, void*& out_ptr) {
    if (!ensure_ring_staging() || bytes > ring_staging_.size) {
        return false;
    }
    const usize align_mask = std::max<usize>(alignment, 16u) - 1u;
    usize off = (ring_head_ + align_mask) & ~align_mask;
    if (off + bytes > ring_staging_.size) {
        if (upload_batch_cmd_ != VK_NULL_HANDLE && ring_head_ > 0) {
            if (!flush_upload_batch(true)) return false;
            off = 0;
        } else {
            return false;
        }
    }
    ring_head_ = off + bytes;
    upload_telemetry_.ring_peak_bytes = std::max(upload_telemetry_.ring_peak_bytes, ring_head_);
    upload_telemetry_.total_dma_bytes += bytes;
    out_buf = ring_staging_.buffer;
    out_off = off;
    out_ptr = static_cast<std::byte*>(ring_staging_.mapped) + off;
    return true;
}

bool VulkanDevice::submit_upload_cmd(VkCommandBuffer cmd, const char* what) {
    vkEndCommandBuffer(cmd);
    if (device_lost_) {
        return false;
    }
    const auto t0 = std::chrono::steady_clock::now();
    const VkResult sub_r = submit_single_cmd(queue_, cmd, VK_NULL_HANDLE, 0, VK_NULL_HANDLE, upload_fence_);
    if (sub_r == VK_ERROR_DEVICE_LOST) {
        device_lost_ = true;
    }
    bool ok = vk_ok(sub_r, what);
    if (ok) {
        const VkResult wait_r = vkWaitForFences(device_, 1, &upload_fence_, VK_TRUE, UINT64_MAX);
        if (wait_r == VK_ERROR_DEVICE_LOST) {
            device_lost_ = true;
        }
        ok = vk_ok(wait_r, "upload fence wait") &&
             vk_ok(vkResetFences(device_, 1, &upload_fence_), "upload fence reset");
    }
    const f64 ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
    upload_telemetry_.total_dma_batches += 1;
    upload_telemetry_.total_dma_ms += ms;
    return ok;
}

void VulkanDevice::begin_upload_batch() {
    NOVA_VERIFY(!frame_active_, "upload batch must run outside begin_frame/end_frame");
    ++upload_batch_depth_;
    if (upload_batch_cmd_ != VK_NULL_HANDLE) {
        return;
    }
    if (!ensure_ring_staging()) {
        return;
    }
    // Dedicated upload pool + upload fence: ZERO vkDeviceWaitIdle stall when opening an upload batch!
    vkResetCommandPool(device_, upload_pool_, 0);
    VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ai.commandPool = upload_pool_;
    ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ai.commandBufferCount = 1;
    if (!vk_ok(vkAllocateCommandBuffers(device_, &ai, &upload_batch_cmd_), "upload batch alloc")) {
        upload_batch_cmd_ = VK_NULL_HANDLE;
        return;
    }
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(upload_batch_cmd_, &bi);
}

bool VulkanDevice::retire_upload(bool wait) {
    if (!upload_inflight_) {
        return true;
    }
    if (!wait && vkGetFenceStatus(device_, upload_fence_) != VK_SUCCESS) {
        return false;
    }
    const VkResult wr = vkWaitForFences(device_, 1, &upload_fence_, VK_TRUE, UINT64_MAX);
    if (wr == VK_ERROR_DEVICE_LOST) {
        device_lost_ = true;
    }
    const bool ok = vk_ok(wr, "deferred upload fence wait");
    (void)vkResetFences(device_, 1, &upload_fence_);
    upload_inflight_ = false;
    if (inflight_cmd_ != VK_NULL_HANDLE) {
        vkFreeCommandBuffers(device_, upload_pool_, 1, &inflight_cmd_);
        inflight_cmd_ = VK_NULL_HANDLE;
    }
    vkResetCommandPool(device_, upload_pool_, 0);
    ring_head_ = 0;
    // NTEX saves of the finished batch read back GPU data: only now is it complete.
    std::vector<PendingNtexSave> current = std::move(pending_ntex_saves_);
    pending_ntex_saves_ = std::move(inflight_ntex_saves_);
    inflight_ntex_saves_.clear();
    if (ok) {
        flush_pending_ntex_saves();
    } else {
        for (PendingNtexSave& p : pending_ntex_saves_) destroy_raw_buffer(p.readback);
        pending_ntex_saves_.clear();
    }
    pending_ntex_saves_ = std::move(current);
    for (Buffer& tb : inflight_trash_) destroy_raw_buffer(tb);
    inflight_trash_.clear();
    for (VkImageView v : inflight_trash_views_) {
        if (v) vkDestroyImageView(device_, v, nullptr);
    }
    inflight_trash_views_.clear();
    for (Image& ti : inflight_trash_images_) destroy_image(ti);
    inflight_trash_images_.clear();
    if (inflight_reset_bc_desc_ && bc_desc_pool_) {
        vkResetDescriptorPool(device_, bc_desc_pool_, 0);
        bc_desc_used_ = 0;
    }
    inflight_reset_bc_desc_ = false;
    return ok;
}

bool VulkanDevice::flush_upload_batch(bool reopen, bool deferred) {
    if (upload_batch_cmd_ == VK_NULL_HANDLE) {
        return true;
    }
    if (deferred && !reopen && async_upload_ && !device_lost_) {
        // Make every write of this batch (copies, layout transitions, BC compute, BLAS builds) visible to all
        // later submissions on this queue; submission order then replaces the CPU wait.
        VkMemoryBarrier2 mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
        mb.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        mb.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
        mb.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        mb.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
        VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        dep.memoryBarrierCount = 1;
        dep.pMemoryBarriers = &mb;
        cmd_dep_barrier(upload_batch_cmd_, dep);
        vkEndCommandBuffer(upload_batch_cmd_);
        const auto t0 = std::chrono::steady_clock::now();
        const VkResult sub_r = submit_single_cmd(queue_, upload_batch_cmd_, VK_NULL_HANDLE, 0, VK_NULL_HANDLE, upload_fence_);
        upload_telemetry_.total_dma_batches += 1;
        upload_telemetry_.total_dma_ms +=
            std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
        if (sub_r == VK_ERROR_DEVICE_LOST) {
            device_lost_ = true;
        }
        if (vk_ok(sub_r, "deferred upload batch submit")) {
            inflight_cmd_ = upload_batch_cmd_;
            upload_batch_cmd_ = VK_NULL_HANDLE;
            inflight_trash_ = std::move(batch_trash_);
            inflight_trash_views_ = std::move(batch_trash_views_);
            inflight_trash_images_ = std::move(batch_trash_images_);
            inflight_ntex_saves_ = std::move(pending_ntex_saves_);
            batch_trash_.clear();
            batch_trash_views_.clear();
            batch_trash_images_.clear();
            pending_ntex_saves_.clear();
            inflight_reset_bc_desc_ = bc_desc_pool_ && bc_desc_used_ > 0;
            batch_trash_bytes_ = 0;
            upload_inflight_ = true;
            return true;
        }
        // Submit failed: nothing is pending on the GPU, clean up exactly like the blocking path below.
        vkFreeCommandBuffers(device_, upload_pool_, 1, &upload_batch_cmd_);
        vkResetCommandPool(device_, upload_pool_, 0);
        upload_batch_cmd_ = VK_NULL_HANDLE;
        ring_head_ = 0;
        for (PendingNtexSave& p : pending_ntex_saves_) destroy_raw_buffer(p.readback);
        pending_ntex_saves_.clear();
        for (Buffer& tb : batch_trash_) destroy_raw_buffer(tb);
        batch_trash_.clear();
        for (VkImageView v : batch_trash_views_) {
            if (v) vkDestroyImageView(device_, v, nullptr);
        }
        batch_trash_views_.clear();
        for (Image& ti : batch_trash_images_) destroy_image(ti);
        batch_trash_images_.clear();
        if (bc_desc_pool_ && bc_desc_used_ > 0) {
            vkResetDescriptorPool(device_, bc_desc_pool_, 0);
            bc_desc_used_ = 0;
        }
        batch_trash_bytes_ = 0;
        return false;
    }
    const bool ok = submit_upload_cmd(upload_batch_cmd_, "upload batch submit");
    vkFreeCommandBuffers(device_, upload_pool_, 1, &upload_batch_cmd_);
    vkResetCommandPool(device_, upload_pool_, 0);
    upload_batch_cmd_ = VK_NULL_HANDLE;
    ring_head_ = 0;
    if (ok) {
        flush_pending_ntex_saves();
    } else {
        for (PendingNtexSave& p : pending_ntex_saves_) {
            destroy_raw_buffer(p.readback);
        }
        pending_ntex_saves_.clear();
    }
    for (Buffer& tb : batch_trash_) {
        destroy_raw_buffer(tb);
    }
    batch_trash_.clear();
    for (VkImageView v : batch_trash_views_) {
        if (v) vkDestroyImageView(device_, v, nullptr);
    }
    batch_trash_views_.clear();
    for (Image& ti : batch_trash_images_) {
        destroy_image(ti);
    }
    batch_trash_images_.clear();
    if (bc_desc_pool_ && bc_desc_used_ > 0) {
        vkResetDescriptorPool(device_, bc_desc_pool_, 0);
        bc_desc_used_ = 0;
    }
    batch_trash_bytes_ = 0;
    if (reopen && ok) {
        VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ai.commandPool = upload_pool_;
        ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ai.commandBufferCount = 1;
        if (vk_ok(vkAllocateCommandBuffers(device_, &ai, &upload_batch_cmd_), "upload batch realloc")) {
            VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
            bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            vkBeginCommandBuffer(upload_batch_cmd_, &bi);
        } else {
            upload_batch_cmd_ = VK_NULL_HANDLE;
        }
    }
    return ok;
}

void VulkanDevice::end_upload_batch() {
    if (upload_batch_depth_ == 0) return;
    --upload_batch_depth_;
    if (upload_batch_depth_ == 0) {
        flush_upload_batch(false, /*deferred=*/true);
    }
}

bool VulkanDevice::upload_buffer_staged(VkBuffer dst, const void* src, usize size) {
    if (size == 0 || src == nullptr) {
        return true;
    }
    if (!ensure_ring_staging()) {
        return false;
    }
    // Fast path: zero-allocation bump sub-allocation straight inside the Persistent 64 MB GPU Ring Staging Buffer!
    if (upload_batch_cmd_ != VK_NULL_HANDLE && size <= ring_staging_.size) {
        VkBuffer rbuf = VK_NULL_HANDLE;
        usize roff = 0;
        void* rptr = nullptr;
        if (!ring_alloc(size, 256u, rbuf, roff, rptr)) {
            return false;
        }
        std::memcpy(rptr, src, size);
        VkBufferCopy region{};
        region.srcOffset = roff;
        region.dstOffset = 0;
        region.size = size;
        vkCmdCopyBuffer(upload_batch_cmd_, rbuf, dst, 1, &region);
        return true;
    }
    if (upload_batch_cmd_ != VK_NULL_HANDLE) {
        if (!flush_upload_batch(false)) return false;
    }
    const usize chunk_cap = ring_staging_.size;
    const auto* bytes = static_cast<const std::byte*>(src);
    usize offset = 0;
    bool ok = true;
    while (offset < size && ok) {
        const usize n = std::min(chunk_cap, size - offset);
        std::memcpy(ring_staging_.mapped, bytes + offset, n);
        upload_telemetry_.ring_peak_bytes = std::max(upload_telemetry_.ring_peak_bytes, n);
        upload_telemetry_.total_dma_bytes += n;
        vkResetCommandPool(device_, upload_pool_, 0);
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ai.commandPool = upload_pool_;
        ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ai.commandBufferCount = 1;
        if (!vk_ok(vkAllocateCommandBuffers(device_, &ai, &cmd), "buffer upload alloc")) {
            ok = false;
            break;
        }
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer(cmd, &bi);
        VkBufferCopy region{};
        region.srcOffset = 0;
        region.dstOffset = offset;
        region.size = n;
        vkCmdCopyBuffer(cmd, ring_staging_.buffer, dst, 1, &region);
        ok = submit_upload_cmd(cmd, "buffer upload");
        vkFreeCommandBuffers(device_, upload_pool_, 1, &cmd);
        offset += n;
    }
    ring_head_ = 0;
    if (upload_batch_depth_ > 0 && ok) {
        vkResetCommandPool(device_, upload_pool_, 0);
        VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ai.commandPool = upload_pool_;
        ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ai.commandBufferCount = 1;
        if (vk_ok(vkAllocateCommandBuffers(device_, &ai, &upload_batch_cmd_), "upload batch resume")) {
            VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
            bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            vkBeginCommandBuffer(upload_batch_cmd_, &bi);
        }
    }
    return ok;
}

void VulkanDevice::destroy_raw_buffer(Buffer& b) {
    if (b.buffer) vkDestroyBuffer(device_, b.buffer, nullptr);
    mem_pool_.free(device_, b.alloc);
    b = {};
}

BufferHandle VulkanDevice::create_buffer(const BufferDesc& desc) {
    NOVA_ASSERT(desc.size > 0, "buffer size must be non-zero");
    VkBufferUsageFlags usage = 0;
    switch (desc.usage) {
    // Vertex buffers are also storage buffers so compute can write them in place (GPU cloth -> its mesh).
    case BufferUsage::Vertex: usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT; break;
    case BufferUsage::Index: usage = VK_BUFFER_USAGE_INDEX_BUFFER_BIT; break;
    case BufferUsage::Uniform: usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT; break;
    case BufferUsage::Storage: usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT; break;
    case BufferUsage::Indirect: usage = VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT; break;
    }
    if (info_.ray_tracing && desc.usage != BufferUsage::Uniform && desc.usage != BufferUsage::Indirect) {
        // Geometry doubles as BLAS build input and is read through shader pointers by hit shading.
        usage |= VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
                 VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;
    }
    if (desc.device_local) {
        usage |= VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    }
    Buffer b;
    if (!create_raw_buffer(desc.size, usage, b, /*host_visible=*/!desc.device_local)) {
        return {};
    }
    b.usage_kind = static_cast<u8>(desc.usage);
    if (desc.initial_data) {
        if (desc.device_local) {
            if (!upload_buffer_staged(b.buffer, desc.initial_data, desc.size)) {
                destroy_raw_buffer(b);
                return {};
            }
        } else {
            std::memcpy(b.mapped, desc.initial_data, desc.size);
        }
    }
    return {buffers_.add(b)};
}

void VulkanDevice::update_buffer(BufferHandle handle, const void* data, usize size, usize offset) {
    Buffer* b = buffers_.get(handle.id);
    NOVA_VERIFY(b, "invalid buffer handle");
    NOVA_VERIFY(b->mapped != nullptr, "cannot update_buffer on a device_local buffer");
    NOVA_VERIFY(offset <= b->size && size <= b->size - offset, "buffer update out of range");
    std::memcpy(static_cast<std::byte*>(b->mapped) + offset, data, size);
}

void VulkanDevice::read_buffer(BufferHandle handle, void* dst, usize size, usize offset) {
    Buffer* b = buffers_.get(handle.id);
    NOVA_VERIFY(b && dst, "invalid buffer handle or dst");
    NOVA_VERIFY(b->mapped != nullptr, "cannot read_buffer on a device_local buffer");
    NOVA_VERIFY(offset <= b->size && size <= b->size - offset, "buffer read out of range");
    std::memcpy(dst, static_cast<const std::byte*>(b->mapped) + offset, size);
}


bool VulkanDevice::ensure_bc_forge() {
    if (!texture_compression_bc_ || low_vram_ || !use_dynamic_rendering_ || std::getenv("NOVA_NO_BC_FORGE") != nullptr) {
        return false;
    }
    if (bc1_pipe_ != VK_NULL_HANDLE) {
        return true;
    }
    // 24 MB persistent DEVICE_LOCAL scratch buffers hold ALL 13 mip levels of a 4096x4096 BC7/BC5/BC3 texture (21.3 MB)!
    constexpr usize kBcScratchBytes = 24ull << 20;
    if (!create_raw_buffer(kBcScratchBytes,
                           VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                           bc_scratch_buf_, false) ||
        !create_raw_buffer(kBcScratchBytes,
                           VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                           bc_unshuffle_buf_, false)) {
        shutdown_bc_forge();
        return false;
    }

    VkDescriptorSetLayoutBinding bindings[2]{};
    bindings[0].binding = 0;
    bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    bindings[0].descriptorCount = 1;
    bindings[0].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    bindings[1].binding = 1;
    bindings[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    bindings[1].descriptorCount = 1;
    bindings[1].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;

    VkDescriptorSetLayoutCreateInfo dsl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    dsl.bindingCount = 2;
    dsl.pBindings = bindings;
    if (!vk_ok(vkCreateDescriptorSetLayout(device_, &dsl, nullptr, &bc_set_layout_), "BC-Forge set layout")) {
        shutdown_bc_forge();
        return false;
    }

    // Dedicated 2-SSBO layout for GACL GPU Compute Unshuffler (binding 1 = dst_blocks, binding 2 = src_planes)
    VkDescriptorSetLayoutBinding unsh_bindings[2]{};
    unsh_bindings[0].binding = 1;
    unsh_bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    unsh_bindings[0].descriptorCount = 1;
    unsh_bindings[0].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    unsh_bindings[1].binding = 2;
    unsh_bindings[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    unsh_bindings[1].descriptorCount = 1;
    unsh_bindings[1].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    VkDescriptorSetLayoutCreateInfo udsl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    udsl.bindingCount = 2;
    udsl.pBindings = unsh_bindings;
    if (!vk_ok(vkCreateDescriptorSetLayout(device_, &udsl, nullptr, &bc_unshuffle_set_layout_), "BC-Forge unshuffle set layout")) {
        shutdown_bc_forge();
        return false;
    }

    VkPushConstantRange pcr{VK_SHADER_STAGE_COMPUTE_BIT, 0, 16};
    VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    plci.setLayoutCount = 1;
    plci.pSetLayouts = &bc_set_layout_;
    plci.pushConstantRangeCount = 1;
    plci.pPushConstantRanges = &pcr;
    if (!vk_ok(vkCreatePipelineLayout(device_, &plci, nullptr, &bc_pipe_layout_), "BC-Forge pipeline layout")) {
        shutdown_bc_forge();
        return false;
    }
    VkPipelineLayoutCreateInfo uplci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    uplci.setLayoutCount = 1;
    uplci.pSetLayouts = &bc_unshuffle_set_layout_;
    uplci.pushConstantRangeCount = 1;
    uplci.pPushConstantRanges = &pcr;
    if (!vk_ok(vkCreatePipelineLayout(device_, &uplci, nullptr, &bc_unshuffle_pipe_layout_), "BC-Forge unshuffle pipe layout")) {
        shutdown_bc_forge();
        return false;
    }

    VkDescriptorPoolSize pool_sizes[2] = {
        {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 512},
        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 512},
    };
    VkDescriptorPoolCreateInfo dpci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dpci.maxSets = 512;
    dpci.poolSizeCount = 2;
    dpci.pPoolSizes = pool_sizes;
    if (!vk_ok(vkCreateDescriptorPool(device_, &dpci, nullptr, &bc_desc_pool_), "BC-Forge desc pool")) {
        shutdown_bc_forge();
        return false;
    }

    VkDescriptorPoolSize upool_size{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2};
    VkDescriptorPoolCreateInfo udpci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    udpci.maxSets = 1;
    udpci.poolSizeCount = 1;
    udpci.pPoolSizes = &upool_size;
    if (!vk_ok(vkCreateDescriptorPool(device_, &udpci, nullptr, &bc_unshuffle_pool_), "BC-Forge unshuffle pool")) {
        shutdown_bc_forge();
        return false;
    }
    VkDescriptorSetAllocateInfo udsai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    udsai.descriptorPool = bc_unshuffle_pool_;
    udsai.descriptorSetCount = 1;
    udsai.pSetLayouts = &bc_unshuffle_set_layout_;
    if (!vk_ok(vkAllocateDescriptorSets(device_, &udsai, &bc_unshuffle_set_), "BC-Forge unshuffle set")) {
        shutdown_bc_forge();
        return false;
    }
    VkDescriptorBufferInfo u_dst_bi{bc_scratch_buf_.buffer, 0, VK_WHOLE_SIZE};
    VkDescriptorBufferInfo u_src_bi{bc_unshuffle_buf_.buffer, 0, VK_WHOLE_SIZE};
    VkWriteDescriptorSet uw[2]{};
    uw[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    uw[0].dstSet = bc_unshuffle_set_;
    uw[0].dstBinding = 1;
    uw[0].descriptorCount = 1;
    uw[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    uw[0].pBufferInfo = &u_dst_bi;
    uw[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    uw[1].dstSet = bc_unshuffle_set_;
    uw[1].dstBinding = 2;
    uw[1].descriptorCount = 1;
    uw[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    uw[1].pBufferInfo = &u_src_bi;
    vkUpdateDescriptorSets(device_, 2, uw, 0, nullptr);

    VkShaderModuleCreateInfo smci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    smci.codeSize = sizeof(bc_compress_spv);
    smci.pCode = bc_compress_spv;
    VkShaderModule mod = VK_NULL_HANDLE;
    if (!vk_ok(vkCreateShaderModule(device_, &smci, nullptr, &mod), "BC-Forge shader module")) {
        shutdown_bc_forge();
        return false;
    }

    const char* entries[5] = {"bc1CS", "bc3CS", "bc5CS", "bc7CS", "bcUnshuffleCS"};
    VkComputePipelineCreateInfo cpis[5]{};
    for (int i = 0; i < 5; ++i) {
        cpis[i].sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
        cpis[i].stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        cpis[i].stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        cpis[i].stage.module = mod;
        cpis[i].stage.pName = entries[i];
        cpis[i].layout = (i == 4) ? bc_unshuffle_pipe_layout_ : bc_pipe_layout_;
    }
    VkPipeline pipes[5]{};
    const bool ok = vk_ok(vkCreateComputePipelines(device_, pipeline_cache_, 5, cpis, nullptr, pipes),
                          "BC-Forge compute pipelines");
    vkDestroyShaderModule(device_, mod, nullptr);
    if (!ok) {
        shutdown_bc_forge();
        return false;
    }
    bc1_pipe_ = pipes[0];
    bc3_pipe_ = pipes[1];
    bc5_pipe_ = pipes[2];
    bc7_pipe_ = pipes[3];
    bc_unshuffle_pipe_ = pipes[4];
    ntex_cache_enabled_ = (std::getenv("NOVA_NO_NTEX_CACHE") == nullptr);
    if (ntex_cache_enabled_) {
        ntex_cache_dir_ = resolve_ntex_cache_dir();
    }
    NOVA_INFO("RHI", "NOVA ZERO-GRAVITY GPU BC-FORGE active (BC1 8:1 / BC3, BC5 & Dual-Mode BC7 4:1 + GACL .ntex GPU Unshuffle Cache)");
    return true;
}

void VulkanDevice::ensure_ntex_io_worker() {
    std::lock_guard<std::mutex> lk(ntex_io_mtx_);
    if (ntex_io_running_) return;
    ntex_io_stop_ = false;
    ntex_io_running_ = true;
    ntex_io_thread_ = std::thread([this]() {
        const bool verbose = (std::getenv("NOVA_NTEX_VERBOSE") != nullptr);
        for (;;) {
            NtexAsyncJob job{};
            {
                std::unique_lock<std::mutex> ulk(ntex_io_mtx_);
                ntex_io_cv_.wait(ulk, [&]() { return ntex_io_stop_ || !ntex_io_queue_.empty(); });
                if (ntex_io_stop_ && ntex_io_queue_.empty()) break;
                job = std::move(ntex_io_queue_.front());
                ntex_io_queue_.pop_front();
                const usize jb = job.raw_blocks.size();
                ntex_io_queued_bytes_ = (ntex_io_queued_bytes_ >= jb) ? (ntex_io_queued_bytes_ - jb) : 0u;
            }
            if (!job.raw_blocks.empty()) {
                NtexSaveStats st{};
                if (ntex_save_gacl(job.path, job.raw_blocks.data(), job.width, job.height, job.mip_levels,
                                   job.bc_mode, job.vk_format, job.total_blocks, job.bpb, st)) {
                    ntex_disk_bytes_total_.fetch_add(st.disk_bytes, std::memory_order_relaxed);
                    if (verbose) {
                        const f64 raw = static_cast<f64>(job.raw_blocks.size());
                        NOVA_INFO("NTEX-GACL",
                                  "Saved {}x{} mode {} | raw BC {:.1f} KB | Zstd {:.1f} KB ({:.1f}%) | async",
                                  job.width, job.height, job.bc_mode, raw / 1024.0,
                                  static_cast<f64>(st.disk_bytes) / 1024.0,
                                  100.0 * (1.0 - static_cast<f64>(st.disk_bytes) / std::max(raw, 1.0)));
                    }
                }
            }
        }
    });
}

void VulkanDevice::stop_ntex_io_worker() {
    {
        std::lock_guard<std::mutex> lk(ntex_io_mtx_);
        if (!ntex_io_running_) return;
        ntex_io_stop_ = true;
    }
    ntex_io_cv_.notify_all();
    if (ntex_io_thread_.joinable()) {
        ntex_io_thread_.join();
    }
    std::lock_guard<std::mutex> lk(ntex_io_mtx_);
    ntex_io_queue_.clear();
    ntex_io_queued_bytes_ = 0;
    ntex_io_running_ = false;
    ntex_io_stop_ = false;
}

void VulkanDevice::flush_pending_ntex_saves() {
    if (pending_ntex_saves_.empty()) return;
    ensure_ntex_io_worker();
    constexpr usize kMaxQueuedNtexBytes = 192ull << 20; // 192 MB cap prevents OOM & keeps UI instant
    bool pushed = false;
    for (PendingNtexSave& p : pending_ntex_saves_) {
        if (p.readback.mapped && p.total_bc_bytes > 0u) {
            bool accept = false;
            {
                std::lock_guard<std::mutex> lk(ntex_io_mtx_);
                accept = (ntex_io_queued_bytes_ + p.total_bc_bytes <= kMaxQueuedNtexBytes);
            }
            if (accept) {
                NtexAsyncJob job{};
                job.path = std::move(p.path);
                job.raw_blocks.resize(p.total_bc_bytes);
                std::memcpy(job.raw_blocks.data(), p.readback.mapped, p.total_bc_bytes);
                job.width = p.width;
                job.height = p.height;
                job.mip_levels = p.mip_levels;
                job.bc_mode = p.bc_mode;
                job.vk_format = p.vk_format;
                job.total_blocks = p.total_blocks;
                job.bpb = p.bpb;
                {
                    std::lock_guard<std::mutex> lk(ntex_io_mtx_);
                    ntex_io_queued_bytes_ += job.raw_blocks.size();
                    ntex_io_queue_.push_back(std::move(job));
                }
                pushed = true;
            }
        }
        destroy_raw_buffer(p.readback);
    }
    pending_ntex_saves_.clear();
    if (pushed) {
        ntex_io_cv_.notify_one();
    }
}

void VulkanDevice::shutdown_bc_forge() {
    stop_ntex_io_worker();
    for (PendingNtexSave& p : pending_ntex_saves_) {
        destroy_raw_buffer(p.readback);
    }
    pending_ntex_saves_.clear();
    if (bc1_pipe_) { vkDestroyPipeline(device_, bc1_pipe_, nullptr); bc1_pipe_ = VK_NULL_HANDLE; }
    if (bc3_pipe_) { vkDestroyPipeline(device_, bc3_pipe_, nullptr); bc3_pipe_ = VK_NULL_HANDLE; }
    if (bc5_pipe_) { vkDestroyPipeline(device_, bc5_pipe_, nullptr); bc5_pipe_ = VK_NULL_HANDLE; }
    if (bc7_pipe_) { vkDestroyPipeline(device_, bc7_pipe_, nullptr); bc7_pipe_ = VK_NULL_HANDLE; }
    if (bc_unshuffle_pipe_) { vkDestroyPipeline(device_, bc_unshuffle_pipe_, nullptr); bc_unshuffle_pipe_ = VK_NULL_HANDLE; }
    if (bc_pipe_layout_) { vkDestroyPipelineLayout(device_, bc_pipe_layout_, nullptr); bc_pipe_layout_ = VK_NULL_HANDLE; }
    if (bc_unshuffle_pipe_layout_) { vkDestroyPipelineLayout(device_, bc_unshuffle_pipe_layout_, nullptr); bc_unshuffle_pipe_layout_ = VK_NULL_HANDLE; }
    if (bc_set_layout_) { vkDestroyDescriptorSetLayout(device_, bc_set_layout_, nullptr); bc_set_layout_ = VK_NULL_HANDLE; }
    if (bc_unshuffle_set_layout_) { vkDestroyDescriptorSetLayout(device_, bc_unshuffle_set_layout_, nullptr); bc_unshuffle_set_layout_ = VK_NULL_HANDLE; }
    if (bc_desc_pool_) { vkDestroyDescriptorPool(device_, bc_desc_pool_, nullptr); bc_desc_pool_ = VK_NULL_HANDLE; }
    if (bc_unshuffle_pool_) { vkDestroyDescriptorPool(device_, bc_unshuffle_pool_, nullptr); bc_unshuffle_pool_ = VK_NULL_HANDLE; }
    bc_unshuffle_set_ = VK_NULL_HANDLE;
    bc_desc_used_ = 0;
    destroy_raw_buffer(bc_scratch_buf_);
    destroy_raw_buffer(bc_unshuffle_buf_);
}

TextureHandle VulkanDevice::create_texture(const TextureDesc& in_desc) {
    NOVA_VERIFY(in_desc.width > 0 && in_desc.height > 0, "texture size must be non-zero");
    TextureDesc desc = in_desc;
    std::vector<u8> legacy_ds;
    if ((low_vram_ || !use_dynamic_rendering_) && desc.initial_data && !desc.render_target &&
        (desc.format == Format::RGBA8_sRGB || desc.format == Format::RGBA8_Unorm) &&
        (desc.width > 1024u || desc.height > 1024u)) {
        // Legacy low-VRAM GPUs (e.g. 1-2 GB GT 740): fast 2x box-downsample >1024px textures on CPU
        // to cut VRAM 16x and prevent Windows 2s TDR (VK_ERROR_DEVICE_LOST = -4) on 4K uploads.
        u32 cw = desc.width, ch = desc.height;
        const u8* src = static_cast<const u8*>(desc.initial_data);
        std::vector<u8> cur;
        while (cw > 1024u || ch > 1024u) {
            const u32 nw = std::max(1u, cw / 2u);
            const u32 nh = std::max(1u, ch / 2u);
            std::vector<u8> nxt(static_cast<usize>(nw) * nh * 4u);
            for (u32 y = 0; y < nh; ++y) {
                const u32 sy0 = std::min(ch - 1u, y * 2u);
                const u32 sy1 = std::min(ch - 1u, y * 2u + 1u);
                for (u32 x = 0; x < nw; ++x) {
                    const u32 sx0 = std::min(cw - 1u, x * 2u);
                    const u32 sx1 = std::min(cw - 1u, x * 2u + 1u);
                    const usize i00 = (static_cast<usize>(sy0) * cw + sx0) * 4u;
                    const usize i10 = (static_cast<usize>(sy0) * cw + sx1) * 4u;
                    const usize i01 = (static_cast<usize>(sy1) * cw + sx0) * 4u;
                    const usize i11 = (static_cast<usize>(sy1) * cw + sx1) * 4u;
                    const usize di  = (static_cast<usize>(y) * nw + x) * 4u;
                    for (usize c = 0; c < 4u; ++c) {
                        nxt[di + c] = static_cast<u8>((u32(src[i00 + c]) + u32(src[i10 + c]) +
                                                       u32(src[i01 + c]) + u32(src[i11 + c]) + 2u) >> 2u);
                    }
                }
            }
            cur = std::move(nxt);
            src = cur.data();
            cw = nw;
            ch = nh;
        }
        legacy_ds = std::move(cur);
        desc.width = cw;
        desc.height = ch;
        desc.initial_data = legacy_ds.data();
    }
    Texture t;
    t.format = to_vk(desc.format);
    NOVA_VERIFY(t.format != VK_FORMAT_UNDEFINED, "texture needs a concrete format");
    t.aspect = is_depth(t.format) ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
    t.extent = {desc.width, desc.height};
    t.sampled = desc.sampled;
    VkImageUsageFlags usage = 0;
    if (desc.render_target) {
        usage |= is_depth(t.format) ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    }
    if (desc.sampled) {
        usage |= VK_IMAGE_USAGE_SAMPLED_BIT;
    }
    if (desc.storage) {
        usage |= VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    }
    if (desc.transfer_src) {
        usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    }
    const u32 tex_depth = std::max(1u, desc.depth);
    t.array_layers = (tex_depth > 1u) ? 1u : std::max(1u, desc.array_layers);
    t.depth = tex_depth;
    if (tex_depth > 1u) {
        usage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    }
    u32 mip_levels = 1;
    if (desc.initial_data) {
        const bool is_rgba8 = (t.format == VK_FORMAT_R8G8B8A8_SRGB || t.format == VK_FORMAT_R8G8B8A8_UNORM);
        const bool is_float_hdr =
            (t.format == VK_FORMAT_R16G16B16A16_SFLOAT || t.format == VK_FORMAT_R32G32B32A32_SFLOAT ||
             t.format == VK_FORMAT_R32_SFLOAT);
        NOVA_VERIFY(!desc.render_target && (is_rgba8 || is_float_hdr),
                    "initial texture data needs a sampled-only RGBA8 / R32F / RGBA16F / RGBA32F texture");
        usage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        if (desc.mipmaps) {
            VkFormatProperties fp{};
            vkGetPhysicalDeviceFormatProperties(physical_, t.format, &fp);
            constexpr VkFormatFeatureFlags kBlitFeatures =
                VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT |
                VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
            if ((fp.optimalTilingFeatures & kBlitFeatures) == kBlitFeatures) {
                mip_levels = static_cast<u32>(std::bit_width(std::max(desc.width, desc.height)));
            }
        }

        // NOVA ZERO-GRAVITY GPU BC-FORGE:
        // On-GPU compute block compression for >= 256px RGBA8 textures -> 4x-8x less VRAM & 4x-8x higher L1/L2 cache density!
        if (is_rgba8 && texture_compression_bc_ && desc.compression != TextureCompression::None &&
            !desc.storage && !desc.transfer_src &&
            desc.width >= 256u && desc.height >= 256u &&
            (desc.width & 3u) == 0u && (desc.height & 3u) == 0u &&
            desc.width <= 4096u && desc.height <= 4096u &&
            ensure_bc_forge()) {
            const VkFormat src_fmt = t.format;
            u32 bc_mode = 0; // 0=BC1 (8:1), 1=BC3 (4:1), 2=BC5 (4:1 Normal XY), 3=BC7 (4:1 Dual-Mode 6+5)
            VkFormat bc_fmt = VK_FORMAT_BC1_RGBA_SRGB_BLOCK;
            if (desc.compression == TextureCompression::NormalBC5) {
                bc_mode = 2;
                bc_fmt = VK_FORMAT_BC5_UNORM_BLOCK;
            } else if (desc.compression == TextureCompression::ColorBC7) {
                bc_mode = 3;
                bc_fmt = (src_fmt == VK_FORMAT_R8G8B8A8_SRGB) ? VK_FORMAT_BC7_SRGB_BLOCK : VK_FORMAT_BC7_UNORM_BLOCK;
            } else if (desc.compression == TextureCompression::LinearBC7) {
                bc_mode = 3;
                bc_fmt = VK_FORMAT_BC7_UNORM_BLOCK;
            } else if (desc.compression == TextureCompression::LinearBC3) {
                bc_mode = 1;
                bc_fmt = VK_FORMAT_BC3_UNORM_BLOCK;
            } else {
                // AutoColor: fast alpha scan -> opaque uses 8:1 BC1, alpha cutout/blend uses 4:1 BC3!
                const auto* px = static_cast<const u8*>(desc.initial_data);
                const usize total_bytes = static_cast<usize>(desc.width) * desc.height * 4u;
                bool has_alpha = false;
                for (usize i = 3; i < total_bytes; i += 4u) {
                    if (px[i] < 250u) {
                        has_alpha = true;
                        break;
                    }
                }
                if (has_alpha) {
                    bc_mode = 1;
                    bc_fmt = (src_fmt == VK_FORMAT_R8G8B8A8_SRGB) ? VK_FORMAT_BC3_SRGB_BLOCK : VK_FORMAT_BC3_UNORM_BLOCK;
                } else {
                    bc_mode = 0;
                    bc_fmt = (src_fmt == VK_FORMAT_R8G8B8A8_SRGB) ? VK_FORMAT_BC1_RGBA_SRGB_BLOCK : VK_FORMAT_BC1_RGBA_UNORM_BLOCK;
                }
            }
            t.format = bc_fmt;
            t.asset = true;
            t.mip_levels = mip_levels;
            // TRANSFER_SRC: the mip streamer copies resident levels into a reallocated image.
            const VkImageUsageFlags bc_usage =
                VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
            if (allocate_image(t.format, bc_usage, t.aspect, t.extent, t.image, mip_levels) &&
                upload_texture_bc(t, src_fmt, bc_mode, desc.initial_data, mip_levels)) {
                const u32 id = textures_.add(t);
                register_bindless_texture(id, t);
                return {id};
            }
            // Fallback cleanly to uncompressed RGBA8 if BC path fails for any reason
            destroy_image(t.image);
            t.format = src_fmt;
            t.asset = false;
        }
    }
    t.asset = (desc.initial_data != nullptr) && desc.sampled && !desc.render_target && !desc.storage &&
              t.array_layers == 1u && tex_depth == 1u;
    t.mip_levels = mip_levels;
    if (!allocate_image(t.format, usage, t.aspect, t.extent, t.image, mip_levels, 0, t.array_layers, desc.is_array, tex_depth)) {
        destroy_image(t.image);
        return {};
    }
    if (desc.initial_data && !upload_texture(t, desc.initial_data, mip_levels)) {
        destroy_image(t.image);
        return {};
    }
    if (desc.storage && !frame_active_) {
        one_shot("init_storage_image", [&](VkCommandBuffer c) {
            const VkImageSubresourceRange range{t.aspect, 0, 1, 0, t.array_layers};
            VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            b.srcAccessMask = desc.initial_data ? VK_ACCESS_SHADER_READ_BIT : 0;
            b.dstAccessMask = desc.initial_data ? (VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT)
                                                : VK_ACCESS_TRANSFER_WRITE_BIT;
            b.oldLayout = desc.initial_data ? t.layout : VK_IMAGE_LAYOUT_UNDEFINED;
            b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
            b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.image = t.image.image;
            b.subresourceRange = range;
            vkCmdPipelineBarrier(c,
                                 desc.initial_data ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                 desc.initial_data ? (VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT)
                                                   : VK_PIPELINE_STAGE_TRANSFER_BIT,
                                 0, 0, nullptr, 0, nullptr, 1, &b);
            if (!desc.initial_data && t.aspect == VK_IMAGE_ASPECT_COLOR_BIT) {
                const VkClearColorValue zero{{0.0f, 0.0f, 0.0f, 0.0f}};
                vkCmdClearColorImage(c, t.image.image, VK_IMAGE_LAYOUT_GENERAL, &zero, 1, &range);
                VkImageMemoryBarrier b2{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
                b2.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                b2.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
                b2.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
                b2.newLayout = VK_IMAGE_LAYOUT_GENERAL;
                b2.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                b2.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                b2.image = t.image.image;
                b2.subresourceRange = range;
                vkCmdPipelineBarrier(c, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                     VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                                     0, 0, nullptr, 0, nullptr, 1, &b2);
            }
        });
        t.layout = VK_IMAGE_LAYOUT_GENERAL;
    }
    const u32 id = textures_.add(t);
    register_bindless_texture(id, t);
    return {id};
}

Device::GeometryMemoryStats VulkanDevice::geometry_memory_stats() const noexcept {
    GeometryMemoryStats out{};
    buffers_.for_each([&](const Buffer& b) {
        const u64 sz = static_cast<u64>(b.alloc.size ? b.alloc.size : b.size);
        if (b.mapped) {
            out.host_visible_bytes += sz;
            return;
        }
        switch (b.usage_kind) {
        case static_cast<u8>(BufferUsage::Vertex): out.vertex_bytes += sz; break;
        case static_cast<u8>(BufferUsage::Index): out.index_bytes += sz; break;
        case static_cast<u8>(BufferUsage::Storage): out.storage_bytes += sz; break;
        case static_cast<u8>(BufferUsage::Uniform): out.uniform_bytes += sz; break;
        case static_cast<u8>(BufferUsage::Indirect): out.indirect_bytes += sz; break;
        default: out.storage_bytes += sz; break;
        }
    });
    blases_.for_each([&](const Accel& a) {
        ++out.blas_count;
        out.blas_bytes += static_cast<u64>(a.storage.size);
        out.blas_scratch_bytes += static_cast<u64>(a.scratch.size);
    });
    tlases_.for_each([&](const Accel& a) {
        ++out.tlas_count;
        out.tlas_bytes += static_cast<u64>(a.storage.size + a.scratch.size + a.instances.size);
    });
    return out;
}

Device::TextureMemoryStats VulkanDevice::texture_memory_stats() const noexcept {
    TextureMemoryStats out{};
    // Texel-block units per mip (BC = 4x4 blocks, others = texels). Bytes-per-unit cancels in the
    // capped/full ratio, which is then applied to the real allocation size (alignment included).
    const auto units = [](u32 w, u32 h, bool bc) -> u64 {
        return bc ? static_cast<u64>((w + 3u) / 4u) * ((h + 3u) / 4u) : static_cast<u64>(w) * h;
    };
    textures_.for_each([&](const Texture& t) {
        const u64 bytes = static_cast<u64>(t.image.alloc.size);
        ++out.total_textures;
        out.total_bytes += bytes;
        if (!t.asset) return;
        ++out.asset_textures;
        out.asset_bytes += bytes;
        if (t.stream) {
            ++out.streamable_textures;
            out.streamable_resident_bytes += bytes;
            u64 full_blocks = 0, res_blocks = 0;
            for (u32 m = 0; m < t.stream->mip_levels; ++m) {
                const u64 b = bc_mip_blocks(t.stream->width, t.stream->height, m);
                full_blocks += b;
                if (m >= t.first_mip) res_blocks += b;
            }
            out.streamable_full_bytes += (res_blocks > 0u)
                ? static_cast<u64>(static_cast<double>(bytes) * static_cast<double>(full_blocks) /
                                   static_cast<double>(res_blocks))
                : bytes;
        }
        if (std::max(t.extent.width, t.extent.height) > 1024u) ++out.asset_textures_over_1k;
        const bool bc = t.format >= VK_FORMAT_BC1_RGB_UNORM_BLOCK && t.format <= VK_FORMAT_BC7_SRGB_BLOCK;
        const u32 mips = std::max(1u, t.mip_levels);
        u64 full = 0;
        u64 capped[4] = {0, 0, 0, 0};
        constexpr u32 kCaps[4] = {2048u, 1024u, 512u, 256u};
        for (u32 m = 0; m < mips; ++m) {
            const u32 w = std::max(1u, t.extent.width >> m);
            const u32 h = std::max(1u, t.extent.height >> m);
            const u64 u = units(w, h, bc);
            full += u;
            for (u32 c = 0; c < 4u; ++c) {
                if (std::max(w, h) <= kCaps[c]) capped[c] += u;
            }
        }
        u64* dst[4] = {&out.asset_bytes_cap_2048, &out.asset_bytes_cap_1024, &out.asset_bytes_cap_512,
                       &out.asset_bytes_cap_256};
        for (u32 c = 0; c < 4u; ++c) {
            // No mip small enough (single-mip texture larger than the cap) -> cannot shrink, stays full.
            const u64 kept = (capped[c] == 0u || full == 0u) ? bytes
                           : static_cast<u64>(static_cast<double>(bytes) * static_cast<double>(capped[c]) /
                                              static_cast<double>(full));
            *dst[c] += kept;
        }
    });
    return out;
}

void VulkanDevice::upload_texture_raw(TextureHandle handle, const void* data, usize bytes) {
    Texture* t = textures_.get(handle.id);
    NOVA_VERIFY(t && data && bytes > 0, "invalid upload_texture_raw arguments");
    NOVA_VERIFY(!frame_active_, "upload_texture_raw must run outside begin_frame/end_frame");
    Buffer staging;
    if (!create_raw_buffer(bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, staging, true)) {
        return;
    }
    std::memcpy(staging.mapped, data, bytes);
    const VkImageLayout prev_layout = t->layout;
    const VkImageLayout target_layout = (prev_layout == VK_IMAGE_LAYOUT_GENERAL)
                                            ? VK_IMAGE_LAYOUT_GENERAL
                                            : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    one_shot("upload_texture_raw", [&](VkCommandBuffer c) {
        VkImageMemoryBarrier to_dst{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        to_dst.srcAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        to_dst.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        to_dst.oldLayout = prev_layout;
        to_dst.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        to_dst.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        to_dst.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        to_dst.image = t->image.image;
        to_dst.subresourceRange = {t->aspect, 0, 1, 0, t->array_layers};
        vkCmdPipelineBarrier(c, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             0, 0, nullptr, 0, nullptr, 1, &to_dst);

        VkBufferImageCopy region{};
        region.imageSubresource = {t->aspect, 0, 0, t->array_layers};
        region.imageExtent = {t->extent.width, t->extent.height, std::max(1u, t->depth)};
        vkCmdCopyBufferToImage(c, staging.buffer, t->image.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

        VkImageMemoryBarrier to_read{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        to_read.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        to_read.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        to_read.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        to_read.newLayout = target_layout;
        to_read.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        to_read.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        to_read.image = t->image.image;
        to_read.subresourceRange = {t->aspect, 0, 1, 0, t->array_layers};
        vkCmdPipelineBarrier(c, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT |
                                 VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                             0, 0, nullptr, 0, nullptr, 1, &to_read);
    });
    destroy_raw_buffer(staging);
    t->layout = target_layout;
    register_bindless_texture(handle.id, *t);
}

// GPU Compute Real-Time Block Compressor: uploads RGBA8 -> generates linear mipmaps -> dispatches BC1/BC3/BC5
// across ALL mip levels in parallel on GPU (< 0.9 ms for 4K!) -> copies compressed blocks to final BC image!
bool VulkanDevice::upload_texture_bc(Texture& t, VkFormat src_fmt, u32 bc_mode, const void* rgba, u32 mip_levels) {
    NOVA_VERIFY(!frame_active_, "BC textures must be created outside begin_frame/end_frame");
    const usize bytes = static_cast<usize>(t.extent.width) * t.extent.height * 4u;
    const bool batched = (upload_batch_cmd_ != VK_NULL_HANDLE);
    if (!ensure_ring_staging() || !ensure_bc_forge()) {
        return false;
    }

    const usize bpb = (bc_mode == 0u) ? 8u : 16u;
    std::vector<usize> mip_bc_off(mip_levels);
    usize total_bc_bytes = 0;
    {
        u32 mw = t.extent.width, mh = t.extent.height;
        for (u32 m = 0; m < mip_levels; ++m) {
            mip_bc_off[m] = total_bc_bytes;
            const usize bx = (mw + 3u) >> 2u;
            const usize by = (mh + 3u) >> 2u;
            total_bc_bytes += bx * by * bpb;
            mw = std::max(1u, mw >> 1u);
            mh = std::max(1u, mh >> 1u);
        }
    }
    if (total_bc_bytes == 0 || total_bc_bytes > bc_scratch_buf_.size) {
        return false;
    }
    const u32 total_blocks = static_cast<u32>(total_bc_bytes / bpb);

    // ---- Microsoft GACL .ntex Content-Addressed Disk Cache (Fast GPU Unshuffle Path!) ----
    std::filesystem::path ntex_path;
    if (ntex_cache_enabled_ && !ntex_cache_dir_.empty()) {
        const u64 h64 = ntex_content_hash(t.extent.width, t.extent.height, mip_levels, bc_mode,
                                          static_cast<u32>(t.format), rgba, bytes);
        char hex[32];
        std::snprintf(hex, sizeof(hex), "%016llx.ntex", static_cast<unsigned long long>(h64));
        ntex_path = ntex_cache_dir_ / hex;
        nova::ntex_usage::record(hex); // the game exporter bundles only the cache files this session used
        {
            auto src = std::make_shared<Texture::StreamSource>();
            src->ntex_path = ntex_path;
            src->width = t.extent.width;
            src->height = t.extent.height;
            src->mip_levels = mip_levels;
            src->bc_mode = bc_mode;
            src->vk_format = static_cast<u32>(t.format);
            src->total_blocks = total_blocks;
            src->bpb = static_cast<u32>(bpb);
            t.stream = std::move(src);
            t.stream_serial = ++stream_serial_counter_;
        }

        std::vector<u8> planes;
        u32 plane_stride = 0;
        usize disk_bytes = 0;
        if (bc_unshuffle_pipe_ != VK_NULL_HANDLE &&
            ntex_load_gacl(ntex_path, t.extent.width, t.extent.height, mip_levels, bc_mode,
                           static_cast<u32>(t.format), total_blocks, static_cast<u32>(bpb),
                           planes, plane_stride, disk_bytes) &&
            planes.size() <= bc_unshuffle_buf_.size) {
            if (batched && batch_trash_bytes_ + planes.size() > (160ull << 20)) {
                if (!flush_upload_batch(true)) {
                    return false;
                }
            }
            VkBuffer p_buf = VK_NULL_HANDLE;
            usize p_off = 0;
            void* p_ptr = nullptr;
            Buffer p_fallback{};
            bool p_ring = false;
            if (batched && planes.size() <= ring_staging_.size) {
                if (!ring_alloc(planes.size(), 256u, p_buf, p_off, p_ptr)) return false;
                p_ring = true;
            } else if (!batched && planes.size() <= ring_staging_.size) {
                p_buf = ring_staging_.buffer;
                p_off = 0;
                p_ptr = ring_staging_.mapped;
                p_ring = true;
            } else {
                if (!create_raw_buffer(planes.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT, p_fallback, true)) return false;
                p_buf = p_fallback.buffer;
                p_off = 0;
                p_ptr = p_fallback.mapped;
            }
            std::memcpy(p_ptr, planes.data(), planes.size());

            // Mip streaming: the .ntex is on disk, so only the tail needs to be resident now; the streamer
            // brings sharper mips in when something on screen asks for them.
            u32 first_res = 0;
            if (stream_enabled_ && t.stream) {
                first_res = stream_tail_first_mip(t.extent.width, t.extent.height, mip_levels, stream_tail_px_);
                if (first_res > 0u) {
                    const VkExtent2D te{std::max(1u, t.extent.width >> first_res),
                                        std::max(1u, t.extent.height >> first_res)};
                    Image tail{};
                    if (allocate_image(t.format,
                                       VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                                           VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                                       t.aspect, te, tail, mip_levels - first_res)) {
                        destroy_image(t.image); // never recorded anywhere yet
                        t.image = tail;
                        t.extent = te;
                        t.source_state = 1u;
                    } else {
                        destroy_image(tail);
                        first_res = 0;
                    }
                }
            }
            const u32 res_levels = mip_levels - first_res;

            VkCommandBuffer ucmd = upload_batch_cmd_;
            if (!batched) {
                vkResetCommandPool(device_, upload_pool_, 0);
                VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
                ai.commandPool = upload_pool_;
                ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
                ai.commandBufferCount = 1;
                if (!vk_ok(vkAllocateCommandBuffers(device_, &ai, &ucmd), "ntex unshuffle cmd alloc")) {
                    if (!p_ring) destroy_raw_buffer(p_fallback);
                    return false;
                }
                VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
                bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
                vkBeginCommandBuffer(ucmd, &bi);
            }

            constexpr VkPipelineStageFlags2 kTransfer = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
            constexpr VkPipelineStageFlags2 kCompute = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
            auto mem_bar = [&](VkPipelineStageFlags2 src_s, VkAccessFlags2 src_a,
                               VkPipelineStageFlags2 dst_s, VkAccessFlags2 dst_a) {
                VkMemoryBarrier2 mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
                mb.srcStageMask = src_s;
                mb.srcAccessMask = src_a;
                mb.dstStageMask = dst_s;
                mb.dstAccessMask = dst_a;
                VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
                dep.memoryBarrierCount = 1;
                dep.pMemoryBarriers = &mb;
                cmd_dep_barrier(ucmd, dep);
            };
            auto img_bar_u = [&](VkImage img, VkImageLayout old_l, VkImageLayout new_l,
                                 VkPipelineStageFlags2 src_s, VkAccessFlags2 src_a,
                                 VkPipelineStageFlags2 dst_s, VkAccessFlags2 dst_a) {
                VkImageMemoryBarrier2 ib{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
                ib.srcStageMask = src_s;
                ib.srcAccessMask = src_a;
                ib.dstStageMask = dst_s;
                ib.dstAccessMask = dst_a;
                ib.oldLayout = old_l;
                ib.newLayout = new_l;
                ib.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                ib.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                ib.image = img;
                ib.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, res_levels, 0, 1};
                VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
                dep.imageMemoryBarrierCount = 1;
                dep.pImageMemoryBarriers = &ib;
                cmd_dep_barrier(ucmd, dep);
            };

            // 1. Copy GACL plane-shuffled buffer -> DEVICE_LOCAL bc_unshuffle_buf_
            mem_bar(kCompute | kTransfer, VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_TRANSFER_READ_BIT,
                    kTransfer, VK_ACCESS_2_TRANSFER_WRITE_BIT);
            VkBufferCopy pcpy{p_off, 0, planes.size()};
            vkCmdCopyBuffer(ucmd, p_buf, bc_unshuffle_buf_.buffer, 1, &pcpy);

            // 2. Single coalesced GPU Compute dispatch: GACL Byte-Planes -> Interleaved Hardware BC Blocks!
            mem_bar(kTransfer, VK_ACCESS_2_TRANSFER_WRITE_BIT | VK_ACCESS_2_TRANSFER_READ_BIT,
                    kCompute, VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
            vkCmdBindPipeline(ucmd, VK_PIPELINE_BIND_POINT_COMPUTE, bc_unshuffle_pipe_);
            vkCmdBindDescriptorSets(ucmd, VK_PIPELINE_BIND_POINT_COMPUTE, bc_unshuffle_pipe_layout_, 0, 1,
                                    &bc_unshuffle_set_, 0, nullptr);
            struct UnshPush { u32 total_blocks, bpb, stride, pad; };
            UnshPush upc{total_blocks, static_cast<u32>(bpb), plane_stride, 0u};
            vkCmdPushConstants(ucmd, bc_unshuffle_pipe_layout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(upc), &upc);
            vkCmdDispatch(ucmd, (total_blocks + 63u) >> 6u, 1u, 1u);

            // 3. Copy all unshuffled mip levels -> final hardware BC VkImage
            mem_bar(kCompute, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, kTransfer, VK_ACCESS_2_TRANSFER_READ_BIT);
            std::vector<VkBufferImageCopy> ucopies(res_levels);
            u32 mw = t.extent.width, mh = t.extent.height; // level 0 of the (possibly tail-only) image
            for (u32 l = 0; l < res_levels; ++l) {
                ucopies[l] = {};
                ucopies[l].bufferOffset = mip_bc_off[first_res + l];
                ucopies[l].imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, l, 0, 1};
                ucopies[l].imageExtent = {mw, mh, 1};
                mw = std::max(1u, mw >> 1u);
                mh = std::max(1u, mh >> 1u);
            }
            img_bar_u(t.image.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                      VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE, kTransfer, VK_ACCESS_2_TRANSFER_WRITE_BIT);
            vkCmdCopyBufferToImage(ucmd, bc_scratch_buf_.buffer, t.image.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                   res_levels, ucopies.data());
            img_bar_u(t.image.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                      kTransfer, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                      VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

            bool ok_u = true;
            if (batched) {
                if (!p_ring) {
                    batch_trash_bytes_ += planes.size();
                    batch_trash_.push_back(p_fallback);
                }
            } else {
                ok_u = submit_upload_cmd(ucmd, "ntex unshuffle submit");
                vkFreeCommandBuffers(device_, upload_pool_, 1, &ucmd);
                vkResetCommandPool(device_, upload_pool_, 0);
                if (!p_ring) destroy_raw_buffer(p_fallback);
            }
            if (ok_u) {
                t.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                t.mip_levels = res_levels;
                t.first_mip = first_res;
                t.target_first_mip = first_res;
                ++ntex_cache_hits_;
                bc_raw_bytes_total_ += (bytes * 4u) / 3u;
                bc_comp_bytes_total_ += total_bc_bytes;
                ntex_disk_bytes_total_.fetch_add(disk_bytes, std::memory_order_relaxed);
                if (ntex_cache_hits_ == 1u || (ntex_cache_hits_ % 16u) == 0u || t.extent.width >= 4096u) {
                    NOVA_INFO("NTEX-GACL",
                              "Cache HIT {}x{} ({}) | disk {:.1f} KB vs raw BC {:.1f} KB ({:.1f}% saved) | GPU Unshuffle",
                              t.extent.width, t.extent.height,
                              bc_mode == 0u ? "BC1" : (bc_mode == 1u ? "BC3" : (bc_mode == 2u ? "BC5" : "BC7")),
                              static_cast<f64>(disk_bytes) / 1024.0,
                              static_cast<f64>(total_bc_bytes) / 1024.0,
                              100.0 * (1.0 - static_cast<f64>(disk_bytes) / std::max<f64>(static_cast<f64>(total_bc_bytes), 1.0)));
                }
                return true;
            }
        }
    }

    // Flush batch BEFORE allocating temp staging resources or descriptor sets if approaching limits!
    // Keep GPU compute batches <= 64 MB so heavy 2K/4K BC7 dispatches never stall the GPU or risk Windows 2s TDR.
    if (batched && (bc_desc_used_ + mip_levels > 256u || batch_trash_bytes_ + bytes > (64ull << 20))) {
        if (!flush_upload_batch(true)) {
            return false;
        }
    }

    VkBuffer src_buf = VK_NULL_HANDLE;
    usize src_off = 0;
    void* src_ptr = nullptr;
    Buffer fallback_staging{};
    bool used_ring = false;
    if (batched && bytes <= ring_staging_.size) {
        if (!ring_alloc(bytes, 256u, src_buf, src_off, src_ptr)) {
            return false;
        }
        used_ring = true;
    } else if (!batched && bytes <= ring_staging_.size) {
        src_buf = ring_staging_.buffer;
        src_off = 0;
        src_ptr = ring_staging_.mapped;
        upload_telemetry_.ring_peak_bytes = std::max(upload_telemetry_.ring_peak_bytes, bytes);
        upload_telemetry_.total_dma_bytes += bytes;
        used_ring = true;
    } else {
        if (!create_raw_buffer(bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, fallback_staging, true)) {
            return false;
        }
        src_buf = fallback_staging.buffer;
        src_off = 0;
        src_ptr = fallback_staging.mapped;
        upload_telemetry_.total_dma_bytes += bytes;
    }
    std::memcpy(src_ptr, rgba, bytes);

    // Temporary mutable RGBA8 staging image for hardware-accelerated linear mipmap blitting
    Image tmp_rgba{};
    const VkImageUsageFlags tmp_usage =
        VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    if (!allocate_image(src_fmt, tmp_usage, VK_IMAGE_ASPECT_COLOR_BIT, t.extent, tmp_rgba, mip_levels,
                        VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT)) {
        if (!used_ring) destroy_raw_buffer(fallback_staging);
        return false;
    }

    std::vector<VkImageView> mip_views(mip_levels, VK_NULL_HANDLE);
    bool views_ok = true;
    for (u32 m = 0; m < mip_levels; ++m) {
        VkImageViewCreateInfo vci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vci.image = tmp_rgba.image;
        vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        // UNORM view returns raw encoded bytes [0..1] so sRGB BC1/BC3 encodes exact sRGB values!
        vci.format = VK_FORMAT_R8G8B8A8_UNORM;
        vci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, m, 1, 0, 1};
        if (!vk_ok(vkCreateImageView(device_, &vci, nullptr, &mip_views[m]), "BC-Forge mip view")) {
            views_ok = false;
            break;
        }
    }
    if (!views_ok) {
        for (VkImageView v : mip_views) { if (v) vkDestroyImageView(device_, v, nullptr); }
        destroy_image(tmp_rgba);
        if (!used_ring) destroy_raw_buffer(fallback_staging);
        return false;
    }

    std::vector<VkDescriptorSetLayout> layouts(mip_levels, bc_set_layout_);
    std::vector<VkDescriptorSet> dsets(mip_levels, VK_NULL_HANDLE);
    VkDescriptorSetAllocateInfo dsai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    dsai.descriptorPool = bc_desc_pool_;
    dsai.descriptorSetCount = mip_levels;
    dsai.pSetLayouts = layouts.data();
    if (!vk_ok(vkAllocateDescriptorSets(device_, &dsai, dsets.data()), "BC-Forge desc alloc")) {
        for (VkImageView v : mip_views) vkDestroyImageView(device_, v, nullptr);
        destroy_image(tmp_rgba);
        if (!used_ring) destroy_raw_buffer(fallback_staging);
        return false;
    }
    bc_desc_used_ += mip_levels;

    std::vector<VkDescriptorImageInfo> img_infos(mip_levels);
    VkDescriptorBufferInfo buf_info{bc_scratch_buf_.buffer, 0, VK_WHOLE_SIZE};
    std::vector<VkWriteDescriptorSet> writes(static_cast<usize>(mip_levels) * 2u);
    for (u32 m = 0; m < mip_levels; ++m) {
        img_infos[m] = {VK_NULL_HANDLE, mip_views[m], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        writes[m * 2u + 0u] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, dsets[m], 0, 0, 1,
                               VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, &img_infos[m], nullptr, nullptr};
        writes[m * 2u + 1u] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, dsets[m], 1, 0, 1,
                               VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &buf_info, nullptr};
    }
    vkUpdateDescriptorSets(device_, static_cast<u32>(writes.size()), writes.data(), 0, nullptr);

    VkCommandBuffer cmd = upload_batch_cmd_;
    if (!batched) {
        vkResetCommandPool(device_, upload_pool_, 0);
        VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ai.commandPool = upload_pool_;
        ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ai.commandBufferCount = 1;
        vkAllocateCommandBuffers(device_, &ai, &cmd);
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer(cmd, &bi);
    }

    auto img_bar = [&](VkImage img, u32 level, u32 count, VkImageLayout from, VkImageLayout to,
                       VkPipelineStageFlags2 src_s, VkAccessFlags2 src_a,
                       VkPipelineStageFlags2 dst_s, VkAccessFlags2 dst_a) {
        VkImageMemoryBarrier2 b = image_barrier(img, VK_IMAGE_ASPECT_COLOR_BIT, from, to, src_s, src_a, dst_s, dst_a);
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, level, count, 0, 1};
        cmd_barriers(cmd, {&b, 1});
    };
    constexpr auto kTransfer = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    constexpr auto kCompute = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;

    // 1. Upload RGBA8 mip 0 + generate full linear mip chain into tmp_rgba
    img_bar(tmp_rgba.image, 0, mip_levels, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE, kTransfer, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    VkBufferImageCopy mip0_copy{};
    mip0_copy.bufferOffset = src_off;
    mip0_copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    mip0_copy.imageExtent = {t.extent.width, t.extent.height, 1};
    vkCmdCopyBufferToImage(cmd, src_buf, tmp_rgba.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &mip0_copy);

    i32 bw = static_cast<i32>(t.extent.width);
    i32 bh = static_cast<i32>(t.extent.height);
    for (u32 level = 1; level < mip_levels; ++level) {
        img_bar(tmp_rgba.image, level - 1, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                kTransfer, VK_ACCESS_2_TRANSFER_WRITE_BIT, kTransfer, VK_ACCESS_2_TRANSFER_READ_BIT);
        const i32 nw = std::max(1, bw / 2);
        const i32 nh = std::max(1, bh / 2);
        VkImageBlit blit{};
        blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level - 1, 0, 1};
        blit.srcOffsets[1] = {bw, bh, 1};
        blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, 0, 1};
        blit.dstOffsets[1] = {nw, nh, 1};
        vkCmdBlitImage(cmd, tmp_rgba.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, tmp_rgba.image,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
        img_bar(tmp_rgba.image, level - 1, 1, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                kTransfer, VK_ACCESS_2_TRANSFER_READ_BIT, kCompute, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        bw = nw;
        bh = nh;
    }
    img_bar(tmp_rgba.image, mip_levels - 1, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            kTransfer, VK_ACCESS_2_TRANSFER_WRITE_BIT, kCompute, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

    // 2. Ensure any previous texture copy from shared bc_scratch_buf_ finished before compute overwrites it!
    {
        VkMemoryBarrier2 mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
        mb.srcStageMask = kTransfer;
        mb.srcAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
        mb.dstStageMask = kCompute;
        mb.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
        VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        dep.memoryBarrierCount = 1;
        dep.pMemoryBarriers = &mb;
        cmd_dep_barrier(cmd, dep);
    }

    // 3. Dispatch GPU Compute BC1 / BC3 / BC5 / BC7 compressor across ALL mip levels!
    VkPipeline pipe = (bc_mode == 0u) ? bc1_pipe_
                    : (bc_mode == 1u) ? bc3_pipe_
                    : (bc_mode == 2u) ? bc5_pipe_
                                      : bc7_pipe_;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
    struct BcPush { u32 w, h, bx, off_u32; };
    u32 mw = t.extent.width, mh = t.extent.height;
    std::vector<VkBufferImageCopy> bc_copies(mip_levels);
    for (u32 m = 0; m < mip_levels; ++m) {
        const u32 bx = (mw + 3u) >> 2u;
        const u32 by = (mh + 3u) >> 2u;
        BcPush pc{mw, mh, bx, static_cast<u32>(mip_bc_off[m] >> 2u)};
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, bc_pipe_layout_, 0, 1, &dsets[m], 0, nullptr);
        vkCmdPushConstants(cmd, bc_pipe_layout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), &pc);
        vkCmdDispatch(cmd, (bx + 7u) >> 3u, (by + 7u) >> 3u, 1u);

        bc_copies[m] = {};
        bc_copies[m].bufferOffset = mip_bc_off[m];
        bc_copies[m].imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, m, 0, 1};
        bc_copies[m].imageExtent = {mw, mh, 1};
        mw = std::max(1u, mw >> 1u);
        mh = std::max(1u, mh >> 1u);
    }

    // 4. Barrier COMPUTE -> TRANSFER, copy all compressed mips to final hardware BC VkImage, transition SHADER_READ_ONLY!
    {
        VkMemoryBarrier2 mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
        mb.srcStageMask = kCompute;
        mb.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
        mb.dstStageMask = kTransfer;
        mb.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
        VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        dep.memoryBarrierCount = 1;
        dep.pMemoryBarriers = &mb;
        cmd_dep_barrier(cmd, dep);
    }
    img_bar(t.image.image, 0, mip_levels, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE, kTransfer, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    vkCmdCopyBufferToImage(cmd, bc_scratch_buf_.buffer, t.image.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                           mip_levels, bc_copies.data());
    img_bar(t.image.image, 0, mip_levels, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            kTransfer, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
            VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

    // Queue GACL .ntex disk cache save from bc_scratch_buf_ (runs in SAME command buffer -> zero extra GPU submit!)
    if (ntex_cache_enabled_ && !ntex_path.empty()) {
        Buffer ntex_rb{};
        if (create_raw_buffer(total_bc_bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, ntex_rb, true)) {
            VkBufferCopy rcpy{0, 0, total_bc_bytes};
            vkCmdCopyBuffer(cmd, bc_scratch_buf_.buffer, ntex_rb.buffer, 1, &rcpy);
            PendingNtexSave ps{};
            ps.path = ntex_path;
            ps.readback = ntex_rb;
            ps.width = t.extent.width;
            ps.height = t.extent.height;
            ps.mip_levels = mip_levels;
            ps.bc_mode = bc_mode;
            ps.vk_format = static_cast<u32>(t.format);
            ps.total_blocks = total_blocks;
            ps.bpb = static_cast<u32>(bpb);
            ps.total_bc_bytes = total_bc_bytes;
            pending_ntex_saves_.push_back(std::move(ps));
            if (batched) {
                batch_trash_bytes_ += total_bc_bytes;
            }
        }
    }

    bool ok = true;
    if (batched) {
        if (!used_ring) {
            batch_trash_bytes_ += bytes;
            batch_trash_.push_back(fallback_staging);
        }
        batch_trash_bytes_ += (bytes * 4u) / 3u;
        batch_trash_images_.push_back(tmp_rgba);
        for (VkImageView v : mip_views) batch_trash_views_.push_back(v);
    } else {
        ok = submit_upload_cmd(cmd, "BC-Forge upload submit");
        vkFreeCommandBuffers(device_, upload_pool_, 1, &cmd);
        vkResetCommandPool(device_, upload_pool_, 0);
        for (VkImageView v : mip_views) vkDestroyImageView(device_, v, nullptr);
        destroy_image(tmp_rgba);
        if (!used_ring) destroy_raw_buffer(fallback_staging);
        vkResetDescriptorPool(device_, bc_desc_pool_, 0);
        bc_desc_used_ = 0;
        if (ok) {
            flush_pending_ntex_saves();
        } else {
            for (PendingNtexSave& p : pending_ntex_saves_) destroy_raw_buffer(p.readback);
            pending_ntex_saves_.clear();
        }
    }

    if (ok) {
        t.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        const usize raw_mip_bytes = (bytes * 4u) / 3u;
        ++bc_textures_forged_;
        bc_raw_bytes_total_ += raw_mip_bytes;
        bc_comp_bytes_total_ += total_bc_bytes;
        if (bc_textures_forged_ == 1u || (bc_textures_forged_ % 16u) == 0u || t.extent.width >= 4096u) {
            NOVA_INFO("BC-Forge",
                      "GPU compressed {}x{} ({}) -> {:.1f} MB (was {:.1f} MB, {:.1f}x) | Total {} tex: {:.0f} MB -> {:.0f} MB VRAM",
                      t.extent.width, t.extent.height,
                      bc_mode == 0u ? "BC1" : (bc_mode == 1u ? "BC3" : (bc_mode == 2u ? "BC5" : "BC7")),
                      static_cast<f64>(total_bc_bytes) / (1024.0 * 1024.0),
                      static_cast<f64>(raw_mip_bytes) / (1024.0 * 1024.0),
                      static_cast<f64>(raw_mip_bytes) / std::max<f64>(static_cast<f64>(total_bc_bytes), 1.0),
                      bc_textures_forged_,
                      static_cast<f64>(bc_raw_bytes_total_) / (1024.0 * 1024.0),
                      static_cast<f64>(bc_comp_bytes_total_) / (1024.0 * 1024.0));
        }
    }
    return ok;
}

// Copies RGBA8 pixels into mip 0 via Persistent GPU Ring Staging Buffer, blits the mip chain and
// leaves every level SHADER_READ_ONLY. Zero per-texture VkBuffer allocations!
bool VulkanDevice::upload_texture(Texture& t, const void* rgba, u32 mip_levels) {
    NOVA_VERIFY(!frame_active_, "textures with initial data must be created outside begin_frame/end_frame");
    const usize bpp = (t.format == VK_FORMAT_R32G32B32A32_SFLOAT) ? 16u
                    : (t.format == VK_FORMAT_R16G16B16A16_SFLOAT) ? 8u
                                                                  : 4u;
    const usize bytes = static_cast<usize>(t.extent.width) * t.extent.height * bpp;
    const bool batched = (upload_batch_cmd_ != VK_NULL_HANDLE);
    if (!ensure_ring_staging()) {
        return false;
    }

    VkBuffer src_buf = VK_NULL_HANDLE;
    usize src_off = 0;
    void* src_ptr = nullptr;
    Buffer fallback_staging{};
    bool used_ring = false;

    if (batched && bytes <= ring_staging_.size) {
        if (!ring_alloc(bytes, 256u, src_buf, src_off, src_ptr)) {
            return false;
        }
        used_ring = true;
    } else if (!batched && bytes <= ring_staging_.size) {
        src_buf = ring_staging_.buffer;
        src_off = 0;
        src_ptr = ring_staging_.mapped;
        upload_telemetry_.ring_peak_bytes = std::max(upload_telemetry_.ring_peak_bytes, bytes);
        upload_telemetry_.total_dma_bytes += bytes;
        used_ring = true;
    } else {
        if (batched && batch_trash_bytes_ + bytes > (64ull << 20) && !batch_trash_.empty()) {
            if (!flush_upload_batch(true)) return false;
        }
        if (!create_raw_buffer(bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, fallback_staging, true)) {
            return false;
        }
        src_buf = fallback_staging.buffer;
        src_off = 0;
        src_ptr = fallback_staging.mapped;
        upload_telemetry_.total_dma_bytes += bytes;
    }
    std::memcpy(src_ptr, rgba, bytes);

    VkCommandBuffer cmd = upload_batch_cmd_;
    if (!batched) {
        vkResetCommandPool(device_, upload_pool_, 0);
        VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ai.commandPool = upload_pool_;
        ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ai.commandBufferCount = 1;
        vkAllocateCommandBuffers(device_, &ai, &cmd);
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer(cmd, &bi);
    }

    auto barrier = [&](u32 level, u32 count, VkImageLayout from, VkImageLayout to, VkPipelineStageFlags2 src_stage,
                       VkAccessFlags2 src_access, VkPipelineStageFlags2 dst_stage, VkAccessFlags2 dst_access) {
        VkImageMemoryBarrier2 b = image_barrier(t.image.image, VK_IMAGE_ASPECT_COLOR_BIT, from, to, src_stage,
                                                src_access, dst_stage, dst_access);
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, level, count, 0, 1};
        cmd_barriers(cmd, {&b, 1});
    };
    constexpr auto kTransfer = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    barrier(0, mip_levels, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_NONE,
            VK_ACCESS_2_NONE, kTransfer, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    VkBufferImageCopy region{};
    region.bufferOffset = src_off;
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {t.extent.width, t.extent.height, 1};
    vkCmdCopyBufferToImage(cmd, src_buf, t.image.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

    i32 w = static_cast<i32>(t.extent.width);
    i32 h = static_cast<i32>(t.extent.height);
    for (u32 level = 1; level < mip_levels; ++level) {
        barrier(level - 1, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, kTransfer,
                VK_ACCESS_2_TRANSFER_WRITE_BIT, kTransfer, VK_ACCESS_2_TRANSFER_READ_BIT);
        const i32 nw = std::max(1, w / 2);
        const i32 nh = std::max(1, h / 2);
        VkImageBlit blit{};
        blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level - 1, 0, 1};
        blit.srcOffsets[1] = {w, h, 1};
        blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, 0, 1};
        blit.dstOffsets[1] = {nw, nh, 1};
        vkCmdBlitImage(cmd, t.image.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, t.image.image,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
        barrier(level - 1, 1, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                kTransfer, VK_ACCESS_2_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        w = nw;
        h = nh;
    }
    barrier(mip_levels - 1, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            kTransfer, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
            VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

    bool ok = true;
    if (batched) {
        if (!used_ring) {
            batch_trash_bytes_ += bytes;
            batch_trash_.push_back(fallback_staging);
        }
    } else {
        ok = submit_upload_cmd(cmd, "texture upload submit");
        if (!ok) {
            NOVA_ERROR("RHI", "upload_texture failed: {}x{} fmt={} mips={} bytes={} ring={}",
                       t.extent.width, t.extent.height, static_cast<int>(t.format), mip_levels,
                       bytes, used_ring ? "yes" : "no");
        }
        vkFreeCommandBuffers(device_, upload_pool_, 1, &cmd);
        vkResetCommandPool(device_, upload_pool_, 0);
        if (!used_ring) {
            destroy_raw_buffer(fallback_staging);
        }
    }
    t.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    return ok;
}

VkDescriptorPool VulkanDevice::create_frame_descriptor_pool() {
    std::vector<VkDescriptorPoolSize> sizes{
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 4096},
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 32768},
        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 16384},
        {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 4096},
    };
    if (info_.ray_tracing) {
        sizes.push_back({VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 1024});
    }
    VkDescriptorPoolCreateInfo dpci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dpci.maxSets = 4096;
    dpci.poolSizeCount = static_cast<u32>(sizes.size());
    dpci.pPoolSizes = sizes.data();
    VkDescriptorPool pool = VK_NULL_HANDLE;
    if (!vk_ok(vkCreateDescriptorPool(device_, &dpci, nullptr, &pool), "vkCreateDescriptorPool")) {
        return VK_NULL_HANDLE;
    }
    return pool;
}

VkDescriptorSet VulkanDevice::allocate_frame_descriptor_set(VkDescriptorSetLayout layout) {
    Frame& f = frames_[frame_index_];
    VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    ai.descriptorSetCount = 1;
    ai.pSetLayouts = &layout;
    VkDescriptorSet set = VK_NULL_HANDLE;

    while (f.active_pool_idx < f.descriptor_pools.size()) {
        ai.descriptorPool = f.descriptor_pools[f.active_pool_idx];
        const VkResult r = vkAllocateDescriptorSets(device_, &ai, &set);
        if (r == VK_SUCCESS) {
            return set;
        }
        if (r == VK_ERROR_OUT_OF_POOL_MEMORY || r == VK_ERROR_FRAGMENTED_POOL) {
            ++f.active_pool_idx;
            continue;
        }
        NOVA_VERIFY(false, "vkAllocateDescriptorSets failed unexpectedly");
    }

    VkDescriptorPool fresh = create_frame_descriptor_pool();
    NOVA_VERIFY(fresh != VK_NULL_HANDLE, "failed to grow per-frame descriptor pool chain");
    f.descriptor_pools.push_back(fresh);
    f.active_pool_idx = f.descriptor_pools.size() - 1;
    ai.descriptorPool = fresh;
    NOVA_VERIFY(vkAllocateDescriptorSets(device_, &ai, &set) == VK_SUCCESS,
                "descriptor allocation failed on freshly created pool");
    return set;
}

void VulkanDevice::flush_frame_retired(Frame& f) {
    for (Image& img : f.retired_images) destroy_image(img);
    f.retired_images.clear();
    for (Buffer& buf : f.retired_buffers) destroy_raw_buffer(buf);
    f.retired_buffers.clear();
    for (RetiredPipeline& p : f.retired_pipelines) {
        if (p.pipeline) vkDestroyPipeline(device_, p.pipeline, nullptr);
        if (p.layout) vkDestroyPipelineLayout(device_, p.layout, nullptr);
        if (p.set_layout) vkDestroyDescriptorSetLayout(device_, p.set_layout, nullptr);
    }
    f.retired_pipelines.clear();
    for (Accel& a : f.retired_accels) destroy_accel(a);
    f.retired_accels.clear();
    for (VkFramebuffer fb : f.retired_framebuffers) {
        if (fb) vkDestroyFramebuffer(device_, fb, nullptr);
    }
    f.retired_framebuffers.clear();
}

VkRenderPass VulkanDevice::get_or_create_render_pass(VkFormat color_fmt, VkFormat depth_fmt,
                                                     VkAttachmentLoadOp color_load, VkAttachmentStoreOp color_store,
                                                     VkAttachmentLoadOp depth_load, VkAttachmentStoreOp depth_store) {
    const u64 key = (static_cast<u64>(color_fmt) & 0xFFFFull) |
                    ((static_cast<u64>(depth_fmt) & 0xFFFFull) << 16u) |
                    ((static_cast<u64>(color_load) & 0xFull) << 32u) |
                    ((static_cast<u64>(color_store) & 0xFull) << 36u) |
                    ((static_cast<u64>(depth_load) & 0xFull) << 40u) |
                    ((static_cast<u64>(depth_store) & 0xFull) << 44u);
    std::lock_guard<std::mutex> lock(rp_cache_mutex_);
    if (auto it = render_pass_cache_.find(key); it != render_pass_cache_.end()) {
        return it->second;
    }
    std::array<VkAttachmentDescription, 2> atts{};
    u32 att_count = 0;
    VkAttachmentReference color_ref{};
    VkAttachmentReference depth_ref{};
    const bool has_c = (color_fmt != VK_FORMAT_UNDEFINED);
    const bool has_d = (depth_fmt != VK_FORMAT_UNDEFINED);
    if (has_c) {
        auto& c = atts[att_count];
        c.format = color_fmt;
        c.samples = VK_SAMPLE_COUNT_1_BIT;
        c.loadOp = color_load;
        c.storeOp = color_store;
        c.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        c.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        c.initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        c.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        color_ref = {att_count, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        ++att_count;
    }
    if (has_d) {
        auto& d = atts[att_count];
        d.format = depth_fmt;
        d.samples = VK_SAMPLE_COUNT_1_BIT;
        d.loadOp = depth_load;
        d.storeOp = depth_store;
        d.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        d.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        d.initialLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        d.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        depth_ref = {att_count, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
        ++att_count;
    }
    VkSubpassDescription sub{};
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sub.colorAttachmentCount = has_c ? 1u : 0u;
    sub.pColorAttachments = has_c ? &color_ref : nullptr;
    sub.pDepthStencilAttachment = has_d ? &depth_ref : nullptr;

    VkRenderPassCreateInfo rpci{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    rpci.attachmentCount = att_count;
    rpci.pAttachments = atts.data();
    rpci.subpassCount = 1;
    rpci.pSubpasses = &sub;
    VkRenderPass rp = VK_NULL_HANDLE;
    NOVA_VERIFY(vk_ok(vkCreateRenderPass(device_, &rpci, nullptr, &rp), "vkCreateRenderPass"),
                "legacy render pass creation failed");
    render_pass_cache_.emplace(key, rp);
    return rp;
}

VkFramebuffer VulkanDevice::create_frame_framebuffer(VkRenderPass rp, VkImageView color_v, VkImageView depth_v,
                                                     VkExtent2D ext) {
    std::array<VkImageView, 2> views{};
    u32 count = 0;
    if (color_v) views[count++] = color_v;
    if (depth_v) views[count++] = depth_v;
    VkFramebufferCreateInfo fbci{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    fbci.renderPass = rp;
    fbci.attachmentCount = count;
    fbci.pAttachments = views.data();
    fbci.width = std::max(1u, ext.width);
    fbci.height = std::max(1u, ext.height);
    fbci.layers = 1;
    VkFramebuffer fb = VK_NULL_HANDLE;
    NOVA_VERIFY(vk_ok(vkCreateFramebuffer(device_, &fbci, nullptr, &fb), "vkCreateFramebuffer"),
                "legacy framebuffer creation failed");
    frames_[frame_index_].retired_framebuffers.push_back(fb);
    return fb;
}

void VulkanDevice::flush_all_retired() {
    for (Frame& f : frames_) {
        flush_frame_retired(f);
    }
}

void VulkanDevice::destroy(TextureHandle handle) {
    if (handle.valid() && handle.id < bindless_registered_.size()) {
        bindless_registered_[handle.id] = 0u;
    }
    if (auto t = textures_.take(handle.id)) {
        // When called between end_frame() and begin_frame(), retire into the most-recently-submitted
        // in-flight frame slot so begin_frame() does not destroy a resource still read by the GPU!
        const u32 slot = frame_active_
            ? frame_index_
            : static_cast<u32>((frame_index_ + frames_.size() - 1u) % frames_.size());
        frames_[slot].retired_images.push_back(std::move(t->image));
        // A streamed image swap still waiting for in-flight frames: its old image goes the same way, and the
        // swap must never write into this slot again (the id may be reused by a new texture).
        for (usize i = 0; i < bindless_swaps_.size();) {
            if (bindless_swaps_[i].id == handle.id && bindless_swaps_[i].serial == t->stream_serial) {
                // Its last reader may be the streamer's copy in an upload batch that is still open or in
                // flight, which the frame fences do not cover: free it with that batch then.
                Image old = std::move(bindless_swaps_[i].old_image);
                if (upload_batch_cmd_ != VK_NULL_HANDLE) {
                    batch_trash_images_.push_back(old);
                } else if (upload_inflight_) {
                    inflight_trash_images_.push_back(old);
                } else {
                    frames_[slot].retired_images.push_back(old);
                }
                bindless_swaps_.erase(bindless_swaps_.begin() + static_cast<std::ptrdiff_t>(i));
            } else {
                ++i;
            }
        }
    }
}

void VulkanDevice::destroy(BufferHandle handle) {
    if (auto b = buffers_.take(handle.id)) {
        const u32 slot = frame_active_
            ? frame_index_
            : static_cast<u32>((frame_index_ + frames_.size() - 1u) % frames_.size());
        frames_[slot].retired_buffers.push_back(std::move(*b));
    }
}

void VulkanDevice::destroy(ShaderHandle handle) {
    if (auto s = shaders_.take(handle.id)) {
        vkDestroyShaderModule(device_, s->module, nullptr); // not referenced after pipeline creation
    }
}

void VulkanDevice::destroy(PipelineHandle handle) {
    if (auto p = pipelines_.take(handle.id)) {
        const u32 slot = frame_active_
            ? frame_index_
            : static_cast<u32>((frame_index_ + frames_.size() - 1u) % frames_.size());
        frames_[slot].retired_pipelines.push_back({p->pipeline, p->layout, p->set_layout});
    }
}


} // namespace nova::rhi::vk_detail
