#pragma once

// .nmesh disk cache for mesh streaming (render item 6).
//
// A streamed mesh keeps only its coarsest LOD in VRAM when far away; the full chain (LOD0 + every LOD) lives in a
// content-addressed file so it can be read back on a worker thread when the camera comes close.
//
//   header | lod table (vertex count, index count, geometric error per level) | zstd( vertices + indices per level )
//
// Level 0 is the full mesh (geometric error 0). Files are written once (atomic rename) and never modified.

#include "nova/core/types.hpp"
#include "nova/renderer/lod.hpp"
#include "nova/renderer/mesh.hpp"

#include <filesystem>
#include <span>
#include <vector>

namespace nova::renderer::meshcache {

// 64-bit hash of a mesh's vertices + indices + its LOD chain (the cache key).
[[nodiscard]] u64 content_hash(const MeshData& lod0, std::span<const MeshLod> lods) noexcept;

// %LOCALAPPDATA%/NOVA-LuminaRT/mesh_cache_v1 (temp dir elsewhere); created on first call.
[[nodiscard]] const std::filesystem::path& cache_dir();
[[nodiscard]] std::filesystem::path path_for(u64 hash);

// Writes lod0 + lods. Returns false on any I/O error (no partial file is left behind). zstd_level 1..19.
bool write(const std::filesystem::path& path, const MeshData& lod0, std::span<const MeshLod> lods, int zstd_level = 1);
// Reads a file written by write(). Validates sizes and the checksum; returns false on any mismatch.
bool read(const std::filesystem::path& path, MeshData& lod0, std::vector<MeshLod>& lods);

} // namespace nova::renderer::meshcache
