    // Turns raw filenames like "f-35_lightning_ii_-_fighter_jet_-_free" or "norika_varis_r35___www.vecarz.com"
    // into crisp, human-readable Outliner names ("F-35 Lightning II Fighter Jet", "Norika Varis R35").
    static std::string clean_imported_asset_name(std::string_view raw) {
        std::string s(raw);
        // Strip website suffixes ("www.", ".com", ".net", ".org") and trailing "free" download tags.
        auto strip_from = [&](std::string_view marker) {
            std::string low = s;
            for (char& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            const usize p = low.find(marker);
            if (p != std::string::npos && p >= 2) s.resize(p);
        };
        strip_from("www.");
        strip_from("http");
        strip_from("_free");
        strip_from("-free");
        strip_from(" free");

        // Replace underscores and isolated dashes with spaces, keeping hyphenated model numbers like "F-35".
        std::string out;
        out.reserve(s.size());
        bool prev_space = true;
        for (usize i = 0; i < s.size(); ++i) {
            const char c = s[i];
            const bool is_sep = (c == '_' || c == ' ' || c == '\t');
            const bool is_loose_dash = (c == '-' && (i == 0 || i + 1 >= s.size() || s[i - 1] == '_' || s[i - 1] == ' ' || s[i + 1] == '_' || s[i + 1] == ' '));
            if (is_sep || is_loose_dash) {
                if (!prev_space && !out.empty()) {
                    out.push_back(' ');
                    prev_space = true;
                }
            } else {
                out.push_back(prev_space ? static_cast<char>(std::toupper(static_cast<unsigned char>(c))) : c);
                prev_space = false;
            }
        }
        while (!out.empty() && (out.back() == ' ' || out.back() == '-' || out.back() == '_')) out.pop_back();
        if (out.size() > 36) out.resize(36);
        while (!out.empty() && out.back() == ' ') out.pop_back();
        return out.empty() ? std::string(raw) : out;
    }

    bool import_gltf_model(const std::filesystem::path& fp, renderer::WorldRenderer& world, Vec3 spawn_pos,
                           f32 scale_override = 0.0f) {
        const auto t_start = std::chrono::steady_clock::now();
        std::string err;
        auto model = renderer::load_model(fp, &err, /*max_texture_dim=*/4096); // .glb .gltf .fbx .obj
        if (!model.has_value()) {
            toast("Model import failed: " + err);
            return false;
        }
        const usize orig_prims = model->primitives.size();
        const usize tex_count = model->images.size();
        const Vec3 bmin = model->bounds_min;
        const Vec3 bmax = model->bounds_max;
        const Vec3 bsize{bmax.x - bmin.x, bmax.y - bmin.y, bmax.z - bmin.z};
        const Vec3 bcenter{(bmin.x + bmax.x) * 0.5f, bmin.y, (bmin.z + bmax.z) * 0.5f};
        const f32 max_dim = std::max({bsize.x, bsize.y, bsize.z, 1e-4f});
        const f32 auto_scale = compute_import_scale(max_dim, import_scale_mode, scale_override);
        const Mat4 norm_xf = math::scale({auto_scale, auto_scale, auto_scale})
                           * math::translate({-bcenter.x, -bcenter.y, -bcenter.z});

        // Auto-Spatial Clustering + Material-Batch Merging:
        // Small materials (<= 15k tris) merge into 1 batch; huge materials (> 15k tris, e.g. city-wide
        // concrete/facades) automatically partition into a GxG spatial XZ grid so every city block gets
        // tight frustum culling and independent Auto-LOD selection (LOD0..LOD3)!
        std::unordered_map<i32, usize> mat_tris;
        for (const auto& prim : model->primitives) {
            if (!prim.mesh.vertices.empty() && prim.mesh.indices.size() >= 3) {
                mat_tris[prim.material] += prim.mesh.indices.size() / 3;
            }
        }
        const Vec3 nbmin = math::transform_point(norm_xf, bmin);
        const Vec3 nbmax = math::transform_point(norm_xf, bmax);
        const f32 nx_span = std::max(nbmax.x - nbmin.x, 1e-4f);
        const f32 nz_span = std::max(nbmax.z - nbmin.z, 1e-4f);

        constexpr usize kMaxBatchVerts = 250000;
        std::vector<renderer::ModelPrimitive> merged;
        std::vector<Vec3> prim_mins;
        std::vector<Vec3> prim_maxs;
        // Key packs (material_id, cell_x, cell_z)
        std::unordered_map<u64, usize> active_batch;
        auto batch_key = [](i32 mat, u32 cx_i, u32 cz_i) -> u64 {
            return (static_cast<u64>(static_cast<u32>(mat + 1)) << 16u) |
                   ((cx_i & 0xFFu) << 8u) | (cz_i & 0xFFu);
        };
        auto open_batch = [&](i32 mat, u64 key) -> usize {
            const usize bi = merged.size();
            renderer::ModelPrimitive batch;
            batch.material = mat;
            batch.transform = Mat4::identity();
            merged.push_back(std::move(batch));
            prim_mins.push_back({1e9f, 1e9f, 1e9f});
            prim_maxs.push_back({-1e9f, -1e9f, -1e9f});
            active_batch[key] = bi;
            return bi;
        };

        usize total_verts = 0;
        usize total_tris = 0;
        for (auto& prim : model->primitives) {
            if (prim.mesh.vertices.empty() || prim.mesh.indices.size() < 3) {
                std::vector<renderer::Vertex>().swap(prim.mesh.vertices);
                std::vector<u32>().swap(prim.mesh.indices);
                continue;
            }
            const Mat4 full_xf = norm_xf * prim.transform;
            const Vec3 cx{full_xf.m[0][0], full_xf.m[0][1], full_xf.m[0][2]};
            const Vec3 cy{full_xf.m[1][0], full_xf.m[1][1], full_xf.m[1][2]};
            const Vec3 cz{full_xf.m[2][0], full_xf.m[2][1], full_xf.m[2][2]};
            const f32 det3 = math::dot(cx, math::cross(cy, cz));

            // Transform vertices into normalized asset space in-place.
            Vec3 lmin{1e9f, 1e9f, 1e9f}, lmax{-1e9f, -1e9f, -1e9f};
            for (auto& v : prim.mesh.vertices) {
                v.position = math::transform_point(full_xf, v.position);
                const Vec3 nrm = math::transform_normal(full_xf, v.normal);
                const f32 nlen = math::length(nrm);
                v.normal = nlen > 1e-8f ? (nrm * (1.0f / nlen)) : Vec3{0.0f, 1.0f, 0.0f};
                const Vec3 tv{v.tangent.x, v.tangent.y, v.tangent.z};
                if (math::dot(tv, tv) > 1e-10f) {
                    Vec3 tt{cx.x * tv.x + cy.x * tv.y + cz.x * tv.z,
                            cx.y * tv.x + cy.y * tv.y + cz.y * tv.z,
                            cx.z * tv.x + cy.z * tv.y + cz.z * tv.z};
                    tt = tt - v.normal * math::dot(v.normal, tt);
                    const f32 tlen = math::length(tt);
                    if (tlen > 1e-8f) {
                        tt = tt * (1.0f / tlen);
                        v.tangent = {tt.x, tt.y, tt.z, det3 < 0.0f ? -v.tangent.w : v.tangent.w};
                    }
                }
                lmin = {std::min(lmin.x, v.position.x), std::min(lmin.y, v.position.y), std::min(lmin.z, v.position.z)};
                lmax = {std::max(lmax.x, v.position.x), std::max(lmax.y, v.position.y), std::max(lmax.z, v.position.z)};
            }
            if (det3 < 0.0f) {
                for (usize k = 0; k + 2 < prim.mesh.indices.size(); k += 3) {
                    std::swap(prim.mesh.indices[k + 1], prim.mesh.indices[k + 2]);
                }
            }

            const usize m_tris = mat_tris[prim.material];
            const u32 grid_n = m_tris > 15000
                ? static_cast<u32>(std::clamp(static_cast<int>(std::ceil(std::sqrt(static_cast<f64>(m_tris) / 14000.0))), 2, 6))
                : 1u;
            const usize p_tris = prim.mesh.indices.size() / 3;
            const bool split_by_triangle =
                grid_n > 1 && p_tris > 20000 &&
                ((lmax.x - lmin.x) > nx_span * 0.30f || (lmax.z - lmin.z) > nz_span * 0.30f);

            if (!split_by_triangle) {
                const f32 mid_x = (lmin.x + lmax.x) * 0.5f;
                const f32 mid_z = (lmin.z + lmax.z) * 0.5f;
                const u32 cell_x = grid_n > 1
                    ? static_cast<u32>(std::clamp(static_cast<int>((mid_x - nbmin.x) / nx_span * static_cast<f32>(grid_n)), 0, static_cast<int>(grid_n) - 1))
                    : 0u;
                const u32 cell_z = grid_n > 1
                    ? static_cast<u32>(std::clamp(static_cast<int>((mid_z - nbmin.z) / nz_span * static_cast<f32>(grid_n)), 0, static_cast<int>(grid_n) - 1))
                    : 0u;
                const u64 key = batch_key(prim.material, cell_x, cell_z);
                usize bi = 0;
                auto it = active_batch.find(key);
                if (it != active_batch.end() &&
                    merged[it->second].mesh.vertices.size() + prim.mesh.vertices.size() <= kMaxBatchVerts) {
                    bi = it->second;
                } else {
                    bi = open_batch(prim.material, key);
                }
                auto& dst_mesh = merged[bi].mesh;
                const u32 base_vertex = static_cast<u32>(dst_mesh.vertices.size());
                dst_mesh.vertices.insert(dst_mesh.vertices.end(), prim.mesh.vertices.begin(), prim.mesh.vertices.end());
                dst_mesh.indices.reserve(dst_mesh.indices.size() + prim.mesh.indices.size());
                for (u32 idx : prim.mesh.indices) {
                    dst_mesh.indices.push_back(base_vertex + idx);
                }
                Vec3& pmin = prim_mins[bi];
                Vec3& pmax = prim_maxs[bi];
                pmin = {std::min(pmin.x, lmin.x), std::min(pmin.y, lmin.y), std::min(pmin.z, lmin.z)};
                pmax = {std::max(pmax.x, lmax.x), std::max(pmax.y, lmax.y), std::max(pmax.z, lmax.z)};
                total_verts += prim.mesh.vertices.size();
                total_tris += p_tris;
            } else {
                // Single giant primitive spanning the whole city: split triangles by centroid into GxG spatial cells!
                const u32 cell_count = grid_n * grid_n;
                std::vector<std::vector<u32>> cell_tris(cell_count);
                for (usize t = 0; t < p_tris; ++t) {
                    const u32 i0 = prim.mesh.indices[t * 3 + 0];
                    const u32 i1 = prim.mesh.indices[t * 3 + 1];
                    const u32 i2 = prim.mesh.indices[t * 3 + 2];
                    const Vec3& a = prim.mesh.vertices[i0].position;
                    const Vec3& b = prim.mesh.vertices[i1].position;
                    const Vec3& c = prim.mesh.vertices[i2].position;
                    const f32 tx = (a.x + b.x + c.x) * (1.0f / 3.0f);
                    const f32 tz = (a.z + b.z + c.z) * (1.0f / 3.0f);
                    const u32 cx_i = static_cast<u32>(std::clamp(static_cast<int>((tx - nbmin.x) / nx_span * static_cast<f32>(grid_n)), 0, static_cast<int>(grid_n) - 1));
                    const u32 cz_i = static_cast<u32>(std::clamp(static_cast<int>((tz - nbmin.z) / nz_span * static_cast<f32>(grid_n)), 0, static_cast<int>(grid_n) - 1));
                    auto& dst = cell_tris[cz_i * grid_n + cx_i];
                    dst.push_back(i0);
                    dst.push_back(i1);
                    dst.push_back(i2);
                }
                std::vector<u32> remap(prim.mesh.vertices.size(), ~0u);
                std::vector<u32> touched;
                for (u32 cz_i = 0; cz_i < grid_n; ++cz_i) {
                    for (u32 cx_i = 0; cx_i < grid_n; ++cx_i) {
                        const auto& tris = cell_tris[cz_i * grid_n + cx_i];
                        if (tris.empty()) continue;
                        const u64 key = batch_key(prim.material, cx_i, cz_i);
                        usize bi = 0;
                        auto it = active_batch.find(key);
                        if (it != active_batch.end() &&
                            merged[it->second].mesh.vertices.size() + tris.size() <= kMaxBatchVerts) {
                            bi = it->second;
                        } else {
                            bi = open_batch(prim.material, key);
                        }
                        auto& dst_mesh = merged[bi].mesh;
                        Vec3& pmin = prim_mins[bi];
                        Vec3& pmax = prim_maxs[bi];
                        dst_mesh.indices.reserve(dst_mesh.indices.size() + tris.size());
                        touched.clear();
                        for (u32 src_i : tris) {
                            u32 mapped = remap[src_i];
                            if (mapped == ~0u) {
                                mapped = static_cast<u32>(dst_mesh.vertices.size());
                                remap[src_i] = mapped;
                                touched.push_back(src_i);
                                const auto& v = prim.mesh.vertices[src_i];
                                dst_mesh.vertices.push_back(v);
                                pmin = {std::min(pmin.x, v.position.x), std::min(pmin.y, v.position.y), std::min(pmin.z, v.position.z)};
                                pmax = {std::max(pmax.x, v.position.x), std::max(pmax.y, v.position.y), std::max(pmax.z, v.position.z)};
                                ++total_verts;
                            }
                            dst_mesh.indices.push_back(mapped);
                        }
                        for (u32 src_i : touched) remap[src_i] = ~0u;
                        total_tris += tris.size() / 3;
                    }
                }
            }
            // Free source primitive memory immediately after spatial clustering.
            std::vector<renderer::Vertex>().swap(prim.mesh.vertices);
            std::vector<u32>().swap(prim.mesh.indices);
        }
        model->primitives = std::move(merged);
        const usize batch_count = model->primitives.size();

        const auto items = world.upload_model(std::move(*model), Mat4::identity());
        if (items.empty()) {
            toast("Model upload failed (GPU memory): " + fp.filename().string());
            return false;
        }
        const u32 grp = items.size() > 1 ? next_group_id_++ : 0u;
        push_undo();
        for (usize i = 0; i < items.size(); ++i) {
            CraftEntity e;
            e.name = clean_imported_asset_name(fp.stem().string()) + (items.size() > 1 ? std::format(" {}", i + 1) : "");
            e.mesh = items[i].mesh;
            e.material = items[i].material;
            e.position = spawn_pos;
            e.group_id = grp;
            if (i < prim_mins.size()) {
                const Vec3 mn = prim_mins[i], mx = prim_maxs[i];
                e.local_center = {(mn.x + mx.x) * 0.5f, (mn.y + mx.y) * 0.5f, (mn.z + mx.z) * 0.5f};
                e.half_extents = {std::max((mx.x - mn.x) * 0.5f, 0.05f),
                                  std::max((mx.y - mn.y) * 0.5f, 0.05f),
                                  std::max((mx.z - mn.z) * 0.5f, 0.05f)};
            } else {
                e.local_center = {0.0f, bsize.y * auto_scale * 0.5f, 0.0f};
                e.half_extents = {std::max(bsize.x * auto_scale * 0.5f, 0.1f),
                                  std::max(bsize.y * auto_scale * 0.5f, 0.1f),
                                  std::max(bsize.z * auto_scale * 0.5f, 0.1f)};
            }
            // CRITICAL: glTF PBR models use authentic UV maps & AO textures — never run Steep POM on AO!
            e.pom_depth = 0.0f;
            e.world_lock_uv = false;
            e.two_sided = items[i].two_sided;
            e.casts_shadow = true;
            if (i == 0) e.source_path = fp.string();
            entities.push_back(std::move(e));
        }
        if (!entities.empty()) selected = static_cast<int>(entities.size()) - 1;
        world.invalidate_contact_ao();
        world.invalidate_shadows();
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - t_start).count();
        NOVA_INFO("Craft", "Imported '{}' in {} ms: {} prims -> {} batches | {} verts, {} tris | {} textures",
                  fp.filename().string(), ms, orig_prims, batch_count, total_verts, total_tris, tex_count);
        toast(std::format("Imported {} ({}k tris, {} batches, {} ms)",
                          fp.filename().string(), (total_tris + 500) / 1000, batch_count, ms));
        return true;
    }

    // Computes an exact, mathematically guaranteed zero-overlap world position inside the active batch matrix!
    // Uses each model's real post-scale AABB (local_center, half_extents) with shelf-packing + generous aisles.
    [[nodiscard]] Vec3 place_in_batch_import_grid(Vec3 local_center, Vec3 half_extents) {
        auto& g = batch_import_grid_;
        const f32 hx = std::max(half_extents.x, 0.25f);
        const f32 hy = std::max(half_extents.y, 0.10f);
        const f32 hz = std::max(half_extents.z, 0.25f);
        const f32 wx = hx * 2.0f;
        const f32 wz = hz * 2.0f;
        const f32 gap = std::clamp(std::max(wx, wz) * 0.22f, 1.4f, 4.5f);

        if (g.col >= g.cols) {
            g.row_z += g.row_depth_z + std::clamp(g.row_depth_z * 0.22f, 1.6f, 5.0f);
            g.col = 0u;
            g.cursor_x = 0.0f;
            g.row_depth_z = 0.0f;
        }

        const f32 target_cx = g.origin.x + g.cursor_x + hx;
        const f32 target_cz = g.origin.z + g.row_z + hz;
        const f32 gy = clay_scene ? 0.0f : ground_height_at(target_cx, target_cz);

        g.cursor_x += wx + gap;
        g.row_depth_z = std::max(g.row_depth_z, wz);
        ++g.col;
        ++g.placed_count;

        // Offset by -local_center so even off-center GLB pivots sit strictly inside [cursor_x, cursor_x + wx]!
        return {target_cx - local_center.x, gy - (local_center.y - hy) + 0.005f, target_cz - local_center.z};
    }

    // ---- Non-blocking Asynchronous GLB/glTF Importer (background CPU parse + VGEO Cluster-DAG / Auto-LOD,
    // followed by time-sliced batched GPU upload -> ZERO Windows "Not Responding"!)
    void enqueue_async_import(const std::filesystem::path& fp, Vec3 spawn_pos, f32 scale_override = 0.0f,
                              bool package_into_vfs = false) {
        const bool already_busy = (import_job_ != nullptr) || !import_queue_.empty();
        if (!already_busy) {
            batch_import_grid_ = {};
            batch_import_grid_.origin = spawn_pos;
            batch_import_grid_.total_items = 1u;
            batch_import_grid_.active = false;
        } else {
            ++batch_import_grid_.total_items;
            batch_import_grid_.active = true;
            batch_import_grid_.cols = std::max<u32>(
                2u, static_cast<u32>(std::ceil(std::sqrt(static_cast<f64>(batch_import_grid_.total_items)))));
        }

        QueuedImport qi;
        qi.path = package_into_vfs ? fp : (project_active ? project_asset_path(fp) : fp);
        qi.spawn_pos = spawn_pos;
        qi.scale_override = scale_override;
        qi.scale_mode = import_scale_mode;
        qi.package_into_vfs = package_into_vfs;
        import_queue_.push_back(std::move(qi));
        if (!import_job_) {
            start_next_async_import();
        }
    }

    void cancel_current_task() {
        if (import_job_) {
            import_job_->cancel.store(true, std::memory_order_relaxed);
            import_job_->set_stage("Cancelling...");
            toast("Cancelling " + import_job_->filename + "...");
        }
    }

    void cancel_async_import() {
        import_queue_.clear();
        batch_import_grid_ = {};
        if (import_job_) {
            import_job_->cancel.store(true, std::memory_order_relaxed);
            import_job_->hyper_stream.stop();
            if (import_job_->worker.joinable()) {
                import_job_->worker.join();
            }
            import_job_.reset();
        }
    }

    [[nodiscard]] bool is_importing() const noexcept { return import_job_ != nullptr; }
    [[nodiscard]] usize active_task_count() const noexcept { return (import_job_ ? 1u : 0u) + import_queue_.size(); }

    void tick_async_import(renderer::WorldRenderer& world) {
        if (!import_job_) {
            if (!import_queue_.empty()) {
                start_next_async_import();
            } else if (batch_import_grid_.active) {
                batch_import_grid_ = {};
            }
            return;
        }
        auto& job = *import_job_;
        if (!job.dma_captured) {
            job.dma_start = world.upload_telemetry();
            job.dma_captured = true;
        }
        job.dma_now = world.upload_telemetry();

        if (job.phase == AsyncImportJob::Phase::CpuLoading) {
            if (!job.cpu_done.load(std::memory_order_acquire)) {
                return;
            }
            if (job.worker.joinable()) {
                job.worker.join();
            }
            if (!job.cpu_ok.load(std::memory_order_relaxed)) {
                job.hyper_stream.stop();
                const f64 secs = std::chrono::duration<f64>(std::chrono::steady_clock::now() - job.t_start).count();
                const bool was_cancel = job.cancel.load(std::memory_order_relaxed);
                record_task(job.filename, was_cancel ? "CANCEL" : "ERR",
                            was_cancel ? "Cancelled by user" : job.error_text, secs, false);
                toast(was_cancel ? ("Cancelled: " + job.filename) : ("Model import failed: " + job.error_text));
                import_job_.reset();
                start_next_async_import();
                return;
            }
            job.phase = AsyncImportJob::Phase::GpuMaterials;
            job.set_stage("HYPER-FORGE: Registering live PBR material slots...");
            job.progress.store(0.62f, std::memory_order_relaxed);
            return;
        }

        if (job.phase == AsyncImportJob::Phase::GpuMaterials) {
            if (job.cancel.load(std::memory_order_relaxed)) {
                job.hyper_stream.stop();
                const f64 secs = std::chrono::duration<f64>(std::chrono::steady_clock::now() - job.t_start).count();
                record_task(job.filename, "CANCEL", "Cancelled before GPU upload", secs, false);
                toast("Cancelled: " + job.filename);
                import_job_.reset();
                start_next_async_import();
                return;
            }
            // Instant placeholder PBR materials (model.images is empty; textures hot-swap live in Phase::GpuTextureStream!).
            job.mat_descriptors = job.model.materials;
            job.uploaded_materials.clear();
            job.uploaded_materials.reserve(job.mat_descriptors.size());
            job.double_sided.clear();
            job.double_sided.reserve(job.mat_descriptors.size());
            for (const auto& src : job.mat_descriptors) {
                renderer::PbrMaterial m;
                m.base_color_factor = src.base_color_factor;
                m.metallic = renderer::effective_metallic_factor(src, job.model.images);
                m.roughness = src.roughness_factor;
                m.emissive_factor = src.emissive_factor;
                m.normal_scale = src.normal_scale;
                m.occlusion_strength = src.occlusion_strength;
                m.ior = src.ior;
                m.specular_factor = src.specular_factor;
                m.clearcoat_factor = src.clearcoat_factor;
                m.clearcoat_roughness = src.clearcoat_roughness;
                m.transmission_factor = src.transmission_factor;
                m.attenuation_color = src.attenuation_color;      // KHR_materials_volume
                m.attenuation_distance = src.attenuation_distance;
                m.thin_walled = src.thin_walled;
                m.alpha_blend = (src.alpha_mode == renderer::AlphaMode::Blend) || (src.transmission_factor > 0.05f);
                m.alpha_cutoff = (!m.alpha_blend && src.alpha_mode == renderer::AlphaMode::Mask)
                                     ? std::max(src.alpha_cutoff, 1e-3f)
                                     : 0.0f;
                m.double_sided = src.double_sided || m.alpha_blend;
                job.uploaded_materials.push_back(world.add_material(m));
                job.double_sided.push_back(src.double_sided);
            }
            if (job.use_vgeo) {
                job.phase = AsyncImportJob::Phase::GpuMeshes;
                job.progress.store(0.68f, std::memory_order_relaxed);
                job.set_stage(std::format("HYPER-FORGE: GPU Ring DMA VGEO & BLAS ({} clusters)...",
                                          job.vgeo_asset.clusters.size()));
                return;
            }
            job.group_id = job.model.primitives.size() > 1 ? next_group_id_++ : 0u;
            job.pending_entities.reserve(job.model.primitives.size());
            job.phase = AsyncImportJob::Phase::GpuMeshes;
            job.progress.store(0.66f, std::memory_order_relaxed);
            return;
        }

        if (job.phase == AsyncImportJob::Phase::GpuMeshes) {
            if (job.use_vgeo) {
                const usize n_clusters = job.vgeo_asset.clusters.size();
                const usize n_slices = job.vgeo_asset.slices.size();
                const i32 first_src_mat = (n_slices == 1) ? job.vgeo_asset.slices[0].source_material : -1;
                const Vec3 bmin = job.vgeo_asset.bounds_min;
                const Vec3 bmax = job.vgeo_asset.bounds_max;

                std::vector<std::string> layer_names;
                std::vector<Vec3> layer_colors;
                layer_names.reserve(n_slices);
                layer_colors.reserve(n_slices);
                for (usize si = 0; si < n_slices; ++si) {
                    const auto& sl = job.vgeo_asset.slices[si];
                    const u32 tris_k = (sl.rt_index_count / 3 + 500) / 1000;
                    std::string lname;
                    Vec3 lcol{0.72f, 0.78f, 0.88f};
                    if (sl.source_material >= 0 && static_cast<usize>(sl.source_material) < job.mat_descriptors.size()) {
                        const auto& md = job.mat_descriptors[static_cast<usize>(sl.source_material)];
                        lname = md.name.empty() ? std::format("Mat_{}", sl.source_material) : md.name;
                        lcol = {std::clamp(md.base_color_factor.x, 0.15f, 1.0f),
                                std::clamp(md.base_color_factor.y, 0.15f, 1.0f),
                                std::clamp(md.base_color_factor.z, 0.15f, 1.0f)};
                    } else {
                        lname = std::format("Layer_{}", si);
                    }
                    layer_names.push_back(tris_k > 0 ? std::format("{} ({}k)", lname, tris_k) : lname);
                    layer_colors.push_back(lcol);
                }

                const renderer::VGeoId vg_id = world.upload_vgeo(job.vgeo_asset, job.uploaded_materials);
                job.vgeo_asset = {}; // free CPU Mega-Buffers immediately
                job.dma_now = world.upload_telemetry();

                if (!vg_id.valid()) {
                    job.hyper_stream.stop();
                    const f64 secs = std::chrono::duration<f64>(std::chrono::steady_clock::now() - job.t_start).count();
                    record_task(job.filename, "ERR", "GPU VRAM upload failed", secs, false);
                    toast("VGEO upload failed (GPU memory): " + job.filename);
                    import_job_.reset();
                    start_next_async_import();
                    return;
                }

                // PROGRESSIVE MATERIALIZATION: Spawn live 3D model IMMEDIATELY while textures keep streaming!
                push_undo();
                CraftEntity e;
                e.name = clean_imported_asset_name(job.path.stem().string());
                e.vgeo = vg_id;
                e.source_path = job.path.string();
                e.native_scale_inv = job.auto_scale > 1e-6f ? (1.0f / job.auto_scale) : 1.0f;
                e.vgeo_layer_names = std::move(layer_names);
                e.vgeo_layer_colors = std::move(layer_colors);
                if (n_slices == 1 && first_src_mat >= 0 &&
                    static_cast<usize>(first_src_mat) < job.uploaded_materials.size()) {
                    e.material = job.uploaded_materials[static_cast<usize>(first_src_mat)];
                }
                e.position = job.spawn_pos;
                e.pom_depth = 0.0f;
                e.world_lock_uv = false;
                e.casts_shadow = true;
                if (job.has_saved_state) {
                    e.rotation_deg = job.saved_rot;
                    e.scale = job.saved_scale;
                    e.visible = job.saved_visible;
                    e.locked = job.saved_locked;
                    e.vgeo_slice_mask = job.saved_slice_mask;
                    e.uv_tile = job.saved_uv_tile;
                    e.uv_offset = job.saved_uv_offset;
                    e.uv_rotation_deg = job.saved_uv_rotation;
                    e.pom_depth = job.saved_pom;
                    e.native_scale_inv = job.saved_native_inv;
                    e.world_lock_uv = job.saved_world_lock;
                    e.two_sided = job.saved_two_sided;
                    e.casts_shadow = job.saved_casts_shadow;
                    e.has_collider = job.saved_collider;
                    e.script_path = job.saved_script_path;
                    e.script_enabled = job.saved_script_enabled;
                    e.script_run_in_editor = job.saved_script_run_in_editor;
                    if (!job.saved_name.empty()) e.name = job.saved_name;
                    if (job.saved_smart.enabled) e.smart = job.saved_smart;
                    adopt_saved_guid(e, job.saved_guid);
                }
                e.local_center = {(bmin.x + bmax.x) * 0.5f, (bmin.y + bmax.y) * 0.5f, (bmin.z + bmax.z) * 0.5f};
                e.half_extents = {std::max((bmax.x - bmin.x) * 0.5f, 0.1f),
                                  std::max((bmax.y - bmin.y) * 0.5f, 0.1f),
                                  std::max((bmax.z - bmin.z) * 0.5f, 0.1f)};
                const bool in_batch_grid = !job.has_saved_state && batch_import_grid_.active;
                if (in_batch_grid) {
                    e.position = place_in_batch_import_grid(e.local_center, e.half_extents);
                }
                const u64 auto_col_proxy_mask = !job.has_saved_state
                                                    ? detect_vgeo_collision_layer_mask(e.vgeo_layer_names)
                                                    : 0ull;
                const f32 imported_rad = e.bounding_radius();
                if (imported_rad > 25.0f && !in_batch_grid) {
                    e.has_collider = (auto_col_proxy_mask != 0ull);
                    e.position = {0.0f, 0.0f, 0.0f};
                    for (auto& existing : entities) {
                        if (existing.kind == EntityKind::Terrain || existing.kind == EntityKind::Plane || existing.is_static_village) {
                            existing.visible = false;
                        }
                    }
                    clay_scene = false;
                    blank_scene = true;
                    // Auto-engage Cinema Aerial Perspective & Eye Adaptation for large imported cities/worlds!
                    if (sky.preset_id == 0 || sky.preset_id == 1) {
                        sky.fog_density = std::max(sky.fog_density, 0.00055f);
                        sky.lumina_living = std::max(sky.lumina_living, 0.32f);
                        sky.auto_exposure = std::max(sky.auto_exposure, 0.30f);
                    }
                }
                if (auto_col_proxy_mask != 0ull) {
                    // Auto-configure embedded collision layer (e.g. M_Collision) as invisible Physics BVH Proxy!
                    e.vgeo_slice_mask &= ~auto_col_proxy_mask;
                    e.vgeo_collision_mask = auto_col_proxy_mask;
                    e.has_collider = true;
                    e.use_complex_collision = true;
                    rigid_world_renderer_ = &world;
                    physics_world_dirty_ = true;
                }
                entities.push_back(std::move(e));
                selected = static_cast<int>(entities.size()) - 1;
                world.invalidate_contact_ao();
                world.invalidate_shadows();
                remember_recent_file(job.path, job.total_tris);
                if (!job.has_saved_state) {
                    scene_dirty = true;
                    autosave_rotating(); // safety copy only - the user's scene is saved when THEY save
                    asset_vfs_.request_rescan();
                }
                if (!job.has_saved_state && imported_rad > 12.0f) {
                    focus_entity(selected);
                }
                job.ttff_secs = std::chrono::duration<f64>(std::chrono::steady_clock::now() - job.t_start).count();
                job.vgeo_clusters_drawn_meta = n_clusters;
                job.vgeo_slices_meta = n_slices;
                job.phase = AsyncImportJob::Phase::GpuTextureStream;
                job.progress.store(0.75f, std::memory_order_relaxed);
                job.set_stage(std::format("LIVE IN VIEWPORT ({:.2f}s)! Streaming HD textures via GPU Ring...",
                                          job.ttff_secs));
                return;
            }
            const usize total = job.model.primitives.size();
            // For multi-GLB batch imports on the non-VGEO path, compute ONE zero-overlap matrix position per model
            // when the first primitive (next_mesh == 0) is uploaded so all sub-parts stay assembled together!
            if (job.next_mesh == 0 && !job.has_saved_state && batch_import_grid_.active) {
                Vec3 mmin{1e9f, 1e9f, 1e9f}, mmax{-1e9f, -1e9f, -1e9f};
                if (!job.prim_mins.empty() && job.prim_mins.size() == job.prim_maxs.size()) {
                    for (usize pi = 0; pi < job.prim_mins.size(); ++pi) {
                        mmin.x = std::min(mmin.x, job.prim_mins[pi].x);
                        mmin.y = std::min(mmin.y, job.prim_mins[pi].y);
                        mmin.z = std::min(mmin.z, job.prim_mins[pi].z);
                        mmax.x = std::max(mmax.x, job.prim_maxs[pi].x);
                        mmax.y = std::max(mmax.y, job.prim_maxs[pi].y);
                        mmax.z = std::max(mmax.z, job.prim_maxs[pi].z);
                    }
                } else {
                    const Vec3 half = job.bsize * (job.auto_scale * 0.5f);
                    mmin = {-half.x, 0.0f, -half.z};
                    mmax = {half.x, half.y * 2.0f, half.z};
                }
                const Vec3 lc{(mmin.x + mmax.x) * 0.5f, (mmin.y + mmax.y) * 0.5f, (mmin.z + mmax.z) * 0.5f};
                const Vec3 he{std::max((mmax.x - mmin.x) * 0.5f, 0.1f),
                              std::max((mmax.y - mmin.y) * 0.5f, 0.1f),
                              std::max((mmax.z - mmin.z) * 0.5f, 0.1f)};
                job.spawn_pos = place_in_batch_import_grid(lc, he);
            }
            const auto slice_start = std::chrono::steady_clock::now();
            constexpr f64 kBudgetMs = 12.0; // keep UI smooth at ~90+ FPS during GPU mesh uploads!

            world.begin_upload_batch();
            usize uploaded_in_slice = 0;
            while (job.next_mesh < total) {
                const usize i = job.next_mesh;
                auto& prim = job.model.primitives[i];
                const renderer::MeshId mesh_id = world.upload_with_lods(prim.mesh, job.lods[i]);
                std::vector<renderer::Vertex>().swap(prim.mesh.vertices);
                std::vector<u32>().swap(prim.mesh.indices);
                std::vector<renderer::MeshLod>().swap(job.lods[i]);

                if (mesh_id.id != 0) {
                    CraftEntity e;
                    e.name = clean_imported_asset_name(job.path.stem().string()) + (total > 1 ? std::format(" {}", i + 1) : "");
                    e.mesh = mesh_id;
                    if (prim.material >= 0 && static_cast<usize>(prim.material) < job.uploaded_materials.size()) {
                        e.material = job.uploaded_materials[static_cast<usize>(prim.material)];
                        e.two_sided = job.double_sided[static_cast<usize>(prim.material)];
                    } else {
                        if (!job.default_material.valid()) {
                            renderer::PbrMaterial m;
                            m.metallic = 0.0f;
                            job.default_material = world.add_material(m);
                        }
                        e.material = job.default_material;
                    }
                    e.position = job.spawn_pos;
                    e.group_id = job.group_id;
                    if (i < job.prim_mins.size()) {
                        const Vec3 mn = job.prim_mins[i], mx = job.prim_maxs[i];
                        e.local_center = {(mn.x + mx.x) * 0.5f, (mn.y + mx.y) * 0.5f, (mn.z + mx.z) * 0.5f};
                        e.half_extents = {std::max((mx.x - mn.x) * 0.5f, 0.05f),
                                          std::max((mx.y - mn.y) * 0.5f, 0.05f),
                                          std::max((mx.z - mn.z) * 0.5f, 0.05f)};
                    } else {
                        e.local_center = {0.0f, job.bsize.y * job.auto_scale * 0.5f, 0.0f};
                        e.half_extents = {std::max(job.bsize.x * job.auto_scale * 0.5f, 0.1f),
                                          std::max(job.bsize.y * job.auto_scale * 0.5f, 0.1f),
                                          std::max(job.bsize.z * job.auto_scale * 0.5f, 0.1f)};
                    }
                    e.pom_depth = 0.0f;
                    e.world_lock_uv = false;
                    e.casts_shadow = true;
                    if (i == 0) e.source_path = job.path.string();
                    e.native_scale_inv = job.auto_scale > 1e-6f ? (1.0f / job.auto_scale) : 1.0f;
                    if (job.has_saved_state) {
                        e.rotation_deg = job.saved_rot;
                        e.scale = job.saved_scale;
                        e.visible = job.saved_visible;
                        e.locked = job.saved_locked;
                        e.uv_tile = job.saved_uv_tile;
                        e.uv_offset = job.saved_uv_offset;
                        e.uv_rotation_deg = job.saved_uv_rotation;
                        e.pom_depth = job.saved_pom;
                        e.native_scale_inv = job.saved_native_inv;
                        e.world_lock_uv = job.saved_world_lock;
                        e.two_sided = job.saved_two_sided;
                        e.casts_shadow = job.saved_casts_shadow;
                        e.has_collider = job.saved_collider;
                        if (i == 0) {
                            e.script_path = job.saved_script_path;
                            e.script_enabled = job.saved_script_enabled;
                            e.script_run_in_editor = job.saved_script_run_in_editor;
                            if (!job.saved_name.empty()) e.name = job.saved_name;
                            if (job.saved_smart.enabled) e.smart = job.saved_smart;
                            adopt_saved_guid(e, job.saved_guid);
                        }
                    }
                    job.pending_entities.push_back(std::move(e));
                }

                ++job.next_mesh;
                ++uploaded_in_slice;
                const f64 elapsed_ms = std::chrono::duration<f64, std::milli>(
                    std::chrono::steady_clock::now() - slice_start).count();
                if (elapsed_ms >= kBudgetMs && uploaded_in_slice >= 2) {
                    break;
                }
            }
            world.end_upload_batch();
            job.dma_now = world.upload_telemetry();

            const f32 frac = total > 0 ? static_cast<f32>(job.next_mesh) / static_cast<f32>(total) : 1.0f;
            job.progress.store(0.66f + 0.12f * frac, std::memory_order_relaxed);
            job.set_stage(std::format("HYPER-FORGE: GPU Ring DMA meshes ({} / {})...", job.next_mesh, total));

            if (job.next_mesh >= total || job.cancel.load(std::memory_order_relaxed)) {
                if (job.cancel.load(std::memory_order_relaxed)) {
                    job.hyper_stream.stop();
                    const f64 secs = std::chrono::duration<f64>(std::chrono::steady_clock::now() - job.t_start).count();
                    record_task(job.filename, "CANCEL", "Cancelled during GPU upload", secs, false);
                    toast("Cancelled: " + job.filename);
                    import_job_.reset();
                    start_next_async_import();
                    return;
                }
                if (job.pending_entities.empty()) {
                    job.hyper_stream.stop();
                    const f64 secs = std::chrono::duration<f64>(std::chrono::steady_clock::now() - job.t_start).count();
                    record_task(job.filename, "ERR", "GPU memory upload failed", secs, false);
                    toast("Model upload failed (GPU memory): " + job.filename);
                    import_job_.reset();
                    start_next_async_import();
                    return;
                }
                // PROGRESSIVE MATERIALIZATION: Spawn entities IMMEDIATELY while textures stream live!
                push_undo();
                for (auto& e : job.pending_entities) {
                    entities.push_back(std::move(e));
                }
                job.pending_entities.clear();
                selected = static_cast<int>(entities.size()) - 1;
                world.invalidate_contact_ao();
                world.invalidate_shadows();
                remember_recent_file(job.path, job.total_tris);
                if (!job.has_saved_state) {
                    scene_dirty = true;
                    autosave_rotating(); // safety copy only - the user's scene is saved when THEY save
                    asset_vfs_.request_rescan();
                }
                job.ttff_secs = std::chrono::duration<f64>(std::chrono::steady_clock::now() - job.t_start).count();
                job.phase = AsyncImportJob::Phase::GpuTextureStream;
                job.progress.store(0.78f, std::memory_order_relaxed);
                job.set_stage(std::format("LIVE IN VIEWPORT ({:.2f}s)! Streaming HD textures via GPU Ring...",
                                          job.ttff_secs));
                return;
            }
            return;
        }

        if (job.phase == AsyncImportJob::Phase::GpuTextureStream) {
            if (job.cancel.load(std::memory_order_relaxed)) {
                job.hyper_stream.stop();
                const f64 secs = std::chrono::duration<f64>(std::chrono::steady_clock::now() - job.t_start).count();
                record_task(job.filename, "HYPER", std::format("Live ({:.2f}s) | tex stream stopped", job.ttff_secs), secs, true);
                import_job_.reset();
                start_next_async_import();
                return;
            }
            // Time-sliced live texture hot-swap via Persistent GPU Ring Staging Buffer (capped at 1 HD / 2 SD per frame
            // so BC-Forge GPU submits stay <4ms and the Studio viewport never hitches or freezes during import!).
            const auto slice_t0 = std::chrono::steady_clock::now();
            constexpr f64 kTexBudgetMs = 8.0;
            renderer::StreamedTexture st;
            bool opened_batch = false;
            u32 hot_swapped = 0;
            u32 max_in_slice = 2u;
            while (hot_swapped < max_in_slice && job.hyper_stream.pop_decoded_texture(st)) {
                if (std::max(st.image.width, st.image.height) >= 2048u) {
                    max_in_slice = 1u; // 1x 2K/4K BC7 texture per frame = silky 60-120 FPS live streaming
                }
                bool need_srgb = false;
                bool need_nrm = false;
                bool need_lin = false;
                for (const auto& md : job.mat_descriptors) {
                    if (md.base_color_image == st.image_index || md.emissive_image == st.image_index) need_srgb = true;
                    if (md.normal_image == st.image_index) need_nrm = true;
                    if (md.metallic_roughness_image == st.image_index || md.occlusion_image == st.image_index) {
                        need_lin = true;
                    }
                }
                if (need_srgb || need_nrm || need_lin) {
                    if (!opened_batch) {
                        world.begin_upload_batch();
                        opened_batch = true;
                    }
                    const rhi::TextureHandle h_srgb = need_srgb ? world.upload_texture(st.image, true, false) : rhi::TextureHandle{};
                    const rhi::TextureHandle h_nrm  = need_nrm  ? world.upload_texture(st.image, false, true) : rhi::TextureHandle{};
                    const rhi::TextureHandle h_lin  = need_lin  ? world.upload_texture(st.image, false, false) : rhi::TextureHandle{};
                    for (usize mi = 0; mi < job.mat_descriptors.size() && mi < job.uploaded_materials.size(); ++mi) {
                        const auto& md = job.mat_descriptors[mi];
                        const bool hit_s = (md.base_color_image == st.image_index || md.emissive_image == st.image_index);
                        const bool hit_n = (md.normal_image == st.image_index);
                        const bool hit_l = (md.metallic_roughness_image == st.image_index ||
                                            md.occlusion_image == st.image_index);
                        if (!hit_s && !hit_n && !hit_l) continue;
                        if (const renderer::PbrMaterial* cur = world.get_material(job.uploaded_materials[mi])) {
                            renderer::PbrMaterial updated = *cur;
                            if (md.base_color_image == st.image_index && h_srgb.valid()) updated.base_color = h_srgb;
                            if (md.emissive_image == st.image_index && h_srgb.valid()) updated.emissive = h_srgb;
                            if (md.normal_image == st.image_index && h_nrm.valid()) updated.normal = h_nrm;
                            if (md.metallic_roughness_image == st.image_index && h_lin.valid()) updated.metallic_roughness = h_lin;
                            if (md.occlusion_image == st.image_index && h_lin.valid()) updated.occlusion = h_lin;
                            world.update_material(job.uploaded_materials[mi], updated);
                        }
                    }
                }
                // Free CPU RGBA buffer immediately after GPU Ring copy!
                std::vector<u8>().swap(st.image.rgba);
                ++job.streamed_tex_uploaded;
                ++hot_swapped;
                const f64 ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - slice_t0).count();
                if (ms >= kTexBudgetMs) break;
            }
            if (opened_batch) {
                world.end_upload_batch();
                job.dma_now = world.upload_telemetry();
            }

            const renderer::HyperForgeStats hf = job.hyper_stream.stats();
            const u32 tot_tex = hf.total_textures;
            const f32 tf = tot_tex > 0 ? std::clamp(static_cast<f32>(job.streamed_tex_uploaded) / static_cast<f32>(tot_tex), 0.0f, 1.0f) : 1.0f;
            job.progress.store(0.75f + 0.25f * tf, std::memory_order_relaxed);
            if (tot_tex > 0) {
                job.set_stage(std::format("LIVE ({:.2f}s) | Hot-swapping HD textures ({} / {}) via GPU Ring...",
                                          job.ttff_secs, job.streamed_tex_uploaded, tot_tex));
            }

            if (job.hyper_stream.all_textures_done() && hot_swapped == 0) {
                const f64 secs = std::chrono::duration<f64>(std::chrono::steady_clock::now() - job.t_start).count();
                const usize dma_bytes = job.dma_now.total_dma_bytes >= job.dma_start.total_dma_bytes
                                            ? (job.dma_now.total_dma_bytes - job.dma_start.total_dma_bytes) : 0u;
                const f64 dma_ms = std::max(job.dma_now.total_dma_ms - job.dma_start.total_dma_ms, 0.001);
                const f64 gbps = (static_cast<f64>(dma_bytes) / (1024.0 * 1024.0 * 1024.0)) / (dma_ms * 0.001);
                job.hyper_stream.stop();

                const std::string tag = job.use_vgeo ? (job.vgeo_cache_hit ? "HYPER-CACHE" : "HYPER-VGEO") : "HYPER-LOD";
                record_task(job.filename, tag,
                            std::format("{}k tris | TTFF {:.2f}s | {}T | {:.1f}GB/s",
                                        (job.total_tris + 500) / 1000, job.ttff_secs, hf.cpu_workers, gbps),
                            secs, true);
                NOVA_INFO("HyperForge",
                          "Loaded '{}' in {:.0f} ms (TTFF {:.0f} ms) | {} {:.1f} MB | {} CPU cores | {} tex | DMA {:.1f} MB @ {:.2f} GB/s",
                          job.filename, secs * 1000.0, job.ttff_secs * 1000.0,
                          hf.zero_copy_mmap ? "MMAP-ZeroCopy" : "FileIO",
                          static_cast<f64>(hf.file_bytes) / (1024.0 * 1024.0), hf.cpu_workers,
                          job.streamed_tex_uploaded, static_cast<f64>(dma_bytes) / (1024.0 * 1024.0), gbps);
                toast(std::format("HYPER-FORGE {} {} ({}k tris | TTFF {:.2f}s | Total {:.2f}s)",
                                  job.vgeo_cache_hit ? "[CACHE]" : "[MMAP]", job.filename,
                                  (job.total_tris + 500) / 1000, job.ttff_secs, secs));
                import_job_.reset();
                start_next_async_import();
            }
        }
    }

    bool apply_texture_file_to_entity(const std::filesystem::path& fp, int target_idx,
                                      renderer::WorldRenderer& world) {
        renderer::ImageData img;
        if (!renderer::load_image_file(fp.string(), img)) return false;
        const bool is_square = (img.width >= 256 && img.width == img.height);
        bool is_2x2_atlas = false;
        if (is_square) {
            const u32 hw = img.width / 2;
            double b_sum = 0.0, r_sum = 0.0;
            int samples = 0;
            for (u32 y = 16; y < hw - 16; y += 16) {
                for (u32 x = hw + 16; x < img.width - 16; x += 16) {
                    const usize idx = (static_cast<usize>(y) * img.width + x) * 4;
                    r_sum += img.rgba[idx + 0];
                    b_sum += img.rgba[idx + 2];
                    ++samples;
                }
            }
            if (samples > 0 && (b_sum / samples) > 185.0 && (b_sum / samples) > (r_sum / samples) + 55.0) {
                is_2x2_atlas = true;
            }
        }
        auto crop_quad = [&](u32 x0, u32 y0, u32 w, u32 h) -> renderer::ImageData {
            renderer::ImageData q;
            q.width = w;
            q.height = h;
            q.rgba.resize(static_cast<usize>(w) * h * 4);
            for (u32 y = 0; y < h; ++y) {
                std::memcpy(q.rgba.data() + static_cast<usize>(y) * w * 4,
                            img.rgba.data() + (static_cast<usize>(y0 + y) * img.width + x0) * 4,
                            static_cast<usize>(w) * 4);
            }
            return q;
        };
        renderer::PbrMaterial pbr;
        MatCpuMapsCacheEntry cached_maps{};
        cached_maps.name = fp.stem().string();
        std::error_code ec_rel;
        const auto rel_fp = std::filesystem::relative(fp, asset_vfs_.root(), ec_rel);
        const std::string fp_rel_str = ec_rel ? fp.generic_string() : nova::editor::AssetVfs::normalize_rel(rel_fp);
        if (is_2x2_atlas) {
            const u32 hw = img.width / 2;
            const u32 pad = 2;
            const u32 sz = hw - pad * 2;
            auto q_alb = crop_quad(pad, pad, sz, sz);
            auto q_nrm = crop_quad(hw + pad, pad, sz, sz);
            auto q_rgh = crop_quad(pad, hw + pad, sz, sz);
            auto q_hgt = crop_quad(hw + pad, hw + pad, sz, sz);
            for (usize i = 0; i < q_rgh.rgba.size(); i += 4) {
                q_rgh.rgba[i + 0] = 255;
                q_rgh.rgba[i + 2] = 0;
                q_rgh.rgba[i + 3] = 255;
            }
            pbr.base_color = world.upload_texture(q_alb, true);
            pbr.normal = world.upload_texture(q_nrm, false);
            pbr.metallic_roughness = world.upload_texture(q_rgh, false);
            pbr.occlusion = world.upload_texture(q_hgt, false);
            pbr.metallic = 0.0f;
            pbr.roughness = 1.0f;
            pbr.normal_scale = 1.2f;
            pbr.occlusion_strength = 0.0f;
            cached_maps.tex_img = {std::move(q_alb), std::move(q_nrm), std::move(q_rgh), {}, std::move(q_hgt)};
            cached_maps.tex_rel = {fp_rel_str, "[Atlas] Normal", "[Atlas] Roughness", "", "[Atlas] AO"};
        } else {
            pbr.base_color = world.upload_texture(img, true);
            pbr.metallic = 0.0f;
            pbr.roughness = 0.85f;
            cached_maps.tex_img[0] = std::move(img);
            cached_maps.tex_rel[0] = fp_rel_str;
        }
        const renderer::MaterialId new_mat = world.add_material(pbr);
        if (new_mat.valid()) {
            mat_cpu_maps_cache_[new_mat.id] = std::move(cached_maps);
        }
        if (target_idx >= 0 && target_idx < static_cast<int>(entities.size())) {
            push_undo();
            entities[static_cast<usize>(target_idx)].material = new_mat;
            toast(is_2x2_atlas ? ("Auto-sliced 4-Map PBR Atlas -> " + entities[static_cast<usize>(target_idx)].name)
                               : ("Applied " + fp.filename().string() + " -> " + entities[static_cast<usize>(target_idx)].name));
            return true;
        }
        toast("Loaded texture: " + fp.filename().string() + " (select an object to apply)");
        return false;
    }

    // Align directional key/sun angle, color, and contrast-calibrated intensity to the active 360 HDRI's dominant light!
    // HDRI files come at arbitrary exposure. Scale them so their sky (sun excluded) gives the same diffuse
    // irradiance as the engine's physical sky: clear ~0.75, broken cloud ~0.9, overcast ~1.1 (engine units,
    // against a 3.0 daylight sun). Without this a typical .hdr lit the scene 3-20x too dark.
    [[nodiscard]] static f32 hdri_sky_contrast(const renderer::HdriInfo& hi) noexcept {
        return hi.peak_luminance / std::max(hi.sky_up_luminance, 1e-6f);
    }
    [[nodiscard]] static f32 hdri_calibration_for(const renderer::HdriInfo& hi) noexcept {
        const f32 contrast = hdri_sky_contrast(hi);
        const f32 target = contrast < 6.0f ? 1.10f : (contrast < 40.0f ? 0.90f : 0.75f);
        return std::clamp(target / std::max(hi.sky_up_luminance, 1e-6f), 0.001f, 4000.0f);
    }

    void match_sun_to_hdri(const renderer::WorldRenderer& world) {
        if (!world.has_hdri_environment()) return;
        const auto& hi = world.hdri_info();
        const f32 rot = math::radians(sky.hdri_rotation_deg);
        const f32 c = std::cos(-rot), sn = std::sin(-rot);
        Vec3 d{hi.dominant_dir.x * c - hi.dominant_dir.z * sn,
               std::clamp(hi.dominant_dir.y, 0.08f, 0.996f),
               hi.dominant_dir.x * sn + hi.dominant_dir.z * c};
        d = math::normalize(d);
        sky.sun_hour = 12.0f;
        sky.sun_tilt = std::clamp(std::asin(std::clamp(d.y, 0.08f, 0.996f)) * (180.0f / math::kPi), 15.0f, 88.0f);
        f32 az = std::atan2(d.x, -d.z) * (180.0f / math::kPi);
        if (az < 0.0f) az += 360.0f;
        sky.sun_azimuth = az;
        sky.sun_color = hi.dominant_color;
        // Dynamic-range contrast ratio calibrates both sun strength AND photographic shadow softness to the HDRI sky!
        // Sun strength from how much brighter the sun spot is than the (calibrated) sky
        const f32 contrast = hdri_sky_contrast(hi);
        if (contrast < 6.0f) {
            sky.sun_intensity = 0.30f; // overcast / studio IBL: the HDRI does almost all the lighting
            sky.sun_softness = 0.14f;
        } else if (contrast < 40.0f) {
            sky.sun_intensity = 1.60f; // broken cloud / hazy sun
            sky.sun_softness = 0.060f;
        } else {
            sky.sun_intensity = std::clamp(2.60f + std::log2(contrast / 40.0f) * 0.25f, 2.60f, 3.60f); // clear sun
            sky.sun_softness = 0.012f;
        }
        sky.dynamic_360_sky = false;
    }

    // Load ANY HDRI/EXR/PFM/RGBE/DDS/Panorama environment map onto the GPU (360 Sky Backdrop + SkyLight + GGX IBL + RT!)
    bool load_hdri_file(const std::filesystem::path& fp, renderer::WorldRenderer& world, bool auto_match_sun = true) {
        if (fp.empty()) return false;
        std::string err;
        if (!world.load_hdri_environment(fp, nullptr, &err)) {
            toast("HDRI failed: " + err);
            return false;
        }
        std::string fp_utf8;
        std::string fname_utf8;
        try {
            const auto u8p = fp.u8string();
            fp_utf8.assign(reinterpret_cast<const char*>(u8p.data()), u8p.size());
            const auto u8f = fp.filename().u8string();
            fname_utf8.assign(reinterpret_cast<const char*>(u8f.data()), u8f.size());
        } catch (...) {
            fp_utf8 = fp.string();
            fname_utf8 = fp.filename().string();
        }
        hdri_studio_.active = false;
        rose_hdri_uploaded_mode_ = -1;
        sky.hdri_path = project_source_reference(fp_utf8);
        sky.hdri_intensity = 1.0f;
        sky.hdri_calibration = hdri_calibration_for(world.hdri_info());
        sky.hdri_bg_brightness = 1.0f;
        sky.ambient = 0.85f;
        sky.dynamic_360_sky = false;
        if (auto_match_sun) {
            match_sun_to_hdri(world);
        }
        world.invalidate_shadows();
        world.invalidate_contact_ao();
        scene_dirty = true;
        const auto& hi = world.hdri_info();
        toast(std::format("360 HDRI Active: {} [{} {}x{}]",
                          fname_utf8, hi.format_label, hi.width, hi.height));
        return true;
    }

    void clear_hdri_file(renderer::WorldRenderer& world) {
        hdri_studio_.active = false;
        rose_hdri_uploaded_mode_ = -1;
        world.clear_hdri_environment();
        apply_sky_preset(sky.preset_id);
        world.invalidate_shadows();
        world.invalidate_contact_ao();
        toast("Cleared 360 HDRI — Procedural Dynamic Sky Active");
    }

    // Handle Windows Explorer Drag & Drop (.glb / .gltf models OR .hdr / .exr HDRIs OR .png / .jpg textures & 2x2 PBR atlases OR Content Browser import!)
    void handle_os_file_drops(const platform::Input& input, renderer::WorldRenderer& world,
                              const renderer::Camera& cam) {
        if (over_content_browser_ && content_browser_open) {
            ensure_vfs_initialized();
            std::vector<std::filesystem::path> paths;
            paths.reserve(input.dropped_files().size());
            for (const std::string& p : input.dropped_files()) {
                paths.emplace_back(std::u8string_view(reinterpret_cast<const char8_t*>(p.data()), p.size()));
            }
            const auto imported = asset_vfs_.import_files_into(cb_current_folder_, paths, cb_current_folder_.empty());
            if (!imported.empty()) {
                toast(std::format("Imported {} asset(s) into {}", imported.size(),
                                  cb_current_folder_.empty() ? "Assets" : ("Assets/" + cb_current_folder_)));
            }
            return;
        }
        auto persist_into_assets = [&](const std::filesystem::path& fp) -> std::filesystem::path {
            try {
                ensure_vfs_initialized();
                std::error_code ec;
                const auto vfs_root = std::filesystem::weakly_canonical(asset_vfs_.root(), ec);
                const auto fp_can = std::filesystem::weakly_canonical(fp, ec);
                const auto r_u8 = vfs_root.generic_u8string();
                const auto f_u8 = fp_can.generic_u8string();
                const bool inside = !r_u8.empty() && !f_u8.empty() && f_u8.starts_with(r_u8);
                if (!inside) {
                    const std::array<std::filesystem::path, 1> one{fp};
                    const auto imported = asset_vfs_.import_files_into("", one, true);
                    if (!imported.empty()) {
                        return imported.front().is_absolute() ? imported.front() : (asset_vfs_.root() / imported.front());
                    }
                }
            } catch (...) {
            }
            return fp;
        };

        // Image files dropped on the Material Studio graph become texture maps of the edited material (a single file
        // dropped on a texture node goes into that node's slot; otherwise the map type comes from the file name).
        std::vector<std::string> remaining_drops;
        {
            const Vec4 dc = mat_graph_.drop_canvas;
            const f32 mx = input.mouse_x(), my = input.mouse_y();
            const bool over_graph = win_mat_graph_.open && !win_mat_graph_.minimized && dc.z > 0.0f &&
                                    std::chrono::steady_clock::now() - mat_graph_.drop_seen < std::chrono::milliseconds(500) &&
                                    mx >= dc.x && mx <= dc.x + dc.z && my >= dc.y && my <= dc.y + dc.w;
            std::vector<std::filesystem::path> images;
            for (const std::string& path : input.dropped_files()) {
                const std::filesystem::path fp(std::u8string_view(reinterpret_cast<const char8_t*>(path.data()), path.size()));
                std::string ext = fp.extension().string();
                for (char& ch : ext) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                const bool is_img = ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".bmp" || ext == ".tga";
                if (over_graph && is_img) images.push_back(fp);
                else remaining_drops.push_back(path);
            }
            if (!images.empty()) {
                (void)import_textures_into_graph(images, images.size() == 1u ? mat_graph_.drop_hover_slot : -1, world);
            }
        }

        for (const std::string& path : remaining_drops) {
            // SDL3 delivers UTF-8 drop paths; construct path via u8string_view so Arabic/Unicode folders open cleanly on Windows!
            const std::filesystem::path fp(std::u8string_view(reinterpret_cast<const char8_t*>(path.data()), path.size()));
            std::string ext;
            try {
                const auto eu8 = fp.extension().u8string();
                ext.assign(reinterpret_cast<const char*>(eu8.data()), eu8.size());
            } catch (...) {
                ext = fp.extension().string();
            }
            for (char& ch : ext) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));

            if (ext == ".glb" || ext == ".gltf" || ext == ".fbx" || ext == ".obj") {
                ensure_vfs_initialized();
                std::error_code ec;
                const auto vfs_root = std::filesystem::weakly_canonical(asset_vfs_.root(), ec);
                const auto fp_can = std::filesystem::weakly_canonical(fp, ec);
                const auto r_u8 = vfs_root.generic_u8string();
                const auto f_u8 = fp_can.generic_u8string();
                const bool inside_assets = !r_u8.empty() && !f_u8.empty() && f_u8.starts_with(r_u8);
                const Vec3 fwd = math::normalize(cam.target - cam.position);
                Vec3 spawn = cam.position + fwd * 4.2f;
                if (clay_scene) {
                    spawn = {0.0f, 0.0f, 0.0f};
                } else {
                    spawn.y = ground_height_at(spawn.x, spawn.z) + 0.01f;
                }
                // Package external large GLBs on the background worker thread -> ZERO main-thread freeze!
                enqueue_async_import(fp, spawn, 0.0f, /*package_into_vfs=*/!inside_assets);
                toast("Queued async import: " + fp.filename().string());
            } else if (renderer::is_hdri_extension(fp)) {
                // Skip slow synchronous disk copy for giant 8K/16K (100MB-500MB+) HDRIs -> instant streaming load!
                std::error_code ec_sz;
                const u64 fsz = std::filesystem::file_size(fp, ec_sz);
                const std::filesystem::path load_fp = (!ec_sz && fsz > (64ull << 20)) ? fp : persist_into_assets(fp);
                (void)load_hdri_file(load_fp, world, true);
            } else if (nova::editor::classify_asset_path(fp, false) == nova::editor::AssetType::Material) {
                const std::filesystem::path saved_fp = persist_into_assets(fp);
                (void)apply_material_asset_to_entity(saved_fp, selected, world);
            } else if (ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".bmp" || ext == ".tga") {
                const std::filesystem::path saved_fp = persist_into_assets(fp);
                (void)apply_texture_file_to_entity(saved_fp, selected, world);
            } else if (audio::is_supported_audio_extension(fp)) {
                const std::filesystem::path saved_fp = persist_into_assets(fp);
                audition_audio_file(saved_fp);
            }
        }
    }

    // Update interactive editor UI, 3D gizmos, drag-and-drop & build UiOverlay vertices for this frame
