#include "nova/physics/fracture_runtime.hpp"

#include "nova/physics/mass_properties.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <map>
#include <queue>
#include <set>

namespace nova::physics {

using math::Vec3;

Vec3 inherited_velocity(const Vec3& parent_linear, const Vec3& parent_angular, const Vec3& parent_com,
                        const Vec3& child_com) noexcept {
    return parent_linear + math::cross(parent_angular, child_com - parent_com);
}

f64 blast_overpressure_pa(f64 scaled_distance) noexcept {
    const f64 z = std::max(scaled_distance, 0.05);
    const auto sq = [](f64 x) { return x * x; };
    const f64 ratio = 808.0 * (1.0 + sq(z / 4.5)) /
                      (std::sqrt(1.0 + sq(z / 0.048)) * std::sqrt(1.0 + sq(z / 0.32)) * std::sqrt(1.0 + sq(z / 1.35)));
    return ratio * 101325.0;
}

f64 blast_impulse_pa_s(f64 scaled_distance, f64 tnt_kg) noexcept {
    const f64 z = std::max(scaled_distance, 0.05);
    const f64 bar_ms = 0.067 * std::sqrt(1.0 + std::pow(z / 0.23, 4.0)) / (z * z * std::cbrt(1.0 + std::pow(z / 1.55, 3.0)));
    return bar_ms * 100.0 * std::cbrt(std::max(tnt_kg, 0.0)); // 1 bar*ms = 100 Pa*s, scaled by W^(1/3)
}

f64 blast_reflection_coefficient(f64 side_on_overpressure_pa) noexcept {
    const f64 r = std::max(side_on_overpressure_pa, 0.0) / 101325.0;
    return 2.0 + 6.0 * r / (r + 7.0); // ideal-gas normal reflection: 2 (acoustic) .. 8 (strong shock)
}

namespace {

struct Load {
    enum class Kind : u8 { Contact, Blast, Projectile, Explosion, Ballistic } kind = Kind::Contact;
    FractureClusterId cluster = kInvalidFractureCluster;
    FractureInstanceId instance = kInvalidFractureInstance; // fallback if the cluster was replaced
    u32 piece = 0;                                          // fallback piece (nearest at queue time)
    Vec3 point{};
    Vec3 impulse{};
    f32 a = 0.0f; // duration | peak overpressure | energy | TNT kg
    f32 b = 0.0f; // radius
};

struct Instance {
    FractureInstanceId id = kInvalidFractureInstance;
    std::shared_ptr<const FractureAsset> asset;
    std::vector<u8> intact;
    std::vector<f64> damage;
    std::vector<f64> energy;
    std::vector<u8> anchored;
    std::vector<std::vector<u32>> adj;   // piece -> bond indices (ascending)
    std::vector<FractureClusterId> piece_cluster;
    std::vector<Vec3> centers;           // asset-frame bounds centres
    std::vector<f64> piece_kg;
    std::vector<Vec3> piece_impulse;     // world N*s received this update (explosions, impacts)
    Vec3 gravity_dir_local{0.0f, -1.0f, 0.0f}; // unit gravity in the asset frame of the anchored body
    std::vector<u32> stamp;
    u32 stamp_counter = 0;
    u32 intact_count = 0;
    bool support_dirty = true;
};

struct ClusterRec {
    FractureCluster c;
    math::Mat4 rot = math::Mat4::identity();
};

} // namespace

struct FractureSystem::Impl {
    Config cfg;
    FractureStats stats_;
    FractureInstanceId next_instance = 1;
    FractureClusterId next_cluster = 1;
    std::map<FractureInstanceId, Instance> instances;
    std::map<FractureClusterId, ClusterRec> clusters;
    std::vector<Load> loads;
    std::vector<FractureClusterChange> pending; // add/remove events awaiting the next update()
    std::vector<FractureClusterChange> changes;
    std::vector<FractureBondBreak> breaks;
    std::vector<FractureClusterImpulse> impulses;
    std::set<FractureClusterId> affected;       // clusters that lost bonds / changed anchors
    u32 broken_this_update = 0;

    explicit Impl(const Config& c) : cfg(c) {}

    static Vec3 to_world(const ClusterRec& r, const Vec3& p) noexcept {
        return math::transform_point(r.rot, p) + r.c.position;
    }

    void refresh_stats() {
        stats_.instances = static_cast<u32>(instances.size());
        stats_.clusters = static_cast<u32>(clusters.size());
        u32 intact = 0, total = 0;
        for (const auto& [id, in] : instances) {
            intact += in.intact_count;
            total += static_cast<u32>(in.asset->bonds.size());
        }
        stats_.intact_bonds = intact;
        stats_.broken_bonds = total - intact;
    }

    // Connected components (over intact bonds) of the given ascending piece list.
    std::vector<std::vector<u32>> components(Instance& in, const std::vector<u32>& pieces) {
        std::vector<std::vector<u32>> out;
        const u32 base = ++in.stamp_counter;
        std::vector<u32> queue;
        for (u32 seed : pieces) {
            if (in.stamp[seed] == base) continue;
            std::vector<u32> comp;
            queue.assign(1, seed);
            in.stamp[seed] = base;
            for (usize h = 0; h < queue.size(); ++h) {
                const u32 u = queue[h];
                comp.push_back(u);
                for (u32 bi : in.adj[u]) {
                    if (!in.intact[bi]) continue;
                    const FractureBond& b = in.asset->bonds[bi];
                    const u32 v = b.a == u ? b.b : b.a;
                    if (in.stamp[v] != base) {
                        in.stamp[v] = base;
                        queue.push_back(v);
                    }
                }
            }
            std::sort(comp.begin(), comp.end());
            out.push_back(std::move(comp));
        }
        return out;
    }

