// NOVA Fracture authoring: exact f64 Voronoi clipping of convex parts, contact bonds, .nfrac I/O.
#include "nova/physics/fracture.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>
#include <map>
#include <numeric>
#include <system_error>

namespace nova::physics {

// ================================================================================================
// Materials / box helper
// ================================================================================================

FractureMaterialSpec fracture_material(FractureMaterialPreset preset) noexcept {
    // Typical engineering values (order of magnitude): density kg/m^3, tensile strength Pa,
    // fracture energy J/m^2, fatigue threshold, friction, restitution.
    FractureMaterialSpec m;
    switch (preset) {
    case FractureMaterialPreset::Concrete: m = {2400.0f, 3.0e6f, 120.0f, 0.35f, 0.65f, 0.10f}; break;
    case FractureMaterialPreset::Brick:    m = {1900.0f, 2.0e6f, 60.0f, 0.35f, 0.70f, 0.10f}; break;
    case FractureMaterialPreset::Stone:    m = {2650.0f, 8.0e6f, 200.0f, 0.35f, 0.70f, 0.15f}; break;
    case FractureMaterialPreset::Wood:     m = {600.0f, 4.0e7f, 1.0e4f, 0.25f, 0.50f, 0.25f}; break; // along grain
    case FractureMaterialPreset::Glass:    m = {2500.0f, 4.0e7f, 8.0f, 0.90f, 0.40f, 0.20f}; break;  // brittle, no fatigue
    case FractureMaterialPreset::Ice:      m = {917.0f, 1.0e6f, 3.0f, 0.35f, 0.10f, 0.10f}; break;
    case FractureMaterialPreset::Plaster:  m = {1000.0f, 1.0e6f, 20.0f, 0.35f, 0.60f, 0.05f}; break;
    }
    return m;
}

ConvexMesh make_box_mesh(const math::Vec3& h, const math::Vec3& c) {
    ConvexMesh m;
    m.vertices.reserve(8);
    for (int k = 0; k < 8; ++k)
        m.vertices.push_back({c.x + ((k & 1) ? h.x : -h.x), c.y + ((k & 2) ? h.y : -h.y),
                              c.z + ((k & 4) ? h.z : -h.z)});
    static constexpr u32 f[12][3] = {{0, 2, 1}, {1, 2, 3}, {4, 5, 6}, {5, 7, 6}, {0, 1, 4}, {1, 5, 4},
                                     {2, 6, 3}, {3, 6, 7}, {0, 4, 2}, {2, 4, 6}, {1, 3, 5}, {3, 7, 5}};
    for (const auto& t : f) m.indices.insert(m.indices.end(), {t[0], t[1], t[2]});
    return m;
}

// ================================================================================================
// Shared helpers
// ================================================================================================
namespace {

struct D3 {
    f64 x = 0, y = 0, z = 0;
};
constexpr D3 operator+(D3 a, D3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
constexpr D3 operator-(D3 a, D3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
constexpr D3 operator*(D3 a, f64 s) { return {a.x * s, a.y * s, a.z * s}; }
constexpr D3 operator-(D3 a) { return {-a.x, -a.y, -a.z}; }
constexpr f64 dot(D3 a, D3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
constexpr D3 cross(D3 a, D3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline f64 len(D3 a) { return std::sqrt(dot(a, a)); }
inline D3 normalized(D3 a) {
    const f64 l = len(a);
    return l > 0.0 ? a * (1.0 / l) : D3{};
}
inline D3 to_d(const math::Vec3& v) { return {v.x, v.y, v.z}; }
inline math::Vec3 to_f(D3 v) {
    return {static_cast<f32>(v.x), static_cast<f32>(v.y), static_cast<f32>(v.z)};
}
inline bool finite3(const math::Vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

// Right-handed in-plane basis: e1 x e2 == n.
void make_basis(D3 n, D3& e1, D3& e2) {
    const f64 ax = std::abs(n.x), ay = std::abs(n.y), az = std::abs(n.z);
    const D3 h = (ax <= ay && ax <= az) ? D3{1, 0, 0} : (ay <= az ? D3{0, 1, 0} : D3{0, 0, 1});
    e1 = normalized(cross(h, n));
    e2 = cross(n, e1);
}

struct Rng { // SplitMix64
    u64 s;
    u64 next() {
        u64 z = (s += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }
    f64 uni() { return static_cast<f64>(next() >> 11) * (1.0 / 9007199254740992.0); }
};

// ---- convex polyhedron (f64, indexed, shared vertices) ----------------------------------------
struct Face {
    std::vector<u32> ring; // CCW seen from outside
    D3 n;                  // outward unit normal
    f64 d = 0;             // n . x == d on the face plane
    bool interior = false;
};
struct Poly {
    std::vector<D3> v;
    std::vector<Face> f;
};

f64 poly_volume(const Poly& p) {
    if (p.v.empty()) return 0.0;
    const D3 o = p.v[0];
    f64 vol = 0.0;
    for (const Face& fc : p.f)
        for (usize k = 1; k + 1 < fc.ring.size(); ++k)
            vol += dot(p.v[fc.ring[0]] - o, cross(p.v[fc.ring[k]] - o, p.v[fc.ring[k + 1]] - o));
    return vol / 6.0;
}

// Every directed edge must appear once with its reverse present.
bool closed_rings(const Poly& p) {
    std::map<std::pair<u32, u32>, int> e;
    for (const Face& fc : p.f)
        for (usize k = 0; k < fc.ring.size(); ++k) ++e[{fc.ring[k], fc.ring[(k + 1) % fc.ring.size()]}];
    for (const auto& [ab, c] : e) {
        if (c != 1) return false;
        auto it = e.find({ab.second, ab.first});
        if (it == e.end() || it->second != 1) return false;
    }
    return !e.empty();
}

enum class ClipResult { Unchanged, Clipped, Empty };

// Keeps n . x <= d. Edge intersection vertices are cached so adjacent faces share them.
ClipResult clip_poly(Poly& poly, D3 n, f64 d, f64 eps) {
    const usize nv = poly.v.size();
    std::vector<f64> s(nv);
    std::vector<i8> st(nv);
    bool any_out = false, any_in = false;
    for (usize i = 0; i < nv; ++i) {
        s[i] = dot(n, poly.v[i]) - d;
        st[i] = s[i] > eps ? 1 : (s[i] < -eps ? -1 : 0);
        any_out |= st[i] > 0;
        any_in |= st[i] < 0;
    }
    if (!any_out) return ClipResult::Unchanged;
    if (!any_in) {
        poly = {};
        return ClipResult::Empty;
    }

    Poly out;
    std::vector<i64> remap(nv, -1);
    std::map<u64, u32> cache;
    std::vector<u32> cap;
    auto keep = [&](u32 i) {
        if (remap[i] < 0) {
            remap[i] = static_cast<i64>(out.v.size());
            out.v.push_back(poly.v[i]);
        }
        return static_cast<u32>(remap[i]);
    };
    auto cut = [&](u32 a, u32 b) {
        const u32 lo = std::min(a, b), hi = std::max(a, b);
        const u64 key = (static_cast<u64>(lo) << 32) | hi;
        auto it = cache.find(key);
        if (it != cache.end()) return it->second;
        const f64 t = s[lo] / (s[lo] - s[hi]);
        out.v.push_back(poly.v[lo] + (poly.v[hi] - poly.v[lo]) * t);
        const u32 idx = static_cast<u32>(out.v.size() - 1);
        cache.emplace(key, idx);
        return idx;
    };

    for (const Face& fc : poly.f) {
        std::vector<u32> r;
        const usize m = fc.ring.size();
        for (usize k = 0; k < m; ++k) {
            const u32 a = fc.ring[k], b = fc.ring[(k + 1) % m];
            if (st[a] != 1) {
                const u32 na = keep(a);
                r.push_back(na);
                if (st[a] == 0) cap.push_back(na);
            }
            if (st[a] * st[b] == -1) {
                const u32 c = cut(a, b);
                r.push_back(c);
                cap.push_back(c);
            }
        }
        if (r.size() >= 3) out.f.push_back({std::move(r), fc.n, fc.d, fc.interior});
    }

    std::sort(cap.begin(), cap.end());
    cap.erase(std::unique(cap.begin(), cap.end()), cap.end());
    if (cap.size() < 3) {
        poly = {};
        return ClipResult::Empty;
    }
    D3 e1, e2, c{};
    make_basis(n, e1, e2);
    for (u32 i : cap) c = c + out.v[i];
    c = c * (1.0 / static_cast<f64>(cap.size()));
    std::vector<std::pair<f64, u32>> ang;
    ang.reserve(cap.size());
    for (u32 i : cap) {
        const D3 q = out.v[i] - c;
        ang.emplace_back(std::atan2(dot(q, e2), dot(q, e1)), i);
    }
    std::sort(ang.begin(), ang.end());
    Face capf;
    capf.n = n;
    capf.d = d;
    capf.interior = true;
    for (const auto& a : ang) capf.ring.push_back(a.second);
    out.f.push_back(std::move(capf));
    poly = std::move(out);
    return ClipResult::Clipped;
}

// ---- source part -> convex polyhedron ----------------------------------------------------------
struct SrcPart {
    Poly poly;
    f64 volume = 0.0;
};

bool fail(std::string& err, std::string msg) {
    err = std::move(msg);
    return false;
}

bool build_part(const ConvexMesh& m, usize idx, f64 eps, f64 scale, SrcPart& out, std::string& err) {
    const std::string tag = "part " + std::to_string(idx) + ": ";
    if (m.vertices.empty() || m.indices.empty()) return fail(err, tag + "empty mesh");
    if (m.indices.size() % 3 != 0) return fail(err, tag + "index count is not a multiple of 3");
    for (u32 i : m.indices)
        if (i >= m.vertices.size()) return fail(err, tag + "triangle index out of range");
    for (const auto& v : m.vertices)
        if (!finite3(v)) return fail(err, tag + "non-finite vertex");
    const MassProperties mp = compute_mass_properties(m.vertices, m.indices);
    if (!mp.valid()) return fail(err, tag + "mesh is not a closed outward-wound solid (open, degenerate or inside-out)");

    // Weld referenced vertices within eps (sweep over x-sorted representatives).
    const usize nv = m.vertices.size();
    std::vector<u32> order;
    {
        std::vector<char> used(nv, 0);
        for (u32 i : m.indices) used[i] = 1;
        for (u32 i = 0; i < nv; ++i)
            if (used[i]) order.push_back(i);
    }
    std::stable_sort(order.begin(), order.end(),
                     [&](u32 a, u32 b) { return m.vertices[a].x < m.vertices[b].x; });
    std::vector<D3> wv;
    std::vector<u32> weld(nv, 0);
    {
        std::vector<D3> reps; // x ascending
        for (u32 i : order) {
            const D3 p = to_d(m.vertices[i]);
            i64 found = -1;
            for (i64 k = static_cast<i64>(reps.size()) - 1; k >= 0; --k) {
                if (p.x - reps[static_cast<usize>(k)].x > eps) break;
                const D3 q = p - reps[static_cast<usize>(k)];
                if (dot(q, q) <= eps * eps) found = k;
            }
            if (found < 0) {
                found = static_cast<i64>(reps.size());
                reps.push_back(p);
            }
            weld[i] = static_cast<u32>(found);
        }
        wv = std::move(reps);
    }

    struct Tri {
        u32 a, b, c;
        D3 cr; // un-normalised normal (2 * area)
        f64 area2;
    };
    std::vector<Tri> tris;
    for (usize t = 0; t < m.indices.size(); t += 3) {
        const u32 a = weld[m.indices[t]], b = weld[m.indices[t + 1]], c = weld[m.indices[t + 2]];
        if (a == b || b == c || a == c) continue;
        const D3 cr = cross(wv[b] - wv[a], wv[c] - wv[a]);
        const f64 a2 = len(cr);
        if (a2 < 1e-12 * scale * scale) continue;
        tris.push_back({a, b, c, cr, a2});
    }
    if (tris.size() < 4) return fail(err, tag + "mesh has fewer than 4 non-degenerate triangles");

    // Convexity: every vertex on the inner side of every triangle plane.
    {
        std::vector<char> used(wv.size(), 0);
        for (const Tri& t : tris) used[t.a] = used[t.b] = used[t.c] = 1;
        for (const Tri& t : tris) {
            const D3 n = t.cr * (1.0 / t.area2);
            const f64 d = dot(n, wv[t.a]);
            for (usize v = 0; v < wv.size(); ++v)
                if (used[v] && dot(n, wv[v]) - d > eps)
                    return fail(err, tag + "mesh is not convex (vertex " + std::to_string(v) +
                                         " lies outside a face plane); pass a convex decomposition as separate parts");
        }
    }

    // Group coplanar triangles (largest first so slivers never define a plane).
    std::vector<u32> by_area(tris.size());
    std::iota(by_area.begin(), by_area.end(), 0u);
    std::stable_sort(by_area.begin(), by_area.end(), [&](u32 a, u32 b) { return tris[a].area2 > tris[b].area2; });
    struct Group {
        D3 n;
        f64 d;
        D3 nsum;
        std::vector<u32> verts;
    };
    std::vector<Group> groups;
    for (u32 ti : by_area) {
        const Tri& t = tris[ti];
        const D3 tn = t.cr * (1.0 / t.area2);
        Group* g = nullptr;
        for (Group& cand : groups) {
            if (dot(tn, cand.n) < 0.5) continue;
            if (std::abs(dot(cand.n, wv[t.a]) - cand.d) <= eps && std::abs(dot(cand.n, wv[t.b]) - cand.d) <= eps &&
                std::abs(dot(cand.n, wv[t.c]) - cand.d) <= eps) {
                g = &cand;
                break;
            }
        }
        if (!g) {
            groups.push_back({tn, dot(tn, wv[t.a]), D3{}, {}});
            g = &groups.back();
        }
        g->nsum = g->nsum + t.cr;
        for (u32 v : {t.a, t.b, t.c})
            if (std::find(g->verts.begin(), g->verts.end(), v) == g->verts.end()) g->verts.push_back(v);
    }

    Poly poly;
    std::vector<i64> pmap(wv.size(), -1);
    for (Group& g : groups) {
        const D3 n = normalized(g.nsum);
        f64 d = 0;
        for (u32 v : g.verts) d += dot(n, wv[v]);
        d /= static_cast<f64>(g.verts.size());
        D3 e1, e2;
        make_basis(n, e1, e2);
        struct P2 {
            f64 x, y;
            u32 id;
        };
        std::vector<P2> pts;
        for (u32 v : g.verts) pts.push_back({dot(wv[v], e1), dot(wv[v], e2), v});
        std::sort(pts.begin(), pts.end(), [](const P2& a, const P2& b) {
            return a.x != b.x ? a.x < b.x : (a.y != b.y ? a.y < b.y : a.id < b.id);
        });
        // Monotone chain; points within eps of a hull edge are dropped (consistent across faces).
        auto turn = [&](const P2& a, const P2& b, const P2& c) {
            const f64 cr = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
            return cr - eps * std::hypot(c.x - a.x, c.y - a.y);
        };
        std::vector<P2> hull(2 * pts.size());
        usize k = 0;
        for (usize i = 0; i < pts.size(); ++i) {
            while (k >= 2 && turn(hull[k - 2], hull[k - 1], pts[i]) <= 0) --k;
            hull[k++] = pts[i];
        }
        for (usize i = pts.size() - 1, lo = k + 1; i > 0; --i) {
            while (k >= lo && turn(hull[k - 2], hull[k - 1], pts[i - 1]) <= 0) --k;
            hull[k++] = pts[i - 1];
        }
        if (k > 1) --k;
        if (k < 3) return fail(err, tag + "degenerate face while rebuilding polyhedron");
        Face fc;
        fc.n = n;
        fc.d = d;
        for (usize i = 0; i < k; ++i) {
            const u32 v = hull[i].id;
            if (pmap[v] < 0) {
                pmap[v] = static_cast<i64>(poly.v.size());
                poly.v.push_back(wv[v]);
            }
            fc.ring.push_back(static_cast<u32>(pmap[v]));
        }
        poly.f.push_back(std::move(fc));
    }
    if (!closed_rings(poly)) return fail(err, tag + "could not rebuild a closed polyhedron (non-planar or non-convex faces)");
    out.volume = mp.volume;
    out.poly = std::move(poly);
    return true;
}

// ---- seeds -------------------------------------------------------------------------------------
struct Metric { // M = I + w g g^T
    D3 g{0, 1, 0};
    f64 w = 0.0;
    D3 apply(D3 v) const { return v + g * (w * dot(g, v)); }
    f64 dist2(D3 a, D3 b) const {
        const D3 d = a - b;
        return dot(d, apply(d));
    }
};

struct SeedCtx {
    D3 bmin, bmax;
    f64 min_sep = 0;
    const std::vector<SrcPart>* parts = nullptr;
    Rng rng{0};
    std::vector<D3> seeds;

    bool in_box(D3 p) const {
        return p.x >= bmin.x && p.x <= bmax.x && p.y >= bmin.y && p.y <= bmax.y && p.z >= bmin.z && p.z <= bmax.z;
    }
    bool separated(D3 p) const {
        const f64 s2 = min_sep * min_sep;
        for (const D3& q : seeds) {
            const D3 d = p - q;
            if (dot(d, d) < s2) return false;
        }
        return true;
    }
    bool in_part(D3 p) const {
        for (const SrcPart& sp : *parts) {
            bool in = true;
            for (const Face& f : sp.poly.f)
                if (dot(f.n, p) - f.d > 0.0) {
                    in = false;
                    break;
                }
            if (in) return true;
        }
        return false;
    }
    bool try_add(D3 p) {
        if (!in_box(p) || !separated(p)) return false;
        seeds.push_back(p);
        return true;
    }
    // Retries a sampler; prefers samples inside a part, falls back to the first valid one.
    template <class Sampler>
    void add_sampled(Sampler&& sample, int attempts = 24) {
        bool have_fb = false;
        D3 fb{};
        for (int a = 0; a < attempts; ++a) {
            const D3 p = sample();
            if (!in_box(p) || !separated(p)) continue;
            if (in_part(p)) {
                seeds.push_back(p);
                return;
            }
            if (!have_fb) {
                fb = p;
                have_fb = true;
            }
        }
        if (have_fb) seeds.push_back(fb);
    }
};

// Stratified jittered grid in the space x' = x + a (g.x) g, about `count` cells.
void add_grid_seeds(SeedCtx& c, u32 count, D3 g, f64 a) {
    if (count == 0) return;
    auto fwd = [&](D3 p) { return p + g * (a * dot(g, p)); };
    const f64 binv = (a == 0.0) ? 0.0 : (1.0 / (1.0 + a) - 1.0);
    auto inv = [&](D3 p) { return p + g * (binv * dot(g, p)); };
    D3 tmin{1e300, 1e300, 1e300}, tmax{-1e300, -1e300, -1e300};
    for (int k = 0; k < 8; ++k) {
        const D3 q = fwd({(k & 1) ? c.bmax.x : c.bmin.x, (k & 2) ? c.bmax.y : c.bmin.y, (k & 4) ? c.bmax.z : c.bmin.z});
        tmin = {std::min(tmin.x, q.x), std::min(tmin.y, q.y), std::min(tmin.z, q.z)};
        tmax = {std::max(tmax.x, q.x), std::max(tmax.y, q.y), std::max(tmax.z, q.z)};
    }
    const f64 L[3] = {tmax.x - tmin.x, tmax.y - tmin.y, tmax.z - tmin.z};
    auto dims_for = [&](f64 h, usize n[3]) {
        f64 prod = 1;
        for (int k = 0; k < 3; ++k) {
            n[k] = static_cast<usize>(std::max(1.0, std::round(L[k] / h)));
            prod *= static_cast<f64>(n[k]);
        }
        return prod;
    };
    const f64 maxL = std::max({L[0], L[1], L[2], 1e-12});
    f64 lo = maxL * 1e-6, hi = maxL * 2.0, best_h = hi, best_err = 1e300;
    for (int it = 0; it < 64; ++it) {
        const f64 mid = 0.5 * (lo + hi);
        usize n[3];
        const f64 prod = dims_for(mid, n);
        const f64 err = std::abs(prod - static_cast<f64>(count));
        if (err < best_err) {
            best_err = err;
            best_h = mid;
        }
        (prod > static_cast<f64>(count) ? lo : hi) = mid;
    }
    usize n[3];
    dims_for(best_h, n);
    const f64 cs[3] = {L[0] / static_cast<f64>(n[0]), L[1] / static_cast<f64>(n[1]), L[2] / static_cast<f64>(n[2])};
    for (usize iz = 0; iz < n[2]; ++iz)
        for (usize iy = 0; iy < n[1]; ++iy)
            for (usize ix = 0; ix < n[0]; ++ix) {
                c.add_sampled([&] {
                    const f64 jx = c.rng.uni(), jy = c.rng.uni(), jz = c.rng.uni();
                    return inv({tmin.x + (static_cast<f64>(ix) + jx) * cs[0], tmin.y + (static_cast<f64>(iy) + jy) * cs[1],
                                tmin.z + (static_cast<f64>(iz) + jz) * cs[2]});
                });
            }
}

D3 clamp_box(D3 p, D3 lo, D3 hi) {
    return {std::clamp(p.x, lo.x, hi.x), std::clamp(p.y, lo.y, hi.y), std::clamp(p.z, lo.z, hi.z)};
}

void add_clustered_seeds(SeedCtx& c, const FractureParams& p) {
    const u32 nc = static_cast<u32>(std::lround(static_cast<f64>(p.cell_count) * p.cluster_fraction));
    const D3 ip = to_d(p.impact_point);
    for (u32 i = 0; i < nc; ++i)
        c.add_sampled([&] {
            const f64 z = 2.0 * c.rng.uni() - 1.0, phi = 6.283185307179586 * c.rng.uni(), u = c.rng.uni();
            const f64 r = std::sqrt(std::max(0.0, 1.0 - z * z));
            const D3 dir{r * std::cos(phi), r * std::sin(phi), z};
            return clamp_box(ip + dir * (static_cast<f64>(p.impact_radius) * u * u), c.bmin, c.bmax);
        }, 32);
    add_grid_seeds(c, p.cell_count > nc ? p.cell_count - nc : 0, {0, 1, 0}, 0.0);
}

void add_radial_seeds(SeedCtx& c, const FractureParams& p) {
    const D3 center = clamp_box(to_d(p.impact_point), c.bmin, c.bmax);
    D3 e1, e2;
    make_basis(normalized(to_d(p.radial_normal)), e1, e2);
    c.try_add(center);
    f64 rmax = 0;
    for (int k = 0; k < 8; ++k)
        rmax = std::max(rmax, len(D3{(k & 1) ? c.bmax.x : c.bmin.x, (k & 2) ? c.bmax.y : c.bmin.y,
                                      (k & 4) ? c.bmax.z : c.bmin.z} - center));
    const f64 spokes = static_cast<f64>(p.radial_spokes);
    for (u32 k = 0; k < 48 && c.seeds.size() < 4096; ++k) {
        const f64 r = static_cast<f64>(p.impact_radius) * std::pow(1.6, static_cast<f64>(k));
        if (k >= p.radial_rings && r > rmax) break;
        const f64 phase = (k & 1) ? 0.5 : 0.0;
        for (u32 s = 0; s < p.radial_spokes && c.seeds.size() < 4096; ++s) {
            const f64 ang = 6.283185307179586 * ((static_cast<f64>(s) + phase + 0.3 * (c.rng.uni() - 0.5)) / spokes);
            const f64 rr = r * (1.0 + 0.1 * (c.rng.uni() - 0.5));
            c.try_add(center + e1 * (rr * std::cos(ang)) + e2 * (rr * std::sin(ang)));
        }
    }
}

// ---- piece construction -------------------------------------------------------------------------
struct FaceGeo {
    std::vector<D3> pts; // CCW about n
    D3 n;
    f64 d = 0;
};
struct PieceGeo {
    std::vector<FaceGeo> faces;
    D3 bmin, bmax;
};

// Closed, consistently oriented triangle mesh: every undirected edge used twice, once per direction.
bool closed_manifold(const std::vector<u32>& idx, usize nverts, std::string* why) {
    std::vector<std::array<u32, 3>> e; // lo, hi, direction
    e.reserve(idx.size());
    for (usize t = 0; t < idx.size(); t += 3)
        for (int k = 0; k < 3; ++k) {
            const u32 a = idx[t + static_cast<usize>(k)], b = idx[t + static_cast<usize>((k + 1) % 3)];
            if (a == b || a >= nverts || b >= nverts) {
                if (why) *why = "degenerate or out-of-range triangle";
                return false;
            }
            e.push_back({std::min(a, b), std::max(a, b), a < b ? 0u : 1u});
        }
    std::sort(e.begin(), e.end());
    for (usize i = 0; i < e.size(); i += 2) {
        if (i + 1 >= e.size() || e[i][0] != e[i + 1][0] || e[i][1] != e[i + 1][1] || e[i][2] == e[i + 1][2] ||
            (i + 2 < e.size() && e[i + 2][0] == e[i][0] && e[i + 2][1] == e[i][1])) {
            if (why) *why = "edge (" + std::to_string(e[i][0]) + "," + std::to_string(e[i][1]) + ") is not shared by exactly two opposite triangles";
            return false;
        }
    }
    return !e.empty();
}

bool build_piece(const Poly& poly, f64 weld_eps, f32 interior_uv_scale, FracturePiece& pc, PieceGeo& geo) {
    std::vector<D3> wv;
    std::vector<i64> remap(poly.v.size(), -1);
    const f64 w2 = weld_eps * weld_eps;
    auto get = [&](u32 i) {
        if (remap[i] >= 0) return static_cast<u32>(remap[i]);
        for (usize k = 0; k < wv.size(); ++k) {
            const D3 d = wv[k] - poly.v[i];
            if (dot(d, d) <= w2) {
                remap[i] = static_cast<i64>(k);
                return static_cast<u32>(k);
            }
        }
        wv.push_back(poly.v[i]);
        remap[i] = static_cast<i64>(wv.size() - 1);
        return static_cast<u32>(remap[i]);
    };
    struct FR {
        std::vector<u32> ring;
        const Face* f;
    };
    std::vector<FR> frs;
    for (const Face& f : poly.f) {
        std::vector<u32> r;
        for (u32 v : f.ring) {
            const u32 w = get(v);
            if (r.empty() || r.back() != w) r.push_back(w);
        }
        while (r.size() > 1 && r.front() == r.back()) r.pop_back();
        if (r.size() >= 3) frs.push_back({std::move(r), &f});
    }
    if (frs.size() < 4) return false;

    pc = FracturePiece{};
    geo = PieceGeo{};
    pc.vertices.reserve(wv.size());
    for (const D3& p : wv) pc.vertices.push_back(to_f(p));
    f64 area_all = 0, area_ext = 0;
    for (const FR& fr : frs) {
        FaceGeo fg;
        fg.n = fr.f->n;
        fg.d = fr.f->d;
        for (u32 v : fr.ring) fg.pts.push_back(wv[v]);
        D3 e1, e2;
        make_basis(fr.f->n, e1, e2);
        const math::Vec3 nf = to_f(fr.f->n);
        const math::Vec4 tan{static_cast<f32>(e1.x), static_cast<f32>(e1.y), static_cast<f32>(e1.z), 1.0f};
        const f32 uvs = fr.f->interior ? interior_uv_scale : 1.0f;
        for (usize k = 1; k + 1 < fr.ring.size(); ++k) {
            const u32 tri[3] = {fr.ring[0], fr.ring[k], fr.ring[k + 1]};
            const f64 a = 0.5 * len(cross(wv[tri[1]] - wv[tri[0]], wv[tri[2]] - wv[tri[0]]));
            area_all += a;
            if (!fr.f->interior) area_ext += a;
            pc.indices.insert(pc.indices.end(), {tri[0], tri[1], tri[2]});
            pc.triangle_interior.push_back(fr.f->interior ? 1 : 0);
            for (u32 v : tri) {
                FractureRenderVertex rv;
                rv.position = pc.vertices[v];
                rv.normal = nf;
                rv.uv = {static_cast<f32>(dot(wv[v], e1)) * uvs, static_cast<f32>(dot(wv[v], e2)) * uvs};
                rv.tangent = tan;
                rv.interior = fr.f->interior ? 1u : 0u;
                pc.render_vertices.push_back(rv);
            }
        }
        geo.faces.push_back(std::move(fg));
    }
    if (!closed_manifold(pc.indices, pc.vertices.size(), nullptr)) return false;
    pc.mass = compute_mass_properties(pc.vertices, pc.indices);
    if (!pc.mass.valid()) return false;
    pc.bounds_min = pc.bounds_max = pc.vertices[0];
    geo.bmin = geo.bmax = wv[0];
    for (usize i = 0; i < pc.vertices.size(); ++i) {
        const math::Vec3& v = pc.vertices[i];
        pc.bounds_min = {std::min(pc.bounds_min.x, v.x), std::min(pc.bounds_min.y, v.y), std::min(pc.bounds_min.z, v.z)};
        pc.bounds_max = {std::max(pc.bounds_max.x, v.x), std::max(pc.bounds_max.y, v.y), std::max(pc.bounds_max.z, v.z)};
        geo.bmin = {std::min(geo.bmin.x, wv[i].x), std::min(geo.bmin.y, wv[i].y), std::min(geo.bmin.z, wv[i].z)};
        geo.bmax = {std::max(geo.bmax.x, wv[i].x), std::max(geo.bmax.y, wv[i].y), std::max(geo.bmax.z, wv[i].z)};
    }
    pc.exterior_area = static_cast<f32>(area_ext);
    pc.total_area = static_cast<f32>(area_all);
    return true;
}

// ---- bonds ----------------------------------------------------------------------------------------
struct P2 {
    f64 x, y;
};

// Intersection of convex polygon `subj` with convex CCW polygon `clip` (Sutherland-Hodgman).
std::vector<P2> clip_polygon(std::vector<P2> subj, const std::vector<P2>& clip) {
    for (usize i = 0; i < clip.size() && !subj.empty(); ++i) {
        const P2 a = clip[i], b = clip[(i + 1) % clip.size()];
        auto side = [&](const P2& p) { return (b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x); };
        std::vector<P2> out;
        for (usize k = 0; k < subj.size(); ++k) {
            const P2 p = subj[k], q = subj[(k + 1) % subj.size()];
            const f64 sp = side(p), sq = side(q);
            if (sp >= 0) out.push_back(p);
            if ((sp > 0 && sq < 0) || (sp < 0 && sq > 0)) {
                const f64 t = sp / (sp - sq);
                out.push_back({p.x + (q.x - p.x) * t, p.y + (q.y - p.y) * t});
            }
        }
        subj = std::move(out);
    }
    return subj;
}

void compute_bonds(const std::vector<PieceGeo>& geos, f64 diag, f64 tol, std::vector<FractureBond>& bonds) {
    const usize n = geos.size();
    if (n < 2) return;
    D3 lo = geos[0].bmin, hi = geos[0].bmax;
    for (const PieceGeo& g : geos) {
        lo = {std::min(lo.x, g.bmin.x), std::min(lo.y, g.bmin.y), std::min(lo.z, g.bmin.z)};
        hi = {std::max(hi.x, g.bmax.x), std::max(hi.y, g.bmax.y), std::max(hi.z, g.bmax.z)};
    }
    const D3 ext = hi - lo;
    const int ax = (ext.x >= ext.y && ext.x >= ext.z) ? 0 : (ext.y >= ext.z ? 1 : 2);
    auto comp = [&](D3 v, int k) { return k == 0 ? v.x : (k == 1 ? v.y : v.z); };
    std::vector<u32> order(n);
    std::iota(order.begin(), order.end(), 0u);
    std::stable_sort(order.begin(), order.end(), [&](u32 a, u32 b) { return comp(geos[a].bmin, ax) < comp(geos[b].bmin, ax); });
    const f64 pad = tol;
    const f64 min_area = 1e-10 * diag * diag;

    auto overlap_area = [&](const FaceGeo& fa, const FaceGeo& fb, f64& area, D3& cen) {
        D3 e1, e2;
        make_basis(fa.n, e1, e2);
        const D3 o = fa.pts[0];
        std::vector<P2> pa, pb;
        for (const D3& p : fa.pts) pa.push_back({dot(p - o, e1), dot(p - o, e2)});
        for (usize i = fb.pts.size(); i-- > 0;) pb.push_back({dot(fb.pts[i] - o, e1), dot(fb.pts[i] - o, e2)});
        const std::vector<P2> r = clip_polygon(std::move(pb), pa);
        area = 0;
        f64 cx = 0, cy = 0;
        for (usize i = 0; i < r.size(); ++i) {
            const P2 p = r[i], q = r[(i + 1) % r.size()];
            const f64 w = p.x * q.y - q.x * p.y;
            area += w;
            cx += (p.x + q.x) * w;
            cy += (p.y + q.y) * w;
        }
        area *= 0.5;
        if (area > 0) {
            cx /= 6.0 * area;
            cy /= 6.0 * area;
        }
        cen = o + e1 * cx + e2 * cy;
    };

    for (usize oi = 0; oi < n; ++oi) {
        const u32 i = order[oi];
        const PieceGeo& gi = geos[i];
        for (usize oj = oi + 1; oj < n; ++oj) {
            const u32 j = order[oj];
            const PieceGeo& gj = geos[j];
            if (comp(gj.bmin, ax) > comp(gi.bmax, ax) + pad) break;
            if (gj.bmin.x > gi.bmax.x + pad || gj.bmax.x < gi.bmin.x - pad || gj.bmin.y > gi.bmax.y + pad ||
                gj.bmax.y < gi.bmin.y - pad || gj.bmin.z > gi.bmax.z + pad || gj.bmax.z < gi.bmin.z - pad)
                continue;
            const u32 a = std::min(i, j), b = std::max(i, j);
            const PieceGeo& ga = geos[a];
            const PieceGeo& gb = geos[b];
            f64 total = 0;
            D3 csum{}, nrm{};
            for (const FaceGeo& fa : ga.faces)
                for (const FaceGeo& fb : gb.faces) {
                    if (dot(fa.n, fb.n) >= -1.0 + 1e-6 || std::abs(fa.d + fb.d) >= tol) continue;
                    f64 area;
                    D3 cen;
                    overlap_area(fa, fb, area, cen);
                    if (area <= min_area) continue;
                    total += area;
                    csum = csum + cen * area;
                    nrm = nrm + fa.n * area;
                }
            if (total > 0) {
                FractureBond bd;
                bd.a = a;
                bd.b = b;
                bd.area = static_cast<f32>(total);
                bd.centroid = to_f(csum * (1.0 / total));
                bd.normal = to_f(normalized(nrm));
                bonds.push_back(bd);
            }
        }
    }
    std::sort(bonds.begin(), bonds.end(), [](const FractureBond& x, const FractureBond& y) {
        return x.a != y.a ? x.a < y.a : x.b < y.b;
    });
}

bool params_ok(const FractureParams& p, const FractureMaterialSpec& m, std::string& err) {
    auto fin = [](f32 v) { return std::isfinite(v); };
    if (!(m.density > 0.0f) || !fin(m.density)) return fail(err, "material density must be positive");
    if (!fin(p.min_seed_separation) || p.min_seed_separation < 0.0f || p.min_seed_separation > 0.5f)
        return fail(err, "min_seed_separation must be in [0, 0.5]");
    if (!fin(p.interior_uv_scale)) return fail(err, "interior_uv_scale must be finite");
    switch (p.pattern) {
    case FracturePattern::Uniform:
    case FracturePattern::Clustered:
    case FracturePattern::Splinter:
        if (p.cell_count < 2 || p.cell_count > 4096) return fail(err, "cell_count must be in [2, 4096]");
        break;
    default: break;
    }
    if (p.pattern == FracturePattern::Clustered) {
        if (!(p.cluster_fraction >= 0.0f && p.cluster_fraction <= 1.0f)) return fail(err, "cluster_fraction must be in [0, 1]");
        if (!(p.impact_radius > 0.0f) || !finite3(p.impact_point)) return fail(err, "invalid impact_point/impact_radius");
    }
    if (p.pattern == FracturePattern::Radial) {
        if (!(p.impact_radius > 0.0f) || !fin(p.impact_radius) || !finite3(p.impact_point)) return fail(err, "invalid impact_point/impact_radius");
        if (p.radial_rings < 1 || p.radial_spokes < 3) return fail(err, "radial pattern needs >= 1 ring and >= 3 spokes");
        if (!finite3(p.radial_normal) || len(to_d(p.radial_normal)) <= 0.0) return fail(err, "radial_normal must be non-zero");
    }
    if (p.pattern == FracturePattern::Brick) {
        if (!(p.brick_size.x > 0 && p.brick_size.y > 0 && p.brick_size.z > 0) || !finite3(p.brick_size))
            return fail(err, "brick_size must be positive");
    }
    if (p.pattern == FracturePattern::Splinter) {
        if (!finite3(p.grain_axis) || len(to_d(p.grain_axis)) <= 0.0) return fail(err, "grain_axis must be non-zero");
        if (!(p.grain_stretch >= 1.0f) || !fin(p.grain_stretch)) return fail(err, "grain_stretch must be >= 1");
    }
    return true;
}

// ---- serialization ----------------------------------------------------------------------------------
struct Writer {
    std::vector<u8> b;
    void u32_(u32 v) { for (int i = 0; i < 4; ++i) b.push_back(static_cast<u8>(v >> (8 * i))); }
    void u64_(u64 v) { for (int i = 0; i < 8; ++i) b.push_back(static_cast<u8>(v >> (8 * i))); }
    void f32_(f32 v) { u32_(std::bit_cast<u32>(v)); }
    void f64_(f64 v) { u64_(std::bit_cast<u64>(v)); }
    void v3(const math::Vec3& v) { f32_(v.x); f32_(v.y); f32_(v.z); }
};
struct Reader {
    const u8* p;
    usize n, pos = 0;
    bool ok = true;
    usize left() const { return n - pos; }
    u32 u32_() {
        if (left() < 4) { ok = false; return 0; }
        u32 v = 0;
        for (int i = 0; i < 4; ++i) v |= static_cast<u32>(p[pos + static_cast<usize>(i)]) << (8 * i);
        pos += 4;
        return v;
    }
    u64 u64_() {
        if (left() < 8) { ok = false; return 0; }
        u64 v = 0;
        for (int i = 0; i < 8; ++i) v |= static_cast<u64>(p[pos + static_cast<usize>(i)]) << (8 * i);
        pos += 8;
        return v;
    }
    f32 f32_() { return std::bit_cast<f32>(u32_()); }
    f64 f64_() { return std::bit_cast<f64>(u64_()); }
    math::Vec3 v3() { const f32 x = f32_(), y = f32_(), z = f32_(); return {x, y, z}; }
    // Element count that must fit in the remaining bytes (guards against corrupt counts).
    bool count(u64& c, usize elem) {
        c = u64_();
        if (!ok || c > left() / elem) { ok = false; return false; }
        return true;
    }
};

constexpr usize kRenderVertexBytes = 14 * 4;
constexpr usize kBondBytes = 9 * 4;

} // namespace

// ================================================================================================
// fracture()
// ================================================================================================
bool fracture(std::span<const ConvexMesh> parts, const FractureParams& params, const FractureMaterialSpec& material,
              FractureAsset& out, std::string* error) {
    std::string err;
    try {
        if (parts.empty()) { if (error) *error = "no parts"; return false; }
        if (!params_ok(params, material, err)) { if (error) *error = err; return false; }

        // Overall bounds / scale.
        D3 bmin{1e300, 1e300, 1e300}, bmax{-1e300, -1e300, -1e300};
        f64 maxabs = 0;
        for (usize pi = 0; pi < parts.size(); ++pi) {
            for (const auto& v : parts[pi].vertices) {
                if (!finite3(v)) { if (error) *error = "part " + std::to_string(pi) + ": non-finite vertex"; return false; }
                const D3 d = to_d(v);
                bmin = {std::min(bmin.x, d.x), std::min(bmin.y, d.y), std::min(bmin.z, d.z)};
                bmax = {std::max(bmax.x, d.x), std::max(bmax.y, d.y), std::max(bmax.z, d.z)};
                maxabs = std::max({maxabs, std::abs(d.x), std::abs(d.y), std::abs(d.z)});
            }
        }
        if (parts.front().vertices.empty()) { if (error) *error = "part 0: empty mesh"; return false; }
        const f64 diag = len(bmax - bmin);
        if (!(diag > 0.0)) { if (error) *error = "source has zero extent"; return false; }
        const f64 scale = diag + maxabs;
        const f64 eps_src = 2e-6 * scale;   // f32 input noise
        const f64 eps_clip = 1e-9 * diag;
        const f64 eps_weld = 1e-8 * diag;

        std::vector<SrcPart> sp(parts.size());
        f64 source_volume = 0;
        for (usize i = 0; i < parts.size(); ++i) {
            if (!build_part(parts[i], i, eps_src, scale, sp[i], err)) { if (error) *error = err; return false; }
            source_volume += sp[i].volume;
        }

        // ---- cells ---------------------------------------------------------------------------
        std::vector<FracturePiece> pieces;
        std::vector<PieceGeo> geos;
        f64 discarded = 0;
        auto emit = [&](const Poly& cell, f64 part_volume, u32 part, u32 seed) {
            const f64 vol = poly_volume(cell);
            if (cell.f.empty() || vol < 1e-12 * part_volume) { discarded += std::max(vol, 0.0); return; }
            FracturePiece pc;
            PieceGeo geo;
            if (!build_piece(cell, eps_weld, params.interior_uv_scale, pc, geo)) { discarded += vol; return; }
            pc.source_part = part;
            pc.seed_index = seed;
            pieces.push_back(std::move(pc));
            geos.push_back(std::move(geo));
        };

        if (params.pattern == FracturePattern::Brick) {
            const D3 bs = to_d(params.brick_size);
            const f64 half = 0.5 * bs.x;
            const f64 ext[3] = {bmax.x - bmin.x, bmax.y - bmin.y, bmax.z - bmin.z};
            const f64 nc = std::floor(ext[1] / bs.y) + 1, nl = std::floor(ext[2] / bs.z) + 1, nk = std::floor(ext[0] / bs.x) + 2;
            if (nc * nl * nk > 65536.0) { if (error) *error = "brick_size yields too many bricks (> 65536)"; return false; }
            u32 brick = 0;
            for (i64 c = 0; c < static_cast<i64>(nc); ++c) {
                const f64 y0 = bmin.y + static_cast<f64>(c) * bs.y, y1 = y0 + bs.y;
                const f64 off = (c & 1) ? half : 0.0;
                for (i64 l = 0; l < static_cast<i64>(nl); ++l) {
                    const f64 z0 = bmin.z + static_cast<f64>(l) * bs.z, z1 = z0 + bs.z;
                    for (i64 k = -1; k < static_cast<i64>(nk) - 1; ++k) {
                        const f64 x0 = bmin.x + off + static_cast<f64>(k) * bs.x, x1 = x0 + bs.x;
                        if (x1 <= bmin.x + eps_clip || x0 >= bmax.x - eps_clip) continue;
                        for (usize p = 0; p < sp.size(); ++p) {
                            Poly cell = sp[p].poly;
                            const struct { D3 n; f64 d; } pl[6] = {{{-1, 0, 0}, -x0}, {{1, 0, 0}, x1}, {{0, -1, 0}, -y0},
                                                                   {{0, 1, 0}, y1},   {{0, 0, -1}, -z0}, {{0, 0, 1}, z1}};
                            bool empty = false;
                            for (const auto& q : pl)
                                if (clip_poly(cell, q.n, q.d, eps_clip) == ClipResult::Empty) { empty = true; break; }
                            if (!empty) emit(cell, sp[p].volume, static_cast<u32>(p), brick);
                        }
                        ++brick;
                    }
                }
            }
        } else {
            SeedCtx sc;
            sc.bmin = bmin;
            sc.bmax = bmax;
            sc.min_sep = static_cast<f64>(params.min_seed_separation) * diag;
            sc.parts = &sp;
            sc.rng = Rng{params.seed};
            Metric metric;
            switch (params.pattern) {
            case FracturePattern::Uniform: add_grid_seeds(sc, params.cell_count, {0, 1, 0}, 0.0); break;
            case FracturePattern::Clustered: add_clustered_seeds(sc, params); break;
            case FracturePattern::Radial: add_radial_seeds(sc, params); break;
            case FracturePattern::Splinter: {
                const D3 g = normalized(to_d(params.grain_axis));
                const f64 s = static_cast<f64>(params.grain_stretch);
                metric.g = g;
                metric.w = 1.0 / (s * s) - 1.0;
                add_grid_seeds(sc, params.cell_count, g, 1.0 / s - 1.0);
                break;
            }
            default: break;
            }
            const std::vector<D3>& seeds = sc.seeds;
            if (seeds.empty()) { if (error) *error = "seed generation produced no seeds"; return false; }

            std::vector<std::pair<f64, u32>> near;
            for (usize i = 0; i < seeds.size(); ++i) {
                near.clear();
                for (usize j = 0; j < seeds.size(); ++j)
                    if (j != i) near.emplace_back(metric.dist2(seeds[i], seeds[j]), static_cast<u32>(j));
                std::sort(near.begin(), near.end());
                for (usize p = 0; p < sp.size(); ++p) {
                    Poly cell = sp[p].poly;
                    auto radius2 = [&] {
                        f64 r = 0;
                        for (const D3& v : cell.v) r = std::max(r, metric.dist2(v, seeds[i]));
                        return r;
                    };
                    f64 r2 = radius2();
                    bool empty = false;
                    for (const auto& [dj, j] : near) {
                        if (dj > 4.0 * r2 * (1.0 + 1e-12)) break;
                        const D3 nn = metric.apply(seeds[j] - seeds[i]);
                        const f64 l = len(nn);
                        if (!(l > 0.0)) continue;
                        // Bisector under M: normal M(b-a), offset (b-a).M(a+b)/2 (exactly antisymmetric in a,b).
                        const f64 d = 0.5 * dot(nn, seeds[i] + seeds[j]) / l;
                        const ClipResult cr = clip_poly(cell, nn * (1.0 / l), d, eps_clip);
                        if (cr == ClipResult::Empty) { empty = true; break; }
                        if (cr == ClipResult::Clipped) r2 = radius2();
                    }
                    if (!empty) emit(cell, sp[p].volume, static_cast<u32>(p), static_cast<u32>(i));
                }
            }
        }
        if (pieces.empty()) { if (error) *error = "fracture produced no pieces"; return false; }

        FractureAsset res;
        res.material = material;
        res.pieces = std::move(pieces);
        res.source_volume = source_volume;
        res.bounds_min = to_f(bmin);
        res.bounds_max = to_f(bmax);
        compute_bonds(geos, diag, eps_src, res.bonds);

        const std::string v = res.validate();
        if (!v.empty()) {
            if (error) *error = "fracture result failed validation: " + v +
                                " (discarded volume " + std::to_string(discarded) + " m^3)";
            return false;
        }
        out = std::move(res);
        return true;
    } catch (const std::exception& e) {
        if (error) *error = std::string("fracture failed: ") + e.what();
        return false;
    }
}

// ================================================================================================
// FractureAsset
// ================================================================================================
f64 FractureAsset::total_piece_volume() const noexcept {
    f64 v = 0;
    for (const FracturePiece& p : pieces) v += p.mass.volume;
    return v;
}

std::string FractureAsset::validate() const {
    if (version != kVersion) return "unsupported version " + std::to_string(version);
    if (!(source_volume > 0.0) || !std::isfinite(source_volume)) return "source_volume must be positive and finite";
    const f64 tv = total_piece_volume();
    if (!(std::abs(tv - source_volume) <= 1e-6 * source_volume))
        return "volume not conserved: pieces " + std::to_string(tv) + " vs source " + std::to_string(source_volume);
    for (usize i = 0; i < pieces.size(); ++i) {
        const FracturePiece& p = pieces[i];
        const std::string t = "piece " + std::to_string(i) + ": ";
        if (p.indices.empty() || p.indices.size() % 3 != 0) return t + "index count is not a positive multiple of 3";
        for (u32 ix : p.indices)
            if (ix >= p.vertices.size()) return t + "index out of range";
        for (const auto& v : p.vertices)
            if (!finite3(v)) return t + "non-finite vertex";
        std::string why;
        if (!closed_manifold(p.indices, p.vertices.size(), &why)) return t + "not a closed manifold: " + why;
        if (!p.mass.valid()) return t + "invalid mass properties";
        if (p.triangle_interior.size() != p.indices.size() / 3) return t + "triangle_interior size mismatch";
        if (p.render_vertices.size() != p.indices.size()) return t + "render_vertices size mismatch";
    }
    for (usize i = 0; i < bonds.size(); ++i) {
        const FractureBond& b = bonds[i];
        const std::string t = "bond " + std::to_string(i) + ": ";
        if (b.a >= b.b) return t + "requires a < b";
        if (b.b >= pieces.size()) return t + "piece index out of range";
        if (!(b.area > 0.0f) || !std::isfinite(b.area)) return t + "area must be positive and finite";
        if (!finite3(b.centroid) || !finite3(b.normal)) return t + "non-finite centroid or normal";
        if (i > 0) {
            const FractureBond& q = bonds[i - 1];
            if (!(q.a < b.a || (q.a == b.a && q.b < b.b))) return t + "bonds not strictly sorted by (a, b)";
        }
    }
    return {};
}

// ================================================================================================
// Save / load
// ================================================================================================
bool save_fracture_asset(const FractureAsset& a, const std::filesystem::path& path, std::string* error) {
    try {
        Writer w;
        const char magic[4] = {'N', 'F', 'R', 'C'};
        w.b.insert(w.b.end(), magic, magic + 4);
        w.u32_(a.version);
        w.f32_(a.material.density); w.f32_(a.material.tensile_strength); w.f32_(a.material.fracture_energy);
        w.f32_(a.material.fatigue_threshold); w.f32_(a.material.friction); w.f32_(a.material.restitution);
        w.f64_(a.source_volume);
        w.v3(a.bounds_min); w.v3(a.bounds_max);
        w.u64_(a.pieces.size());
        for (const FracturePiece& p : a.pieces) {
            w.u64_(p.vertices.size());
            for (const auto& v : p.vertices) w.v3(v);
            w.u64_(p.indices.size());
            for (u32 i : p.indices) w.u32_(i);
            w.u64_(p.triangle_interior.size());
            w.b.insert(w.b.end(), p.triangle_interior.begin(), p.triangle_interior.end());
            w.u64_(p.render_vertices.size());
            for (const auto& r : p.render_vertices) {
                w.v3(r.position); w.v3(r.normal); w.f32_(r.uv.x); w.f32_(r.uv.y);
                w.f32_(r.tangent.x); w.f32_(r.tangent.y); w.f32_(r.tangent.z); w.f32_(r.tangent.w);
                w.u32_(r.interior);
            }
            w.f64_(p.mass.volume); w.v3(p.mass.center_of_mass);
            for (f64 x : p.mass.inertia) w.f64_(x);
            w.v3(p.mass.principal_moments);
            w.f32_(p.mass.principal_rotation.x); w.f32_(p.mass.principal_rotation.y);
            w.f32_(p.mass.principal_rotation.z); w.f32_(p.mass.principal_rotation.w);
            w.v3(p.bounds_min); w.v3(p.bounds_max);
            w.f32_(p.exterior_area); w.f32_(p.total_area);
            w.u32_(p.source_part); w.u32_(p.seed_index);
        }
        w.u64_(a.bonds.size());
        for (const FractureBond& b : a.bonds) {
            w.u32_(b.a); w.u32_(b.b); w.f32_(b.area); w.v3(b.centroid); w.v3(b.normal);
        }

        std::filesystem::path tmp = path;
        tmp += ".tmp";
        {
            std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
            if (!f) { if (error) *error = "cannot open " + tmp.string(); return false; }
            f.write(reinterpret_cast<const char*>(w.b.data()), static_cast<std::streamsize>(w.b.size()));
            f.flush();
            if (!f) {
                if (error) *error = "write failed: " + tmp.string();
                std::error_code ec;
                std::filesystem::remove(tmp, ec);
                return false;
            }
        }
        std::error_code ec;
        std::filesystem::rename(tmp, path, ec);
        if (ec) {
            if (error) *error = "rename failed: " + ec.message();
            std::filesystem::remove(tmp, ec);
            return false;
        }
        return true;
    } catch (const std::exception& e) {
        if (error) *error = std::string("save failed: ") + e.what();
        return false;
    }
}

bool load_fracture_asset(FractureAsset& asset, const std::filesystem::path& path, std::string* error) {
    auto bad = [&](const std::string& m) { if (error) *error = m; return false; };
    try {
        std::ifstream f(path, std::ios::binary | std::ios::ate);
        if (!f) return bad("cannot open " + path.string());
        const std::streamoff sz = f.tellg();
        if (sz < 0) return bad("cannot size " + path.string());
        std::vector<u8> buf(static_cast<usize>(sz));
        f.seekg(0);
        if (!buf.empty() && !f.read(reinterpret_cast<char*>(buf.data()), sz)) return bad("read failed");

        Reader r{buf.data(), buf.size()};
        if (buf.size() < 8 || std::memcmp(buf.data(), "NFRC", 4) != 0) return bad("bad magic (not an .nfrac file)");
        r.pos = 4;
        FractureAsset a;
        a.version = r.u32_();
        if (a.version != FractureAsset::kVersion) return bad("unsupported version " + std::to_string(a.version));
        a.material.density = r.f32_(); a.material.tensile_strength = r.f32_(); a.material.fracture_energy = r.f32_();
        a.material.fatigue_threshold = r.f32_(); a.material.friction = r.f32_(); a.material.restitution = r.f32_();
        a.source_volume = r.f64_();
        a.bounds_min = r.v3(); a.bounds_max = r.v3();
        u64 np;
        if (!r.count(np, 192)) return bad("truncated or corrupt file (piece count)");
        a.pieces.resize(static_cast<usize>(np));
        for (FracturePiece& p : a.pieces) {
            u64 c;
            if (!r.count(c, 12)) return bad("truncated or corrupt file (vertices)");
            p.vertices.resize(static_cast<usize>(c));
            for (auto& v : p.vertices) v = r.v3();
            if (!r.count(c, 4)) return bad("truncated or corrupt file (indices)");
            p.indices.resize(static_cast<usize>(c));
            for (u32& i : p.indices) i = r.u32_();
            if (!r.count(c, 1)) return bad("truncated or corrupt file (triangle flags)");
            p.triangle_interior.assign(buf.begin() + static_cast<std::ptrdiff_t>(r.pos),
                                       buf.begin() + static_cast<std::ptrdiff_t>(r.pos + c));
            r.pos += static_cast<usize>(c);
            if (!r.count(c, kRenderVertexBytes)) return bad("truncated or corrupt file (render vertices)");
            p.render_vertices.resize(static_cast<usize>(c));
            for (auto& rv : p.render_vertices) {
                rv.position = r.v3(); rv.normal = r.v3();
                rv.uv.x = r.f32_(); rv.uv.y = r.f32_();
                rv.tangent.x = r.f32_(); rv.tangent.y = r.f32_(); rv.tangent.z = r.f32_(); rv.tangent.w = r.f32_();
                rv.interior = r.u32_();
            }
            p.mass.volume = r.f64_(); p.mass.center_of_mass = r.v3();
            for (f64& x : p.mass.inertia) x = r.f64_();
            p.mass.principal_moments = r.v3();
            p.mass.principal_rotation.x = r.f32_(); p.mass.principal_rotation.y = r.f32_();
            p.mass.principal_rotation.z = r.f32_(); p.mass.principal_rotation.w = r.f32_();
            p.bounds_min = r.v3(); p.bounds_max = r.v3();
            p.exterior_area = r.f32_(); p.total_area = r.f32_();
            p.source_part = r.u32_(); p.seed_index = r.u32_();
            if (!r.ok) return bad("truncated file (piece data)");
        }
        u64 nb;
        if (!r.count(nb, kBondBytes)) return bad("truncated or corrupt file (bond count)");
        a.bonds.resize(static_cast<usize>(nb));
        for (FractureBond& b : a.bonds) {
            b.a = r.u32_(); b.b = r.u32_(); b.area = r.f32_(); b.centroid = r.v3(); b.normal = r.v3();
        }
        if (!r.ok) return bad("truncated file (bonds)");
        if (r.pos != buf.size()) return bad("trailing bytes after asset data");
        const std::string v = a.validate();
        if (!v.empty()) return bad("invalid asset: " + v);
        asset = std::move(a);
        return true;
    } catch (const std::exception& e) {
        return bad(std::string("load failed: ") + e.what());
    }
}

} // namespace nova::physics
