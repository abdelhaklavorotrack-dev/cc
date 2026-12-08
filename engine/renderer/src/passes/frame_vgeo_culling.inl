    // ---- Extract 6 Vulkan clip-space frustum planes (x,y in [-w,w], z in [0,w]) from unjittered view_proj
    // and build the visible, LOD-selected, front-to-back sorted draw list shared by rt_prepass & main_forward!
    auto row_of = [&](int r) -> math::Vec4 {
        return {view_proj.m[0][r], view_proj.m[1][r], view_proj.m[2][r], view_proj.m[3][r]};
    };
    const math::Vec4 r0 = row_of(0), r1 = row_of(1), r2 = row_of(2), r3 = row_of(3);
    auto make_plane = [](const math::Vec4& a, const math::Vec4& b, f32 s) -> math::Vec4 {
        math::Vec4 p{a.x + s * b.x, a.y + s * b.y, a.z + s * b.z, a.w + s * b.w};
        const f32 len = std::sqrt(p.x * p.x + p.y * p.y + p.z * p.z);
        if (len > 1e-8f) {
            const f32 inv = 1.0f / len;
            p = {p.x * inv, p.y * inv, p.z * inv, p.w * inv};
        }
        return p;
    };
    const std::array<math::Vec4, 6> frustum = {{
        make_plane(r3, r0, +1.0f), // left
        make_plane(r3, r0, -1.0f), // right
        make_plane(r3, r1, +1.0f), // bottom
        make_plane(r3, r1, -1.0f), // top
        make_plane(r2, {0, 0, 0, 0}, 0.0f), // near (z >= 0)
        make_plane(r3, r2, -1.0f), // far (z <= w)
    }};

    const f32 proj_scale = static_cast<f32>(extent.height) /
                           std::max(2.0f * std::tan(camera.fov_y * 0.5f), 1e-4f);
    auto& visible_draws = visible_draws_scratch_;
    visible_draws.clear();
    if (visible_draws.capacity() < items.size()) {
        visible_draws.reserve(items.size());
    }
    // Frustum test + LOD pick are independent per item: big scenes run them in batches on the job pool
    // (render item 5), each batch into its own list, merged in item order before the sort.
    auto cull_range = [&](usize begin, usize end, std::vector<VisibleDraw>& out, u32& culled, u32& lods) {
        for (usize i = begin; i < end; ++i) {
            const WorldDrawItem& item = items[i];
            if (valid_vgeo(item) || item.mesh.id == 0 || item.mesh.id > meshes_.size()) {
                continue;
            }
            const GpuMesh& gm = meshes_[item.mesh.id - 1];
            const bool is_dynamic = !gm.dynamic.empty();
            const Vec3 wc = math::transform_point(item.transform, gm.bounds_center);
            const f32 sx2 = item.transform.m[0][0] * item.transform.m[0][0] +
                            item.transform.m[0][1] * item.transform.m[0][1] +
                            item.transform.m[0][2] * item.transform.m[0][2];
            const f32 sy2 = item.transform.m[1][0] * item.transform.m[1][0] +
                            item.transform.m[1][1] * item.transform.m[1][1] +
                            item.transform.m[1][2] * item.transform.m[1][2];
            const f32 sz2 = item.transform.m[2][0] * item.transform.m[2][0] +
                            item.transform.m[2][1] * item.transform.m[2][1] +
                            item.transform.m[2][2] * item.transform.m[2][2];
            const f32 max_scale = std::sqrt(std::max({sx2, sy2, sz2, 1e-8f}));
            // Slight padding covers procedural vertex wind-sway displacement.
            const f32 wr = gm.bounds_radius * max_scale + 0.25f;

            if (settings.frustum_culling && !is_dynamic && gm.bounds_radius > 0.0f) {
                bool inside = true;
                for (const math::Vec4& pl : frustum) {
                    if (pl.x * wc.x + pl.y * wc.y + pl.z * wc.z + pl.w < -wr) {
                        inside = false;
                        break;
                    }
                }
                if (!inside) {
                    ++culled;
                    continue;
                }
            }

            const Vec3 to_obj = wc - camera.position;
            const f32 dist_sq = math::dot(to_obj, to_obj);
            i32 chosen_lod = -1;
            if (!is_dynamic && settings.lod_pixel_error > 0.0f && !gm.lods.empty()) {
                const f32 dist = std::max(std::sqrt(dist_sq) - wr, 0.25f);
                const f32 px_per_m = proj_scale / dist;
                for (i32 k = static_cast<i32>(gm.lods.size()) - 1; k >= 0; --k) {
                    const f32 err_px = (gm.lods[static_cast<usize>(k)].geometric_error * max_scale) * px_per_m;
                    if (err_px <= settings.lod_pixel_error) {
                        chosen_lod = k;
                        break;
                    }
                }
                if (chosen_lod >= 0) {
                    ++lods;
                }
            }
            out.push_back({i, chosen_lod, dist_sq});
        }
    };
    constexpr u32 kCullBatch = 1024u;
    const u32 cull_n = static_cast<u32>(items.size());
    if (cull_n < 2u * kCullBatch || !jobs::enabled()) {
        u32 culled = 0, lods = 0;
        cull_range(0u, cull_n, visible_draws, culled, lods);
        stats_.culled_draws += culled;
        stats_.lod_draws += lods;
    } else {
        const u32 chunks = (cull_n + kCullBatch - 1u) / kCullBatch;
        if (cull_chunk_draws_.size() < chunks) cull_chunk_draws_.resize(chunks);
        cull_chunk_counts_.assign(static_cast<usize>(chunks) * 2u, 0u);
        for (u32 c = 0; c < chunks; ++c) cull_chunk_draws_[c].clear();
        jobs::parallel_for(cull_n, kCullBatch, [&](u32 begin, u32 end) {
            const u32 c = begin / kCullBatch;
            cull_range(begin, end, cull_chunk_draws_[c], cull_chunk_counts_[c * 2u], cull_chunk_counts_[c * 2u + 1u]);
        });
        for (u32 c = 0; c < chunks; ++c) {
            visible_draws.insert(visible_draws.end(), cull_chunk_draws_[c].begin(), cull_chunk_draws_[c].end());
            stats_.culled_draws += cull_chunk_counts_[c * 2u];
            stats_.lod_draws += cull_chunk_counts_[c * 2u + 1u];
        }
    }
    // Front-to-back sort maximizes hardware Early-Z / Hi-Z occlusion in rt_prepass!
    std::sort(visible_draws.begin(), visible_draws.end(),
              [](const VisibleDraw& a, const VisibleDraw& b) { return a.dist_sq < b.dist_sq; });

    // ---- NOVA VGEO: cached crack-free Cluster-DAG cut + 6-plane local frustum culling + MDI packing!
    // Zero per-frame heap allocations; when camera + VGEO items/settings are unchanged, the entire 35k-cluster
    // CPU traversal, frustum cull, sort AND indirect buffer upload are skipped via `vgeo_cut_hash_`!
    auto& prepared_vgeos = prepared_vgeos_scratch_;
    {
        u64 cut_hash = 14695981039346656037ull;
        hash_bytes(cut_hash, &view_proj, sizeof(view_proj));
        const Mat4 vgeo_prev_vp = prev_valid_ ? prev_view_proj_ : view_proj;
        hash_bytes(cut_hash, &vgeo_prev_vp, sizeof(vgeo_prev_vp));
        hash_bytes(cut_hash, &camera.position, sizeof(camera.position));
        hash_bytes(cut_hash, &proj_scale, sizeof(proj_scale));
        const u8 cull_flag = settings.frustum_culling ? 1u : 0u;
        hash_bytes(cut_hash, &cull_flag, sizeof(cull_flag));
        hash_bytes(cut_hash, &settings.lod_pixel_error, sizeof(settings.lod_pixel_error));
        bool any_vgeo = false;
        bool any_vgeo_selected = false;
        for (usize i = 0; i < items.size(); ++i) {
            const WorldDrawItem& item = items[i];
            if (!valid_vgeo(item)) continue;
            any_vgeo = true;
            if (item.selected) any_vgeo_selected = true;
            const GpuVGeo& vg = vgeos_[item.vgeo.id - 1];
            hash_bytes(cut_hash, &i, sizeof(i));
            hash_bytes(cut_hash, &item.vgeo.id, sizeof(item.vgeo.id));
            hash_bytes(cut_hash, &item.vgeo_slice_mask, sizeof(item.vgeo_slice_mask));
            hash_bytes(cut_hash, &item.transform, sizeof(item.transform));
            hash_bytes(cut_hash, &item.uv_tile, sizeof(item.uv_tile));
            hash_bytes(cut_hash, &item.uv_offset, sizeof(item.uv_offset));
            hash_bytes(cut_hash, &item.uv_rotation_deg, sizeof(item.uv_rotation_deg));
            hash_bytes(cut_hash, &item.pom_depth, sizeof(item.pom_depth));
            const u8 two_f = item.two_sided ? 1u : 0u;
            hash_bytes(cut_hash, &two_f, sizeof(two_f));
            const u8 wl_f = (item.world_lock_uv ? 1u : 0u) | (item.dissolve_clip ? 2u : 0u);
            hash_bytes(cut_hash, &wl_f, sizeof(wl_f));
            hash_bytes(cut_hash, &item.material.id, sizeof(item.material.id));
            for (u32 si = 0; si < static_cast<u32>(vg.slices.size()); ++si) {
                if (!vgeo_slice_visible(item, si)) continue;
                const MaterialId mid = vgeo_slice_material(item, vg.slices[si]);
                u8 alpha_f = 0u;
                if (mid.valid() && mid.id <= materials_.size()) {
                    alpha_f = is_forward_blend(materials_[mid.id - 1]) ? 2u
                            : ((materials_[mid.id - 1].alpha_cutoff > 0.0f || item.dissolve_clip) ? 1u : 0u);
                } else if (item.dissolve_clip) {
                    alpha_f = 1u;
                }
                hash_bytes(cut_hash, &alpha_f, sizeof(alpha_f));
            }
        }
        const bool use_vgeo_mesh =
            vgeo_mesh_ready_ && (!use_rt || (rt_ && rt_->mesh_asset_opaque.valid())) &&
            (settings.viewport_shading == ViewportShading::Lit) && !any_vgeo_selected;
        const u8 mesh_mode_f = use_vgeo_mesh ? 1u : 0u;
        hash_bytes(cut_hash, &mesh_mode_f, sizeof(mesh_mode_f));
        if (cut_hash == 0) cut_hash = 1;

        if (!any_vgeo) {
            prepared_vgeos.clear();
            vgeo_slices_scratch_.clear();
            vgeo_indirect_scratch_.clear();
            vgeo_instances_scratch_.clear();
            vgeo_batches_scratch_.clear();
            vgeo_cut_hash_ = 0;
        } else if (cut_hash == vgeo_cut_hash_) {
            stats_.vgeo_clusters_total += vgeo_cached_total_clusters_;
            stats_.vgeo_clusters_drawn += vgeo_cached_drawn_clusters_;
            stats_.triangles += vgeo_cached_mesh_tris_;
            stats_.culled_draws += vgeo_cached_culled_draws_;
        } else {
            prepared_vgeos.clear();
            vgeo_slices_scratch_.clear();
            vgeo_indirect_scratch_.clear();
            vgeo_instances_scratch_.clear();
            vgeo_batches_scratch_.clear();
            vgeo_cached_total_clusters_ = 0;
            vgeo_cached_drawn_clusters_ = 0;
            vgeo_cached_mesh_tris_ = 0;
            vgeo_cached_culled_draws_ = 0;
            struct PendingBatchItem {
                u32 vgeo_idx = 0;
                u32 slice_idx = 0;
                u32 mat_id = 0;
                u64 uv_hash = 0;
                u32 item_idx = 0;
                u32 cluster_offset = 0;
                u32 cluster_count = 0;
                bool alpha_tested = false;
                bool two_sided = false;
                VGeoInstanceGpu gpu{};
            };
            std::vector<PendingBatchItem> pending_ms;

            auto extract_frustum = [&](const Mat4& vp) -> std::array<math::Vec4, 6> {
                auto r_of = [&](int row) -> math::Vec4 {
                    return {vp.m[0][row], vp.m[1][row], vp.m[2][row], vp.m[3][row]};
                };
                const math::Vec4 lr0 = r_of(0), lr1 = r_of(1), lr2 = r_of(2), lr3 = r_of(3);
                return {{
                    make_plane(lr3, lr0, +1.0f),
                    make_plane(lr3, lr0, -1.0f),
                    make_plane(lr3, lr1, +1.0f),
                    make_plane(lr3, lr1, -1.0f),
                    make_plane(lr2, {0, 0, 0, 0}, 0.0f),
                    make_plane(lr3, lr2, -1.0f),
                }};
            };
            auto& slice_cmds = vgeo_cmds_scratch_;
            const bool enable_lod = settings.lod_pixel_error > 0.0f;
            const f32 err_thresh = std::max(settings.lod_pixel_error, 0.25f);

            for (usize i = 0; i < items.size(); ++i) {
                const WorldDrawItem& item = items[i];
                if (!valid_vgeo(item)) {
                    continue;
                }
                const u32 vg_idx = item.vgeo.id - 1;
                const GpuVGeo& vg = vgeos_[vg_idx];
                vgeo_cached_total_clusters_ += static_cast<u32>(vg.clusters.size());

                const Mat4 mvp = view_proj * item.transform;
                const auto lfrustum = extract_frustum(mvp);

                // Coarse whole-asset frustum cull before scanning clusters.
                if (settings.frustum_culling) {
                    const Vec3 bc = (vg.bounds_min + vg.bounds_max) * 0.5f;
                    const f32 br = math::length(vg.bounds_max - bc);
                    bool inside = true;
                    for (const math::Vec4& pl : lfrustum) {
                        if (pl.x * bc.x + pl.y * bc.y + pl.z * bc.z + pl.w < -br) {
                            inside = false;
                            break;
                        }
                    }
                    if (!inside) {
                        ++vgeo_cached_culled_draws_;
                        continue;
                    }
                }

                const Vec3 cam_local = inv_transform_point(item.transform, camera.position);
                const f32 sx2 = item.transform.m[0][0] * item.transform.m[0][0] +
                                item.transform.m[0][1] * item.transform.m[0][1] +
                                item.transform.m[0][2] * item.transform.m[0][2];
                const f32 sy2 = item.transform.m[1][0] * item.transform.m[1][0] +
                                item.transform.m[1][1] * item.transform.m[1][1] +
                                item.transform.m[1][2] * item.transform.m[1][2];
                const f32 sz2 = item.transform.m[2][0] * item.transform.m[2][0] +
                                item.transform.m[2][1] * item.transform.m[2][1] +
                                item.transform.m[2][2] * item.transform.m[2][2];
                const f32 max_scale = std::sqrt(std::max({sx2, sy2, sz2, 1e-8f}));
                const f32 min_scale = std::sqrt(std::max(std::min({sx2, sy2, sz2}), 1e-8f));
                const f32 scale_aniso = std::clamp(max_scale / min_scale, 1.0f, 16.0f);
                const f32 err_scale = max_scale * proj_scale * scale_aniso;

                auto proj_error = [&](const VGeoSphere& s, f32 err) noexcept -> f32 {
                    if (err <= 0.0f) return 0.0f;
                    if (err >= 1.0e28f) return 1.0e30f;
                    const Vec3 d = s.center - cam_local;
                    const f32 dist_world = std::max((std::sqrt(math::dot(d, d)) - s.radius) * max_scale, 0.05f);
                    return (err * err_scale) / dist_world;
                };

                PreparedVGeo pv;
                pv.item_idx = i;
                pv.vgeo_idx = vg_idx;
                pv.slice_begin = static_cast<u32>(vgeo_slices_scratch_.size());

                // 6 super-buckets: 0=(opaque,1s), 1=(opaque,2s), 2=(mask,1s), 3=(mask,2s), 4=(blend,1s), 5=(blend,2s)
                for (u32 bucket = 0; bucket < 6; ++bucket) {
                    const bool want_blend = (bucket >= 4);
                    const bool want_alpha = (bucket == 2 || bucket == 3);
                    const bool want_two = ((bucket & 1u) != 0);
                    const u32 bucket_start = static_cast<u32>(vgeo_indirect_scratch_.size());
                    u32 bucket_tris = 0;

                    for (u32 si = 0; si < static_cast<u32>(vg.slices.size()); ++si) {
                        if (!vgeo_slice_visible(item, si)) {
                            continue;
                        }
                        const GpuVGeo::Slice& sl = vg.slices[si];
                        const MaterialId mid = vgeo_slice_material(item, sl);
                        const bool is_blend = mid.valid() && mid.id <= materials_.size() &&
                                              is_forward_blend(materials_[mid.id - 1]);
                        const bool is_alpha = !is_blend && (item.dissolve_clip ||
                                              (mid.valid() && mid.id <= materials_.size() &&
                                               materials_[mid.id - 1].alpha_cutoff > 0.0f));
                        const bool is_two = sl.two_sided || item.two_sided || is_blend || item.dissolve_clip;
                        if (is_blend != want_blend || is_alpha != want_alpha || is_two != want_two) {
                            continue;
                        }

                        // NOVA Geometry Phase 2+4: ZERO CPU per-cluster loop! Push into Mega-Instance Batch list
                        // so hundreds/thousands of instances merge into ONE single vkCmdDrawMeshTasksEXT call!
                        if (use_vgeo_mesh && !is_blend && vg.gpu_clusters.valid() && sl.cluster_count > 0 &&
                            mid.valid() && mid.id <= materials_.size()) {
                            PendingBatchItem pb{};
                            pb.vgeo_idx = vg_idx;
                            pb.slice_idx = si;
                            pb.mat_id = mid.id;
                            u64 uvh = 14695981039346656037ull;
                            hash_bytes(uvh, &item.uv_tile, sizeof(item.uv_tile));
                            hash_bytes(uvh, &item.uv_offset, sizeof(item.uv_offset));
                            hash_bytes(uvh, &item.uv_rotation_deg, sizeof(item.uv_rotation_deg));
                            hash_bytes(uvh, &item.pom_depth, sizeof(item.pom_depth));
                            const u8 wl = (item.world_lock_uv ? 1u : 0u) | (item.dissolve_clip ? 2u : 0u);
                            hash_bytes(uvh, &wl, sizeof(wl));
                            pb.uv_hash = uvh;
                            pb.item_idx = static_cast<u32>(i);
                            pb.cluster_offset = sl.cluster_offset;
                            pb.cluster_count = sl.cluster_count;
                            pb.alpha_tested = is_alpha;
                            pb.two_sided = is_two;
                            for (u32 pi = 0; pi < 6u; ++pi) {
                                pb.gpu.lfrustum[pi][0] = lfrustum[pi].x;
                                pb.gpu.lfrustum[pi][1] = lfrustum[pi].y;
                                pb.gpu.lfrustum[pi][2] = lfrustum[pi].z;
                                pb.gpu.lfrustum[pi][3] = lfrustum[pi].w;
                            }
                            pb.gpu.cam_local_proj[0] = cam_local.x;
                            pb.gpu.cam_local_proj[1] = cam_local.y;
                            pb.gpu.cam_local_proj[2] = cam_local.z;
                            pb.gpu.cam_local_proj[3] = proj_scale * scale_aniso;
                            pb.gpu.err_params[0] = err_thresh;
                            pb.gpu.err_params[1] = 0.05f / std::max(max_scale, 1e-4f);
                            pb.gpu.slice_info[0] = sl.cluster_offset;
                            pb.gpu.slice_info[1] = sl.cluster_count;
                            pb.gpu.slice_info[2] = (enable_lod ? 1u : 0u) | (settings.frustum_culling ? 2u : 0u) |
                                                   (is_two ? 4u : 0u);
                            pb.gpu.cur_mvp = mvp;
                            pb.gpu.prev_mvp = vgeo_prev_vp * item.transform;
                            pb.gpu.model = item.transform;
                            pending_ms.push_back(pb);
                            const u32 c_end_ms = sl.cluster_offset + sl.cluster_count;
                            for (u32 ci = sl.cluster_offset; ci < c_end_ms; ++ci) {
                                const VGeoCluster& c = vg.clusters[ci];
                                if (enable_lod) {
                                    if (proj_error(c.lod_self, c.self_error) > err_thresh) continue;
                                    if (proj_error(c.lod_parent, c.parent_error) <= err_thresh) continue;
                                } else if (c.level != 0) {
                                    continue;
                                }
                                ++vgeo_cached_drawn_clusters_;
                                vgeo_cached_mesh_tris_ += c.index_count / 3;
                            }
                            continue;
                        }

                        slice_cmds.clear();
                        u32 slice_tris = 0;
                        const u32 c_end = sl.cluster_offset + sl.cluster_count;
                        for (u32 ci = sl.cluster_offset; ci < c_end; ++ci) {
                            const VGeoCluster& c = vg.clusters[ci];
                            if (enable_lod) {
                                if (proj_error(c.lod_self, c.self_error) > err_thresh) continue;
                                if (proj_error(c.lod_parent, c.parent_error) <= err_thresh) continue;
                            } else if (c.level != 0) {
                                continue;
                            }
                            if (settings.frustum_culling) {
                                const Vec3& sc = c.cull.center;
                                const f32 sr = c.cull.radius;
                                bool vis = true;
                                for (const math::Vec4& pl : lfrustum) {
                                    if (pl.x * sc.x + pl.y * sc.y + pl.z * sc.z + pl.w < -sr) {
                                        vis = false;
                                        break;
                                    }
                                }
                                if (!vis) continue;
                            }
                            if (!is_two && vgeo_cluster_backface_culled(c, cam_local)) {
                                continue;
                            }
                            const Vec3 dc = c.cull.center - cam_local;
                            slice_cmds.push_back({math::dot(dc, dc), {c.index_count, 1u, c.index_offset, 0, 0}});
                            slice_tris += c.index_count / 3;
                        }
                        if (slice_cmds.empty()) {
                            continue;
                        }
                        // Front-to-back for opaque/mask (Early-Z), back-to-front for optical AlphaMode::Blend glass!
                        if (is_blend) {
                            std::sort(slice_cmds.begin(), slice_cmds.end(),
                                      [](const VGeoClusterCmd& a, const VGeoClusterCmd& b) { return a.dist_sq > b.dist_sq; });
                        } else {
                            std::sort(slice_cmds.begin(), slice_cmds.end(),
                                      [](const VGeoClusterCmd& a, const VGeoClusterCmd& b) { return a.dist_sq < b.dist_sq; });
                        }

                        const u32 slice_off = static_cast<u32>(vgeo_indirect_scratch_.size());
                        const u32 slice_cnt = static_cast<u32>(slice_cmds.size());
                        vgeo_indirect_scratch_.reserve(vgeo_indirect_scratch_.size() + slice_cnt);
                        for (const VGeoClusterCmd& cc : slice_cmds) {
                            vgeo_indirect_scratch_.push_back(cc.cmd);
                        }
                        vgeo_slices_scratch_.push_back(
                            {si, slice_off, slice_cnt, slice_tris, 0u, ~0u, is_two, is_alpha, is_blend});
                        bucket_tris += slice_tris;
                    }

                    const u32 bucket_cnt = static_cast<u32>(vgeo_indirect_scratch_.size()) - bucket_start;
                    if (bucket == 0) {
                        pv.opaque_1s_off = bucket_start;
                        pv.opaque_1s_cnt = bucket_cnt;
                        pv.opaque_1s_tris = bucket_tris;
                    } else if (bucket == 1) {
                        pv.opaque_2s_off = bucket_start;
                        pv.opaque_2s_cnt = bucket_cnt;
                        pv.opaque_2s_tris = bucket_tris;
                    }
                }
                pv.slice_end = static_cast<u32>(vgeo_slices_scratch_.size());

                if (pv.slice_end > pv.slice_begin) {
                    vgeo_cached_drawn_clusters_ += pv.opaque_1s_cnt + pv.opaque_2s_cnt;
                    for (u32 si = pv.slice_begin; si < pv.slice_end; ++si) {
                        if (vgeo_slices_scratch_[si].alpha_tested || vgeo_slices_scratch_[si].alpha_blend) {
                            vgeo_cached_drawn_clusters_ += vgeo_slices_scratch_[si].cmd_count;
                        }
                    }
                    prepared_vgeos.push_back(pv);
                }
            }
            // Phase 4: Merge all matching (vgeo, slice, material, pipeline, UV) instances into contiguous Mega-Batches!
            if (!pending_ms.empty()) {
                std::sort(pending_ms.begin(), pending_ms.end(),
                          [](const PendingBatchItem& a, const PendingBatchItem& b) {
                              if (a.alpha_tested != b.alpha_tested) return a.alpha_tested < b.alpha_tested;
                              if (a.two_sided != b.two_sided) return a.two_sided < b.two_sided;
                              if (a.vgeo_idx != b.vgeo_idx) return a.vgeo_idx < b.vgeo_idx;
                              if (a.slice_idx != b.slice_idx) return a.slice_idx < b.slice_idx;
                              if (a.mat_id != b.mat_id) return a.mat_id < b.mat_id;
                              return a.uv_hash < b.uv_hash;
                          });
                vgeo_instances_scratch_.reserve(pending_ms.size());
                usize idx = 0;
                while (idx < pending_ms.size()) {
                    const PendingBatchItem& first = pending_ms[idx];
                    const u32 base_inst = static_cast<u32>(vgeo_instances_scratch_.size());
                    usize end = idx;
                    while (end < pending_ms.size() &&
                           pending_ms[end].alpha_tested == first.alpha_tested &&
                           pending_ms[end].two_sided == first.two_sided &&
                           pending_ms[end].vgeo_idx == first.vgeo_idx &&
                           pending_ms[end].slice_idx == first.slice_idx &&
                           pending_ms[end].mat_id == first.mat_id &&
                           pending_ms[end].uv_hash == first.uv_hash) {
                        vgeo_instances_scratch_.push_back(pending_ms[end].gpu);
                        ++end;
                    }
                    VGeoMegaBatch mb{};
                    mb.vgeo_idx = first.vgeo_idx;
                    mb.slice_idx = first.slice_idx;
                    mb.material = {first.mat_id};
                    mb.base_instance = base_inst;
                    mb.instance_count = static_cast<u32>(end - idx);
                    mb.cluster_offset = first.cluster_offset;
                    mb.cluster_count = first.cluster_count;
                    mb.sample_item_idx = first.item_idx;
                    mb.two_sided = first.two_sided;
                    mb.alpha_tested = first.alpha_tested;
                    vgeo_batches_scratch_.push_back(mb);
                    idx = end;
                }
            }
            vgeo_cut_hash_ = cut_hash;
            stats_.vgeo_clusters_total += vgeo_cached_total_clusters_;
            stats_.vgeo_clusters_drawn += vgeo_cached_drawn_clusters_;
            stats_.triangles += vgeo_cached_mesh_tris_;
            stats_.culled_draws += vgeo_cached_culled_draws_;
        }
        {
            const VGeoStreamStats sst = vgeo_stream_pool_.stats();
            stats_.vgeo_pages_resident = sst.resident_pages;
            stats_.vgeo_pages_total = sst.total_pages;
            stats_.vgeo_vram_kb = static_cast<u32>((sst.resident_bytes + 1023u) / 1024u);
        }

        if (!vgeo_indirect_scratch_.empty()) {
            if (vgeo_indirect_buffers_.size() < frame_buffers_.size()) {
                vgeo_indirect_buffers_.resize(frame_buffers_.size());
                vgeo_indirect_cap_.resize(frame_buffers_.size(), 0);
                vgeo_slot_hash_.resize(frame_buffers_.size(), 0);
            }
            if (vgeo_indirect_scratch_.size() > vgeo_indirect_cap_[slot]) {
                // begin_frame() already waited on `slot`, so destroying this slot's old buffer is safe.
                device_.destroy(vgeo_indirect_buffers_[slot]);
                const usize new_cap = std::max<usize>(4096, vgeo_indirect_scratch_.size() + vgeo_indirect_scratch_.size() / 2);
                vgeo_indirect_buffers_[slot] =
                    device_.create_buffer({new_cap * sizeof(rhi::DrawIndexedIndirectCommand),
                                           rhi::BufferUsage::Indirect, nullptr, false});
                vgeo_indirect_cap_[slot] = vgeo_indirect_buffers_[slot].valid() ? new_cap : 0;
                vgeo_slot_hash_[slot] = 0;
            }
            if (vgeo_indirect_buffers_[slot].valid()) {
                if (vgeo_slot_hash_[slot] != vgeo_cut_hash_) {
                    device_.update_buffer(vgeo_indirect_buffers_[slot], vgeo_indirect_scratch_.data(),
                                          vgeo_indirect_scratch_.size() * sizeof(rhi::DrawIndexedIndirectCommand));
                    vgeo_slot_hash_[slot] = vgeo_cut_hash_;
                }
            } else {
                prepared_vgeos.clear();
                vgeo_cut_hash_ = 0;
            }
        }
        // Phase 4: Upload ONE contiguous VGeoInstanceGpu SSBO per frame slot (zero per-instance UBOs!)
        if (!vgeo_instances_scratch_.empty()) {
            if (vgeo_instance_ssbos_.size() < frame_buffers_.size()) {
                vgeo_instance_ssbos_.resize(frame_buffers_.size());
                vgeo_instance_cap_.resize(frame_buffers_.size(), 0);
                vgeo_mesh_slot_hash_.resize(frame_buffers_.size(), 0);
            }
            if (vgeo_instances_scratch_.size() > vgeo_instance_cap_[slot]) {
                device_.destroy(vgeo_instance_ssbos_[slot]);
                const usize new_cap =
                    std::max<usize>(256, vgeo_instances_scratch_.size() + vgeo_instances_scratch_.size() / 2);
                vgeo_instance_ssbos_[slot] =
                    device_.create_buffer({new_cap * sizeof(VGeoInstanceGpu), rhi::BufferUsage::Storage, nullptr, false});
                vgeo_instance_cap_[slot] = vgeo_instance_ssbos_[slot].valid() ? new_cap : 0;
                vgeo_mesh_slot_hash_[slot] = 0;
            }
            if (vgeo_instance_ssbos_[slot].valid() && vgeo_mesh_slot_hash_[slot] != vgeo_cut_hash_) {
                device_.update_buffer(vgeo_instance_ssbos_[slot], vgeo_instances_scratch_.data(),
                                      vgeo_instances_scratch_.size() * sizeof(VGeoInstanceGpu));
                vgeo_mesh_slot_hash_[slot] = vgeo_cut_hash_;
            }
        }
    }

    auto draw_mesh = [&](const WorldDrawItem& item, i32 lod = -1) {
        if (item.mesh.id == 0 || item.mesh.id > meshes_.size()) {
            return;
        }
        const GpuMesh& mesh = meshes_[item.mesh.id - 1];
        ObjectPush push = valid_material(item) ? make_object_push(item, materials_[item.material.id - 1])
                                               : make_procedural_push(item.transform);
        if (!valid_material(item) && item.dissolve_clip) {
            push.material[3] = -1.001f;
        }
        cmd->push_constants(&push, sizeof(push));
        if (lod >= 0 && static_cast<usize>(lod) < mesh.lods.size() && mesh.dynamic.empty()) {
            const GpuMesh::LodLevel& lvl = mesh.lods[static_cast<usize>(lod)];
            cmd->bind_vertex_buffer(lvl.vertices);
            cmd->bind_index_buffer(lvl.indices);
            cmd->draw_indexed(lvl.index_count);
            ++stats_.draw_calls;
            stats_.triangles += lvl.index_count / 3;
        } else {
            cmd->bind_vertex_buffer(mesh.dynamic.empty() ? mesh.vertices : mesh.dynamic[slot]);
            cmd->bind_index_buffer(mesh.indices);
            cmd->draw_indexed(mesh.index_count);
            ++stats_.draw_calls;
            stats_.triangles += mesh.index_count / 3;
        }
    };
    // Depth-only render of the shadow casters accepted by `include`, with `light_view_proj` from `constants`.
    auto depth_pass = [&](rhi::TextureHandle target, const rhi::ResourceBinding& constants, auto&& include,
                          bool only_non_tlas_vgeo = false) {
        rhi::RenderPassDesc pass;
        pass.back_buffer = false;
        pass.depth = target;
        cmd->begin_render_pass(pass);
        cmd->bind_pipeline(shadow_pipeline_);
        cmd->bind_resources({&constants, 1});
        for (const WorldDrawItem& item : items) {
            if (!valid_vgeo(item) && item.casts_shadow && !item.material.valid() && !item.dissolve_clip && include(item)) {
                draw_mesh(item);
            }
        }
        // Opaque VGEO slices in shadow/height maps use fast no-discard shadow_pipeline_.
        for (const WorldDrawItem& item : items) {
            if (!valid_vgeo(item) || !item.casts_shadow || item.dissolve_clip || !include(item)) continue;
            const GpuVGeo& vg = vgeos_[item.vgeo.id - 1];
            bool vb_bound = false;
            for (u32 si = 0; si < static_cast<u32>(vg.slices.size()); ++si) {
                if (!vgeo_slice_visible(item, si)) continue;
                const GpuVGeo::Slice& sl = vg.slices[si];
                if (!sl.rt_indices.valid() || sl.rt_index_count < 3) continue;
                if (only_non_tlas_vgeo && vgeo_slice_in_tlas(item, sl)) continue;
                const MaterialId mid = vgeo_slice_material(item, sl);
                const bool skip_opaque_shadow = mid.valid() && mid.id <= materials_.size() &&
                                                (materials_[mid.id - 1].alpha_cutoff > 0.0f || materials_[mid.id - 1].alpha_blend);
                if (skip_opaque_shadow) continue;
                if (!vb_bound) {
                    cmd->bind_vertex_buffer(vg.vertices);
                    const ObjectPush push = make_procedural_push(item.transform);
                    cmd->push_constants(&push, sizeof(push));
                    vb_bound = true;
                }
                cmd->bind_index_buffer(sl.rt_indices);
                cmd->draw_indexed(sl.rt_index_count);
                ++stats_.draw_calls;
                stats_.triangles += sl.rt_index_count / 3;
            }
        }
        bool asset_bound = false;
        for (const WorldDrawItem& item : items) {
            if (valid_vgeo(item) || !item.casts_shadow || (!valid_material(item) && !item.dissolve_clip) || !include(item)) {
                continue;
            }
            if (valid_material(item) && materials_[item.material.id - 1].alpha_blend) {
                continue;
            }
            if (!asset_bound) {
                cmd->bind_pipeline(asset_shadow_pipeline_);
                asset_bound = true;
            }
            const rhi::ResourceBinding res[] = {constants, {7, {}, valid_material(item) ? materials_[item.material.id - 1].base_color : white_srgb_}};
            cmd->bind_resources(res);
            draw_mesh(item);
        }
        // Alpha-tested & progressively dissolving VGEO slices in shadow/height maps.
        for (const WorldDrawItem& item : items) {
            if (!valid_vgeo(item) || !item.casts_shadow || !include(item)) continue;
            const GpuVGeo& vg = vgeos_[item.vgeo.id - 1];
            bool vb_bound = false;
            for (u32 si = 0; si < static_cast<u32>(vg.slices.size()); ++si) {
                if (!vgeo_slice_visible(item, si)) continue;
                const GpuVGeo::Slice& sl = vg.slices[si];
                if (!sl.rt_indices.valid() || sl.rt_index_count < 3) continue;
                if (only_non_tlas_vgeo && vgeo_slice_in_tlas(item, sl)) continue;
                const MaterialId mid = vgeo_slice_material(item, sl);
                const bool has_mat = (mid.valid() && mid.id <= materials_.size());
                if (has_mat && materials_[mid.id - 1].alpha_blend) continue;
                if (!item.dissolve_clip && (!has_mat || materials_[mid.id - 1].alpha_cutoff <= 0.0f)) continue;
                if (!asset_bound) {
                    cmd->bind_pipeline(asset_shadow_pipeline_);
                    asset_bound = true;
                }
                if (!vb_bound) {
                    cmd->bind_vertex_buffer(vg.vertices);
                    vb_bound = true;
                }
                if (has_mat) {
                    const PbrMaterial& m = materials_[mid.id - 1];
                    const rhi::ResourceBinding res[] = {constants, {7, {}, m.base_color}};
                    cmd->bind_resources(res);
                    const ObjectPush push = make_object_push(item, m);
                    cmd->push_constants(&push, sizeof(push));
                } else {
                    const rhi::ResourceBinding res[] = {constants, {7, {}, white_srgb_}};
                    cmd->bind_resources(res);
                    ObjectPush push = make_procedural_push(item.transform);
                    if (item.dissolve_clip) push.material[3] = -1.001f;
                    cmd->push_constants(&push, sizeof(push));
                }
                cmd->bind_index_buffer(sl.rt_indices);
                cmd->draw_indexed(sl.rt_index_count);
                ++stats_.draw_calls;
                stats_.triangles += sl.rt_index_count / 3;
            }
        }
        cmd->end_render_pass();
    };
    // Temporal passes that reproject with nova_prev_clip() / nova_object_motion() read binding 51.
    auto uses_object_motion = [&](rhi::PipelineHandle pl) noexcept {
        if (pl == taa_pipeline_ || pl == motion_vec_pipeline_) return true;
        if (!use_rt) return false;
        const RtState& r = *rt_;
        return pl == r.shadow_trace || pl == r.gi_trace || pl == r.temporal_shadow || pl == r.temporal_gi ||
               pl == r.pt_temporal || pl == r.pt_temporal_gi || pl == r.temporal_refl || pl == r.pt_restir;
    };
    // ---- Per-object motion vectors over the final depth buffer (writes object_motion_ every frame).
    bool object_motion_written = false;
    auto velocity_pass = [&](rhi::TextureHandle depth) {
        object_motion_written = true;
        cmd->begin_pass_timer("object_motion");
        rhi::RenderPassDesc pass;
        pass.back_buffer = false;
        pass.color = object_motion_;
        pass.depth = depth;
        pass.load_depth = true;
        pass.clear.color[0] = pass.clear.color[1] = pass.clear.color[2] = pass.clear.color[3] = 0.0f;
        cmd->begin_render_pass(pass);
        const bool rt_vel = use_rt && rt_->velocity.valid();
        const rhi::PipelineHandle pipe = rt_vel ? rt_->velocity : velocity_pipeline_;
        u32 drawn = 0;
        if (motion_count_ > 0u && pipe.valid()) {
            cmd->bind_pipeline(pipe);
            std::vector<rhi::ResourceBinding> vel_res = {frame_res};
            append_water_resources(vel_res);
            cmd->bind_resources(vel_res);
            for (const VisibleDraw& vd : visible_draws) {
                if (vd.idx >= motion_slot_.size()) continue;
                const i32 ms = motion_slot_[vd.idx];
                if (ms < 0) continue;
                const WorldDrawItem& item = items[vd.idx];
                if (valid_vgeo(item) || item.mesh.id == 0 || item.mesh.id > meshes_.size()) continue;
                if (valid_material(item)) {
                    const PbrMaterial& pm = materials_[item.material.id - 1];
                    if (is_forward_blend(pm) || pm.alpha_cutoff > 0.0f) continue; // opaque surfaces only
                }
                const GpuMesh& mesh = meshes_[item.mesh.id - 1];
                const Mat4& pv = motion_prev_[static_cast<usize>(ms)];
                u64 prev_vb = 0;
                if (motion_deform_[static_cast<usize>(ms)] != 0u && rt_vel && !mesh.dynamic.empty()) {
                    const usize n = mesh.dynamic.size();
                    const usize prev_slot = (frame_slot + n - 1u) % n;
                    if (mesh.slot_version[prev_slot] == mesh.prev_frame_version) {
                        prev_vb = device_.buffer_address(mesh.dynamic[prev_slot]);
                    }
                }
                const bool rigid_moved = std::memcmp(&pv, &item.transform, sizeof(Mat4)) != 0;
                if (!rigid_moved && prev_vb == 0u) continue; // nothing this pipeline can express
                ObjectPush push{};
                push.model = item.transform;
                const f32 cols[12] = {pv.m[0][0], pv.m[0][1], pv.m[0][2], pv.m[1][0], pv.m[1][1], pv.m[1][2],
                                      pv.m[2][0], pv.m[2][1], pv.m[2][2], pv.m[3][0], pv.m[3][1], pv.m[3][2]};
                std::memcpy(push.base_color, cols, sizeof(f32) * 4);
                std::memcpy(push.material, cols + 4, sizeof(f32) * 4);
                std::memcpy(push.emissive, cols + 8, sizeof(f32) * 4);
                push.uv_xform[0] = std::bit_cast<f32>(static_cast<u32>(prev_vb & 0xFFFFFFFFull));
                push.uv_xform[1] = std::bit_cast<f32>(static_cast<u32>(prev_vb >> 32));
                cmd->push_constants(&push, sizeof(push));
                if (vd.lod >= 0 && static_cast<usize>(vd.lod) < mesh.lods.size() && mesh.dynamic.empty()) {
                    const GpuMesh::LodLevel& lvl = mesh.lods[static_cast<usize>(vd.lod)];
                    cmd->bind_vertex_buffer(lvl.vertices);
                    cmd->bind_index_buffer(lvl.indices);
                    cmd->draw_indexed(lvl.index_count);
                } else {
                    cmd->bind_vertex_buffer(mesh.dynamic.empty() ? mesh.vertices : mesh.dynamic[frame_slot]);
                    cmd->bind_index_buffer(mesh.indices);
                    cmd->draw_indexed(mesh.index_count);
                }
                ++drawn;
            }
        }
        cmd->end_render_pass();
        cmd->end_pass_timer();
        stats_.motion_objects = drawn;
    };
    auto fullscreen_pass_span = [&](rhi::TextureHandle target, rhi::PipelineHandle pipeline,
                                    std::span<const rhi::ResourceBinding> textures, bool load_color = false) {
        rhi::RenderPassDesc pass;
        pass.back_buffer = !target.valid();
        pass.color = target;
        pass.load_color = load_color;
        pass.default_depth = false;
        cmd->begin_render_pass(pass);
        cmd->bind_pipeline(pipeline);
        std::array<rhi::ResourceBinding, 40> res{};
        usize count = 0;
        res[count++] = frame_res;
        if (uses_object_motion(pipeline)) {
            res[count++] = {51, {}, object_motion_};
        }
        for (const rhi::ResourceBinding& b : textures) {
            NOVA_ASSERT(count < res.size(), "fullscreen_pass exceeded binding capacity (40)");
            if (count < res.size()) {
                res[count++] = b;
            }
        }
        cmd->bind_resources({res.data(), count});
        cmd->draw(3);
        cmd->end_render_pass();
    };
    auto fullscreen_pass = [&](rhi::TextureHandle target, rhi::PipelineHandle pipeline,
                               std::initializer_list<rhi::ResourceBinding> textures) {
        fullscreen_pass_span(target, pipeline, {textures.begin(), textures.size()}, false);
    };

    auto fullscreen_pass_load = [&](rhi::TextureHandle target, rhi::PipelineHandle pipeline,
                                    std::initializer_list<rhi::ResourceBinding> textures) {
        fullscreen_pass_span(target, pipeline, {textures.begin(), textures.size()}, true);
    };

    struct GpuScope {
        rhi::CommandList* c;
        GpuScope(rhi::CommandList* cmd_list, const char* name) : c(cmd_list) { c->begin_pass_timer(name); }
        ~GpuScope() { c->end_pass_timer(); }
    };