    FractureClusterId make_cluster(Instance& in, std::vector<u32> pieces, const Vec3& pos, const math::Quat& rot) {
        ClusterRec rec;
        FractureCluster& c = rec.c;
        c.id = next_cluster++;
        c.instance = in.id;
        std::vector<MassProperties> parts;
        parts.reserve(pieces.size());
        for (u32 p : pieces) {
            parts.push_back(in.asset->pieces[p].mass);
            in.piece_cluster[p] = c.id;
            c.anchored = c.anchored || in.anchored[p] != 0;
        }
        c.mass = combine_mass_properties(parts);
        c.mass_kg = static_cast<f32>(c.mass.volume * static_cast<f64>(in.asset->material.density));
        c.pieces = std::move(pieces);
        c.position = pos;
        c.rotation = rot;
        rec.rot = math::to_mat4(rot);
        const FractureClusterId id = c.id;
        clusters.emplace(id, std::move(rec));
        return id;
    }

    void break_bond(Instance& in, u32 bi, FractureBondBreak::Cause cause) {
        const FractureBond& b = in.asset->bonds[bi];
        in.intact[bi] = 0;
        --in.intact_count;
        in.support_dirty = true;
        ++broken_this_update;
        const FractureClusterId cid = in.piece_cluster[b.a];
        affected.insert(cid);
        FractureBondBreak ev;
        ev.instance = in.id;
        ev.bond = bi;
        const auto it = clusters.find(cid);
        ev.position = it != clusters.end() ? to_world(it->second, b.centroid) : b.centroid;
        ev.area = b.area;
        ev.energy = in.asset->material.fracture_energy * b.area;
        ev.cause = cause;
        breaks.push_back(ev);
    }

    bool cap_reached() const { return broken_this_update >= cfg.max_bonds_broken_per_update; }

    // Distributes a force on one piece over its intact bonds by area share.
    void force_on_piece(Instance& in, u32 piece, f64 force) {
        if (!(force > 0.0)) return;
        const FractureMaterialSpec& mat = in.asset->material;
        std::vector<u32> bonds;
        f64 sum = 0.0;
        for (u32 bi : in.adj[piece])
            if (in.intact[bi]) {
                bonds.push_back(bi);
                sum += in.asset->bonds[bi].area;
            }
        if (bonds.empty() || !(sum > 0.0)) return;
        const f64 thr = mat.fatigue_threshold;
        for (u32 bi : bonds) {
            if (cap_reached()) return;
            const f64 area = in.asset->bonds[bi].area;
            const f64 cap = static_cast<f64>(mat.tensile_strength) * area;
            const f64 share = force * (area / sum);
            const f64 s = cap > 0.0 ? share / cap : 2.0;
            if (s >= 1.0 - 1e-12) {
                break_bond(in, bi, FractureBondBreak::Cause::Overload);
            } else if (s > thr) {
                in.damage[bi] += (s - thr) / (1.0 - thr);
                if (in.damage[bi] >= 1.0 - 1e-9) break_bond(in, bi, FractureBondBreak::Cause::Fatigue);
            }
        }
    }

    u32 nearest_piece(const Instance& in, const FractureCluster& c, const ClusterRec& rec, const Vec3& pt) const {
        u32 best = c.pieces.front();
        f32 best_d = 3.4e38f;
        for (u32 p : c.pieces) {
            const Vec3 d = to_world(rec, in.centers[p]) - pt;
            const f32 d2 = math::dot(d, d);
            if (d2 < best_d) {
                best_d = d2;
                best = p;
            }
        }
        return best;
    }

    void do_contact(const Load& l) {
        const auto ii = instances.find(l.instance);
        if (ii == instances.end()) return;
        Instance& in = ii->second;
        u32 piece = l.piece;
        const auto ci = clusters.find(l.cluster);
        if (ci != clusters.end()) piece = nearest_piece(in, ci->second.c, ci->second, l.point);
        const f64 tau = std::max<f64>(l.a, cfg.min_contact_duration);
        const f64 force = static_cast<f64>(math::length(l.impulse)) / tau;
        if (ci == clusters.end()) { force_on_piece(in, piece, force); return; }
        // Punching load: a ball / falling block loads the bonds AROUND the contact point, not every bond of the
        // struck piece evenly. Spreading the force over all bonds by area (old model) diluted a 140 kg ball at
        // 18 m/s (~600 kN peak) to ~1/3 of concrete capacity per bond, so walls never broke. Weight the bonds of
        // the struck cluster by area * (1 - d/R)^2 within R of the contact, so the nearest bonds take most of it.
        const ClusterRec& rec = ci->second;
        constexpr f32 kR = 0.75f; // m, contact spread radius
        std::vector<std::pair<u32, f64>> recv;
        f64 wsum = 0.0;
        for (u32 p : rec.c.pieces)
            for (u32 bi : in.adj[p]) {
                if (!in.intact[bi] || in.asset->bonds[bi].a != p) continue; // each bond once
                const f32 d = math::length(to_world(rec, in.asset->bonds[bi].centroid) - l.point);
                if (!(d < kR)) continue;
                const f64 k = 1.0 - static_cast<f64>(d) / kR;
                const f64 w = static_cast<f64>(in.asset->bonds[bi].area) * k * k;
                recv.emplace_back(bi, w);
                wsum += w;
            }
        if (recv.empty() || !(wsum > 0.0)) { force_on_piece(in, piece, force); return; }
        const FractureMaterialSpec& mat = in.asset->material;
        const f64 thr = mat.fatigue_threshold;
        for (const auto& [bi, w] : recv) {
            if (cap_reached()) return;
            const f64 cap = static_cast<f64>(mat.tensile_strength) * in.asset->bonds[bi].area;
            const f64 sr = cap > 0.0 ? (force * (w / wsum)) / cap : 2.0;
            if (sr >= 1.0 - 1e-12) {
                break_bond(in, bi, FractureBondBreak::Cause::Overload);
            } else if (sr > thr) {
                in.damage[bi] += (sr - thr) / (1.0 - thr);
                if (in.damage[bi] >= 1.0 - 1e-9) break_bond(in, bi, FractureBondBreak::Cause::Fatigue);
            }
        }
    }

