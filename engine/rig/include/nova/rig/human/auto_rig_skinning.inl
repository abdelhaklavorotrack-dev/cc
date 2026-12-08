    // ---- 9. Region-Masked Heat-Falloff 4-Bone Automatic Skin Weight Solver!
    // Uses smoothstep region attenuation, short Pelvis->Spine1 segment (zero groin-to-floor stretch!), and partial_sort(4).
    [[nodiscard]] SkinWeight4 compute_vertex_weights(const Vec3& p_raw) const noexcept {
        const Vec3 p = p_raw - fit_origin;
        const f32 H = std::max(report.height_m, 0.25f);
        const f32 pelvis_y = joints[static_cast<u32>(BoneId::Pelvis)].rest_pos.y;
        const f32 sh_x = std::abs(joints[static_cast<u32>(BoneId::UpperArmL)].rest_pos.x);
        const f32 thigh_x = std::abs(joints[static_cast<u32>(BoneId::ThighL)].rest_pos.x);
        const f32 hand_x = std::abs(joints[static_cast<u32>(BoneId::HandL)].rest_pos.x);
        const f32 arm_sep_x = std::max(sh_x * 0.86f, 0.5f * (thigh_x + hand_x) + 0.015f * H);
        const f32 ax = std::abs(p.x);

        auto smooth01 = [](f32 e0, f32 e1, f32 x) noexcept -> f32 {
            const f32 t = clampf((x - e0) / std::max(e1 - e0, 1e-5f), 0.0f, 1.0f);
            return t * t * (3.0f - 2.0f * t);
        };

        struct Cand { u8 id; f32 w; };
        std::array<Cand, kBoneCount> cands{};
        u32 n = 0;

        for (u32 i = 1; i < kBoneCount; ++i) { // Skip Root (0) for skinning
            if (i == static_cast<u32>(BoneId::HeadTop)) continue;
            const BodyRegion reg = kBones[i].region;
            f32 mask = 1.0f;

            // 1. Smooth Left/Right leg separation (height-scaled) & Torso falloff below Pelvis (zero cross-bleeding!)
            if (p.y < pelvis_y) {
                if (reg == BodyRegion::LegR)  mask *= 1.0f - smooth01(0.001f * H, 0.010f * H, p.x);
                if (reg == BodyRegion::LegL)  mask *= 1.0f - smooth01(0.001f * H, 0.010f * H, -p.x);
                if (reg == BodyRegion::Torso) mask *= smooth01(pelvis_y - 0.18f * H, pelvis_y - 0.04f * H, p.y);
            }
            // 2. Smooth Outer Arm/Hand corridor (prevents hanging wrists/fingers from binding to Thighs or Ribs)
            if (p.y > 0.34f * H) {
                const f32 arm_outer = smooth01(arm_sep_x - 0.012f * H, arm_sep_x + 0.006f * H, ax);
                if (p.x > 0.0f && reg != BodyRegion::ArmL) mask *= (1.0f - arm_outer);
                if (p.x < 0.0f && reg != BodyRegion::ArmR) mask *= (1.0f - arm_outer);
            }
            // 3. Smooth Central Trunk/Thigh guard (prevents hanging elbows/wrists from pulling Waist/Thighs)
            if (i != static_cast<u32>(BoneId::ClavicleL) && i != static_cast<u32>(BoneId::ClavicleR)) {
                if (reg == BodyRegion::ArmL || reg == BodyRegion::ArmR) {
                    // Under the armpit (rib side) the arm must not pull the torso: tight cut.
                    // At / above the shoulder line (deltoid, trapezius edge) a wide soft blend, so the shoulder cap
                    // rotates partly with the arm and partly with the girdle instead of folding along a seam.
                    const f32 sh_y = joints[static_cast<u32>(BoneId::UpperArmL)].rest_pos.y;
                    const f32 below = 1.0f - smooth01(sh_y - 0.09f * H, sh_y - 0.025f * H, p.y);
                    const f32 tight = smooth01(sh_x * 0.72f, sh_x * 0.84f, ax);
                    const f32 wide  = smooth01(sh_x * 0.42f, sh_x * 0.86f, ax);
                    mask *= wide + (tight - wide) * below;
                }
            }
            if (mask <= 1e-5f) continue;

            // Weight the segment represented by this joint (joint -> same-region child),
            // not the incoming parent -> joint segment. The old direction shifted arm and
            // leg influences distally: UpperArm weighted the clavicle, Thigh weighted a
            // tiny pelvis offset, and Toe weighted the foot shaft.
            Vec3 a = joints[i].rest_pos;
            Vec3 b = a;
            bool has_region_child = false;
            for (u32 c = 0u; c < kBoneCount; ++c) {
                if (kBones[c].parent == static_cast<i32>(i) && kBones[c].region == reg) {
                    b = joints[c].rest_pos;
                    has_region_child = true;
                    break;
                }
            }

            if (!has_region_child) {
                const i32 parent = kBones[i].parent;
                if (parent >= 0) {
                    const Vec3 parent_pos = joints[static_cast<u32>(parent)].rest_pos;
                    if (i == static_cast<u32>(BoneId::HandL) || i == static_cast<u32>(BoneId::HandR)) {
                        // The hand is terminal in this 24-joint skeleton. Extend a short
                        // virtual palm segment beyond the wrist so palm vertices are covered.
                        const Vec3 forearm_to_wrist = joints[i].rest_pos - parent_pos;
                        const f32 len = nova::math::length(forearm_to_wrist);
                        const Vec3 dir = (len > 1e-5f) ? forearm_to_wrist * (1.0f / len) : Vec3{0.0f, -1.0f, 0.0f};
                        b = joints[i].rest_pos + dir * (0.085f * H);
                    } else if (i == static_cast<u32>(BoneId::ToeL) || i == static_cast<u32>(BoneId::ToeR)) {
                        // Toe joints use a localized influence around the toe pivot.
                        b = joints[i].rest_pos;
                    } else {
                        // Preserve the incoming segment for terminal torso/head joints.
                        a = parent_pos;
                        b = joints[i].rest_pos;
                    }
                }
            }
            const f32 d = point_seg_dist(p, a, b);
            const f32 r = std::max(joints[i].radius_m, 0.02f);
            const f32 w = std::exp(-(d * d) / (2.0f * r * r * 1.85f)) * mask;
            if (w > 1e-7f) {
                cands[n++] = {static_cast<u8>(i), w};
            }
        }

        const u32 k = std::min<u32>(n, 4u);
        if (k > 0u) {
            std::partial_sort(cands.begin(), cands.begin() + k, cands.begin() + n,
                              [](const Cand& a, const Cand& b) { return a.w > b.w; });
        }
        SkinWeight4 out{};
        f32 sum = 0.0f;
        u32 m = 0;
        const f32 w_max = (k > 0u) ? cands[0].w : 0.0f;
        for (u32 i = 0; i < k; ++i) {
            if (cands[i].w < 0.03f * w_max) break; // sorted: drop <3% influences that cause jitter/bleed
            out.joints[m] = cands[i].id;
            out.weights[m] = cands[i].w;
            sum += cands[i].w;
            ++m;
        }
        if (sum > 1e-7f) {
            for (u32 i = 0; i < m; ++i) out.weights[i] /= sum;
        } else {
            out.joints[0] = static_cast<u8>(BoneId::Pelvis);
            out.weights[0] = 1.0f;
        }
        return out;
    }

    // ---- 9b. Geodesic Volume Skinning (solid voxel volume + per-bone geodesic distance, multi-threaded)
    // Why: distance-to-bone weights bleed across air gaps (thigh <-> thigh, arm <-> ribs) and break on layered
    // clothing. Here the mesh is voxelized into a SOLID volume and each bone's influence spreads only THROUGH
    // that volume (shortest path inside the body), so neighbouring limbs separated by air never share weights,
    // coats / armour layers inside the volume follow the bone underneath, and joints blend over the real
    // thickness of the limb. On top come anatomical rules (hips, heels, jaw, head clean-up) and rigid binding
    // of small loose parts (buttons, buckles, hat pieces).
    struct GeoSkinStats {
        bool ok = false;
        u32 nx = 0, ny = 0, nz = 0;
        u32 solid_voxels = 0;
        u32 rigid_islands = 0;
        f32 voxel_m = 0.0f;
    };

    // Segment that represents bone i for skinning (same convention as compute_vertex_weights).
    void skin_segment(u32 i, Vec3& a, Vec3& b) const noexcept {
        const f32 H = std::max(report.height_m, 0.25f);
        const BodyRegion reg = kBones[i].region;
        a = joints[i].rest_pos;
        b = a;
        for (u32 c = 0u; c < kBoneCount; ++c) {
            if (kBones[c].parent == static_cast<i32>(i) && kBones[c].region == reg) { b = joints[c].rest_pos; return; }
        }
        const i32 parent = kBones[i].parent;
        if (parent < 0) return;
        const Vec3 pp = joints[static_cast<u32>(parent)].rest_pos;
        if (i == static_cast<u32>(BoneId::HandL) || i == static_cast<u32>(BoneId::HandR)) {
            const Vec3 d = joints[i].rest_pos - pp;
            const f32 l = nova::math::length(d);
            b = joints[i].rest_pos + ((l > 1e-5f) ? d * (1.0f / l) : Vec3{0.0f, -1.0f, 0.0f}) * (0.085f * H);
        } else if (i == static_cast<u32>(BoneId::ToeL) || i == static_cast<u32>(BoneId::ToeR)) {
            b = joints[i].rest_pos;
        } else {
            a = pp;
            b = joints[i].rest_pos;
        }
    }

    [[nodiscard]] GeoSkinStats compute_mesh_weights_geodesic(const std::vector<Vec3>& verts_raw,
                                                             const std::vector<std::array<u32, 3>>& tris,
                                                             std::vector<SkinWeight4>& out) const {
        GeoSkinStats st{};
        const usize nv = verts_raw.size();
        if (nv < 64u || tris.empty()) return st;
        const f32 H = std::max(report.height_m, 0.25f);

        // 1. Grid over the mesh (fit frame), ~150 voxels over the body height, capped at ~7M voxels
        std::vector<Vec3> P(nv);
        Vec3 bmin{1e9f, 1e9f, 1e9f}, bmax{-1e9f, -1e9f, -1e9f};
        for (usize i = 0; i < nv; ++i) {
            P[i] = verts_raw[i] - fit_origin;
            bmin = {std::min(bmin.x, P[i].x), std::min(bmin.y, P[i].y), std::min(bmin.z, P[i].z)};
            bmax = {std::max(bmax.x, P[i].x), std::max(bmax.y, P[i].y), std::max(bmax.z, P[i].z)};
        }
        f32 s = std::max(H / 150.0f, 0.003f);
        constexpr int kPad = 3;
        auto dims = [&](f32 vs, int& x, int& y, int& z) {
            x = static_cast<int>(std::ceil((bmax.x - bmin.x) / vs)) + 2 * kPad;
            y = static_cast<int>(std::ceil((bmax.y - bmin.y) / vs)) + 2 * kPad;
            z = static_cast<int>(std::ceil((bmax.z - bmin.z) / vs)) + 2 * kPad;
        };
        int nx, ny, nz;
        dims(s, nx, ny, nz);
        while (static_cast<double>(nx) * ny * nz > 7.0e6) { s *= 1.15f; dims(s, nx, ny, nz); }
        const Vec3 o = bmin - Vec3{s, s, s} * static_cast<f32>(kPad);
        const usize N = static_cast<usize>(nx) * ny * nz;
        const f32 inv_s = 1.0f / s;
        auto vid = [&](int x, int y, int z) -> usize { return (static_cast<usize>(z) * ny + y) * nx + x; };
        auto to_cell = [&](const Vec3& p, int& x, int& y, int& z) {
            x = std::clamp(static_cast<int>((p.x - o.x) * inv_s), 0, nx - 1);
            y = std::clamp(static_cast<int>((p.y - o.y) * inv_s), 0, ny - 1);
            z = std::clamp(static_cast<int>((p.z - o.z) * inv_s), 0, nz - 1);
        };

        // 2. Rasterize the surface (dense barycentric sampling, step < half a voxel)
        enum : u8 { kEmpty = 0, kSurf = 1, kOut = 2 };
        std::vector<u8> g(N, kEmpty);
        for (const auto& t : tris) {
            if (t[0] >= nv || t[1] >= nv || t[2] >= nv) continue;
            const Vec3 a = P[t[0]], b = P[t[1]], c = P[t[2]];
            const f32 L = std::max({nova::math::length(b - a), nova::math::length(c - a), nova::math::length(c - b)});
            const int n = std::clamp(static_cast<int>(std::ceil(L * inv_s * 2.0f)), 1, 512);
            const f32 inv_n = 1.0f / static_cast<f32>(n);
            for (int i = 0; i <= n; ++i) {
                for (int j = 0; j <= n - i; ++j) {
                    const Vec3 p = a + (b - a) * (static_cast<f32>(i) * inv_n) + (c - a) * (static_cast<f32>(j) * inv_n);
                    int x, y, z; to_cell(p, x, y, z);
                    g[vid(x, y, z)] = kSurf;
                }
            }
        }
        // 3. Close pin-holes (1-voxel dilation of the shell), then flood the OUTSIDE from the border;
        //    everything not reached is solid body volume.
        {
            std::vector<u8> d = g;
            for (int z = 1; z < nz - 1; ++z) for (int y = 1; y < ny - 1; ++y) for (int x = 1; x < nx - 1; ++x) {
                if (g[vid(x, y, z)] != kSurf) continue;
                d[vid(x + 1, y, z)] = d[vid(x - 1, y, z)] = d[vid(x, y + 1, z)] = kSurf;
                d[vid(x, y - 1, z)] = d[vid(x, y, z + 1)] = d[vid(x, y, z - 1)] = kSurf;
            }
            g.swap(d);
        }
        {
            std::vector<u32> q;
            q.reserve(N / 4u);
            auto push = [&](int x, int y, int z) {
                const usize i = vid(x, y, z);
                if (g[i] == kEmpty) { g[i] = kOut; q.push_back(static_cast<u32>(i)); }
            };
            for (int z = 0; z < nz; ++z) for (int y = 0; y < ny; ++y) { push(0, y, z); push(nx - 1, y, z); }
            for (int z = 0; z < nz; ++z) for (int x = 0; x < nx; ++x) { push(x, 0, z); push(x, ny - 1, z); }
            for (int y = 0; y < ny; ++y) for (int x = 0; x < nx; ++x) { push(x, y, 0); push(x, y, nz - 1); }
            for (usize h = 0; h < q.size(); ++h) {
                const usize i = q[h];
                const int x = static_cast<int>(i % nx), y = static_cast<int>((i / nx) % ny), z = static_cast<int>(i / (static_cast<usize>(nx) * ny));
                if (x > 0) push(x - 1, y, z);
                if (x < nx - 1) push(x + 1, y, z);
                if (y > 0) push(x, y - 1, z);
                if (y < ny - 1) push(x, y + 1, z);
                if (z > 0) push(x, y, z - 1);
                if (z < nz - 1) push(x, y, z + 1);
            }
        }
        u32 solid = 0;
        for (u8 v : g) solid += (v != kOut) ? 1u : 0u;
        if (solid < 64u) return st;

        // vertex -> voxel
        std::vector<u32> vcell(nv);
        for (usize i = 0; i < nv; ++i) { int x, y, z; to_cell(P[i], x, y, z); vcell[i] = static_cast<u32>(vid(x, y, z)); }

        // 4. Per-bone geodesic distance through the solid volume (26-neighbour Dijkstra, bounded radius),
        //    bones in parallel. Only the distances at vertex voxels are kept.
        std::vector<u32> bones;
        for (u32 i = 1; i < kBoneCount; ++i) if (i != static_cast<u32>(BoneId::HeadTop)) bones.push_back(i);
        const usize nb = bones.size();
        std::vector<f32> vdist(nb * nv, 1e30f);
        const f32 max_d = 0.45f * H;
        struct Nb { int dx, dy, dz; f32 w; };
        std::array<Nb, 26> nbs{};
        {
            int k = 0;
            for (int dz = -1; dz <= 1; ++dz) for (int dy = -1; dy <= 1; ++dy) for (int dx = -1; dx <= 1; ++dx) {
                if (!dx && !dy && !dz) continue;
                nbs[static_cast<usize>(k++)] = {dx, dy, dz, s * std::sqrt(static_cast<f32>(dx * dx + dy * dy + dz * dz))};
            }
        }
        auto run_bone = [&](usize bi, std::vector<f32>& dist) {
            const u32 bone = bones[bi];
            Vec3 a, b; skin_segment(bone, a, b);
            std::fill(dist.begin(), dist.end(), 1e30f);
            using QE = std::pair<f32, u32>;
            std::priority_queue<QE, std::vector<QE>, std::greater<QE>> pq;
            auto seed = [&](const Vec3& p) {
                int x, y, z; to_cell(p, x, y, z);
                // bone sample outside the volume (thin parts, virtual palm): snap to the nearest solid voxels
                for (int r = 0; r <= 4; ++r) {
                    bool any = false;
                    for (int dz = -r; dz <= r; ++dz) for (int dy = -r; dy <= r; ++dy) for (int dx = -r; dx <= r; ++dx) {
                        if (std::max({std::abs(dx), std::abs(dy), std::abs(dz)}) != r) continue;
                        const int X = x + dx, Y = y + dy, Z = z + dz;
                        if (X < 0 || Y < 0 || Z < 0 || X >= nx || Y >= ny || Z >= nz) continue;
                        const usize i = vid(X, Y, Z);
                        if (g[i] == kOut) continue;
                        const Vec3 c{o.x + (static_cast<f32>(X) + 0.5f) * s, o.y + (static_cast<f32>(Y) + 0.5f) * s, o.z + (static_cast<f32>(Z) + 0.5f) * s};
                        const f32 d0 = nova::math::length(c - p);
                        if (d0 < dist[i]) { dist[i] = d0; pq.push({d0, static_cast<u32>(i)}); }
                        any = true;
                    }
                    if (any) return;
                }
            };
            const f32 seg_len = nova::math::length(b - a);
            const int ns = std::max(1, static_cast<int>(std::ceil(seg_len * inv_s * 2.0f)));
            for (int k = 0; k <= ns; ++k) seed(a + (b - a) * (static_cast<f32>(k) / static_cast<f32>(ns)));
            while (!pq.empty()) {
                const auto [d, i] = pq.top(); pq.pop();
                if (d > dist[i] || d > max_d) continue;
                const int x = static_cast<int>(i % nx), y = static_cast<int>((i / nx) % ny), z = static_cast<int>(i / (static_cast<usize>(nx) * ny));
                for (const Nb& e : nbs) {
                    const int X = x + e.dx, Y = y + e.dy, Z = z + e.dz;
                    if (X < 0 || Y < 0 || Z < 0 || X >= nx || Y >= ny || Z >= nz) continue;
                    const usize j = vid(X, Y, Z);
                    if (g[j] == kOut) continue;
                    const f32 nd = d + e.w;
                    if (nd < dist[j]) { dist[j] = nd; pq.push({nd, static_cast<u32>(j)}); }
                }
            }
            f32* row = vdist.data() + bi * nv;
            for (usize v = 0; v < nv; ++v) row[v] = dist[vcell[v]];
        };
        {
            const unsigned hw = std::max(1u, std::min(16u, std::thread::hardware_concurrency()));
            std::atomic<usize> next{0};
            std::vector<std::thread> pool;
            for (unsigned t = 0; t < hw; ++t) {
                pool.emplace_back([&]() {
                    std::vector<f32> dist(N);
                    for (usize bi = next.fetch_add(1); bi < nb; bi = next.fetch_add(1)) run_bone(bi, dist);
                });
            }
            for (auto& th : pool) th.join();
        }

        // 5. Weights = inverse geodesic distance^4, anatomical rules, top-4
        auto J = [&](BoneId b) { return joints[static_cast<u32>(b)].rest_pos; };
        auto smooth01 = [](f32 e0, f32 e1, f32 x) noexcept {
            const f32 t = clampf((x - e0) / (e1 - e0), 0.0f, 1.0f);
            return t * t * (3.0f - 2.0f * t);
        };
        const f32 pelvis_y = J(BoneId::Pelvis).y;
        const f32 hip_y = J(BoneId::ThighL).y, hip_z = J(BoneId::ThighL).z, hip_x = std::abs(J(BoneId::ThighL).x);
        const f32 ank_y = J(BoneId::FootL).y;
        const Vec3 neck = J(BoneId::Neck), head = J(BoneId::Head);
        const f32 sh_x = std::abs(J(BoneId::UpperArmL).x);
        const f32 sh_y = J(BoneId::UpperArmL).y;
        out.assign(nv, SkinWeight4{});
        for (usize v = 0; v < nv; ++v) {
            const Vec3 p = P[v];
            struct C { u8 id; f32 w; };
            std::array<C, kBoneCount> c{};
            u32 n = 0;
            for (usize bi = 0; bi < nb; ++bi) {
                const f32 d = vdist[bi * nv + v];
                if (d >= 1e29f) continue;
                const u32 bone = bones[bi];
                const BodyRegion reg = kBones[bone].region;
                f32 w = std::pow(s / std::max(d, 0.5f * s), 4.0f);
                // strict sides: a left limb never weights the right half of the body (and vice versa)
                if ((reg == BodyRegion::LegL || reg == BodyRegion::ArmL) && p.x < -0.004f * H) continue;
                if ((reg == BodyRegion::LegR || reg == BodyRegion::ArmR) && p.x > 0.004f * H) continue;
                const BoneId id = static_cast<BoneId>(bone);
                // hips: the top of the buttock / iliac crest belongs to the pelvis, not the thigh
                if ((id == BoneId::ThighL || id == BoneId::ThighR) && p.z >= hip_z) {   // front: groin crease
                    const f32 top = hip_y + 0.01f * H;
                    w *= 1.0f - smooth01(top - 0.03f * H, top + 0.03f * H, p.y);
                }
                // heels / foot: below the ankle the shin hands over to the foot
                if (id == BoneId::ShinL || id == BoneId::ShinR) w *= smooth01(ank_y - 0.03f * H, ank_y + 0.025f * H, p.y);
                // torso / spine never reaches into the legs below the groin
                if (reg == BodyRegion::Torso && id != BoneId::Pelvis) w *= smooth01(pelvis_y - 0.06f * H, pelvis_y + 0.02f * H, p.y);
                // jaw / chin: in front of the neck and above the jaw line -> head
                if (id == BoneId::Neck && p.z > neck.z) {
                    const f32 jaw_y = neck.y + 0.45f * (head.y - neck.y);
                    w *= 1.0f - smooth01(jaw_y - 0.015f * H, jaw_y + 0.025f * H, p.y);
                }
                // shoulder cap: everything lateral of the ball joint is the arm's (deltoid), the clavicle keeps the
                // trapezius / upper chest side
                if (id == BoneId::ClavicleL || id == BoneId::ClavicleR)
                    w *= 1.0f - smooth01(sh_x - 0.025f * H, sh_x + 0.02f * H, std::abs(p.x));
                // armpit / lats / chest: medial of the ball joint the upper arm must not pull the torso
                // (tight below the shoulder line, softer over the top of the shoulder)
                if (id == BoneId::UpperArmL || id == BoneId::UpperArmR) {
                    const f32 above = smooth01(sh_y - 0.05f * H, sh_y + 0.01f * H, p.y);
                    const f32 cut = sh_x - (0.012f + 0.03f * above) * H;
                    w *= smooth01(cut - 0.02f * H, cut + 0.01f * H, std::abs(p.x));
                }
                // head clean-up: no arm / hand weights inside the head & neck column
                if ((reg == BodyRegion::ArmL || reg == BodyRegion::ArmR) && p.y > neck.y && std::abs(p.x) < 0.6f * sh_x) continue;
                if (w > 1e-12f) c[n++] = {static_cast<u8>(bone), w};
            }
            const u32 k = std::min<u32>(n, 4u);
            std::partial_sort(c.begin(), c.begin() + k, c.begin() + n, [](const C& x, const C& y) { return x.w > y.w; });
            SkinWeight4 sw{};
            f32 sum = 0.0f;
            u32 m = 0;
            for (u32 i = 0; i < k; ++i) {
                if (c[i].w < 0.02f * c[0].w) break;
                sw.joints[m] = c[i].id; sw.weights[m] = c[i].w; sum += c[i].w; ++m;
            }
            if (sum > 0.0f) { for (u32 i = 0; i < m; ++i) sw.weights[i] /= sum; for (u32 i = m; i < 4; ++i) sw.weights[i] = 0.0f; }
            else sw = compute_vertex_weights(verts_raw[v]); // unreachable vertex: old distance weights
            // Glutes: a gradual hand-over from the thigh to the pelvis across the whole buttock (gluteal fold ->
            // iliac crest) instead of a cut line, so a flexed hip stretches the buttock smoothly (no shelf).
            if (p.z < hip_z + 0.02f * H && p.y > hip_y - 0.08f * H) {
                // only the buttock itself (behind and medial), at most half of the thigh's weight: the glute
                // follows the femur part of the way, like a glute helper bone in hand-made rigs
                const f32 back = smooth01(hip_z + 0.02f * H, hip_z - 0.03f * H, p.z);
                const f32 medial = 1.0f - smooth01(hip_x + 0.015f * H, hip_x + 0.055f * H, std::abs(p.x));
                const f32 f = 0.5f * back * medial * smooth01(hip_y - 0.07f * H, hip_y + 0.005f * H, p.y);
                if (f > 1e-3f) {
                    const u8 pel = static_cast<u8>(BoneId::Pelvis);
                    f32 moved = 0.0f;
                    int pel_k = -1;
                    for (int slot = 0; slot < 4; ++slot) {
                        const BoneId id = static_cast<BoneId>(sw.joints[slot]);
                        if ((id == BoneId::ThighL || id == BoneId::ThighR) && sw.weights[slot] > 0.0f) {
                            const f32 dw = sw.weights[slot] * f; sw.weights[slot] -= dw; moved += dw;
                        }
                        if (sw.joints[slot] == pel && sw.weights[slot] > 0.0f) pel_k = slot;
                    }
                    if (moved > 0.0f) {
                        if (pel_k < 0) {   // take the weakest slot
                            pel_k = 0;
                            for (int slot = 1; slot < 4; ++slot) if (sw.weights[slot] < sw.weights[pel_k]) pel_k = slot;
                            moved += sw.weights[pel_k];   // keep the sum: the evicted weight goes to the pelvis too
                            sw.joints[pel_k] = pel; sw.weights[pel_k] = 0.0f;
                        }
                        sw.weights[pel_k] += moved;
                    }
                }
            }
            out[v] = sw;
        }

        // 6. Loose parts (buttons, buckles, earrings, small armour plates): one rigid blend for the whole piece,
        //    so they move as a solid object instead of tearing.
        {
            std::vector<u32> parent(nv);
            std::iota(parent.begin(), parent.end(), 0u);
            auto find = [&](u32 x) { while (parent[x] != x) { parent[x] = parent[parent[x]]; x = parent[x]; } return x; };
            for (const auto& t : tris) {
                if (t[0] >= nv || t[1] >= nv || t[2] >= nv) continue;
                const u32 a = find(t[0]), b = find(t[1]), cc = find(t[2]);
                parent[b] = a; parent[find(cc)] = a;
            }
            std::vector<u32> root(nv), cnt(nv, 0u);
            for (usize i = 0; i < nv; ++i) { root[i] = find(static_cast<u32>(i)); ++cnt[root[i]]; }
            std::vector<Vec3> lo(nv, Vec3{1e9f, 1e9f, 1e9f}), hi(nv, Vec3{-1e9f, -1e9f, -1e9f});
            for (usize i = 0; i < nv; ++i) {
                const u32 r = root[i];
                lo[r] = {std::min(lo[r].x, P[i].x), std::min(lo[r].y, P[i].y), std::min(lo[r].z, P[i].z)};
                hi[r] = {std::max(hi[r].x, P[i].x), std::max(hi[r].y, P[i].y), std::max(hi[r].z, P[i].z)};
            }
            const u32 small_cnt = static_cast<u32>(std::max<usize>(8u, nv / 50u));
            std::vector<std::array<f32, kBoneCount>> acc;
            std::vector<u32> slot(nv, ~0u);
            for (usize i = 0; i < nv; ++i) {
                const u32 r = root[i];
                if (cnt[r] > small_cnt || nova::math::length(hi[r] - lo[r]) > 0.18f * H) continue;
                if (slot[r] == ~0u) { slot[r] = static_cast<u32>(acc.size()); acc.push_back({}); }
                for (int k = 0; k < 4; ++k) acc[slot[r]][out[i].joints[k]] += out[i].weights[k];
            }
            for (usize i = 0; i < nv; ++i) {
                const u32 r = root[i];
                if (slot[r] == ~0u) continue;
                const auto& a = acc[slot[r]];
                std::array<u32, kBoneCount> ord{};
                std::iota(ord.begin(), ord.end(), 0u);
                std::partial_sort(ord.begin(), ord.begin() + 4, ord.end(), [&](u32 x, u32 y) { return a[x] > a[y]; });
                SkinWeight4 sw{};
                f32 sum = 0.0f;
                for (int k = 0; k < 4; ++k) { sw.joints[k] = static_cast<u8>(ord[k]); sw.weights[k] = a[ord[k]]; sum += a[ord[k]]; }
                if (sum > 0.0f) for (int k = 0; k < 4; ++k) sw.weights[k] /= sum;
                out[i] = sw;
            }
            st.rigid_islands = static_cast<u32>(acc.size());
        }
        st.ok = true;
        st.nx = static_cast<u32>(nx); st.ny = static_cast<u32>(ny); st.nz = static_cast<u32>(nz);
        st.solid_voxels = solid;
        st.voxel_m = s;
        return st;
    }

    // ---- Surface-Only Laplacian Weight Smoothing over Mesh Triangle Edges (eliminates armpit/hip ripples with ZERO cross-limb bleed!)
    static void smooth_mesh_weights(std::vector<SkinWeight4>& weights,
                                    const std::vector<std::array<u32, 3>>& tris,
                                    int passes = 3,
                                    f32 lambda = 0.5f) {
        const usize nv = weights.size();
        if (nv == 0u || tris.empty() || passes <= 0) return;

        std::vector<std::vector<u32>> adj(nv);
        auto add_edge = [&](u32 a, u32 b) {
            if (a == b || a >= nv || b >= nv) return;
            auto& va = adj[a];
            if (std::find(va.begin(), va.end(), b) == va.end()) va.push_back(b);
            auto& vb = adj[b];
            if (std::find(vb.begin(), vb.end(), a) == vb.end()) vb.push_back(a);
        };
        for (const auto& t : tris) {
            add_edge(t[0], t[1]);
            add_edge(t[1], t[2]);
            add_edge(t[2], t[0]);
        }

        std::vector<SkinWeight4> next_w(nv);
        struct Cand { u8 id; f32 w; };
        for (int pass = 0; pass < passes; ++pass) {
            for (usize vi = 0; vi < nv; ++vi) {
                const auto& nbrs = adj[vi];
                if (nbrs.empty()) {
                    next_w[vi] = weights[vi];
                    continue;
                }
                std::array<f32, kBoneCount> acc{};
                const auto& self = weights[vi];
                const f32 w_self = 1.0f - lambda;
                for (int k = 0; k < 4; ++k) {
                    if (self.weights[k] > 1e-6f && self.joints[k] < kBoneCount) {
                        acc[self.joints[k]] += self.weights[k] * w_self;
                    }
                }
                const f32 w_nbr = lambda / static_cast<f32>(nbrs.size());
                for (u32 ni : nbrs) {
                    const auto& nw = weights[ni];
                    for (int k = 0; k < 4; ++k) {
                        if (nw.weights[k] > 1e-6f && nw.joints[k] < kBoneCount) {
                            acc[nw.joints[k]] += nw.weights[k] * w_nbr;
                        }
                    }
                }
                std::array<Cand, kBoneCount> cands{};
                u32 cn = 0;
                for (u32 b = 0; b < kBoneCount; ++b) {
                    if (acc[b] > 1e-6f) cands[cn++] = {static_cast<u8>(b), acc[b]};
                }
                const u32 top = std::min<u32>(cn, 4u);
                if (top > 0u) {
                    std::partial_sort(cands.begin(), cands.begin() + top, cands.begin() + cn,
                                      [](const Cand& a, const Cand& b) { return a.w > b.w; });
                }
                SkinWeight4 out{};
                f32 sum = 0.0f;
                u32 m = 0;
                const f32 w_max = (top > 0u) ? cands[0].w : 0.0f;
                for (u32 i = 0; i < top; ++i) {
                    if (cands[i].w < 0.03f * w_max) break;
                    out.joints[m] = cands[i].id;
                    out.weights[m] = cands[i].w;
                    sum += cands[i].w;
                    ++m;
                }
                if (sum > 1e-7f) {
                    for (u32 i = 0; i < m; ++i) out.weights[i] /= sum;
                } else {
                    out = self;
                }
                next_w[vi] = out;
            }
            weights.swap(next_w);
        }
    }

    // Export full 24-bone hierarchy into engine-standard Skeleton
    void to_skeleton(Skeleton& sk) const {
        sk.joints.clear();
        sk.inverse_bind.clear();
        sk.joints.reserve(kBoneCount);
        sk.inverse_bind.reserve(kBoneCount);
        for (u32 i = 0; i < kBoneCount; ++i) {
            Joint j;
            j.name = kBones[i].name;
            j.parent = kBones[i].parent;
            j.pos = joints[i].rest_pos;
            sk.joints.push_back(std::move(j));
            sk.inverse_bind.push_back(joints[i].inv_bind);
        }
    }

    [[nodiscard]] static const char* scenario_name(TestScenario s) noexcept {
        switch (s) {
            case TestScenario::BindPose:        return "Bind Pose";
            case TestScenario::WalkCycle:       return "Walk Cycle";
            case TestScenario::SprintRun:       return "Sprint Run";
            case TestScenario::SquatFloorIK:    return "Squat (IK)";
            case TestScenario::ArmRaiseStretch: return "Arm Stretch";
            case TestScenario::CombatAimIK:     return "Combat Aim";
            default:                            return "Bind Pose";
        }
    }

    [[nodiscard]] static const char* archetype_name(Archetype a) noexcept {
        switch (a) {
            case Archetype::Realistic:   return "Human 1.78m";
            case Archetype::Heroic:      return "Heroic 1.92m";
            case Archetype::CyborgMech:  return "Mech 2.05m";
            case Archetype::AthleticFem: return "Athletic 1.68m";
            case Archetype::Compact:     return "Compact 1.25m";
            default:                     return "Human 1.78m";
        }
    }

    [[nodiscard]] static const char* pose_name(DetectedPose p) noexcept {
        switch (p) {
            case DetectedPose::TPose:      return "T-Pose";
            case DetectedPose::APose:      return "A-Pose";
            case DetectedPose::NarrowMech: return "Mech/Armor";
            default:                       return "A-Pose";
        }
    }

