    // ---- 2. sky + lit geometry into HDR colour (or Primary-Hit 4K PBR G-Buffer when Path Tracing is ON!).
    // Under RT we reuse rt.depth[rt_cur] with load_depth = true and CompareOp::Equal (zero overdraw + Early-Z sky skip!).
    const rhi::TextureHandle cur_depth = use_rt ? rt_->depth[rt_cur] : scene_depth_[depth_cur];
    const rhi::TextureHandle prev_depth = use_rt ? rt_->depth[rt_prev] : scene_depth_[depth_prev];
    {
        GpuScope s(cmd, use_pt ? "pt_gbuffer" : "main_forward");
        rhi::RenderPassDesc pass;
        pass.back_buffer = false;
        pass.color = hdr_target_;
        pass.depth = cur_depth;
        pass.load_depth = use_rt;
        cmd->begin_render_pass(pass);

        if (!use_pt) {
            const rhi::TextureHandle hdri_tex = hdri_env_tex_.valid() ? hdri_env_tex_ : white_linear_;
            const rhi::ResourceBinding sky_res[6] = {
                frame_res,
                {24, {}, cloud_detail_lut_},
                {25, {}, sky_trans_lut_},
                {27, {}, sky_view_lut_},
                {29, {}, cloud_hist_[cloud_out_idx]},
                {32, {}, hdri_tex},
            };
            cmd->bind_pipeline(use_rt ? rt_->sky : sky_pipeline_);
            cmd->bind_resources(sky_res);
            cmd->draw(3);
        }

        // RT: binding 1 is the hybrid shadow map (non-TLAS casters); 12/13/22 are denoised RT signals; 19/20/21 are Clustered Forward+ lights!
        auto& base_res = base_res_scratch_;
        base_res.clear();
        base_res.push_back(frame_res);
        base_res.push_back({1, {}, use_pt ? white_linear_ : (use_rt ? rt_->dyn_shadow_map : shadow_map_)});
        base_res.push_back({5, {}, height_map_});
        base_res.push_back(lights_res);
        base_res.push_back(clusters_res);
        base_res.push_back(ies_res);
        base_res.push_back({24, {}, cloud_detail_lut_});
        base_res.push_back({25, {}, sky_trans_lut_});
        base_res.push_back({27, {}, sky_view_lut_});
        base_res.push_back({28, {}, sky_ibl_lut_});
        base_res.push_back({31, {}, env_spec_lut_});
        if (use_rt) {
            base_res.push_back({12, {}, use_pt ? white_linear_ : rt_->shadow});
            base_res.push_back({13, {}, use_pt ? white_linear_ : rt_->gi});
            base_res.push_back({22, {}, (!use_pt && megalights_active) ? rt_->lights_full : white_linear_});
        }
        append_water_resources(base_res);
        const rhi::PipelineHandle main_pso[2] = {use_rt ? rt_->main : main_pipeline_,
                                                 use_rt ? rt_->main_two_sided : main_two_sided_pipeline_};
        const rhi::PipelineHandle asset_opaque_pso[2] = {
            use_rt ? rt_->asset_opaque : asset_opaque_pipeline_,
            use_rt ? rt_->asset_opaque_two_sided : asset_opaque_two_sided_pipeline_};
        const rhi::PipelineHandle asset_alpha_pso[2] = {use_rt ? rt_->asset : asset_pipeline_,
                                                        use_rt ? rt_->asset_two_sided : asset_two_sided_pipeline_};
        if (settings.clay_override) {
            PbrMaterial clay_m{};
            clay_m.base_color = white_srgb_;
            clay_m.metallic_roughness = white_linear_;
            clay_m.normal = flat_normal_;
            clay_m.occlusion = white_linear_;
            clay_m.emissive = white_srgb_;
            clay_m.base_color_factor = {0.64f, 0.61f, 0.56f, 1.0f};
            clay_m.metallic = 0.0f;
            clay_m.roughness = 0.78f;
            clay_m.normal_scale = 0.0f;
            clay_m.occlusion_strength = 0.0f;
            auto& cres = draw_res_scratch_;
            cres.assign(base_res.begin(), base_res.end());
            cres.insert(cres.end(), {{7, {}, clay_m.base_color},
                                     {8, {}, clay_m.metallic_roughness},
                                     {9, {}, clay_m.normal},
                                     {10, {}, clay_m.occlusion},
                                     {11, {}, clay_m.emissive}});
            for (bool two_sided : {false, true}) {
                bool bound = false;
                for (const VisibleDraw& vd : visible_draws) {
                    const WorldDrawItem& item = items[vd.idx];
                    if (item.two_sided != two_sided) continue;
                    if (!bound) {
                        cmd->bind_pipeline(asset_opaque_pso[two_sided ? 1 : 0]);
                        cmd->bind_resources(cres);
                        bound = true;
                    }
                    const GpuMesh& mesh = meshes_[item.mesh.id - 1];
                    const ObjectPush push = make_object_push(item, clay_m);
                    cmd->push_constants(&push, sizeof(push));
                    if (vd.lod >= 0 && static_cast<usize>(vd.lod) < mesh.lods.size() && mesh.dynamic.empty()) {
                        const GpuMesh::LodLevel& lvl = mesh.lods[static_cast<usize>(vd.lod)];
                        cmd->bind_vertex_buffer(lvl.vertices);
                        cmd->bind_index_buffer(lvl.indices);
                        cmd->draw_indexed(lvl.index_count);
                    } else {
                        cmd->bind_vertex_buffer(mesh.dynamic.empty() ? mesh.vertices : mesh.dynamic[slot]);
                        cmd->bind_index_buffer(mesh.indices);
                        cmd->draw_indexed(mesh.index_count);
                    }
                    ++stats_.draw_calls;
                }
                for (const PreparedVGeo& pv : prepared_vgeos) {
                    const WorldDrawItem& item = items[pv.item_idx];
                    const GpuVGeo& vg = vgeos_[pv.vgeo_idx];
                    bool vb_bound = false;
                    for (u32 sri = pv.slice_begin; sri < pv.slice_end; ++sri) {
                        const VGeoSliceRange& sr = vgeo_slices_scratch_[sri];
                        if (sr.two_sided != two_sided || sr.cmd_count == 0) continue;
                        if (!bound) {
                            cmd->bind_pipeline(asset_opaque_pso[two_sided ? 1 : 0]);
                            cmd->bind_resources(cres);
                            bound = true;
                        }
                        if (!vb_bound) {
                            cmd->bind_vertex_buffer(vg.vertices);
                            cmd->bind_index_buffer(vg.indices);
                            vb_bound = true;
                        }
                        const ObjectPush push = make_object_push(item, clay_m);
                        cmd->push_constants(&push, sizeof(push));
                        cmd->draw_indexed_indirect(
                            vgeo_indirect_buffers_[slot],
                            static_cast<usize>(sr.cmd_offset) * sizeof(rhi::DrawIndexedIndirectCommand), sr.cmd_count);
                        ++stats_.draw_calls;
                        stats_.triangles += sr.triangles;
                    }
                }
            }
        } else {
        for (bool two_sided : {false, true}) {
            cmd->bind_pipeline(main_pso[two_sided ? 1 : 0]);
            cmd->bind_resources(base_res);
            for (const VisibleDraw& vd : visible_draws) {
                const WorldDrawItem& item = items[vd.idx];
                if (item.two_sided == two_sided && !item.material.valid()) {
                    draw_mesh(item, vd.lod);
                }
            }
        }
        // Imported assets: opaque assets use the NO-discard pipeline (full hardware Early-Z!),
        // alpha-tested assets use the discard pipeline. Uses the identical visible_draws + LOD as rt_prepass!
        auto& res = draw_res_scratch_;
        if (res.capacity() < base_res.size() + 5) {
            res.reserve(base_res.size() + 5);
        }
        res.assign(base_res.begin(), base_res.end());
        for (bool alpha_tested : {false, true}) {
            const auto& pso = alpha_tested ? asset_alpha_pso : asset_opaque_pso;
            for (bool two_sided : {false, true}) {
                bool bound = false;
                for (const VisibleDraw& vd : visible_draws) {
                    const WorldDrawItem& item = items[vd.idx];
                    if (!valid_material(item) || item.two_sided != two_sided) {
                        continue;
                    }
                    const PbrMaterial& m = materials_[item.material.id - 1];
                    if (is_forward_blend(m) || (m.alpha_cutoff > 0.0f || item.dissolve_clip) != alpha_tested) {
                        continue;
                    }
                    if (!bound) {
                        cmd->bind_pipeline(pso[two_sided ? 1 : 0]);
                        bound = true;
                    }
                    res.resize(base_res.size());
                    res.insert(res.end(), {{7, {}, m.base_color},
                                           {8, {}, m.metallic_roughness},
                                           {9, {}, m.normal},
                                           {10, {}, m.occlusion},
                                           {11, {}, m.emissive}});
                    cmd->bind_resources(res);
                    draw_mesh(item, vd.lod);
                }
                // NOVA Geometry Phase 2+4: GPU-Driven Mega-Instance Task + Mesh Shaders (1 draw call per material batch!)
                const rhi::PipelineHandle mesh_pso[2] = {
                    alpha_tested ? (use_rt ? rt_->mesh_asset_alpha : vgeo_mesh_asset_)
                                 : (use_rt ? rt_->mesh_asset_opaque : vgeo_mesh_asset_opaque_),
                    alpha_tested ? (use_rt ? rt_->mesh_asset_alpha_2s : vgeo_mesh_asset_2s_)
                                 : (use_rt ? rt_->mesh_asset_opaque_2s : vgeo_mesh_asset_opaque_2s_),
                };
                if (vgeo_mesh_ready_ && !vgeo_batches_scratch_.empty() &&
                    mesh_pso[two_sided ? 1 : 0].valid() &&
                    slot < vgeo_instance_ssbos_.size() && vgeo_instance_ssbos_[slot].valid()) {
                    bool mesh_bound = false;
                    const bool use_hzb_fwd = use_rt && vgeo_hzb_active && hzb_ready_;
                    for (usize mbi = 0; mbi < vgeo_batches_scratch_.size(); ++mbi) {
                        const VGeoMegaBatch& mb = vgeo_batches_scratch_[mbi];
                        if (mb.alpha_tested != alpha_tested || mb.two_sided != two_sided) continue;
                        const GpuVGeo& vg = vgeos_[mb.vgeo_idx];
                        const PbrMaterial& m = materials_[mb.material.id - 1];
                        ObjectPush push = make_object_push(items[mb.sample_item_idx], m);
                        if (!mesh_bound) {
                            cmd->bind_pipeline(mesh_pso[two_sided ? 1 : 0]);
                            mesh_bound = true;
                            bound = false;
                        }
                        const bool is_sw_b = (use_rt && static_cast<i32>(mbi) == vgeo_sw_batch_idx);
                        const rhi::BufferHandle hzb_fwd_ubo =
                            is_sw_b ? vgeo_hzb_sw_ubos_[use_hzb_fwd ? 3u : 0u] : vgeo_hzb_ubos_[use_hzb_fwd ? 3u : 0u];
                        res.resize(base_res.size());
                        res.insert(res.end(), {{7, {}, m.base_color},
                                               {8, {}, m.metallic_roughness},
                                               {9, {}, m.normal},
                                               {10, {}, m.occlusion},
                                               {11, {}, m.emissive},
                                               {43, vg.gpu_clusters, {}},
                                               {44, vg.gpu_compact_verts, {}},
                                               {45, vg.gpu_compact_tris, {}},
                                               {46, vgeo_instance_ssbos_[slot], {}},
                                               {47, {}, use_hzb_fwd ? hzb_tex_[rt_prev] : white_linear_},
                                               {48, {}, use_hzb_fwd ? hzb_tex_[rt_cur] : white_linear_},
                                               {49, hzb_fwd_ubo, {}}});
                        cmd->bind_resources(res);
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
                    // Phase 5: Shade SW-rasterized micro-triangles via VisBuffer PBR Resolve (CompareOp::Equal)!
                    if (use_rt && !alpha_tested && vgeo_sw_batch_idx >= 0 && rt_->vis_asset.valid()) {
                        const VGeoMegaBatch& sb = vgeo_batches_scratch_[static_cast<usize>(vgeo_sw_batch_idx)];
                        if (sb.two_sided == two_sided) {
                            const GpuVGeo& svg = vgeos_[sb.vgeo_idx];
                            const PbrMaterial& sm = materials_[sb.material.id - 1];
                            const ObjectPush spush = make_object_push(items[sb.sample_item_idx], sm);
                            cmd->bind_pipeline(rt_->vis_asset);
                            mesh_bound = false;
                            bound = false;
                            res.resize(base_res.size());
                            res.insert(res.end(), {{7, {}, sm.base_color},
                                                   {8, {}, sm.metallic_roughness},
                                                   {9, {}, sm.normal},
                                                   {10, {}, sm.occlusion},
                                                   {11, {}, sm.emissive},
                                                   {43, svg.gpu_clusters, {}},
                                                   {44, svg.gpu_compact_verts, {}},
                                                   {45, svg.gpu_compact_tris, {}},
                                                   {46, vgeo_instance_ssbos_[slot], {}},
                                                   {47, vis_buf_, {}},
                                                   {48, sw_queue_buf_, {}}});
                            cmd->bind_resources(res);
                            cmd->push_constants(&spush, sizeof(spush));
                            cmd->draw(3, 0);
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
                        if (sr.alpha_blend || sr.alpha_tested != alpha_tested || sr.two_sided != two_sided || sr.cmd_count == 0) {
                            continue;
                        }
                        const MaterialId mid = vgeo_slice_material(item, vg.slices[sr.slice_idx]);
                        if (!mid.valid() || mid.id > materials_.size()) continue;
                        const PbrMaterial& m = materials_[mid.id - 1];
                        const ObjectPush push = make_object_push(item, m);
                        res.resize(base_res.size());
                        res.insert(res.end(), {{7, {}, m.base_color},
                                               {8, {}, m.metallic_roughness},
                                               {9, {}, m.normal},
                                               {10, {}, m.occlusion},
                                               {11, {}, m.emissive}});
                        if (!bound) {
                            cmd->bind_pipeline(pso[two_sided ? 1 : 0]);
                            bound = true;
                        }
                        if (!vb_bound) {
                            cmd->bind_vertex_buffer(vg.vertices);
                            cmd->bind_index_buffer(vg.indices);
                            vb_bound = true;
                        }
                        cmd->bind_resources(res);
                        cmd->push_constants(&push, sizeof(push));
                        cmd->draw_indexed_indirect(
                            vgeo_indirect_buffers_[slot],
                            static_cast<usize>(sr.cmd_offset) * sizeof(rhi::DrawIndexedIndirectCommand), sr.cmd_count);
                        ++stats_.draw_calls;
                        stats_.triangles += sr.triangles;
                    }
                }
            }
        }
        } // end !settings.clay_override
        cmd->end_render_pass();
    }

    rhi::TextureHandle resolved = lit_target_;
    if (use_pt) {
        // ---- 3 (PATH TRACING): Real-Time NRD-Class Albedo-Demodulated PT (default) OR Raw Reference RGBA32F PT!
        RtState& rt = *rt_;
        const u32 pt_cur = rt_cur;
        const u32 pt_prev = rt_prev;
        if (!pt_hist_ok) {
            for (rhi::TextureHandle t : {rt.pt_accum[pt_prev], rt.gi_hist[rt_prev], rt.shadow_hist[pt_prev]}) {
                rhi::RenderPassDesc pass;
                pass.back_buffer = false;
                pass.color = t;
                pass.default_depth = false;
                cmd->begin_render_pass(pass);
                cmd->end_render_pass();
            }
        } else if (pt_fullres_gi && rt.pt_samples == 4u) {
            // First full-res idle frame: clear full-res GI history (reuses idle shadow_hist) for clean unbiased accumulation!
            for (rhi::TextureHandle t : {rt.shadow_hist[pt_prev], rt.pt_var[pt_prev], rt.gi_var[pt_prev]}) {
                if (!t.valid()) continue;
                rhi::RenderPassDesc pass;
                pass.back_buffer = false;
                pass.color = t; // NOVA CARR: variance estimates restart with the full-res accumulation
                pass.default_depth = false;
                cmd->begin_render_pass(pass);
                cmd->end_render_pass();
            }
        }
        if (!rt.history_valid) {
            rhi::RenderPassDesc pass;
            pass.back_buffer = false;
            pass.depth = rt.depth[rt_prev];
            cmd->begin_render_pass(pass);
            cmd->end_render_pass();
        }
        const rhi::TextureHandle prev_rad_tex =
            pt_prev_rad_ok ? ((use_taa && taa_valid_) ? taa_history_[depth_prev] : lit_target_) : white_linear_;
        const rhi::ResourceBinding gbuf_res{2, {}, hdr_target_};
        const rhi::ResourceBinding depth_res{14, {}, rt.depth[rt_cur]};
        const rhi::ResourceBinding prev_depth_res{15, {}, rt.depth[rt_prev]};
        const rhi::ResourceBinding normal_res{16, {}, rt.normal};
        if (use_pt_denoise) {
            if (pt_restir_active) {
                if (!rt.pt_restir_hist_valid) {
                    rhi::RenderPassDesc pass;
                    pass.back_buffer = false;
                    pass.color = rt.pt_restir_buf[pt_prev];
                    pass.default_depth = false;
                    cmd->begin_render_pass(pass);
                    cmd->end_render_pass();
                }
                GpuScope s(cmd, "rt_pt_restir");
                fullscreen_pass(rt.pt_restir_buf[pt_cur], rt.pt_restir,
                                {gbuf_res,
                                 {6, {}, prev_rad_tex},
                                 {13, {}, rt.pt_restir_buf[pt_prev]},
                                 depth_res,
                                 prev_depth_res,
                                 normal_res,
                                 {17, {}, {}, rt.tlas[frame_slot]},
                                 {18, rt.instances[frame_slot], {}},
                                 lights_res,
                                 clusters_res,
                                 ies_res});
                rt.pt_restir_hist_valid = true;
            }
            {
                GpuScope s(cmd, "rt_pt_direct");
                std::vector<rhi::ResourceBinding> pt_dir_res = {
                    gbuf_res,
                    {3, {}, rt.depth[rt_cur]},
                    {6, {}, prev_rad_tex},
                    {13, {}, pt_restir_active ? rt.pt_restir_buf[pt_cur] : white_linear_},
                    depth_res,
                    prev_depth_res,
                    normal_res,
                    {17, {}, {}, rt.tlas[frame_slot]},
                    {18, rt.instances[frame_slot], {}},
                    lights_res,
                    clusters_res,
                    ies_res,
                    {24, {}, cloud_detail_lut_},
                    {25, {}, sky_trans_lut_},
                    {27, {}, sky_view_lut_},
                    {29, {}, cloud_hist_[cloud_out_idx]},
                    {31, {}, env_spec_lut_}};
                append_water_resources(pt_dir_res);
                fullscreen_pass_span(rt.shadow_raw, rt.pt_direct, pt_dir_res, false);
            }
            {
                GpuScope s(cmd, "rt_pt_gi");
                fullscreen_pass(pt_fullres_gi ? rt.lights_full : rt.gi_raw, rt.pt_gi,
                                {gbuf_res,
                                 {6, {}, prev_rad_tex},
                                 depth_res,
                                 prev_depth_res,
                                 normal_res,
                                 {17, {}, {}, rt.tlas[frame_slot]},
                                 {18, rt.instances[frame_slot], {}},
                                 lights_res,
                                 clusters_res,
                                 ies_res,
                                 {24, {}, cloud_detail_lut_},
                                 {25, {}, sky_trans_lut_},
                                 {27, {}, sky_view_lut_}});
            }
            {
                GpuScope s(cmd, "rt_pt_temporal");
                fullscreen_pass(rt.pt_accum[pt_cur], rt.pt_temporal,
                                {gbuf_res,
                                 {12, {}, rt.shadow_raw},
                                 {13, {}, rt.pt_accum[pt_prev]},
                                 depth_res,
                                 prev_depth_res,
                                 normal_res});
                if (pt_fullres_gi) {
                    fullscreen_pass(rt.shadow_hist[pt_cur], rt.pt_temporal_gi,
                                    {{12, {}, rt.lights_full},
                                     {13, {}, rt.shadow_hist[pt_prev]},
                                     depth_res,
                                     prev_depth_res,
                                     normal_res});
                    if (settings.pt_restore && rt.pt_var[0].valid()) {
                        // NOVA CARR: Welford per-sample variance of both streams (raw sample, new/old mean, old var).
                        fullscreen_pass(rt.pt_var[pt_cur], rt.pt_variance,
                                        {{12, {}, rt.shadow_raw}, {13, {}, rt.pt_accum[pt_cur]},
                                         {6, {}, rt.pt_accum[pt_prev]}, {7, {}, rt.pt_var[pt_prev]}});
                        fullscreen_pass(rt.gi_var[pt_cur], rt.pt_variance,
                                        {{12, {}, rt.lights_full}, {13, {}, rt.shadow_hist[pt_cur]},
                                         {6, {}, rt.shadow_hist[pt_prev]}, {7, {}, rt.gi_var[pt_prev]}});
                    }
                } else {
                    fullscreen_pass(rt.gi_hist[rt_cur], rt.pt_temporal_gi,
                                    {{12, {}, rt.gi_raw},
                                     {13, {}, rt.gi_hist[rt_prev]},
                                     depth_res,
                                     prev_depth_res,
                                     normal_res});
                }
            }
            if (use_pt_rr) {
                // Neural Path Tracing: feed the temporally accumulated (still spatially noisy)
                // direct+specular and GI straight to DLSS Ray Reconstruction. It replaces all seven
                // hand-written a-trous passes with one learned denoise + sub-pixel upscale step.
                GpuScope s(cmd, "rt_pt_rr_guides");
                const rhi::TextureHandle rr_gi = pt_fullres_gi ? rt.shadow_hist[pt_cur] : rt.gi_hist[rt_cur];
                std::vector<rhi::ResourceBinding> pt_rr_comp_res = {
                    gbuf_res,
                    {3, {}, rt.depth[rt_cur]},
                    {12, {}, rt.pt_accum[pt_cur]},
                    {13, {}, rr_gi},
                    depth_res,
                    normal_res,
                    {24, {}, cloud_detail_lut_},
                    {25, {}, sky_trans_lut_},
                    {27, {}, sky_view_lut_},
                    {29, {}, cloud_hist_[cloud_out_idx]}};
                append_water_resources(pt_rr_comp_res);
                fullscreen_pass_span(lit_target_, rt.pt_composite, pt_rr_comp_res, false);
                fullscreen_pass(rt.pt_guide_normal, rt.pt_guide_normal_pipe, {gbuf_res, depth_res, normal_res});
                fullscreen_pass(rt.pt_guide_albedo, rt.pt_guide_albedo_pipe, {gbuf_res, depth_res, normal_res});
                fullscreen_pass(rt.pt_guide_specular, rt.pt_guide_specular_pipe, {gbuf_res, depth_res, normal_res});
            } else {
                GpuScope s(cmd, "rt_pt_denoise");
                // Stream 1 (Full-Res Direct + Specular): 1 fast penumbra pass in daylight (~0.12ms), 2 passes for MegaLights!
                if (stats_.active_lights > 0u) {
                    fullscreen_pass(rt.gi, rt.pt_denoise_dir1,
                                    {gbuf_res, {12, {}, rt.pt_accum[pt_cur]}, depth_res, normal_res});
                    fullscreen_pass(rt.shadow, rt.pt_denoise_dir2,
                                    {gbuf_res, {12, {}, rt.gi}, depth_res, normal_res});
                } else {
                    fullscreen_pass(rt.shadow, rt.pt_denoise_dir1,
                                    {gbuf_res, {12, {}, rt.pt_accum[pt_cur]}, depth_res, normal_res});
                }
                // Stream 2: NOVA-Aegis Full-Res 4-Pass Variance-Driven Wavelet Pyramid at idle (ZERO 48-SPP pop!)
                // vs Half-Res 5-pass wide pyramid while moving!
                rhi::TextureHandle gi_comp_src = rt.gi_half;
                rhi::TextureHandle dir_comp_src = rt.shadow;
                if (pt_fullres_gi) {
                    fullscreen_pass(rt.gi, rt.pt_denoise_gi1, {{12, {}, rt.shadow_hist[pt_cur]}, depth_res, normal_res});
                    fullscreen_pass(rt.lights_full, rt.pt_denoise_gi2, {{12, {}, rt.gi}, depth_res, normal_res});
                    fullscreen_pass(rt.gi, rt.pt_denoise_gi3, {{12, {}, rt.lights_full}, depth_res, normal_res});
                    fullscreen_pass(rt.lights_full, rt.pt_denoise_gi4, {{12, {}, rt.gi}, depth_res, normal_res});
                    gi_comp_src = rt.lights_full;
                    // NOVA CARR: blend each denoised stream back toward its unbiased progressive mean with a
                    // per-pixel MSE-optimal gain (restores contact shadows, converges to ground truth).
                    if (settings.pt_restore && rt.pt_var[0].valid()) {
                        GpuScope rs(cmd, "rt_pt_restore");
                        fullscreen_pass(rt.gi, rt.pt_restore,
                                        {{12, {}, rt.shadow}, {13, {}, rt.pt_accum[pt_cur]}, {6, {}, rt.pt_var[pt_cur]},
                                         depth_res, normal_res});
                        fullscreen_pass(rt.shadow, rt.pt_restore,
                                        {{12, {}, rt.lights_full}, {13, {}, rt.shadow_hist[pt_cur]}, {6, {}, rt.gi_var[pt_cur]},
                                         depth_res, normal_res});
                        dir_comp_src = rt.gi;
                        gi_comp_src = rt.shadow;
                    }
                } else {
                    fullscreen_pass(rt.gi_half, rt.pt_denoise_gi1, {{12, {}, rt.gi_hist[rt_cur]}, depth_res, normal_res});
                    fullscreen_pass(rt.lights_half, rt.pt_denoise_gi2, {{12, {}, rt.gi_half}, depth_res, normal_res});
                    fullscreen_pass(rt.gi_half, rt.pt_denoise_gi3, {{12, {}, rt.lights_half}, depth_res, normal_res});
                    fullscreen_pass(rt.lights_half, rt.pt_denoise_gi4, {{12, {}, rt.gi_half}, depth_res, normal_res});
                    fullscreen_pass(rt.gi_half, rt.pt_denoise_gi5, {{12, {}, rt.lights_half}, depth_res, normal_res});
                    gi_comp_src = rt.gi_half;
                }
                // Recombine Full-Res Direct+Spec + Full-Res (idle) or Bilaterally-Upsampled (moving) Diffuse GI + 4K Albedo + Fog + Underwater!
                std::vector<rhi::ResourceBinding> pt_comp_res = {
                    gbuf_res,
                    {3, {}, rt.depth[rt_cur]},
                    {12, {}, dir_comp_src},
                    {13, {}, gi_comp_src},
                    depth_res,
                    normal_res,
                    {24, {}, cloud_detail_lut_},
                    {25, {}, sky_trans_lut_},
                    {27, {}, sky_view_lut_},
                    {29, {}, cloud_hist_[cloud_out_idx]}};
                append_water_resources(pt_comp_res);
                fullscreen_pass_span(lit_target_, rt.pt_composite, pt_comp_res, false);
            }
            resolved = lit_target_;
        } else {
            {
                GpuScope s(cmd, "rt_pathtrace");
                std::vector<rhi::ResourceBinding> pt_raw_res = {
                    gbuf_res,
                    {3, {}, rt.depth[rt_cur]},
                    {6, {}, white_linear_},
                    {13, {}, rt.pt_accum[pt_prev]},
                    depth_res,
                    prev_depth_res,
                    normal_res,
                    {17, {}, {}, rt.tlas[frame_slot]},
                    {18, rt.instances[frame_slot], {}},
                    lights_res,
                    clusters_res,
                    ies_res,
                    {24, {}, cloud_detail_lut_},
                    {25, {}, sky_trans_lut_},
                    {27, {}, sky_view_lut_},
                    {29, {}, cloud_hist_[cloud_out_idx]},
                    {31, {}, env_spec_lut_}};
                append_water_resources(pt_raw_res);
                fullscreen_pass_span(rt.pt_accum[pt_cur], rt.pathtrace, pt_raw_res, false);
            }
            resolved = rt.pt_accum[pt_cur];
        }
        rt.pt_hist_valid = true;
        rt.history_valid = true;
        stats_.path_traced = true;
        stats_.pt_samples = rt.pt_samples;
        ++rt.frame;
    } else if (use_rt) {
        // ---- 2.9 (RT). Half-Res Denoised Rough Glossy RT Reflections (wet asphalt, satin car paint, brushed metal!)
        if (settings.rt_reflections && settings.rt_debug_view == 0u) {
            if (!rt_->refl_hist_valid || !rt_->history_valid) {
                rhi::RenderPassDesc rclr;
                rclr.back_buffer = false;
                rclr.color = rt_->refl_hist[rt_prev];
                rclr.default_depth = false;
                cmd->begin_render_pass(rclr);
                cmd->end_render_pass();
            }
            GpuScope sr(cmd, "rt_refl_rough");
            const rhi::ResourceBinding r_depth{14, {}, rt_->depth[rt_cur]};
            const rhi::ResourceBinding r_pdepth{15, {}, rt_->depth[rt_prev]};
            const rhi::ResourceBinding r_norm{16, {}, rt_->normal};
            const rhi::ResourceBinding r_tlas{17, {}, {}, rt_->tlas[frame_slot]};
            const rhi::ResourceBinding r_inst{18, rt_->instances[frame_slot], {}};
            const rhi::ResourceBinding r_wrc{33, rt_->world_cache, {}};
            fullscreen_pass(rt_->refl_raw, rt_->refl_trace,
                            {{2, {}, hdr_target_}, r_depth, r_norm, r_tlas, r_inst, lights_res, clusters_res, ies_res,
                             {24, {}, cloud_detail_lut_}, {25, {}, sky_trans_lut_}, {27, {}, sky_view_lut_},
                             {28, {}, sky_ibl_lut_}, {31, {}, env_spec_lut_}, r_wrc});
            fullscreen_pass(rt_->refl_hist[rt_cur], rt_->temporal_refl,
                            {{6, {}, rt_->shadow_hist[rt_cur]}, {12, {}, rt_->refl_raw},
                             {13, {}, rt_->refl_hist[rt_prev]}, r_depth, r_pdepth, r_norm});
            // 2-pass reflection denoiser (Pass 1 Huber firefly crush -> gi_half, Pass 2 wide roughness wavelet -> refl_raw, 0 extra VRAM!)
            fullscreen_pass(rt_->gi_half, rt_->denoise_refl,
                            {{2, {}, hdr_target_}, {12, {}, rt_->refl_hist[rt_cur]}, r_depth, r_norm});
            fullscreen_pass(rt_->refl_raw, rt_->denoise_refl2,
                            {{2, {}, hdr_target_}, {12, {}, rt_->gi_half}, r_depth, r_norm});
            rt_->refl_hist_valid = true;
        } else {
            if (!rt_->refl_hist_valid) {
                rhi::RenderPassDesc rclr;
                rclr.back_buffer = false;
                rclr.color = rt_->refl_raw;
                rclr.default_depth = false;
                cmd->begin_render_pass(rclr);
                cmd->end_render_pass();
            }
            rt_->refl_hist_valid = false;
        }
        // ---- 3 (RT). Decoupled low-divergence RT Composite (Base Glossy/Shafts -> Dedicated Optical Water -> Dedicated Optical Glass).
        std::vector<rhi::ResourceBinding> rt_comp_res = {
            {2, {}, hdr_target_},
            {3, {}, cur_depth},
            {12, {}, rt_->shadow},
            {13, {}, rt_->gi},
            {16, {}, rt_->normal},
            {17, {}, {}, rt_->tlas[frame_slot]},
            {18, rt_->instances[frame_slot], {}},
            lights_res,
            clusters_res,
            ies_res,
            {24, {}, cloud_detail_lut_},
            {25, {}, sky_trans_lut_},
            {27, {}, sky_view_lut_},
            {28, {}, sky_ibl_lut_},
            {29, {}, cloud_hist_[cloud_out_idx]},
            {31, {}, env_spec_lut_},
            {33, rt_->world_cache, {}},
            {34, {}, rt_->refl_raw},
        };
        append_water_resources(rt_comp_res);
        {
            GpuScope s(cmd, "rt_comp_base");
            fullscreen_pass_span(lit_target_, rt_->composite, rt_comp_res, false);
        }
        {
            GpuScope s(cmd, "rt_comp_water");
            fullscreen_pass_span(lit_target_, rt_->composite_water, rt_comp_res, true);
        }
        {
            GpuScope s(cmd, "rt_comp_glass");
            fullscreen_pass_span(lit_target_, rt_->composite_glass, rt_comp_res, true);
        }
        rt_->history_valid = true;
        ++rt_->frame;
    } else {
        GpuScope s(cmd, "ss_gi_comp");
        // ---- 2.5a. PRISM Real-Time Dual-Scale Horizon-Angle XeGTAO + Multi-Bounce Colored SSGI
        fullscreen_pass(gi_ao_raw_, gi_ao_pipeline_, {{2, {}, hdr_target_}, {3, {}, cur_depth}});
        // ---- 2.5b. Edge-Preserving 5x5 Depth+Normal Joint-Bilateral Denoiser (silky noise-free GI & crevice AO!)
        fullscreen_pass(gi_ao_blur_, gi_ao_denoise_pipeline_, {{2, {}, gi_ao_raw_}, {3, {}, cur_depth}});

        // ---- 3. Composite: Denoised Multi-Bounce AO + Denoised Colored SSGI + Volumetric Sun Shafts + SSR Puddles
        std::vector<rhi::ResourceBinding> comp_res = {
            {1, {}, shadow_map_}, {2, {}, hdr_target_}, {3, {}, cur_depth}, {4, {}, gi_ao_blur_},
            {24, {}, cloud_detail_lut_}, {25, {}, sky_trans_lut_}, {27, {}, sky_view_lut_}, {28, {}, sky_ibl_lut_},
            {29, {}, cloud_hist_[cloud_out_idx]}};
        append_water_resources(comp_res);
        fullscreen_pass_span(lit_target_, composite_pipeline_, comp_res, false);
    }

    // ---- 3.15 Forward Transparent Optical Glass & Dust PBR Pass (glTF AlphaMode::Blend + KHR_materials_transmission!)
    // Renders dusty car windshields, tinted windows & glass lenses directly over the resolved HDR scene (works in Raster, RT & PT!)
    // 0.00 ms GPU overhead when no AlphaMode::Blend items are visible!
    {
        bool any_blend = false;
        for (const VisibleDraw& vd : visible_draws) {
            const WorldDrawItem& item = items[vd.idx];
            if (valid_material(item) && is_forward_blend(materials_[item.material.id - 1])) {
                any_blend = true;
                break;
            }
        }
        if (!any_blend) {
            for (const PreparedVGeo& pv : prepared_vgeos) {
                for (u32 sri = pv.slice_begin; sri < pv.slice_end; ++sri) {
                    if (vgeo_slices_scratch_[sri].alpha_blend && vgeo_slices_scratch_[sri].cmd_count > 0) {
                        any_blend = true;
                        break;
                    }
                }
                if (any_blend) break;
            }
        }
        if (any_blend && !settings.clay_override && asset_blend_pipeline_.valid() && resolved.id == lit_target_.id) {
            GpuScope s(cmd, "glass_alpha_blend");
            rhi::RenderPassDesc bpass;
            bpass.back_buffer = false;
            bpass.color = lit_target_;
            bpass.depth = cur_depth;
            bpass.default_depth = false;
            bpass.load_color = true;
            bpass.load_depth = true;
            cmd->begin_render_pass(bpass);

            std::vector<rhi::ResourceBinding> bbase;
            bbase.reserve(17);
            bbase.push_back(frame_res);
            bbase.push_back({1, {}, use_rt ? rt_->dyn_shadow_map : shadow_map_});
            bbase.push_back({2, {}, hdr_target_});
            bbase.push_back({5, {}, height_map_});
            bbase.push_back(lights_res);
            bbase.push_back(clusters_res);
            bbase.push_back(ies_res);
            bbase.push_back({24, {}, cloud_detail_lut_});
            bbase.push_back({25, {}, sky_trans_lut_});
            bbase.push_back({27, {}, sky_view_lut_});
            bbase.push_back({28, {}, sky_ibl_lut_});
            bbase.push_back({31, {}, env_spec_lut_});
            append_water_resources(bbase);

            auto& bres = draw_res_scratch_;
            bres.assign(bbase.begin(), bbase.end());
            const rhi::PipelineHandle blend_pso[2] = {asset_blend_pipeline_, asset_blend_two_sided_pipeline_};

            // Sort regular alpha-blend meshes back-to-front for clean multi-pane glass layering!
            std::vector<VisibleDraw> blend_draws;
            for (const VisibleDraw& vd : visible_draws) {
                const WorldDrawItem& item = items[vd.idx];
                if (valid_material(item) && is_forward_blend(materials_[item.material.id - 1])) {
                    blend_draws.push_back(vd);
                }
            }
            std::sort(blend_draws.begin(), blend_draws.end(),
                      [](const VisibleDraw& a, const VisibleDraw& b) { return a.dist_sq > b.dist_sq; });

            for (bool two_sided : {false, true}) {
                bool bound = false;
                for (const VisibleDraw& vd : blend_draws) {
                    const WorldDrawItem& item = items[vd.idx];
                    const PbrMaterial& m = materials_[item.material.id - 1];
                    const bool is_two = item.two_sided || m.double_sided;
                    if (is_two != two_sided) continue;
                    if (!bound) {
                        cmd->bind_pipeline(blend_pso[two_sided ? 1 : 0]);
                        bound = true;
                    }
                    bres.resize(bbase.size());
                    bres.insert(bres.end(), {{7, {}, m.base_color},
                                             {8, {}, m.metallic_roughness},
                                             {9, {}, m.normal},
                                             {10, {}, m.occlusion},
                                             {11, {}, m.emissive}});
                    cmd->bind_resources(bres);
                    draw_mesh(item, vd.lod);
                }
                for (const PreparedVGeo& pv : prepared_vgeos) {
                    const WorldDrawItem& item = items[pv.item_idx];
                    const GpuVGeo& vg = vgeos_[pv.vgeo_idx];
                    bool vb_bound = false;
                    for (u32 sri = pv.slice_begin; sri < pv.slice_end; ++sri) {
                        const VGeoSliceRange& sr = vgeo_slices_scratch_[sri];
                        if (!sr.alpha_blend || sr.two_sided != two_sided || sr.cmd_count == 0) continue;
                        const MaterialId mid = vgeo_slice_material(item, vg.slices[sr.slice_idx]);
                        if (!mid.valid() || mid.id > materials_.size()) continue;
                        if (!bound) {
                            cmd->bind_pipeline(blend_pso[two_sided ? 1 : 0]);
                            bound = true;
                        }
                        if (!vb_bound) {
                            cmd->bind_vertex_buffer(vg.vertices);
                            cmd->bind_index_buffer(vg.indices);
                            vb_bound = true;
                        }
                        const PbrMaterial& m = materials_[mid.id - 1];
                        bres.resize(bbase.size());
                        bres.insert(bres.end(), {{7, {}, m.base_color},
                                                 {8, {}, m.metallic_roughness},
                                                 {9, {}, m.normal},
                                                 {10, {}, m.occlusion},
                                                 {11, {}, m.emissive}});
                        cmd->bind_resources(bres);
                        const ObjectPush push = make_object_push(item, m);
                        cmd->push_constants(&push, sizeof(push));
                        cmd->draw_indexed_indirect(
                            vgeo_indirect_buffers_[slot],
                            static_cast<usize>(sr.cmd_offset) * sizeof(rhi::DrawIndexedIndirectCommand), sr.cmd_count);
                        ++stats_.draw_calls;
                        stats_.triangles += sr.triangles;
                    }
                }
            }
            cmd->end_render_pass();
        }
    }