    void do_blast(const Load& l) {
        if (!(l.b > 0.0f)) return;
        for (auto& [id, in] : instances) {
            for (u32 p = 0; p < in.asset->pieces.size(); ++p) {
                if (cap_reached()) return;
                const auto ci = clusters.find(in.piece_cluster[p]);
                if (ci == clusters.end()) continue;
                const f32 d = math::length(to_world(ci->second, in.centers[p]) - l.point);
                if (!(d < l.b)) continue;
                const f64 k = 1.0 - static_cast<f64>(d) / l.b;
                const f64 press = static_cast<f64>(l.a) * k * k;
                force_on_piece(in, p, press * in.asset->pieces[p].exterior_area);
            }
        }
    }

    void do_projectile(const Load& l) {
        const auto ii = instances.find(l.instance);
        if (ii == instances.end() || !(l.b > 0.0f) || !(l.a > 0.0f)) return;
        Instance& in = ii->second;
        FractureClusterId cid = in.piece_cluster[l.piece];
        if (clusters.count(l.cluster)) cid = l.cluster;
        const auto ci = clusters.find(cid);
        if (ci == clusters.end()) return;
        const ClusterRec& rec = ci->second;

        std::vector<u32> bonds;
        for (u32 p : rec.c.pieces)
            for (u32 bi : in.adj[p])
                if (in.intact[bi] && in.asset->bonds[bi].a == p) bonds.push_back(bi);

        std::vector<std::pair<u32, f64>> recv; // bond, weight
        f64 wsum = 0.0;
        for (u32 bi : bonds) {
            const f32 d = math::length(to_world(rec, in.asset->bonds[bi].centroid) - l.point);
            if (!(d < l.b)) continue;
            const f64 k = 1.0 - static_cast<f64>(d) / l.b;
            recv.emplace_back(bi, k * k);
            wsum += k * k;
        }
        if (recv.empty() || !(wsum > 0.0)) {
            recv.clear();
            wsum = 0.0;
            const u32 piece = nearest_piece(in, rec.c, rec, l.point);
            for (u32 bi : in.adj[piece])
                if (in.intact[bi]) {
                    recv.emplace_back(bi, in.asset->bonds[bi].area);
                    wsum += in.asset->bonds[bi].area;
                }
            if (!(wsum > 0.0)) return;
        }
        const FractureMaterialSpec& mat = in.asset->material;
        for (const auto& [bi, w] : recv) {
            if (cap_reached()) return;
            in.energy[bi] += static_cast<f64>(l.a) * w / wsum;
            const f64 emax = static_cast<f64>(mat.fracture_energy) * in.asset->bonds[bi].area;
            if (in.energy[bi] >= emax) break_bond(in, bi, FractureBondBreak::Cause::Energy);
        }
    }

