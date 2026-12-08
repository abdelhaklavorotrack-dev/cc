    // ---- NOVA Lumina RT: gather TLAS instances (static, opaque, shadow-casting meshes). Everything
    // else that casts (skinned, alpha-tested) goes to a small hybrid shadow map so nothing is lost.
    const bool use_rt = rt_ && settings.ray_tracing && ensure_rt_targets(extent);
    const usize frame_slot = frame_counter_ % frame_buffers_.size();

    // ---- Per-object motion bookkeeping: previous transform per object (motion_id, or mesh id + draw order) and
    // deformation of dynamic meshes (vertex version changed since the last frame).
    {
        motion_cur_xf_.clear();
        motion_key_count_.clear();
        motion_slot_.assign(items.size(), -1);
        motion_item_key_.assign(items.size(), 0u);
        motion_prev_.clear();
        motion_deform_.clear();
        u32 motion_scene_count = 0;
        for (GpuMesh& gm : meshes_) {
            if (gm.dynamic.empty() || gm.last_motion_frame == frame_counter_) continue;
            gm.last_motion_frame = frame_counter_;
            gm.prev_frame_version = gm.frame_version;
            gm.frame_version = gm.version;
        }
        for (usize i = 0; i < items.size(); ++i) {
            const WorldDrawItem& item = items[i];
            if (item.mesh.id == 0 || item.mesh.id > meshes_.size()) continue;
            u64 key = item.motion_id;
            if (key == 0u) {
                const u32 nth = motion_key_count_[item.mesh.id]++;
                key = (1ull << 63) | (static_cast<u64>(item.mesh.id) << 20) | static_cast<u64>(nth & 0xFFFFFu);
            } else {
                // Several items can share one object id (material slots): disambiguate by mesh.
                key ^= static_cast<u64>(item.mesh.id) * 0x9E3779B97F4A7C15ull;
            }
            motion_cur_xf_[key] = item.transform;
            motion_item_key_[i] = key;
            const GpuMesh& gm = meshes_[item.mesh.id - 1];
            const bool deform = !gm.dynamic.empty() && gm.frame_version != gm.prev_frame_version &&
                                gm.prev_frame_version != 0u;
            bool rigid = false;
            Mat4 prev = item.transform;
            if (const auto it = motion_prev_xf_.find(key); it != motion_prev_xf_.end()) {
                const Mat4& pm = it->second;
                f32 diff = 0.0f;
                for (int c = 0; c < 4; ++c) {
                    for (int r = 0; r < 4; ++r) diff = std::max(diff, std::abs(pm.m[c][r] - item.transform.m[c][r]));
                }
                const Vec3 dt{pm.m[3][0] - item.transform.m[3][0], pm.m[3][1] - item.transform.m[3][1],
                              pm.m[3][2] - item.transform.m[3][2]};
                // Teleports (> 25 m in a frame) are cuts, not motion: no smear, history is rejected by depth.
                if (diff > 1e-6f && math::length(dt) < 25.0f) {
                    rigid = true;
                    prev = pm;
                }
            }
            if (!rigid && !deform) continue;
            // A first-person viewmodel moves with the camera every frame (sway): it gets motion vectors, but it
            // must not stop idle-camera accumulation of the world behind it.
            const Vec3 obj{item.transform.m[3][0], item.transform.m[3][1], item.transform.m[3][2]};
            if (math::length(obj - camera.position) > 1.0f) ++motion_scene_count;
            motion_slot_[i] = static_cast<i32>(motion_prev_.size());
            motion_prev_.push_back(prev);
            motion_deform_.push_back(deform ? 1u : 0u);
        }
        std::swap(motion_prev_xf_, motion_cur_xf_);
        motion_count_ = static_cast<u32>(motion_prev_.size());
        motion_scene_count_ = motion_scene_count;
    }
    auto valid_material = [&](const WorldDrawItem& item) {
        return item.material.valid() && item.material.id <= materials_.size();
    };
    auto valid_vgeo = [&](const WorldDrawItem& item) {
        return item.vgeo.valid() && item.vgeo.id <= vgeos_.size();
    };
    auto vgeo_slice_visible = [&](const WorldDrawItem& item, u32 si) noexcept -> bool {
        return si >= 64u || ((item.vgeo_slice_mask & (1ull << si)) != 0ull);
    };
    auto vgeo_slice_material = [&](const WorldDrawItem& item, const GpuVGeo::Slice& sl) -> MaterialId {
        return valid_material(item) ? item.material : sl.material;
    };
    // Under Hardware RT / Path Tracing, smooth transmissive optical glass (transmission >= 0.50, rough <= 0.35)
    // enters the TLAS + opaque depth prepass for multi-bounce Snell glass_rt & Cycles caustic shadow transmittance!
    auto is_forward_blend = [&](const PbrMaterial& pm) noexcept {
        if (!pm.alpha_blend) return false;
        if (use_rt && pm.transmission_factor >= 0.50f && pm.roughness <= 0.35f) return false;
        return true;
    };
    auto vgeo_slice_in_tlas = [&](const WorldDrawItem& item, const GpuVGeo::Slice& sl) {
        if (!item.casts_shadow || !sl.blas.valid() || item.dissolve_clip) {
            return false;
        }
        const MaterialId mid = vgeo_slice_material(item, sl);
        if (!mid.valid() || mid.id > materials_.size()) return true;
        const PbrMaterial& pm = materials_[mid.id - 1];
        return !is_forward_blend(pm) && pm.alpha_cutoff <= 0.0f;
    };
    auto in_tlas = [&](const WorldDrawItem& item) {
        if (valid_vgeo(item) || item.mesh.id == 0 || item.mesh.id > meshes_.size() || !item.casts_shadow || item.dissolve_clip) {
            return false;
        }
        const GpuMesh& gm = meshes_[item.mesh.id - 1];
        if (!gm.dynamic.empty()) {
            if (gm.gpu_owned || frame_slot >= gm.dyn_blas.size() || !gm.dyn_blas[frame_slot].valid()) {
                return false;
            }
        } else if (!gm.blas.valid()) {
            return false;
        }
        if (!valid_material(item)) return true;
        const PbrMaterial& pm = materials_[item.material.id - 1];
        return !is_forward_blend(pm) && pm.alpha_cutoff <= 0.0f;
    };
    bool hybrid_shadows = false;
    bool tlas_has_glass = false;
    u64 tlas_hash = 0;
    // NOVA DIV: world_hash = the TLAS minus everything that moves. History (idle / PT-still accumulation) is keyed on
    // it, so an animating pawn or an opening door no longer throws away the converged image of the whole screen;
    // their light-transport reach is uploaded as Dynamic Influence Volumes and rejected per pixel instead.
    u64 world_hash = 0;
    std::vector<std::array<f32, 4>> div_vols;
    bool div_overflow = false;
    constexpr u32 kDivCooldownFrames = 45u;   // keep a mover's volume alive ~0.75 s after it stops (shadow settle)
    constexpr f32 kDivMaxRadius = 48.0f;      // larger than this = treat as a global change (old behaviour)
    if (use_rt) {
        RtState& rt = *rt_;
        rt.tlas_scratch.clear();
        rt.gpu_scratch.clear();
        tlas_hash = 14695981039346656037ull;
        world_hash = 14695981039346656037ull;
        for (const WorldDrawItem& item : items) {
            if (valid_vgeo(item)) {
                if (!item.casts_shadow) {
                    continue;
                }
                const GpuVGeo& vg = vgeos_[item.vgeo.id - 1];
                const u64 vb_addr = device_.buffer_address(vg.vertices);
                for (u32 si = 0; si < static_cast<u32>(vg.slices.size()); ++si) {
                    if (!vgeo_slice_visible(item, si)) {
                        continue;
                    }
                    const GpuVGeo::Slice& sl = vg.slices[si];
                    if (!vgeo_slice_in_tlas(item, sl)) {
                        const MaterialId mid_chk = vgeo_slice_material(item, sl);
                        const bool is_blend = mid_chk.valid() && mid_chk.id <= materials_.size() &&
                                              materials_[mid_chk.id - 1].alpha_blend;
                        if (!is_blend) {
                            hybrid_shadows = hybrid_shadows || (sl.rt_indices.valid() && sl.rt_index_count >= 3);
                        }
                        continue;
                    }
                    rhi::TlasInstance ti;
                    ti.blas = sl.blas;
                    to_3x4(item.transform, ti.transform);
                    ti.custom_index = static_cast<u32>(rt.gpu_scratch.size());
                    RtInstanceGpu gi{};
                    gi.vertices = vb_addr;
                    gi.indices = device_.buffer_address(sl.rt_indices);
                    const MaterialId mid = vgeo_slice_material(item, sl);
                    if (settings.clay_override) {
                        gi.albedo[0] = 0.64f;
                        gi.albedo[1] = 0.61f;
                        gi.albedo[2] = 0.56f;
                        gi.albedo[3] = 0.0f;
                        gi.pbr[0] = 0.0f;
                        gi.pbr[1] = 0.78f;
                    } else if (mid.valid() && mid.id <= materials_.size()) {
                        const math::Vec3& a = material_albedo_[mid.id - 1];
                        const PbrMaterial& m = materials_[mid.id - 1];
                        gi.albedo[0] = a.x;
                        gi.albedo[1] = a.y;
                        gi.albedo[2] = a.z;
                        set4(gi.emissive, m.emissive_factor * kEmissiveScale, 0.0f);
                        gi.pbr[0] = m.metallic;
                        gi.pbr[1] = m.roughness;
                        gi.pbr[2] = m.transmission_factor;
                        gi.pbr[3] = m.ior;
                        set4(gi.volume, volume_absorption(m), m.thin_walled ? 1.0f : 0.0f);
                        if (m.transmission_factor >= 0.50f) tlas_has_glass = true;
                    } else {
                        gi.albedo[0] = gi.albedo[1] = gi.albedo[2] = gi.albedo[3] = 1.0f;
                        gi.pbr[0] = 0.0f;
                        gi.pbr[1] = 0.78f;
                    }
                    constexpr u32 kVGeoTag = 0x5647454Fu;
                    hash_bytes(tlas_hash, &kVGeoTag, sizeof(kVGeoTag));
                    hash_bytes(tlas_hash, &item.vgeo.id, sizeof(item.vgeo.id));
                    hash_bytes(tlas_hash, &si, sizeof(si));
                    hash_bytes(tlas_hash, &mid.id, sizeof(mid.id));
                    hash_bytes(tlas_hash, &item.transform, sizeof(item.transform));
                    hash_bytes(tlas_hash, gi.albedo, sizeof(gi.albedo));
                    hash_bytes(tlas_hash, gi.emissive, sizeof(gi.emissive));
                    hash_bytes(tlas_hash, gi.pbr, sizeof(gi.pbr));
                    hash_bytes(tlas_hash, gi.volume, sizeof(gi.volume));
                    hash_bytes(world_hash, &kVGeoTag, sizeof(kVGeoTag));
                    hash_bytes(world_hash, &item.vgeo.id, sizeof(item.vgeo.id));
                    hash_bytes(world_hash, &si, sizeof(si));
                    hash_bytes(world_hash, &mid.id, sizeof(mid.id));
                    hash_bytes(world_hash, &item.transform, sizeof(item.transform));
                    hash_bytes(world_hash, gi.albedo, sizeof(gi.albedo));
                    hash_bytes(world_hash, gi.emissive, sizeof(gi.emissive));
                    hash_bytes(world_hash, gi.pbr, sizeof(gi.pbr));
                    hash_bytes(world_hash, gi.volume, sizeof(gi.volume));
                    rt.tlas_scratch.push_back(ti);
                    rt.gpu_scratch.push_back(gi);
                }
                continue;
            }
            if (!in_tlas(item)) {
                hybrid_shadows = hybrid_shadows || (item.casts_shadow && item.mesh.id != 0 && item.mesh.id <= meshes_.size());
                continue;
            }
            const GpuMesh& gm = meshes_[item.mesh.id - 1];
            const bool is_dyn = !gm.dynamic.empty();
            const rhi::BlasHandle item_blas = is_dyn ? gm.dyn_blas[frame_slot] : gm.blas;
            const rhi::BufferHandle item_vb = is_dyn ? gm.dynamic[frame_slot] : gm.vertices;
            rhi::TlasInstance ti;
            ti.blas = item_blas;
            to_3x4(item.transform, ti.transform);
            ti.custom_index = static_cast<u32>(rt.gpu_scratch.size());
            RtInstanceGpu gi{};
            gi.vertices = device_.buffer_address(item_vb);
            gi.indices = device_.buffer_address(gm.indices);
            if (settings.clay_override) {
                gi.albedo[0] = 0.64f;
                gi.albedo[1] = 0.61f;
                gi.albedo[2] = 0.56f;
                gi.albedo[3] = 0.0f;
                gi.emissive[3] = is_dyn ? 1.0f : 0.0f;
                gi.pbr[0] = 0.0f;
                gi.pbr[1] = 0.78f;
            } else if (valid_material(item)) {
                const math::Vec3& a = material_albedo_[item.material.id - 1];
                const PbrMaterial& m = materials_[item.material.id - 1];
                gi.albedo[0] = a.x;
                gi.albedo[1] = a.y;
                gi.albedo[2] = a.z;
                set4(gi.emissive, m.emissive_factor * kEmissiveScale, is_dyn ? 1.0f : 0.0f);
                gi.pbr[0] = m.metallic;
                gi.pbr[1] = m.roughness;
                gi.pbr[2] = m.transmission_factor;
                gi.pbr[3] = m.ior;
                set4(gi.volume, volume_absorption(m), m.thin_walled ? 1.0f : 0.0f);
                if (m.transmission_factor >= 0.50f) tlas_has_glass = true;
            } else {
                gi.albedo[0] = gi.albedo[1] = gi.albedo[2] = gi.albedo[3] = 1.0f;
                gi.emissive[3] = is_dyn ? 1.0f : 0.0f;
                gi.pbr[0] = 0.0f;
                gi.pbr[1] = 0.78f;
                if (gm.has_dielectric) tlas_has_glass = true;
            }
            hash_bytes(tlas_hash, &item.mesh.id, sizeof(item.mesh.id));
            if (is_dyn) {
                // Slot-independent pose version so idle skinned characters stay static across frame slots
                // (preserves idle RT/PT accumulation while immediately invalidating when bones move).
                hash_bytes(tlas_hash, &gm.version, sizeof(gm.version));
            } else {
                hash_bytes(tlas_hash, &gm.blas.id, sizeof(gm.blas.id));
                hash_bytes(tlas_hash, &gi.vertices, sizeof(gi.vertices));
            }
            hash_bytes(tlas_hash, &gi.indices, sizeof(gi.indices));
            hash_bytes(tlas_hash, &item.material.id, sizeof(item.material.id));
            hash_bytes(tlas_hash, &item.transform, sizeof(item.transform));
            hash_bytes(tlas_hash, gi.albedo, sizeof(gi.albedo));
            hash_bytes(tlas_hash, gi.emissive, sizeof(gi.emissive));
            hash_bytes(tlas_hash, gi.pbr, sizeof(gi.pbr));
            hash_bytes(tlas_hash, gi.volume, sizeof(gi.volume));
            {
                // ---- NOVA DIV mover classification (does NOT touch tlas_hash: the TLAS still rebuilds as before)
                const usize item_idx = static_cast<usize>(&item - items.data());
                const u64 mkey = item_idx < motion_item_key_.size() ? motion_item_key_[item_idx] : 0u;
                const bool moving_now = item_idx < motion_slot_.size() && motion_slot_[item_idx] >= 0;
                if (moving_now && mkey == 0u) div_overflow = true; // untrackable mover: be safe, reset globally
                if (moving_now && mkey != 0u) rt.div_last_move[mkey] = frame_counter_;
                const auto lm = mkey != 0u ? rt.div_last_move.find(mkey) : rt.div_last_move.end();
                const bool ever_moved = lm != rt.div_last_move.end();
                const bool recent = ever_moved && (frame_counter_ - lm->second) <= kDivCooldownFrames;
                // Identity + material always count (adding / removing / re-skinning an object IS a world change).
                hash_bytes(world_hash, &item.mesh.id, sizeof(item.mesh.id));
                hash_bytes(world_hash, &gi.indices, sizeof(gi.indices));
                hash_bytes(world_hash, &item.material.id, sizeof(item.material.id));
                hash_bytes(world_hash, gi.albedo, sizeof(gi.albedo));
                hash_bytes(world_hash, gi.emissive, sizeof(gi.emissive));
                hash_bytes(world_hash, gi.pbr, sizeof(gi.pbr));
                hash_bytes(world_hash, gi.volume, sizeof(gi.volume));
                if (!is_dyn && !ever_moved) {
                    // Never-moved static geometry: exact transform + BLAS, like before.
                    hash_bytes(world_hash, &gm.blas.id, sizeof(gm.blas.id));
                    hash_bytes(world_hash, &gi.vertices, sizeof(gi.vertices));
                    hash_bytes(world_hash, &item.transform, sizeof(item.transform));
                } else if (recent || moving_now) {
                    const Mat4& m = item.transform;
                    const Vec3 c = gm.bounds_center;
                    const Vec3 wc{m.m[0][0] * c.x + m.m[1][0] * c.y + m.m[2][0] * c.z + m.m[3][0],
                                  m.m[0][1] * c.x + m.m[1][1] * c.y + m.m[2][1] * c.z + m.m[3][1],
                                  m.m[0][2] * c.x + m.m[1][2] * c.y + m.m[2][2] * c.z + m.m[3][2]};
                    const f32 sx = math::length(Vec3{m.m[0][0], m.m[0][1], m.m[0][2]});
                    const f32 sy = math::length(Vec3{m.m[1][0], m.m[1][1], m.m[1][2]});
                    const f32 sz = math::length(Vec3{m.m[2][0], m.m[2][1], m.m[2][2]});
                    // 1.2x: skinned poses (attacks, ragdoll) reach past the bind-pose bounds.
                    const f32 r = gm.bounds_radius * std::max(sx, std::max(sy, sz)) * 1.2f + 0.25f;
                    if (!(r > 0.0f) || r > kDivMaxRadius) div_overflow = true;
                    else div_vols.push_back({wc.x, wc.y, wc.z, r});
                }
            }
            rt.tlas_scratch.push_back(ti);
            rt.gpu_scratch.push_back(gi);
        }
        if (tlas_hash == 0) tlas_hash = 1; // 0 is reserved as "unbuilt" sentinel in rt.tlas_hash[]!
        // ---- NOVA DIV: merge movers into <= 3 conservative bounding spheres (greedy smallest-union merge).
        while (div_vols.size() > 3u) {
            usize bi = 0, bj = 1;
            f32 best = 1e30f;
            std::array<f32, 4> best_s{};
            for (usize a = 0; a < div_vols.size(); ++a) {
                for (usize b = a + 1; b < div_vols.size(); ++b) {
                    const auto& A = div_vols[a];
                    const auto& Bv = div_vols[b];
                    const Vec3 d{Bv[0] - A[0], Bv[1] - A[1], Bv[2] - A[2]};
                    const f32 dist = math::length(d);
                    std::array<f32, 4> u{};
                    if (dist + Bv[3] <= A[3]) u = A;
                    else if (dist + A[3] <= Bv[3]) u = Bv;
                    else {
                        const f32 ur = 0.5f * (dist + A[3] + Bv[3]);
                        const f32 t = dist > 1e-6f ? (ur - A[3]) / dist : 0.0f;
                        u = {A[0] + d.x * t, A[1] + d.y * t, A[2] + d.z * t, ur};
                    }
                    if (u[3] < best) { best = u[3]; bi = a; bj = b; best_s = u; }
                }
            }
            div_vols[bi] = best_s;
            div_vols.erase(div_vols.begin() + static_cast<std::ptrdiff_t>(bj));
        }
        for (const auto& v : div_vols) if (v[3] > kDivMaxRadius) div_overflow = true;
        if (div_overflow) {
            // Too big / untrackable: fall back to the previous global behaviour (history resets while it moves).
            hash_bytes(world_hash, &frame_counter_, sizeof(frame_counter_));
            div_vols.clear();
        }
        if (rt.div_last_move.size() > 4096u) rt.div_last_move.clear(); // bounded; costs at most one reset
        if (world_hash == 0) world_hash = 1;
        const u32 count = static_cast<u32>(rt.tlas_scratch.size());
        if (count > rt.capacity || rt.tlas.empty()) {
            for (rhi::TlasHandle t : rt.tlas) {
                device_.destroy(t);
            }
            for (rhi::BufferHandle b : rt.instances) {
                device_.destroy(b);
            }
            rt.tlas.clear();
            rt.instances.clear();
            rt.capacity = std::max(1024u, count + count / 2);
            for (u32 i = 0; i < device_.frames_in_flight(); ++i) {
                rt.tlas.push_back(device_.create_tlas(rt.capacity));
                rt.instances.push_back(
                    device_.create_buffer({rt.capacity * sizeof(RtInstanceGpu), rhi::BufferUsage::Storage, nullptr}));
            }
            rt.tlas_hash.assign(device_.frames_in_flight(), 0);
            if (!std::ranges::all_of(rt.tlas, [](rhi::TlasHandle t) { return t.valid(); }) ||
                !std::ranges::all_of(rt.instances, [](rhi::BufferHandle b) { return b.valid(); })) {
                NOVA_ERROR("Renderer", "TLAS allocation failed; disabling ray tracing");
                if (stream_active_) {
        set_stream_recording(false, 0, 0, 60.0f, {});
    }
    destroy_ray_tracing();
                return false;
            }
        }
    } else if (rt_) {
        if (rt_->history_valid || rt_->pt_active_prev) {
            taa_valid_ = false; // switching RT -> raster: transition scene_depth_[prev] to shader-readable for TAA!
        }
        rt_->history_valid = false;
        rt_->lights_hist_valid = false;
        rt_->pt_active_prev = false;
        rt_->pt_hist_valid = false;
        rt_->pt_samples = 0;
    }
    bool use_pt = use_rt && settings.path_tracing;
    if (use_pt && !ensure_pt_pipelines()) {
        use_pt = false;
    }
    if (!use_pt) {
        use_pt_rr = false;
    }
    if (use_pt) {
        RtState& rt = *rt_;
        if (!rt.pt_accum[0].valid() || !rt.pt_accum[1].valid()) {
            rhi::TextureDesc pt_td{extent.width, extent.height, rhi::Format::RGBA32_Float, true, true};
            pt_td.transfer_src = true;
            rt.pt_accum[0] = device_.create_texture(pt_td);
            rt.pt_accum[1] = device_.create_texture(pt_td);
            const rhi::TextureDesc var_td{extent.width, extent.height, rhi::Format::RG32_Float, true, true};
            for (int k = 0; k < 2; ++k) {
                device_.destroy(rt.pt_var[k]);
                device_.destroy(rt.gi_var[k]);
                rt.pt_var[k] = device_.create_texture(var_td);
                rt.gi_var[k] = device_.create_texture(var_td);
            }
            rt.pt_samples = 0;
            rt.pt_hist_valid = false;
        }
        if (!rt.pt_accum[0].valid() || !rt.pt_accum[1].valid()) {
            use_pt = false;
            use_pt_rr = false;
        }
    } else if (rt_ && rt_->pt_active_prev) {
        // Exiting Path Tracing back to Hybrid RT: cleanly reset temporal histories for frame 1!
        rt_->pt_active_prev = false;
        rt_->pt_hist_valid = false;
        rt_->pt_samples = 0;
        rt_->history_valid = false;
        rt_->lights_hist_valid = false;
        taa_valid_ = false;
    }
    const bool use_pt_denoise = use_pt && settings.pt_denoise;
    bool rt_light_exact_same = false;
    bool rt_light_jump = false;
    if (use_rt) {
        // Smooth time-of-day motion keeps accumulating (the neighbourhood clamp absorbs it); jumps
        // such as preset switches would otherwise ghost the old lighting for ~1 s.
        RtState& rt = *rt_;
        const Vec3 sun_now = math::normalize(settings.sun_direction);
        const std::array<f32, 13> light{settings.sun_color.x * settings.sun_intensity,
                                        settings.sun_color.y * settings.sun_intensity,
                                        settings.sun_color.z * settings.sun_intensity,
                                        settings.sky_zenith.x, settings.sky_zenith.y, settings.sky_zenith.z,
                                        settings.sky_horizon.x, settings.sky_horizon.y, settings.sky_horizon.z,
                                        settings.ground_color.x, settings.ground_color.y, settings.ground_color.z,
                                        settings.ambient * settings.rt_indirect};
        bool jump = math::dot(sun_now, rt.last_sun) < 0.9995f;
        rt_light_exact_same = math::dot(sun_now, rt.last_sun) > 0.999999f;
        for (usize i = 0; i < light.size(); ++i) {
            const f32 diff = std::abs(light[i] - rt.last_light[i]);
            if (diff > 1e-5f) {
                rt_light_exact_same = false;
            }
            if (!jump && diff > 0.02f * std::max(1.0f, std::abs(light[i]))) {
                jump = true;
            }
        }
        u64 lights_hash = 14695981039346656037ull;
        const usize n_hl = std::min<usize>(settings.lights.size(), kMaxSceneLights);
        hash_bytes(lights_hash, &n_hl, sizeof(n_hl));
        for (usize i = 0; i < n_hl; ++i) {
            const SceneLight& sl = settings.lights[i];
            const u32 hdr = (static_cast<u32>(sl.type) & 3u) | ((static_cast<u32>(sl.ies) & 7u) << 2u) |
                            (sl.casts_shadow ? 64u : 0u);
            hash_bytes(lights_hash, &hdr, sizeof(hdr));
            hash_bytes(lights_hash, &sl.position, sizeof(sl.position));
            hash_bytes(lights_hash, &sl.direction, sizeof(sl.direction));
            hash_bytes(lights_hash, &sl.up, sizeof(sl.up));
            hash_bytes(lights_hash, &sl.color, sizeof(sl.color));
            hash_bytes(lights_hash, &sl.intensity, sizeof(sl.intensity));
            hash_bytes(lights_hash, &sl.range, sizeof(sl.range));
            hash_bytes(lights_hash, &sl.radius, sizeof(sl.radius));
            hash_bytes(lights_hash, &sl.height, sizeof(sl.height));
            hash_bytes(lights_hash, &sl.inner_angle_deg, sizeof(sl.inner_angle_deg));
            hash_bytes(lights_hash, &sl.outer_angle_deg, sizeof(sl.outer_angle_deg));
        }
        if (lights_hash == 0) lights_hash = 1;
        if (lights_hash != rt.last_lights_hash) {
            rt_light_exact_same = false;
            if (!rt.lights_hist_valid && n_hl > 0) {
                jump = true; // clean first-frame reset when clustered lights are switched on
            }
            rt.last_lights_hash = lights_hash;
        }
        {
            const Vec3 cpos = camera.position;
            const Vec3 fraw = camera.target - camera.position;
            const Vec3 cfwd = math::dot(fraw, fraw) > 1e-10f ? math::normalize(fraw) : rt.last_cam_fwd;
            if (rt.cam_seen) {
                const Vec3 dp = cpos - rt.last_cam_pos;
                // > 4 m in one frame or > ~45 deg turn in one frame = a cut, not motion
                // Hybrid RT history only: the path tracer has its own exact-camera accumulation logic.
                if (math::dot(dp, dp) > 16.0f || math::dot(cfwd, rt.last_cam_fwd) < 0.70f) {
                    rt.history_valid = false;
                    rt.idle_frames = 0;
                }
            }
            rt.last_cam_pos = cpos;
            rt.last_cam_fwd = cfwd;
            rt.cam_seen = true;
        }
        rt_light_jump = jump;
        if (jump) {
            rt.history_valid = false;
            rt.pt_hist_valid = false;
            rt.idle_frames = 0;
        }
        rt.last_sun = sun_now;
        rt.last_light = light;
    }
    // ---- WP1: Ensure GPU Ocean + GPU Shallow Water resources OUTSIDE begin_frame/end_frame!
    const f64 water_t = static_cast<f64>(settings.time);
    const f32 water_dt = has_water_time_ ? std::clamp(static_cast<f32>(water_t - last_water_time_), 1.0f / 240.0f, 0.05f) : (1.0f / 60.0f);
    last_water_time_ = water_t;
    has_water_time_ = true;
    select_water_ubo_slot();
    if (settings.gpu_ocean_enabled) {
        (void)ensure_ocean_gpu(settings.ocean_params);
        select_water_ubo_slot(); // (re)created resources
    } else if (ocean_render_ubo_.valid()) {
        OceanRenderUniform off{};
        device_.update_buffer(ocean_render_ubo_, &off, sizeof(off));
    }
    if (settings.gpu_swe_enabled) {
        (void)ensure_swe_gpu(settings.swe_config);
        select_water_ubo_slot();
    } else if (coastal_render_ubo_.valid()) {
        CoastalRenderUniform off{};
        device_.update_buffer(coastal_render_ubo_, &off, sizeof(off));
    }

    rhi::CommandList* cmd = device_.begin_frame();
    if (!cmd) {
        return false;
    }

    // Zero-Stall Async Streaming Video Readback Harvest:
    // `begin_frame()` just waited on this frame slot's fence, so any GPU DMA copy submitted
    // into `cur_slot` two frames ago is 100% finished in host-visible RAM — ZERO vkDeviceWaitIdle!
    const u32 cur_slot = device_.current_frame_slot();
    if (stream_active_ && !cap_mode && cur_slot < stream_slot_pending_.size() && stream_slot_pending_[cur_slot]) {
        stream_slot_pending_[cur_slot] = false;
        u32 rw = 0, rh = 0;
        if (const u8* ptr = device_.map_async_readback(cur_slot, rw, rh); ptr && stream_cb_) {
            stream_cb_(ptr, rw, rh, stream_slot_time_[cur_slot]);
        }
    }

    // ---- per-frame constants
    const f32 aspect = has_sub_vp
                           ? (settings.viewport_rect.z / settings.viewport_rect.w)
                           : (cap_mode ? (static_cast<f32>(extent.width) / static_cast<f32>(extent.height))
                                       : (static_cast<f32>(live_vp_output.width) /
                                          static_cast<f32>(std::max(1u, live_vp_output.height))));
    const Vec3 sun = math::normalize(settings.sun_direction);
    const Vec3 forward = math::normalize(camera.target - camera.position);
    const Vec3 right = math::normalize(math::cross(forward, camera.up));
    const Vec3 up = math::cross(right, forward);
    const f32 tan_half = std::tan(camera.fov_y * 0.5f);

    const f32 r = settings.shadow_radius;
    const Mat4 light_view = math::look_at(settings.shadow_center + sun * (r * 3.0f), settings.shadow_center,
                                          std::abs(sun.y) > 0.99f ? Vec3{0, 0, 1} : Vec3{0, 1, 0});
    const Mat4 light_proj = math::orthographic(-r, r, -r, r, 0.1f, r * 6.0f);

    // Top-down camera for the contact-AO height map; depth is linear in height (orthographic).
    // Fixed at capture time so the map stays valid while the shadow centre follows the player.
    if (height_dirty_) {
        const f32 he = settings.contact_ao_extent;
        constexpr f32 kHeightNear = 0.1f;
        const f32 height_top = settings.shadow_center.y + he * 0.5f;
        const Vec3 height_eye{settings.shadow_center.x, height_top, settings.shadow_center.z};
        const Mat4 height_view = math::look_at(height_eye, height_eye - Vec3{0, 1, 0}, Vec3{0, 0, -1});
        height_view_proj_ = math::orthographic(-he, he, -he, he, kHeightNear, kHeightNear + he) * height_view;
        height_params_ = {height_top, kHeightNear, he}; // depth range covers shadow_center.y +- extent / 2
    }

    FrameData fd{};
    // TAA: sub-pixel Halton(2,3) jitter applied in clip space; reprojection uses the unjittered matrix.
    auto halton = [](u32 i, u32 base) {
        f32 f = 1.0f;
        f32 acc = 0.0f;
        for (; i > 0; i /= base) {
            f /= static_cast<f32>(base);
            acc += f * static_cast<f32>(i % base);
        }
        return acc;
    };
    const Mat4 view_proj = camera.projection(aspect) * camera.view();
    const bool use_taa = !use_dlss && !use_pt_rr && temporal_aa && (!use_pt || use_pt_denoise);
    const bool use_jitter = use_taa || use_dlss || use_pt_rr;
    f32 jitter_uv[2] = {0.0f, 0.0f};
    f32 dlss_jitter_px[2] = {0.0f, 0.0f};
    fd.view_proj = view_proj;
    if (use_jitter) {
        // NVIDIA DLSS: 8 * (output / render)^2 Halton phases so every output pixel is covered
        // (DLAA 8, Quality 18, Balanced 24, Performance 32, Ultra Performance 72).
        u32 jitter_count = aa_mode == AntiAliasing::TXAA ? 16u : 8u;
        if (use_dlss || use_pt_rr) {
            const f32 upscale = static_cast<f32>(std::max(vp_output.width, 1u)) / static_cast<f32>(std::max(extent.width, 1u));
            jitter_count = std::clamp(static_cast<u32>(std::ceil(8.0f * upscale * upscale - 1.0e-3f)), 8u, 72u);
        }
        const u32 k = (taa_frame_ % jitter_count) + 1u;
        const f32 jx = halton(k, 2) - 0.5f;
        const f32 jy = halton(k, 3) - 0.5f;
        jitter_uv[0] = jx / static_cast<f32>(extent.width);
        jitter_uv[1] = jy / static_cast<f32>(extent.height);
        dlss_jitter_px[0] = jx;
        dlss_jitter_px[1] = jy;
        Mat4 jitter = Mat4::identity();
        jitter.m[3][0] = jitter_uv[0] * 2.0f; // clip.x += ndc offset * w
        jitter.m[3][1] = jitter_uv[1] * 2.0f;
        fd.view_proj = jitter * view_proj;
    }
    fd.light_view_proj = light_proj * light_view;
    {
        // Texel-snap orthographic light projection XY (and coarse Z) so walking doesn't shimmer or bust shadow_cached!
        const f32 texel_ndc = 2.0f / static_cast<f32>(std::max(shadow_size_, 1u));
        const f32 z_step = 0.5f / std::max(r * 6.0f, 1.0f);
        fd.light_view_proj.m[3][0] = std::floor(fd.light_view_proj.m[3][0] / texel_ndc) * texel_ndc;
        fd.light_view_proj.m[3][1] = std::floor(fd.light_view_proj.m[3][1] / texel_ndc) * texel_ndc;
        fd.light_view_proj.m[3][2] = std::floor(fd.light_view_proj.m[3][2] / z_step) * z_step;
    }
    fd.height_view_proj = height_view_proj_;
    set4(fd.camera_pos, camera.position, settings.time);
    set4(fd.camera_right, right, tan_half * aspect);
    set4(fd.camera_up, up, tan_half);
    set4(fd.camera_forward, forward, settings.exposure);
    set4(fd.sun_dir, sun, 1.0f / static_cast<f32>(shadow_size_));
    fd.rt_params[1] = std::clamp(settings.sun_angular_radius, 0.00465f, 0.20f);
    auto pack_u8_quad = [](f32 a, f32 b, f32 c, f32 d) -> f32 {
        const u32 qa = static_cast<u32>(std::clamp(a, 0.0f, 1.0f) * 255.0f + 0.5f) & 0xFFu;
        const u32 qb = static_cast<u32>(std::clamp(b, 0.0f, 1.0f) * 255.0f + 0.5f) & 0xFFu;
        const u32 qc = static_cast<u32>(std::clamp(c, 0.0f, 1.0f) * 255.0f + 0.5f) & 0xFFu;
        const u32 qd = static_cast<u32>(std::clamp(d, 0.0f, 1.0f) * 255.0f + 0.5f) & 0xFFu;
        const u32 packed = qa | (qb << 8u) | (qc << 16u) | (qd << 24u);
        return std::bit_cast<f32>(packed);
    };
    const auto& pp = settings.post_pro;
    const f32 packed_grade_a = pack_u8_quad(
        (std::clamp(pp.temperature, -1.0f, 1.0f) + 1.0f) * 0.5f,
        (std::clamp(pp.tint, -1.0f, 1.0f) + 1.0f) * 0.5f,
        (std::clamp(pp.contrast, 0.70f, 1.40f) - 0.70f) / 0.70f,
        std::clamp(pp.shadow_lift, 0.0f, 1.0f));
    const f32 packed_grade_b = pack_u8_quad(
        std::clamp(pp.auto_exposure, 0.0f, 1.0f),
        std::clamp(pp.lumina_living, 0.0f, 1.0f),
        static_cast<f32>(std::min<u8>(pp.tonemap_mode, 3u)) / 255.0f,
        0.5f);
    set4(fd.sun_color, settings.sun_color * settings.sun_intensity, packed_grade_a);
    set4(fd.sky_zenith, settings.sky_zenith * settings.sky_gain, settings.fog_density);
    set4(fd.sky_horizon, settings.sky_horizon * settings.sky_gain, settings.fog_height_falloff);
    set4(fd.ground_color, settings.ground_color, settings.ambient);
    set4(fd.glass_params,
         {std::clamp(settings.glass_ior, 1.02f, 2.20f),
          std::max(settings.glass_absorption, 0.0f),
          std::clamp(settings.glass_roughness, 0.004f, 0.30f)},
         std::clamp(settings.glass_dispersion, 0.0f, 1.0f));
    set4(fd.liquid_params,
         {std::clamp(settings.liquid_ior, 1.02f, 1.80f),
          std::clamp(settings.liquid_fill, 0.0f, 1.0f),
          std::max(settings.liquid_absorption, 0.0f)},
         std::clamp(settings.bubble_density, 0.0f, 1.0f));
    set4(fd.liquid_tint, settings.liquid_tint, std::clamp(settings.ice_frost, 0.0f, 1.0f));
    fd.liquid_wave[0] = settings.liquid_wave.x;
    fd.liquid_wave[1] = settings.liquid_wave.y;
    fd.liquid_wave[2] = settings.liquid_wave.z;
    fd.liquid_wave[3] = settings.liquid_wave.w;
    fd.liquid_wave2[0] = settings.liquid_wave2.x;
    fd.liquid_wave2[1] = settings.liquid_wave2.y;
    fd.liquid_wave2[2] = settings.liquid_wave2.z;
    fd.liquid_wave2[3] = settings.liquid_wave2.w;
    fd.bottle_dims[0] = settings.bottle_dims.x;
    fd.bottle_dims[1] = settings.bottle_dims.y;
    fd.bottle_dims[2] = settings.bottle_dims.z;
    fd.bottle_dims[3] = pack_u8_quad(
        std::clamp(settings.weather_edge_wear / 1.5f, 0.0f, 1.0f),
        std::clamp(settings.weather_rain_streaks / 1.5f, 0.0f, 1.0f),
        std::clamp(settings.weather_ground_dirt / 1.5f, 0.0f, 1.0f),
        std::clamp(settings.weather_cavity_grime / 1.5f, 0.0f, 1.0f));
    fd.bottle_inv = settings.bottle_inv;
    fd.atmo_params[0] = std::clamp(settings.atmo_air, 0.05f, 3.0f);
    fd.atmo_params[1] = std::clamp(settings.atmo_dust, 0.01f, 3.0f);
    fd.atmo_params[2] = std::clamp(settings.atmo_ozone, 0.0f, 5.0f);
    fd.atmo_params[3] = std::clamp(settings.cloud_coverage, 0.0f, 1.0f);
    fd.cloud_params[0] = std::clamp(settings.cloud_size, 0.35f, 3.0f);
    fd.cloud_params[1] = std::clamp(settings.cloud_spread, 0.25f, 2.5f);
    fd.cloud_params[2] = std::clamp(settings.cloud_altitude, 1.0f, 6.5f);
    fd.cloud_params[3] = std::clamp(settings.cloud_density, 0.30f, 2.5f);
    const bool hdri_on = hdri_env_tex_.valid();
    fd.hdri_params[0] = hdri_on ? std::clamp(settings.hdri_intensity, 0.0005f, 4096.0f) : 0.0f; // includes HDRI exposure calibration
    fd.hdri_params[1] = math::radians(settings.hdri_rotation_deg);
    fd.hdri_params[2] = std::clamp(settings.hdri_backdrop_blur, 0.0f, 8.0f);
    fd.hdri_params[3] = std::clamp(settings.hdri_bg_brightness, 0.0f, 6.0f);
    for (usize i = 0; i < 32u; ++i) {
        set4(fd.water_fx[i], {settings.water_fx[i].x, settings.water_fx[i].y, settings.water_fx[i].z}, settings.water_fx[i].w);
    }
    set4(fd.dissolve_plane, {settings.dissolve_plane.x, settings.dissolve_plane.y, settings.dissolve_plane.z}, settings.dissolve_plane.w);
    set4(fd.dissolve_params, {settings.dissolve_params.x, settings.dissolve_params.y, settings.dissolve_params.z}, settings.dissolve_params.w);
    // Atmosphere feature gate MUST use authoring colours (pre sky_gain), otherwise a
    // brightness value silently toggles clouds / sunset glow / valley mist / Mie.
    const f32 sky_chroma_auth = math::length(settings.sky_zenith - settings.sky_horizon);
    fd.aa_params[3] = (hdri_on || sky_chroma_auth > 0.02f) ? 1.0f : 0.0f;
    set4(fd.camera_clip, {camera.z_near, camera.z_far, settings.contact_ao}, settings.ssao);
    set4(fd.height_params, height_params_, settings.contact_ao_radius);
    set4(fd.post_params, {settings.bloom, settings.saturation, settings.bounce}, settings.ssao_radius);
    set4(fd.screen, {1.0f / static_cast<f32>(extent.width), 1.0f / static_cast<f32>(extent.height),
                     static_cast<f32>(extent.width)},
         static_cast<f32>(extent.height));
    set4(fd.point_light, settings.point_light_position, settings.point_light_range);
    set4(fd.point_color, settings.point_light_color, settings.crosshair_px);
    set4(fd.output_size,
         {static_cast<f32>(cap_mode ? extent.width : vp_output.width),
          static_cast<f32>(cap_mode ? extent.height : vp_output.height), 0.0f},
         0.0f);
    fd.prev_view_proj = prev_valid_ ? prev_view_proj_ : view_proj;
    // Always advance temporal phase index in raster mode too so cloudRenderFS & crepuscular shafts supersample!
    fd.rt_params[0] = static_cast<f32>(frame_counter_ % 1024u);
    fd.taa[0] = jitter_uv[0];
    fd.taa[1] = jitter_uv[1];
    fd.taa[2] = (use_dlss ? prev_valid_ : (use_taa && taa_valid_)) ? 1.0f : 0.0f;
    fd.taa[3] = (use_taa || use_dlss) ? 1.0f : 0.0f;
    fd.aa_params[0] = use_dlss ? 2.0f : static_cast<f32>(aa_mode);
    // NVIDIA DLSS guide: material mip bias = log2(render / output) - 1 while DLSS / DLAA resolves the frame,
    // so textures keep output-resolution detail. TAA and no-AA keep the neutral 0 bias.
    fd.dlss_params[0] = (use_dlss || use_pt_rr)
        ? std::clamp(std::log2(static_cast<f32>(std::max(extent.width, 1u)) /
                               static_cast<f32>(std::max(vp_output.width, 1u))) - 1.0f, -3.0f, 0.0f)
        : 0.0f;
    bool has_selection = false;
    for (const WorldDrawItem& it : items) {
        if (it.selected) { has_selection = true; break; }
    }
    fd.aa_params[1] = (has_selection && selection_mask_.valid() && selection_mask_pipeline_.valid()) ? 1.0f : 0.0f;
    const f32 wave_height = std::isfinite(settings.water.wave_height) ? settings.water.wave_height : 0.0f;
    const f32 wavelength = std::isfinite(settings.water.wavelength) ? settings.water.wavelength : 18.0f;
    const f32 choppiness = std::isfinite(settings.water.choppiness) ? settings.water.choppiness : 0.75f;
    const f32 wind_direction = std::isfinite(settings.water.wind_direction_deg) ? settings.water.wind_direction_deg : 0.0f;
    const f32 foam = std::isfinite(settings.water.foam) ? settings.water.foam : 0.6f;
    fd.water_params[0] = std::clamp(wave_height, 0.0f, 20.0f);
    fd.water_params[1] = std::clamp(wavelength, 0.5f, 10000.0f);
    fd.water_params[2] = std::clamp(choppiness, 0.0f, 1.5f);
    fd.water_params[3] = math::radians(wind_direction);
    set4(fd.water_deep, settings.water.deep_color, std::clamp(foam, 0.0f, 1.0f));
    set4(fd.water_shallow, settings.water.shallow_color, packed_grade_b);
    fd.lens_params[0] = std::clamp(settings.camera_lens.vignette, 0.0f, 1.0f);
    fd.lens_params[1] = std::clamp(settings.camera_lens.chromatic_aberration, 0.0f, 1.0f);
    fd.lens_params[2] = std::clamp(settings.camera_lens.distortion, -0.35f, 0.35f);
    fd.lens_params[3] = std::clamp(settings.camera_lens.film_grain, 0.0f, 1.0f);
    fd.dof_params[0] = std::clamp(settings.camera_lens.dof_strength, 0.0f, 1.0f);
    if (settings.camera_lens.gpu_auto_focus) {
        // Negative dof_params[1] encodes exact 12-bit screen UV for pixel-exact GPU depth-buffer Auto-Focus!
        const u32 uq = static_cast<u32>(std::clamp(settings.camera_lens.focus_uv.x, 0.0f, 1.0f) * 4095.0f + 0.5f);
        const u32 vq = static_cast<u32>(std::clamp(settings.camera_lens.focus_uv.y, 0.0f, 1.0f) * 4095.0f + 0.5f);
        fd.dof_params[1] = -(1.0f + static_cast<f32>(uq) + static_cast<f32>(vq) / 4096.0f);
    } else {
        fd.dof_params[1] = std::clamp(settings.camera_lens.focus_distance, 0.3f, 200.0f);
    }
    fd.dof_params[2] = std::clamp(settings.camera_lens.aperture_fstop, 1.0f, 22.0f);
    fd.dof_params[3] = std::max(settings.camera_lens.letterbox_aspect, 0.0f);
    bool pt_hist_ok = false;
    bool pt_prev_rad_ok = false;
    bool pt_fullres_gi = false;
    if (use_rt) {
        RtState& rt = *rt_;
        bool cam_exact_same = prev_valid_;
        if (cam_exact_same) {
            for (int c = 0; c < 4 && cam_exact_same; ++c) {
                for (int r_i = 0; r_i < 4; ++r_i) {
                    if (std::abs(view_proj.m[c][r_i] - prev_view_proj_.m[c][r_i]) > 1e-6f) {
                        cam_exact_same = false;
                        break;
                    }
                }
            }
        }
        // Moving / deforming objects outside the TLAS (cloth, skinned characters) also break "static scene":
        // otherwise idle accumulation would keep hundreds of frames of their old position.
        // NOVA DIV: the WORLD (movers excluded) decides stillness. Movers outside the TLAS never enter the traced
        // signals (their shadow is the hybrid shadow map, multiplied after accumulation), movers inside it are
        // covered per pixel by the Dynamic Influence Volumes + object motion. motion_scene_count_ no longer resets
        // the whole screen: that is what made a breathing TPS pawn keep the path tracer at 1 spp forever.
        const bool scene_exact_same = (world_hash != 0 && world_hash == rt.last_scene_hash);
        // Raw Reference PT (no denoiser) has no per-pixel rejection: it keeps the strict, mover-inclusive test.
        const bool raw_scene_exact_same =
            (tlas_hash != 0 && tlas_hash == rt.last_raw_tlas_hash) && motion_scene_count_ == 0u;
        rt.last_raw_tlas_hash = tlas_hash;
        const bool scene_static = rt.history_valid && rt_light_exact_same && scene_exact_same;
        if (scene_static && cam_exact_same) {
            rt.idle_frames = std::min(rt.idle_frames + 1u, 1024u);
        } else {
            rt.idle_frames = 0;
        }
        rt.last_scene_hash = world_hash;
        const bool idle_still = rt.idle_frames >= 2u;
        const bool prev_radiance_ok =
            use_taa && taa_valid_ && rt.history_valid && settings.rt_debug_view == 0u && rt.last_debug_view == 0u;
        rt.last_debug_view = settings.rt_debug_view;
        const u32 dbg_bits = (settings.rt_debug_view == 4u)
            ? kRtFlagDebugWrc
            : ((std::min(settings.rt_debug_view, 3u)) << 2u);
        u32 flags = (hybrid_shadows ? kRtFlagHybridShadows : 0u) | (settings.rt_reflections ? kRtFlagReflections : 0u) |
                    dbg_bits | (idle_still ? kRtFlagIdleStill : 0u) |
                    (scene_static ? kRtFlagSceneStatic : 0u) | (prev_radiance_ok ? kRtFlagPrevRadiance : 0u) |
                    ((std::clamp(settings.rt_shadow_samples, 1u, 16u) - 1u) << 16u); // bits 16..19: shadow SPP - 1
        if (use_pt) {
            const u32 max_b = std::clamp(settings.pt_max_bounces, 1u, 8u);
            const u32 spp_pf = (!use_pt_denoise) ? std::clamp(settings.pt_samples_per_frame, 1u, 8u) : 1u;
            const bool pt_mode_same = rt.pt_active_prev && (settings.pt_denoise == rt.pt_last_denoise) &&
                                      (max_b == rt.pt_last_bounces) && !rt_light_jump;
            const bool pt_same = pt_mode_same && cam_exact_same && rt_light_exact_same &&
                                 (use_pt_denoise ? scene_exact_same : raw_scene_exact_same);
            rt.pt_samples = pt_same ? std::min(rt.pt_samples + spp_pf, 65536u) : spp_pf;
            const bool pt_still = pt_same && rt.pt_samples >= 2u;
            pt_fullres_gi = use_pt_denoise && pt_still && rt.pt_samples >= 4u;
            pt_hist_ok = pt_mode_same && rt.pt_hist_valid;
            pt_prev_rad_ok = use_pt_denoise && pt_hist_ok && (!use_taa || taa_valid_);
            const bool pt_scene_static = pt_hist_ok && rt_light_exact_same &&
                                         (use_pt_denoise ? scene_exact_same : raw_scene_exact_same);
            rt.pt_last_bounces = max_b;
            rt.pt_last_denoise = settings.pt_denoise;
            rt.pt_active_prev = true;
            if (!use_pt_denoise) {
                // Raw Reference PT (Cycles/Arnold mode): 64-tap Halton(2,3) primary jitter -> film-grade SSAA!
                const u32 hk = (((rt.pt_samples - 1u) / spp_pf) % 64u) + 1u;
                jitter_uv[0] = (halton(hk, 2) - 0.5f) / static_cast<f32>(extent.width);
                jitter_uv[1] = (halton(hk, 3) - 0.5f) / static_cast<f32>(extent.height);
                Mat4 jitter = Mat4::identity();
                jitter.m[3][0] = jitter_uv[0] * 2.0f;
                jitter.m[3][1] = jitter_uv[1] * 2.0f;
                fd.view_proj = jitter * view_proj;
                fd.taa[0] = jitter_uv[0];
                fd.taa[1] = jitter_uv[1];
            }
            flags = (flags & ~(kRtFlagSceneStatic | kRtFlagPrevRadiance | kRtFlagIdleStill)) | kRtFlagPathTrace |
                    (use_pt_denoise ? kRtFlagPtDenoise : 0u) | (pt_still ? kRtFlagPtStill : 0u) |
                    (pt_fullres_gi ? kRtFlagPtFullresGi : 0u) | (pt_still ? kRtFlagIdleStill : 0u) |
                    (pt_scene_static ? kRtFlagSceneStatic : 0u) | (pt_prev_rad_ok ? kRtFlagPrevRadiance : 0u) |
                    (((spp_pf - 1u) & 7u) << 23u); // bits 23..25: Reference PT samples per frame - 1 (1..8 SPP/frame)
            fd.rt_params[0] = use_pt_denoise ? static_cast<f32>(rt.frame % 4096u) : static_cast<f32>(rt.pt_samples);
            fd.rt_params2[2] = pt_hist_ok ? 0.0f : 1.0f;
            fd.rt_params2[3] = static_cast<f32>(max_b);
        } else {
            fd.rt_params[0] = static_cast<f32>(rt.frame % 1024u);
            fd.rt_params2[2] = rt.history_valid ? 0.0f : 1.0f;
            fd.rt_params2[3] = static_cast<f32>(std::clamp(settings.rt_gi_rays, 1u, 4u));
        }
        fd.rt_params[1] = std::clamp(settings.sun_angular_radius, 0.00465f, 0.20f);
        fd.rt_params[2] = std::max(settings.rt_indirect, 0.0f);
        // Firefly clamp rides in flag bits 16..22 (units of 0.25 luminance); 0 = off.
        flags |= (std::clamp(settings.pt_motion_bounces, 0u, 7u) & 7u) << 13u;
        if (tlas_has_glass || (fd.liquid_params[1] > 0.001f && fd.bottle_dims[0] > 1e-5f)) {
            flags |= kRtFlagHasGlass;
        }
        // Bits 16..22 are SHARED: hybrid RT reads bits 16..19 as shadow rays per pixel, the path tracer reads
        // bits 16..22 as the firefly clamp. OR-ing the clamp in every mode turned the default 3.0 (= 12) into
        // 13 shadow rays per pixel in Hybrid RT (rt_shadow ~13x slower). Only the active mode's value is written.
        if (use_pt) {
            flags &= ~(0x7Fu << 16u);
            flags |= (static_cast<u32>(std::lround(std::clamp(settings.pt_firefly_clamp, 0.0f, 31.75f) * 4.0f)) & 0x7Fu) << 16u;
            flags &= ~(3u << kRtFlagPtExactNeeShift);
            if (use_pt_denoise) {
                static const int env_exact = [] {
                    const char* ev = std::getenv("NOVA_PT_EXACT_DIRECT");
                    return (ev && *ev) ? std::max(0, std::atoi(ev)) : -1;
                }();
                const u32 exact_lights = env_exact >= 0 ? static_cast<u32>(env_exact) : settings.pt_exact_direct_lights;
                const u32 code = exact_lights <= 1u ? 1u : (exact_lights <= 2u ? 2u : (exact_lights <= 4u ? 3u : 0u));
                flags |= code << kRtFlagPtExactNeeShift;
            }
        }
        fd.rt_params[3] = std::bit_cast<f32>(flags);
        fd.rt_params2[0] = settings.rt_gi_distance;
        fd.rt_params2[1] = settings.rt_ao_radius;
        fd.rt_params3[0] = std::max(settings.rt_shadow_distance, 1.0f);
        // NOVA DIV upload (count in [3].w; 0 = no movers -> the shader test is one branch).
        for (usize k = 0; k < div_vols.size() && k < 3u; ++k) {
            for (int c = 0; c < 4; ++c) fd.dyn_influence[k][c] = div_vols[k][c];
        }
        fd.dyn_influence[3][3] = static_cast<f32>(std::min<usize>(div_vols.size(), 3u));
    }

    // One buffer per frame in flight: begin_frame() has waited for the GPU to finish this slot.
    const usize slot = frame_slot;
    const rhi::BufferHandle frame_buffer = frame_buffers_[slot];
    ++frame_counter_;

    // ---- NOVA Clustered Forward+ (16x9x24 = 3,456 froxels): 2-pass zero-alloc L1-cache CPU light culling!
    // Supports up to 4,096 simultaneous Point / Spot / Rect / IES lights with 0.00 ms overhead when empty.
    u32 active_lights = 0u;
    u32 cluster_light_refs = 0u;
    bool megalights_active = false;
    const f32 cluster_z_far = std::clamp(camera.z_far, 60.0f, 360.0f);
    const f32 cluster_log_scale = static_cast<f32>(kClusterZ) / std::log2(cluster_z_far / kClusterZNear);
    const f32 cluster_log_bias = -std::log2(kClusterZNear) * cluster_log_scale;
    if (!settings.lights.empty()) {
        light_gpu_scratch_.clear();
        light_boxes_scratch_.clear();
        cluster_counts_scratch_.assign(kClusterCount, 0u);
        const f32 tan_x = std::max(tan_half * aspect, 1e-4f);
        const f32 tan_y = std::max(tan_half, 1e-4f);
        const f32 inv_cx = 1.0f / static_cast<f32>(kClusterX);
        const f32 inv_cy = 1.0f / static_cast<f32>(kClusterY);

        // Precompute exact depth slice edges in view-space metres (25 floats -> L1 register resident).
        std::array<f32, kClusterZ + 1> z_edges{};
        const f32 z_ratio = cluster_z_far / kClusterZNear;
        for (u32 iz = 0; iz <= kClusterZ; ++iz) {
            z_edges[iz] = kClusterZNear * std::pow(z_ratio, static_cast<f32>(iz) / static_cast<f32>(kClusterZ));
        }

        auto project_axis_ndc = [](f32 c, f32 z, f32 rad, f32 tan_h, f32& ndc_min, f32& ndc_max) noexcept {
            const f32 d2 = c * c + z * z;
            const f32 t2 = d2 - rad * rad;
            if (t2 <= 1e-6f) {
                ndc_min = -1.0f;
                ndc_max = 1.0f;
                return;
            }
            const f32 t = std::sqrt(t2);
            const f32 den_hi = z * t - c * rad;
            const f32 den_lo = z * t + c * rad;
            ndc_max = (den_hi > 1e-5f) ? ((c * t + z * rad) / (den_hi * tan_h)) : 1.0f;
            ndc_min = (den_lo > 1e-5f) ? ((c * t - z * rad) / (den_lo * tan_h)) : -1.0f;
        };

        auto froxel_hits_sphere = [&](i32 ix, i32 iy, i32 iz, f32 vx, f32 vy, f32 vz, f32 r2) noexcept -> bool {
            const f32 z0 = (iz == 0) ? 0.0f : z_edges[static_cast<usize>(iz)];
            const f32 z1 = z_edges[static_cast<usize>(iz + 1)];
            const f32 nx0 = (static_cast<f32>(ix) * inv_cx * 2.0f - 1.0f) * tan_x;
            const f32 nx1 = (static_cast<f32>(ix + 1) * inv_cx * 2.0f - 1.0f) * tan_x;
            // Screen uv.y = 0 is TOP (+Y in view space), uv.y = 1 is BOTTOM (-Y in view space).
            const f32 ny_hi = (1.0f - static_cast<f32>(iy) * inv_cy * 2.0f) * tan_y;
            const f32 ny_lo = (1.0f - static_cast<f32>(iy + 1) * inv_cy * 2.0f) * tan_y;
            const f32 x_min = std::min(nx0 * z0, nx0 * z1);
            const f32 x_max = std::max(nx1 * z0, nx1 * z1);
            const f32 y_min = std::min(ny_lo * z0, ny_lo * z1);
            const f32 y_max = std::max(ny_hi * z0, ny_hi * z1);
            const f32 dx = std::max({0.0f, x_min - vx, vx - x_max});
            const f32 dy = std::max({0.0f, y_min - vy, vy - y_max});
            const f32 dz = std::max({0.0f, z0 - vz, vz - z1});
            return (dx * dx + dy * dy + dz * dz) <= r2;
        };

        const usize max_n = std::min<usize>(settings.lights.size(), kMaxSceneLights);
        light_gpu_scratch_.reserve(max_n);
        light_boxes_scratch_.reserve(max_n);

        // Importance-ordered binning: froxels hold at most kMaxLightsPerCluster references, so bin the
        // brightest-at-camera lights first — overflowing froxels drop only dim/distant lights, never array-tail lights!
        light_order_scratch_.clear();
        light_order_scratch_.reserve(max_n);
        for (usize i = 0; i < max_n; ++i) {
            const SceneLight& sl = settings.lights[i];
            const Vec3 emit = sl.color * sl.intensity;
            const f32 peak = std::max({emit.x, emit.y, emit.z, 0.0f});
            const Vec3 dc = sl.position - camera.position;
            const f32 near2 = std::max(sl.radius * sl.radius, 1.0f);
            f32 key = peak / std::max(math::dot(dc, dc), near2);
            if (!std::isfinite(key) || !(key >= 0.0f)) {
                key = 0.0f; // NaN/inf colours must not break strict weak ordering
            }
            light_order_scratch_.push_back({key, static_cast<u32>(i)});
        }
        std::stable_sort(light_order_scratch_.begin(), light_order_scratch_.end(),
                         [](const std::pair<f32, u32>& a, const std::pair<f32, u32>& b) { return a.first > b.first; });

        // Perceptual influence radius (2x radius = 4x energy safety margin); GPU keeps authored range so shading is untouched.
        const f32 inv_e_min = settings.light_influence_threshold > 0.0f
                                  ? std::max(settings.exposure, 1e-3f) / settings.light_influence_threshold
                                  : 0.0f;

        // Stable input-order GPU light table (so Temporal ReSTIR DI light indices NEVER swap on camera movement!),
        // while froxel binning still iterates brightest-first (ADR 0010 overflow drops only the dimmest lights!).
        light_gpu_scratch_.assign(max_n, LightGpu{});
        bool any_touched = false;

        for (const std::pair<f32, u32>& ord : light_order_scratch_) {
            const SceneLight& sl = settings.lights[ord.second];
            if (sl.intensity <= 1e-4f || sl.range <= 1e-3f) {
                continue;
            }
            const Vec3 rad_rgb = sl.color * sl.intensity;
            if (rad_rgb.x <= 1e-5f && rad_rgb.y <= 1e-5f && rad_rgb.z <= 1e-5f) {
                continue;
            }
            f32 cull_range = sl.range;
            if (inv_e_min > 0.0f) {
                const f32 peak = std::max({rad_rgb.x, rad_rgb.y, rad_rgb.z});
                cull_range = std::min(cull_range, 2.0f * std::sqrt(peak * inv_e_min));
            }
            const f32 hw = std::max(sl.radius, 0.02f);
            const f32 hh = std::max(sl.height, 0.02f);
            const f32 dir_len2 = math::dot(sl.direction, sl.direction);
            const Vec3 ldir = dir_len2 > 1e-8f ? (sl.direction * (1.0f / std::sqrt(dir_len2))) : Vec3{0.0f, -1.0f, 0.0f};
            const f32 outer_rad = math::radians(std::clamp(sl.outer_angle_deg, 2.0f, 88.0f));
            const f32 inner_rad = math::radians(std::clamp(sl.inner_angle_deg, 1.0f, sl.outer_angle_deg - 0.5f));
            const f32 cos_outer = std::cos(outer_rad);
            const f32 cos_inner = std::max(std::cos(inner_rad), cos_outer + 1e-3f);

            // Tight minimal bounding sphere: Spot cones (< 45 deg) shrink by ~3x in volume; Rect centers shift forward!
            Vec3 cull_center = sl.position;
            f32 r_bound = cull_range + hw;
            if (sl.type == LightType::Spot && outer_rad < 0.7854f) {
                const f32 s_rad = cull_range / (2.0f * std::max(cos_outer, 0.5f));
                cull_center = sl.position + ldir * s_rad;
                r_bound = s_rad + hw;
            } else if (sl.type == LightType::Rect) {
                // A rect lights the half-space in front of it up to cull_range from its surface. The smallest sphere
                // around that half-ball is centred ON the rect: the old forward-offset sphere (0.42 R, radius 0.62 R)
                // missed everything beyond ~40 deg off-axis, so those froxels lost the light -> hard screen-aligned
                // brightness steps on walls next to the light.
                r_bound = cull_range + std::hypot(hw, hh);
            }
            const Vec3 d = cull_center - camera.position;
            const f32 vx = math::dot(d, right);
            const f32 vy = math::dot(d, up);
            const f32 vz = math::dot(d, forward);
            if (vz + r_bound < 0.0f || vz - r_bound > cluster_z_far) {
                continue;
            }

            i32 ix0 = 0, ix1 = static_cast<i32>(kClusterX) - 1;
            i32 iy0 = 0, iy1 = static_cast<i32>(kClusterY) - 1;
            if (vz > r_bound + 0.05f) {
                f32 nx_min = -1.0f, nx_max = 1.0f, ny_min = -1.0f, ny_max = 1.0f;
                project_axis_ndc(vx, vz, r_bound, tan_x, nx_min, nx_max);
                project_axis_ndc(vy, vz, r_bound, tan_y, ny_min, ny_max);
                const f32 u_min = nx_min * 0.5f + 0.5f;
                const f32 u_max = nx_max * 0.5f + 0.5f;
                const f32 v_min = (-ny_max) * 0.5f + 0.5f;
                const f32 v_max = (-ny_min) * 0.5f + 0.5f;
                if (u_max <= 0.0f || u_min >= 1.0f || v_max <= 0.0f || v_min >= 1.0f) {
                    continue;
                }
                ix0 = std::clamp(static_cast<i32>(std::floor(u_min * static_cast<f32>(kClusterX))), 0,
                                 static_cast<i32>(kClusterX) - 1);
                ix1 = std::clamp(static_cast<i32>(std::floor(u_max * static_cast<f32>(kClusterX))), 0,
                                 static_cast<i32>(kClusterX) - 1);
                iy0 = std::clamp(static_cast<i32>(std::floor(v_min * static_cast<f32>(kClusterY))), 0,
                                 static_cast<i32>(kClusterY) - 1);
                iy1 = std::clamp(static_cast<i32>(std::floor(v_max * static_cast<f32>(kClusterY))), 0,
                                 static_cast<i32>(kClusterY) - 1);
            }
            const f32 z_lo = std::max(vz - r_bound, kClusterZNear);
            const f32 z_hi = std::clamp(vz + r_bound, kClusterZNear, cluster_z_far);
            const i32 iz0 = (vz - r_bound <= kClusterZNear)
                                ? 0
                                : std::clamp(static_cast<i32>(std::floor(std::log2(z_lo) * cluster_log_scale +
                                                                         cluster_log_bias)),
                                             0, static_cast<i32>(kClusterZ) - 1);
            const i32 iz1 = (vz + r_bound >= cluster_z_far)
                                ? (static_cast<i32>(kClusterZ) - 1)
                                : std::clamp(static_cast<i32>(std::floor(std::log2(z_hi) * cluster_log_scale +
                                                                         cluster_log_bias)),
                                             0, static_cast<i32>(kClusterZ) - 1);

            // Pack GPU light descriptor (80 bytes = 5 x float4).
            Vec3 lup = sl.up;
            if (math::dot(lup, lup) < 1e-6f || std::abs(math::dot(math::normalize(lup), ldir)) > 0.99f) {
                lup = (std::abs(ldir.y) < 0.95f) ? Vec3{0.0f, 1.0f, 0.0f} : Vec3{0.0f, 0.0f, 1.0f};
            }
            const Vec3 lright = math::normalize(math::cross(lup, ldir));
            const Vec3 lortho_up = math::cross(ldir, lright);
            const u32 type_bits = static_cast<u32>(sl.type) & 3u;
            const u32 ies_bits = (static_cast<u32>(sl.ies) & 7u) << 2u;
            const u32 shadow_bit = sl.casts_shadow ? (1u << 6u) : 0u;
            const u32 flags_bits = type_bits | ies_bits | shadow_bit;

            LightGpu gpu{};
            // The shader windows each light to zero at pos_range.w. Use the SAME radius the froxels were binned
            // with: binning at a perceptual cull_range while shading to the authored range left a step at every
            // froxel edge where the light was dropped (visible after auto-exposure lifts dark interiors).
            set4(gpu.pos_range, sl.position, std::min(sl.range, cull_range));
            set4(gpu.color_type, rad_rgb, std::bit_cast<f32>(flags_bits));
            set4(gpu.dir_inner, ldir, cos_inner);
            set4(gpu.right_hw, lright, hw);
            set4(gpu.up_hh, lortho_up, sl.type == LightType::Rect ? hh : cos_outer);

            const u32 li = ord.second;
            const f32 r2 = r_bound * r_bound;
            bool touched = false;
            for (i32 iz = iz0; iz <= iz1; ++iz) {
                const u32 z_base = static_cast<u32>(iz) * (kClusterX * kClusterY);
                for (i32 iy = iy0; iy <= iy1; ++iy) {
                    const u32 y_base = z_base + static_cast<u32>(iy) * kClusterX;
                    for (i32 ix = ix0; ix <= ix1; ++ix) {
                        if (froxel_hits_sphere(ix, iy, iz, vx, vy, vz, r2)) {
                            const u32 c = y_base + static_cast<u32>(ix);
                            if (cluster_counts_scratch_[c] < kMaxLightsPerCluster) {
                                ++cluster_counts_scratch_[c];
                            }
                            touched = true;
                        }
                    }
                }
            }
            if (touched) {
                light_gpu_scratch_[li] = gpu;
                light_boxes_scratch_.push_back({li, ix0, ix1, iy0, iy1, iz0, iz1, vx, vy, vz, r2});
                any_touched = true;
            }
        }

        active_lights = any_touched ? static_cast<u32>(max_n) : 0u;
        if (active_lights > 0u) {
            cluster_offsets_scratch_.resize(kClusterCount);
            cluster_write_scratch_.resize(kClusterCount);
            u32 cursor = kClusterCount * 2u;
            for (u32 c = 0; c < kClusterCount; ++c) {
                cluster_offsets_scratch_[c] = cursor;
                cluster_write_scratch_[c] = cursor;
                cursor += cluster_counts_scratch_[c];
            }
            cluster_light_refs = cursor - kClusterCount * 2u;
            cluster_gpu_scratch_.resize(cursor);
            for (u32 c = 0; c < kClusterCount; ++c) {
                cluster_gpu_scratch_[static_cast<usize>(c) * 2u] = cluster_offsets_scratch_[c];
                cluster_gpu_scratch_[static_cast<usize>(c) * 2u + 1u] = cluster_counts_scratch_[c];
            }
            for (const ClusteredLightBox& lb : light_boxes_scratch_) {
                for (i32 iz = lb.iz0; iz <= lb.iz1; ++iz) {
                    const u32 z_base = static_cast<u32>(iz) * (kClusterX * kClusterY);
                    for (i32 iy = lb.iy0; iy <= lb.iy1; ++iy) {
                        const u32 y_base = z_base + static_cast<u32>(iy) * kClusterX;
                        for (i32 ix = lb.ix0; ix <= lb.ix1; ++ix) {
                            if (froxel_hits_sphere(ix, iy, iz, lb.vx, lb.vy, lb.vz, lb.r2)) {
                                const u32 c = y_base + static_cast<u32>(ix);
                                const u32 wpos = cluster_write_scratch_[c];
                                if (wpos < cluster_offsets_scratch_[c] + cluster_counts_scratch_[c]) {
                                    cluster_gpu_scratch_[wpos] = lb.light_idx;
                                    cluster_write_scratch_[c] = wpos + 1u;
                                }
                            }
                        }
                    }
                }
            }
            // Append a COMPACT resident-light index list to the tail of the cluster buffer.
            // The light table stays in input order (ReSTIR index stability), but off-screen
            // sampling must iterate residents only -- otherwise 16 strided samples over 320
            // mostly-empty slots produce 0..8 hits scaled by 20x (huge variance).
            if (active_lights > 0u) {
                fd.output_size[3] = static_cast<f32>(cluster_gpu_scratch_.size()); // resident list offset
                fd.aa_params[2] = static_cast<f32>(light_boxes_scratch_.size());   // resident count
                for (const ClusteredLightBox& lb : light_boxes_scratch_) {
                    cluster_gpu_scratch_.push_back(lb.light_idx);
                }
            }
            // Grow per-slot SSBOs safely (begin_frame() already waited on `slot`).
            if (light_gpu_scratch_.size() > lights_cap_[slot]) {
                device_.destroy(lights_buffers_[slot]);
                const usize new_cap = std::max<usize>(256u, light_gpu_scratch_.size() + light_gpu_scratch_.size() / 2u);
                lights_buffers_[slot] =
                    device_.create_buffer({new_cap * sizeof(LightGpu), rhi::BufferUsage::Storage, nullptr});
                lights_cap_[slot] = lights_buffers_[slot].valid() ? new_cap : 0u;
            }
            if (cluster_gpu_scratch_.size() > clusters_cap_[slot]) {
                device_.destroy(clusters_buffers_[slot]);
                const usize new_cap =
                    std::max<usize>(kClusterCount * 2u + 8192u, cluster_gpu_scratch_.size() + cluster_gpu_scratch_.size() / 2u);
                clusters_buffers_[slot] =
                    device_.create_buffer({new_cap * sizeof(u32), rhi::BufferUsage::Storage, nullptr});
                clusters_cap_[slot] = clusters_buffers_[slot].valid() ? new_cap : 0u;
            }
            if (lights_buffers_[slot].valid() && clusters_buffers_[slot].valid()) {
                device_.update_buffer(lights_buffers_[slot], light_gpu_scratch_.data(),
                                      light_gpu_scratch_.size() * sizeof(LightGpu));
                device_.update_buffer(clusters_buffers_[slot], cluster_gpu_scratch_.data(),
                                      cluster_gpu_scratch_.size() * sizeof(u32));
                megalights_active = use_rt;
            } else {
                active_lights = 0u;
                cluster_light_refs = 0u;
                megalights_active = false;
            }
        }
    }
    bool pt_restir_active = false;
    // Only engage full-res RGBA32F ReSTIR DI for true MegaLights (> 8 active lights).
    // For <= 8 lights, rtPtDirectFS evaluates EVERY contributing clustered light deterministically (zero light-selection
    // noise, zero extra shadow ray, zero 120 MB RGBA32F VRAM allocation / WDDM paging!).
    if (use_pt_denoise && active_lights > 8u) {
        RtState& rt = *rt_;
        if (!rt.pt_restir_buf[0].valid() || !rt.pt_restir_buf[1].valid()) {
            rt.pt_restir_buf[0] = device_.create_texture({extent.width, extent.height, rhi::Format::RGBA32_Float, true, true});
            rt.pt_restir_buf[1] = device_.create_texture({extent.width, extent.height, rhi::Format::RGBA32_Float, true, true});
            rt.pt_restir_hist_valid = false;
        }
        if (rt.pt_restir_buf[0].valid() && rt.pt_restir_buf[1].valid()) {
            pt_restir_active = true;
            const u32 fl = std::bit_cast<u32>(fd.rt_params[3]) | kRtFlagPtRestir;
            fd.rt_params[3] = std::bit_cast<f32>(fl);
        }
    } else if (rt_) {
        rt_->pt_restir_hist_valid = false;
    }
    if (rt_ && (rt_light_jump || !pt_hist_ok)) {
        rt_->pt_restir_hist_valid = false;
    }

    fd.rt_params3[1] = cluster_log_scale;
    fd.rt_params3[2] = cluster_log_bias;
    fd.rt_params3[3] = std::bit_cast<f32>(active_lights);
    fd.output_size[2] = std::bit_cast<f32>(megalights_active ? 1u : 0u);

    // Compute exact underwater / split-lens waterline camera state (GPU Ocean + any drawn MAT_WATER pool/lake/river!)
    // Passes the BASE water surface Y so the shader evaluates the exact per-pixel 3D wave height on the camera lens!
    {
        bool has_any_water = settings.gpu_ocean_enabled;
        bool cam_near_or_under = false;
        f32 best_water_y = settings.ocean_sea_level;
        const math::Vec3 cpos = camera.position;
        const f32 wave_margin = std::max(0.55f, settings.water.wave_height * 1.45f + 0.35f);
        if (settings.gpu_ocean_enabled) {
            if (cpos.y < settings.ocean_sea_level + wave_margin) {
                cam_near_or_under = true;
                best_water_y = settings.ocean_sea_level;
            }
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
            if (cpos.x >= wx0 && cpos.x <= wx1 && cpos.z >= wz0 && cpos.z <= wz1) {
                if (cpos.y < wy_top + wave_margin && (!cam_near_or_under || wy_top > best_water_y)) {
                    cam_near_or_under = true;
                    best_water_y = wy_top;
                }
            }
        }
        const f32 depth = cam_near_or_under ? std::max(0.0f, best_water_y - cpos.y) : 0.0f;
        fd.underwater_params[0] = cam_near_or_under ? 1.0f : 0.0f;
        fd.underwater_params[1] = best_water_y;
        fd.underwater_params[2] = depth;
        fd.underwater_params[3] = has_any_water ? 1.0f : 0.0f;

        // Wet Camera Lens State Machine: splash spray on dive-in & break-out + dripping droplets & misty glass drying!
        const f32 cur_t = std::isfinite(settings.time) ? settings.time : 0.0f;
        const f32 dt_lens = (lens_prev_time_ >= 0.0f) ? std::clamp(cur_t - lens_prev_time_, 0.0f, 0.08f) : 0.016f;
        lens_prev_time_ = cur_t;
        const f32 live_wave_y = cam_near_or_under
            ? (best_water_y + water_displacement(cpos, settings.water, cur_t).y)
            : -1e9f;
        const bool cam_in_water = cam_near_or_under && (cpos.y < live_wave_y + 0.03f);
        if (cam_in_water != lens_prev_submerged_) {
            // Crossing the water surface (diving IN or emerging OUT!) triggers a rich water spray & liquid sheet burst!
            lens_splash_ = 1.0f;
            lens_wetness_ = 1.0f;
            lens_drip_time_ = 0.0f;
            lens_prev_submerged_ = cam_in_water;
        }
        if (cam_in_water) {
            lens_wetness_ = 1.0f;
            lens_splash_ = std::max(0.0f, lens_splash_ - dt_lens * 0.42f); // ~2.4s rich dive-in bubble & spray plunge wash
            lens_drip_time_ += dt_lens;
        } else {
            lens_splash_ = std::max(0.0f, lens_splash_ - dt_lens * 0.65f); // ~1.5s breach water-sheet & spray burst
            lens_wetness_ = std::max(0.0f, lens_wetness_ - dt_lens * 0.11f); // ~9s smooth condensation & droplet drying
            if (lens_wetness_ > 0.001f) {
                lens_drip_time_ += dt_lens;
            }
        }
        fd.underwater_lens[0] = lens_wetness_;
        fd.underwater_lens[1] = lens_splash_;
        fd.underwater_lens[2] = lens_drip_time_;
        fd.underwater_lens[3] = cam_in_water ? 1.0f : 0.0f;
    }

    device_.update_buffer(frame_buffer, &fd, sizeof(fd));
    // Dynamic vertices: begin_frame() has also waited for this slot's previous use.
    for (GpuMesh& m : meshes_) {
        if (!m.dynamic.empty() && m.slot_version[slot] != m.version) {
            if (!m.gpu_owned) device_.update_buffer(m.dynamic[slot], m.pending.data(), m.pending.size() * sizeof(Vertex));
            m.slot_version[slot] = m.version; // GPU-owned (cloth): compute writes this slot later in the frame
        }
    }
    const rhi::ResourceBinding frame_res{0, frame_buffer, {}};
    const rhi::ResourceBinding lights_res{19, lights_buffers_[slot], {}};
    const rhi::ResourceBinding clusters_res{20, clusters_buffers_[slot], {}};
    const rhi::ResourceBinding ies_res{21, {}, ies_lut_};

    stats_ = {};
    stats_.anti_aliasing = (!use_pt || use_pt_denoise) ? aa_mode : AntiAliasing::None;
    stats_.upscaler = use_dlss ? Upscaler::DLSS : Upscaler::Off;
    stats_.render_scale = scale;
    stats_.render_width = extent.width;
    stats_.render_height = extent.height;
    stats_.active_lights = static_cast<u32>(light_boxes_scratch_.size());
    stats_.cluster_light_refs = cluster_light_refs;
