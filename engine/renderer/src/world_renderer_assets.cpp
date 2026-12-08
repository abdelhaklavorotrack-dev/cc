#include "world_renderer_internal.hpp"

#include "nova/renderer/texture_streaming.hpp"

namespace nova::renderer {

MeshId WorldRenderer::upload(const MeshData& mesh) {
    return upload_mesh(mesh, true, nullptr);
}

MeshId WorldRenderer::upload_preview_static(const MeshData& mesh) {
    return upload_mesh(mesh, false, nullptr);
}

MeshId WorldRenderer::upload_with_lods(const MeshData& mesh, const std::vector<MeshLod>& lods) {
    return upload_mesh(mesh, true, &lods);
}

VGeoId WorldRenderer::upload_vgeo(const VGeoAsset& asset, std::span<const MaterialId> materials) {
    if (asset.vertices.empty() || asset.indices.empty() || asset.clusters.empty() || asset.slices.empty()) {
        return {};
    }
    GpuVGeo vg;
    vg.vertex_count = static_cast<u32>(asset.vertices.size());
    vg.bounds_min = asset.bounds_min;
    vg.bounds_max = asset.bounds_max;
    // Leaf triangles (the full-detail level) give the UV density the textures are authored for.
    vg.uv_density = texstream::mesh_uv_density(asset.vertices, asset.rt_indices.empty()
                                                                   ? std::span<const u32>(asset.indices)
                                                                   : std::span<const u32>(asset.rt_indices));

    device_.begin_upload_batch();
    vg.vertices = device_.create_buffer({asset.vertices.size() * sizeof(Vertex), rhi::BufferUsage::Vertex,
                                         asset.vertices.data(), /*device_local=*/true});
    vg.indices = device_.create_buffer({asset.indices.size() * sizeof(u32), rhi::BufferUsage::Index,
                                        asset.indices.data(), /*device_local=*/true});
    if (vgeo_mesh_ready_ && !asset.compact_vertices.empty() && !asset.compact_triangles.empty()) {
        vg.gpu_clusters = device_.create_buffer({asset.clusters.size() * sizeof(VGeoCluster), rhi::BufferUsage::Storage,
                                                 asset.clusters.data(), /*device_local=*/true});
        vg.gpu_compact_verts = device_.create_buffer(
            {asset.compact_vertices.size() * sizeof(VGeoCompactVertex), rhi::BufferUsage::Storage,
             asset.compact_vertices.data(), /*device_local=*/true});
        // Pad u8 compact_triangles to 4-byte multiple for aligned 32-bit StructuredBuffer<uint> reads in Mesh Shader.
        std::vector<u8> tri_padded = asset.compact_triangles;
        const usize pad_sz = (tri_padded.size() + 3u) & ~usize{3u};
        tri_padded.resize(pad_sz, 0u);
        vg.gpu_compact_tris = device_.create_buffer(
            {tri_padded.size(), rhi::BufferUsage::Storage, tri_padded.data(), /*device_local=*/true});
    }
    if (!vg.vertices.valid() || !vg.indices.valid()) {
        device_.end_upload_batch();
        device_.destroy(vg.vertices);
        device_.destroy(vg.indices);
        device_.destroy(vg.gpu_clusters);
        device_.destroy(vg.gpu_compact_verts);
        device_.destroy(vg.gpu_compact_tris);
        return {};
    }

    MaterialId default_mat;
    vg.slices.reserve(asset.slices.size());
    for (const VGeoMaterialSlice& src : asset.slices) {
        GpuVGeo::Slice s;
        if (src.source_material >= 0 && static_cast<usize>(src.source_material) < materials.size() &&
            materials[static_cast<usize>(src.source_material)].valid()) {
            s.material = materials[static_cast<usize>(src.source_material)];
        } else {
            if (!default_mat.valid()) {
                PbrMaterial m;
                m.metallic = 0.0f;
                default_mat = add_material(m);
            }
            s.material = default_mat;
        }
        s.two_sided = src.two_sided != 0;
        s.cluster_offset = src.cluster_offset;
        s.cluster_count = src.cluster_count;
        if (src.rt_index_count >= 3 &&
            static_cast<usize>(src.rt_index_offset) + src.rt_index_count <= asset.rt_indices.size()) {
            const u32 leaf_tris = src.rt_index_count / 3;
            const f32 diag = std::max(math::length(asset.bounds_max - asset.bounds_min), 1e-3f);
            std::vector<u32> blas_cut_indices;
            const u32* rt_idx_ptr = asset.rt_indices.data() + src.rt_index_offset;
            u32 rt_idx_cnt = src.rt_index_count;

            // For giant multi-million-triangle slices (> 350k tris), build a clean crack-free DAG cut
            // for the static RT BLAS capped at ultra-tight error (<= 2.5 cm) so RT shadows & mirror reflections
            // NEVER drift away from rasterized skyscraper facades!
            constexpr u32 kMaxBlasSliceTris = 350000;
            if (leaf_tris > 350000 && src.cluster_count > 0 &&
                static_cast<usize>(src.cluster_offset) + src.cluster_count <= asset.clusters.size()) {
                const f32 max_err = std::min(diag * 0.00025f, 0.025f);
                const u32 c_end = src.cluster_offset + src.cluster_count;
                auto count_cut_tris = [&](f32 thresh) -> u32 {
                    u32 t = 0;
                    for (u32 ci = src.cluster_offset; ci < c_end; ++ci) {
                        const VGeoCluster& c = asset.clusters[ci];
                        if (c.self_error <= thresh && c.parent_error > thresh) {
                            t += c.index_count / 3;
                        }
                    }
                    return t;
                };
                f32 lo = 0.0f, hi = max_err;
                for (int it = 0; it < 16; ++it) {
                    const f32 mid = 0.5f * (lo + hi);
                    if (count_cut_tris(mid) > kMaxBlasSliceTris) {
                        lo = mid;
                    } else {
                        hi = mid;
                    }
                }
                const f32 chosen_err = hi;
                const u32 cut_tris = count_cut_tris(chosen_err);
                if (cut_tris >= 100 && cut_tris <= kMaxBlasSliceTris && cut_tris < leaf_tris * 85 / 100) {
                    blas_cut_indices.reserve(static_cast<usize>(cut_tris) * 3u);
                    for (u32 ci = src.cluster_offset; ci < c_end; ++ci) {
                        const VGeoCluster& c = asset.clusters[ci];
                        if (c.self_error <= chosen_err && c.parent_error > chosen_err) {
                            const usize end_i = static_cast<usize>(c.index_offset) + c.index_count;
                            if (end_i <= asset.indices.size()) {
                                blas_cut_indices.insert(blas_cut_indices.end(),
                                                        asset.indices.begin() + static_cast<std::ptrdiff_t>(c.index_offset),
                                                        asset.indices.begin() + static_cast<std::ptrdiff_t>(end_i));
                            }
                        }
                    }
                    if (blas_cut_indices.size() >= 3) {
                        rt_idx_ptr = blas_cut_indices.data();
                        rt_idx_cnt = static_cast<u32>(blas_cut_indices.size());
                        NOVA_INFO("Renderer", "VGEO RT BLAS proxy cut: {}k -> {}k tris (err <= {:.4f})",
                                  (leaf_tris + 500) / 1000, (rt_idx_cnt / 3 + 500) / 1000, chosen_err);
                    }
                }
            }

            s.rt_index_count = rt_idx_cnt;
            s.rt_indices = device_.create_buffer({static_cast<usize>(rt_idx_cnt) * sizeof(u32),
                                                  rhi::BufferUsage::Index, rt_idx_ptr,
                                                  /*device_local=*/true});
        }
        vg.slices.push_back(s);
    }
    device_.end_upload_batch();

    // Build + Hardware-Compact ALL VGEO RT BLASes in ONE batched zero-stall GPU submission
    // (ZERO vkDeviceWaitIdle stalls across 50-150+ material slices!).
    if (rt_ || rt_async_active_.load(std::memory_order_relaxed)) {
        std::vector<usize> slice_indices;
        std::vector<rhi::BlasDesc> blas_descs;
        slice_indices.reserve(vg.slices.size());
        blas_descs.reserve(vg.slices.size());
        for (usize si = 0; si < vg.slices.size(); ++si) {
            const auto& s = vg.slices[si];
            const bool opaque = s.material.id == 0 || s.material.id > materials_.size() ||
                                materials_[s.material.id - 1].alpha_cutoff <= 0.0f;
            if (opaque && s.rt_indices.valid() && s.rt_index_count >= 3) {
                slice_indices.push_back(si);
                blas_descs.push_back({vg.vertices, vg.vertex_count, sizeof(Vertex), s.rt_indices, s.rt_index_count});
            }
        }
        if (!blas_descs.empty()) {
            const auto handles = device_.create_blases_batch(blas_descs);
            for (usize i = 0; i < slice_indices.size() && i < handles.size(); ++i) {
                vg.slices[slice_indices[i]].blas = handles[i];
            }
        }
    }

    vg.clusters = asset.clusters;
    // Build compact city-scale Complex Collision Proxy from VGEO DAG (auto-capped <= 16k tris for instant Jolt BVH!)
    // AND build per-slice collision proxies so individual slices (e.g., an invisible M_Collision layer, or per-part
    // solid vs pass-through layers) can independently drive Jolt Physics!
    {
        auto compact_proxy_indices = [&](const std::vector<u32>& src_idx, u32 src_tris, CollisionMeshProxy& dst) {
            dst = {};
            dst.source_triangles = src_tris;
            if (src_idx.empty() || asset.vertices.empty()) return;
            std::vector<u32> remap(asset.vertices.size(), ~0u);
            dst.indices.reserve(src_idx.size());
            for (const u32 vi : src_idx) {
                if (vi >= asset.vertices.size()) continue;
                if (remap[vi] == ~0u) {
                    remap[vi] = static_cast<u32>(dst.positions.size());
                    dst.positions.push_back(asset.vertices[vi].position);
                }
                dst.indices.push_back(remap[vi]);
            }
        };

        const f32 diag = std::max(math::length(asset.bounds_max - asset.bounds_min), 1e-3f);
        auto extract_cluster_cut = [&](usize c_begin, usize c_end, u32 tri_cap, std::vector<u32>& out_idx) {
            out_idx.clear();
            if (c_begin >= c_end || c_end > asset.clusters.size() || asset.indices.empty()) return;
            auto count_cut = [&](f32 thresh) -> u32 {
                u32 t = 0u;
                for (usize ci = c_begin; ci < c_end; ++ci) {
                    const auto& c = asset.clusters[ci];
                    if (c.self_error <= thresh && c.parent_error > thresh) t += c.index_count / 3u;
                }
                return t;
            };
            f32 lo = 0.0f, hi = diag;
            for (int it = 0; it < 18; ++it) {
                const f32 mid = 0.5f * (lo + hi);
                if (count_cut(mid) > tri_cap) lo = mid;
                else hi = mid;
            }
            for (usize ci = c_begin; ci < c_end; ++ci) {
                const auto& c = asset.clusters[ci];
                if (!(c.self_error <= hi && c.parent_error > hi)) continue;
                if (static_cast<usize>(c.index_offset) + c.index_count <= asset.indices.size()) {
                    out_idx.insert(out_idx.end(),
                                   asset.indices.begin() + static_cast<ptrdiff_t>(c.index_offset),
                                   asset.indices.begin() + static_cast<ptrdiff_t>(c.index_offset + c.index_count));
                }
            }
        };

        std::vector<u32> raw_idx;
        const u32 total_leaf_tris = static_cast<u32>(asset.rt_indices.size() / 3u);
        if (total_leaf_tris <= 16000u) {
            raw_idx = asset.rt_indices;
        } else {
            extract_cluster_cut(0u, asset.clusters.size(), 16000u, raw_idx);
        }
        compact_proxy_indices(raw_idx, total_leaf_tris, vg.collision_proxy);

        // Per-slice compact collision proxies (up to 24k tris per slice so dedicated M_Collision layers stay crisp!)
        std::vector<u32> slice_idx;
        for (usize si = 0; si < asset.slices.size() && si < vg.slices.size(); ++si) {
            const auto& sl = asset.slices[si];
            const u32 sl_tris = sl.rt_index_count / 3u;
            slice_idx.clear();
            if (sl_tris == 0u) continue;
            if (sl_tris <= 24000u &&
                static_cast<usize>(sl.rt_index_offset) + sl.rt_index_count <= asset.rt_indices.size()) {
                slice_idx.assign(asset.rt_indices.begin() + static_cast<ptrdiff_t>(sl.rt_index_offset),
                                 asset.rt_indices.begin() + static_cast<ptrdiff_t>(sl.rt_index_offset + sl.rt_index_count));
            } else {
                const usize cb = sl.cluster_offset;
                const usize ce = std::min<usize>(asset.clusters.size(), cb + sl.cluster_count);
                extract_cluster_cut(cb, ce, 24000u, slice_idx);
            }
            compact_proxy_indices(slice_idx, sl_tris, vg.slices[si].collision_proxy);
        }
    }
    vgeos_.push_back(std::move(vg));
    const u32 new_id = static_cast<u32>(vgeos_.size());
    if (!asset.pages.empty()) {
        vgeo_stream_pool_.register_asset(new_id, asset.pages);
        for (u32 pi = 0; pi < static_cast<u32>(asset.pages.size()); ++pi) {
            vgeo_stream_pool_.request_page(new_id, pi, frame_counter_);
        }
    }
    return {new_id};
}

const WorldRenderer::CollisionMeshProxy* WorldRenderer::mesh_collision_proxy(MeshId id) const noexcept {
    if (id.id == 0u || id.id > meshes_.size()) return nullptr;
    const auto& cp = meshes_[id.id - 1].collision_proxy;
    return (!cp.positions.empty() && cp.indices.size() >= 3u) ? &cp : nullptr;
}

const WorldRenderer::CollisionMeshProxy* WorldRenderer::vgeo_collision_proxy(VGeoId id) const noexcept {
    if (!id.valid() || id.id > vgeos_.size()) return nullptr;
    const auto& cp = vgeos_[id.id - 1].collision_proxy;
    return (!cp.positions.empty() && cp.indices.size() >= 3u) ? &cp : nullptr;
}

bool WorldRenderer::build_vgeo_collision_proxy_for_mask(VGeoId id, u64 collision_slice_mask,
                                                        CollisionMeshProxy& out) const {
    out = {};
    if (!id.valid() || id.id > vgeos_.size() || collision_slice_mask == 0ull) return false;
    const auto& vg = vgeos_[id.id - 1];
    usize total_verts = 0u;
    usize total_idx = 0u;
    for (usize si = 0; si < vg.slices.size(); ++si) {
        if (si < 64u && ((collision_slice_mask >> si) & 1ull) == 0ull) continue;
        const auto& sp = vg.slices[si].collision_proxy;
        if (sp.positions.size() < 3u || sp.indices.size() < 3u) continue;
        total_verts += sp.positions.size();
        total_idx += sp.indices.size();
        out.source_triangles += sp.source_triangles;
    }
    if (total_verts < 3u || total_idx < 3u) return false;
    out.positions.reserve(total_verts);
    out.indices.reserve(total_idx);
    for (usize si = 0; si < vg.slices.size(); ++si) {
        if (si < 64u && ((collision_slice_mask >> si) & 1ull) == 0ull) continue;
        const auto& sp = vg.slices[si].collision_proxy;
        if (sp.positions.size() < 3u || sp.indices.size() < 3u) continue;
        const u32 base = static_cast<u32>(out.positions.size());
        out.positions.insert(out.positions.end(), sp.positions.begin(), sp.positions.end());
        for (const u32 idx : sp.indices) {
            out.indices.push_back(base + idx);
        }
    }
    return out.positions.size() >= 3u && out.indices.size() >= 3u;
}

u32 WorldRenderer::vgeo_slice_collision_tris(VGeoId id, u32 slice_idx) const noexcept {
    if (!id.valid() || id.id > vgeos_.size()) return 0u;
    const auto& sls = vgeos_[id.id - 1].slices;
    return slice_idx < sls.size() ? static_cast<u32>(sls[slice_idx].collision_proxy.indices.size() / 3u) : 0u;
}

u32 WorldRenderer::vgeo_slice_source_tris(VGeoId id, u32 slice_idx) const noexcept {
    if (!id.valid() || id.id > vgeos_.size()) return 0u;
    const auto& sls = vgeos_[id.id - 1].slices;
    return slice_idx < sls.size() ? sls[slice_idx].collision_proxy.source_triangles : 0u;
}

MeshId WorldRenderer::upload_mesh(const MeshData& mesh, bool build_blas, const void* precomputed_lods) {
    if (mesh.vertices.empty() || mesh.indices.empty()) {
        return {};
    }
    GpuMesh gpu;
    const BoundingSphere bs = compute_bounding_sphere(mesh);
    gpu.bounds_center = bs.center;
    gpu.bounds_radius = bs.radius;
    gpu.uv_density = texstream::mesh_uv_density(mesh.vertices, mesh.indices);
    gpu.vertices = device_.create_buffer(
        {mesh.vertices.size() * sizeof(Vertex), rhi::BufferUsage::Vertex, mesh.vertices.data(), /*device_local=*/true});
    gpu.indices = device_.create_buffer(
        {mesh.indices.size() * sizeof(u32), rhi::BufferUsage::Index, mesh.indices.data(), /*device_local=*/true});
    gpu.vertex_count = static_cast<u32>(mesh.vertices.size());
    gpu.index_count = static_cast<u32>(mesh.indices.size());
    for (const Vertex& v : mesh.vertices) {
        const int mat = static_cast<int>(v.color.w + 0.5f);
        if (mat == 13 || mat == 14 || mat == 16) { // MAT_GLASS / MAT_LIQUID / MAT_ICE
            gpu.has_dielectric = true;
        }
        if (mat == 5) { // MAT_WATER
            if (!gpu.has_water) {
                gpu.has_water = true;
                gpu.water_min = v.position;
                gpu.water_max = v.position;
            } else {
                gpu.water_min.x = std::min(gpu.water_min.x, v.position.x);
                gpu.water_min.y = std::min(gpu.water_min.y, v.position.y);
                gpu.water_min.z = std::min(gpu.water_min.z, v.position.z);
                gpu.water_max.x = std::max(gpu.water_max.x, v.position.x);
                gpu.water_max.y = std::max(gpu.water_max.y, v.position.y);
                gpu.water_max.z = std::max(gpu.water_max.z, v.position.z);
            }
        }
    }
    if (!gpu.vertices.valid() || !gpu.indices.valid()) {
        device_.destroy(gpu.vertices);
        device_.destroy(gpu.indices);
        return {};
    }
    if (build_blas && (rt_ || rt_async_active_.load(std::memory_order_relaxed))) {
        gpu.blas = device_.create_blas({gpu.vertices, static_cast<u32>(mesh.vertices.size()), sizeof(Vertex),
                                        gpu.indices, gpu.index_count});
    }
    std::vector<MeshLod> local_lods;
    const std::vector<MeshLod>* stream_lods = nullptr; // LOD chain handed to the mesh streamer below
    if (build_blas) {
        const std::vector<MeshLod>* lod_src = static_cast<const std::vector<MeshLod>*>(precomputed_lods);
        if (!lod_src && mesh.indices.size() / 3 >= 600) {
            local_lods = generate_mesh_lods(mesh, 600);
            lod_src = &local_lods;
        }
        stream_lods = lod_src;
        if (lod_src) {
            gpu.lods.reserve(lod_src->size());
            for (const MeshLod& ml : *lod_src) {
                if (ml.mesh.vertices.empty() || ml.mesh.indices.empty()) continue;
                GpuMesh::LodLevel lvl;
                lvl.vertices = device_.create_buffer({ml.mesh.vertices.size() * sizeof(Vertex), rhi::BufferUsage::Vertex,
                                                      ml.mesh.vertices.data(), /*device_local=*/true});
                lvl.indices = device_.create_buffer({ml.mesh.indices.size() * sizeof(u32), rhi::BufferUsage::Index,
                                                     ml.mesh.indices.data(), /*device_local=*/true});
                lvl.index_count = static_cast<u32>(ml.mesh.indices.size());
                lvl.geometric_error = ml.geometric_error;
                if (lvl.vertices.valid() && lvl.indices.valid()) {
                    gpu.lods.push_back(lvl);
                } else {
                    device_.destroy(lvl.vertices);
                    device_.destroy(lvl.indices);
                }
            }
        }
        // Build compact CPU CollisionMeshProxy (uses exact mesh if <= 8k tris, else finest meshoptimizer LOD <= 12k tris!)
        const MeshData* col_src = &mesh;
        const u32 src_tris = static_cast<u32>(mesh.indices.size() / 3u);
        if (src_tris > 8000u && lod_src && !lod_src->empty()) {
            col_src = &lod_src->back().mesh;
            for (const MeshLod& ml : *lod_src) {
                const u32 t = static_cast<u32>(ml.mesh.indices.size() / 3u);
                if (t >= 32u && t <= 12000u) { col_src = &ml.mesh; break; }
            }
        }
        gpu.collision_proxy.source_triangles = src_tris;
        gpu.collision_proxy.positions.reserve(col_src->vertices.size());
        for (const Vertex& v : col_src->vertices) gpu.collision_proxy.positions.push_back(v.position);
        gpu.collision_proxy.indices = col_src->indices;
    } else {
        gpu.collision_proxy.source_triangles = static_cast<u32>(mesh.indices.size() / 3u);
        gpu.collision_proxy.positions.reserve(mesh.vertices.size());
        for (const Vertex& v : mesh.vertices) gpu.collision_proxy.positions.push_back(v.position);
        gpu.collision_proxy.indices = mesh.indices;
    }
    meshes_.push_back(std::move(gpu));
    mesh_sources_.resize(meshes_.size());
    if (retain_mesh_sources_) mesh_sources_.back() = std::make_shared<const MeshData>(mesh);
    if (stream_lods && !stream_lods->empty()) {
        register_streamable_mesh(static_cast<u32>(meshes_.size() - 1u), mesh, *stream_lods);
    }
    return {static_cast<u32>(meshes_.size())};
}

const MeshData* WorldRenderer::mesh_source(MeshId id) const noexcept {
    if (id.id == 0u || id.id > mesh_sources_.size()) return nullptr;
    return mesh_sources_[id.id - 1].get();
}

std::vector<MaterialId> WorldRenderer::vgeo_slice_materials(VGeoId id) const {
    std::vector<MaterialId> out;
    if (!id.valid() || id.id > vgeos_.size()) return out;
    for (const auto& sl : vgeos_[id.id - 1].slices) out.push_back(sl.material);
    return out;
}

namespace {
// One 2x2 box-filter halving step (odd sizes clamp the last row / column). sRGB colour is averaged in linear
// light, normal maps are averaged as vectors and renormalised, everything else (and alpha) as plain numbers.
ImageData halve_image(const ImageData& src, bool srgb, bool is_normal) {
    static const std::array<f32, 256> kToLinear = [] {
        std::array<f32, 256> t{};
        for (int i = 0; i < 256; ++i) {
            const f32 c = static_cast<f32>(i) / 255.0f;
            t[static_cast<usize>(i)] = c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
        }
        return t;
    }();
    auto to_srgb8 = [](f32 l) -> u8 {
        l = std::clamp(l, 0.0f, 1.0f);
        const f32 c = l <= 0.0031308f ? l * 12.92f : 1.055f * std::pow(l, 1.0f / 2.4f) - 0.055f;
        return static_cast<u8>(std::lround(std::clamp(c, 0.0f, 1.0f) * 255.0f));
    };
    ImageData dst;
    dst.width = std::max(1u, src.width / 2u);
    dst.height = std::max(1u, src.height / 2u);
    dst.rgba.resize(static_cast<usize>(dst.width) * dst.height * 4u);
    for (u32 y = 0; y < dst.height; ++y) {
        for (u32 x = 0; x < dst.width; ++x) {
            const u32 x0 = std::min(x * 2u, src.width - 1u), x1 = std::min(x * 2u + 1u, src.width - 1u);
            const u32 y0 = std::min(y * 2u, src.height - 1u), y1 = std::min(y * 2u + 1u, src.height - 1u);
            const u8* p[4] = {&src.rgba[(static_cast<usize>(y0) * src.width + x0) * 4u],
                              &src.rgba[(static_cast<usize>(y0) * src.width + x1) * 4u],
                              &src.rgba[(static_cast<usize>(y1) * src.width + x0) * 4u],
                              &src.rgba[(static_cast<usize>(y1) * src.width + x1) * 4u]};
            u8* o = &dst.rgba[(static_cast<usize>(y) * dst.width + x) * 4u];
            if (is_normal) {
                f32 v[3] = {0.0f, 0.0f, 0.0f};
                for (const u8* q : p)
                    for (int c = 0; c < 3; ++c) v[c] += static_cast<f32>(q[c]) / 127.5f - 1.0f;
                const f32 len = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
                for (int c = 0; c < 3; ++c) {
                    const f32 n = len > 1e-6f ? v[c] / len : (c == 2 ? 1.0f : 0.0f);
                    o[c] = static_cast<u8>(std::lround(std::clamp((n + 1.0f) * 127.5f, 0.0f, 255.0f)));
                }
            } else {
                for (int c = 0; c < 3; ++c) {
                    if (srgb) {
                        const f32 l = 0.25f * (kToLinear[p[0][c]] + kToLinear[p[1][c]] + kToLinear[p[2][c]] + kToLinear[p[3][c]]);
                        o[c] = to_srgb8(l);
                    } else {
                        o[c] = static_cast<u8>((static_cast<u32>(p[0][c]) + p[1][c] + p[2][c] + p[3][c] + 2u) / 4u);
                    }
                }
            }
            o[3] = static_cast<u8>((static_cast<u32>(p[0][3]) + p[1][3] + p[2][3] + p[3][3] + 2u) / 4u);
        }
    }
    return dst;
}
} // namespace

rhi::TextureHandle WorldRenderer::upload_texture(const ImageData& image_in, bool srgb, bool is_normal) {
    if (image_in.width == 0 || image_in.height == 0 ||
        image_in.rgba.size() < static_cast<usize>(image_in.width) * image_in.height * 4) {
        return {};
    }
    // Texture quality cap: drop the top mips on the CPU instead of keeping them in VRAM.
    ImageData capped;
    if (texture_max_size_ >= 4u && std::max(image_in.width, image_in.height) > texture_max_size_) {
        capped = halve_image(image_in, srgb, is_normal);
        while (std::max(capped.width, capped.height) > texture_max_size_) capped = halve_image(capped, srgb, is_normal);
    }
    const ImageData& image = capped.rgba.empty() ? image_in : capped;
    rhi::TextureDesc desc;
    desc.width = image.width;
    desc.height = image.height;
    desc.format = srgb ? rhi::Format::RGBA8_sRGB : rhi::Format::RGBA8_Unorm;
    desc.render_target = false;
    desc.sampled = true;
    desc.initial_data = image.rgba.data();
    desc.mipmaps = true;
    // Dual-Mode GPU Compute BC7 (Mode 6 + Mode 5 channel rotation) for ALL PBR maps:
    //   - sRGB Albedo / Emissive -> ColorBC7 (4:1 VRAM, full 8-bit endpoints, zero BC1 565 banding!)
    //   - Normal XY              -> NormalBC5 (4:1 VRAM, full 8-bit XY precision)
    //   - Metallic/Roughness/AO  -> LinearBC7 (4:1 VRAM -> 75% less VRAM vs RGBA8, zero cross-channel bleed!)
    desc.compression = srgb ? rhi::TextureCompression::ColorBC7
                            : (is_normal ? rhi::TextureCompression::NormalBC5 : rhi::TextureCompression::LinearBC7);
    const rhi::TextureHandle t = device_.create_texture(desc);
    if (t.valid()) {
        owned_textures_.push_back(t);
        if (srgb) {
            tex_albedo_cache_[t.id] = average_albedo(image);
        }
    }
    return t;
}

void WorldRenderer::retire_texture(rhi::TextureHandle tex) {
    if (!tex.valid()) return;
    // Never retire built-in fallback textures
    if (tex.id == white_srgb_.id || tex.id == white_linear_.id || tex.id == flat_normal_.id) return;
    // Deduplicate: never enqueue the same TextureHandle twice!
    for (const auto& rt_tex : retired_preview_tex_) {
        if (rt_tex.tex.id == tex.id) return;
    }
    const auto it = std::find_if(owned_textures_.begin(), owned_textures_.end(),
                                 [&](const rhi::TextureHandle& h) { return h.id == tex.id; });
    if (it != owned_textures_.end()) {
        owned_textures_.erase(it);
    }
    retired_preview_tex_.push_back({tex, 4u});
}

bool WorldRenderer::load_hdri_environment(const std::filesystem::path& path, HdriInfo* out_info,
                                          std::string* out_error, u32 max_width) {
    HdriImage img;
    if (!load_hdri_image(path, img, out_error, max_width)) {
        return false;
    }
    rhi::TextureDesc desc;
    desc.width = img.width;
    desc.height = img.height;
    desc.format = rhi::Format::RGBA16_Float;
    desc.render_target = false;
    desc.sampled = true;
    desc.initial_data = img.rgba16f.data();
    desc.mipmaps = true;
    desc.compression = rhi::TextureCompression::None;

    device_.wait_idle();
    const rhi::TextureHandle tex = device_.create_texture(desc);
    if (!tex.valid()) {
        if (out_error) *out_error = "Failed to upload RGBA16F HDRI texture to GPU";
        return false;
    }
    if (hdri_env_tex_.valid()) {
        device_.destroy(hdri_env_tex_);
    }
    hdri_env_tex_ = tex;
    hdri_info_ = img.info;
    if (rt_) {
        rt_->history_valid = false;
        rt_->refl_hist_valid = false;
        rt_->pt_hist_valid = false;
    }
    if (out_info) {
        *out_info = hdri_info_;
    }
    sky_dynamic_luts_hash_ = 0;
    cloud_hist_valid_ = false;
    shadow_hash_ = 0;
    return true;
}

bool WorldRenderer::set_hdri_image(const HdriImage& img) {
    if (img.width == 0u || img.height == 0u || img.rgba16f.size() < static_cast<usize>(img.width) * img.height * 4u) {
        return false;
    }
    rhi::TextureDesc desc;
    desc.width = img.width;
    desc.height = img.height;
    desc.format = rhi::Format::RGBA16_Float;
    desc.render_target = false;
    desc.sampled = true;
    desc.initial_data = img.rgba16f.data();
    desc.mipmaps = true;
    desc.compression = rhi::TextureCompression::None;

    const rhi::TextureHandle tex = device_.create_texture(desc);
    if (!tex.valid()) {
        return false;
    }
    if (hdri_env_tex_.valid()) {
        retired_preview_tex_.push_back({hdri_env_tex_, 4u});
    }
    hdri_env_tex_ = tex;
    hdri_info_ = img.info;
    sky_dynamic_luts_hash_ = 0;
    cloud_hist_valid_ = false;
    if (rt_) {
        // Reset PT accumulation on HDRI edit while keeping real-time RT history smooth (no flash while dragging!)
        rt_->pt_hist_valid = false;
    }
    return true;
}

void WorldRenderer::clear_hdri_environment() {
    if (!hdri_env_tex_.valid()) return;
    device_.wait_idle();
    device_.destroy(hdri_env_tex_);
    hdri_env_tex_ = {};
    hdri_info_ = {};
    sky_dynamic_luts_hash_ = 0;
    cloud_hist_valid_ = false;
    shadow_hash_ = 0;
    if (rt_) {
        rt_->history_valid = false;
        rt_->refl_hist_valid = false;
        rt_->pt_hist_valid = false;
    }
}

MaterialId WorldRenderer::add_material(const PbrMaterial& material) {
    PbrMaterial m = material;
    auto fallback = [](rhi::TextureHandle& t, rhi::TextureHandle def) {
        if (!t.valid()) {
            t = def;
        }
    };
    fallback(m.base_color, white_srgb_);
    fallback(m.metallic_roughness, white_linear_);
    fallback(m.normal, flat_normal_);
    fallback(m.occlusion, white_linear_);
    fallback(m.emissive, white_srgb_);
    materials_.push_back(m);
    math::Vec3 tex_a{1.0f, 1.0f, 1.0f};
    if (auto it = tex_albedo_cache_.find(m.base_color.id); it != tex_albedo_cache_.end()) {
        tex_a = it->second;
    }
    material_tex_albedo_.push_back(tex_a);
    material_albedo_.push_back({m.base_color_factor.x * tex_a.x, m.base_color_factor.y * tex_a.y,
                                m.base_color_factor.z * tex_a.z});
    return {static_cast<u32>(materials_.size())};
}

void WorldRenderer::update_material(MaterialId id, const PbrMaterial& material) {
    if (!id.valid() || id.id > materials_.size()) {
        return;
    }
    PbrMaterial m = material;
    auto fallback = [](rhi::TextureHandle& t, rhi::TextureHandle def) {
        if (!t.valid()) {
            t = def;
        }
    };
    fallback(m.base_color, white_srgb_);
    fallback(m.metallic_roughness, white_linear_);
    fallback(m.normal, flat_normal_);
    fallback(m.occlusion, white_linear_);
    fallback(m.emissive, white_srgb_);
    const usize idx = id.id - 1;
    const rhi::TextureHandle prev_bc = materials_[idx].base_color;
    materials_[idx] = m;
    math::Vec3 tex_a{1.0f, 1.0f, 1.0f};
    if (auto it = tex_albedo_cache_.find(m.base_color.id); it != tex_albedo_cache_.end()) {
        tex_a = it->second;
    } else if (m.base_color.id == prev_bc.id && idx < material_tex_albedo_.size()) {
        tex_a = material_tex_albedo_[idx];
    }
    if (idx < material_tex_albedo_.size()) {
        material_tex_albedo_[idx] = tex_a;
    }
    material_albedo_[idx] = {m.base_color_factor.x * tex_a.x, m.base_color_factor.y * tex_a.y,
                             m.base_color_factor.z * tex_a.z};
}

const PbrMaterial* WorldRenderer::get_material(MaterialId id) const noexcept {
    if (!id.valid() || id.id > materials_.size()) {
        return nullptr;
    }
    return &materials_[id.id - 1];
}

math::Vec3 WorldRenderer::material_effective_albedo(MaterialId id) const noexcept {
    if (!id.valid() || id.id > material_albedo_.size()) {
        return {1.0f, 1.0f, 1.0f};
    }
    return material_albedo_[id.id - 1];
}

bool WorldRenderer::query_underwater_state(const math::Vec3& cam_pos, const WorldSettings& settings,
                                           std::span<const WorldDrawItem> items,
                                           f32& out_water_y, bool& out_has_any_water) const {
    bool has_any_water = settings.gpu_ocean_enabled;
    bool cam_near_or_under = false;
    f32 best_water_y = settings.ocean_sea_level;
    const f32 wave_margin = std::max(0.55f, settings.water.wave_height * 1.45f + 0.35f);
    if (settings.gpu_ocean_enabled && cam_pos.y < settings.ocean_sea_level + wave_margin) {
        cam_near_or_under = true;
        best_water_y = settings.ocean_sea_level;
    }
    for (const WorldDrawItem& item : items) {
        if (item.mesh.id == 0u || item.mesh.id > meshes_.size()) continue;
        const GpuMesh& gm = meshes_[item.mesh.id - 1u];
        if (!gm.has_water) continue;
        has_any_water = true;
        f32 wx0 = 1e30f, wx1 = -1e30f, wz0 = 1e30f, wz1 = -1e30f, wy_top = -1e30f;
        for (int ci = 0; ci < 8; ++ci) {
            const math::Vec4 lc{
                (ci & 1) ? gm.water_max.x : gm.water_min.x,
                (ci & 2) ? gm.water_max.y : gm.water_min.y,
                (ci & 4) ? gm.water_max.z : gm.water_min.z,
                1.0f,
            };
            const math::Vec4 wc = item.transform * lc;
            wx0 = std::min(wx0, wc.x); wx1 = std::max(wx1, wc.x);
            wz0 = std::min(wz0, wc.z); wz1 = std::max(wz1, wc.z);
            wy_top = std::max(wy_top, wc.y);
        }
        if (cam_pos.x >= wx0 && cam_pos.x <= wx1 && cam_pos.z >= wz0 && cam_pos.z <= wz1) {
            if (cam_pos.y < wy_top + wave_margin && (!cam_near_or_under || wy_top > best_water_y)) {
                cam_near_or_under = true;
                best_water_y = wy_top;
            }
        }
    }
    out_water_y = best_water_y;
    out_has_any_water = has_any_water;
    return cam_near_or_under;
}

void WorldRenderer::collect_rt_geometry(const WorldDrawItem& item, std::vector<RtGeometrySlice>& out) const {
    if (item.vgeo.valid() && item.vgeo.id <= vgeos_.size()) {
        const GpuVGeo& vg = vgeos_[item.vgeo.id - 1];
        if (!vg.vertices.valid()) return;
        for (u32 si = 0; si < static_cast<u32>(vg.slices.size()); ++si) {
            if (si < 64u && ((item.vgeo_slice_mask >> si) & 1ull) == 0ull) continue;
            const auto& sl = vg.slices[si];
            if (!sl.blas.valid() || !sl.rt_indices.valid()) continue;
            RtGeometrySlice s{};
            s.vertices = vg.vertices;
            s.indices = sl.rt_indices;
            s.blas = sl.blas;
            s.material = sl.material;
            s.mesh_key = 0x80000000u | ((item.vgeo.id & 0xFFFFu) << 12u) | (si & 0xFFFu);
            out.push_back(s);
        }
        return;
    }
    if (item.mesh.id == 0 || item.mesh.id > meshes_.size()) return;
    const GpuMesh& gm = meshes_[item.mesh.id - 1];
    rhi::BufferHandle vb = gm.vertices;
    rhi::BlasHandle blas = gm.blas;
    if (!gm.dynamic.empty() && !gm.dyn_blas.empty()) {
        const u32 slot = device_.current_frame_slot() % static_cast<u32>(gm.dynamic.size());
        if (slot < gm.dyn_blas.size() && gm.dyn_blas[slot].valid()) {
            vb = gm.dynamic[slot];
            blas = gm.dyn_blas[slot];
        } else if (gm.dyn_blas[0].valid()) {
            vb = gm.dynamic[0];
            blas = gm.dyn_blas[0];
        }
    }
    if (!vb.valid() || !gm.indices.valid() || !blas.valid()) return;
    RtGeometrySlice s{};
    s.vertices = vb;
    s.indices = gm.indices;
    s.blas = blas;
    s.material = item.material;
    s.mesh_key = item.mesh.id;
    out.push_back(s);
}

u64 WorldRenderer::prepare_dynamic_rt_geometry(std::span<const WorldDrawItem> items) {
    u64 vhash = 14695981039346656037ull;
    const bool can_rt = device_.info().ray_tracing;
    for (const WorldDrawItem& item : items) {
        if (item.mesh.id == 0 || item.mesh.id > meshes_.size()) continue;
        GpuMesh& m = meshes_[item.mesh.id - 1];
        if (m.dynamic.empty() || m.gpu_owned) continue;
        if (can_rt && m.dyn_blas.empty() && m.indices.valid() && m.index_count >= 3u) {
            for (const rhi::BufferHandle& vb : m.dynamic) {
                if (vb.valid()) {
                    m.dyn_blas.push_back(device_.create_blas(
                        {vb, m.vertex_count, sizeof(Vertex), m.indices, m.index_count, /*dynamic=*/true}));
                    m.dyn_blas_version.push_back(0);
                    m.dyn_blas_refits.push_back(0);
                }
            }
        }
        vhash ^= static_cast<u64>(item.mesh.id) * 0x9E3779B97F4A7C15ull;
        vhash *= 1099511628211ull;
        vhash ^= m.version;
        vhash *= 1099511628211ull;
    }
    return vhash;
}

bool WorldRenderer::sync_dynamic_rt_geometry(rhi::CommandList& cmd, std::span<const WorldDrawItem> items) {
    const u32 frame_slot = device_.current_frame_slot();
    bool any_rebuilt = false;
    for (const WorldDrawItem& item : items) {
        if (item.mesh.id == 0 || item.mesh.id > meshes_.size()) continue;
        GpuMesh& m = meshes_[item.mesh.id - 1];
        if (m.dynamic.empty() || m.gpu_owned) continue;
        const u32 slot = frame_slot % static_cast<u32>(m.dynamic.size());
        if (slot < m.slot_version.size() && m.slot_version[slot] != m.version && !m.pending.empty()) {
            device_.update_buffer(m.dynamic[slot], m.pending.data(), m.pending.size() * sizeof(Vertex));
            m.slot_version[slot] = m.version;
        }
        if (slot < m.dyn_blas.size() && m.dyn_blas[slot].valid() && m.dyn_blas_version[slot] != m.version) {
            const bool do_refit = (m.vertex_count <= 32768u) && ((m.dyn_blas_refits[slot] & 63u) != 0u);
            cmd.rebuild_blas(m.dyn_blas[slot], m.dynamic[slot], m.vertex_count, sizeof(Vertex),
                             m.indices, m.index_count, /*update=*/do_refit);
            m.dyn_blas_version[slot] = m.version;
            ++m.dyn_blas_refits[slot];
            any_rebuilt = true;
        }
    }
    return any_rebuilt;
}

bool WorldRenderer::resolve_dynamic_rt_slice(u32 mesh_key, rhi::BufferHandle& out_vb,
                                             rhi::BlasHandle& out_blas) const noexcept {
    if ((mesh_key & 0x80000000u) != 0u || mesh_key == 0u || mesh_key > meshes_.size()) return false;
    const GpuMesh& gm = meshes_[mesh_key - 1u];
    if (gm.dynamic.empty() || gm.dyn_blas.empty()) return false;
    const u32 slot = device_.current_frame_slot() % static_cast<u32>(gm.dynamic.size());
    if (slot < gm.dyn_blas.size() && gm.dyn_blas[slot].valid()) {
        out_vb = gm.dynamic[slot];
        out_blas = gm.dyn_blas[slot];
        return true;
    }
    if (gm.dyn_blas[0].valid()) {
        out_vb = gm.dynamic[0];
        out_blas = gm.dyn_blas[0];
        return true;
    }
    return false;
}

std::vector<MaterialId> WorldRenderer::upload_materials(const ModelData& model) {
    // Each image is uploaded once per colour space / compression target (sRGB BC1/BC3, Normal BC5, Linear PBR BC3).
    std::vector<rhi::TextureHandle> srgb(model.images.size()), linear(model.images.size()), normal(model.images.size());
    auto texture = [&](i32 index, bool is_srgb, bool is_norm = false) -> rhi::TextureHandle {
        if (index < 0 || static_cast<usize>(index) >= model.images.size()) {
            return {};
        }
        rhi::TextureHandle& slot = (is_srgb ? srgb : (is_norm ? normal : linear))[static_cast<usize>(index)];
        if (!slot.valid()) {
            slot = upload_texture(model.images[static_cast<usize>(index)], is_srgb, is_norm);
        }
        return slot;
    };
    std::vector<MaterialId> materials;
    for (const MaterialData& src : model.materials) {
        PbrMaterial m;
        m.base_color = texture(src.base_color_image, true, false);
        m.metallic_roughness = texture(src.metallic_roughness_image, false, false);
        m.normal = texture(src.normal_image, false, true);
        m.occlusion = texture(src.occlusion_image, false, false);
        m.emissive = texture(src.emissive_image, true, false);
        m.base_color_factor = src.base_color_factor;
        m.metallic = effective_metallic_factor(src, model.images); // guards 100%-metal conversion errors
        m.roughness = src.roughness_factor;
        m.emissive_factor = src.emissive_factor;
        m.normal_scale = src.normal_scale;
        m.occlusion_strength = src.occlusion_strength;
        m.ior = src.ior;
        m.specular_factor = src.specular_factor;
        m.clearcoat_factor = src.clearcoat_factor;
        m.clearcoat_roughness = src.clearcoat_roughness;
        m.transmission_factor = src.transmission_factor;
        m.attenuation_color = src.attenuation_color;
        m.attenuation_distance = src.attenuation_distance;
        m.thin_walled = src.thin_walled;
        m.alpha_blend = (src.alpha_mode == AlphaMode::Blend) || (src.transmission_factor > 0.05f);
        m.alpha_cutoff = (!m.alpha_blend && src.alpha_mode == AlphaMode::Mask) ? std::max(src.alpha_cutoff, 1e-3f) : 0.0f;
        m.double_sided = src.double_sided || m.alpha_blend;
        // add_material() already resolves tex_albedo_cache_ -> exact linear average albedo (fixes legacy albedo^2 darkening!)
        const MaterialId id = add_material(m);
        materials.push_back(id);
    }
    return materials;
}

MeshId WorldRenderer::upload_dynamic(const MeshData& mesh) {
    const MeshId id = upload_mesh(mesh, false); // static BLAS skipped; per-frame dynamic BLASes created below
    if (id.id == 0) {
        return id;
    }
    if (id.id <= mesh_sources_.size()) mesh_sources_[id.id - 1].reset(); // vertices change every frame
    GpuMesh& gpu = meshes_[id.id - 1];
    const usize bytes = mesh.vertices.size() * sizeof(Vertex);
    const bool want_dyn_blas =
        device_.info().ray_tracing && (rt_ || rt_async_active_.load(std::memory_order_relaxed));
    for (u32 i = 0; i < device_.frames_in_flight(); ++i) {
        const rhi::BufferHandle vb = device_.create_buffer({bytes, rhi::BufferUsage::Vertex, mesh.vertices.data()});
        gpu.dynamic.push_back(vb);
        gpu.slot_version.push_back(0);
        if (want_dyn_blas && vb.valid()) {
            gpu.dyn_blas.push_back(device_.create_blas(
                {vb, gpu.vertex_count, sizeof(Vertex), gpu.indices, gpu.index_count, /*dynamic=*/true}));
            gpu.dyn_blas_version.push_back(0);
            gpu.dyn_blas_refits.push_back(0);
        }
    }
    gpu.pending = mesh.vertices;
    return id;
}

void WorldRenderer::update_vertices(MeshId mesh, std::span<const Vertex> vertices) {
    if (mesh.id == 0 || mesh.id > meshes_.size()) {
        return;
    }
    GpuMesh& gpu = meshes_[mesh.id - 1];
    if (gpu.dynamic.empty() || vertices.size() != gpu.pending.size()) {
        NOVA_ERROR("Renderer", "update_vertices: mesh {} is not dynamic or the vertex count changed", mesh.id);
        return;
    }
    std::copy(vertices.begin(), vertices.end(), gpu.pending.begin());
    ++gpu.version;
}

bool WorldRenderer::replace_dynamic(MeshId mesh, const MeshData& data) {
    if (mesh.id == 0 || mesh.id > meshes_.size() || data.vertices.empty() || data.indices.empty()) {
        return false;
    }
    device_.wait_idle();
    drop_mesh_streaming(mesh.id - 1); // edited geometry: never swapped for an old cached chain

    GpuMesh& gpu = meshes_[mesh.id - 1];
    device_.destroy(gpu.blas);
    gpu.blas = {};
    for (auto& db : gpu.dyn_blas) device_.destroy(db);
    gpu.dyn_blas.clear();
    gpu.dyn_blas_version.clear();
    gpu.dyn_blas_refits.clear();
    device_.destroy(gpu.vertices);
    device_.destroy(gpu.indices);
    for (auto& l : gpu.lods) {
        device_.destroy(l.vertices);
        device_.destroy(l.indices);
    }
    gpu.lods.clear();
    for (auto& db : gpu.dynamic) device_.destroy(db);
    gpu.dynamic.clear();
    gpu.slot_version.clear();
    gpu.pending.clear();
    if (mesh.id <= mesh_sources_.size()) mesh_sources_[mesh.id - 1].reset();

    const BoundingSphere bs = compute_bounding_sphere(data);
    gpu.bounds_center = bs.center;
    gpu.bounds_radius = bs.radius;
    gpu.uv_density = texstream::mesh_uv_density(data.vertices, data.indices);
    const usize vbytes = data.vertices.size() * sizeof(Vertex);
    gpu.vertices = device_.create_buffer({vbytes, rhi::BufferUsage::Vertex, data.vertices.data(), /*device_local=*/true});
    gpu.indices = device_.create_buffer(
        {data.indices.size() * sizeof(u32), rhi::BufferUsage::Index, data.indices.data(), /*device_local=*/true});
    gpu.vertex_count = static_cast<u32>(data.vertices.size());
    gpu.index_count = static_cast<u32>(data.indices.size());
    gpu.gpu_owned = false;
    if (!gpu.vertices.valid() || !gpu.indices.valid()) {
        device_.destroy(gpu.vertices);
        device_.destroy(gpu.indices);
        gpu.index_count = 0;
        return false;
    }
    const bool want_dyn_blas =
        device_.info().ray_tracing && (rt_ || rt_async_active_.load(std::memory_order_relaxed));
    for (u32 i = 0; i < device_.frames_in_flight(); ++i) {
        const rhi::BufferHandle vb = device_.create_buffer({vbytes, rhi::BufferUsage::Vertex, data.vertices.data()});
        gpu.dynamic.push_back(vb);
        gpu.slot_version.push_back(0);
        if (want_dyn_blas && vb.valid()) {
            gpu.dyn_blas.push_back(device_.create_blas(
                {vb, gpu.vertex_count, sizeof(Vertex), gpu.indices, gpu.index_count, /*dynamic=*/true}));
            gpu.dyn_blas_version.push_back(0);
            gpu.dyn_blas_refits.push_back(0);
        }
    }
    gpu.pending = data.vertices;
    ++gpu.version;
    if (rt_) {
        std::fill(rt_->tlas_hash.begin(), rt_->tlas_hash.end(), 0ull);
        rt_->last_scene_hash = 0ull;
        rt_->history_valid = false;
        rt_->pt_hist_valid = false;
        rt_->idle_frames = 0;
    }
    return true;
}

bool WorldRenderer::replace_mesh(MeshId mesh, const MeshData& data) {
    if (mesh.id == 0 || mesh.id > meshes_.size() || data.vertices.empty() || data.indices.empty()) {
        return false;
    }
    device_.wait_idle();
    drop_mesh_streaming(mesh.id - 1); // edited geometry: never swapped for an old cached chain

    GpuMesh& gpu = meshes_[mesh.id - 1];
    device_.destroy(gpu.blas);
    for (auto& db : gpu.dyn_blas) {
        device_.destroy(db);
    }
    gpu.dyn_blas.clear();
    gpu.dyn_blas_version.clear();
    gpu.dyn_blas_refits.clear();
    device_.destroy(gpu.vertices);
    device_.destroy(gpu.indices);
    for (auto& l : gpu.lods) {
        device_.destroy(l.vertices);
        device_.destroy(l.indices);
    }
    gpu.lods.clear();
    for (auto& db : gpu.dynamic) {
        device_.destroy(db);
    }
    gpu.dynamic.clear();
    gpu.slot_version.clear();
    gpu.pending.clear();

    const BoundingSphere bs = compute_bounding_sphere(data);
    gpu.bounds_center = bs.center;
    gpu.bounds_radius = bs.radius;
    gpu.uv_density = texstream::mesh_uv_density(data.vertices, data.indices);
    gpu.vertices = device_.create_buffer(
        {data.vertices.size() * sizeof(Vertex), rhi::BufferUsage::Vertex, data.vertices.data(), /*device_local=*/true});
    gpu.indices = device_.create_buffer(
        {data.indices.size() * sizeof(u32), rhi::BufferUsage::Index, data.indices.data(), /*device_local=*/true});
    gpu.vertex_count = static_cast<u32>(data.vertices.size());
    gpu.index_count = static_cast<u32>(data.indices.size());
    if (!gpu.vertices.valid() || !gpu.indices.valid()) {
        device_.destroy(gpu.vertices);
        device_.destroy(gpu.indices);
        gpu.index_count = 0;
        return false;
    }
    // Same rule as upload_mesh(): ALSO build the BLAS while hardware RT is still igniting asynchronously. A mesh
    // replaced in that window (e.g. a shape added right after start-up) otherwise kept no BLAS, and the TLAS built at
    // the moment RT went live could reference the destroyed one -> VK_ERROR_DEVICE_LOST.
    if (!rt_ && rt_async_active_.load(std::memory_order_relaxed)) {
        gpu.blas = device_.create_blas({gpu.vertices, static_cast<u32>(data.vertices.size()), sizeof(Vertex),
                                        gpu.indices, gpu.index_count});
    }
    if (rt_) {
        gpu.blas = device_.create_blas({gpu.vertices, static_cast<u32>(data.vertices.size()), sizeof(Vertex),
                                        gpu.indices, gpu.index_count});
        std::fill(rt_->tlas_hash.begin(), rt_->tlas_hash.end(), 0ull);
        rt_->last_scene_hash = 0ull;
        rt_->history_valid = false;
        rt_->pt_hist_valid = false;
        rt_->idle_frames = 0;
    }
    gpu.collision_proxy.source_triangles = static_cast<u32>(data.indices.size() / 3u);
    gpu.collision_proxy.positions.clear();
    gpu.collision_proxy.positions.reserve(data.vertices.size());
    for (const Vertex& v : data.vertices) gpu.collision_proxy.positions.push_back(v.position);
    gpu.collision_proxy.indices = data.indices;
    if (retain_mesh_sources_ && mesh.id <= mesh_sources_.size()) {
        mesh_sources_[mesh.id - 1] = std::make_shared<const MeshData>(data);
    }
    invalidate_contact_ao();
    return true;
}

std::vector<WorldDrawItem> WorldRenderer::upload_model(const ModelData& model, const Mat4& placement) {
    const std::vector<MaterialId> materials = upload_materials(model);
    std::vector<bool> double_sided;
    for (const MaterialData& src : model.materials) {
        double_sided.push_back(src.double_sided);
    }
    MaterialId default_material;

    std::vector<WorldDrawItem> items;
    for (const ModelPrimitive& prim : model.primitives) {
        WorldDrawItem item;
        item.mesh = upload(prim.mesh);
        if (item.mesh.id == 0) {
            continue;
        }
        item.transform = placement * prim.transform;
        if (prim.material >= 0 && static_cast<usize>(prim.material) < materials.size()) {
            item.material = materials[static_cast<usize>(prim.material)];
            item.two_sided = double_sided[static_cast<usize>(prim.material)];
        } else {
            if (!default_material.valid()) {
                PbrMaterial m;
                m.metallic = 0.0f;
                default_material = add_material(m);
            }
            item.material = default_material;
        }
        items.push_back(item);
    }
    return items;
}

std::vector<WorldDrawItem> WorldRenderer::upload_model(ModelData&& model, const Mat4& placement) {
    device_.begin_upload_batch();
    const std::vector<MaterialId> materials = upload_materials(model);
    device_.end_upload_batch();
    // Release decoded CPU RGBA image buffers immediately after GPU texture upload.
    std::vector<ImageData>().swap(model.images);

    std::vector<bool> double_sided;
    double_sided.reserve(model.materials.size());
    for (const MaterialData& src : model.materials) {
        double_sided.push_back(src.double_sided);
    }
    MaterialId default_material;

    // Generate Auto-LOD chains in parallel across CPU cores before uploading sequentially to Vulkan.
    const usize prim_count = model.primitives.size();
    std::vector<std::vector<MeshLod>> all_lods(prim_count);
    if (prim_count > 1) {
        const u32 hw = std::max(1u, std::thread::hardware_concurrency());
        const u32 workers = std::min<u32>({hw, 8u, static_cast<u32>(prim_count)});
        std::atomic<usize> next_idx{0};
        std::vector<std::thread> pool;
        pool.reserve(workers);
        for (u32 w = 0; w < workers; ++w) {
            pool.emplace_back([&] {
                while (true) {
                    const usize i = next_idx.fetch_add(1, std::memory_order_relaxed);
                    if (i >= prim_count) break;
                    if (model.primitives[i].mesh.indices.size() / 3 >= 600) {
                        all_lods[i] = generate_mesh_lods(model.primitives[i].mesh, 600);
                    }
                }
            });
        }
        for (auto& th : pool) th.join();
    } else if (prim_count == 1 && model.primitives[0].mesh.indices.size() / 3 >= 600) {
        all_lods[0] = generate_mesh_lods(model.primitives[0].mesh, 600);
    }

    device_.begin_upload_batch();
    std::vector<WorldDrawItem> items;
    items.reserve(prim_count);
    for (usize pi = 0; pi < prim_count; ++pi) {
        ModelPrimitive& prim = model.primitives[pi];
        WorldDrawItem item;
        item.mesh = upload_mesh(prim.mesh, true, &all_lods[pi]);
        // Release CPU vertex/index & LOD buffers as soon as they are staged to DEVICE_LOCAL VRAM + BLAS.
        std::vector<Vertex>().swap(prim.mesh.vertices);
        std::vector<u32>().swap(prim.mesh.indices);
        std::vector<MeshLod>().swap(all_lods[pi]);
        if (item.mesh.id == 0) {
            continue;
        }
        item.transform = placement * prim.transform;
        if (prim.material >= 0 && static_cast<usize>(prim.material) < materials.size()) {
            item.material = materials[static_cast<usize>(prim.material)];
            item.two_sided = double_sided[static_cast<usize>(prim.material)];
        } else {
            if (!default_material.valid()) {
                PbrMaterial m;
                m.metallic = 0.0f;
                default_material = add_material(m);
            }
            item.material = default_material;
        }
        items.push_back(item);
    }
    device_.end_upload_batch();
    std::vector<ModelPrimitive>().swap(model.primitives);
    return items;
}

bool WorldRenderer::ensure_targets(rhi::Extent extent) {
    if (hdr_target_.valid() && extent.width == hdr_extent_.width && extent.height == hdr_extent_.height) {
        return true;
    }
    for (rhi::TextureHandle t : {hdr_target_, scene_depth_[0], scene_depth_[1], gi_ao_raw_, gi_ao_blur_, lit_target_, bloom_a_, bloom_b_, dof_a_, dof_b_,
                                 cloud_raw_, cloud_hist_[0], cloud_hist_[1],
                                 taa_history_[0], taa_history_[1], dlss_mv_, dlss_reactive_, selection_mask_, object_motion_}) {
        device_.destroy(t);
    }
    const u32 qw = std::max(1u, extent.width / 4);
    const u32 qh = std::max(1u, extent.height / 4);
    const u32 sw_sel = std::max(1u, extent.width / 2);
    const u32 sh_sel = std::max(1u, extent.height / 2);
    hdr_target_ = device_.create_texture({extent.width, extent.height, kHdrFormat, true, true});
    scene_depth_[0] = device_.create_texture({extent.width, extent.height, rhi::Format::D32_Float, true, true});
    scene_depth_[1] = device_.create_texture({extent.width, extent.height, rhi::Format::D32_Float, true, true});
    gi_ao_raw_ = device_.create_texture({extent.width, extent.height, kHdrFormat, true, true});
    gi_ao_blur_ = device_.create_texture({extent.width, extent.height, kHdrFormat, true, true});
    rhi::TextureDesc hdr_readback_td{extent.width, extent.height, kHdrFormat, true, true};
    hdr_readback_td.transfer_src = true;
    lit_target_ = device_.create_texture(hdr_readback_td);
    bloom_a_ = device_.create_texture({qw, qh, rhi::Format::R11G11B10_Float, true, true});
    bloom_b_ = device_.create_texture({qw, qh, rhi::Format::R11G11B10_Float, true, true});
    dof_a_ = device_.create_texture({sw_sel, sh_sel, rhi::Format::RGBA16_Float, true, true});
    dof_b_ = device_.create_texture({sw_sel, sh_sel, rhi::Format::RGBA16_Float, true, true});
    cloud_raw_ = device_.create_texture({sw_sel, sh_sel, kHdrFormat, true, true});
    cloud_hist_[0] = device_.create_texture({sw_sel, sh_sel, kHdrFormat, true, true});
    cloud_hist_[1] = device_.create_texture({sw_sel, sh_sel, kHdrFormat, true, true});
    cloud_hist_valid_ = false;
    taa_history_[0] = device_.create_texture(hdr_readback_td);
    taa_history_[1] = device_.create_texture(hdr_readback_td);
    dlss_mv_ = device_.create_texture({extent.width, extent.height, rhi::Format::RG16_Float, true, true});
    dlss_reactive_ = device_.create_texture({extent.width, extent.height, rhi::Format::R32_Float, true, true});
    object_motion_ = device_.create_texture({extent.width, extent.height, rhi::Format::RGBA16_Float, true, true});
    motion_prev_xf_.clear(); // a resize / mode switch must not reuse stale screen-space history
    selection_mask_ = device_.create_texture({sw_sel, sh_sel, rhi::Format::RGBA8_Unorm, true, true});
    taa_valid_ = false;
    prev_valid_ = false;
    const bool ok = hdr_target_.valid() && scene_depth_[0].valid() && scene_depth_[1].valid() && gi_ao_raw_.valid() &&
                    gi_ao_blur_.valid() && lit_target_.valid() && bloom_a_.valid() && bloom_b_.valid() &&
                    cloud_raw_.valid() && cloud_hist_[0].valid() && cloud_hist_[1].valid() &&
                    taa_history_[0].valid() && taa_history_[1].valid() && dlss_mv_.valid() && dlss_reactive_.valid() &&
                    object_motion_.valid();
    hdr_extent_ = ok ? extent : rhi::Extent{};
    return ok;
}


} // namespace nova::renderer
