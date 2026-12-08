    // ---- 3c. Topological Persistence & Level-Set Centerline 5-Finger Auto-Detector!
    // Voxelizes full-res hand triangles -> component air-bridging -> wrist geodesic ->
    // elder-rule persistence fingertip extraction -> geodesic centerline joint placement.
    // ---- 3c. Slice-tracking finger detector (cross-section contours, works with touching / segmented fingers)
    // The hand is cut by planes perpendicular to the forearm axis, from the finger tips back to the wrist. In each
    // cut the mesh gives closed contours: one per finger tube (even when fingers touch, each is its own surface),
    // and one wide contour once the cut reaches the palm. Contours are tracked from slice to slice: every track is
    // a finger, it ends where it joins the palm. Its contour centres are the finger's centre line. The track that
    // joins the palm closest to the wrist is the thumb; the others are ordered across the hand from the thumb.
    // Falls back to the voxel/persistence detector when it can't find exactly five fingers.
    bool fit_hand_medial(u8 side, const std::vector<Vec3>& verts, const std::vector<std::array<u32, 3>>& tris,
                         HandFitProfile& out_prof) const {
        const f32 H = std::max(report.height_m, 0.25f);
        const BoneId hb = (side == 0u) ? BoneId::HandL : BoneId::HandR;
        const BoneId fb = (side == 0u) ? BoneId::ForearmL : BoneId::ForearmR;
        const f32 sgn = (side == 0u) ? 1.0f : -1.0f;
        const Vec3 wrist = joints[static_cast<u32>(hb)].rest_pos;
        Vec3 along = wrist - joints[static_cast<u32>(fb)].rest_pos;
        const f32 al = nova::math::length(along);
        along = (al > 1e-4f) ? along * (1.0f / al) : Vec3{0.0f, -1.0f, 0.0f};
        const f32 thigh_x = std::abs(joints[static_cast<u32>(BoneId::ThighL)].rest_pos.x);
        const bool hanging_arm = (along.y < -0.45f);
        const f32 arm_cut_x = hanging_arm ? std::max(thigh_x + 0.042f * H, std::abs(wrist.x) - 0.052f * H) : 0.0f;

        // 1. Hand triangles (same region as the voxel detector), per-vertex distance along the forearm axis
        std::vector<u32> tsel;
        for (u32 ti = 0; ti < tris.size(); ++ti) {
            const auto& t = tris[ti];
            if (t[0] >= verts.size() || t[1] >= verts.size() || t[2] >= verts.size()) continue;
            const Vec3 c = (verts[t[0]] + verts[t[1]] + verts[t[2]]) * (1.0f / 3.0f) - fit_origin;
            const Vec3 d = c - wrist;
            const f32 ta = nova::math::dot(d, along);
            if (ta < -0.01f * H || ta > 0.17f * H) continue;
            if (nova::math::length(d - along * ta) > 0.095f * H) continue;
            if (hanging_arm && (sgn * c.x) < arm_cut_x) continue;
            tsel.push_back(ti);
        }
        if (tsel.size() < 60u) return false;
        auto TA = [&](u32 vi) { return nova::math::dot(verts[vi] - fit_origin - wrist, along); };
        f32 ta_max = -1e9f, ta_min = 1e9f;
        for (u32 ti : tsel) for (u32 k = 0; k < 3; ++k) { const f32 v = TA(tris[ti][k]); ta_max = std::max(ta_max, v); ta_min = std::min(ta_min, v); }
        if (ta_max - std::max(ta_min, 0.0f) < 0.03f * H) return false;

        // 2. Cut contours
        struct Contour { Vec3 c; f32 width; u32 n; };
        auto cut = [&](f32 s) {
            std::unordered_map<u64, u32> key_id;
            std::vector<Vec3> pts;
            std::vector<u32> par;
            auto edge_pt = [&](u32 a, u32 b) -> u32 {
                const u64 key = (static_cast<u64>(std::min(a, b)) << 32) | std::max(a, b);
                auto it = key_id.find(key);
                if (it != key_id.end()) return it->second;
                const f32 da = TA(a) - s, db = TA(b) - s;
                const f32 t = da / (da - db);
                const Vec3 p = (verts[a] - fit_origin) + ((verts[b] - fit_origin) - (verts[a] - fit_origin)) * t;
                const u32 id = static_cast<u32>(pts.size());
                pts.push_back(p); par.push_back(id);
                key_id.emplace(key, id);
                return id;
            };
            auto find = [&](u32 x) { while (par[x] != x) { par[x] = par[par[x]]; x = par[x]; } return x; };
            for (u32 ti : tsel) {
                const auto& t = tris[ti];
                u32 hit[3]; int nh = 0;
                for (int e = 0; e < 3; ++e) {
                    const u32 a = t[e], b = t[(e + 1) % 3];
                    const f32 da = TA(a) - s, db = TA(b) - s;
                    if ((da < 0.0f) != (db < 0.0f)) hit[nh++] = edge_pt(a, b);
                }
                if (nh == 2) { const u32 ra = find(hit[0]), rb = find(hit[1]); if (ra != rb) par[rb] = ra; }
            }
            std::unordered_map<u32, u32> comp;
            std::vector<std::vector<u32>> groups;
            for (u32 i = 0; i < pts.size(); ++i) {
                const u32 r = find(i);
                auto [it, ins] = comp.emplace(r, static_cast<u32>(groups.size()));
                if (ins) groups.emplace_back();
                groups[it->second].push_back(i);
            }
            std::vector<Contour> out;
            for (const auto& g : groups) {
                if (g.size() < 3u) continue;
                Vec3 c{0, 0, 0};
                for (u32 i : g) c = c + pts[i];
                c = c * (1.0f / static_cast<f32>(g.size()));
                f32 w = 0.0f;
                for (u32 i : g) w = std::max(w, nova::math::length(pts[i] - c));
                out.push_back({c, 2.0f * w, static_cast<u32>(g.size())});
            }
            return out;
        };

        // finger width: contours near the tips
        const f32 step = std::max(0.0022f * H, (ta_max - 0.0f) / 120.0f);
        std::vector<f32> tip_w;
        for (f32 s = ta_max - 0.5f * step; s > ta_max - 0.03f * H; s -= step)
            for (const auto& c : cut(s)) tip_w.push_back(c.width);
        if (tip_w.size() < 3u) return false;
        std::sort(tip_w.begin(), tip_w.end());
        const f32 fw = tip_w[tip_w.size() / 2];
        if (fw < 0.002f * H || fw > 0.06f * H) return false;
        const f32 palm_w = 2.4f * fw;

        // 3. Track contours from the tips toward the wrist
        struct Track { std::vector<Vec3> pts; std::vector<f32> ws; Vec3 last; f32 last_w; int miss = 0; bool closed = false; f32 end_s = 0; };
        std::vector<Track> tracks;
        for (f32 s = ta_max - 0.3f * step; s > 0.0f; s -= step) {
            const auto cs = cut(s);
            std::vector<int> used(tracks.size(), 0);
            // palm contours close the tracks they swallow
            for (const auto& c : cs) {
                if (c.width < palm_w) continue;
                for (auto& t : tracks) {
                    if (t.closed) continue;
                    if (nova::math::length(t.last - c.c) < 0.5f * c.width + 0.5f * t.last_w) { t.closed = true; t.end_s = s; }
                }
            }
            for (const auto& c : cs) {
                if (c.width >= palm_w || c.width < 0.3f * fw) continue;
                int best = -1; f32 bd = 1e9f;
                for (int k = 0; k < static_cast<int>(tracks.size()); ++k) {
                    const Track& t = tracks[static_cast<usize>(k)];
                    if (t.closed || used[static_cast<usize>(k)]) continue;
                    const f32 d = nova::math::length(t.last - c.c);
                    if (d < bd) { bd = d; best = k; }
                }
                if (best >= 0 && bd < 0.55f * fw) {   // tight: never jump to the neighbouring finger across a gap
                    Track& t = tracks[static_cast<usize>(best)];
                    used[static_cast<usize>(best)] = 1;
                    t.pts.push_back(c.c); t.ws.push_back(c.width); t.last = c.c; t.last_w = c.width; t.miss = 0;
                } else {
                    Track t; t.pts.push_back(c.c); t.ws.push_back(c.width); t.last = c.c; t.last_w = c.width;
                    tracks.push_back(std::move(t));
                    used.push_back(1);
                }
            }
            for (usize k = 0; k < tracks.size(); ++k) {
                Track& t = tracks[k];
                if (t.closed || used[k]) continue;
                if (++t.miss > 6) { t.closed = true; t.end_s = s; }   // gaps between hard-surface phalanges are allowed
            }
        }
        // re-join a finger that was split by a gap between hard-surface segments (the continuation starts a little
        // closer to the wrist, on the same line)
        for (bool merged = true; merged;) {
            merged = false;
            for (usize a = 0; a < tracks.size() && !merged; ++a) {
                for (usize b = 0; b < tracks.size() && !merged; ++b) {
                    if (a == b || tracks[a].pts.empty() || tracks[b].pts.empty()) continue;
                    const Vec3 dlt = tracks[b].pts.front() - tracks[a].pts.back();
                    const f32 d_al = nova::math::dot(dlt, along);
                    if (d_al > 0.5f * step || d_al < -10.0f * step) continue;
                    if (nova::math::length(dlt - along * d_al) > 0.6f * fw) continue;
                    tracks[a].pts.insert(tracks[a].pts.end(), tracks[b].pts.begin(), tracks[b].pts.end());
                    tracks[a].ws.insert(tracks[a].ws.end(), tracks[b].ws.begin(), tracks[b].ws.end());
                    tracks[b].pts.clear(); tracks[b].ws.clear();
                    merged = true;
                }
            }
        }
        // keep finger-like tracks
        struct Fg { std::vector<Vec3> line; Vec3 base, tip; f32 len, base_ta; };
        std::vector<Fg> finger_tracks;
        for (const auto& t : tracks) {
            if (t.pts.size() < 4u) continue;
            f32 len = 0.0f;
            for (usize i = 1; i < t.pts.size(); ++i) len += nova::math::length(t.pts[i] - t.pts[i - 1]);
            if (len < 1.2f * fw) continue;
            Fg f;
            f.line = t.pts;
            f.len = len;
            const Vec3 dtip = nova::math::normalize(t.pts.front() - t.pts[std::min<usize>(3, t.pts.size() - 1)]);
            f.tip = t.pts.front() + dtip * (0.2f * fw);
            f.base = t.pts.back();
            f.base_ta = nova::math::dot(f.base - wrist, along);
            finger_tracks.push_back(std::move(f));
        }
        if (finger_tracks.size() < 5u) return false;
        // thumb = the track that joins the palm closest to the wrist; then the 4 longest tracks that are not a
        // duplicate of an already chosen finger (double shells / armour plates give a second parallel track)
        {
            usize th = 0;
            for (usize i = 1; i < finger_tracks.size(); ++i) if (finger_tracks[i].base_ta < finger_tracks[th].base_ta) th = i;
            std::vector<usize> ord(finger_tracks.size());
            std::iota(ord.begin(), ord.end(), usize{0});
            std::sort(ord.begin(), ord.end(), [&](usize a, usize b) { return finger_tracks[a].len > finger_tracks[b].len; });
            auto same_finger = [&](const Fg& p, const Fg& q) {
                f32 sum = 0.0f; u32 n = 0;
                for (const Vec3& a : p.line) {
                    f32 best = 1e9f;
                    for (const Vec3& b : q.line) {
                        const Vec3 d = a - b;
                        if (std::abs(nova::math::dot(d, along)) > 1.5f * step) continue;
                        best = std::min(best, nova::math::length(d - along * nova::math::dot(d, along)));
                    }
                    if (best < 1e8f) { sum += best; ++n; }
                }
                return n >= 2u && sum / static_cast<f32>(n) < 0.6f * fw;
            };
            std::vector<Fg> pick;
            pick.push_back(finger_tracks[th]);
            for (usize i : ord) {
                if (i == th || pick.size() >= 5u) continue;
                bool dup = false;
                for (const Fg& c : pick) dup = dup || same_finger(finger_tracks[i], c);
                if (!dup) pick.push_back(finger_tracks[i]);
            }
            if (pick.size() < 5u) return false;
            finger_tracks.swap(pick);
        }

        // 4. Labels: thumb joins the palm closest to the wrist; the others across the hand from the thumb
        const int thumb = 0;   // chosen above
        std::vector<int> others;
        Vec3 mean_tip{0, 0, 0}, mean_base{0, 0, 0};
        for (int i = 0; i < 5; ++i) if (i != thumb) { others.push_back(i); mean_tip = mean_tip + finger_tracks[static_cast<usize>(i)].tip; mean_base = mean_base + finger_tracks[static_cast<usize>(i)].base; }
        mean_tip = mean_tip * 0.25f; mean_base = mean_base * 0.25f;
        auto proj_perp = [&](const Vec3& v) { return v - along * nova::math::dot(v, along); };
        Vec3 lateral{0, 0, 0};
        {
            Vec3 ax = proj_perp(finger_tracks[static_cast<usize>(others[0])].base - mean_base);
            if (nova::math::length(ax) < 1e-6f) ax = proj_perp(Vec3{0, 0, 1});
            for (int it = 0; it < 16; ++it) {
                Vec3 acc{0, 0, 0};
                for (int i : others) { const Vec3 q = proj_perp(finger_tracks[static_cast<usize>(i)].tip - mean_tip); acc = acc + q * nova::math::dot(q, ax); }
                const f32 l = nova::math::length(acc);
                if (l < 1e-12f) break;
                ax = acc * (1.0f / l);
            }
            lateral = nova::math::normalize(proj_perp(ax));
            if (nova::math::dot(finger_tracks[static_cast<usize>(thumb)].base - mean_base, lateral) < 0.0f) lateral = lateral * -1.0f;
        }
        Vec3 palm_in = nova::math::normalize(nova::math::cross(along, lateral));
        {
            const Vec3 S = proj_perp(finger_tracks[static_cast<usize>(thumb)].tip - mean_tip);
            const f32 sd = nova::math::dot(palm_in, S - lateral * nova::math::dot(S, lateral));
            if (std::abs(sd) > 0.002f * H) { if (sd < 0.0f) palm_in = palm_in * -1.0f; }
            else {
                const Vec3 expected = hanging_arm ? nova::math::normalize(Vec3{-sgn * 0.88f, -0.10f, 0.32f})
                                                  : nova::math::normalize(Vec3{-sgn * 0.15f, -0.82f, 0.45f});
                if (nova::math::dot(palm_in, expected) < 0.0f) palm_in = palm_in * -1.0f;
            }
        }
        lateral = nova::math::normalize(nova::math::cross(palm_in, along));
        if (nova::math::dot(finger_tracks[static_cast<usize>(thumb)].base - mean_base, lateral) < 0.0f) lateral = lateral * -1.0f;
        palm_in = nova::math::normalize(palm_in - along * nova::math::dot(palm_in, along) - lateral * nova::math::dot(palm_in, lateral));
        std::sort(others.begin(), others.end(), [&](int a, int b) {
            return nova::math::dot(finger_tracks[static_cast<usize>(a)].tip - wrist, lateral) > nova::math::dot(finger_tracks[static_cast<usize>(b)].tip - wrist, lateral);
        });

        out_prof = {};
        out_prof.valid = true;
        out_prof.from_mesh = true;
        out_prof.along_axis = along;
        out_prof.lateral_axis = lateral;
        out_prof.palm_in_axis = palm_in;
        const std::array<int, 5> order{thumb, others[0], others[1], others[2], others[3]};
        for (u32 slot = 0; slot < 5u; ++slot) {
            const Fg& f = finger_tracks[static_cast<usize>(order[slot])];
            const bool is_thumb = slot == 0u;
            // centre line from the knuckle to the tip: the track (tip -> where it meets the palm), extended into
            // the palm to the knuckle (MCP sits ~a third of the proximal phalanx behind the finger web)
            std::vector<Vec3> raw(f.line.rbegin(), f.line.rend());   // base -> tip
            // light smoothing (3-tap) removes the small lateral jumps where segments were re-joined
            std::vector<Vec3> line(raw.size());
            for (usize i = 0; i < raw.size(); ++i) {
                const Vec3 a0 = raw[i > 0 ? i - 1 : i], a2 = raw[i + 1 < raw.size() ? i + 1 : i];
                line[i] = (a0 + raw[i] * 2.0f + a2) * 0.25f;
            }
            line.back() = f.tip;
            const Vec3 bdir = nova::math::normalize(line[std::min<usize>(std::max<usize>(line.size() / 2, 1), line.size() - 1)] - line.front());
            // the knuckle sits a little behind the finger web (where the track meets the palm)
            const Vec3 mcp = line.front() - bdir * ((is_thumb ? 0.3f : 0.9f) * fw);
            line.insert(line.begin(), mcp);
            std::vector<f32> acc(line.size(), 0.0f);
            for (usize i = 1; i < line.size(); ++i) acc[i] = acc[i - 1] + nova::math::length(line[i] - line[i - 1]);
            const f32 L = acc.back();
            auto at = [&](f32 u) {
                const f32 d = u * L;
                for (usize i = 1; i < line.size(); ++i) {
                    if (acc[i] >= d) {
                        const f32 seg = std::max(acc[i] - acc[i - 1], 1e-6f);
                        return line[i - 1] + (line[i] - line[i - 1]) * ((d - acc[i - 1]) / seg);
                    }
                }
                return line.back();
            };
            const f32 r1 = is_thumb ? 0.40f : 0.45f, r2 = is_thumb ? 0.75f : 0.78f;
            const std::array<Vec3, 4> pts{line.front(), at(r1), at(r2), line.back()};
            auto& fdat = out_prof.fdata[slot];
            fdat.has_chain = true;
            fdat.base_curl = 0.15f;
            for (usize k = 0; k < 4; ++k) {
                const Vec3 rel = pts[k] - wrist;
                fdat.chain_local[k] = {nova::math::dot(rel, along), nova::math::dot(rel, lateral), nova::math::dot(rel, palm_in)};
            }
            fdat.base_local = fdat.chain_local[0];
            const Vec3 d10 = fdat.chain_local[1] - fdat.chain_local[0];
            const f32 d10l = nova::math::length(d10);
            fdat.dir_local = (d10l > 1e-5f) ? d10 * (1.0f / d10l) : Vec3{1.0f, 0.0f, 0.0f};
            fdat.length_m = L;
        }
        out_prof.hand_len = std::max(nova::math::dot(finger_tracks[static_cast<usize>(others[1])].tip - wrist, along), 0.02f * H);
        return true;
    }

    bool auto_fit_fingers_from_mesh(const std::vector<Vec3>& verts,
                                    const std::vector<std::array<u32, 3>>& tris) {
        if (verts.empty() || tris.empty()) return false;
        const f32 H = std::max(report.height_m, 0.25f);
        const f32 thigh_x = std::abs(joints[static_cast<u32>(BoneId::ThighL)].rest_pos.x);

        struct TipRec {
            f32 birth_d = 0.0f;
            f32 death_d = 0.0f;
            f32 pers = 0.0f;
            u32 birth_vox = 0u;
            bool is_global = false;
        };

        auto fit_side = [&](u8 side, HandFitProfile& out_prof) -> bool {
            const BoneId hb = (side == 0u) ? BoneId::HandL : BoneId::HandR;
            const BoneId fb = (side == 0u) ? BoneId::ForearmL : BoneId::ForearmR;
            const f32 sgn = (side == 0u) ? 1.0f : -1.0f;
            const Vec3 wrist = joints[static_cast<u32>(hb)].rest_pos;
            const Vec3 elbow = joints[static_cast<u32>(fb)].rest_pos;
            Vec3 along = wrist - elbow;
            const f32 al = nova::math::length(along);
            along = (al > 1e-4f) ? (along * (1.0f / al)) : Vec3{0.0f, -1.0f, 0.0f};

            const bool hanging_arm = (along.y < -0.45f);
            const f32 arm_cut_x = hanging_arm
                ? std::max(thigh_x + 0.042f * H, std::abs(wrist.x) - 0.052f * H)
                : 0.0f;

            // 2a. Keep triangles in the local hand region around the wrist
            std::vector<usize> kept_tris;
            kept_tris.reserve(tris.size() / 4u + 64u);
            Vec3 vmin{1e9f, 1e9f, 1e9f}, vmax{-1e9f, -1e9f, -1e9f};
            for (usize ti = 0; ti < tris.size(); ++ti) {
                const auto& t = tris[ti];
                if (t[0] >= verts.size() || t[1] >= verts.size() || t[2] >= verts.size()) continue;
                const Vec3 p0 = verts[t[0]] - fit_origin;
                const Vec3 p1 = verts[t[1]] - fit_origin;
                const Vec3 p2 = verts[t[2]] - fit_origin;
                const Vec3 c = (p0 + p1 + p2) * (1.0f / 3.0f);
                const Vec3 d = c - wrist;
                const f32 ta = nova::math::dot(d, along);
                if (ta < -0.02f * H || ta > 0.17f * H) continue;
                const Vec3 perp = d - along * ta;
                if (nova::math::length(perp) > 0.095f * H) continue;
                if (hanging_arm && (sgn * c.x) < arm_cut_x) continue;

                kept_tris.push_back(ti);
                for (const Vec3* vp : {&p0, &p1, &p2}) {
                    vmin.x = std::min(vmin.x, vp->x); vmin.y = std::min(vmin.y, vp->y); vmin.z = std::min(vmin.z, vp->z);
                    vmax.x = std::max(vmax.x, vp->x); vmax.y = std::max(vmax.y, vp->y); vmax.z = std::max(vmax.z, vp->z);
                }
            }
            if (kept_tris.empty()) return false;

            // 2b. High-res voxel grid (capped at 160 per axis, padded by 3 voxels)
            f32 vs = clampf(0.0016f * H, 0.0022f, 0.0040f);
            const f32 max_span = std::max({vmax.x - vmin.x, vmax.y - vmin.y, vmax.z - vmin.z, vs});
            vs = std::max(vs, max_span / 151.0f);
            const f32 pad = 3.0f * vs;
            const Vec3 gmin{vmin.x - pad, vmin.y - pad, vmin.z - pad};
            const Vec3 gmax{vmax.x + pad, vmax.y + pad, vmax.z + pad};
            const int nx = std::clamp(static_cast<int>(std::ceil((gmax.x - gmin.x) / vs)) + 1, 1, 160);
            const int ny = std::clamp(static_cast<int>(std::ceil((gmax.y - gmin.y) / vs)) + 1, 1, 160);
            const int nz = std::clamp(static_cast<int>(std::ceil((gmax.z - gmin.z) / vs)) + 1, 1, 160);
            const usize ntot = static_cast<usize>(nx) * static_cast<usize>(ny) * static_cast<usize>(nz);

            auto vox_pos = [&](u32 idx) noexcept -> Vec3 {
                const int ix = static_cast<int>(idx % static_cast<u32>(nx));
                const int iy = static_cast<int>((idx / static_cast<u32>(nx)) % static_cast<u32>(ny));
                const int iz = static_cast<int>(idx / (static_cast<u32>(nx) * static_cast<u32>(ny)));
                return {gmin.x + (static_cast<f32>(ix) + 0.5f) * vs,
                        gmin.y + (static_cast<f32>(iy) + 0.5f) * vs,
                        gmin.z + (static_cast<f32>(iz) + 0.5f) * vs};
            };

            // Compact voxel indexing: one u32 grid_to_occ table + occ_count-sized arrays (~50x less RAM than ntot arrays!)
            std::vector<u32> grid_to_occ(ntot, ~0u);
            std::vector<u32> occ_grid;
            occ_grid.reserve(16384u);
            for (usize ti : kept_tris) {
                const auto& t = tris[ti];
                const Vec3 p0 = verts[t[0]] - fit_origin;
                const Vec3 p1 = verts[t[1]] - fit_origin;
                const Vec3 p2 = verts[t[2]] - fit_origin;
                const f32 e0 = nova::math::length(p1 - p0);
                const f32 e1 = nova::math::length(p2 - p1);
                const f32 e2 = nova::math::length(p0 - p2);
                const int n = std::clamp(static_cast<int>(std::ceil(std::max({e0, e1, e2}) / (0.5f * vs))), 1, 256);
                const f32 inv_n = 1.0f / static_cast<f32>(n);
                for (int i = 0; i <= n; ++i) {
                    const f32 bu = static_cast<f32>(i) * inv_n;
                    for (int j = 0; i + j <= n; ++j) {
                        const f32 bv = static_cast<f32>(j) * inv_n;
                        const f32 bw = 1.0f - bu - bv;
                        const Vec3 p = p0 * bu + p1 * bv + p2 * bw;
                        const int ix = std::clamp(static_cast<int>(std::floor((p.x - gmin.x) / vs)), 0, nx - 1);
                        const int iy = std::clamp(static_cast<int>(std::floor((p.y - gmin.y) / vs)), 0, ny - 1);
                        const int iz = std::clamp(static_cast<int>(std::floor((p.z - gmin.z) / vs)), 0, nz - 1);
                        const u32 vidx = static_cast<u32>((static_cast<usize>(iz) * static_cast<usize>(ny) + static_cast<usize>(iy))
                                                        * static_cast<usize>(nx) + static_cast<usize>(ix));
                        if (grid_to_occ[vidx] == ~0u) {
                            grid_to_occ[vidx] = static_cast<u32>(occ_grid.size());
                            occ_grid.push_back(vidx);
                        }
                    }
                }
            }
            const usize occ_count = occ_grid.size();
            if (occ_count < 200u) return false;
            auto occ_pos = [&](u32 oid) noexcept -> Vec3 { return vox_pos(occ_grid[oid]); };

            // Precompute 26-neighbor offsets & chamfer weights
            struct NbrOff { int dx, dy, dz; f32 len; };
            std::array<NbrOff, 26> nbrs{};
            {
                u32 k = 0u;
                for (int dz = -1; dz <= 1; ++dz) {
                    for (int dy = -1; dy <= 1; ++dy) {
                        for (int dx = -1; dx <= 1; ++dx) {
                            if (dx == 0 && dy == 0 && dz == 0) continue;
                            nbrs[k++] = {dx, dy, dz, vs * std::sqrt(static_cast<f32>(dx * dx + dy * dy + dz * dz))};
                        }
                    }
                }
            }

            // Label 26-connected components on compact occ_count IDs; ignore tiny specks (< 6 voxels)
            std::vector<u32> comp(occ_count, ~0u);
            std::vector<std::vector<u32>> comp_voxels;
            {
                std::vector<u32> stk;
                stk.reserve(4096u);
                for (u32 oi = 0u; oi < static_cast<u32>(occ_count); ++oi) {
                    if (comp[oi] != ~0u) continue;
                    const u32 cid = static_cast<u32>(comp_voxels.size());
                    comp_voxels.emplace_back();
                    auto& cv = comp_voxels.back();
                    comp[oi] = cid;
                    stk.push_back(oi);
                    while (!stk.empty()) {
                        const u32 uo = stk.back();
                        stk.pop_back();
                        cv.push_back(uo);
                        const u32 ug = occ_grid[uo];
                        const int ux = static_cast<int>(ug % static_cast<u32>(nx));
                        const int uy = static_cast<int>((ug / static_cast<u32>(nx)) % static_cast<u32>(ny));
                        const int uz = static_cast<int>(ug / (static_cast<u32>(nx) * static_cast<u32>(ny)));
                        for (const auto& nb : nbrs) {
                            const int qx = ux + nb.dx, qy = uy + nb.dy, qz = uz + nb.dz;
                            if (qx < 0 || qx >= nx || qy < 0 || qy >= ny || qz < 0 || qz >= nz) continue;
                            const u32 qg = static_cast<u32>((static_cast<usize>(qz) * static_cast<usize>(ny) + static_cast<usize>(qy))
                                                          * static_cast<usize>(nx) + static_cast<usize>(qx));
                            const u32 qo = grid_to_occ[qg];
                            if (qo != ~0u && comp[qo] == ~0u) {
                                comp[qo] = cid;
                                stk.push_back(qo);
                            }
                        }
                    }
                    if (cv.size() < 6u) {
                        for (u32 v : cv) comp[v] = ~0u;
                        cv.clear();
                    }
                }
            }

            // Wrist seed voxels (compact occ IDs within 0.018*H of wrist; fallback nearest valid within 0.05*H)
            std::vector<u32> seeds;
            f32 best_seed_d = 0.05f * H;
            u32 best_seed_v = ~0u;
            for (u32 oi = 0u; oi < static_cast<u32>(occ_count); ++oi) {
                if (comp[oi] == ~0u) continue;
                const f32 dw = nova::math::length(occ_pos(oi) - wrist);
                if (dw <= 0.018f * H) seeds.push_back(oi);
                if (dw < best_seed_d) { best_seed_d = dw; best_seed_v = oi; }
            }
            if (seeds.empty() && best_seed_v != ~0u) seeds.push_back(best_seed_v);
            if (seeds.empty()) return false;

            // Local air-bridge search bounded by max_gap (compact bridges indexed by occ ID!)
            struct BridgeEdge { u32 partner; f32 w; };
            std::vector<std::pair<u32, BridgeEdge>> raw_bridges;
            {
                const f32 max_gap = 0.008f * H;
                std::vector<u8> attached(comp_voxels.size(), 0u);
                std::vector<f32> air_d(ntot, 1e30f);
                std::vector<f32> air_tie(ntot, 1e30f);
                std::vector<u32> origin(ntot, ~0u); // stores compact occ ID of source voxel!
                struct AirPQ {
                    f32 g, tie;
                    u32 u; // grid index
                    bool operator>(const AirPQ& o) const noexcept {
                        if (std::abs(g - o.g) > 1e-6f) return g > o.g;
                        if (std::abs(tie - o.tie) > 1e-6f) return tie > o.tie;
                        return u > o.u;
                    }
                };
                std::priority_queue<AirPQ, std::vector<AirPQ>, std::greater<AirPQ>> pq;

                for (u32 s : seeds) {
                    const u32 cid = comp[s];
                    if (cid == ~0u || attached[cid] != 0u) continue;
                    attached[cid] = 1u;
                    for (u32 vo : comp_voxels[cid]) {
                        const u32 vg = occ_grid[vo];
                        const f32 tw = nova::math::length(occ_pos(vo) - wrist);
                        air_d[vg] = 0.0f;
                        air_tie[vg] = tw;
                        origin[vg] = vo;
                        pq.push({0.0f, tw, vg});
                    }
                }

                while (!pq.empty()) {
                    const auto cur = pq.top();
                    pq.pop();
                    const f32 g = cur.g;
                    const u32 ug = cur.u;
                    if (g > air_d[ug] + 1e-6f || (std::abs(g - air_d[ug]) <= 1e-6f && cur.tie > air_tie[ug] + 1e-6f)) continue;

                    const u32 uo = grid_to_occ[ug];
                    if (uo != ~0u && g > 0.0f) {
                        const u32 cq = comp[uo];
                        if (cq != ~0u && attached[cq] == 0u) {
                            raw_bridges.push_back({origin[ug], {uo, g}});
                            raw_bridges.push_back({uo, {origin[ug], g}});
                            attached[cq] = 1u;
                            for (u32 vvo : comp_voxels[cq]) {
                                const u32 vvg = occ_grid[vvo];
                                const f32 tw = nova::math::length(occ_pos(vvo) - wrist);
                                air_d[vvg] = 0.0f;
                                air_tie[vvg] = tw;
                                origin[vvg] = vvo;
                                pq.push({0.0f, tw, vvg});
                            }
                        }
                        continue;
                    }

                    const int ux = static_cast<int>(ug % static_cast<u32>(nx));
                    const int uy = static_cast<int>((ug / static_cast<u32>(nx)) % static_cast<u32>(ny));
                    const int uz = static_cast<int>(ug / (static_cast<u32>(nx) * static_cast<u32>(ny)));
                    for (const auto& nb : nbrs) {
                        const f32 ng = g + nb.len;
                        if (ng > max_gap) continue;
                        const int qx = ux + nb.dx, qy = uy + nb.dy, qz = uz + nb.dz;
                        if (qx < 0 || qx >= nx || qy < 0 || qy >= ny || qz < 0 || qz >= nz) continue;
                        const u32 qg = static_cast<u32>((static_cast<usize>(qz) * static_cast<usize>(ny) + static_cast<usize>(qy))
                                                      * static_cast<usize>(nx) + static_cast<usize>(qx));
                        const f32 ntie = air_tie[ug];
                        const bool better = (ng + 1e-6f < air_d[qg]) ||
                                            (std::abs(ng - air_d[qg]) <= 1e-6f && ntie + 1e-6f < air_tie[qg]);
                        if (!better) continue;
                        const u32 qo = grid_to_occ[qg];
                        if (qo == ~0u || (comp[qo] != ~0u && attached[comp[qo]] == 0u)) {
                            air_d[qg] = ng;
                            air_tie[qg] = ntie;
                            origin[qg] = origin[ug];
                            pq.push({ng, ntie, qg});
                        }
                    }
                }
            }
            std::sort(raw_bridges.begin(), raw_bridges.end(),
                      [](const auto& a, const auto& b) { return a.first < b.first; });

            auto for_bridges = [&](u32 vo, auto&& fn) {
                auto it = std::lower_bound(raw_bridges.begin(), raw_bridges.end(), vo,
                                           [](const auto& e, u32 key) { return e.first < key; });
                for (; it != raw_bridges.end() && it->first == vo; ++it) {
                    fn(it->second.partner, it->second.w);
                }
            };

            // 2d. Geodesic distance from wrist on compact occ_count arrays!
            std::vector<f32> dist(occ_count, 1e30f);
            std::vector<u32> pred(occ_count, ~0u);
            std::vector<u32> reached;
            reached.reserve(occ_count);
            {
                using PQItem = std::pair<f32, u32>;
                std::priority_queue<PQItem, std::vector<PQItem>, std::greater<PQItem>> pq;
                for (u32 s : seeds) {
                    dist[s] = 0.0f;
                    pq.emplace(0.0f, s);
                }
                while (!pq.empty()) {
                    const auto [d, uo] = pq.top();
                    pq.pop();
                    if (d > dist[uo]) continue;
                    reached.push_back(uo);
                    const u32 ug = occ_grid[uo];
                    const int ux = static_cast<int>(ug % static_cast<u32>(nx));
                    const int uy = static_cast<int>((ug / static_cast<u32>(nx)) % static_cast<u32>(ny));
                    const int uz = static_cast<int>(ug / (static_cast<u32>(nx) * static_cast<u32>(ny)));
                    for (const auto& nb : nbrs) {
                        const int qx = ux + nb.dx, qy = uy + nb.dy, qz = uz + nb.dz;
                        if (qx < 0 || qx >= nx || qy < 0 || qy >= ny || qz < 0 || qz >= nz) continue;
                        const u32 qg = static_cast<u32>((static_cast<usize>(qz) * static_cast<usize>(ny) + static_cast<usize>(qy))
                                                      * static_cast<usize>(nx) + static_cast<usize>(qx));
                        const u32 qo = grid_to_occ[qg];
                        if (qo == ~0u) continue;
                        const f32 nd = d + nb.len;
                        if (nd < dist[qo]) {
                            dist[qo] = nd;
                            pred[qo] = uo;
                            pq.emplace(nd, qo);
                        }
                    }
                    for_bridges(uo, [&](u32 qo, f32 bw) {
                        const f32 nd = d + bw;
                        if (nd < dist[qo]) {
                            dist[qo] = nd;
                            pred[qo] = uo;
                            pq.emplace(nd, qo);
                        }
                    });
                }
            }
            if (reached.empty()) return false;

            f32 d_max = 0.0f;
            for (u32 vo : reached) d_max = std::max(d_max, dist[vo]);

            // 2e. Topological persistence (elder-rule union-find with union-by-rank on compact occ_count arrays!)
            std::sort(reached.begin(), reached.end(), [&](u32 a, u32 b) { return dist[a] > dist[b]; });
            std::vector<u8> proc(occ_count, 0u);
            std::vector<u32> uf_par(occ_count, ~0u);
            std::vector<u8> uf_rank(occ_count, 0u);
            std::vector<f32> uf_birth_d(occ_count, 0.0f);
            std::vector<u32> uf_birth_vox(occ_count, ~0u);

            auto uf_find = [&](u32 x) noexcept -> u32 {
                u32 r = x;
                while (uf_par[r] != r) r = uf_par[r];
                while (uf_par[x] != r) {
                    const u32 p = uf_par[x];
                    uf_par[x] = r;
                    x = p;
                }
                return r;
            };

            std::vector<TipRec> all_tips;
            all_tips.reserve(64u);
            std::vector<u32> roots_seen;
            roots_seen.reserve(32u);

            for (u32 vo : reached) {
                roots_seen.clear();
                const u32 vg = occ_grid[vo];
                const int vx = static_cast<int>(vg % static_cast<u32>(nx));
                const int vy = static_cast<int>((vg / static_cast<u32>(nx)) % static_cast<u32>(ny));
                const int vz = static_cast<int>(vg / (static_cast<u32>(nx) * static_cast<u32>(ny)));
                for (const auto& nb : nbrs) {
                    const int qx = vx + nb.dx, qy = vy + nb.dy, qz = vz + nb.dz;
                    if (qx < 0 || qx >= nx || qy < 0 || qy >= ny || qz < 0 || qz >= nz) continue;
                    const u32 qg = static_cast<u32>((static_cast<usize>(qz) * static_cast<usize>(ny) + static_cast<usize>(qy))
                                                  * static_cast<usize>(nx) + static_cast<usize>(qx));
                    const u32 qo = grid_to_occ[qg];
                    if (qo == ~0u || proc[qo] == 0u) continue;
                    const u32 r = uf_find(qo);
                    if (std::find(roots_seen.begin(), roots_seen.end(), r) == roots_seen.end()) {
                        roots_seen.push_back(r);
                    }
                }
                for_bridges(vo, [&](u32 qo, f32) {
                    if (proc[qo] == 0u) return;
                    const u32 r = uf_find(qo);
                    if (std::find(roots_seen.begin(), roots_seen.end(), r) == roots_seen.end()) {
                        roots_seen.push_back(r);
                    }
                });

                proc[vo] = 1u;
                if (roots_seen.empty()) {
                    uf_par[vo] = vo;
                    uf_birth_d[vo] = dist[vo];
                    uf_birth_vox[vo] = vo;
                } else if (roots_seen.size() == 1u) {
                    uf_par[vo] = roots_seen[0];
                } else {
                    u32 surv = roots_seen[0];
                    for (usize k = 1u; k < roots_seen.size(); ++k) {
                        if (uf_birth_d[roots_seen[k]] > uf_birth_d[surv]) surv = roots_seen[k];
                    }
                    const f32 surv_bd = uf_birth_d[surv];
                    const u32 surv_bv = uf_birth_vox[surv];
                    uf_par[vo] = surv;
                    for (u32 r : roots_seen) {
                        if (r == surv) continue;
                        all_tips.push_back({uf_birth_d[r], dist[vo], uf_birth_d[r] - dist[vo], uf_birth_vox[r], false});
                        if (uf_rank[surv] < uf_rank[r]) std::swap(surv, r);
                        uf_par[r] = surv;
                        if (uf_rank[surv] == uf_rank[r]) ++uf_rank[surv];
                        uf_birth_d[surv] = surv_bd;
                        uf_birth_vox[surv] = surv_bv;
                    }
                }
            }
            for (u32 vo : reached) {
                if (uf_par[vo] == vo) {
                    all_tips.push_back({uf_birth_d[vo], 0.0f, uf_birth_d[vo], uf_birth_vox[vo], true});
                }
            }

            std::vector<TipRec> tips;
            tips.reserve(all_tips.size());
            for (const auto& t : all_tips) {
                if (t.pers < 0.010f * H) continue;
                if (t.birth_d < 0.35f * d_max) continue;
                if (nova::math::dot(occ_pos(t.birth_vox) - wrist, along) < 0.02f * H) continue;
                tips.push_back(t);
            }
            std::sort(tips.begin(), tips.end(), [](const TipRec& a, const TipRec& b) { return a.pers > b.pers; });
            if (tips.size() > 5u) tips.resize(5u);
            if (tips.size() < 3u) return false;

            // Compute substitute death for global survivor(s): second-largest non-global death (or 0.5*birth_d)
            std::vector<f32> nonglobal_deaths;
            for (const auto& t : tips) {
                if (!t.is_global) nonglobal_deaths.push_back(t.death_d);
            }
            std::sort(nonglobal_deaths.begin(), nonglobal_deaths.end(), std::greater<f32>());
            const f32 global_sub_death_def = (nonglobal_deaths.size() >= 2u) ? nonglobal_deaths[1]
                                           : (nonglobal_deaths.size() == 1u ? nonglobal_deaths[0] : -1.0f);

            // 2f. Thumb identification (Option A: exclude global survivor from thumb candidate!)
            int thumb_idx = -1;
            if (tips.size() >= 4u) {
                int cand = -1;
                f32 min_d = 1e30f;
                for (int i = 0; i < static_cast<int>(tips.size()); ++i) {
                    if (tips[static_cast<usize>(i)].is_global) continue;
                    if (tips[static_cast<usize>(i)].death_d < min_d) {
                        min_d = tips[static_cast<usize>(i)].death_d;
                        cand = i;
                    }
                }
                if (cand >= 0) {
                    if (tips.size() == 5u) {
                        thumb_idx = cand;
                    } else {
                        std::vector<f32> others;
                        for (int i = 0; i < static_cast<int>(tips.size()); ++i) {
                            if (i == cand) continue;
                            const auto& tr = tips[static_cast<usize>(i)];
                            others.push_back(tr.is_global
                                ? (global_sub_death_def >= 0.0f ? global_sub_death_def : 0.5f * tr.birth_d)
                                : tr.death_d);
                        }
                        std::sort(others.begin(), others.end());
                        const f32 med = others[others.size() / 2u];
                        if (min_d < 0.6f * med) thumb_idx = cand;
                    }
                }
            }

            std::vector<Vec3> tip_pos(tips.size());
            for (usize i = 0u; i < tips.size(); ++i) tip_pos[i] = occ_pos(tips[i].birth_vox);

            std::vector<int> other_idx;
            Vec3 mean_other{0.0f, 0.0f, 0.0f};
            for (int i = 0; i < static_cast<int>(tips.size()); ++i) {
                if (i == thumb_idx) continue;
                other_idx.push_back(i);
                mean_other = mean_other + tip_pos[static_cast<usize>(i)];
            }
            mean_other = mean_other * (1.0f / static_cast<f32>(std::max<usize>(other_idx.size(), 1u)));

            // Lateral axis from 2D PCA of non-thumb tip positions in plane perpendicular to along
            const Vec3 ref_up = (std::abs(along.z) < 0.85f) ? Vec3{0.0f, 0.0f, 1.0f} : Vec3{1.0f, 0.0f, 0.0f};
            const Vec3 e1 = nova::math::normalize(nova::math::cross(along, ref_up));
            const Vec3 e2 = nova::math::normalize(nova::math::cross(along, e1));
            f64 mu1 = 0.0, mu2 = 0.0;
            for (int idx : other_idx) {
                const Vec3 p = tip_pos[static_cast<usize>(idx)] - wrist;
                mu1 += nova::math::dot(p, e1);
                mu2 += nova::math::dot(p, e2);
            }
            mu1 /= static_cast<f64>(std::max<usize>(other_idx.size(), 1u));
            mu2 /= static_cast<f64>(std::max<usize>(other_idx.size(), 1u));
            f64 c11 = 0.0, c12 = 0.0, c22 = 0.0;
            for (int idx : other_idx) {
                const Vec3 p = tip_pos[static_cast<usize>(idx)] - wrist;
                const f64 d1 = nova::math::dot(p, e1) - mu1;
                const f64 d2 = nova::math::dot(p, e2) - mu2;
                c11 += d1 * d1;
                c12 += d1 * d2;
                c22 += d2 * d2;
            }
            const f32 ang = 0.5f * static_cast<f32>(std::atan2(2.0 * c12, c11 - c22));
            const f32 ca = std::cos(ang), sa = std::sin(ang);
            Vec3 ax_a = nova::math::normalize(e1 * ca + e2 * sa);
            Vec3 ax_b = nova::math::normalize(e2 * ca - e1 * sa);
            const f64 va = ca * ca * c11 + 2.0 * ca * sa * c12 + sa * sa * c22;
            const f64 vb = sa * sa * c11 - 2.0 * ca * sa * c12 + ca * ca * c22;
            Vec3 lateral = (va >= vb) ? ax_a : ax_b;
            lateral = nova::math::normalize(lateral - along * nova::math::dot(lateral, along));

            auto enforce_lateral_sign = [&](Vec3& lat) noexcept {
                if (thumb_idx >= 0) {
                    if (nova::math::dot(tip_pos[static_cast<usize>(thumb_idx)] - mean_other, lat) < 0.0f) {
                        lat = lat * -1.0f;
                    }
                } else {
                    if (std::abs(lat.z) > 0.35f) {
                        if (lat.z < 0.0f) lat = lat * -1.0f;
                    } else if (lat.y < 0.0f) {
                        lat = lat * -1.0f;
                    }
                }
            };
            enforce_lateral_sign(lateral);

            // Helper: trace wrist path and sample midpoint at 0.5 * dist[tip]
            auto trace_path = [&](u32 tip_oid) -> std::vector<u32> {
                std::vector<u32> path;
                u32 cur = tip_oid;
                usize guard = 0u;
                while (cur != ~0u && guard++ <= occ_count) {
                    path.push_back(cur);
                    cur = pred[cur];
                }
                return path;
            };
            std::vector<std::vector<u32>> paths(tips.size());
            for (usize i = 0u; i < tips.size(); ++i) paths[i] = trace_path(tips[i].birth_vox);

            // Palm-inward axis from finger curl + thumb offset, falling back to expected_palm
            Vec3 palm_in = nova::math::normalize(nova::math::cross(along, lateral));
            auto proj_perp = [&](const Vec3& v) noexcept -> Vec3 {
                return v - along * nova::math::dot(v, along);
            };
            Vec3 S{0.0f, 0.0f, 0.0f};
            if (thumb_idx >= 0) S = S + proj_perp(tip_pos[static_cast<usize>(thumb_idx)] - mean_other);
            for (int idx : other_idx) {
                const auto& path = paths[static_cast<usize>(idx)];
                const f32 half_d = 0.5f * tips[static_cast<usize>(idx)].birth_d;
                u32 mid_v = path.front();
                f32 best_dd = 1e30f;
                for (u32 pv : path) {
                    const f32 dd = std::abs(dist[pv] - half_d);
                    if (dd < best_dd) { best_dd = dd; mid_v = pv; }
                }
                S = S + proj_perp(tip_pos[static_cast<usize>(idx)] - occ_pos(mid_v));
            }
            if (std::abs(nova::math::dot(palm_in, S)) >= 0.002f * H) {
                if (nova::math::dot(palm_in, S) < 0.0f) palm_in = palm_in * -1.0f;
            } else {
                const Vec3 expected_palm = hanging_arm
                    ? nova::math::normalize(Vec3{-sgn * 0.88f, -0.10f, 0.32f})
                    : nova::math::normalize(Vec3{-sgn * 0.15f, -0.82f, 0.45f});
                if (nova::math::dot(palm_in, expected_palm) < 0.0f) palm_in = palm_in * -1.0f;
            }
            lateral = nova::math::normalize(nova::math::cross(palm_in, along));
            enforce_lateral_sign(lateral);
            palm_in = nova::math::normalize(palm_in - along * nova::math::dot(palm_in, along)
                                                    - lateral * nova::math::dot(palm_in, lateral));

            // Order non-thumb tips descending along lateral -> Index(1), Middle(2), Ring(3), Pinky(4)
            std::sort(other_idx.begin(), other_idx.end(), [&](int a, int b) {
                return nova::math::dot(tip_pos[static_cast<usize>(a)] - wrist, lateral) >
                       nova::math::dot(tip_pos[static_cast<usize>(b)] - wrist, lateral);
            });

            std::array<int, 5> slot_to_tip{};
            slot_to_tip.fill(-1);
            if (thumb_idx >= 0) slot_to_tip[0] = thumb_idx;
            for (usize i = 0u; i < other_idx.size() && i < 4u; ++i) {
                slot_to_tip[1u + i] = other_idx[i];
            }

            // 2g. Extract 4 centerline joints (base, j1, j2, tip) using compact occ_count g_tip!
            std::vector<f32> g_tip(occ_count, 1e30f);
            std::vector<u32> ball_vox;
            ball_vox.reserve(2048u);

            out_prof = {};
            out_prof.valid = true;
            out_prof.from_mesh = true;
            out_prof.along_axis = along;
            out_prof.lateral_axis = lateral;
            out_prof.palm_in_axis = palm_in;

            std::array<bool, 5> has_slot{};
            for (u32 slot = 0u; slot < 5u; ++slot) {
                const int ti = slot_to_tip[slot];
                if (ti < 0) continue;
                has_slot[slot] = true;

                const auto& tr = tips[static_cast<usize>(ti)];
                const f32 d_tip = tr.birth_d;
                const f32 d_death = tr.is_global
                    ? (global_sub_death_def >= 0.0f ? global_sub_death_def : 0.5f * d_tip)
                    : tr.death_d;
                const bool is_thumb = (slot == 0u);
                const f32 s_k = is_thumb
                    ? clampf((d_tip - d_death) * 1.0f,  0.45f * d_tip, 0.78f * d_tip)
                    : clampf((d_tip - d_death) * 1.25f, 0.30f * d_tip, 0.62f * d_tip);
                const f32 max_g = 1.2f * s_k;

                // Tip-rooted Dijkstra within max_g on compact occ IDs
                ball_vox.clear();
                {
                    using PQItem = std::pair<f32, u32>;
                    std::priority_queue<PQItem, std::vector<PQItem>, std::greater<PQItem>> pq;
                    g_tip[tr.birth_vox] = 0.0f;
                    pq.emplace(0.0f, tr.birth_vox);
                    while (!pq.empty()) {
                        const auto [g, uo] = pq.top();
                        pq.pop();
                        if (g > g_tip[uo]) continue;
                        ball_vox.push_back(uo);
                        const u32 ug = occ_grid[uo];
                        const int ux = static_cast<int>(ug % static_cast<u32>(nx));
                        const int uy = static_cast<int>((ug / static_cast<u32>(nx)) % static_cast<u32>(ny));
                        const int uz = static_cast<int>(ug / (static_cast<u32>(nx) * static_cast<u32>(ny)));
                        for (const auto& nb : nbrs) {
                            const f32 ng = g + nb.len;
                            if (ng > max_g) continue;
                            const int qx = ux + nb.dx, qy = uy + nb.dy, qz = uz + nb.dz;
                            if (qx < 0 || qx >= nx || qy < 0 || qy >= ny || qz < 0 || qz >= nz) continue;
                            const u32 qg = static_cast<u32>((static_cast<usize>(qz) * static_cast<usize>(ny) + static_cast<usize>(qy))
                                                          * static_cast<usize>(nx) + static_cast<usize>(qx));
                            const u32 qo = grid_to_occ[qg];
                            if (qo == ~0u) continue;
                            if (ng < g_tip[qo]) {
                                g_tip[qo] = ng;
                                pq.emplace(ng, qo);
                            }
                        }
                        for_bridges(uo, [&](u32 qo, f32 bw) {
                            const f32 ng = g + bw;
                            if (ng <= max_g && ng < g_tip[qo]) {
                                g_tip[qo] = ng;
                                pq.emplace(ng, qo);
                            }
                        });
                    }
                }

                const auto& path = paths[static_cast<usize>(ti)];
                const f32 r1 = is_thumb ? 0.60f : 0.55f;
                const f32 r2 = is_thumb ? 0.25f : 0.22f;
                const std::array<f32, 4> targets = {s_k, r1 * s_k, r2 * s_k, 0.0f};
                const f32 h_band = std::max(1.5f * vs, 0.04f * s_k);
                const f32 cen_rad = 0.014f * H;

                auto& fd = out_prof.fdata[slot];
                fd.has_chain = true;
                fd.base_curl = 0.15f;

                std::array<Vec3, 4> world_pts{};
                for (usize k = 0u; k < 4u; ++k) {
                    const f32 s = targets[k];
                    Vec3 sum_p{0.0f, 0.0f, 0.0f};
                    u32 cnt = 0u;
                    if (s > 0.0f) {
                        u32 pv_best = path.front();
                        f32 best_dd = 1e30f;
                        const f32 target_d = d_tip - s;
                        for (u32 pv : path) {
                            const f32 dd = std::abs(dist[pv] - target_d);
                            if (dd < best_dd) { best_dd = dd; pv_best = pv; }
                        }
                        const Vec3 P = occ_pos(pv_best);
                        for (u32 bv : ball_vox) {
                            if (std::abs(g_tip[bv] - s) > h_band) continue;
                            const Vec3 bp = occ_pos(bv);
                            if (nova::math::length(bp - P) <= cen_rad) {
                                sum_p = sum_p + bp;
                                ++cnt;
                            }
                        }
                        world_pts[k] = (cnt > 0u) ? (sum_p * (1.0f / static_cast<f32>(cnt))) : P;
                    } else {
                        for (u32 bv : ball_vox) {
                            if (g_tip[bv] <= 1.5f * vs) {
                                sum_p = sum_p + occ_pos(bv);
                                ++cnt;
                            }
                        }
                        world_pts[k] = (cnt > 0u) ? (sum_p * (1.0f / static_cast<f32>(cnt))) : tip_pos[static_cast<usize>(ti)];
                    }

                    const Vec3 rel = world_pts[k] - wrist;
                    fd.chain_local[k] = {nova::math::dot(rel, along),
                                         nova::math::dot(rel, lateral),
                                         nova::math::dot(rel, palm_in)};
                }
                for (u32 bv : ball_vox) g_tip[bv] = 1e30f;

                fd.base_local = fd.chain_local[0];
                const Vec3 d10 = fd.chain_local[1] - fd.chain_local[0];
                const f32 d10l = nova::math::length(d10);
                fd.dir_local = (d10l > 1e-5f) ? (d10 * (1.0f / d10l)) : Vec3{1.0f, 0.0f, 0.0f};
                fd.length_m = nova::math::length(fd.chain_local[1] - fd.chain_local[0])
                            + nova::math::length(fd.chain_local[2] - fd.chain_local[1])
                            + nova::math::length(fd.chain_local[3] - fd.chain_local[2]);
            }

            // Compute average spacing, hand_len (hl), and half lateral span (hw) for missing-finger synthesis
            f32 hl = (slot_to_tip[2] >= 0) ? tips[static_cast<usize>(slot_to_tip[2])].birth_d : 0.14f * H;
            f32 y_min = 1e9f, y_max = -1e9f;
            for (u32 s = 1u; s < 5u; ++s) {
                if (!has_slot[s]) continue;
                y_min = std::min(y_min, out_prof.fdata[s].chain_local[0].y);
                y_max = std::max(y_max, out_prof.fdata[s].chain_local[0].y);
            }
            const f32 hw = (y_max > y_min) ? (0.5f * (y_max - y_min)) : (0.04f * H);
            f32 sum_sp = 0.0f; u32 cnt_sp = 0u;
            for (u32 s = 1u; s + 1u < 5u; ++s) {
                if (has_slot[s] && has_slot[s + 1u]) {
                    sum_sp += (out_prof.fdata[s + 1u].chain_local[0].y - out_prof.fdata[s].chain_local[0].y);
                    ++cnt_sp;
                }
            }
            const f32 avg_step_y = (cnt_sp > 0u) ? (sum_sp / static_cast<f32>(cnt_sp)) : (-0.02f * H);

            // 2h. Synthesize missing fingers cleanly
            if (!has_slot[4] && has_slot[2] && has_slot[3]) {
                auto& pk = out_prof.fdata[4];
                const auto& rg = out_prof.fdata[3];
                const auto& md = out_prof.fdata[2];
                pk.has_chain = true;
                pk.base_curl = 0.15f;
                for (usize k = 0u; k < 4u; ++k) {
                    pk.chain_local[k] = rg.chain_local[k] + (rg.chain_local[k] - md.chain_local[k]);
                }
                const f32 raw_len = nova::math::length(pk.chain_local[1] - pk.chain_local[0])
                                  + nova::math::length(pk.chain_local[2] - pk.chain_local[1])
                                  + nova::math::length(pk.chain_local[3] - pk.chain_local[2]);
                const f32 target_len = 0.82f * rg.length_m;
                const f32 sc = (raw_len > 1e-5f) ? (target_len / raw_len) : 1.0f;
                for (usize k = 1u; k < 4u; ++k) {
                    pk.chain_local[k] = pk.chain_local[0] + (pk.chain_local[k] - pk.chain_local[0]) * sc;
                }
                pk.base_local = pk.chain_local[0];
                const Vec3 d10 = pk.chain_local[1] - pk.chain_local[0];
                const f32 d10l = nova::math::length(d10);
                pk.dir_local = (d10l > 1e-5f) ? (d10 * (1.0f / d10l)) : Vec3{1.0f, 0.0f, 0.0f};
                pk.length_m = target_len;
                has_slot[4] = true;
            }
            if (!has_slot[0]) {
                auto& th = out_prof.fdata[0];
                th.has_chain = false;
                th.base_local = {0.22f * hl, 0.55f * hw, 0.18f * hw};
                th.dir_local = nova::math::normalize(Vec3{0.82f, 0.45f, 0.34f});
                th.length_m = 0.36f * hl;
                th.base_curl = 0.15f;
                has_slot[0] = true;
            }
            for (u32 s = 1u; s < 5u; ++s) {
                if (has_slot[s]) continue;
                int best_nb = -1;
                int best_df = 99;
                for (int j = 1; j < 5; ++j) {
                    if (!has_slot[static_cast<usize>(j)]) continue;
                    const int df = std::abs(static_cast<int>(s) - j);
                    if (df < best_df) { best_df = df; best_nb = j; }
                }
                if (best_nb >= 0) {
                    auto& dst = out_prof.fdata[s];
                    dst = out_prof.fdata[static_cast<usize>(best_nb)];
                    const f32 lat_off = static_cast<f32>(static_cast<int>(s) - best_nb) * avg_step_y;
                    for (usize k = 0u; k < 4u; ++k) dst.chain_local[k].y += lat_off;
                    dst.base_local = dst.chain_local[0];
                    has_slot[s] = true;
                }
            }

            // 2i. Finalize profile
            out_prof.hand_len = hl;
            return true;
        };

        HandFitProfile p0{}, p1{};
        // slice-tracking detector first (robust with touching / segmented fingers), voxel detector as fallback
        const bool ok_l = fit_hand_medial(0u, verts, tris, p0) || fit_side(0u, p0);
        const bool ok_r = fit_hand_medial(1u, verts, tris, p1) || fit_side(1u, p1);
        if (!ok_l && !ok_r) return false;

        // 2j. Mirror only if one side failed (when both succeed, keep independent asymmetrical tracing!)
        if (ok_l && ok_r) {
            hand_fit[0] = std::move(p0);
            hand_fit[1] = std::move(p1);
        } else if (ok_l) {
            hand_fit[0] = std::move(p0);
            hand_fit[1] = hand_fit[0];
            hand_fit[1].along_axis   = {-hand_fit[0].along_axis.x,   hand_fit[0].along_axis.y,   hand_fit[0].along_axis.z};
            hand_fit[1].lateral_axis = {-hand_fit[0].lateral_axis.x, hand_fit[0].lateral_axis.y, hand_fit[0].lateral_axis.z};
            hand_fit[1].palm_in_axis = {-hand_fit[0].palm_in_axis.x, hand_fit[0].palm_in_axis.y, hand_fit[0].palm_in_axis.z};
        } else {
            hand_fit[1] = std::move(p1);
            hand_fit[0] = hand_fit[1];
            hand_fit[0].along_axis   = {-hand_fit[1].along_axis.x,   hand_fit[1].along_axis.y,   hand_fit[1].along_axis.z};
            hand_fit[0].lateral_axis = {-hand_fit[1].lateral_axis.x, hand_fit[1].lateral_axis.y, hand_fit[1].lateral_axis.z};
            hand_fit[0].palm_in_axis = {-hand_fit[1].palm_in_axis.x, hand_fit[1].palm_in_axis.y, hand_fit[1].palm_in_axis.z};
        }
        rebuild_fingers();
        return true;
    }

