    // ============================================================ NOVA STUDIO 1.0 — ACCU-RIG STYLE AUTO-RIG HUMAN PRO WIZARD
    // Right-Click any 3D Model in Content Browser -> "Auto-Rig Human PRO..."!
    //   - Loads your ACTUAL 3D character mesh directly into the interactive Auto-Rig viewport!
    //   - Step 1 (Body Landmarks): AccuRIG color-coded pins (Orange Center / Blue Right / Lime-Green Left) + Mirror Symmetry
    //                              + Live NOVA Mannequin Reference Image with pulsing target callout & step instructions!
    //   - Step 2 (Fingers): 0 / 2 / 3 / 4 / 5 Fingers per hand (up to 30 finger joints -> 54 total!) + Zoom-to-Hand + Curl!
    //   - Step 3 (Bind & Test QA): 4-Bone Masked Heat Skinning deforming YOUR 3D MODEL LIVE in Walk/Run/Squat/Aim & 2-Bone IK!

    void ensure_rig_studio_init() {
        if (rig_studio_.initialized) return;
        rig_studio_.initialized = true;
        rig_studio_.rig.build_archetype(nova::rig::human::Archetype::Realistic, nova::rig::human::DetectedPose::APose);
        rig_studio_.rig.evaluate_pose();
    }

    void ensure_rig_ref_texture(rhi::Device& dev) {
        auto& rs = rig_studio_;
        if (rs.ref_tex.valid() || rs.ref_tex_tried) return;
        rs.ref_tex_tried = true;
        std::vector<std::filesystem::path> cands;
#ifdef NOVA_GUERRILLA_ASSET_DIR
        cands.push_back(std::filesystem::path(NOVA_GUERRILLA_ASSET_DIR) / "ui" / "nova_rig_reference.jpg");
#endif
        cands.push_back(asset_vfs_.root() / "ui" / "nova_rig_reference.jpg");
        cands.push_back(std::filesystem::path("assets/ui/nova_rig_reference.jpg"));
        for (const auto& p : cands) {
            renderer::ImageData img{};
            if (renderer::load_image_file(p.string(), img) && img.width > 0 && img.height > 0) {
                rs.ref_tex = dev.create_texture(
                    {img.width, img.height, rhi::Format::RGBA8_Unorm, false, true, img.rgba.data(), false});
                break;
            }
        }
    }