    // Gravity load-path model (see header): hop depth from anchors, weight + carried COM flow from deep to
    // shallow pieces through every support bond (shared by area), axial / shear / bending check per bond.
    void support(Instance& in) {
        const auto& bonds = in.asset->bonds;
        const usize n = in.asset->pieces.size();
        const f64 g = math::length(cfg.gravity);
        const FractureMaterialSpec& mat = in.asset->material;
        const f64 st = mat.tensile_strength;
        const f64 sc = 10.0 * st; // quasi-brittle crushing strength
        const Vec3 gd = in.gravity_dir_local;
        std::vector<u32> order, depth(n);
        std::vector<f64> dist(n);
        std::vector<f64> kg(n);
        f64 a_ref = 0.0;
        for (const FractureBond& b : bonds) a_ref += b.area;
        a_ref = bonds.empty() ? 1.0 : a_ref / static_cast<f64>(bonds.size());
        std::vector<Vec3> mx(n); // kg * carried centre of mass (asset frame)
        u32 iter = 0;
        for (; iter < cfg.max_support_iterations; ++iter) {
            const u32 base = ++in.stamp_counter;
            order.clear();
            // Load-path distance from the anchors (Dijkstra): a connection is "longer" the smaller its
            // contact area and the more it deviates from vertical, so weight flows down through large
            // bearing contacts instead of through slivers that merely touch a piece closer in hops.
            using QE = std::pair<f64, u32>;
            std::priority_queue<QE, std::vector<QE>, std::greater<QE>> pq;
            const u32 settled = base;          // stamp == base -> reached & settled
            std::fill(dist.begin(), dist.end(), 1e300);
            for (u32 p = 0; p < n; ++p)
                if (in.anchored[p]) {
                    dist[p] = 0.0;
                    pq.push({0.0, p});
                }
            if (pq.empty()) {
                in.support_dirty = false;
                return;
            }
            while (!pq.empty()) {
                const auto [du, u] = pq.top();
                pq.pop();
                if (in.stamp[u] == settled || du > dist[u]) continue;
                in.stamp[u] = settled;
                order.push_back(u);
                for (u32 bi : in.adj[u]) {
                    if (!in.intact[bi]) continue;
                    const FractureBond& b = bonds[bi];
                    const u32 v = b.a == u ? b.b : b.a;
                    if (in.stamp[v] == settled) continue;
                    const f64 vert = std::abs(static_cast<f64>(math::dot(b.normal, gd)));
                    const f64 cost = std::sqrt(a_ref / std::max(static_cast<f64>(b.area), 1e-9)) * (1.5 - 0.5 * vert);
                    if (du + cost < dist[v]) {
                        dist[v] = du + cost;
                        pq.push({dist[v], v});
                    }
                }
            }
            // `order` is ascending distance; depth = rank keeps the "shallower" test below exact.
            for (u32 k = 0; k < order.size(); ++k) depth[order[k]] = k;
            for (u32 p : order) {
                kg[p] = in.piece_kg[p];
                mx[p] = in.centers[p] * static_cast<f32>(in.piece_kg[p]);
            }
            u32 fail_depth = ~0u;
            std::vector<std::pair<u32, u32>> failing; // (depth, bond)
            for (usize h = order.size(); h-- > 0;) {
                const u32 v = order[h];
                if (in.anchored[v] || !(kg[v] > 0.0)) continue;
                f64 a_sum = 0.0;
                for (u32 bi : in.adj[v]) {
                    if (!in.intact[bi]) continue;
                    const u32 u = bonds[bi].a == v ? bonds[bi].b : bonds[bi].a;
                    if (in.stamp[u] == base && depth[u] < depth[v]) a_sum += bonds[bi].area;
                }
                if (!(a_sum > 0.0)) continue;
                // All support bonds of v act as ONE cross-section (area-weighted centroid and normal):
                // checking them one by one made small Voronoi contacts fail first, since a bond's share of
                // the moment scales with its area but its bending capacity with area^1.5.
                const Vec3 com = mx[v] * static_cast<f32>(1.0 / kg[v]);
                Vec3 cen{0.0f, 0.0f, 0.0f}, nsum{0.0f, 0.0f, 0.0f};
                for (u32 bi : in.adj[v]) {
                    if (!in.intact[bi]) continue;
                    const FractureBond& b = bonds[bi];
                    const u32 u = b.a == v ? b.b : b.a;
                    if (in.stamp[u] != base || depth[u] >= depth[v]) continue;
                    const f32 wa = static_cast<f32>(b.area / a_sum);
                    cen = cen + b.centroid * wa;
                    nsum = nsum + (b.a == u ? b.normal : b.normal * -1.0f) * wa; // support -> carried piece
                }
                const f32 nl = math::length(nsum);
                const Vec3 n_uv = nl > 1e-6f ? nsum * (1.0f / nl) : gd * -1.0f;
                const f64 w = kg[v] * g;
                const f64 c = math::dot(gd, n_uv);                          // > 0: carried piece hangs below
                const f64 axial = w * std::abs(c);
                const f64 shear = w * std::sqrt(std::max(0.0, 1.0 - c * c));
                const Vec3 r = com - cen;
                const Vec3 lever = r - gd * math::dot(r, gd);
                const f64 moment = w * math::length(lever);
                // Bearing (v rests ON its supports): eccentric weight is carried by the rest of the frame (a
                // slab spanning between walls puts no moment into the wall top), so only crushing / shear are
                // checked, and the load continues downwards from the bearing centroid. Side / hanging
                // connections (cantilevers, balconies, a beam stub) also carry the bending moment.
                const bool bearing = c < -0.7;
                const f64 util = bearing
                                     ? std::max(axial / (sc * a_sum), shear / (st * a_sum))
                                     : std::max({axial / ((c > 0.0 ? st : sc) * a_sum), shear / (st * a_sum),
                                                 moment / (st * std::pow(a_sum, 1.5) / 6.0)});
                const Vec3 pass_com = bearing ? cen + gd * math::dot(com - cen, gd) : com;
                for (u32 bi : in.adj[v]) {
                    if (!in.intact[bi]) continue;
                    const FractureBond& b = bonds[bi];
                    const u32 u = b.a == v ? b.b : b.a;
                    if (in.stamp[u] != base || depth[u] >= depth[v]) continue;
                    const f64 frac = b.area / a_sum;
                    if (util >= 1.0) {
                        failing.push_back({depth[v], bi});
                        fail_depth = std::min(fail_depth, depth[v]);
                    }
                    kg[u] += kg[v] * frac;
                    mx[u] = mx[u] + pass_com * static_cast<f32>(kg[v] * frac);
                }
            }
            if (failing.empty()) {
                in.support_dirty = false;
                return;
            }
            // Break only the failures closest to the anchors: what they held detaches as one body.
            std::vector<u32> brk;
            for (const auto& [dep, bi] : failing)
                if (dep == fail_depth) brk.push_back(bi);
            std::sort(brk.begin(), brk.end());
            brk.erase(std::unique(brk.begin(), brk.end()), brk.end());
            for (u32 bi : brk) {
                if (cap_reached()) return; // stays dirty, continues next update
                if (in.intact[bi]) break_bond(in, bi, FractureBondBreak::Cause::Support);
            }
        }
        // Iteration cap reached with pending breaks: remain dirty for the next update.
    }

