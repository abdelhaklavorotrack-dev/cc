    // ---- WP1: Frustum-Gated GPU Ocean FFT + Shallow Water (0.00 ms when no procedural water mesh is visible!)
    if ((settings.gpu_ocean_enabled && ocean_gpu_.ready) || (settings.gpu_swe_enabled && swe_gpu_.ready)) {
        bool any_visible_water = false;
        for (const VisibleDraw& vd : visible_draws) {
            if (!items[vd.idx].material.valid()) {
                any_visible_water = true;
                break;
            }
        }
        if (any_visible_water) {
            if (settings.gpu_ocean_enabled && ocean_gpu_.ready) {
                dispatch_ocean_gpu(cmd, settings, water_t, water_dt);
            }
            if (settings.gpu_swe_enabled && swe_gpu_.ready) {
                dispatch_swe_gpu(cmd, settings, water_t, water_dt);
            }
        }
    }

    // ---- GPU cloth: simulate + write positions / normals straight into the cloth mesh's vertex buffer for this slot
    if (cloth_gpu_.ready && cloth_gpu_.frame_pending) {
        dispatch_cloth_gpu(cmd, frame_slot);
        cloth_gpu_.frame_pending = false;
    }

    // ---- Real-Time 3D Navier-Stokes Volumetric Explosion Fluid Compute Solver (0.00ms when inactive or in AAA mode!)
    if (exp_gpu_.ready && exp_gpu_.frame_active && !exp_gpu_.look.use_aaa_procedural) {
        dispatch_explosion_gpu(cmd, frame_slot);
    }

    // ---- 0. contact-AO height map (static level: captured once, per-slot uniform buffer avoids CPU/GPU race)
    if (height_dirty_) {
        GpuScope s(cmd, "height_ao");
        FrameData hd = fd;
        hd.light_view_proj = fd.height_view_proj;
        const rhi::BufferHandle hbuf = height_frame_buffers_[slot];
        device_.update_buffer(hbuf, &hd, sizeof(hd));
        depth_pass(height_map_, {0, hbuf, {}}, [](const WorldDrawItem&) { return true; });
        height_dirty_ = false;
    }

    // ---- 0.5. NOVA Unified Hillaire 2020 + Pure-Sky Atmosphere LUTs + Live 360 SkyLight IBL + Depth-Gated Temporal Clouds!
    u32 cloud_out_idx = cloud_hist_valid_ ? ((cloud_frame_ - 1u) & 1u) : 0u;
    auto render_volumetric_clouds = [&](rhi::TextureHandle depth_gate_tex) {
        const bool need_clouds = !cloud_hist_valid_ || (fd.hdri_params[0] <= 1e-4f && fd.atmo_params[3] > 0.01f);
        if (!need_clouds) {
            return;
        }
        GpuScope s(cmd, "sky_clouds");
        const u32 cloud_cur = cloud_frame_ & 1u;
        const u32 cloud_prev = cloud_cur ^ 1u;
        fullscreen_pass(cloud_raw_, cloud_render_pipeline_,
                        {{3, {}, depth_gate_tex},
                         {23, {}, cloud_vol_lut_},
                         {24, {}, cloud_detail_lut_},
                         {25, {}, sky_trans_lut_},
                         {27, {}, sky_view_lut_},
                         {28, {}, sky_ibl_lut_}});
        fullscreen_pass(cloud_hist_[cloud_cur], cloud_temporal_pipeline_,
                        {{29, {}, cloud_raw_},
                         {30, {}, cloud_hist_valid_ ? cloud_hist_[cloud_prev] : cloud_raw_}});
        cloud_out_idx = cloud_cur;
        cloud_hist_valid_ = true;
        ++cloud_frame_;
    };
    {
        const Vec3 cur_atmo{fd.atmo_params[0], fd.atmo_params[1], fd.atmo_params[2]};
        const bool need_static_luts = !sky_static_luts_baked_ ||
            std::abs(cur_atmo.x - last_atmo_luts_.x) > 1e-4f ||
            std::abs(cur_atmo.y - last_atmo_luts_.y) > 1e-4f ||
            std::abs(cur_atmo.z - last_atmo_luts_.z) > 1e-4f;
        const rhi::TextureHandle hdri_tex = hdri_env_tex_.valid() ? hdri_env_tex_ : white_linear_;
        u64 sky_dyn_hash = 14695981039346656037ull;
        hash_bytes(sky_dyn_hash, fd.sun_dir, sizeof(fd.sun_dir));
        hash_bytes(sky_dyn_hash, fd.sun_color, sizeof(fd.sun_color));
        hash_bytes(sky_dyn_hash, fd.sky_zenith, sizeof(fd.sky_zenith));
        hash_bytes(sky_dyn_hash, fd.sky_horizon, sizeof(fd.sky_horizon));
        hash_bytes(sky_dyn_hash, fd.ground_color, sizeof(fd.ground_color));
        hash_bytes(sky_dyn_hash, fd.atmo_params, sizeof(fd.atmo_params));
        hash_bytes(sky_dyn_hash, fd.hdri_params, sizeof(fd.hdri_params));
        hash_bytes(sky_dyn_hash, &fd.aa_params[3], sizeof(f32));
        hash_bytes(sky_dyn_hash, &hdri_tex.id, sizeof(hdri_tex.id));
        const i32 cam_alt_m = static_cast<i32>(std::round(fd.camera_pos[1]));
        hash_bytes(sky_dyn_hash, &cam_alt_m, sizeof(cam_alt_m));
        if (!light_gpu_scratch_.empty()) {
            hash_bytes(sky_dyn_hash, light_gpu_scratch_.data(),
                       std::min<usize>(light_gpu_scratch_.size(), 16u) * sizeof(LightGpu));
        }
        if (sky_dyn_hash == 0) sky_dyn_hash = 1;
        const bool need_dyn_luts = need_static_luts || (sky_dyn_hash != sky_dynamic_luts_hash_);
        if (need_static_luts || need_dyn_luts) {
            GpuScope s(cmd, "sky_atmo_luts");
            if (need_static_luts) {
                fullscreen_pass(sky_trans_lut_, sky_trans_lut_pipeline_, {});
                fullscreen_pass(sky_ms_lut_, sky_ms_lut_pipeline_, {{25, {}, sky_trans_lut_}});
                sky_static_luts_baked_ = true;
                last_atmo_luts_ = cur_atmo;
            }
            if (need_dyn_luts) {
                fullscreen_pass(sky_view_lut_, sky_view_lut_pipeline_,
                                {{25, {}, sky_trans_lut_}, {26, {}, sky_ms_lut_}, {32, {}, hdri_tex}});
                fullscreen_pass(sky_ibl_lut_, sky_ibl_lut_pipeline_,
                                {{24, {}, cloud_detail_lut_}, {25, {}, sky_trans_lut_}, {27, {}, sky_view_lut_}});
                fullscreen_pass(env_spec_lut_, env_spec_lut_pipeline_,
                                {lights_res, {24, {}, cloud_detail_lut_}, {25, {}, sky_trans_lut_}, {27, {}, sky_view_lut_}, {32, {}, hdri_tex}});
                sky_dynamic_luts_hash_ = sky_dyn_hash;
                if (fd.hdri_params[0] > 1e-4f || fd.atmo_params[3] <= 0.01f) {
                    cloud_hist_valid_ = false; // flush old cloud buffer when switching to HDRI / Studio / Neutral
                }
            }
        }
        // In Raster mode (no RT depth prepass), run volumetric clouds now with white_linear_ (depth=1.0).
        // In Hardware RT mode, volumetric clouds run immediately after rt_prepass using rt.depth[cur] for Depth-Gated Sky Culling!
        if (!use_rt) {
            render_volumetric_clouds(white_linear_);
        }
    }

    // ---- 1. PRISM-VSM 4K sun shadow map (raster fallback OR active Secondary Full-World Viewport!).
    // Hash-cached via shadow_hash_ so static frames cost 0.00 ms even when Dual 3D Secondary View is active!
    if (!use_rt || (sec_pending_ && sec_desc_.shading != ViewportShading::Wireframe)) {
        u64 sh = 14695981039346656037ull;
        hash_bytes(sh, &fd.light_view_proj, sizeof(fd.light_view_proj));
        hash_bytes(sh, &fd.dissolve_plane, sizeof(fd.dissolve_plane));
        hash_bytes(sh, &fd.dissolve_params, sizeof(fd.dissolve_params));
        for (const WorldDrawItem& item : items) {
            if (!item.casts_shadow) continue;
            if (valid_vgeo(item)) {
                hash_bytes(sh, &item.vgeo.id, sizeof(item.vgeo.id));
                hash_bytes(sh, &item.vgeo_slice_mask, sizeof(item.vgeo_slice_mask));
                hash_bytes(sh, &item.transform, sizeof(item.transform));
                hash_bytes(sh, &item.material.id, sizeof(item.material.id));
                continue;
            }
            if (item.mesh.id == 0 || item.mesh.id > meshes_.size()) {
                continue;
            }
            const GpuMesh& gm = meshes_[item.mesh.id - 1];
            hash_bytes(sh, &item.mesh.id, sizeof(item.mesh.id));
            hash_bytes(sh, &gm.version, sizeof(gm.version));
            hash_bytes(sh, &item.transform, sizeof(item.transform));
            if (valid_material(item)) {
                const PbrMaterial& m = materials_[item.material.id - 1];
                hash_bytes(sh, &m.alpha_cutoff, sizeof(m.alpha_cutoff));
                hash_bytes(sh, &m.base_color.id, sizeof(m.base_color.id));
            }
        }
        if (sh == 0) sh = 1;
        if (sh != shadow_hash_) {
            GpuScope s(cmd, "shadow_4k");
            depth_pass(shadow_map_, frame_res, [](const WorldDrawItem&) { return true; }, false);
            shadow_hash_ = sh;
            stats_.shadow_cached = false;
        } else {
            stats_.shadow_cached = true;
        }
    } else {
        stats_.shadow_cached = true;
    }

    const u32 depth_cur = (use_taa ? taa_frame_ : frame_counter_) & 1u;
    const u32 depth_prev = depth_cur ^ 1u;
    u32 rt_cur = 0;
    u32 rt_prev = 0;
    bool vgeo_hzb_active = false;
    i32 vgeo_sw_batch_idx = -1;
    // ---- 1.5 NOVA Lumina RT: TLAS, prepass, shadow/AO + GI rays, temporal accumulation, denoise
    if (use_rt) {
        RtState& rt = *rt_;
        const u32 cur = rt.frame & 1u;
        const u32 prev = cur ^ 1u;
        rt_cur = cur;
        rt_prev = prev;
        const rhi::TlasHandle tlas = rt.tlas[frame_slot];
        const rhi::BufferHandle instances = rt.instances[frame_slot];
        stats_.ray_traced = true;
        stats_.rt_instances = static_cast<u32>(rt.tlas_scratch.size());
        // Rebuild/refit ONLY dynamic BLASes actually present in the TLAS this frame (skips non-shadow viewmodels etc.).
        bool any_dyn_blas_rebuilt = false;
        for (const WorldDrawItem& item : items) {
            if (!in_tlas(item)) continue;
            GpuMesh& m = meshes_[item.mesh.id - 1];
            if (!m.dynamic.empty() && !m.gpu_owned && frame_slot < m.dyn_blas.size() &&
                m.dyn_blas[frame_slot].valid() && m.dyn_blas_version[frame_slot] != m.version) {
                if (!any_dyn_blas_rebuilt) {
                    cmd->begin_pass_timer("rt_dyn_blas");
                    any_dyn_blas_rebuilt = true;
                }
                // Fast in-place BVH refit (UPDATE_KHR) for small skinned/deforming meshes;
                // large exploding particle/grain clouds (>32k verts) always use a clean FAST_BUILD_KHR
                // to avoid RTX BVH AABB blowup and VUID-03566 degenerate-to-active update hangs.
                const bool do_refit = (m.vertex_count <= 32768u) && ((m.dyn_blas_refits[frame_slot] & 63u) != 0u);
                cmd->rebuild_blas(m.dyn_blas[frame_slot], m.dynamic[frame_slot], m.vertex_count, sizeof(Vertex),
                                  m.indices, m.index_count, /*update=*/do_refit);
                m.dyn_blas_version[frame_slot] = m.version;
                ++m.dyn_blas_refits[frame_slot];
            }
        }
        if (any_dyn_blas_rebuilt) {
            cmd->end_pass_timer();
        }
        // The slot's TLAS + instance table were last used two frames ago (fenced by begin_frame).
        if (tlas_hash != rt.tlas_hash[frame_slot] || any_dyn_blas_rebuilt) {
            GpuScope s(cmd, "rt_tlas");
            if (!rt.gpu_scratch.empty()) {
                device_.update_buffer(instances, rt.gpu_scratch.data(), rt.gpu_scratch.size() * sizeof(RtInstanceGpu));
            }
            cmd->build_tlas(tlas, rt.tlas_scratch);
            rt.tlas_hash[frame_slot] = tlas_hash;
            stats_.tlas_rebuilt = true;
        }

        if (!use_pt && (hybrid_shadows || !rt.dyn_shadow_written)) {
            // Hash-cache non-TLAS shadow casters so static alpha-tested city geometry isn't
            // re-rasterized into a 4K shadow map every single frame!
            u64 dsh = 14695981039346656037ull;
            hash_bytes(dsh, &fd.light_view_proj, sizeof(fd.light_view_proj));
            hash_bytes(dsh, &fd.dissolve_plane, sizeof(fd.dissolve_plane));
            hash_bytes(dsh, &fd.dissolve_params, sizeof(fd.dissolve_params));
            for (const WorldDrawItem& item : items) {
                if (!item.casts_shadow) continue;
                if (valid_vgeo(item)) {
                    const GpuVGeo& vg = vgeos_[item.vgeo.id - 1];
                    for (u32 si = 0; si < static_cast<u32>(vg.slices.size()); ++si) {
                        if (!vgeo_slice_visible(item, si)) continue;
                        const GpuVGeo::Slice& sl = vg.slices[si];
                        if (!sl.rt_indices.valid() || sl.rt_index_count < 3 || vgeo_slice_in_tlas(item, sl)) continue;
                        const MaterialId mid = vgeo_slice_material(item, sl);
                        hash_bytes(dsh, &item.vgeo.id, sizeof(item.vgeo.id));
                        hash_bytes(dsh, &si, sizeof(si));
                        hash_bytes(dsh, &mid.id, sizeof(mid.id));
                        hash_bytes(dsh, &item.transform, sizeof(item.transform));
                    }
                    continue;
                }
                if (item.mesh.id == 0 || item.mesh.id > meshes_.size() || in_tlas(item)) {
                    continue;
                }
                const GpuMesh& gm = meshes_[item.mesh.id - 1];
                hash_bytes(dsh, &item.mesh.id, sizeof(item.mesh.id));
                hash_bytes(dsh, &gm.version, sizeof(gm.version));
                hash_bytes(dsh, &item.transform, sizeof(item.transform));
                if (valid_material(item)) {
                    const PbrMaterial& m = materials_[item.material.id - 1];
                    hash_bytes(dsh, &m.alpha_cutoff, sizeof(m.alpha_cutoff));
                    hash_bytes(dsh, &m.base_color.id, sizeof(m.base_color.id));
                }
            }
            if (dsh == 0) dsh = 1;
            if (!rt.dyn_shadow_written || dsh != rt.dyn_shadow_hash) {
                GpuScope s(cmd, "rt_dyn_shadow");
                depth_pass(rt.dyn_shadow_map, frame_res, [&](const WorldDrawItem& item) { return !in_tlas(item); }, true);
                rt.dyn_shadow_hash = dsh;
                rt.dyn_shadow_written = true;
            }
        }

        const bool hzb_env_on = (std::getenv("NOVA_NO_HZB") == nullptr);
        const bool sw_env_on = (std::getenv("NOVA_NO_SW_RASTER") == nullptr);
        const bool has_vgeo_ms = vgeo_mesh_ready_ && !vgeo_batches_scratch_.empty() &&
                                 slot < vgeo_instance_ssbos_.size() && vgeo_instance_ssbos_[slot].valid();
        vgeo_hzb_active = has_vgeo_ms && hzb_ready_ && hzb_valid_ && rt.history_valid && hzb_env_on;
        const rhi::TextureHandle hzb_prev_b = vgeo_hzb_active ? hzb_tex_[prev] : white_linear_;
        const rhi::BufferHandle hzb_p1_ubo = vgeo_hzb_ubos_[vgeo_hzb_active ? 1u : 0u];
        const rhi::BufferHandle hzb_p1_sw_ubo = vgeo_hzb_sw_ubos_[vgeo_hzb_active ? 1u : 0u];

        // Phase 5: Pick primary opaque Mega-Batch for Hybrid HW + GPU Software Micro-Triangle Rasterizer!
        if (has_vgeo_ms && vgeo_sw_ready_ && sw_env_on && rt.vis_asset.valid() &&
            ensure_vis_buffer(rt.extent.width, rt.extent.height)) {
            u32 best_insts = 0;
            for (usize bi = 0; bi < vgeo_batches_scratch_.size(); ++bi) {
                const VGeoMegaBatch& mb = vgeo_batches_scratch_[bi];
                if (!mb.alpha_tested && mb.instance_count > best_insts) {
                    best_insts = mb.instance_count;
                    vgeo_sw_batch_idx = static_cast<i32>(bi);
                }
            }
        }
        if (vgeo_sw_batch_idx >= 0) {
            GpuScope s(cmd, "vgeo_sw_raster");
            const VGeoMegaBatch& sb = vgeo_batches_scratch_[static_cast<usize>(vgeo_sw_batch_idx)];
            const GpuVGeo& svg = vgeos_[sb.vgeo_idx];
            struct SwPush {
                u32 dims[4];   // W, H, max_queue, hzb_mode
                u32 batch[4];  // base_inst, inst_cnt, hzb_w, hzb_h
                f32 params[4]; // sw_px_thresh, max_mip, 0, 0
            };
            SwPush sp{};
            sp.dims[0] = rt.extent.width;
            sp.dims[1] = rt.extent.height;
            sp.dims[2] = 262144u;
            sp.dims[3] = vgeo_hzb_active ? 1u : 0u;
            sp.batch[0] = sb.base_instance;
            sp.batch[1] = sb.instance_count;
            sp.batch[2] = 512u;
            sp.batch[3] = 256u;
            sp.params[0] = 14.0f; // Keep close-up high-poly hero clusters on watertight HW VK_EXT_mesh_shader!
            sp.params[1] = 8.0f;

            // 1. Clear 64-bit Visibility Buffer + reset indirect dispatch counter
            cmd->bind_pipeline(sw_clear_pipe_);
            const std::array<rhi::ResourceBinding, 2> r_clr = {{{4, vis_buf_, {}}, {6, sw_indirect_buf_, {}}}};
            cmd->bind_resources(r_clr);
            cmd->push_constants(&sp, sizeof(sp));
            cmd->dispatch((rt.extent.width + 7u) / 8u, (rt.extent.height + 7u) / 8u, 1u);
            cmd->compute_barrier();

            // 2. Classify micro-clusters (<= 40px diameter) into SW queue + increment indirect count
            cmd->bind_pipeline(sw_classify_pipe_);
            const std::array<rhi::ResourceBinding, 5> r_cls = {{{0, svg.gpu_clusters, {}},
                                                                {3, vgeo_instance_ssbos_[slot], {}},
                                                                {5, sw_queue_buf_, {}},
                                                                {6, sw_indirect_buf_, {}},
                                                                {7, {}, hzb_prev_b}}};
            cmd->bind_resources(r_cls);
            const u32 groups_x = (sb.cluster_count + 31u) / 32u;
            for (u32 off = 0; off < sb.instance_count; off += 65535u) {
                const u32 chunk = std::min(65535u, sb.instance_count - off);
                sp.batch[0] = sb.base_instance + off;
                sp.batch[1] = chunk;
                cmd->push_constants(&sp, sizeof(sp));
                cmd->dispatch(groups_x, chunk, 1u);
            }
            cmd->compute_barrier();

            // 3. GPU-Driven Indirect Compute Software Rasterization (128 threads/micro-cluster, zero CPU readback!)
            cmd->bind_pipeline(sw_raster_pipe_);
            const std::array<rhi::ResourceBinding, 6> r_ras = {{{0, svg.gpu_clusters, {}},
                                                                {1, svg.gpu_compact_verts, {}},
                                                                {2, svg.gpu_compact_tris, {}},
                                                                {3, vgeo_instance_ssbos_[slot], {}},
                                                                {4, vis_buf_, {}},
                                                                {5, sw_queue_buf_, {}}}};
            cmd->bind_resources(r_ras);
            cmd->push_constants(&sp, sizeof(sp));
            cmd->dispatch_indirect(sw_indirect_buf_, 0);
            cmd->compute_barrier();
        }
        {
            GpuScope s(cmd, "rt_prepass");
            rhi::RenderPassDesc pass;
            pass.back_buffer = false;
            pass.color = rt.normal;
            pass.depth = rt.depth[cur];
            pass.clear.color[3] = 0.0f;
            cmd->begin_render_pass(pass);
            // Opaque geometry without normal maps (procedural + flat-normal assets): NO discard -> full hardware Early-Z!
            std::vector<rhi::ResourceBinding> pre_res = {frame_res};
            append_water_resources(pre_res);
            for (bool two_sided : {false, true}) {
                cmd->bind_pipeline(two_sided ? rt.prepass_two_sided : rt.prepass);
                cmd->bind_resources(pre_res);
                for (const VisibleDraw& vd : visible_draws) {
                    const WorldDrawItem& item = items[vd.idx];
                    if (item.two_sided != two_sided) continue;
                    if (valid_material(item)) {
                        const PbrMaterial& pm = materials_[item.material.id - 1];
                        if (is_forward_blend(pm) || pm.alpha_cutoff > 0.0f || item.dissolve_clip || pm.normal.id != flat_normal_.id) {
                            continue;
                        }
                    }
                    draw_mesh(item, vd.lod);
                }
            }
            // Opaque normal-mapped assets & opaque VGEO slices: NO discard (Early-Z intact!) + writes exact 4K normal maps into rt_normal!
            std::vector<rhi::ResourceBinding> pre_norm_res = {frame_res, {9, {}, flat_normal_}};
            append_water_resources(pre_norm_res);
            for (bool two_sided : {false, true}) {
                bool bound = false;
                for (const VisibleDraw& vd : visible_draws) {
                    const WorldDrawItem& item = items[vd.idx];
                    if (!valid_material(item) || item.two_sided != two_sided) continue;
                    const PbrMaterial& pm = materials_[item.material.id - 1];
                    if (is_forward_blend(pm) || pm.alpha_cutoff > 0.0f || item.dissolve_clip || !pm.normal.valid() || pm.normal.id == flat_normal_.id) {
                        continue;
                    }
                    if (!bound) {
                        cmd->bind_pipeline(two_sided ? rt.prepass_asset_opaque_two_sided : rt.prepass_asset_opaque);
                        bound = true;
                    }
                    pre_norm_res[1] = {9, {}, pm.normal};
                    cmd->bind_resources(pre_norm_res);
                    draw_mesh(item, vd.lod);
                }
                // Phase 4: Mega-Instance GPU Mesh Shader Batches (up to 65,535 instances in ONE draw_mesh_tasks call!)
                if (has_vgeo_ms) {
                    bool mesh_bound = false;
                    std::vector<rhi::ResourceBinding> pre_mesh_res;
                    for (usize mbi = 0; mbi < vgeo_batches_scratch_.size(); ++mbi) {
                        const VGeoMegaBatch& mb = vgeo_batches_scratch_[mbi];
                        if (mb.alpha_tested || mb.two_sided != two_sided) continue;
                        const GpuVGeo& vg = vgeos_[mb.vgeo_idx];
                        const PbrMaterial& m = materials_[mb.material.id - 1];
                        ObjectPush push = make_object_push(items[mb.sample_item_idx], m);
                        if (!mesh_bound) {
                            cmd->bind_pipeline(two_sided ? rt.mesh_prepass_opaque_2s : rt.mesh_prepass_opaque);
                            mesh_bound = true;
                            bound = false;
                        }
                        pre_mesh_res = pre_norm_res;
                        pre_mesh_res[1] = {9, {}, m.normal};
                        pre_mesh_res.push_back({43, vg.gpu_clusters, {}});
                        pre_mesh_res.push_back({44, vg.gpu_compact_verts, {}});
                        pre_mesh_res.push_back({45, vg.gpu_compact_tris, {}});
                        pre_mesh_res.push_back({46, vgeo_instance_ssbos_[slot], {}});
                        pre_mesh_res.push_back({47, {}, hzb_prev_b});
                        pre_mesh_res.push_back({48, {}, white_linear_});
                        pre_mesh_res.push_back({49, (static_cast<i32>(mbi) == vgeo_sw_batch_idx) ? hzb_p1_sw_ubo : hzb_p1_ubo, {}});
                        cmd->bind_resources(pre_mesh_res);
                        const u32 groups_x = (mb.cluster_count + 31u) / 32u;
                        for (u32 off = 0; off < mb.instance_count; off += 65535u) {
                            const u32 chunk = std::min(65535u, mb.instance_count - off);
                            const u32 binfo[4] = {mb.base_instance + off, chunk, mb.cluster_offset, mb.cluster_count};
                            std::memcpy(static_cast<void*>(&push.model), binfo, sizeof(binfo));
                            cmd->push_constants(&push, sizeof(push));
                            cmd->draw_mesh_tasks(groups_x, chunk, 1u);
                            ++stats_.draw_calls;
                        }
                    }
                }
                for (const PreparedVGeo& pv : prepared_vgeos) {
                    const WorldDrawItem& item = items[pv.item_idx];
                    const GpuVGeo& vg = vgeos_[pv.vgeo_idx];
                    bool vb_bound = false;
                    for (u32 sri = pv.slice_begin; sri < pv.slice_end; ++sri) {
                        const VGeoSliceRange& sr = vgeo_slices_scratch_[sri];
                        if (sr.alpha_tested || sr.alpha_blend || sr.two_sided != two_sided || sr.cmd_count == 0) continue;
                        const MaterialId mid = vgeo_slice_material(item, vg.slices[sr.slice_idx]);
                        if (!mid.valid() || mid.id > materials_.size()) continue;
                        const PbrMaterial& m = materials_[mid.id - 1];
                        const ObjectPush push = make_object_push(item, m);
                        if (!bound) {
                            cmd->bind_pipeline(two_sided ? rt.prepass_asset_opaque_two_sided : rt.prepass_asset_opaque);
                            bound = true;
                        }
                        if (!vb_bound) {
                            cmd->bind_vertex_buffer(vg.vertices);
                            cmd->bind_index_buffer(vg.indices);
                            vb_bound = true;
                        }
                        pre_norm_res[1] = {9, {}, m.normal};
                        cmd->bind_resources(pre_norm_res);
                        cmd->push_constants(&push, sizeof(push));
                        cmd->draw_indexed_indirect(
                            vgeo_indirect_buffers_[slot],
                            static_cast<usize>(sr.cmd_offset) * sizeof(rhi::DrawIndexedIndirectCommand), sr.cmd_count);
                        ++stats_.draw_calls;
                        stats_.triangles += sr.triangles;
                    }
                }
            }
            // Alpha-tested assets only (foliage, fences): bind base_color for cutout + normal for 4K RT reflections.
            std::vector<rhi::ResourceBinding> pre_alpha_res = {frame_res, {7, {}, white_srgb_}, {9, {}, flat_normal_}};
            append_water_resources(pre_alpha_res);
            for (bool two_sided : {false, true}) {
                bool bound = false;
                for (const VisibleDraw& vd : visible_draws) {
                    const WorldDrawItem& item = items[vd.idx];
                    if (!valid_material(item) || item.two_sided != two_sided) {
                        continue;
                    }
                    const PbrMaterial& pm = materials_[item.material.id - 1];
                    if (is_forward_blend(pm) || (pm.alpha_cutoff <= 0.0f && !item.dissolve_clip)) {
                        continue;
                    }
                    if (!bound) {
                        cmd->bind_pipeline(two_sided ? rt.prepass_asset_two_sided : rt.prepass_asset);
                        bound = true;
                    }
                    pre_alpha_res[1] = {7, {}, pm.base_color};
                    pre_alpha_res[2] = {9, {}, pm.normal};
                    cmd->bind_resources(pre_alpha_res);
                    draw_mesh(item, vd.lod);
                }
                if (has_vgeo_ms) {
                    bool mesh_bound = false;
                    std::vector<rhi::ResourceBinding> pre_alpha_mesh_res;
                    for (const VGeoMegaBatch& mb : vgeo_batches_scratch_) {
                        if (!mb.alpha_tested || mb.two_sided != two_sided) continue;
                        const GpuVGeo& vg = vgeos_[mb.vgeo_idx];
                        const PbrMaterial& m = materials_[mb.material.id - 1];
                        ObjectPush push = make_object_push(items[mb.sample_item_idx], m);
                        if (!mesh_bound) {
                            cmd->bind_pipeline(two_sided ? rt.mesh_prepass_alpha_2s : rt.mesh_prepass_alpha);
                            mesh_bound = true;
                            bound = false;
                        }
                        pre_alpha_mesh_res = pre_alpha_res;
                        pre_alpha_mesh_res[1] = {7, {}, m.base_color};
                        pre_alpha_mesh_res[2] = {9, {}, m.normal};
                        pre_alpha_mesh_res.push_back({43, vg.gpu_clusters, {}});
                        pre_alpha_mesh_res.push_back({44, vg.gpu_compact_verts, {}});
                        pre_alpha_mesh_res.push_back({45, vg.gpu_compact_tris, {}});
                        pre_alpha_mesh_res.push_back({46, vgeo_instance_ssbos_[slot], {}});
                        pre_alpha_mesh_res.push_back({47, {}, hzb_prev_b});
                        pre_alpha_mesh_res.push_back({48, {}, white_linear_});
                        pre_alpha_mesh_res.push_back({49, hzb_p1_ubo, {}});
                        cmd->bind_resources(pre_alpha_mesh_res);
                        const u32 groups_x = (mb.cluster_count + 31u) / 32u;
                        for (u32 off = 0; off < mb.instance_count; off += 65535u) {
                            const u32 chunk = std::min(65535u, mb.instance_count - off);
                            const u32 binfo[4] = {mb.base_instance + off, chunk, mb.cluster_offset, mb.cluster_count};
                            std::memcpy(static_cast<void*>(&push.model), binfo, sizeof(binfo));
                            cmd->push_constants(&push, sizeof(push));
                            cmd->draw_mesh_tasks(groups_x, chunk, 1u);
                            ++stats_.draw_calls;
                        }
                    }
                }
                for (const PreparedVGeo& pv : prepared_vgeos) {
                    const WorldDrawItem& item = items[pv.item_idx];
                    const GpuVGeo& vg = vgeos_[pv.vgeo_idx];
                    bool vb_bound = false;
                    for (u32 sri = pv.slice_begin; sri < pv.slice_end; ++sri) {
                        const VGeoSliceRange& sr = vgeo_slices_scratch_[sri];
                        if (!sr.alpha_tested || sr.alpha_blend || sr.two_sided != two_sided || sr.cmd_count == 0) continue;
                        const MaterialId mid = vgeo_slice_material(item, vg.slices[sr.slice_idx]);
                        if (!mid.valid() || mid.id > materials_.size()) continue;
                        const PbrMaterial& m = materials_[mid.id - 1];
                        const ObjectPush push = make_object_push(item, m);
                        if (!bound) {
                            cmd->bind_pipeline(two_sided ? rt.prepass_asset_two_sided : rt.prepass_asset);
                            bound = true;
                        }
                        if (!vb_bound) {
                            cmd->bind_vertex_buffer(vg.vertices);
                            cmd->bind_index_buffer(vg.indices);
                            vb_bound = true;
                        }
                        pre_alpha_res[1] = {7, {}, m.base_color};
                        pre_alpha_res[2] = {9, {}, m.normal};
                        cmd->bind_resources(pre_alpha_res);
                        cmd->push_constants(&push, sizeof(push));
                        cmd->draw_indexed_indirect(
                            vgeo_indirect_buffers_[slot],
                            static_cast<usize>(sr.cmd_offset) * sizeof(rhi::DrawIndexedIndirectCommand), sr.cmd_count);
                        ++stats_.draw_calls;
                        stats_.triangles += sr.triangles;
                    }
                }
            }
            // Phase 5: Resolve 64-bit SW Visibility Buffer into rt.normal + rt.depth[cur] (CompareOp::Less)!
            if (vgeo_sw_batch_idx >= 0) {
                const VGeoMegaBatch& sb = vgeo_batches_scratch_[static_cast<usize>(vgeo_sw_batch_idx)];
                const GpuVGeo& svg = vgeos_[sb.vgeo_idx];
                cmd->bind_pipeline(vis_prepass_pipe_);
                const std::array<rhi::ResourceBinding, 6> r_vp = {{{0, svg.gpu_clusters, {}},
                                                                   {1, svg.gpu_compact_verts, {}},
                                                                   {2, svg.gpu_compact_tris, {}},
                                                                   {3, vgeo_instance_ssbos_[slot], {}},
                                                                   {4, vis_buf_, {}},
                                                                   {5, sw_queue_buf_, {}}}};
                cmd->bind_resources(r_vp);
                const u32 vp_dims[4] = {rt.extent.width, rt.extent.height, 0u, 0u};
                cmd->push_constants(vp_dims, sizeof(vp_dims));
                cmd->draw(3, 0);
                ++stats_.draw_calls;
            }
            cmd->end_render_pass();
        }
        // NOVA Geometry Phase 3: Build Conservative HZB Depth Pyramid + Pass 2 Disocclusion Rescue (zero 1-frame popping!)
        if (has_vgeo_ms && hzb_ready_ && hzb_env_on) {
            {
                GpuScope s(cmd, "vgeo_hzb");
                build_hzb_pyramid(cmd, rt.depth[cur], rt.extent.width, rt.extent.height, hzb_tex_[cur]);
            }
            if (vgeo_hzb_active) {
                GpuScope s(cmd, "rt_prepass_hzb2");
                rhi::RenderPassDesc pass;
                pass.back_buffer = false;
                pass.color = rt.normal;
                pass.depth = rt.depth[cur];
                pass.load_color = true;
                pass.load_depth = true;
                cmd->begin_render_pass(pass);
                std::vector<rhi::ResourceBinding> p2_norm_res = {frame_res, {9, {}, flat_normal_}};
                append_water_resources(p2_norm_res);
                std::vector<rhi::ResourceBinding> p2_alpha_res = {frame_res, {7, {}, white_srgb_}, {9, {}, flat_normal_}};
                append_water_resources(p2_alpha_res);
                std::vector<rhi::ResourceBinding> p2_mesh_res;
                for (bool alpha_tested : {false, true}) {
                    for (bool two_sided : {false, true}) {
                        bool mesh_bound = false;
                        const rhi::PipelineHandle p2_pipe =
                            alpha_tested ? (two_sided ? rt.mesh_prepass_alpha_2s : rt.mesh_prepass_alpha)
                                         : (two_sided ? rt.mesh_prepass_opaque_2s : rt.mesh_prepass_opaque);
                        for (const VGeoMegaBatch& mb : vgeo_batches_scratch_) {
                            if (mb.alpha_tested != alpha_tested || mb.two_sided != two_sided) continue;
                            const GpuVGeo& vg = vgeos_[mb.vgeo_idx];
                            const PbrMaterial& m = materials_[mb.material.id - 1];
                            ObjectPush push = make_object_push(items[mb.sample_item_idx], m);
                            if (!mesh_bound) {
                                cmd->bind_pipeline(p2_pipe);
                                mesh_bound = true;
                            }
                            if (alpha_tested) {
                                p2_mesh_res = p2_alpha_res;
                                p2_mesh_res[1] = {7, {}, m.base_color};
                                p2_mesh_res[2] = {9, {}, m.normal};
                            } else {
                                p2_mesh_res = p2_norm_res;
                                p2_mesh_res[1] = {9, {}, m.normal};
                            }
                            p2_mesh_res.push_back({43, vg.gpu_clusters, {}});
                            p2_mesh_res.push_back({44, vg.gpu_compact_verts, {}});
                            p2_mesh_res.push_back({45, vg.gpu_compact_tris, {}});
                            p2_mesh_res.push_back({46, vgeo_instance_ssbos_[slot], {}});
                            p2_mesh_res.push_back({47, {}, hzb_tex_[prev]});
                            p2_mesh_res.push_back({48, {}, hzb_tex_[cur]});
                            p2_mesh_res.push_back({49, vgeo_hzb_ubos_[2], {}});
                            cmd->bind_resources(p2_mesh_res);
                            const u32 groups_x = (mb.cluster_count + 31u) / 32u;
                            for (u32 off = 0; off < mb.instance_count; off += 65535u) {
                                const u32 chunk = std::min(65535u, mb.instance_count - off);
                                const u32 binfo[4] = {mb.base_instance + off, chunk, mb.cluster_offset, mb.cluster_count};
                                std::memcpy(static_cast<void*>(&push.model), binfo, sizeof(binfo));
                                cmd->push_constants(&push, sizeof(push));
                                cmd->draw_mesh_tasks(groups_x, chunk, 1u);
                                ++stats_.draw_calls;
                            }
                        }
                    }
                }
                cmd->end_render_pass();
            }
            hzb_valid_ = true;
        } else {
            hzb_valid_ = false;
        }
        // Depth is final here (prepass + VGEO HZB phase 2): per-object motion for every temporal pass below.
        velocity_pass(rt.depth[cur]);
        // Depth-Gated Volumetric Clouds: skips 100% of occluded pixels behind walls, floors & buildings!
        render_volumetric_clouds(rt.depth[cur]);

        if (!use_pt) {
            if (!rt.history_valid) {
                // Histories must be shader-readable before their first (ignored) use.
                for (rhi::TextureHandle t : {rt.shadow_hist[prev], rt.gi_hist[prev]}) {
                    rhi::RenderPassDesc pass;
                    pass.back_buffer = false;
                    pass.color = t;
                    pass.default_depth = false;
                    cmd->begin_render_pass(pass);
                    cmd->end_render_pass();
                }
                rhi::RenderPassDesc pass;
                pass.back_buffer = false;
                pass.depth = rt.depth[prev];
                cmd->begin_render_pass(pass);
                cmd->end_render_pass();
            }

            const rhi::ResourceBinding depth_res{14, {}, rt.depth[cur]};
            const rhi::ResourceBinding prev_depth_res{15, {}, rt.depth[prev]};
            const rhi::ResourceBinding prev_hist_res{13, {}, rt.shadow_hist[prev]};
            const rhi::ResourceBinding normal_res{16, {}, rt.normal};
            const rhi::ResourceBinding tlas_res{17, {}, {}, tlas};
            const rhi::ResourceBinding inst_res{18, instances, {}};
            {
                GpuScope s(cmd, "rt_shadow");
                fullscreen_pass(rt.shadow_raw, rt.shadow_trace,
                                {prev_hist_res, depth_res, prev_depth_res, normal_res, tlas_res, inst_res});
            }
            {
                GpuScope s(cmd, "rt_gi");
                const rhi::TextureHandle prev_rad_tex = (use_taa && taa_valid_) ? taa_history_[depth_prev] : rt.gi_hist[prev];
                fullscreen_pass(rt.gi_raw, rt.gi_trace,
                                {{6, {}, prev_rad_tex}, prev_hist_res, depth_res, prev_depth_res, normal_res, tlas_res,
                                 inst_res, lights_res, clusters_res, ies_res,
                                 {24, {}, cloud_detail_lut_}, {25, {}, sky_trans_lut_}, {27, {}, sky_view_lut_},
                                 {28, {}, sky_ibl_lut_}, {33, rt.world_cache, {}}});
            }
            {
                GpuScope s(cmd, "rt_temporal");
                fullscreen_pass(rt.shadow_hist[cur], rt.temporal_shadow,
                                {{12, {}, rt.shadow_raw}, prev_hist_res, depth_res, prev_depth_res, normal_res});
                fullscreen_pass(rt.gi_hist[cur], rt.temporal_gi,
                                {{12, {}, rt.gi_raw}, {13, {}, rt.gi_hist[prev]}, depth_res, prev_depth_res,
                                 normal_res, {6, {}, rt.shadow_hist[cur]}});
            }
            {
                GpuScope s(cmd, "rt_denoise");
                fullscreen_pass(rt.shadow, rt.denoise_shadow, {{12, {}, rt.shadow_hist[cur]}, depth_res, normal_res});
                // 5-pass 3x3 geometry-stopped wavelet pyramid (1 -> 2 -> 4 -> 8 -> 12) + Pass-1 Huber firefly crush -> 4-tap bilateral upsample!
                fullscreen_pass(rt.gi_raw, rt.denoise_gi,
                                {{12, {}, rt.gi_hist[cur]}, depth_res, normal_res, {6, {}, rt.shadow_hist[cur]}});
                fullscreen_pass(rt.gi_half, rt.denoise_gi2,
                                {{12, {}, rt.gi_raw}, depth_res, normal_res, {6, {}, rt.shadow_hist[cur]}});
                fullscreen_pass(rt.gi_raw, rt.denoise_gi3,
                                {{12, {}, rt.gi_half}, depth_res, normal_res, {6, {}, rt.shadow_hist[cur]}});
                fullscreen_pass(rt.gi_half, rt.denoise_gi4,
                                {{12, {}, rt.gi_raw}, depth_res, normal_res, {6, {}, rt.shadow_hist[cur]}});
                fullscreen_pass(rt.gi_raw, rt.denoise_gi5,
                                {{12, {}, rt.gi_half}, depth_res, normal_res, {6, {}, rt.shadow_hist[cur]}});
                fullscreen_pass(rt.gi, rt.upsample_gi, {{12, {}, rt.gi_raw}, depth_res, normal_res});
            }
            if (megalights_active) {
                if (!rt.lights_hist_valid || !rt.history_valid) {
                    rhi::RenderPassDesc pass;
                    pass.back_buffer = false;
                    pass.color = rt.lights_hist[prev];
                    pass.default_depth = false;
                    cmd->begin_render_pass(pass);
                    cmd->end_render_pass();
                }
                GpuScope s(cmd, "rt_megalights");
                // NOVA MegaLights RT: half-res Bayer-stratified CDF shadow rays -> temporal QMC -> 3-pass SVGF (1->2->4) -> 4-tap bilateral upsample!
                fullscreen_pass(rt.lights_raw, rt.megalights,
                                {depth_res, normal_res, tlas_res, inst_res, lights_res, clusters_res, ies_res});
                fullscreen_pass(rt.lights_hist[cur], rt.temporal_gi,
                                {{12, {}, rt.lights_raw}, {13, {}, rt.lights_hist[prev]}, depth_res, prev_depth_res,
                                 normal_res, {6, {}, rt.shadow_hist[cur]}});
                fullscreen_pass(rt.lights_half, rt.denoise_gi,
                                {{12, {}, rt.lights_hist[cur]}, depth_res, normal_res, {6, {}, rt.shadow_hist[cur]}});
                fullscreen_pass(rt.lights_raw, rt.denoise_gi2,
                                {{12, {}, rt.lights_half}, depth_res, normal_res, {6, {}, rt.shadow_hist[cur]}});
                fullscreen_pass(rt.lights_half, rt.denoise_gi3,
                                {{12, {}, rt.lights_raw}, depth_res, normal_res, {6, {}, rt.shadow_hist[cur]}});
                fullscreen_pass(rt.lights_full, rt.upsample_gi, {{12, {}, rt.lights_half}, depth_res, normal_res});
                rt.lights_hist_valid = true;
            } else {
                rt.lights_hist_valid = false;
            }
        }
    }