#ifdef NOVA_WITH_SKINTOKENS
    [[nodiscard]] u64 rig_rest_signature(const nova::rig::human::AutoRigHuman& rig) const noexcept {
        u64 h = 1469598103934665603ull;
        auto mix = [&h](f32 v) noexcept {
            h ^= std::bit_cast<u32>(v);
            h *= 1099511628211ull;
        };
        for (const auto& j : rig.joints) { mix(j.rest_pos.x); mix(j.rest_pos.y); mix(j.rest_pos.z); }
        return h;
    }

    void start_learned_rig_skin() {
        auto& rs = rig_studio_;
        if (rs.mesh_verts.empty() || rs.mesh_tris.empty()) {
            toast("Load a character mesh before learning skin weights.");
            return;
        }
        if (rs.learned_skin_running) { toast("SkinTokens is already binding this mesh."); return; }
        if (rs.skintokens_bundle_dir.empty()) {
            const auto selected = open_skintokens_bundle_file_dialog();
            if (selected.empty()) return;
            rs.skintokens_bundle_dir = selected.parent_path();
        }

        skintokens::mesh source{};
        source.vertices.reserve(rs.mesh_verts.size());
        source.normals.reserve(rs.mesh_normals.size());
        source.faces.reserve(rs.mesh_tris.size());
        for (const auto& v : rs.mesh_verts) source.vertices.push_back({v.x, v.y, v.z});
        for (const auto& n : rs.mesh_normals) source.normals.push_back({n.x, n.y, n.z});
        for (const auto& t : rs.mesh_tris) source.faces.push_back({t[0], t[1], t[2]});

        skintokens::skeleton target{};
        target.names.reserve(nova::rig::human::kBoneCount);
        target.parents.reserve(nova::rig::human::kBoneCount);
        target.rest_positions.reserve(nova::rig::human::kBoneCount);
        for (u32 i = 0; i < nova::rig::human::kBoneCount; ++i) {
            const auto& b = nova::rig::human::kBones[i];
            const auto& p = rs.rig.joints[i].rest_pos;
            target.names.emplace_back(b.name);
            target.parents.push_back(b.parent);
            target.rest_positions.push_back({p.x, p.y, p.z});
        }

        const auto bundle = rs.skintokens_bundle_dir;
        rs.learned_skin_mesh_revision = rs.mesh_revision;
        rs.learned_skin_job_rig_signature = rig_rest_signature(rs.rig);
        rs.learned_skin_running = true;
        rs.learned_skin_job = std::async(std::launch::async,
            [bundle, source = std::move(source), target = std::move(target)]() mutable {
                using Result = std::pair<std::vector<nova::rig::human::SkinWeight4>, std::string>;
                auto loaded = skintokens::model::load(bundle);
                if (!loaded) return Result{{}, "SkinTokens model load failed: " + loaded.error().message};
                skintokens::generation_options options{};
                options.surface_postprocess = false;
                auto binding = loaded->bind(source, target, options);
                if (!binding) return Result{{}, "SkinTokens binding failed: " + binding.error().message};
                if (!binding->learned || binding->weights.size() != source.vertices.size() ||
                    binding->joints.size() != source.vertices.size())
                    return Result{{}, "SkinTokens returned an invalid or non-learned binding."};

                std::vector<nova::rig::human::SkinWeight4> out(source.vertices.size());
                for (usize i = 0; i < out.size(); ++i) {
                    auto& dst = out[i];
                    f32 sum = 0.0f;
                    for (u32 k = 0; k < 4; ++k) {
                        const u16 joint = binding->joints[i][k];
                        const f32 weight = binding->weights[i][k];
                        if (joint >= nova::rig::human::kBoneCount || !std::isfinite(weight) || weight < 0.0f)
                            return Result{{}, "SkinTokens produced an invalid joint index or weight."};
                        dst.joints[k] = static_cast<u8>(joint);
                        dst.weights[k] = weight;
                        sum += weight;
                    }
                    if (!std::isfinite(sum) || sum < 1e-6f)
                        return Result{{}, "SkinTokens produced an empty vertex binding."};
                    for (f32& weight : dst.weights) weight /= sum;
                }
                return Result{std::move(out), {}};
            });
        toast("SkinTokens is learning skin weights. This may take a few minutes on CPU.");
    }

    void finish_learned_rig_skin_if_ready() {
        auto& rs = rig_studio_;
        if (!rs.learned_skin_running ||
            rs.learned_skin_job.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
        auto [weights, error] = rs.learned_skin_job.get();
        rs.learned_skin_running = false;
        if (!error.empty()) { toast(std::move(error)); return; }
        if (rs.learned_skin_mesh_revision != rs.mesh_revision ||
            rs.learned_skin_job_rig_signature != rig_rest_signature(rs.rig) ||
            weights.size() != rs.mesh_verts.size()) {
            toast("Mesh or landmarks changed during inference. Run Learn Skin again.");
            return;
        }
        rs.learned_skin_weights = std::move(weights);
        rs.learned_skin_rig_signature = rs.learned_skin_job_rig_signature;
        bind_rig_preview_mesh();
        rs.preview_dirty = true;
        toast("Learned SkinTokens weights applied to the NOVA skeleton.");
    }
#endif

    void bind_rig_preview_mesh() {
        auto& rs = rig_studio_;
        if (rs.mesh_verts.empty()) { rs.mesh_bound = false; return; }
        rs.mesh_deformed.resize(rs.mesh_verts.size());
        bool use_learned = false;
        (void)use_learned;
#ifdef NOVA_WITH_SKINTOKENS
        use_learned = rs.learned_skin_weights.size() == rs.mesh_verts.size() &&
                      rs.learned_skin_rig_signature == rig_rest_signature(rs.rig);
        if (use_learned) {
            rs.mesh_weights = rs.learned_skin_weights;
        } else
#endif
        {
            // Smart Skin: geodesic volume weights (solid voxel body, per-bone shortest path inside it, anatomical
            // rules, rigid loose parts). Falls back to the distance weights if the mesh can't be voxelized.
            const auto t0 = std::chrono::steady_clock::now();
            const auto gst = rs.rig.compute_mesh_weights_geodesic(rs.mesh_verts, rs.mesh_tris, rs.mesh_weights);
            if (gst.ok) {
                rs.rig.smooth_mesh_weights(rs.mesh_weights, rs.mesh_tris, 2, 0.5f);
                const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
                toast(std::format("Smart Skin: volume {}x{}x{} ({:.1f} mm voxels), {} rigid parts, {:.0f} ms",
                                  gst.nx, gst.ny, gst.nz, gst.voxel_m * 1000.0f, gst.rigid_islands, ms));
            } else {
                rs.mesh_weights.resize(rs.mesh_verts.size());
                for (usize i = 0; i < rs.mesh_verts.size(); ++i)
                    rs.mesh_weights[i] = rs.rig.compute_vertex_weights(rs.mesh_verts[i]);
                rs.rig.smooth_mesh_weights(rs.mesh_weights, rs.mesh_tris, 3, 0.5f);
            }
        }
        for (usize i = 0; i < rs.mesh_verts.size(); ++i) {
            rs.mesh_deformed[i] = rs.mesh_verts[i];
        }
        rs.mesh_bound = true;
    }

    void refit_rig_fingers() {
        auto& rs = rig_studio_;
        bool ok = false;
        if (!rs.hand_src_tris.empty()) ok = rs.rig.auto_fit_fingers_from_mesh(rs.hand_src_verts, rs.hand_src_tris);
        if (!ok) {
            if (!rs.mesh_verts.empty()) rs.rig.auto_fit_fingers_from_vertices(rs.mesh_verts);
            else rs.rig.rebuild_fingers();
        }
        rs.preview_dirty = true;
    }

    void open_auto_rig_for_model(const std::filesystem::path& path, renderer::WorldRenderer& world) {
        (void)world;
        ensure_rig_studio_init();
        auto& rs = rig_studio_;
        std::string err;
        // Load geometry rapidly (low texture cap since we only need crisp 3D mesh geometry for Auto-Rig!)
        auto model = renderer::load_model(path, &err, /*max_texture_dim=*/64);
        if (!model || model->primitives.empty()) {
            toast("RigForge: Could not read mesh from " + path.filename().string());
            open_rig_studio();
            return;
        }

        // Pass 1: Compute exact transformed world bounds across ALL primitives (zero allocations!)
        usize total_tris = 0;
        Vec3 bmin{1e9f, 1e9f, 1e9f}, bmax{-1e9f, -1e9f, -1e9f};
        for (const auto& pr : model->primitives) {
            if (pr.mesh.vertices.empty() || pr.mesh.indices.size() < 3u) continue;
            total_tris += pr.mesh.indices.size() / 3u;
            const Mat4 xf = pr.transform;
            for (const auto& v : pr.mesh.vertices) {
                const Vec3 p = math::transform_point(xf, v.position);
                bmin.x = std::min(bmin.x, p.x); bmin.y = std::min(bmin.y, p.y); bmin.z = std::min(bmin.z, p.z);
                bmax.x = std::max(bmax.x, p.x); bmax.y = std::max(bmax.y, p.y); bmax.z = std::max(bmax.z, p.z);
            }
        }
        if (total_tris == 0u) {
            toast("RigForge: No triangles found in " + path.filename().string());
            open_rig_studio();
            return;
        }

        // Detect Z-up exported models & compute character-space normalization (feet at Y=0, centered X/Z, realistic human scale)
        const Vec3 span0 = bmax - bmin;
        const bool z_up = (span0.z > span0.y * 1.35f && span0.z > span0.x * 1.05f);
        if (z_up) {
            const Vec3 nbmin{bmin.x, bmin.z, -bmax.y};
            const Vec3 nbmax{bmax.x, bmax.z, -bmin.y};
            bmin = nbmin; bmax = nbmax;
        }
        const f32 raw_h = std::max(bmax.y - bmin.y, 1e-4f);
        const f32 scale_to_m = (raw_h > 3.5f || raw_h < 0.85f) ? (1.80f / raw_h) : 1.0f;
        const f32 cx0 = 0.5f * (bmin.x + bmax.x);
        const f32 cz0 = 0.5f * (bmin.z + bmax.z);
        const f32 norm_h = raw_h * scale_to_m;

        auto to_norm_pos = [&](const Vec3& wp) noexcept -> Vec3 {
            const Vec3 q = z_up ? Vec3{wp.x, wp.z, -wp.y} : wp;
            return {(q.x - cx0) * scale_to_m, (q.y - bmin.y) * scale_to_m, (q.z - cz0) * scale_to_m};
        };
        auto to_norm_nrm = [&](const Vec3& wn) noexcept -> Vec3 {
            return z_up ? Vec3{wn.x, wn.z, -wn.y} : wn;
        };

        std::vector<Vec3> raw_v;
        std::vector<Vec3> raw_n;
        std::vector<std::array<u32, 3>> tris;

        // Pass 2: Exact mesh for <= 55k tris, OR Watertight Rossignac-Borrel 3D Grid Vertex Clustering for High-Poly/ZBrush (1.5M+ tris)!
        // Zero holes, zero confetti: collapses sub-9mm micro-tris while keeping EVERY connected macro-triangle intact!
        if (total_tris <= 55000u) {
            raw_v.reserve(total_tris);
            raw_n.reserve(total_tris);
            tris.reserve(total_tris);
            for (const auto& pr : model->primitives) {
                const auto& vs = pr.mesh.vertices;
                const auto& idx = pr.mesh.indices;
                if (vs.empty() || idx.size() < 3u) continue;
                const Mat4 xf = pr.transform;
                const Vec3 c0{xf.m[0][0], xf.m[0][1], xf.m[0][2]};
                const Vec3 c1{xf.m[1][0], xf.m[1][1], xf.m[1][2]};
                const Vec3 c2{xf.m[2][0], xf.m[2][1], xf.m[2][2]};
                const bool flip_wind = math::dot(c0, math::cross(c1, c2)) < 0.0f;
                const u32 base_v = static_cast<u32>(raw_v.size());
                for (const auto& v : vs) {
                    raw_v.push_back(to_norm_pos(math::transform_point(xf, v.position)));
                    Vec3 n = to_norm_nrm(math::transform_normal(xf, v.normal));
                    const f32 nl = math::length(n);
                    raw_n.push_back(nl > 1e-5f ? (n * (1.0f / nl)) : Vec3{0.0f, 1.0f, 0.0f});
                }
                for (usize t = 0; t + 2u < idx.size(); t += 3u) {
                    const u32 i0 = idx[t];
                    u32 i1 = idx[t + 1u], i2 = idx[t + 2u];
                    if (i0 >= vs.size() || i1 >= vs.size() || i2 >= vs.size()) continue;
                    if (i0 == i1 || i1 == i2 || i2 == i0) continue;
                    if (flip_wind) std::swap(i1, i2);
                    tris.push_back({base_v + i0, base_v + i1, base_v + i2});
                }
            }
        } else {
            // Ultra-fine ~5.5mm 3D spatial clustering -> crisp finger & armor detail with zero holes!
            const f32 inv_cell = 340.0f / std::max(norm_h, 0.25f);
            std::unordered_map<u64, u32> cell_to_vid;
            cell_to_vid.reserve(96000u);
            std::vector<u32> v_cnt;
            v_cnt.reserve(96000u);
            raw_v.reserve(96000u);
            raw_n.reserve(96000u);
            tris.reserve(140000u);

            std::unordered_set<u64> seen_tris;
            seen_tris.reserve(180000u);

            auto pack_cell = [&](const Vec3& p) noexcept -> u64 {
                const i64 ix = static_cast<i64>(std::floor(p.x * inv_cell)) + 524288ll;
                const i64 iy = static_cast<i64>(std::floor(p.y * inv_cell)) + 524288ll;
                const i64 iz = static_cast<i64>(std::floor(p.z * inv_cell)) + 524288ll;
                return (static_cast<u64>(ix & 0xFFFFFull) << 40) |
                       (static_cast<u64>(iy & 0xFFFFFull) << 20) |
                       static_cast<u64>(iz & 0xFFFFFull);
            };

            for (const auto& pr : model->primitives) {
                const auto& vs = pr.mesh.vertices;
                const auto& idx = pr.mesh.indices;
                if (vs.empty() || idx.size() < 3u) continue;
                const Mat4 xf = pr.transform;
                const Vec3 c0{xf.m[0][0], xf.m[0][1], xf.m[0][2]};
                const Vec3 c1{xf.m[1][0], xf.m[1][1], xf.m[1][2]};
                const Vec3 c2{xf.m[2][0], xf.m[2][1], xf.m[2][2]};
                const bool flip_wind = math::dot(c0, math::cross(c1, c2)) < 0.0f;

                std::vector<u32> vmap(vs.size());
                for (usize i = 0; i < vs.size(); ++i) {
                    const Vec3 p = to_norm_pos(math::transform_point(xf, vs[i].position));
                    const Vec3 n = to_norm_nrm(math::transform_normal(xf, vs[i].normal));
                    const u64 key = pack_cell(p);
                    auto [it, inserted] = cell_to_vid.emplace(key, static_cast<u32>(raw_v.size()));
                    if (inserted) {
                        raw_v.push_back(p);
                        raw_n.push_back(n);
                        v_cnt.push_back(1u);
                    } else {
                        const u32 vid = it->second;
                        raw_v[vid] = raw_v[vid] + p;
                        raw_n[vid] = raw_n[vid] + n;
                        ++v_cnt[vid];
                    }
                    vmap[i] = it->second;
                }
                for (usize t = 0; t + 2u < idx.size(); t += 3u) {
                    const u32 i0 = idx[t];
                    u32 i1 = idx[t + 1u], i2 = idx[t + 2u];
                    if (i0 >= vs.size() || i1 >= vs.size() || i2 >= vs.size()) continue;
                    if (flip_wind) std::swap(i1, i2);
                    const u32 a = vmap[i0], b = vmap[i1], c = vmap[i2];
                    if (a == b || b == c || c == a) continue;
                    // Deduplicate coincident cell-triangles
                    u32 s0 = a, s1 = b, s2 = c;
                    if (s0 > s1) std::swap(s0, s1);
                    if (s1 > s2) std::swap(s1, s2);
                    if (s0 > s1) std::swap(s0, s1);
                    const u64 tkey = (static_cast<u64>(s0) << 42) ^ (static_cast<u64>(s1) << 21) ^ static_cast<u64>(s2);
                    if (seen_tris.insert(tkey).second) {
                        tris.push_back({a, b, c});
                    }
                }
            }
            for (usize i = 0; i < raw_v.size(); ++i) {
                const f32 inv = 1.0f / static_cast<f32>(std::max(v_cnt[i], 1u));
                raw_v[i] = raw_v[i] * inv;
                const f32 nl = math::length(raw_n[i]);
                raw_n[i] = (nl > 1e-5f) ? (raw_n[i] * (1.0f / nl)) : Vec3{0.0f, 1.0f, 0.0f};
            }
        }

        // Fill any degenerate vertex normals from connected triangle face normals
        for (const auto& t : tris) {
            if (math::length(raw_n[t[0]]) < 0.1f || math::length(raw_n[t[1]]) < 0.1f || math::length(raw_n[t[2]]) < 0.1f) {
                const Vec3 fn = math::cross(raw_v[t[1]] - raw_v[t[0]], raw_v[t[2]] - raw_v[t[0]]);
                raw_n[t[0]] = raw_n[t[0]] + fn;
                raw_n[t[1]] = raw_n[t[1]] + fn;
                raw_n[t[2]] = raw_n[t[2]] + fn;
            }
        }
        for (auto& n : raw_n) {
            const f32 nl = math::length(n);
            n = (nl > 1e-5f) ? (n * (1.0f / nl)) : Vec3{0.0f, 1.0f, 0.0f};
        }

        rs.model_name = path.filename().string();
        rs.model_path = path;
#ifdef NOVA_WITH_SKINTOKENS
        ++rs.mesh_revision;
        rs.learned_skin_weights.clear();
        rs.learned_skin_rig_signature = 0;
#endif
        rs.mesh_verts = std::move(raw_v);
        rs.mesh_normals = std::move(raw_n);
        rs.mesh_tris = std::move(tris);
        rs.rig.auto_fit_from_vertices(rs.mesh_verts);
        rs.hand_src_verts.clear();
        rs.hand_src_tris.clear();
        {
            const f32 H_fit = std::max(rs.rig.report.height_m, 0.25f);
            const f32 R = 0.20f * H_fit;
            const f32 R2 = R * R;
            const Vec3 wl = rs.rig.joints[static_cast<u32>(nova::rig::human::BoneId::HandL)].rest_pos;
            const Vec3 wr = rs.rig.joints[static_cast<u32>(nova::rig::human::BoneId::HandR)].rest_pos;
            auto dist2 = [](const Vec3& a, const Vec3& b) noexcept -> f32 {
                const Vec3 d = a - b;
                return d.x * d.x + d.y * d.y + d.z * d.z;
            };

            std::vector<Vec3> hv_tmp;
            std::vector<std::array<u32, 3>> ht_tmp;
            for (const auto& pr : model->primitives) {
                const auto& vs = pr.mesh.vertices;
                const auto& idx = pr.mesh.indices;
                if (vs.empty() || idx.size() < 3u) continue;
                const Mat4 xf = pr.transform;
                const Vec3 c0{xf.m[0][0], xf.m[0][1], xf.m[0][2]};
                const Vec3 c1{xf.m[1][0], xf.m[1][1], xf.m[1][2]};
                const Vec3 c2{xf.m[2][0], xf.m[2][1], xf.m[2][2]};
                const bool flip_wind = math::dot(c0, math::cross(c1, c2)) < 0.0f;

                std::vector<u32> remap(vs.size(), ~0u);
                for (usize t = 0u; t + 2u < idx.size(); t += 3u) {
                    const u32 i0 = idx[t];
                    u32 i1 = idx[t + 1u], i2 = idx[t + 2u];
                    if (i0 >= vs.size() || i1 >= vs.size() || i2 >= vs.size()) continue;
                    if (i0 == i1 || i1 == i2 || i2 == i0) continue;
                    if (flip_wind) std::swap(i1, i2);
                    const Vec3 p0 = to_norm_pos(math::transform_point(xf, vs[i0].position));
                    const Vec3 p1 = to_norm_pos(math::transform_point(xf, vs[i1].position));
                    const Vec3 p2 = to_norm_pos(math::transform_point(xf, vs[i2].position));
                    const bool near_hand =
                        dist2(p0, wl) <= R2 || dist2(p1, wl) <= R2 || dist2(p2, wl) <= R2 ||
                        dist2(p0, wr) <= R2 || dist2(p1, wr) <= R2 || dist2(p2, wr) <= R2;
                    if (!near_hand) continue;
                    auto map_v = [&](u32 vi, const Vec3& p) -> u32 {
                        if (remap[vi] != ~0u) return remap[vi];
                        const u32 nv = static_cast<u32>(hv_tmp.size());
                        remap[vi] = nv;
                        hv_tmp.push_back(p);
                        return nv;
                    };
                    ht_tmp.push_back({map_v(i0, p0), map_v(i1, p1), map_v(i2, p2)});
                }
            }
            constexpr usize kMaxHandTris = 600000u;
            if (ht_tmp.size() <= kMaxHandTris) {
                rs.hand_src_verts = std::move(hv_tmp);
                rs.hand_src_tris = std::move(ht_tmp);
            } else {
                const usize stride = (ht_tmp.size() + kMaxHandTris - 1u) / kMaxHandTris;
                std::vector<u32> vmap(hv_tmp.size(), ~0u);
                rs.hand_src_tris.reserve(kMaxHandTris);
                for (usize t = 0u; t < ht_tmp.size(); t += stride) {
                    const auto& tri = ht_tmp[t];
                    std::array<u32, 3> out_t{};
                    for (int k = 0; k < 3; ++k) {
                        const u32 vi = tri[static_cast<usize>(k)];
                        if (vmap[vi] == ~0u) {
                            vmap[vi] = static_cast<u32>(rs.hand_src_verts.size());
                            rs.hand_src_verts.push_back(hv_tmp[vi]);
                        }
                        out_t[static_cast<usize>(k)] = vmap[vi];
                    }
                    rs.hand_src_tris.push_back(out_t);
                }
            }
        }
        refit_rig_fingers();
        rs.rig.evaluate_pose();
        bind_rig_preview_mesh();

        rs.wizard_step = 0;
        rs.edit_landmarks = true;
        rs.scenario = nova::rig::human::TestScenario::BindPose;
        rs.hand_zoom = 0;
        rs.cam_theta = rs.cam_target_theta = 0.0f;
        rs.cam_phi   = rs.cam_target_phi   = 1.54f;
        rs.cam_dist  = rs.cam_target_dist  = rs.rig.report.height_m * 1.48f;
        rs.cam_focus = rs.cam_target_focus = {0.0f, rs.rig.report.height_m * 0.50f, 0.0f};
        rs.cam_focus_init = true;
        rs.scene_dirty = true;
        rs.preview_dirty = true;
        open_rig_studio();
        toast(std::format("RigForge Loaded '{}' ({:.2f}m, {}, {}k watertight tris) | Fingers: {} — Step 1: Verify Landmarks!",
                          rs.model_name, rs.rig.report.height_m,
                          nova::rig::human::AutoRigHuman::pose_name(rs.rig.report.detected_pose),
                          (rs.mesh_tris.size() + 500u) / 1000u,
                          rs.rig.hand_fit[0].from_mesh ? "mesh-traced" : "PCA"));
    }

    // Hardware raster viewport: the character drawn by the GPU look-dev pass (real depth buffer, perspective-correct
    // interpolation, full mesh resolution, no ray tracing), with the exact projection the pins / bones overlay uses.
    rhi::TextureHandle submit_rig_gpu_view(renderer::WorldRenderer& world, const Vec3& eye, const Vec3& target,
                                           f32 focal, f32 vp_w, f32 vp_h, bool use_skinned) {
        auto& rs = rig_studio_;
        auto& rig = rs.rig;
        const usize nv = rs.mesh_verts.size();
        if (nv == 0u || rs.mesh_tris.empty() || rs.mesh_normals.size() != nv || vp_w < 16.0f || vp_h < 16.0f) return {};

        const bool topo_changed = rs.gpu_mesh.id == 0u || rs.gpu_mesh_vcount != nv ||
                                  rs.gpu_mesh_tcount != rs.mesh_tris.size() || rs.gpu_mesh_src != rs.mesh_verts.data();
        if (topo_changed) {
            renderer::MeshData md;
            md.vertices.resize(nv);
            for (usize i = 0; i < nv; ++i) {
                auto& v = md.vertices[i];
                v.position = rs.mesh_verts[i];
                v.normal = rs.mesh_normals[i];
                v.color = {0.80f, 0.82f, 0.86f, 0.0f};
                v.uv = {0.0f, 0.0f};
                v.tangent = {0.0f, 0.0f, 0.0f, 0.0f};
            }
            md.indices.reserve(rs.mesh_tris.size() * 3u);
            for (const auto& t : rs.mesh_tris) { md.indices.push_back(t[0]); md.indices.push_back(t[1]); md.indices.push_back(t[2]); }
            rs.gpu_mesh = world.upload_dynamic(md);
            if (rs.gpu_mesh.id == 0u) return {};
            rs.gpu_mesh_vcount = nv;
            rs.gpu_mesh_tcount = rs.mesh_tris.size();
            rs.gpu_mesh_src = rs.mesh_verts.data();
            rs.gpu_verts = std::move(md.vertices);
            rs.gpu_mesh_posed = false;
        }

        const bool can_skin = use_skinned && rs.mesh_bound && rs.mesh_weights.size() == nv;
        if (can_skin) {
            for (usize i = 0; i < nv; ++i) {
                rs.gpu_verts[i].position = rig.skin_point(rs.mesh_verts[i], rs.mesh_weights[i]);
                rs.gpu_verts[i].normal = rig.skin_normal(rs.mesh_normals[i], rs.mesh_weights[i]);
            }
            world.update_vertices(rs.gpu_mesh, rs.gpu_verts);
            rs.gpu_mesh_posed = true;
        } else if (rs.gpu_mesh_posed) {
            for (usize i = 0; i < nv; ++i) {
                rs.gpu_verts[i].position = rs.mesh_verts[i];
                rs.gpu_verts[i].normal = rs.mesh_normals[i];
            }
            world.update_vertices(rs.gpu_mesh, rs.gpu_verts);
            rs.gpu_mesh_posed = false;
        }

        renderer::WorldRenderer::StudioPreviewDesc desc;
        desc.slot = 4;
        desc.width = static_cast<u32>(std::lround(vp_w));
        desc.height = static_cast<u32>(std::lround(vp_h));
        desc.camera_pos = eye;
        desc.camera_target = target;
        desc.fov_y = 2.0f * std::atan(0.5f * vp_h / std::max(focal, 1.0f)); // same pixel focal as proj3()
        desc.transparent_bg = true;   // grid / bones / pins are drawn by the UI around it
        renderer::WorldRenderer::StudioPreviewItem item;
        item.mesh = rs.gpu_mesh;
        item.two_sided = true;        // scanned / sculpted meshes are often open or have flipped shells
        desc.items.push_back(item);
        return world.queue_studio_preview(std::move(desc));
    }

    // Deferred Per-Pixel Z-Buffer HDR Studio Metallic + Cavity AO + Edge AA Rasterizer (4-Frame GPU Ring)!
    // Progressive Dual-Res: 500x580 interactive (~1ms) -> 800x940 crisp HD when stationary (0.00ms cached!).
    void rasterize_rig_preview_tex(rhi::Device& dev, const Vec3& eye, const Vec3& fwd,
                                   const Vec3& right, const Vec3& up, f32 vp_w, f32 vp_h,
                                   bool use_skinned, bool high_res) {
        auto& rs = rig_studio_;
        auto& rig = rs.rig;
        if (rs.mesh_verts.empty() || rs.mesh_tris.empty() || vp_w < 16.0f || vp_h < 16.0f) return;

        const u32 kW = high_res ? 800u : 500u;
        const u32 kH = high_res ? 940u : 580u;
        const usize npix = static_cast<usize>(kW) * kH;
        rs.preview_rgba.assign(npix * 4u, 0u);
        rs.preview_zbuf.assign(npix, 1e30f);
        rs.preview_nbuf.resize(npix);

        // Fast Matrix LBS Skinning using precomputed 4x4 skin_mat = world * inv_bind (full 3D twist + swing!)
        if (use_skinned) {
            const usize nv = rs.mesh_verts.size();
            rs.mesh_deformed.resize(nv);
            rs.mesh_deformed_nrm.resize(nv);
            for (usize i = 0; i < nv; ++i) {
                rs.mesh_deformed[i] = rig.skin_point(rs.mesh_verts[i], rs.mesh_weights[i]);
                rs.mesh_deformed_nrm[i] = rig.skin_normal(rs.mesh_normals[i], rs.mesh_weights[i]);
            }
        }

        const auto& src_v = use_skinned ? rs.mesh_deformed : rs.mesh_verts;
        const auto& src_n = use_skinned ? rs.mesh_deformed_nrm : rs.mesh_normals;
        const usize nv = src_v.size();

        // Sub-pixel exact projection constants matching draw_rig_studio_window's proj3()!
        const f32 focal = std::min(vp_w, vp_h) * 1.15f;
        const f32 fx = focal * (static_cast<f32>(kW) / vp_w);
        const f32 fy = focal * (static_cast<f32>(kH) / vp_h);
        const f32 cx = 0.50f * static_cast<f32>(kW);
        const f32 cy = 0.50f * static_cast<f32>(kH);

        // Pass 1: Project vertices (zero shading here — deferred to visible pixels only!)
        std::vector<Vec3> scr(nv);
        for (usize i = 0; i < nv; ++i) {
            const Vec3 d = src_v[i] - eye;
            const f32 z = math::dot(d, fwd);
            if (z <= 0.05f) {
                scr[i] = {0.0f, 0.0f, -1.0f};
            } else {
                const f32 inv_z = 1.0f / z;
                scr[i] = {cx + math::dot(d, right) * inv_z * fx,
                          cy - math::dot(d, up) * inv_z * fy,
                          z};
            }
        }

        // Pass 2: Rasterize Z-Buffer + Interpolated Smooth Normals (G-Buffer)
        f32* zbuf = rs.preview_zbuf.data();
        Vec3* nbuf = rs.preview_nbuf.data();
        const int iW = static_cast<int>(kW);
        const int iH = static_cast<int>(kH);

        for (const auto& t : rs.mesh_tris) {
            const Vec3& a = scr[t[0]];
            const Vec3& b = scr[t[1]];
            const Vec3& c = scr[t[2]];
            if (a.z <= 0.05f || b.z <= 0.05f || c.z <= 0.05f) continue;

            const f32 area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
            if (std::abs(area) < 1e-4f) continue;
            const f32 inv_area = 1.0f / area;

            const int x0 = std::max(0, static_cast<int>(std::floor(std::min({a.x, b.x, c.x}))));
            const int x1 = std::min(iW - 1, static_cast<int>(std::ceil(std::max({a.x, b.x, c.x}))));
            const int y0 = std::max(0, static_cast<int>(std::floor(std::min({a.y, b.y, c.y}))));
            const int y1 = std::min(iH - 1, static_cast<int>(std::ceil(std::max({a.y, b.y, c.y}))));
            if (x0 > x1 || y0 > y1) continue;

            const Vec3& na = src_n[t[0]];
            const Vec3& nb = src_n[t[1]];
            const Vec3& nc = src_n[t[2]];

            for (int py = y0; py <= y1; ++py) {
                const f32 fy_p = static_cast<f32>(py) + 0.5f;
                const usize row_off = static_cast<usize>(py) * kW;
                for (int px = x0; px <= x1; ++px) {
                    const f32 fx_p = static_cast<f32>(px) + 0.5f;
                    const f32 w0 = ((b.x - fx_p) * (c.y - fy_p) - (b.y - fy_p) * (c.x - fx_p)) * inv_area;
                    if (w0 < -1e-4f) continue;
                    const f32 w1 = ((c.x - fx_p) * (a.y - fy_p) - (c.y - fy_p) * (a.x - fx_p)) * inv_area;
                    if (w1 < -1e-4f) continue;
                    const f32 w2 = 1.0f - w0 - w1;
                    if (w2 < -1e-4f) continue;

                    const f32 z = w0 * a.z + w1 * b.z + w2 * c.z;
                    const usize pi = row_off + static_cast<usize>(px);
                    if (z < zbuf[pi]) {
                        zbuf[pi] = z;
                        nbuf[pi] = {w0 * na.x + w1 * nb.x + w2 * nc.x,
                                    w0 * na.y + w1 * nb.y + w2 * nc.y,
                                    w0 * na.z + w1 * nb.z + w2 * nc.z};
                    }
                }
            }
        }

        // Pass 3: Deferred Per-Pixel Studio Gunmetal/Clay PBR + Screen-Space Cavity AO + Silhouette Edge AA!
        u8* rgba = rs.preview_rgba.data();
        const Vec3 view_v = fwd * -1.0f; // Camera-space primary view direction
        const Vec3 key_l  = math::normalize(right * 0.48f + up * 0.64f + view_v * 0.60f);
        const Vec3 fill_l = math::normalize(right * -0.72f + up * 0.22f + view_v * 0.66f);
        const Vec3 rim_l  = math::normalize(right * -0.45f + up * 0.52f - view_v * 0.72f);
        const Vec3 half_k = math::normalize(key_l + view_v);
        const Vec3 base_c = (rs.wizard_step == 2) ? Vec3{0.34f, 0.42f, 0.54f} : Vec3{0.36f, 0.39f, 0.45f};

        for (u32 py = 0; py < kH; ++py) {
            const usize row = static_cast<usize>(py) * kW;
            const bool has_u = (py > 0u);
            const bool has_d = (py + 1u < kH);
            for (u32 px = 0; px < kW; ++px) {
                const usize pi = row + px;
                const f32 z = zbuf[pi];
                if (z >= 1e20f) continue;

                // 4-Neighbor Screen-Space Cavity AO & Silhouette Edge AA!
                f32 occ = 0.0f;
                int bg_neighbors = 0;
                auto tap_z = [&](usize ni) noexcept {
                    const f32 nz = zbuf[ni];
                    if (nz >= 1e20f) {
                        ++bg_neighbors;
                    } else {
                        const f32 dz = z - nz;
                        if (dz > 0.001f && dz < 0.14f) occ += dz;
                    }
                };
                if (px > 0u)      tap_z(pi - 1u);
                if (px + 1u < kW) tap_z(pi + 1u);
                if (has_u)        tap_z(pi - kW);
                if (has_d)        tap_z(pi + kW);

                const f32 ao = std::clamp(1.0f - occ * 22.0f, 0.38f, 1.0f);

                Vec3 N = nbuf[pi];
                const f32 nl = math::length(N);
                N = (nl > 1e-5f) ? (N * (1.0f / nl)) : view_v;
                if (math::dot(N, view_v) < 0.0f) N = N * -1.0f;

                const f32 ndv = std::max(math::dot(N, view_v), 0.001f);
                const f32 ndl = std::max(math::dot(N, key_l), 0.0f);
                const f32 ndf = std::max(math::dot(N, fill_l), 0.0f);
                const f32 ndh = std::max(math::dot(N, half_k), 0.0f);
                const f32 spec = std::pow(ndh, 36.0f) * 0.72f + std::pow(ndh, 8.0f) * 0.16f;
                const f32 fres = std::pow(1.0f - ndv, 3.0f);
                const f32 rim  = fres * (0.45f + 0.55f * std::max(math::dot(N, rim_l), 0.0f));
                const f32 hemi = 0.16f + 0.16f * (N.y * 0.5f + 0.5f);

                const Vec3 hdr = (base_c * (hemi + ndl * 1.15f)
                               + Vec3{0.18f, 0.28f, 0.44f} * (ndf * 0.38f)
                               + Vec3{1.00f, 0.97f, 0.93f} * spec
                               + Vec3{0.32f, 0.64f, 0.98f} * (rim * 0.62f)) * ao;

                auto to_srgb = [](f32 x) noexcept -> u8 {
                    const f32 tm = (x * (2.51f * x + 0.03f)) / (x * (2.43f * x + 0.59f) + 0.14f);
                    return static_cast<u8>(std::clamp(std::sqrt(std::clamp(tm, 0.0f, 1.0f)) * 255.0f + 0.5f, 0.0f, 255.0f));
                };
                const usize oi = pi * 4u;
                rgba[oi + 0u] = to_srgb(hdr.x);
                rgba[oi + 1u] = to_srgb(hdr.y);
                rgba[oi + 2u] = to_srgb(hdr.z);
                // Smooth outer silhouette alpha (eliminates blocky edges when zoomed in!)
                rgba[oi + 3u] = (bg_neighbors == 0) ? 250u : (bg_neighbors == 1 ? 205u : (bg_neighbors == 2 ? 150u : 100u));
            }
        }

        // Zero-stall 4-frame GPU ring texture upload!
        const u32 slot = rs.preview_ring_idx;
        rs.preview_ring_idx = (slot + 1u) % 4u;
        if (rs.preview_ring[slot].valid()) {
            dev.destroy(rs.preview_ring[slot]);
        }
        rs.preview_ring[slot] = dev.create_texture({kW, kH, rhi::Format::RGBA8_Unorm, false, true, rgba, false});
        rs.preview_tex = rs.preview_ring[slot];
        rs.preview_dirty = false;
        rs.preview_is_hd = high_res;
    }

    void open_rig_studio() {
        ensure_rig_studio_init();
        win_rig_studio_.open = true;
        win_rig_studio_.minimized = false;
        win_rig_studio_.z_order = ++floating_z_counter_;
        active_rail_tab = 7;
    }

    [[nodiscard]] bool is_rig_bone_entity_index(int idx) const noexcept {
        if (!rig_studio_.scene_spawned || idx < 0) return false;
        for (u32 i = 1u; i < nova::rig::human::kBoneCount; ++i) {
            if (rig_studio_.scene_bone_entities[i] == idx) return true;
        }
        return false;
    }

    // Resolves the bound character entity's live world bottom-center, rotation matrix, and scale so the 3D skeleton
    // always sits INSIDE the character (never offset behind it or rotated 90° off!).
    bool resolve_rig_target_transform(Vec3& out_origin, Mat4& out_rot, f32& out_scale) const noexcept {
        const auto& rs = rig_studio_;
        int tidx = (rs.target_entity_guid != 0u) ? find_entity_by_guid(rs.target_entity_guid) : -1;
        if (tidx < 0 || tidx >= static_cast<int>(entities.size()) || is_rig_bone_entity_index(tidx)) {
            return false;
        }
        const CraftEntity& tgt = entities[static_cast<usize>(tidx)];
        Vec3 bmin{1e9f, 1e9f, 1e9f}, bmax{-1e9f, -1e9f, -1e9f};
        const u32 gid = tgt.group_id;
        bool any = false;
        for (usize ei = 0; ei < entities.size(); ++ei) {
            const auto& e = entities[ei];
            if (!e.visible || is_rig_bone_entity_index(static_cast<int>(ei))) continue;
            if (gid != 0u ? (e.group_id != gid) : (static_cast<int>(ei) != tidx)) continue;
            // Compute tight world-space bounds across all 8 oriented corners of the entity's local box
            const Mat4 m = e.model_matrix();
            for (int sx = -1; sx <= 1; sx += 2) {
                for (int sy = -1; sy <= 1; sy += 2) {
                    for (int sz = -1; sz <= 1; sz += 2) {
                        const Vec3 lp{
                            e.local_center.x + static_cast<f32>(sx) * e.half_extents.x,
                            e.local_center.y + static_cast<f32>(sy) * e.half_extents.y,
                            e.local_center.z + static_cast<f32>(sz) * e.half_extents.z
                        };
                        const Vec3 wp = math::transform_point(m, lp);
                        bmin.x = std::min(bmin.x, wp.x); bmin.y = std::min(bmin.y, wp.y); bmin.z = std::min(bmin.z, wp.z);
                        bmax.x = std::max(bmax.x, wp.x); bmax.y = std::max(bmax.y, wp.y); bmax.z = std::max(bmax.z, wp.z);
                        any = true;
                    }
                }
            }
        }
        if (!any) return false;
        out_origin = {0.5f * (bmin.x + bmax.x), bmin.y, 0.5f * (bmin.z + bmax.z)};
        out_rot = tgt.rotation_matrix() * math::rotate({0.0f, 1.0f, 0.0f}, math::radians(rs.scene_yaw_offset_deg));
        const f32 world_h = std::max(bmax.y - bmin.y, 0.10f);
        const f32 rig_h = std::max(rs.rig.report.height_m, 0.10f);
        out_scale = std::clamp(world_h / rig_h, 0.05f, 20.0f);
        return true;
    }

    void auto_rig_selected_entity(renderer::WorldRenderer& world) {
        ensure_rig_studio_init();
        if (selected < 0 || selected >= static_cast<int>(entities.size()) || is_rig_bone_entity_index(selected)) {
            toast("Select a 3D character model first for NOVA RigForge!");
            return;
        }
        auto& sel_mut = entities[static_cast<usize>(selected)];
        rig_studio_.target_entity_guid = ensure_entity_guid(sel_mut);
        const auto& sel = entities[static_cast<usize>(selected)];
        std::string resolved_src = sel.source_path;
        if (resolved_src.empty() && sel.group_id != 0u) {
            for (const auto& e : entities) {
                if (e.group_id == sel.group_id && !e.source_path.empty()) {
                    resolved_src = e.source_path;
                    break;
                }
            }
        }
        if (!resolved_src.empty()) {
            std::error_code ec;
            if (std::filesystem::exists(resolved_src, ec)) {
                open_auto_rig_for_model(resolved_src, world);
                return;
            }
        }
        Vec3 bmin{1e9f, 1e9f, 1e9f}, bmax{-1e9f, -1e9f, -1e9f};
        const u32 gid = sel.group_id;
        for (const auto& e : entities) {
            if (!e.visible) continue;
            if (gid != 0u ? (e.group_id != gid) : (&e != &sel)) continue;
            const Vec3 c = e.world_center();
            const Vec3 hs = e.world_size() * 0.5f;
            bmin.x = std::min(bmin.x, c.x - hs.x); bmin.y = std::min(bmin.y, c.y - hs.y); bmin.z = std::min(bmin.z, c.z - hs.z);
            bmax.x = std::max(bmax.x, c.x + hs.x); bmax.y = std::max(bmax.y, c.y + hs.y); bmax.z = std::max(bmax.z, c.z + hs.z);
        }
        rig_studio_.rig.auto_fit_from_bounds(bmin, bmax);
        rig_studio_.scenario = nova::rig::human::TestScenario::BindPose;
        rig_studio_.rig.evaluate_pose();
        rig_studio_.scene_origin = {0.5f * (bmin.x + bmax.x), bmin.y, 0.5f * (bmin.z + bmax.z)};
        rig_studio_.scene_dirty = true;
        spawn_or_sync_3d_human_rig(world, rig_studio_.scene_origin, true);
        toast(std::format("RigForge Fitted '{}' ({:.2f}m, {}, 54 Joints!)",
                          sel.name, rig_studio_.rig.report.height_m,
                          nova::rig::human::AutoRigHuman::pose_name(rig_studio_.rig.report.detected_pose)));
    }

    void spawn_or_sync_3d_human_rig(renderer::WorldRenderer& world, const Vec3& origin_pos, bool force_spawn) {
        ensure_rig_studio_init();
        auto& rs = rig_studio_;
        auto valid_scene_rig = [&]() -> bool {
            if (!rs.scene_spawned) return false;
            for (u32 i = 1u; i < nova::rig::human::kBoneCount; ++i) {
                const int idx = rs.scene_bone_entities[i];
                if (idx < 0 || idx >= static_cast<int>(entities.size())) return false;
            }
            return true;
        };

        // Reuse existing 3D rig bones instead of spawning duplicate skeletons on repeated clicks!
        if (!valid_scene_rig()) {
            if (!force_spawn) return;
            if (rig_cube_mesh_.id == 0u) {
                rig_cube_mesh_ = world.upload(make_pbr_cube(1.0f, 1.0f, 1.0f));
                rig_cyl_mesh_  = world.upload(make_pbr_cylinder(0.5f, 1.0f, 14));
                renderer::PbrMaterial ms;
                ms.base_color_factor = {0.78f, 0.84f, 0.92f, 1.0f}; ms.metallic = 0.72f; ms.roughness = 0.24f;
                rig_mat_spine_ = world.add_material(ms);
                renderer::PbrMaterial ml;
                ml.base_color_factor = {0.52f, 0.94f, 0.14f, 1.0f}; ml.metallic = 0.45f; ml.roughness = 0.26f;
                rig_mat_left_ = world.add_material(ml);
                renderer::PbrMaterial mr;
                mr.base_color_factor = {0.10f, 0.68f, 0.98f, 1.0f}; mr.metallic = 0.45f; mr.roughness = 0.26f;
                rig_mat_right_ = world.add_material(mr);
            }
            push_undo();
            rs.scene_origin = origin_pos;
            const u32 gid = next_group_id_++;
            for (u32 i = 1u; i < nova::rig::human::kBoneCount; ++i) {
                const auto& bd = nova::rig::human::kBones[i];
                CraftEntity bone;
                bone.name = std::string("Rig_") + bd.name;
                // Bone 1 (Hips) is a compact pelvis joint marker (NEVER a vertical flagpole to Root!)
                bone.mesh = (i == 1u) ? rig_cube_mesh_ : rig_cyl_mesh_;
                bone.material = (bd.region == nova::rig::human::BodyRegion::ArmL || bd.region == nova::rig::human::BodyRegion::LegL)
                                    ? rig_mat_left_
                              : (bd.region == nova::rig::human::BodyRegion::ArmR || bd.region == nova::rig::human::BodyRegion::LegR)
                                    ? rig_mat_right_ : rig_mat_spine_;
                bone.position = rs.scene_origin;
                bone.scale = {0.04f, 0.20f, 0.04f};
                bone.local_center = (i == 1u) ? Vec3{0.0f, 0.0f, 0.0f} : Vec3{0.0f, 0.5f, 0.0f};
                bone.half_extents = {0.5f, 0.5f, 0.5f};
                bone.has_collider = false;
                bone.casts_shadow = false;
                bone.group_id = gid;
                rs.scene_bone_entities[i] = static_cast<int>(entities.size());
                entities.push_back(std::move(bone));
            }
            rs.scene_spawned = true;
            scene_dirty = true;
        } else if (force_spawn) {
            rs.scene_origin = origin_pos;
        }

        if (!valid_scene_rig()) return;

        Vec3 base_p = rs.scene_origin;
        Mat4 rot_m = math::rotate({0.0f, 1.0f, 0.0f}, math::radians(rs.scene_yaw_offset_deg));
        f32 sc_f = 1.0f;
        if (resolve_rig_target_transform(base_p, rot_m, sc_f)) {
            rs.scene_origin = base_p;
        }

        // Bone 1 (Hips): compact pelvis anchor right at Hips joint (eliminates the vertical Root->Hips pole!)
        {
            const Vec3 hips_w = base_p + math::transform_point(rot_m, rs.rig.joints[1].pose_pos * sc_f);
            auto& hb = entities[static_cast<usize>(rs.scene_bone_entities[1])];
            hb.mesh = rig_cube_mesh_;
            hb.local_center = {0.0f, 0.0f, 0.0f};
            hb.position = hips_w;
            hb.rotation_deg = {0.0f, rs.scene_yaw_offset_deg, 0.0f};
            const f32 hr = std::clamp(0.055f * sc_f, 0.02f, 0.14f);
            hb.scale = {hr, hr, hr};
        }

        for (u32 i = 2u; i < nova::rig::human::kBoneCount; ++i) {
            const i32 par = nova::rig::human::kBones[i].parent;
            if (par < 1) continue;
            const Vec3 p0_w = base_p + math::transform_point(rot_m, rs.rig.joints[static_cast<usize>(par)].pose_pos * sc_f);
            const Vec3 p1_w = base_p + math::transform_point(rot_m, rs.rig.joints[i].pose_pos * sc_f);
            const Vec3 d = p1_w - p0_w;
            const f32 len = std::max(math::length(d), 0.005f);
            const Vec3 dir = d * (1.0f / len);
            const f32 pitch_x = math::degrees(std::acos(std::clamp(dir.y, -1.0f, 1.0f)));
            const f32 yaw_y = (std::hypot(dir.x, dir.z) > 1e-5f) ? math::degrees(std::atan2(dir.x, dir.z)) : 0.0f;
            const bool is_head_top = (i == static_cast<u32>(nova::rig::human::BoneId::HeadTop));
            const f32 rad = is_head_top
                                ? std::clamp(0.044f * sc_f, 0.016f, 0.070f)
                                : std::clamp(rs.rig.joints[i].radius_m * 0.44f * sc_f, 0.014f * sc_f, 0.052f * sc_f);

            auto& be = entities[static_cast<usize>(rs.scene_bone_entities[i])];
            be.position = p0_w;
            be.rotation_deg = {pitch_x, yaw_y, 0.0f};
            be.scale = {rad, len, rad};
        }
    }

    void export_rig_studio_json() {
        ensure_vfs_initialized();
        ensure_rig_studio_init();
        const std::filesystem::path rigs_dir = asset_vfs_.root() / "Rigs";
        std::error_code ec;
        std::filesystem::create_directories(rigs_dir, ec);
        const std::string stem = rig_studio_.model_name.empty()
                                     ? std::string("human_rig_pro")
                                     : std::filesystem::path(rig_studio_.model_name).stem().string();
        const std::filesystem::path dest = rigs_dir / (stem + ".nova.rig.json");
        std::ofstream out(dest, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) { toast("Failed to export rig JSON!"); return; }
        const auto& r = rig_studio_.rig;
        const u32 total_joints = nova::rig::human::kBoneCount + r.finger_count * 6u;
        out << "{\n";
        out << "  \"type\": \"nova_rigforge_v2\",\n";
        out << "  \"model\": \"" << rig_studio_.model_name << "\",\n";
        out << "  \"detected_pose\": \"" << nova::rig::human::AutoRigHuman::pose_name(r.report.detected_pose) << "\",\n";
        out << "  \"height_m\": " << r.report.height_m << ",\n";
        out << "  \"finger_count_per_hand\": " << r.finger_count << ",\n";
        out << "  \"total_joints\": " << total_joints << ",\n";
        out << "  \"body_bones\": [\n";
        for (u32 i = 0; i < nova::rig::human::kBoneCount; ++i) {
            const auto& bd = nova::rig::human::kBones[i];
            const auto& j = r.joints[i];
            out << "    {\"id\":" << i << ",\"name\":\"" << bd.name << "\",\"parent\":" << bd.parent
                << ",\"rest\":[" << j.rest_pos.x << "," << j.rest_pos.y << "," << j.rest_pos.z << "]}"
                << (i + 1u < nova::rig::human::kBoneCount ? "," : "") << "\n";
        }
        out << "  ],\n  \"finger_joints\": " << (r.finger_count * 6u) << "\n}\n";
        out.flush();
        asset_vfs_.request_rescan();
        toast(std::format("Exported {}-Joint Rig -> Assets/Rigs/{}.nova.rig.json", total_joints, stem));
    }

    void draw_rig_studio_window(renderer::UiCtx& uictx, renderer::UiOverlay& ui, renderer::WorldRenderer& world,
                                const platform::Input& input, f32 sc, bool focused, bool lmb_dbl) {
        ensure_rig_studio_init();
        ensure_rig_ref_texture(ui.device());
        const renderer::UiTheme& theme = renderer::kNovaStudioTheme;
        const Vec4 col_orange{1.00f, 0.58f, 0.08f, 1.0f}; // AccuRIG Orange Center Pin
        const Vec4 col_blue{0.08f, 0.68f, 0.98f, 1.0f};   // AccuRIG Blue Right Pin
        const Vec4 col_lime{0.62f, 0.94f, 0.14f, 1.0f};   // AccuRIG Lime-Green Left Pin & Lines
        const Vec4 col_cyan{0.13f, 0.83f, 0.93f, 1.0f};

        const std::string title = rig_studio_.model_name.empty()
            ? "NOVA RigForge  —  Guided Character Rigging (24 Body + 30 Finger Joints)"
            : std::format("NOVA RigForge  —  {}  ({} Joints)",
                          rig_studio_.model_name, nova::rig::human::kBoneCount + rig_studio_.rig.finger_count * 6u);

        if (!uictx.begin_floating_window(win_rig_studio_, title, renderer::UiIcon::Build, col_lime,
                                         floating_z_counter_, focused, lmb_dbl, 0.0f)) {
            return;
        }

        auto& rs = rig_studio_;
        auto& rig = rs.rig;
#ifdef NOVA_WITH_SKINTOKENS
        finish_learned_rig_skin_if_ready();
#endif
        const f32 cx = uictx.x;
        const f32 cy = uictx.y;
        const f32 cw = uictx.w;
        const f32 ch = std::max(300.0f * sc, (win_rig_studio_.y + win_rig_studio_.h * sc - 10.0f * sc) - cy); // h is unscaled
        const f32 mx = uictx.mx;
        const f32 my = uictx.my;
        const bool lmb_p = uictx.lmb_press;
        const bool lmb_d = uictx.lmb_down;

        auto rbtn = [&](f32 x, f32 y, f32 w, f32 h, std::string_view lbl, bool on, const Vec4& acc, f32 fs = 10.6f) -> bool {
            const bool hov = !uictx.blocked && (mx >= x && mx <= x + w && my >= y && my <= y + h);
            const Vec4 bg = on ? renderer::ui_tint(theme.well, acc, 0.30f) : (hov ? theme.card_hover : theme.card);
            const Vec4 bd = on ? acc : (hov ? theme.border_strong : theme.border);
            ui.rect_rounded(x, y, w, h, 5.5f * sc, bg, bd, 1.0f * sc);
            const f32 tw = ui.measure_text(lbl, fs * sc);
            ui.text(x + (w - tw) * 0.5f, uictx.text_y(y, h, fs * sc), lbl, fs * sc,
                    on ? theme.text : (hov ? theme.text : Vec4{0.82f, 0.86f, 0.93f, 1.0f}));
            return hov && lmb_p;
        };

        auto rslider = [&](u32 sid, f32 x, f32 y, f32 w, f32 h, std::string_view lbl, f32& val,
                           f32 lo, f32 hi, std::string_view suffix, const Vec4& acc) -> bool {
            const bool hov = !uictx.blocked && (mx >= x && mx <= x + w && my >= y && my <= y + h);
            if (hov && lmb_p) active_slider_id_ = sid;
            bool changed = false;
            if (active_slider_id_ == sid) {
                if (lmb_d) {
                    const f32 t = std::clamp((mx - x) / std::max(w, 1.0f), 0.0f, 1.0f);
                    const f32 nv = lo + (hi - lo) * t;
                    if (std::abs(nv - val) > 1e-5f) { val = nv; changed = true; }
                } else {
                    active_slider_id_ = 0u;
                }
            }
            const f32 frac = std::clamp((val - lo) / std::max(hi - lo, 1e-5f), 0.0f, 1.0f);
            ui.rect_rounded(x, y, w, h, 4.5f * sc, theme.well,
                            (active_slider_id_ == sid) ? acc : (hov ? theme.border_strong : theme.border), 1.0f * sc);
            if (frac > 0.005f) {
                ui.rect_rounded(x + 1.0f * sc, y + 1.0f * sc, std::max(4.0f * sc, (w - 2.0f * sc) * frac),
                                h - 2.0f * sc, 3.5f * sc, renderer::ui_alpha(acc, 0.42f));
            }
            ui.text(x + 6.0f * sc, uictx.text_y(y, h, 10.2f * sc), lbl, 10.2f * sc, theme.muted_text);
            const std::string vs = std::format("{:.2f}{}", val, suffix);
            const f32 vw = ui.measure_text(vs, 10.2f * sc);
            ui.text(x + w - vw - 6.0f * sc, uictx.text_y(y, h, 10.2f * sc), vs, 10.2f * sc, theme.text);
            return changed;
        };

        // ---- 1. TOP ACCU-RIG 3-STEP WIZARD BAR
        const f32 tb_h = 27.0f * sc;
        f32 tx = cx;
        if (rbtn(tx, cy, 126.0f * sc, tb_h, "1. Body Landmarks", rs.wizard_step == 0, col_lime, 10.6f)) {
            rs.wizard_step = 0; rs.edit_landmarks = true; rs.hand_zoom = 0;
            rs.scenario = nova::rig::human::TestScenario::BindPose;
            rig.reset_pose(); rs.scene_dirty = true;
        }
        tx += 130.0f * sc;
        if (rbtn(tx, cy, 118.0f * sc, tb_h, std::format("2. Fingers ({}/H)", rig.finger_count), rs.wizard_step == 1, col_cyan, 10.6f)) {
            rs.wizard_step = 1; rs.edit_landmarks = false;
            rs.scenario = nova::rig::human::TestScenario::BindPose;
            rig.reset_pose();
            refit_rig_fingers();
        }
        tx += 122.0f * sc;
        if (rbtn(tx, cy, 124.0f * sc, tb_h, "3. Bind & Test QA", rs.wizard_step == 2, col_orange, 10.6f)) {
            rs.wizard_step = 2; rs.edit_landmarks = false; rs.hand_zoom = 0;
            bind_rig_preview_mesh();
            toast(rs.mesh_bound ? "Skin Bound! Test Walk / Squat / 2-Bone IK live on your 3D Model!"
                                : "Rig Ready! Test Walk / Squat / 2-Bone IK live!");
        }
        tx += 130.0f * sc;

        if (rbtn(tx, cy, 80.0f * sc, tb_h, rig.symmetry_lock ? "Mirror: ON" : "Mirror: OFF", rig.symmetry_lock, col_blue, 10.4f)) {
            rig.symmetry_lock = !rig.symmetry_lock;
        }
        tx += 84.0f * sc;
        if (rbtn(tx, cy, 82.0f * sc, tb_h, "Auto-Align", false, theme.positive, 10.4f)) {
            if (!rs.mesh_verts.empty()) rig.auto_fit_from_vertices(rs.mesh_verts);
            else rig.build_archetype(rig.archetype, rig.report.detected_pose, rig.report.height_m);
            refit_rig_fingers();
            rig.evaluate_pose();
            bind_rig_preview_mesh();
            rs.scene_dirty = true;
            toast("Auto-Aligned 24 Body + 30 Finger Joints!");
        }
        tx += 86.0f * sc;
        if (rbtn(tx, cy, 94.0f * sc, tb_h, rs.scene_spawned ? "Sync 3D Rig" : "Spawn 3D Rig", rs.scene_spawned, theme.accent, 10.4f)) {
            Vec3 spawn_p{0.0f, 0.0f, 0.0f};
            if (selected >= 0 && selected < static_cast<int>(entities.size()) && !is_rig_bone_entity_index(selected)) {
                auto& sel_e = entities[static_cast<usize>(selected)];
                rs.target_entity_guid = ensure_entity_guid(sel_e);
                Mat4 tmp_r = Mat4::identity();
                f32 tmp_s = 1.0f;
                if (!resolve_rig_target_transform(spawn_p, tmp_r, tmp_s)) {
                    spawn_p = sel_e.position;
                }
                toast("3D Rig aligned & locked to '" + sel_e.name + "'!");
            } else {
                const Vec3 fwd = math::normalize(Vec3{last_cam_target_.x - last_cam_pos_.x, 0.0f, last_cam_target_.z - last_cam_pos_.z});
                const Vec3 sp = last_cam_pos_ + (math::length(fwd) > 0.1f ? fwd : Vec3{0.0f, 0.0f, -1.0f}) * 2.8f;
                spawn_p = {sp.x, ground_height_at(sp.x, sp.z), sp.z};
            }
            spawn_or_sync_3d_human_rig(world, spawn_p, true);
        }
        tx += 98.0f * sc;
        if (rbtn(tx, cy, 42.0f * sc, tb_h, "+90", std::abs(rs.scene_yaw_offset_deg) > 1.0f, col_blue, 10.2f)) {
            rs.scene_yaw_offset_deg = std::fmod(rs.scene_yaw_offset_deg + 90.0f, 360.0f);
            rs.scene_dirty = true;
            toast(std::format("3D Rig Facing Offset: {:.0f} deg", rs.scene_yaw_offset_deg));
        }
        tx += 46.0f * sc;
        if (rbtn(tx, cy, 78.0f * sc, tb_h, "Export JSON", false, col_cyan, 10.4f)) {
            export_rig_studio_json();
        }
        tx += 82.0f * sc;
        if (rbtn(tx, cy, 88.0f * sc, tb_h,
#ifdef NOVA_WITH_SKINTOKENS
                 rs.learned_skin_running ? "Learning..." : "Learn Skin",
#else
                 "Learn Skin",
#endif
                 false, col_cyan, 10.4f)) {
#ifdef NOVA_WITH_SKINTOKENS
            start_learned_rig_skin();
#else
            toast("Rebuild with NOVA_WITH_SKINTOKENS=ON to enable learned skin weights.");
#endif
        }

        // ---- 2. THREE-COLUMN ACCU-RIG LAYOUT
        const f32 body_y = cy + tb_h + 7.0f * sc;
        const f32 body_h = std::max(240.0f * sc, ch - tb_h - 9.0f * sc);
        const f32 col_gap = 7.0f * sc;
        const f32 left_col_w = std::clamp(cw * 0.25f, 200.0f * sc, 245.0f * sc);
        const f32 right_col_w = std::clamp(cw * 0.25f, 200.0f * sc, 245.0f * sc);
        const f32 mid_col_w = std::max(200.0f * sc, cw - left_col_w - right_col_w - col_gap * 2.0f);

        const f32 lx = cx;
        const f32 vx = lx + left_col_w + col_gap;
        const f32 rx = vx + mid_col_w + col_gap;

        // ==================== LEFT COLUMN: NOVA MANNEQUIN REFERENCE GUIDE + CONTEXTUAL INSTRUCTIONS ====================
        ui.rect_rounded(lx, body_y, left_col_w, body_h, 7.0f * sc, theme.well, theme.border, 1.0f * sc);
        ui.push_clip(lx + 2.0f * sc, body_y + 2.0f * sc, left_col_w - 4.0f * sc, body_h - 4.0f * sc);
        {
            f32 ly = body_y + 6.0f * sc;
            const f32 pad = 6.0f * sc;
            const f32 iw = left_col_w - pad * 2.0f;

            ui.text(lx + pad, ly, "NOVA REFERENCE GUIDE", 10.2f * sc, col_lime);
            ly += 15.0f * sc;

            // Render the NOVA Mannequin Reference Image with Live Pulsing Target Callout!
            const f32 ref_h = std::min(body_h * 0.56f, iw * 1.18f);
            ui.rect_rounded(lx + pad, ly, iw, ref_h, 6.0f * sc, renderer::kNovaStudioTheme.well, theme.border_strong, 1.0f * sc);
            if (rs.ref_tex.valid()) {
                ui.textured_rect(lx + pad + 2.0f * sc, ly + 2.0f * sc, iw - 4.0f * sc, ref_h - 4.0f * sc, rs.ref_tex);
            }
            // Draw pulsing ring on the currently active guide pin!
            const auto& gp = nova::rig::human::kAccuRigPins[std::clamp(rs.active_guide_pin, 0, 11)];
            const Vec4 pin_c = (gp.color_role == 0u) ? col_orange : (gp.color_role == 1u ? col_blue : col_lime);
            const f32 px_ref = lx + pad + gp.ref_u * iw;
            const f32 py_ref = ly + gp.ref_v * ref_h;
            const f32 pulse = 0.5f + 0.5f * std::sin(ui_time_sec_ * 6.0f);
            ui.circle_filled(px_ref, py_ref, (8.0f + pulse * 5.0f) * sc, renderer::ui_alpha(pin_c, 0.32f), 16);
            ui.circle_filled(px_ref, py_ref, 4.5f * sc, Vec4{1, 1, 1, 0.95f}, 12);
            ui.circle_filled(px_ref, py_ref, 3.2f * sc, pin_c, 12);
            ly += ref_h + 7.0f * sc;

            // Contextual Instruction Card (exact AccuRIG guided tips!)
            ui.rect_rounded(lx + pad, ly, iw, 54.0f * sc, 5.5f * sc, theme.card, pin_c, 1.0f * sc);
            ui.text(lx + pad + 7.0f * sc, ly + 5.0f * sc, std::format("Pin: {}", gp.title), 10.6f * sc, pin_c);
            ui.text(lx + pad + 7.0f * sc, ly + 21.0f * sc,
                    renderer::ui_fit_label(ui, gp.instruction, 9.6f * sc, iw - 14.0f * sc), 9.6f * sc, theme.text);
            ui.text(lx + pad + 7.0f * sc, ly + 36.0f * sc,
                    "Orange=Center | Blue=Right | Green=Left", 9.0f * sc, theme.muted_text);
            ly += 60.0f * sc;

            // Quick Actions: Load Selected Scene Model or Choose Pose Format
            if (rbtn(lx + pad, ly, iw, 22.0f * sc, "Load Selected 3D Model", false, theme.positive, 10.2f)) {
                auto_rig_selected_entity(world);
            }
            ly += 26.0f * sc;
            const f32 bw3 = (iw - 6.0f * sc) / 3.0f;
            for (u8 pi = 0; pi < 3u; ++pi) {
                const auto dp = static_cast<nova::rig::human::DetectedPose>(pi);
                if (rbtn(lx + pad + static_cast<f32>(pi) * (bw3 + 3.0f * sc), ly, bw3, 21.0f * sc,
                         nova::rig::human::AutoRigHuman::pose_name(dp),
                         rig.report.detected_pose == dp, theme.accent, 9.6f)) {
                    if (!rs.mesh_verts.empty()) {
                        rig.auto_fit_from_vertices(rs.mesh_verts, dp);
                    } else {
                        rig.build_archetype(rig.archetype, dp, rig.report.height_m);
                    }
                    refit_rig_fingers();
                    rig.evaluate_pose();
                    bind_rig_preview_mesh();
                    rs.scene_dirty = true;
                    rs.preview_dirty = true;
                }
            }
        }
        ui.pop_clip();

        // ==================== CENTER COLUMN: LIVE 3D USER MODEL + ACCU-RIG PINS + FINGERS + SKINNED QA ====================
        ui.rect_rounded(vx, body_y, mid_col_w, body_h, 7.0f * sc, renderer::kNovaStudioTheme.well, theme.border_strong, 1.0f * sc);
        ui.push_clip(vx + 2.0f * sc, body_y + 2.0f * sc, mid_col_w - 4.0f * sc, body_h - 4.0f * sc);
        {
            const f32 H = rig.report.height_m;
            if (!rs.cam_focus_init) {
                rs.cam_focus = rs.cam_target_focus = {0.0f, H * 0.50f, 0.0f};
                rs.cam_dist  = rs.cam_target_dist  = H * 1.48f;
                rs.cam_theta = rs.cam_target_theta = 0.0f;
                rs.cam_phi   = rs.cam_target_phi   = 1.54f;
                rs.cam_focus_init = true;
            }

            const bool over_vp = !uictx.blocked && (mx >= vx && mx <= vx + mid_col_w && my >= body_y && my <= body_y + body_h);
            const bool rmb_p = input.was_pressed(platform::MouseButton::Right);
            const bool rmb_d = input.is_down(platform::MouseButton::Right);
            const bool mmb_p = input.was_pressed(platform::MouseButton::Middle);
            const bool mmb_d = input.is_down(platform::MouseButton::Middle);
            const bool shift_d = input.is_down(platform::Key::LeftShift) || input.is_down(platform::Key::RightShift);
            const f32 wheel = over_vp ? input.wheel_delta() : 0.0f;

            // Smooth exponential macro zoom (down to 0.12m close-up on individual fingertips!)
            if (std::abs(wheel) > 0.01f) {
                rs.cam_target_dist = std::clamp(rs.cam_target_dist * std::exp(-wheel * 0.16f), 0.12f, 6.0f);
            }

            // Silky-smooth exponential camera damping (Orbit + Pan + Zoom + Focus glides!)
            constexpr f32 kCamSmooth = 0.24f;
            rs.cam_theta += (rs.cam_target_theta - rs.cam_theta) * kCamSmooth;
            rs.cam_phi   += (rs.cam_target_phi   - rs.cam_phi)   * kCamSmooth;
            rs.cam_dist  += (rs.cam_target_dist  - rs.cam_dist)  * kCamSmooth;
            rs.cam_focus  = rs.cam_focus + (rs.cam_target_focus - rs.cam_focus) * kCamSmooth;
            const bool cam_gliding =
                std::abs(rs.cam_target_theta - rs.cam_theta) > 1e-3f ||
                std::abs(rs.cam_target_phi   - rs.cam_phi)   > 1e-3f ||
                std::abs(rs.cam_target_dist  - rs.cam_dist)  > 1e-3f ||
                math::length(rs.cam_target_focus - rs.cam_focus) > 1e-3f;

            const Vec3 focus_pt = rs.cam_focus;
            const f32 eff_dist = rs.cam_dist;
            const Vec3 eye{
                focus_pt.x + eff_dist * std::sin(rs.cam_phi) * std::sin(rs.cam_theta),
                focus_pt.y + eff_dist * std::cos(rs.cam_phi),
                focus_pt.z + eff_dist * std::sin(rs.cam_phi) * std::cos(rs.cam_theta),
            };
            const Vec3 fwd = math::normalize(focus_pt - eye);
            const Vec3 right = math::normalize(math::cross(fwd, Vec3{0.0f, 1.0f, 0.0f}));
            const Vec3 up = math::normalize(math::cross(right, fwd));
            const f32 focal = std::min(mid_col_w, body_h) * 1.15f;
            const Vec2 vp_c{vx + mid_col_w * 0.5f, body_y + body_h * 0.50f};

            auto proj3 = [&](const Vec3& p, f32& out_z) -> Vec2 {
                const Vec3 d = p - eye;
                const f32 z = std::max(0.05f, math::dot(d, fwd));
                out_z = z;
                return {vp_c.x + (math::dot(d, right) / z) * focal,
                        vp_c.y - (math::dot(d, up) / z) * focal};
            };

            // 1. Floor Grid
            const Vec4 grid_c{0.18f, 0.24f, 0.33f, 0.32f};
            for (int gi = -4; gi <= 4; ++gi) {
                const f32 gv = static_cast<f32>(gi) * 0.30f;
                f32 z0 = 0.0f, z1 = 0.0f;
                const Vec2 a0 = proj3({gv, 0.0f, -1.2f}, z0), a1 = proj3({gv, 0.0f, 1.2f}, z1);
                ui.line(a0.x, a0.y, a1.x, a1.y, 1.0f * sc, grid_c);
                const Vec2 b0 = proj3({-1.2f, 0.0f, gv}, z0), b1 = proj3({1.2f, 0.0f, gv}, z1);
                ui.line(b0.x, b0.y, b1.x, b1.y, 1.0f * sc, grid_c);
            }

            // 2. Render THE USER'S ACTUAL 3D MODEL via Per-Pixel Z-Buffer HDR Studio Metallic Rasterizer!
            // 0.00ms CPU when static; ~0.6ms when orbiting/panning/zooming or running live 4-Bone Skinned QA in Step 3!
            if (!rs.mesh_verts.empty() && !rs.mesh_tris.empty()) {
                const bool use_skinned = (rs.wizard_step == 2 && rs.mesh_bound &&
                                          (rs.scenario != nova::rig::human::TestScenario::BindPose ||
                                           rig.ik_hand_l || rig.ik_hand_r || rig.ik_foot_l || rig.ik_foot_r ||
                                           std::abs(rig.pelvis_offset.y) > 1e-3f));
                const f32 cur_aspect = mid_col_w / std::max(body_h, 1.0f);
                const bool cam_changed = std::abs(rs.cam_theta - rs.last_cam_theta) > 1e-4f ||
                                         std::abs(rs.cam_phi - rs.last_cam_phi) > 1e-4f ||
                                         std::abs(rs.cam_dist - rs.last_cam_dist) > 1e-4f ||
                                         math::length(rs.cam_focus - rs.last_cam_focus) > 1e-4f ||
                                         std::abs(cur_aspect - rs.last_aspect) > 1e-3f ||
                                         rs.hand_zoom != rs.last_hand_zoom ||
                                         rs.wizard_step != rs.last_wizard_step;
                const bool want_hd = (!rs.orbit_dragging && !rs.pan_dragging && !cam_gliding && !use_skinned && std::abs(wheel) < 0.01f);
                const bool need_upgrade_hd = (want_hd && !rs.preview_is_hd);
                rhi::TextureHandle gpu_tex{};
                if (rs.gpu_view) {
                    gpu_tex = submit_rig_gpu_view(world, eye, focus_pt, focal, mid_col_w, body_h, use_skinned);
                    if (!gpu_tex.valid()) rs.gpu_view = false; // no look-dev pipeline: fall back to the CPU preview
                }
                if (gpu_tex.valid()) {
                    ui.textured_rect(vx, body_y, mid_col_w, body_h, gpu_tex);
                } else if (rs.preview_dirty || !rs.preview_tex.valid() || cam_changed || use_skinned || need_upgrade_hd) {
                    rasterize_rig_preview_tex(ui.device(), eye, fwd, right, up, mid_col_w, body_h, use_skinned, want_hd);
                    rs.last_cam_theta = rs.cam_theta;
                    rs.last_cam_phi = rs.cam_phi;
                    rs.last_cam_dist = rs.cam_dist;
                    rs.last_cam_focus = rs.cam_focus;
                    rs.last_aspect = cur_aspect;
                    rs.last_hand_zoom = rs.hand_zoom;
                    rs.last_wizard_step = rs.wizard_step;
                }
                if (!gpu_tex.valid() && rs.preview_tex.valid()) {
                    ui.textured_rect(vx, body_y, mid_col_w, body_h, rs.preview_tex);
                }
            }

            // Quick Camera View Pills (top-left) + Orientation Buttons (top-right) inside 3D viewport!
            bool over_vp_btn = false;
            {
                const f32 vbw = 44.0f * sc, vbh = 20.0f * sc, vgap = 4.0f * sc;
                const f32 vbx0 = vx + 8.0f * sc, vby = body_y + 8.0f * sc;
                if (mx >= vbx0 && mx <= vbx0 + (vbw + vgap) * 4.0f && my >= vby && my <= vby + vbh) over_vp_btn = true;
                if (rbtn(vbx0, vby, vbw, vbh, "Front", false, col_cyan, 9.2f)) {
                    rs.cam_target_theta = 0.0f; rs.cam_target_phi = 1.54f;
                }
                if (rbtn(vbx0 + (vbw + vgap), vby, vbw, vbh, "Side", false, col_cyan, 9.2f)) {
                    rs.cam_target_theta = 1.5708f; rs.cam_target_phi = 1.54f;
                }
                if (rbtn(vbx0 + (vbw + vgap) * 2.0f, vby, vbw, vbh, "Back", false, col_cyan, 9.2f)) {
                    rs.cam_target_theta = 3.1416f; rs.cam_target_phi = 1.54f;
                }
                if (rbtn(vbx0 + (vbw + vgap) * 3.0f, vby, vbw + 4.0f * sc, vbh, "Reset", false, theme.positive, 9.2f)) {
                    rs.hand_zoom = 0;
                    rs.cam_target_theta = 0.0f; rs.cam_target_phi = 1.54f;
                    rs.cam_target_dist = H * 1.48f;
                    rs.cam_target_focus = {0.0f, H * 0.50f, 0.0f};
                }
            }
            if (!rs.mesh_verts.empty()) {
                const f32 obw = 66.0f * sc, obh = 20.0f * sc;
                const f32 obx2 = vx + mid_col_w - obw - 8.0f * sc;
                const f32 obx1 = obx2 - obw - 5.0f * sc;
                const f32 oby = body_y + 8.0f * sc;
                if (mx >= obx1 && mx <= obx2 + obw && my >= oby && my <= oby + obh) over_vp_btn = true;
                if (rbtn(obx1, oby, obw, obh, "Flip 180", false, col_cyan, 9.4f)) {
                    for (auto& v : rs.mesh_verts) { v.x = -v.x; v.z = -v.z; }
                    for (auto& v : rs.hand_src_verts) { v.x = -v.x; v.z = -v.z; }
                    for (auto& n : rs.mesh_normals) { n.x = -n.x; n.z = -n.z; }
                    rig.auto_fit_from_vertices(rs.mesh_verts);
                    refit_rig_fingers();
                    rig.evaluate_pose();
                    bind_rig_preview_mesh();
                    rs.scene_dirty = true;
                    rs.preview_dirty = true;
                }
                if (rbtn(obx2, oby, obw, obh, "Rot +90X", false, col_orange, 9.4f)) {
                    Vec3 bmn{1e9f, 1e9f, 1e9f}, bmx{-1e9f, -1e9f, -1e9f};
                    for (auto& v : rs.mesh_verts) {
                        v = {v.x, v.z, -v.y};
                        bmn.x = std::min(bmn.x, v.x); bmn.y = std::min(bmn.y, v.y); bmn.z = std::min(bmn.z, v.z);
                        bmx.x = std::max(bmx.x, v.x); bmx.y = std::max(bmx.y, v.y); bmx.z = std::max(bmx.z, v.z);
                    }
                    for (auto& n : rs.mesh_normals) n = {n.x, n.z, -n.y};
                    const f32 cxn = 0.5f * (bmn.x + bmx.x), czn = 0.5f * (bmn.z + bmx.z);
                    for (auto& v : rs.mesh_verts) v = {v.x - cxn, v.y - bmn.y, v.z - czn};
                    for (auto& v : rs.hand_src_verts) {
                        v = {v.x - cxn, v.z - bmn.y, -v.y - czn};
                    }
                    rig.auto_fit_from_vertices(rs.mesh_verts);
                    refit_rig_fingers();
                    rig.evaluate_pose();
                    bind_rig_preview_mesh();
                    rs.scene_dirty = true;
                    rs.preview_dirty = true;
                }
            }

            // 3. Project all 24 body joints & all 40 finger points (Base, J1, J2, Tip x 5 x 2)
            std::array<Vec2, nova::rig::human::kBoneCount> j2d{};
            std::array<f32, nova::rig::human::kBoneCount> jz{};
            for (u32 i = 0; i < nova::rig::human::kBoneCount; ++i) {
                const Vec3 p = (rs.wizard_step <= 1) ? rig.joints[i].rest_pos : rig.joints[i].pose_pos;
                j2d[i] = proj3(p, jz[i]);
            }
            // Finger 2D projections: [side][finger][pt 0..3]
            Vec2 f2d[2][5][4]{};
            f32  fz3[2][5][4]{};
            Vec3 f3d[2][5][4]{};
            for (u8 side = 0; side < 2u; ++side) {
                for (u32 f = 0; f < rig.finger_count && f < 5u; ++f) {
                    const u32 idx0 = static_cast<u32>(side) * 15u + f * 3u;
                    f3d[side][f][0] = (rs.wizard_step <= 1) ? rig.fingers[idx0 + 0u].rest_pos : rig.fingers[idx0 + 0u].pose_pos;
                    f3d[side][f][1] = (rs.wizard_step <= 1) ? rig.fingers[idx0 + 1u].rest_pos : rig.fingers[idx0 + 1u].pose_pos;
                    f3d[side][f][2] = (rs.wizard_step <= 1) ? rig.fingers[idx0 + 2u].rest_pos : rig.fingers[idx0 + 2u].pose_pos;
                    f3d[side][f][3] = rig.fingers[idx0 + 2u].tip_pos;
                    for (u32 pt = 0; pt < 4u; ++pt) {
                        f2d[side][f][pt] = proj3(f3d[side][f][pt], fz3[side][f][pt]);
                    }
                }
            }

            // Hover hit-testing for crisp visual feedback before clicking!
            rs.hover_joint = -1;
            rs.hover_finger_side = rs.hover_finger_idx = rs.hover_finger_pt = -1;
            if (over_vp && !over_vp_btn && !rs.orbit_dragging && !rs.pan_dragging &&
                rs.drag_joint < 0 && rs.drag_ik < 0 && rs.drag_finger_side < 0) {
                if (rs.wizard_step == 1 && rig.finger_count > 0u) {
                    f32 best_fd = 12.0f * sc;
                    for (u8 side = 0; side < 2u; ++side) {
                        for (u32 f = 0; f < rig.finger_count && f < 5u; ++f) {
                            for (u32 pt = 0; pt < 4u; ++pt) {
                                const f32 dd = std::hypot(mx - f2d[side][f][pt].x, my - f2d[side][f][pt].y);
                                if (dd < best_fd) {
                                    best_fd = dd;
                                    rs.hover_finger_side = static_cast<int>(side);
                                    rs.hover_finger_idx  = static_cast<int>(f);
                                    rs.hover_finger_pt   = static_cast<int>(pt);
                                }
                            }
                        }
                    }
                    // Also allow hovering Wrist / Elbow in Step 2!
                    if (rs.hover_finger_side < 0) {
                        f32 best_jd = 14.0f * sc;
                        for (auto b : {nova::rig::human::BoneId::HandL, nova::rig::human::BoneId::HandR,
                                       nova::rig::human::BoneId::ForearmL, nova::rig::human::BoneId::ForearmR}) {
                            const u32 bi = static_cast<u32>(b);
                            const f32 dd = std::hypot(mx - j2d[bi].x, my - j2d[bi].y);
                            if (dd < best_jd) { best_jd = dd; rs.hover_joint = static_cast<int>(bi); }
                        }
                    }
                } else if (rs.wizard_step == 0) {
                    f32 best_d = 15.0f * sc;
                    for (int k = 0; k < 12; ++k) {
                        const u32 bi = static_cast<u32>(nova::rig::human::kAccuRigPins[k].bone);
                        const f32 dd = std::hypot(mx - j2d[bi].x, my - j2d[bi].y);
                        if (dd < best_d) { best_d = dd; rs.hover_joint = static_cast<int>(bi); }
                    }
                    if (rs.hover_joint < 0) {
                        best_d = 11.0f * sc;
                        for (u32 bi = 1u; bi < nova::rig::human::kBoneCount; ++bi) {
                            const f32 dd = std::hypot(mx - j2d[bi].x, my - j2d[bi].y);
                            if (dd < best_d) { best_d = dd; rs.hover_joint = static_cast<int>(bi); }
                        }
                    }
                }
            }

            // 4. Interaction: Pan (RMB/MMB/Shift+LMB), Double-Click Focus, Drag ANY Body/Finger Joint OR 2-Bone IK, or Orbit!
            constexpr nova::rig::human::BoneId kIkBones[4] = {
                nova::rig::human::BoneId::HandL, nova::rig::human::BoneId::HandR,
                nova::rig::human::BoneId::FootL, nova::rig::human::BoneId::FootR
            };
            if (over_vp && !over_vp_btn && (rmb_p || mmb_p) && active_slider_id_ == 0u) {
                rs.pan_dragging = true;
                rs.last_mx = mx; rs.last_my = my;
            }
            if (!rmb_d && !mmb_d && !(shift_d && lmb_d)) {
                rs.pan_dragging = false;
            }
            if (over_vp && !over_vp_btn && lmb_dbl && active_slider_id_ == 0u) {
                // Double-click any finger joint or body joint -> smoothly glide camera focus right onto it!
                if (rs.hover_finger_side >= 0) {
                    rs.cam_target_focus = f3d[rs.hover_finger_side][rs.hover_finger_idx][rs.hover_finger_pt];
                    rs.cam_target_dist = std::min(rs.cam_target_dist, H * 0.16f);
                } else if (rs.hover_joint >= 0) {
                    rs.cam_target_focus = rig.joints[static_cast<u32>(rs.hover_joint)].rest_pos;
                    rs.cam_target_dist = std::min(rs.cam_target_dist, H * 0.36f);
                }
            }
            if (over_vp && !over_vp_btn && lmb_p && active_slider_id_ == 0u) {
                rs.last_mx = mx; rs.last_my = my;
                if (shift_d) {
                    rs.pan_dragging = true;
                } else if (rs.wizard_step == 0) {
                    int hit_p = -1;
                    f32 best_d = 15.0f * sc;
                    for (int k = 0; k < 12; ++k) {
                        const u32 bi = static_cast<u32>(nova::rig::human::kAccuRigPins[k].bone);
                        const f32 dd = std::hypot(mx - j2d[bi].x, my - j2d[bi].y);
                        if (dd < best_d) { best_d = dd; hit_p = k; }
                    }
                    if (hit_p >= 0) {
                        rs.active_guide_pin = hit_p;
                        const u32 bi = static_cast<u32>(nova::rig::human::kAccuRigPins[hit_p].bone);
                        rs.selected_bone = bi;
                        rs.drag_joint = static_cast<int>(bi);
                        rs.drag_depth = jz[bi];
                    } else if (rs.hover_joint >= 0) {
                        const u32 bi = static_cast<u32>(rs.hover_joint);
                        rs.selected_bone = bi;
                        rs.drag_joint = static_cast<int>(bi);
                        rs.drag_depth = jz[bi];
                    } else {
                        rs.orbit_dragging = true;
                    }
                } else if (rs.wizard_step == 1) {
                    if (rs.hover_finger_side >= 0) {
                        rs.drag_finger_side = rs.hover_finger_side;
                        rs.drag_finger_idx  = rs.hover_finger_idx;
                        rs.drag_finger_pt   = rs.hover_finger_pt;
                        rs.drag_depth = fz3[rs.drag_finger_side][rs.drag_finger_idx][rs.drag_finger_pt];
                    } else if (rs.hover_joint >= 0) {
                        const u32 bi = static_cast<u32>(rs.hover_joint);
                        rs.selected_bone = bi;
                        rs.drag_joint = static_cast<int>(bi);
                        rs.drag_depth = jz[bi];
                    } else {
                        rs.orbit_dragging = true;
                    }
                } else if (rs.wizard_step == 2) {
                    int hit_ik = -1;
                    f32 best_d = 16.0f * sc;
                    for (int k = 0; k < 4; ++k) {
                        const u32 bi = static_cast<u32>(kIkBones[k]);
                        const f32 dd = std::hypot(mx - j2d[bi].x, my - j2d[bi].y);
                        if (dd < best_d) { best_d = dd; hit_ik = k; }
                    }
                    if (hit_ik >= 0) {
                        rs.drag_ik = hit_ik;
                        const u32 bi = static_cast<u32>(kIkBones[hit_ik]);
                        rs.selected_bone = bi;
                        rs.drag_depth = jz[bi];
                        rs.scenario = nova::rig::human::TestScenario::BindPose;
                    } else {
                        rs.orbit_dragging = true;
                    }
                } else {
                    rs.orbit_dragging = true;
                }
            }
            if (!lmb_d) {
                rs.drag_joint = -1;
                rs.drag_ik = -1;
                rs.drag_finger_side = rs.drag_finger_idx = rs.drag_finger_pt = -1;
                rs.orbit_dragging = false;
            }
            if (rs.pan_dragging && (rmb_d || mmb_d || (shift_d && lmb_d))) {
                const f32 dx = mx - rs.last_mx;
                const f32 dy = my - rs.last_my;
                const f32 pan_s = rs.cam_dist / std::max(focal, 1.0f);
                rs.cam_target_focus = rs.cam_target_focus - right * (dx * pan_s) + up * (dy * pan_s);
                rs.last_mx = mx; rs.last_my = my;
            } else if (rs.drag_finger_side >= 0 && lmb_d) {
                const f32 sx = (mx - vp_c.x) * rs.drag_depth / focal;
                const f32 sy = -(my - vp_c.y) * rs.drag_depth / focal;
                const Vec3 np = eye + fwd * rs.drag_depth + right * sx + up * sy;
                rig.move_finger_point(static_cast<u8>(rs.drag_finger_side),
                                      static_cast<u32>(rs.drag_finger_idx),
                                      static_cast<u32>(rs.drag_finger_pt), np);
                rs.scene_dirty = true;
            } else if (rs.drag_joint >= 0 && lmb_d) {
                const f32 sx = (mx - vp_c.x) * rs.drag_depth / focal;
                const f32 sy = -(my - vp_c.y) * rs.drag_depth / focal;
                const Vec3 np = eye + fwd * rs.drag_depth + right * sx + up * sy;
                rig.move_landmark(static_cast<u32>(rs.drag_joint), {np.x, std::max(0.0f, np.y), np.z});
                rs.scene_dirty = true;
            } else if (rs.drag_ik >= 0 && lmb_d) {
                const f32 sx = (mx - vp_c.x) * rs.drag_depth / focal;
                const f32 sy = -(my - vp_c.y) * rs.drag_depth / focal;
                const Vec3 np = eye + fwd * rs.drag_depth + right * sx + up * sy;
                if (rs.drag_ik == 0) { rig.ik_hand_l = true; rig.target_hand_l = np; }
                if (rs.drag_ik == 1) { rig.ik_hand_r = true; rig.target_hand_r = np; }
                if (rs.drag_ik == 2) { rig.ik_foot_l = true; rig.target_foot_l = np; }
                if (rs.drag_ik == 3) { rig.ik_foot_r = true; rig.target_foot_r = np; }
                rig.evaluate_pose();
                rs.scene_dirty = true;
            } else if (rs.orbit_dragging && lmb_d) {
                rs.cam_target_theta -= (mx - rs.last_mx) * 0.010f;
                rs.cam_target_phi = std::clamp(rs.cam_target_phi - (my - rs.last_my) * 0.010f, 0.12f, 3.00f);
                rs.last_mx = mx; rs.last_my = my;
            }

            // 5. Draw AccuRIG Lime-Green Guide Skeleton Lines (EXACT match to reference photo!)
            for (u32 i = 1u; i < nova::rig::human::kBoneCount; ++i) {
                const i32 par = nova::rig::human::kBones[i].parent;
                if (par < 0) continue;
                const Vec4 lc = (rs.wizard_step == 0) ? col_lime : Vec4{0.62f, 0.94f, 0.14f, 0.85f};
                ui.line(j2d[static_cast<usize>(par)].x, j2d[static_cast<usize>(par)].y, j2d[i].x, j2d[i].y, 3.2f * sc, Vec4{0.05f, 0.08f, 0.05f, 0.8f});
                ui.line(j2d[static_cast<usize>(par)].x, j2d[static_cast<usize>(par)].y, j2d[i].x, j2d[i].y, 2.2f * sc, lc);
            }
            // Draw secondary draggable body joints in Step 1 (and Wrist/Elbow handles in Step 2!)
            if (rs.wizard_step == 0) {
                for (u32 bi = 1u; bi < nova::rig::human::kBoneCount; ++bi) {
                    const bool hov = (rs.hover_joint == static_cast<int>(bi) || rs.drag_joint == static_cast<int>(bi));
                    if (hov) {
                        ui.circle_filled(j2d[bi].x, j2d[bi].y, 8.5f * sc, renderer::ui_alpha(col_cyan, 0.35f), 14);
                    }
                    ui.circle_filled(j2d[bi].x, j2d[bi].y, (hov ? 4.2f : 2.8f) * sc, hov ? col_cyan : Vec4{0.92f, 0.96f, 0.98f, 0.85f}, 10);
                }
            } else if (rs.wizard_step == 1) {
                for (auto b : {nova::rig::human::BoneId::HandL, nova::rig::human::BoneId::HandR,
                               nova::rig::human::BoneId::ForearmL, nova::rig::human::BoneId::ForearmR}) {
                    const u32 bi = static_cast<u32>(b);
                    const bool hov = (rs.hover_joint == static_cast<int>(bi) || rs.drag_joint == static_cast<int>(bi));
                    const Vec4 jc = (b == nova::rig::human::BoneId::HandL || b == nova::rig::human::BoneId::ForearmL) ? col_lime : col_blue;
                    if (hov) ui.circle_filled(j2d[bi].x, j2d[bi].y, 10.0f * sc, renderer::ui_alpha(jc, 0.38f), 14);
                    ui.circle_filled(j2d[bi].x, j2d[bi].y, (hov ? 6.2f : 4.8f) * sc, Vec4{1, 1, 1, 0.95f}, 12);
                    ui.circle_filled(j2d[bi].x, j2d[bi].y, (hov ? 4.8f : 3.6f) * sc, jc, 12);
                }
            }

            // 6. Draw 30 Articulated Finger Bones + Interactive Draggable Finger Nodes (Base, J1, J2 & Tip!)
            if (rig.finger_count > 0u) {
                for (u8 side = 0; side < 2u; ++side) {
                    const Vec4 fc = (side == 0u) ? col_lime : col_blue;
                    const u32 hbi = static_cast<u32>(side == 0u ? nova::rig::human::BoneId::HandL : nova::rig::human::BoneId::HandR);
                    for (u32 f = 0; f < rig.finger_count && f < 5u; ++f) {
                        ui.line(j2d[hbi].x, j2d[hbi].y, f2d[side][f][0].x, f2d[side][f][0].y, 1.4f * sc, renderer::ui_alpha(fc, 0.55f));
                        for (u32 s = 0; s < 3u; ++s) {
                            const Vec2& a = f2d[side][f][s];
                            const Vec2& b = f2d[side][f][s + 1u];
                            ui.line(a.x, a.y, b.x, b.y, (rs.wizard_step == 1 ? 2.6f : 1.7f) * sc, fc);
                        }
                        for (u32 pt = 0; pt < 4u; ++pt) {
                            const bool is_act = (rs.drag_finger_side == static_cast<int>(side) &&
                                                 rs.drag_finger_idx  == static_cast<int>(f) &&
                                                 rs.drag_finger_pt   == static_cast<int>(pt));
                            const bool is_hov = (rs.hover_finger_side == static_cast<int>(side) &&
                                                 rs.hover_finger_idx  == static_cast<int>(f) &&
                                                 rs.hover_finger_pt   == static_cast<int>(pt));
                            const Vec2& p = f2d[side][f][pt];
                            const f32 nr = (rs.wizard_step == 1 ? (is_act || is_hov ? 5.2f : (pt == 3u ? 3.5f : 3.2f)) : 2.0f) * sc;
                            if (rs.wizard_step == 1 && (is_act || is_hov)) {
                                ui.circle_filled(p.x, p.y, nr + 4.0f * sc, renderer::ui_alpha(is_act ? col_orange : col_cyan, 0.40f), 14);
                            }
                            ui.circle_filled(p.x, p.y, nr, (is_act ? col_orange : (is_hov ? col_cyan : Vec4{1, 1, 1, 0.96f})), 12);
                            if (rs.wizard_step == 1 && pt == 3u) {
                                ui.circle_filled(p.x, p.y, nr * 0.55f, fc, 10);
                            }
                        }
                    }
                }
            }

            // 7. Draw AccuRIG Color-Coded Pins (Step 1) or Cyan 2-Bone IK Handles (Step 3)
            if (rs.wizard_step == 0) {
                for (int k = 0; k < 12; ++k) {
                    const auto& pin = nova::rig::human::kAccuRigPins[k];
                    const u32 bi = static_cast<u32>(pin.bone);
                    const Vec4 pc = (pin.color_role == 0u) ? col_orange : (pin.color_role == 1u ? col_blue : col_lime);
                    const bool act = (rs.active_guide_pin == k || rs.hover_joint == static_cast<int>(bi));
                    const f32 pr = (act ? 8.0f : 6.2f) * sc;
                    if (act) ui.circle_filled(j2d[bi].x, j2d[bi].y, pr + 4.5f * sc, renderer::ui_alpha(pc, 0.35f), 16);
                    ui.circle_filled(j2d[bi].x, j2d[bi].y, pr + 1.6f * sc, Vec4{1.0f, 1.0f, 1.0f, 0.96f}, 14);
                    ui.circle_filled(j2d[bi].x, j2d[bi].y, pr, pc, 14);
                }
            } else if (rs.wizard_step == 2) {
                for (int k = 0; k < 4; ++k) {
                    const u32 bi = static_cast<u32>(kIkBones[k]);
                    const bool drg = (rs.drag_ik == k);
                    ui.circle_filled(j2d[bi].x, j2d[bi].y, (drg ? 11.0f : 8.5f) * sc, renderer::ui_alpha(col_cyan, 0.32f), 14);
                    ui.circle_filled(j2d[bi].x, j2d[bi].y, (drg ? 6.5f : 5.0f) * sc, drg ? theme.positive : col_cyan, 14);
                }
            }

            ui.text(vx + 10.0f * sc, body_y + body_h - 19.0f * sc,
                    rs.wizard_step == 0 ? "LMB Pin = Move Joint | LMB BG = Orbit | RMB/MMB = Pan | Wheel = Zoom | DblClick = Focus"
                  : (rs.wizard_step == 1 ? "LMB Any Finger/Tip/Wrist Dot = Move Joint (Mirror) | RMB = Pan | Wheel = Macro Zoom"
                                         : "Drag Cyan Hand/Foot = Live 2-Bone IK | LMB = Orbit | RMB = Pan | Wheel = Zoom"),
                    9.6f * sc, theme.muted_text);
        }
        ui.pop_clip();

        // ==================== RIGHT COLUMN: STEP-SPECIFIC CONTROLS (LANDMARKS / FINGERS / BIND & QA) ====================
        ui.rect_rounded(rx, body_y, right_col_w, body_h, 7.0f * sc, theme.well, theme.border, 1.0f * sc);
        ui.push_clip(rx + 2.0f * sc, body_y + 2.0f * sc, right_col_w - 4.0f * sc, body_h - 4.0f * sc);
        {
            f32 ry = body_y + 6.0f * sc;
            const f32 pad = 6.0f * sc;
            const f32 iw = right_col_w - pad * 2.0f;
            const f32 pw2 = (iw - 4.0f * sc) * 0.5f;

            if (rs.wizard_step == 0) {
                ui.text(rx + pad, ry, "STEP 1: LANDMARK PINS", 10.2f * sc, col_lime);
                ry += 16.0f * sc;
                for (int k = 0; k < 12; ++k) {
                    const auto& pin = nova::rig::human::kAccuRigPins[k];
                    const Vec4 pc = (pin.color_role == 0u) ? col_orange : (pin.color_role == 1u ? col_blue : col_lime);
                    const int col = k % 2;
                    const f32 px = rx + pad + static_cast<f32>(col) * (pw2 + 4.0f * sc);
                    if (rbtn(px, ry, pw2, 21.0f * sc, pin.title, rs.active_guide_pin == k, pc, 9.6f)) {
                        rs.active_guide_pin = k;
                        rs.selected_bone = static_cast<u32>(pin.bone);
                    }
                    if (col == 1) ry += 24.0f * sc;
                }
                ry += 6.0f * sc;
                f32 h_val = rig.report.height_m;
                if (rslider(88100u, rx + pad, ry, iw, 19.0f * sc, "Height", h_val, 0.90f, 2.50f, " m", theme.positive)) {
                    rig.build_archetype(rig.archetype, rig.report.detected_pose, h_val);
                    rig.evaluate_pose();
                    rs.scene_dirty = true;
                }
                ry += 26.0f * sc;
                if (rbtn(rx + pad, ry, iw, 26.0f * sc, "Next: Rig Fingers ->", true, col_cyan, 10.8f)) {
                    rs.wizard_step = 1; rs.edit_landmarks = false;
                    refit_rig_fingers();
                }
            } else if (rs.wizard_step == 1) {
                ui.text(rx + pad, ry, "STEP 2: FINGER RIGGING", 10.2f * sc, col_cyan);
                ry += 17.0f * sc;
                ui.text(rx + pad, ry, "Fingers per Hand:", 10.0f * sc, theme.muted_text);
                ry += 15.0f * sc;
                constexpr u32 kFC[5] = {0u, 2u, 3u, 4u, 5u};
                const f32 bw5 = (iw - 12.0f * sc) / 5.0f;
                for (int i = 0; i < 5; ++i) {
                    if (rbtn(rx + pad + static_cast<f32>(i) * (bw5 + 3.0f * sc), ry, bw5, 22.0f * sc,
                             std::to_string(kFC[i]), rig.finger_count == kFC[i], col_cyan, 10.5f)) {
                        rig.finger_count = kFC[i];
                        rig.rebuild_fingers();
                    }
                }
                ry += 28.0f * sc;
                ui.text(rx + pad, ry, "Camera Focus:", 10.0f * sc, theme.muted_text);
                ry += 15.0f * sc;
                const f32 bw3 = (iw - 6.0f * sc) / 3.0f;
                const f32 H_f = rig.report.height_m;
                if (rbtn(rx + pad, ry, bw3, 22.0f * sc, "Full", rs.hand_zoom == 0, theme.accent, 10.0f)) {
                    rs.hand_zoom = 0;
                    rs.cam_target_focus = {0.0f, H_f * 0.50f, 0.0f};
                    rs.cam_target_dist = H_f * 1.48f;
                }
                if (rbtn(rx + pad + bw3 + 3.0f * sc, ry, bw3, 22.0f * sc, "Hand L", rs.hand_zoom == 1, col_lime, 10.0f)) {
                    rs.hand_zoom = 1;
                    const Vec3 hl = rig.joints[static_cast<u32>(nova::rig::human::BoneId::HandL)].rest_pos;
                    rs.cam_target_focus = {hl.x, hl.y - 0.05f * H_f, hl.z};
                    rs.cam_target_dist = H_f * 0.22f;
                }
                if (rbtn(rx + pad + (bw3 + 3.0f * sc) * 2.0f, ry, bw3, 22.0f * sc, "Hand R", rs.hand_zoom == 2, col_blue, 10.0f)) {
                    rs.hand_zoom = 2;
                    const Vec3 hr = rig.joints[static_cast<u32>(nova::rig::human::BoneId::HandR)].rest_pos;
                    rs.cam_target_focus = {hr.x, hr.y - 0.05f * H_f, hr.z};
                    rs.cam_target_dist = H_f * 0.22f;
                }
                ry += 29.0f * sc;

                if (rslider(88600u, rx + pad, ry, iw, 19.0f * sc, "Finger Curl", rig.finger_curl, 0.0f, 1.0f, "", col_orange)) {
                    rig.rebuild_fingers();
                }
                ry += 23.0f * sc;
                if (rslider(88601u, rx + pad, ry, iw, 19.0f * sc, "Finger Spread", rig.finger_spread, -0.5f, 1.0f, "", col_cyan)) {
                    rig.rebuild_fingers();
                }
                ry += 28.0f * sc;
                if (rbtn(rx + pad, ry, iw, 26.0f * sc, "Bind Skin & Test QA ->", true, col_orange, 10.8f)) {
                    rs.wizard_step = 2; rs.hand_zoom = 0;
                    bind_rig_preview_mesh();
                    toast("Bound 4-Bone Masked Heat Skin Weights! Test Animations Now!");
                }
            } else {
                ui.text(rx + pad, ry, "STEP 3: LIVE SKINNED QA", 10.2f * sc, col_orange);
                ry += 16.0f * sc;
                for (u8 si = 0; si < static_cast<u8>(nova::rig::human::TestScenario::Count); ++si) {
                    const auto sc_id = static_cast<nova::rig::human::TestScenario>(si);
                    const int col = si % 2u;
                    const f32 px = rx + pad + static_cast<f32>(col) * (pw2 + 4.0f * sc);
                    if (rbtn(px, ry, pw2, 23.0f * sc, nova::rig::human::AutoRigHuman::scenario_name(sc_id),
                             rs.scenario == sc_id, col_orange, 10.0f)) {
                        rs.scenario = sc_id;
                        if (sc_id == nova::rig::human::TestScenario::BindPose) rig.reset_pose();
                        else rig.evaluate_scenario(sc_id, rs.anim_time);
                        rs.scene_dirty = true;
                    }
                    if (col == 1) ry += 26.0f * sc;
                }
                ry += 4.0f * sc;
                (void)rslider(88500u, rx + pad, ry, iw, 19.0f * sc, "Anim Speed", rs.anim_speed, 0.1f, 2.5f, "x", col_cyan);
                ry += 24.0f * sc;
                f32 p_drop = -rig.pelvis_offset.y;
                if (rslider(88501u, rx + pad, ry, iw, 19.0f * sc, "Pelvis Squat", p_drop, 0.0f, rig.report.height_m * 0.30f, " m", theme.positive)) {
                    rs.scenario = nova::rig::human::TestScenario::BindPose;
                    rig.pelvis_offset.y = -p_drop;
                    rig.ik_foot_l = rig.ik_foot_r = true;
                    rig.target_foot_l = rig.joints[static_cast<u32>(nova::rig::human::BoneId::FootL)].rest_pos;
                    rig.target_foot_r = rig.joints[static_cast<u32>(nova::rig::human::BoneId::FootR)].rest_pos;
                    rig.evaluate_pose();
                    rs.scene_dirty = true;
                }
                ry += 25.0f * sc;
                if (rbtn(rx + pad, ry, iw, 22.0f * sc, rig.floor_lock_ik ? "Floor Lock IK: ON" : "Floor Lock IK: OFF",
                         rig.floor_lock_ik, theme.positive, 10.2f)) {
                    rig.floor_lock_ik = !rig.floor_lock_ik;
                    rig.evaluate_pose();
                }
                ry += 28.0f * sc;
                ui.text(rx + pad, ry, std::format("Total Joints: {} (24 + {} Fingers)",
                                                  nova::rig::human::kBoneCount + rig.finger_count * 6u,
                                                  rig.finger_count * 6u), 9.8f * sc, col_lime);
                ry += 15.0f * sc;
                ui.text(rx + pad, ry, rs.mesh_bound ? std::format("Skinned Mesh: {} verts LIVE", rs.mesh_verts.size())
                                                    : "Right-click a 3D model to skin it!", 9.6f * sc, theme.muted_text);
            }
        }
        ui.pop_clip();

        uictx.end_floating_window(win_rig_studio_);
    }