    // Exposed area of a piece for blast loading: half of its original outer surface (one side faces
    // the charge), or a quarter of its whole surface once it is loose debris.
    f64 exposed_area(const Instance& in, u32 p, const ClusterRec& rec) const {
        const FracturePiece& pc = in.asset->pieces[p];
        const f64 a = 0.5 * pc.exterior_area;
        return rec.c.pieces.size() == 1 ? std::max(a, 0.25 * pc.total_area) : a;
    }

    void do_explosion(const Load& l) {
        const f64 w = l.a;
        if (!(w > 0.0)) return;
        const f64 w13 = std::cbrt(w);
        for (auto& [id, in] : instances) {
            const usize np = in.asset->pieces.size();
            std::vector<Vec3> dv(np, Vec3{0.0f, 0.0f, 0.0f});
            std::vector<u8> loaded(np, 0);
            for (u32 p = 0; p < np; ++p) {
                const auto ci = clusters.find(in.piece_cluster[p]);
                if (ci == clusters.end()) continue;
                const FracturePiece& pc = in.asset->pieces[p];
                const Vec3 wc = to_world(ci->second, in.centers[p]);
                const Vec3 d = wc - l.point;
                const f64 dist = math::length(d);
                const f64 half = 0.5 * math::length(pc.bounds_max - pc.bounds_min);
                const f64 z = std::max(dist - 0.5 * half, 0.05) / w13;
                const f64 ps = blast_overpressure_pa(z);
                if (ps < 2000.0) continue; // < 2 kPa: window-rattling only
                const f64 cr = blast_reflection_coefficient(ps);
                const f64 area = exposed_area(in, p, ci->second);
                if (!(area > 0.0)) continue;
                const Vec3 dir = dist > 1e-4 ? d * static_cast<f32>(1.0 / dist) : Vec3{0.0f, 1.0f, 0.0f};
                const Vec3 j = dir * static_cast<f32>(cr * blast_impulse_pa_s(z, w) * area);
                in.piece_impulse[p] = in.piece_impulse[p] + j;
                loaded[p] = 1;
                if (!in.anchored[p]) dv[p] = j * static_cast<f32>(1.0 / std::max(in.piece_kg[p], 1e-3));
                // Contact / close-in charge: reflected pressure above the crushing strength pulverises
                // the piece's connections.
                if (cr * ps >= 10.0 * in.asset->material.tensile_strength) {
                    for (u32 bi : in.adj[p]) {
                        if (cap_reached()) return;
                        if (in.intact[bi]) break_bond(in, bi, FractureBondBreak::Cause::Overload);
                    }
                }
            }
            // Bonded pieces move together: exchange momentum with intact neighbours (mass-weighted Jacobi,
            // anchored pieces pinned) so only REAL gradients of the loading (near vs far side, free vs
            // anchored) survive as relative velocity. Without this, every small Voronoi sliver next to a big
            // piece looked like it was flying apart (1 kg TNT at 1 m tore a third of a 4-storey tower).
            for (int it = 0; it < 4; ++it) {
                std::vector<Vec3> nv(np);
                for (u32 p = 0; p < np; ++p) {
                    if (in.anchored[p]) { nv[p] = Vec3{0.0f, 0.0f, 0.0f}; continue; }
                    f64 msum = in.piece_kg[p];
                    Vec3 mom = dv[p] * static_cast<f32>(in.piece_kg[p]);
                    bool pinned = false;
                    for (u32 bi : in.adj[p]) {
                        if (!in.intact[bi]) continue;
                        const u32 q = in.asset->bonds[bi].a == p ? in.asset->bonds[bi].b : in.asset->bonds[bi].a;
                        if (in.anchored[q]) { pinned = true; continue; }
                        msum += in.piece_kg[q];
                        mom = mom + dv[q] * static_cast<f32>(in.piece_kg[q]);
                    }
                    nv[p] = pinned ? dv[p] * 0.5f : mom * static_cast<f32>(1.0 / std::max(msum, 1e-9));
                }
                // Relative velocity is measured on the pre-smoothing field's gradient, so blend.
                for (u32 p = 0; p < np; ++p) dv[p] = dv[p] * 0.5f + nv[p] * 0.5f;
            }
            // Fragmentation: a bond must stop the relative motion of its two sides.
            const FractureMaterialSpec& mat = in.asset->material;
            for (u32 bi = 0; bi < in.asset->bonds.size(); ++bi) {
                if (!in.intact[bi]) continue;
                const FractureBond& b = in.asset->bonds[bi];
                if (!loaded[b.a] && !loaded[b.b]) continue;
                if (cap_reached()) return;
                const bool fa = in.anchored[b.a] != 0, fb = in.anchored[b.b] != 0;
                if (fa && fb) continue;
                const f64 ma = in.piece_kg[b.a], mb = in.piece_kg[b.b];
                const f64 mu = fa ? mb : (fb ? ma : ma * mb / std::max(ma + mb, 1e-9));
                const Vec3 rel = dv[b.a] - dv[b.b];
                const f64 ke = 0.5 * mu * static_cast<f64>(math::dot(rel, rel));
                const f64 cap = static_cast<f64>(mat.fracture_energy) * b.area;
                in.energy[bi] += ke;
                if (in.energy[bi] >= cap) break_bond(in, bi, FractureBondBreak::Cause::Energy);
            }
        }
    }

