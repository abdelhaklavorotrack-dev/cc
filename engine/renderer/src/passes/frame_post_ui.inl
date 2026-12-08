    // ---- 3.25 GPU Volumetric Particle Pass (HDR Blackbody Fire, FBM Smoke Plumes, Shockwave Dust, Missile Trails)
    // 0.00 ms GPU overhead when settings.particles is empty!
    if (!settings.particles.empty() && particle_pipeline_.valid()) {
        GpuScope s(cmd, "vfx_particles");
        const usize n_pt = std::min<usize>(settings.particles.size(), 1024u);
        std::vector<u32> order(n_pt);
        for (usize i = 0; i < n_pt; ++i) order[i] = static_cast<u32>(i);
        std::sort(order.begin(), order.end(), [&](u32 a, u32 b) {
            // The editor ground grid (kind 5) is drawn first: everything else blends over it.
            const bool ga = settings.particles[a].kind > 4.5f && settings.particles[a].kind < 5.5f;
            const bool gb = settings.particles[b].kind > 4.5f && settings.particles[b].kind < 5.5f;
            if (ga != gb) return ga;
            const Vec3 da = settings.particles[a].position - camera.position;
            const Vec3 db = settings.particles[b].position - camera.position;
            return math::dot(da, da) > math::dot(db, db); // back-to-front alpha blend
        });

        const Vec3 cam_fwd_p = math::normalize(camera.target - camera.position);
        const Vec3 cam_right_p = math::normalize(math::cross(cam_fwd_p, camera.up));
        const Vec3 cam_up_p = math::cross(cam_right_p, cam_fwd_p);

        std::vector<Vertex> verts;
        verts.reserve(n_pt * 6u);
        for (u32 idx : order) {
            const auto& pt = settings.particles[idx];
            if (pt.radius <= 1e-4f || pt.color.w <= 1e-3f) continue;
            const bool ground_ring = (pt.kind > 0.5f && pt.kind < 1.5f) || (pt.kind > 4.5f && pt.kind < 5.5f); // ring | grid
            const Vec3 rx = (ground_ring ? Vec3{1.0f, 0.0f, 0.0f} : cam_right_p) * pt.radius;
            const Vec3 ry = (ground_ring ? Vec3{0.0f, 0.0f, 1.0f} : cam_up_p) * pt.radius;
            const Vec3 p00 = pt.position - rx - ry;
            const Vec3 p10 = pt.position + rx - ry;
            const Vec3 p11 = pt.position + rx + ry;
            const Vec3 p01 = pt.position - rx + ry;
            const Vec3 enc_n{pt.heat, pt.age, pt.seed};
            const math::Vec4 enc_t{pt.kind, pt.radius, 0.0f, 1.0f}; // grid: tangent.y = radius = fade distance
            auto mk = [&](const Vec3& p, f32 u, f32 v) {
                Vertex vx{};
                vx.position = p;
                vx.normal = enc_n;
                vx.uv = {u, v};
                vx.tangent = enc_t;
                vx.color = pt.color;
                return vx;
            };
            verts.push_back(mk(p00, -1.0f, -1.0f));
            verts.push_back(mk(p10,  1.0f, -1.0f));
            verts.push_back(mk(p11,  1.0f,  1.0f));
            verts.push_back(mk(p00, -1.0f, -1.0f));
            verts.push_back(mk(p11,  1.0f,  1.0f));
            verts.push_back(mk(p01, -1.0f,  1.0f));
        }

        if (!verts.empty()) {
            if (particle_vb_.size() <= frame_slot) {
                particle_vb_.resize(frame_slot + 1);
                particle_vb_cap_.resize(frame_slot + 1, 0u);
            }
            const u32 vcount = static_cast<u32>(verts.size());
            if (!particle_vb_[frame_slot].valid() || particle_vb_cap_[frame_slot] < vcount) {
                device_.destroy(particle_vb_[frame_slot]);
                const u32 cap = std::max(vcount, 6144u);
                rhi::BufferDesc bdesc{};
                bdesc.size = static_cast<usize>(cap) * sizeof(Vertex);
                bdesc.usage = rhi::BufferUsage::Vertex;
                bdesc.device_local = false;
                particle_vb_[frame_slot] = device_.create_buffer(bdesc);
                particle_vb_cap_[frame_slot] = cap;
            }
            if (particle_vb_[frame_slot].valid()) {
                device_.update_buffer(particle_vb_[frame_slot], verts.data(),
                                      static_cast<usize>(vcount) * sizeof(Vertex));
                rhi::RenderPassDesc pt_pass;
                pt_pass.back_buffer = false;
                pt_pass.color = lit_target_;
                pt_pass.depth = cur_depth;
                pt_pass.default_depth = false;
                pt_pass.load_color = true;
                pt_pass.load_depth = true;
                cmd->begin_render_pass(pt_pass);
                cmd->bind_pipeline(particle_pipeline_);
                std::vector<rhi::ResourceBinding> pt_res = {{0, frame_buffer, {}}};
                append_water_resources(pt_res);
                cmd->bind_resources(pt_res);
                ObjectPush pc{};
                pc.model = math::Mat4::identity();
                cmd->push_constants(&pc, sizeof(pc));
                cmd->bind_vertex_buffer(particle_vb_[frame_slot]);
                cmd->draw(vcount);
                cmd->end_render_pass();
            }
        }
    }

    if (!object_motion_written) {
        velocity_pass(cur_depth); // raster path: after main_forward, before TAA / DLSS motion vectors
    }
    // ---- 3.5 NVIDIA DLSS Ray Reconstruction / Super Resolution / DLAA or TAA resolve; everything after reads `resolved`.
    if (use_pt_rr && rt_) {
        {
            GpuScope s(cmd, "dlss_rr_mv");
            fullscreen_pass(dlss_mv_, motion_vec_pipeline_, {{3, {}, cur_depth}});
        }
        rhi::DlssRREvalDesc rr{};
        rr.color = lit_target_;
        rr.depth = cur_depth;
        rr.motion_vectors = dlss_mv_;
        rr.normals = rt_->pt_guide_normal;
        rr.diffuse_albedo = rt_->pt_guide_albedo;
        rr.specular_albedo = rt_->pt_guide_specular;
        rr.output = dlss_output_;
        rr.render_extent = extent;
        rr.output_extent = vp_output;
        rr.quality = dlss_q;
        rr.jitter_x = -dlss_jitter_px[0];
        rr.jitter_y = -dlss_jitter_px[1];
        rr.frame_time_ms = device_.last_gpu_frame_ms() > 0.0 ? static_cast<f32>(device_.last_gpu_frame_ms()) : 16.6f;
        rr.reset = !prev_valid_ || !rr_was_active_;
        bool rr_ok = false;
        {
            GpuScope s(cmd, "dlss_rr");
            rr_ok = cmd->evaluate_dlss_rr(rr);
        }
        if (rr_ok) {
            resolved = dlss_output_;
            rr_was_active_ = true;
            taa_valid_ = false;
            ++taa_frame_;
        } else {
            rr_was_active_ = false;
            resolved = lit_target_;
        }
    } else if (use_dlss) {
        rr_was_active_ = false;
        {
            GpuScope s(cmd, "dlss_mv");
            fullscreen_pass(dlss_mv_, motion_vec_pipeline_, {{3, {}, cur_depth}});
        }
        // Reactive mask from the main-pass material classes (water / glass); the path tracer packs its
        // G-buffer differently, so it runs without one.
        const bool use_reactive = !use_pt && dlss_reactive_.valid() && dlss_reactive_pipeline_.valid();
        if (use_reactive) {
            GpuScope s(cmd, "dlss_reactive");
            fullscreen_pass(dlss_reactive_, dlss_reactive_pipeline_, {{2, {}, hdr_target_}});
        }
        rhi::DlssEvalDesc eval{};
        eval.reactive_mask = use_reactive ? dlss_reactive_ : rhi::TextureHandle{};
        eval.color = lit_target_;
        eval.depth = cur_depth;
        eval.motion_vectors = dlss_mv_;
        eval.output = dlss_output_;
        eval.render_extent = extent;
        eval.output_extent = vp_output;
        eval.quality = dlss_q;
        // Projection shifts screen coords by (+jx, +jy) px, so pixel centers sample (-jx, -jy);
        // NVIDIA NGX DLSS spec requires the negated sub-pixel jitter offset (-jx, -jy)!
        eval.jitter_x = -dlss_jitter_px[0];
        eval.jitter_y = -dlss_jitter_px[1];
        eval.frame_time_ms = device_.last_gpu_frame_ms() > 0.0 ? static_cast<f32>(device_.last_gpu_frame_ms()) : 16.6f;
        eval.reset = !prev_valid_ || !dlss_was_active_;
        bool dlss_ok = false;
        {
            GpuScope s(cmd, "dlss");
            dlss_ok = cmd->evaluate_dlss(eval);
        }
        if (dlss_ok) {
            resolved = dlss_output_;
            dlss_was_active_ = true;
            taa_valid_ = false;
            ++taa_frame_;
        } else {
            stats_.upscaler = Upscaler::Off;
            dlss_was_active_ = false;
        rr_was_active_ = false;
        }
    } else if (use_taa) {
        dlss_was_active_ = false;
        rr_was_active_ = false;
        GpuScope s(cmd, "taa");
        const u32 cur = depth_cur;
        if (!taa_valid_) {
            rhi::RenderPassDesc pass; // make the unused history (+ prev_depth if non-RT) shader-readable
            pass.back_buffer = false;
            pass.color = taa_history_[depth_prev];
            pass.default_depth = false;
            if (!use_rt) {
                pass.depth = prev_depth;
            }
            cmd->begin_render_pass(pass);
            cmd->end_render_pass();
        }
        fullscreen_pass(taa_history_[cur], taa_pipeline_,
                        {{2, {}, lit_target_},
                         {3, {}, cur_depth},
                         {6, {}, taa_history_[depth_prev]},
                         {15, {}, prev_depth}});
        resolved = taa_history_[cur];
        taa_valid_ = true;
        ++taa_frame_;
    } else {
        dlss_was_active_ = false;
        rr_was_active_ = false;
        taa_valid_ = false;
    }
    prev_view_proj_ = view_proj;
    prev_valid_ = true;

    // ---- 3.9 Optional Real-Time Vulkan Hardware Wireframe (Pure Wireframe or Lit + Wireframe Overlay)
    if (settings.viewport_shading != ViewportShading::Lit && wireframe_pipeline_.valid()) {
        GpuScope s(cmd, "wireframe");
        rhi::RenderPassDesc wf_pass;
        wf_pass.back_buffer = false;
        wf_pass.color = resolved;
        wf_pass.depth = cur_depth;
        wf_pass.default_depth = false;
        wf_pass.load_color = (settings.viewport_shading == ViewportShading::WireframeOverlay);
        wf_pass.load_depth = true;
        wf_pass.clear.color[0] = 0.032f;
        wf_pass.clear.color[1] = 0.042f;
        wf_pass.clear.color[2] = 0.058f;
        wf_pass.clear.color[3] = 1.0f;
        cmd->begin_render_pass(wf_pass);
        cmd->bind_pipeline(wireframe_pipeline_);
        std::vector<rhi::ResourceBinding> wf_res = {{0, frame_buffer, {}}};
        append_water_resources(wf_res);
        cmd->bind_resources(wf_res);
        for (const VisibleDraw& d : visible_draws) {
            const WorldDrawItem& item = items[d.idx];
            const GpuMesh& m = meshes_[item.mesh.id - 1];
            ObjectPush pc{};
            pc.model = item.transform;
            cmd->push_constants(&pc, sizeof(pc));
            cmd->bind_vertex_buffer(m.dynamic.empty() ? m.vertices : m.dynamic[slot]);
            cmd->bind_index_buffer(m.indices);
            cmd->draw_indexed(m.index_count);
        }
        if (frame_slot < vgeo_indirect_buffers_.size() && vgeo_indirect_buffers_[frame_slot].valid()) {
            for (const PreparedVGeo& pv : prepared_vgeos) {
                const GpuVGeo& g = vgeos_[pv.vgeo_idx];
                const WorldDrawItem& item = items[pv.item_idx];
                ObjectPush pc{};
                pc.model = item.transform;
                cmd->push_constants(&pc, sizeof(pc));
                cmd->bind_vertex_buffer(g.vertices);
                cmd->bind_index_buffer(g.indices);
                for (u32 si = pv.slice_begin; si < pv.slice_end; ++si) {
                    const VGeoSliceRange& sr = vgeo_slices_scratch_[si];
                    if (sr.cmd_count == 0) continue;
                    cmd->draw_indexed_indirect(
                        vgeo_indirect_buffers_[frame_slot],
                        static_cast<usize>(sr.cmd_offset) * sizeof(rhi::DrawIndexedIndirectCommand), sr.cmd_count);
                }
            }
        }
        cmd->end_render_pass();
    }

    // ---- 3.95 Real-Time 3D Volumetric Explosion & Continuous Fire Raymarcher + GPU Particles (BEFORE bloom!)
    if ((exp_gpu_.frame_active || exp_gpu_.aaa_active || exp_gpu_.pyro_active) && settings.viewport_shading != ViewportShading::Wireframe) {
        render_explosion_volume(cmd, frame_slot, resolved, cur_depth, camera, settings, extent, false);
    }

    // ---- 4. bloom: 13-tap Jimenez bright pass at quarter resolution + 2x separable 13-tap Gaussian blur
    {
        GpuScope s(cmd, "bloom");
        fullscreen_pass(bloom_a_, bloom_down_pipeline_, {{6, {}, resolved}});
        for (int pass = 0; pass < 2; ++pass) {
            fullscreen_pass(bloom_b_, bloom_blur_h_pipeline_, {{6, {}, bloom_a_}});
            fullscreen_pass(bloom_a_, bloom_blur_v_pipeline_, {{6, {}, bloom_b_}});
        }
    }

    // ---- 4.5 Fast Half-Res Selection Silhouette Mask (only when an object is selected; < 0.02ms!)
    const bool draw_selection = (fd.aa_params[1] > 0.5f);
    if (draw_selection) {
        GpuScope s(cmd, "selection_mask");
        rhi::RenderPassDesc spass;
        spass.back_buffer = false;
        spass.color = selection_mask_;
        spass.default_depth = false;
        spass.load_color = false;
        spass.clear.color[0] = 0.0f;
        spass.clear.color[1] = 0.0f;
        spass.clear.color[2] = 0.0f;
        spass.clear.color[3] = 0.0f;
        cmd->begin_render_pass(spass);
        cmd->bind_pipeline(selection_mask_pipeline_);
        std::vector<rhi::ResourceBinding> sres = {{0, frame_buffer, {}}, {7, {}, white_srgb_}};
        append_water_resources(sres);
        cmd->bind_resources(sres);
        for (const VisibleDraw& d : visible_draws) {
            const WorldDrawItem& item = items[d.idx];
            if (!item.selected) continue;
            const GpuMesh& m = meshes_[item.mesh.id - 1];
            ObjectPush pc{};
            if (item.material.valid() && item.material.id <= materials_.size()) {
                const PbrMaterial& mat = materials_[item.material.id - 1];
                sres[1] = {7, {}, mat.base_color};
                cmd->bind_resources(sres);
                pc = make_object_push(item, mat);
            } else {
                sres[1] = {7, {}, white_srgb_};
                cmd->bind_resources(sres);
                pc.model = item.transform;
            }
            cmd->push_constants(&pc, sizeof(pc));
            cmd->bind_vertex_buffer(m.dynamic.empty() ? m.vertices : m.dynamic[slot]);
            cmd->bind_index_buffer(m.indices);
            cmd->draw_indexed(m.index_count);
        }
        if (frame_slot < vgeo_indirect_buffers_.size() && vgeo_indirect_buffers_[frame_slot].valid()) {
            for (const PreparedVGeo& pv : prepared_vgeos) {
                const WorldDrawItem& item = items[pv.item_idx];
                if (!item.selected) continue;
                const GpuVGeo& g = vgeos_[pv.vgeo_idx];
                cmd->bind_vertex_buffer(g.vertices);
                cmd->bind_index_buffer(g.indices);
                for (u32 si = pv.slice_begin; si < pv.slice_end; ++si) {
                    const VGeoSliceRange& sr = vgeo_slices_scratch_[si];
                    if (sr.cmd_count == 0) continue;
                    const MaterialId mid = vgeo_slice_material(item, g.slices[sr.slice_idx]);
                    ObjectPush pc{};
                    if (mid.valid() && mid.id <= materials_.size()) {
                        const PbrMaterial& mat = materials_[mid.id - 1];
                        sres[1] = {7, {}, mat.base_color};
                        cmd->bind_resources(sres);
                        pc = make_object_push(item, mat);
                    } else {
                        sres[1] = {7, {}, white_srgb_};
                        cmd->bind_resources(sres);
                        pc.model = item.transform;
                    }
                    cmd->push_constants(&pc, sizeof(pc));
                    cmd->draw_indexed_indirect(
                        vgeo_indirect_buffers_[frame_slot],
                        static_cast<usize>(sr.cmd_offset) * sizeof(rhi::DrawIndexedIndirectCommand), sr.cmd_count);
                }
            }
        }
        cmd->end_render_pass();
    }

    // ---- 4.5 eye adaptation: meter the resolved HDR frame and adapt the 1x1 exposure state over time
    rhi::TextureHandle ae_cur = white_linear_; // white_linear_ carries no valid tag -> post meters directly
    if (ae_adapt_pipeline_.valid()) {
        if (!ae_tex_[0].valid()) {
            ae_tex_[0] = device_.create_texture({1, 1, rhi::Format::RGBA32_Float, true, true});
            ae_tex_[1] = device_.create_texture({1, 1, rhi::Format::RGBA32_Float, true, true});
            ae_idx_ = 0;
            if (ae_tex_[0].valid()) {
                // Transition ae_tex_[0] from UNDEFINED -> SHADER_READ_ONLY_OPTIMAL with (0,0,0,0) before first sample!
                rhi::RenderPassDesc ae_init;
                ae_init.back_buffer = false;
                ae_init.color = ae_tex_[0];
                ae_init.default_depth = false;
                cmd->begin_render_pass(ae_init);
                cmd->end_render_pass();
            }
        }
        if (ae_tex_[0].valid() && ae_tex_[1].valid()) {
            GpuScope s(cmd, "eye_adapt");
            const u32 prev_i = ae_idx_;
            ae_idx_ ^= 1u;
            fullscreen_pass(ae_tex_[ae_idx_], ae_adapt_pipeline_, {{2, {}, resolved}, {50, {}, ae_tex_[prev_i]}});
            ae_cur = ae_tex_[ae_idx_];
        }
    }

    // ---- 4.8 Cinematic 3-Pass Half-Res Bokeh Depth-of-Field (only when DOF > 0; zero dots, liquid-smooth cinema bokeh!)
    rhi::TextureHandle dof_tex = white_linear_;
    if (fd.dof_params[0] > 0.001f && dof_a_.valid() && dof_b_.valid() &&
        dof_prefilter_pipeline_.valid() && dof_gather_pipeline_.valid() && dof_fill_pipeline_.valid()) {
        GpuScope s(cmd, "cinema_dof");
        fullscreen_pass(dof_a_, dof_prefilter_pipeline_,
                        {{2, {}, resolved}, {3, {}, cur_depth}, {4, {}, bloom_a_}, {49, {}, ae_cur}});
        fullscreen_pass(dof_b_, dof_gather_pipeline_, {{6, {}, dof_a_}});
        fullscreen_pass(dof_a_, dof_fill_pipeline_, {{6, {}, dof_b_}});
        dof_tex = dof_a_;
    }

    // ---- 5. tonemap + FXAA + CAS + optical lens FX + selection glow into the back buffer
    {
        GpuScope s(cmd, "post_tonemap");
        const rhi::TextureHandle sel_tex = draw_selection ? selection_mask_ : white_linear_;
        if (capture_ldr_target_.valid() && post_capture_pipeline_.valid()) {
            fullscreen_pass(capture_ldr_target_, post_capture_pipeline_,
                            {{2, {}, resolved}, {3, {}, cur_depth}, {4, {}, bloom_a_}, {6, {}, sel_tex}, {49, {}, ae_cur}, {53, {}, dof_tex}});
        }
        // NOVA-CineStream Zero-Stall Streaming Video Tap (clean viewport, zero UI, 60fps smart frame pacer!)
        if (stream_active_ && !cap_mode && stream_ldr_.valid() && post_capture_pipeline_.valid() &&
            cur_slot < stream_slot_pending_.size()) {
            const f64 now_s = std::chrono::duration<f64>(std::chrono::steady_clock::now().time_since_epoch()).count();
            if (stream_next_time_sec_ <= 0.0 || now_s >= stream_next_time_sec_) {
                if (stream_next_time_sec_ <= 0.0 || (now_s - stream_next_time_sec_) > 0.25) {
                    stream_next_time_sec_ = now_s + stream_interval_sec_;
                } else {
                    stream_next_time_sec_ += stream_interval_sec_;
                }
                fullscreen_pass(stream_ldr_, post_capture_pipeline_,
                                {{2, {}, resolved}, {3, {}, cur_depth}, {4, {}, bloom_a_}, {6, {}, white_linear_}, {49, {}, ae_cur}, {53, {}, dof_tex}});
                cmd->copy_texture_to_readback(stream_ldr_, cur_slot);
                stream_slot_pending_[cur_slot] = true;
                stream_slot_time_[cur_slot] = now_s;
            }
        }
        if (has_sub_vp) {
            rhi::RenderPassDesc pass;
            pass.back_buffer = true;
            pass.default_depth = false;
            pass.load_color = false;
            pass.clear.color[0] = 0.032f;
            pass.clear.color[1] = 0.036f;
            pass.clear.color[2] = 0.046f;
            pass.clear.color[3] = 1.0f;
            cmd->begin_render_pass(pass);
            // Back buffer is ALWAYS full output resolution (not reduced DLSS render `extent`!)
            const f32 out_w = static_cast<f32>(output.width);
            const f32 out_h = static_cast<f32>(output.height);
            const f32 vx = std::clamp(settings.viewport_rect.x, 0.0f, out_w);
            const f32 vy = std::clamp(settings.viewport_rect.y, 0.0f, out_h);
            const f32 vw = std::clamp(settings.viewport_rect.z, 1.0f, std::max(1.0f, out_w - vx));
            const f32 vh = std::clamp(settings.viewport_rect.w, 1.0f, std::max(1.0f, out_h - vy));
            cmd->set_viewport(vx, vy, vw, vh);
            cmd->set_scissor(static_cast<i32>(vx), static_cast<i32>(vy), static_cast<u32>(vw), static_cast<u32>(vh));
            cmd->bind_pipeline(post_pipeline_);
            const std::array<rhi::ResourceBinding, 7> res = {{
                {0, frame_buffer, {}},
                {2, {}, resolved},
                {3, {}, cur_depth},
                {4, {}, bloom_a_},
                {6, {}, sel_tex},
                {49, {}, ae_cur},
                {53, {}, dof_tex},
            }};
            cmd->bind_resources(res);
            cmd->draw(3);
            cmd->set_viewport(0.0f, 0.0f, out_w, out_h);
            cmd->set_scissor(0, 0, output.width, output.height);
            cmd->end_render_pass();
        } else {
            fullscreen_pass({}, post_pipeline_, {{2, {}, resolved}, {3, {}, cur_depth}, {4, {}, bloom_a_}, {6, {}, sel_tex}, {49, {}, ae_cur}, {53, {}, dof_tex}});
        }
    }

    last_resolved_hdr_ = resolved;

    #include "passes/frame_secondary_view.inl"

    // ---- 5.5 Hardware GPU LookDev Studio Previews (Native 1:1 / SSAA sharp PBR + Glass + Wireframe!)
    {
        GpuScope s(cmd, "studio_lookdev");
        render_studio_previews(*cmd, slot);
    }

    // ---- 6. optional crisp native 2K UI & 3D gizmo overlay (NOVA Craft Studio)
    if (overlay) {
        GpuScope s(cmd, "ui_overlay");
        overlay(*cmd);
    }

