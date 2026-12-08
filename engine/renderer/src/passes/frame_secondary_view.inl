    // ---- 5.4 Live Secondary Full-World Viewport (Real Sky + Volumetric Clouds + Sun + 4K Shadows + PBR + Wireframe/Clay!)
    // Completely isolated from Left Pane's TAA / DLSS / RT temporal history — zero flicker, zero shader recompilation!
    if (sec_pending_ && sec_hdr_.valid() && sec_depth_.valid() && sec_ldr_.valid() &&
        post_capture_pipeline_.valid() && slot < sec_frame_buffers_.size() && sec_frame_buffers_[slot].valid()) {
        sec_pending_ = false;
        GpuScope s_sec(cmd, "secondary_world_view");

        const Camera& scam = sec_desc_.camera;
        const f32 s_aspect = static_cast<f32>(sec_w_) / static_cast<f32>(std::max(1u, sec_h_));
        Vec3 s_fwd_raw = scam.target - scam.position;
        if (math::length(s_fwd_raw) < 1e-5f) s_fwd_raw = {0.0f, 0.0f, -1.0f};
        const Vec3 s_forward = math::normalize(s_fwd_raw);
        Vec3 s_up_in = (math::length(scam.up) > 1e-4f) ? math::normalize(scam.up) : Vec3{0.0f, 1.0f, 0.0f};
        if (std::abs(math::dot(s_forward, s_up_in)) > 0.995f) {
            s_up_in = {0.0f, 0.0f, -1.0f};
        }
        const Vec3 s_right = math::normalize(math::cross(s_forward, s_up_in));
        const Vec3 s_up = math::cross(s_right, s_forward);
        const f32 s_fov = std::clamp(scam.fov_y, 0.08f, 2.2f);
        const f32 s_tan_half = std::tan(s_fov * 0.5f);
        const Mat4 s_view = math::look_at(scam.position, scam.position + s_forward, s_up);
        const Mat4 s_proj = math::perspective(s_fov, s_aspect, std::max(scam.z_near, 0.05f), std::max(scam.z_far, 20.0f));
        const Mat4 s_vp = s_proj * s_view;

        FrameData sfd = fd;
        sfd.view_proj = s_vp;
        sfd.prev_view_proj = s_vp;
        set4(sfd.camera_pos, scam.position, settings.time);
        set4(sfd.camera_right, s_right, s_tan_half * s_aspect);
        set4(sfd.camera_up, s_up, s_tan_half);
        set4(sfd.camera_forward, s_forward, settings.exposure);
        set4(sfd.camera_clip, {std::max(scam.z_near, 0.05f), std::max(scam.z_far, 20.0f), settings.contact_ao}, 0.0f);
        sfd.post_params[0] = 0.0f; // no separate bloom chain needed; prevents white_linear_ haze at binding 4
        sfd.dlss_params[0] = 0.0f; // the second viewport is not resolved by DLSS: neutral texture mip bias
        set4(sfd.screen, {1.0f / static_cast<f32>(sec_w_), 1.0f / static_cast<f32>(sec_h_),
                          static_cast<f32>(sec_w_)}, static_cast<f32>(sec_h_));
        set4(sfd.output_size, {static_cast<f32>(sec_w_), static_cast<f32>(sec_h_), 0.0f}, 0.0f);
        sfd.point_color[3] = 0.0f; // no crosshair in secondary viewport
        sfd.taa[0] = sfd.taa[1] = sfd.taa[2] = sfd.taa[3] = 0.0f;
        sfd.aa_params[0] = 1.0f; // FXAA crisp edges on secondary pane
        sfd.aa_params[1] = 0.0f; // no selection mask glow in secondary pane
        sfd.dof_params[0] = 0.0f;
        sfd.rt_params[3] = 0.0f;
        sfd.rt_params3[3] = 0.0f; // clustered lights belong to main camera frustum; Sun + IBL + Point light remain live

        const rhi::BufferHandle sec_ubo = sec_frame_buffers_[slot];
        device_.update_buffer(sec_ubo, &sfd, sizeof(sfd));
        const rhi::ResourceBinding sec_frame_res{0, sec_ubo, {}};

        const bool sec_pure_wire = (sec_desc_.shading == ViewportShading::Wireframe);
        const bool sec_want_wire = (sec_desc_.shading != ViewportShading::Lit);

        // 1) View-accurate half-res volumetric clouds from the Secondary Camera's exact angle & FOV!
        rhi::TextureHandle sec_cloud_tex = white_linear_;
        if (!sec_pure_wire && sec_cloud_.valid() && cloud_render_pipeline_.valid()) {
            rhi::RenderPassDesc cpass;
            cpass.back_buffer = false;
            cpass.color = sec_cloud_;
            cpass.default_depth = false;
            cpass.load_color = false;
            cmd->begin_render_pass(cpass);
            cmd->bind_pipeline(cloud_render_pipeline_);
            const std::array<rhi::ResourceBinding, 7> cres = {{
                sec_frame_res,
                {3, {}, white_linear_},
                {23, {}, cloud_vol_lut_},
                {24, {}, cloud_detail_lut_},
                {25, {}, sky_trans_lut_},
                {27, {}, sky_view_lut_},
                {28, {}, sky_ibl_lut_},
            }};
            cmd->bind_resources(cres);
            cmd->draw(3);
            cmd->end_render_pass();
            sec_cloud_tex = sec_cloud_;
        }

        auto skip_sec_item = [&](const WorldDrawItem& item) noexcept -> bool {
            if (!sec_desc_.skip_at_pos) return false;
            const Vec3 ip{item.transform.m[3][0], item.transform.m[3][1], item.transform.m[3][2]};
            return math::length(ip - sec_desc_.skip_pos) < 0.05f;
        };

        // 2) Full Real-World Forward Pass (Physical Sky + Clouds + HDRI + 4K Sun Shadows + IBL + PBR + VGEO + Ocean)
        {
            rhi::RenderPassDesc spass;
            spass.back_buffer = false;
            spass.color = sec_hdr_;
            spass.depth = sec_depth_;
            spass.default_depth = false;
            spass.load_color = false;
            spass.load_depth = false;
            cmd->begin_render_pass(spass);

            if (!sec_pure_wire) {
                const rhi::TextureHandle hdri_tex = hdri_env_tex_.valid() ? hdri_env_tex_ : white_linear_;
                const std::array<rhi::ResourceBinding, 6> sky_res = {{
                    sec_frame_res,
                    {24, {}, cloud_detail_lut_},
                    {25, {}, sky_trans_lut_},
                    {27, {}, sky_view_lut_},
                    {29, {}, sec_cloud_tex},
                    {32, {}, hdri_tex},
                }};
                cmd->bind_pipeline(sky_pipeline_);
                cmd->bind_resources(sky_res);
                cmd->draw(3);
            }

            std::vector<rhi::ResourceBinding> sbase;
            sbase.reserve(24);
            sbase.push_back(sec_frame_res);
            sbase.push_back({1, {}, shadow_map_});
            sbase.push_back({5, {}, height_map_});
            sbase.push_back(lights_res);
            sbase.push_back(clusters_res);
            sbase.push_back(ies_res);
            sbase.push_back({24, {}, cloud_detail_lut_});
            sbase.push_back({25, {}, sky_trans_lut_});
            sbase.push_back({27, {}, sky_view_lut_});
            sbase.push_back({28, {}, sky_ibl_lut_});
            sbase.push_back({31, {}, env_spec_lut_});
            append_water_resources(sbase);

            auto& sres = draw_res_scratch_;
            if (sec_desc_.clay_override || sec_pure_wire) {
                // Uniform matte architectural clay (or fast depth fill for hidden-line Pure Wireframe)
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
                sres.assign(sbase.begin(), sbase.end());
                sres.insert(sres.end(), {{7, {}, clay_m.base_color},
                                         {8, {}, clay_m.metallic_roughness},
                                         {9, {}, clay_m.normal},
                                         {10, {}, clay_m.occlusion},
                                         {11, {}, clay_m.emissive}});
                const rhi::PipelineHandle pso[2] = {asset_opaque_pipeline_, asset_opaque_two_sided_pipeline_};
                for (bool two_sided : {false, true}) {
                    bool bound = false;
                    for (const WorldDrawItem& item : items) {
                        if (skip_sec_item(item)) continue;
                        if (valid_vgeo(item)) {
                            const GpuVGeo& vg = vgeos_[item.vgeo.id - 1];
                            bool vb_bound = false;
                            for (u32 si = 0; si < static_cast<u32>(vg.slices.size()); ++si) {
                                if (!vgeo_slice_visible(item, si)) continue;
                                const GpuVGeo::Slice& sl = vg.slices[si];
                                if (!sl.rt_indices.valid() || sl.rt_index_count < 3u) continue;
                                const MaterialId mid = vgeo_slice_material(item, sl);
                                const bool ds = item.two_sided || sl.two_sided ||
                                                (mid.valid() && mid.id <= materials_.size() && materials_[mid.id - 1].double_sided);
                                if (ds != two_sided) continue;
                                if (!bound) {
                                    cmd->bind_pipeline(pso[two_sided ? 1 : 0]);
                                    cmd->bind_resources(sres);
                                    bound = true;
                                }
                                if (!vb_bound) {
                                    cmd->bind_vertex_buffer(vg.vertices);
                                    const ObjectPush push = make_object_push(item, clay_m);
                                    cmd->push_constants(&push, sizeof(push));
                                    vb_bound = true;
                                }
                                cmd->bind_index_buffer(sl.rt_indices);
                                cmd->draw_indexed(sl.rt_index_count);
                            }
                            continue;
                        }
                        if (item.mesh.id == 0 || item.mesh.id > meshes_.size()) continue;
                        const bool ds = item.two_sided || (valid_material(item) && materials_[item.material.id - 1].double_sided);
                        if (ds != two_sided) continue;
                        if (!bound) {
                            cmd->bind_pipeline(pso[two_sided ? 1 : 0]);
                            cmd->bind_resources(sres);
                            bound = true;
                        }
                        const GpuMesh& gm = meshes_[item.mesh.id - 1];
                        const ObjectPush push = make_object_push(item, clay_m);
                        cmd->push_constants(&push, sizeof(push));
                        cmd->bind_vertex_buffer(gm.dynamic.empty() ? gm.vertices : gm.dynamic[slot]);
                        cmd->bind_index_buffer(gm.indices);
                        cmd->draw_indexed(gm.index_count);
                    }
                }
            } else {
                // Full Scene Lit: Procedural meshes (vertex colors, terrain, ocean, plaster/stone/clay)
                const rhi::PipelineHandle main_pso[2] = {main_pipeline_, main_two_sided_pipeline_};
                for (bool two_sided : {false, true}) {
                    bool bound = false;
                    for (const WorldDrawItem& item : items) {
                        if (skip_sec_item(item) || valid_vgeo(item) || item.material.valid()) continue;
                        if (item.mesh.id == 0 || item.mesh.id > meshes_.size() || item.two_sided != two_sided) continue;
                        if (!bound) {
                            cmd->bind_pipeline(main_pso[two_sided ? 1 : 0]);
                            cmd->bind_resources(sbase);
                            bound = true;
                        }
                        const GpuMesh& gm = meshes_[item.mesh.id - 1];
                        const ObjectPush push = make_procedural_push(item.transform);
                        cmd->push_constants(&push, sizeof(push));
                        cmd->bind_vertex_buffer(gm.dynamic.empty() ? gm.vertices : gm.dynamic[slot]);
                        cmd->bind_index_buffer(gm.indices);
                        cmd->draw_indexed(gm.index_count);
                    }
                }

                // Opaque & Alpha-Tested PBR Assets + VGEO slices
                const rhi::PipelineHandle op_pso[2] = {asset_opaque_pipeline_, asset_opaque_two_sided_pipeline_};
                const rhi::PipelineHandle al_pso[2] = {asset_pipeline_, asset_two_sided_pipeline_};
                for (bool alpha_tested : {false, true}) {
                    const auto& pso = alpha_tested ? al_pso : op_pso;
                    for (bool two_sided : {false, true}) {
                        bool bound = false;
                        for (const WorldDrawItem& item : items) {
                            if (skip_sec_item(item)) continue;
                            if (valid_vgeo(item)) {
                                const GpuVGeo& vg = vgeos_[item.vgeo.id - 1];
                                bool vb_bound = false;
                                for (u32 si = 0; si < static_cast<u32>(vg.slices.size()); ++si) {
                                    if (!vgeo_slice_visible(item, si)) continue;
                                    const GpuVGeo::Slice& sl = vg.slices[si];
                                    if (!sl.rt_indices.valid() || sl.rt_index_count < 3u) continue;
                                    const MaterialId mid = vgeo_slice_material(item, sl);
                                    if (!mid.valid() || mid.id > materials_.size()) continue;
                                    const PbrMaterial& m = materials_[mid.id - 1];
                                    if (is_forward_blend(m) || (m.alpha_cutoff > 0.0f || item.dissolve_clip) != alpha_tested) continue;
                                    const bool ds = item.two_sided || sl.two_sided || m.double_sided;
                                    if (ds != two_sided) continue;
                                    if (!bound) {
                                        cmd->bind_pipeline(pso[two_sided ? 1 : 0]);
                                        bound = true;
                                    }
                                    if (!vb_bound) {
                                        cmd->bind_vertex_buffer(vg.vertices);
                                        vb_bound = true;
                                    }
                                    sres.assign(sbase.begin(), sbase.end());
                                    sres.insert(sres.end(), {{7, {}, m.base_color},
                                                             {8, {}, m.metallic_roughness},
                                                             {9, {}, m.normal},
                                                             {10, {}, m.occlusion},
                                                             {11, {}, m.emissive}});
                                    cmd->bind_resources(sres);
                                    const ObjectPush push = make_object_push(item, m);
                                    cmd->push_constants(&push, sizeof(push));
                                    cmd->bind_index_buffer(sl.rt_indices);
                                    cmd->draw_indexed(sl.rt_index_count);
                                }
                                continue;
                            }
                            if (!valid_material(item) || item.mesh.id == 0 || item.mesh.id > meshes_.size()) continue;
                            const PbrMaterial& m = materials_[item.material.id - 1];
                            if (is_forward_blend(m) || (m.alpha_cutoff > 0.0f || item.dissolve_clip) != alpha_tested) continue;
                            const bool ds = item.two_sided || m.double_sided;
                            if (ds != two_sided) continue;
                            if (!bound) {
                                cmd->bind_pipeline(pso[two_sided ? 1 : 0]);
                                bound = true;
                            }
                            sres.assign(sbase.begin(), sbase.end());
                            sres.insert(sres.end(), {{7, {}, m.base_color},
                                                     {8, {}, m.metallic_roughness},
                                                     {9, {}, m.normal},
                                                     {10, {}, m.occlusion},
                                                     {11, {}, m.emissive}});
                            cmd->bind_resources(sres);
                            const GpuMesh& gm = meshes_[item.mesh.id - 1];
                            const ObjectPush push = make_object_push(item, m);
                            cmd->push_constants(&push, sizeof(push));
                            cmd->bind_vertex_buffer(gm.dynamic.empty() ? gm.vertices : gm.dynamic[slot]);
                            cmd->bind_index_buffer(gm.indices);
                            cmd->draw_indexed(gm.index_count);
                        }
                    }
                }

                // Transparent Optical Glass / Alpha-Blend pass (sampled against sky_view_lut_ to avoid HDR feedback loop)
                if (asset_blend_pipeline_.valid()) {
                    std::vector<rhi::ResourceBinding> bbase;
                    bbase.reserve(24);
                    bbase.push_back(sec_frame_res);
                    bbase.push_back({1, {}, shadow_map_});
                    bbase.push_back({2, {}, sky_view_lut_});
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
                    const rhi::PipelineHandle bpso[2] = {asset_blend_pipeline_, asset_blend_two_sided_pipeline_};
                    for (bool two_sided : {false, true}) {
                        bool bound = false;
                        for (const WorldDrawItem& item : items) {
                            if (skip_sec_item(item)) continue;
                            if (valid_vgeo(item)) {
                                const GpuVGeo& vg = vgeos_[item.vgeo.id - 1];
                                bool vb_bound = false;
                                for (u32 si = 0; si < static_cast<u32>(vg.slices.size()); ++si) {
                                    if (!vgeo_slice_visible(item, si)) continue;
                                    const GpuVGeo::Slice& sl = vg.slices[si];
                                    if (!sl.rt_indices.valid() || sl.rt_index_count < 3u) continue;
                                    const MaterialId mid = vgeo_slice_material(item, sl);
                                    if (!mid.valid() || mid.id > materials_.size()) continue;
                                    const PbrMaterial& m = materials_[mid.id - 1];
                                    if (!is_forward_blend(m)) continue;
                                    const bool ds = item.two_sided || sl.two_sided || m.double_sided;
                                    if (ds != two_sided) continue;
                                    if (!bound) { cmd->bind_pipeline(bpso[two_sided ? 1 : 0]); bound = true; }
                                    if (!vb_bound) { cmd->bind_vertex_buffer(vg.vertices); vb_bound = true; }
                                    sres.assign(bbase.begin(), bbase.end());
                                    sres.insert(sres.end(), {{7, {}, m.base_color}, {8, {}, m.metallic_roughness},
                                                             {9, {}, m.normal}, {10, {}, m.occlusion}, {11, {}, m.emissive}});
                                    cmd->bind_resources(sres);
                                    const ObjectPush push = make_object_push(item, m);
                                    cmd->push_constants(&push, sizeof(push));
                                    cmd->bind_index_buffer(sl.rt_indices);
                                    cmd->draw_indexed(sl.rt_index_count);
                                }
                                continue;
                            }
                            if (!valid_material(item) || item.mesh.id == 0 || item.mesh.id > meshes_.size()) continue;
                            const PbrMaterial& m = materials_[item.material.id - 1];
                            if (!is_forward_blend(m)) continue;
                            const bool ds = item.two_sided || m.double_sided;
                            if (ds != two_sided) continue;
                            if (!bound) { cmd->bind_pipeline(bpso[two_sided ? 1 : 0]); bound = true; }
                            sres.assign(bbase.begin(), bbase.end());
                            sres.insert(sres.end(), {{7, {}, m.base_color}, {8, {}, m.metallic_roughness},
                                                     {9, {}, m.normal}, {10, {}, m.occlusion}, {11, {}, m.emissive}});
                            cmd->bind_resources(sres);
                            const GpuMesh& gm = meshes_[item.mesh.id - 1];
                            const ObjectPush push = make_object_push(item, m);
                            cmd->push_constants(&push, sizeof(push));
                            cmd->bind_vertex_buffer(gm.dynamic.empty() ? gm.vertices : gm.dynamic[slot]);
                            cmd->bind_index_buffer(gm.indices);
                            cmd->draw_indexed(gm.index_count);
                        }
                    }
                }
            }
            cmd->end_render_pass();
        }

        // 3) Optional Hidden-Line Hardware Wireframe Pass (Pure Wireframe or Lit + Wireframe Overlay!)
        if (sec_want_wire && wireframe_pipeline_.valid()) {
            rhi::RenderPassDesc wf_pass;
            wf_pass.back_buffer = false;
            wf_pass.color = sec_hdr_;
            wf_pass.depth = sec_depth_;
            wf_pass.default_depth = false;
            wf_pass.load_color = !sec_pure_wire;
            wf_pass.load_depth = true;
            wf_pass.clear.color[0] = 0.032f;
            wf_pass.clear.color[1] = 0.042f;
            wf_pass.clear.color[2] = 0.058f;
            wf_pass.clear.color[3] = 1.0f;
            cmd->begin_render_pass(wf_pass);
            cmd->bind_pipeline(wireframe_pipeline_);
            std::vector<rhi::ResourceBinding> wf_res = {sec_frame_res};
            append_water_resources(wf_res);
            cmd->bind_resources(wf_res);
            for (const WorldDrawItem& item : items) {
                if (skip_sec_item(item)) continue;
                if (valid_vgeo(item)) {
                    const GpuVGeo& vg = vgeos_[item.vgeo.id - 1];
                    ObjectPush pc{};
                    pc.model = item.transform;
                    cmd->push_constants(&pc, sizeof(pc));
                    cmd->bind_vertex_buffer(vg.vertices);
                    for (u32 si = 0; si < static_cast<u32>(vg.slices.size()); ++si) {
                        if (!vgeo_slice_visible(item, si)) continue;
                        const GpuVGeo::Slice& sl = vg.slices[si];
                        if (!sl.rt_indices.valid() || sl.rt_index_count < 3u) continue;
                        cmd->bind_index_buffer(sl.rt_indices);
                        cmd->draw_indexed(sl.rt_index_count);
                    }
                    continue;
                }
                if (item.mesh.id == 0 || item.mesh.id > meshes_.size()) continue;
                const GpuMesh& gm = meshes_[item.mesh.id - 1];
                ObjectPush pc{};
                pc.model = item.transform;
                cmd->push_constants(&pc, sizeof(pc));
                cmd->bind_vertex_buffer(gm.dynamic.empty() ? gm.vertices : gm.dynamic[slot]);
                cmd->bind_index_buffer(gm.indices);
                cmd->draw_indexed(gm.index_count);
            }
            cmd->end_render_pass();
        }

        // 3.5) Composite the SAME Real-Time 3D Volumetric Explosion & Fire from the Secondary Camera's angle!
        if (!sec_pure_wire && (exp_gpu_.frame_active || exp_gpu_.aaa_active || exp_gpu_.pyro_active)) {
            render_explosion_volume(cmd, frame_slot, sec_hdr_, sec_depth_, scam, settings, {sec_w_, sec_h_}, true);
        }

        // 4) Exact Exposure + AgX / ACES / NOVA Filmic Tonemap + FXAA -> sec_ldr_ (RGBA8_sRGB)!
        {
            rhi::RenderPassDesc ppass;
            ppass.back_buffer = false;
            ppass.color = sec_ldr_;
            ppass.default_depth = false;
            ppass.load_color = false;
            cmd->begin_render_pass(ppass);
            cmd->bind_pipeline(post_capture_pipeline_);
            const std::array<rhi::ResourceBinding, 7> pres = {{
                sec_frame_res,
                {2, {}, sec_hdr_},
                {3, {}, sec_depth_},
                {4, {}, white_linear_},
                {6, {}, white_linear_},
                {49, {}, ae_cur},
                {53, {}, white_linear_},
            }};
            cmd->bind_resources(pres);
            cmd->draw(3);
            cmd->end_render_pass();
        }
    }