    void do_ballistic(const Load& l) {
        const auto ii = instances.find(l.instance);
        if (ii == instances.end() || !(l.a > 0.0f)) return;
        Instance& in = ii->second;
        FractureClusterId cid = in.piece_cluster[l.piece];
        if (clusters.count(l.cluster)) cid = l.cluster;
        const auto ci = clusters.find(cid);
        if (ci == clusters.end()) return;
        const FractureMaterialSpec& mat = in.asset->material;
        const u32 piece = nearest_piece(in, ci->second.c, ci->second, l.point);
        // Bullet momentum (rifle-like 850 m/s): p = 2E / v.
        const f32 dl = math::length(l.impulse);
        const Vec3 dir = dl > 1e-6f ? l.impulse * (1.0f / dl) : Vec3{0.0f, 0.0f, 0.0f};
        in.piece_impulse[piece] = in.piece_impulse[piece] + dir * (2.0f * l.a / 850.0f);
        if (mat.fracture_energy < 15.0f) {
            // Brittle (glass, ice): the impact shatters a zone around the hit.
            Load e = l;
            e.kind = Load::Kind::Projectile;
            e.cluster = cid;
            e.b = 0.35f;
            do_projectile(e);
            return;
        }
        const f64 crush = 10.0 * static_cast<f64>(mat.tensile_strength); // J/m^3 ~ crushing strength
        const f64 vol = static_cast<f64>(l.a) / crush;                     // crushed (crater) volume
        const f64 rc = std::cbrt(3.0 * vol / (2.0 * 3.14159265358979));   // hemispherical crater radius
        const f64 pvol = std::max(in.asset->pieces[piece].mass.volume, 1e-9);
        const ClusterRec& rec = ci->second;
        for (u32 bi : in.adj[piece]) {
            if (!in.intact[bi]) continue;
            if (cap_reached()) return;
            const f32 d = math::length(to_world(rec, in.asset->bonds[bi].centroid) - l.point);
            in.damage[bi] += vol / pvol;
            if (d <= rc || in.damage[bi] >= 1.0) {
                break_bond(in, bi, d <= rc ? FractureBondBreak::Cause::Energy : FractureBondBreak::Cause::Fatigue);
            }
        }
    }

    // Per-cluster momentum after the split (pieces map to their final clusters).
    void collect_impulses() {
        impulses.clear();
        std::map<FractureClusterId, FractureClusterImpulse> acc;
        for (auto& [id, in] : instances) {
            for (u32 p = 0; p < in.piece_impulse.size(); ++p) {
                const Vec3 j = in.piece_impulse[p];
                if (math::dot(j, j) <= 0.0f) continue;
                in.piece_impulse[p] = Vec3{0.0f, 0.0f, 0.0f};
                const auto ci = clusters.find(in.piece_cluster[p]);
                if (ci == clusters.end() || ci->second.c.anchored) continue;
                FractureClusterImpulse& o = acc[ci->first];
                o.cluster = ci->first;
                const Vec3 com = to_world(ci->second, ci->second.c.mass.center_of_mass);
                const Vec3 arm = to_world(ci->second, in.centers[p]) - com;
                o.linear = o.linear + j;
                o.angular = o.angular + math::cross(arm, j);
            }
        }
        for (auto& [cid, o] : acc) impulses.push_back(o);
    }

    void emit_split(FractureClusterChange ch) {
        // Fold into a not-yet-reported initial change so hosts never see transient clusters.
        for (auto& ev : changes) {
            if (ev.removed != kInvalidFractureCluster || ev.instance != ch.instance) continue;
            const auto it = std::find(ev.created.begin(), ev.created.end(), ch.removed);
            if (it == ev.created.end()) continue;
            const auto pos = ev.created.erase(it);
            ev.created.insert(pos, ch.created.begin(), ch.created.end());
            return;
        }
        changes.push_back(std::move(ch));
    }

    void resplit() {
        const std::set<FractureClusterId> todo = std::move(affected);
        affected.clear();
        for (FractureClusterId cid : todo) {
            const auto ci = clusters.find(cid);
            if (ci == clusters.end()) continue;
            const FractureCluster old = ci->second.c;
            Instance& in = instances.at(old.instance);
            auto comps = components(in, old.pieces);
            bool anchored_now = false;
            for (u32 p : old.pieces) anchored_now = anchored_now || in.anchored[p] != 0;
            if (comps.size() == 1 && anchored_now == old.anchored) continue;
            clusters.erase(ci);
            FractureClusterChange ch;
            ch.instance = old.instance;
            ch.removed = cid;
            for (auto& comp : comps) ch.created.push_back(make_cluster(in, std::move(comp), old.position, old.rotation));
            emit_split(std::move(ch));
        }
    }