private:
    [[nodiscard]] static Dq mat_to_dq(const Mat4& m) noexcept {
        const f32 r00 = m.m[0][0], r11 = m.m[1][1], r22 = m.m[2][2];
        const f32 r01 = m.m[1][0], r10 = m.m[0][1], r02 = m.m[2][0], r20 = m.m[0][2], r12 = m.m[2][1], r21 = m.m[1][2];
        Vec3 v;
        f32 w;
        const f32 tr = r00 + r11 + r22;
        if (tr > 0.0f)                   { const f32 s = std::sqrt(tr + 1.0f) * 2.0f;             w = 0.25f * s; v = {(r21 - r12) / s, (r02 - r20) / s, (r10 - r01) / s}; }
        else if (r00 > r11 && r00 > r22) { const f32 s = std::sqrt(1.0f + r00 - r11 - r22) * 2.0f; w = (r21 - r12) / s; v = {0.25f * s, (r01 + r10) / s, (r02 + r20) / s}; }
        else if (r11 > r22)              { const f32 s = std::sqrt(1.0f + r11 - r00 - r22) * 2.0f; w = (r02 - r20) / s; v = {(r01 + r10) / s, 0.25f * s, (r12 + r21) / s}; }
        else                             { const f32 s = std::sqrt(1.0f + r22 - r00 - r11) * 2.0f; w = (r10 - r01) / s; v = {(r02 + r20) / s, (r12 + r21) / s, 0.25f * s}; }
        const Vec3 t{m.m[3][0], m.m[3][1], m.m[3][2]};
        return {v, w, (t * w + nova::math::cross(t, v)) * 0.5f, -0.5f * nova::math::dot(t, v)};
    }

    [[nodiscard]] static Mat4 euler_mat(const EulerDeg& e) noexcept {
        const Mat4 rx = nova::math::rotate({1.0f, 0.0f, 0.0f}, e.pitch * kDeg);
        const Mat4 ry = nova::math::rotate({0.0f, 1.0f, 0.0f}, e.yaw   * kDeg);
        const Mat4 rz = nova::math::rotate({0.0f, 0.0f, 1.0f}, e.roll  * kDeg);
        return mul(mul(ry, rx), rz);
    }

    [[nodiscard]] static f32 point_seg_dist(const Vec3& p, const Vec3& a, const Vec3& b) noexcept {
        const Vec3 ab = b - a;
        const f32 l2 = nova::math::dot(ab, ab);
        if (l2 < 1e-9f) return nova::math::length(p - a);
        const f32 t = clampf(nova::math::dot(p - a, ab) / l2, 0.0f, 1.0f);
        return nova::math::length(p - (a + ab * t));
    }