    void update() {
        const auto t0 = std::chrono::steady_clock::now();
        changes = std::move(pending);
        pending.clear();
        breaks.clear();
        broken_this_update = 0;

        usize done = 0;
        while (done < loads.size() && !cap_reached()) {
            const Load& l = loads[done++];
            switch (l.kind) {
            case Load::Kind::Contact: do_contact(l); break;
            case Load::Kind::Blast: do_blast(l); break;
            case Load::Kind::Projectile: do_projectile(l); break;
            case Load::Kind::Explosion: do_explosion(l); break;
            case Load::Kind::Ballistic: do_ballistic(l); break;
            }
        }
        loads.erase(loads.begin(), loads.begin() + static_cast<std::ptrdiff_t>(done));

        for (auto& [id, in] : instances)
            if (in.support_dirty) support(in);

        resplit();
        collect_impulses();

        refresh_stats();
        stats_.bonds_broken_last_update = broken_this_update;
        stats_.last_update_ms =
            std::chrono::duration<f32, std::milli>(std::chrono::steady_clock::now() - t0).count();
    }
};

FractureSystem::FractureSystem(const Config& config) : impl_(std::make_unique<Impl>(config)) {}
FractureSystem::~FractureSystem() = default;

void FractureSystem::clear() {
    Impl& s = *impl_;
    s.instances.clear();
    s.clusters.clear();
    s.loads.clear();
    s.pending.clear();
    s.changes.clear();
    s.breaks.clear();
    s.impulses.clear();
    s.affected.clear();
    s.stats_ = {};
}

FractureInstanceId FractureSystem::add_instance(const FractureInstanceDesc& desc) {
    Impl& s = *impl_;
    if (!desc.asset || !desc.asset->validate().empty()) return kInvalidFractureInstance;
    const FractureAsset& a = *desc.asset;
    if (a.pieces.empty()) return kInvalidFractureInstance;

    Instance in;
    in.id = s.next_instance++;
    in.asset = desc.asset;
    const usize np = a.pieces.size();
    in.intact.assign(a.bonds.size(), 1);
    in.damage.assign(a.bonds.size(), 0.0);
    in.energy.assign(a.bonds.size(), 0.0);
    in.intact_count = static_cast<u32>(a.bonds.size());
    in.anchored.assign(np, 0);
    in.adj.assign(np, {});
    in.piece_cluster.assign(np, kInvalidFractureCluster);
    in.stamp.assign(np, 0);
    in.centers.resize(np);
    in.piece_kg.resize(np);
    in.piece_impulse.assign(np, Vec3{0.0f, 0.0f, 0.0f});
    for (u32 bi = 0; bi < a.bonds.size(); ++bi) {
        in.adj[a.bonds[bi].a].push_back(bi);
        in.adj[a.bonds[bi].b].push_back(bi);
    }
    const math::Mat4 rot = math::to_mat4(desc.rotation);
    {
        // Gravity in the asset frame of the (static) anchored body: rotate by the inverse rotation.
        const math::Quat qi{-desc.rotation.x, -desc.rotation.y, -desc.rotation.z, desc.rotation.w};
        const Vec3 gl = math::transform_point(math::to_mat4(qi), s.cfg.gravity);
        const f32 gn = math::length(gl);
        in.gravity_dir_local = gn > 1e-6f ? gl * (1.0f / gn) : Vec3{0.0f, -1.0f, 0.0f};
    }
    for (usize p = 0; p < np; ++p) {
        const FracturePiece& pc = a.pieces[p];
        in.centers[p] = (pc.bounds_min + pc.bounds_max) * 0.5f;
        in.piece_kg[p] = pc.mass.volume * static_cast<f64>(a.material.density);
        if (desc.anchor_to_ground) {
            f32 low = 3.4e38f;
            for (const Vec3& v : pc.vertices) low = std::min(low, (math::transform_point(rot, v) + desc.position).y);
            in.anchored[p] = low <= desc.ground_y + desc.anchor_tolerance ? 1 : 0;
        }
    }

    FractureClusterChange ch;
    ch.instance = in.id;
    std::vector<u32> all(np);
    for (u32 p = 0; p < np; ++p) all[p] = p;
    for (auto& comp : s.components(in, all))
        ch.created.push_back(s.make_cluster(in, std::move(comp), desc.position, desc.rotation));
    s.pending.push_back(std::move(ch));
    const FractureInstanceId id = in.id;
    s.instances.emplace(id, std::move(in));
    s.refresh_stats();
    return id;
}

void FractureSystem::remove_instance(FractureInstanceId id) {
    Impl& s = *impl_;
    const auto it = s.instances.find(id);
    if (it == s.instances.end()) return;
    std::erase_if(s.pending, [&](const FractureClusterChange& c) { return c.instance == id && c.removed == 0; });
    std::set<FractureClusterId> seen;
    for (FractureClusterId c : it->second.piece_cluster)
        if (c != kInvalidFractureCluster) seen.insert(c);
    for (FractureClusterId c : seen) {
        s.clusters.erase(c);
        s.affected.erase(c);
        FractureClusterChange ch;
        ch.instance = id;
        ch.removed = c;
        s.pending.push_back(std::move(ch));
    }
    std::erase_if(s.loads, [&](const Load& l) { return l.instance == id; });
    s.instances.erase(it);
    s.refresh_stats();
}

void FractureSystem::set_piece_anchored(FractureInstanceId id, u32 piece, bool anchored) {
    Impl& s = *impl_;
    const auto it = s.instances.find(id);
    if (it == s.instances.end() || piece >= it->second.anchored.size()) return;
    Instance& in = it->second;
    if ((in.anchored[piece] != 0) == anchored) return;
    in.anchored[piece] = anchored ? 1 : 0;
    in.support_dirty = true;
    s.affected.insert(in.piece_cluster[piece]);
}

void FractureSystem::set_cluster_transform(FractureClusterId cluster, const Vec3& position,
                                           const math::Quat& rotation) noexcept {
    const auto it = impl_->clusters.find(cluster);
    if (it == impl_->clusters.end()) return;
    it->second.c.position = position;
    it->second.c.rotation = rotation;
    it->second.rot = math::to_mat4(rotation);
}

void FractureSystem::apply_contact_impulse(FractureClusterId cluster, const Vec3& world_point,
                                           const Vec3& world_impulse, f32 duration_s) {
    Impl& s = *impl_;
    const auto ci = s.clusters.find(cluster);
    if (ci == s.clusters.end()) return;
    Load l;
    l.kind = Load::Kind::Contact;
    l.cluster = cluster;
    l.instance = ci->second.c.instance;
    l.piece = s.nearest_piece(s.instances.at(l.instance), ci->second.c, ci->second, world_point);
    l.point = world_point;
    l.impulse = world_impulse;
    l.a = duration_s;
    s.loads.push_back(l);
}

void FractureSystem::apply_blast(const Vec3& world_center, f32 radius, f32 peak_overpressure_pa) {
    Load l;
    l.kind = Load::Kind::Blast;
    l.point = world_center;
    l.b = radius;
    l.a = peak_overpressure_pa;
    impl_->loads.push_back(l);
}

void FractureSystem::apply_projectile(FractureClusterId cluster, const Vec3& world_point, f32 kinetic_energy_j,
                                      f32 radius) {
    Impl& s = *impl_;
    const auto ci = s.clusters.find(cluster);
    if (ci == s.clusters.end()) return;
    Load l;
    l.kind = Load::Kind::Projectile;
    l.cluster = cluster;
    l.instance = ci->second.c.instance;
    l.piece = s.nearest_piece(s.instances.at(l.instance), ci->second.c, ci->second, world_point);
    l.point = world_point;
    l.a = kinetic_energy_j;
    l.b = radius;
    s.loads.push_back(l);
}

void FractureSystem::apply_explosion(const Vec3& world_center, f32 tnt_kg) {
    Load l;
    l.kind = Load::Kind::Explosion;
    l.point = world_center;
    l.a = tnt_kg;
    impl_->loads.push_back(l);
}

void FractureSystem::apply_ballistic_impact(FractureClusterId cluster, const Vec3& world_point, const Vec3& direction,
                                            f32 kinetic_energy_j) {
    Impl& s = *impl_;
    const auto ci = s.clusters.find(cluster);
    if (ci == s.clusters.end()) return;
    Load l;
    l.kind = Load::Kind::Ballistic;
    l.cluster = cluster;
    l.instance = ci->second.c.instance;
    l.piece = s.nearest_piece(s.instances.at(l.instance), ci->second.c, ci->second, world_point);
    l.point = world_point;
    l.impulse = direction;
    l.a = kinetic_energy_j;
    s.loads.push_back(l);
}

void FractureSystem::update() { impl_->update(); }

const std::vector<FractureClusterChange>& FractureSystem::cluster_changes() const noexcept { return impl_->changes; }
const std::vector<FractureBondBreak>& FractureSystem::bond_breaks() const noexcept { return impl_->breaks; }
const std::vector<FractureClusterImpulse>& FractureSystem::cluster_impulses() const noexcept { return impl_->impulses; }

const FractureCluster* FractureSystem::cluster(FractureClusterId id) const noexcept {
    const auto it = impl_->clusters.find(id);
    return it == impl_->clusters.end() ? nullptr : &it->second.c;
}

std::vector<FractureClusterId> FractureSystem::clusters_of(FractureInstanceId id) const {
    std::vector<FractureClusterId> out;
    for (const auto& [cid, rec] : impl_->clusters)
        if (rec.c.instance == id) out.push_back(cid);
    return out;
}

FractureClusterId FractureSystem::cluster_of_piece(FractureInstanceId id, u32 piece) const noexcept {
    const auto it = impl_->instances.find(id);
    if (it == impl_->instances.end() || piece >= it->second.piece_cluster.size()) return kInvalidFractureCluster;
    return it->second.piece_cluster[piece];
}

const FractureAsset* FractureSystem::asset_of(FractureInstanceId id) const noexcept {
    const auto it = impl_->instances.find(id);
    return it == impl_->instances.end() ? nullptr : it->second.asset.get();
}

bool FractureSystem::bond_intact(FractureInstanceId id, u32 bond) const noexcept {
    const auto it = impl_->instances.find(id);
    return it != impl_->instances.end() && bond < it->second.intact.size() && it->second.intact[bond] != 0;
}

f32 FractureSystem::bond_damage(FractureInstanceId id, u32 bond) const noexcept {
    const auto it = impl_->instances.find(id);
    if (it == impl_->instances.end() || bond >= it->second.intact.size()) return 0.0f;
    const Instance& in = it->second;
    if (!in.intact[bond]) return 1.0f;
    const f64 emax = static_cast<f64>(in.asset->material.fracture_energy) * in.asset->bonds[bond].area;
    const f64 e = emax > 0.0 ? in.energy[bond] / emax : 0.0;
    return static_cast<f32>(std::clamp(std::max(in.damage[bond], e), 0.0, 1.0));
}

const FractureStats& FractureSystem::stats() const noexcept { return impl_->stats_; }
const FractureSystem::Config& FractureSystem::config() const noexcept { return impl_->cfg; }

Vec3 FractureSystem::cluster_world_com(FractureClusterId id) const noexcept {
    const auto it = impl_->clusters.find(id);
    if (it == impl_->clusters.end()) return {};
    return Impl::to_world(it->second, it->second.c.mass.center_of_mass);
}

} // namespace nova::physics
