#include "nova/renderer/retopo.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace nova::renderer {

namespace {

using math::Vec2;
using math::Vec3;

constexpr f32 kFar = 1.0e30f;

[[nodiscard]] Vec3 safe_normalize(const Vec3& v) noexcept {
    const f32 len = math::length(v);
    return (len > 1e-12f) ? v * (1.0f / len) : Vec3{0.0f, 1.0f, 0.0f};
}

[[nodiscard]] f32 clampf(f32 v, f32 lo, f32 hi) noexcept {
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

// ---------------------------------------------------------------------------
// Closest point on a triangle (Ericson, Real-Time Collision Detection).
// ---------------------------------------------------------------------------
[[nodiscard]] f32 closest_point_triangle_d2(const Vec3& p, const Vec3& a, const Vec3& b,
                                            const Vec3& c, Vec3& out) noexcept {
    const Vec3 ab = b - a;
    const Vec3 ac = c - a;
    const Vec3 ap = p - a;
    const f32 d1 = math::dot(ab, ap);
    const f32 d2 = math::dot(ac, ap);
    if (d1 <= 0.0f && d2 <= 0.0f) {
        out = a;
    } else {
        const Vec3 bp = p - b;
        const f32 d3 = math::dot(ab, bp);
        const f32 d4 = math::dot(ac, bp);
        if (d3 >= 0.0f && d4 <= d3) {
            out = b;
        } else {
            const f32 vc = d1 * d4 - d3 * d2;
            if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) {
                out = a + ab * (d1 / (d1 - d3));
            } else {
                const Vec3 cp = p - c;
                const f32 d5 = math::dot(ab, cp);
                const f32 d6 = math::dot(ac, cp);
                if (d6 >= 0.0f && d5 <= d6) {
                    out = c;
                } else {
                    const f32 vb = d5 * d2 - d1 * d6;
                    if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) {
                        out = a + ac * (d2 / (d2 - d6));
                    } else {
                        const f32 va = d3 * d6 - d5 * d4;
                        if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f) {
                            out = b + (c - b) * ((d4 - d3) / ((d4 - d3) + (d5 - d6)));
                        } else {
                            const f32 denom = 1.0f / (va + vb + vc);
                            const f32 v = vb * denom;
                            const f32 w = vc * denom;
                            out = a + ab * v + ac * w;
                        }
                    }
                }
            }
        }
    }
    const Vec3 d = p - out;
    return math::dot(d, d);
}

// ---------------------------------------------------------------------------
// Triangle soup + BVH
// ---------------------------------------------------------------------------
struct TriangleSoup {
    std::vector<Vec3> a, b, c;
    std::vector<Vec3> normal;
    std::vector<u32> src_tri;

    void build(const MeshData& mesh, const std::vector<u32>* slots) {
        a.clear();
        b.clear();
        c.clear();
        normal.clear();
        src_tri.clear();
        const usize tri_count = mesh.indices.size() / 3u;
        a.reserve(tri_count);
        b.reserve(tri_count);
        c.reserve(tri_count);
        normal.reserve(tri_count);
        src_tri.reserve(tri_count);
        for (usize t = 0; t < tri_count; ++t) {
            const u32 i0 = mesh.indices[t * 3 + 0];
            const u32 i1 = mesh.indices[t * 3 + 1];
            const u32 i2 = mesh.indices[t * 3 + 2];
            if (i0 >= mesh.vertices.size() || i1 >= mesh.vertices.size() ||
                i2 >= mesh.vertices.size()) {
                continue;
            }
            const Vec3 p0 = mesh.vertices[i0].position;
            const Vec3 p1 = mesh.vertices[i1].position;
            const Vec3 p2 = mesh.vertices[i2].position;
            const Vec3 n = math::cross(p1 - p0, p2 - p0);
            const f32 len = math::length(n);
            if (len < 1e-12f) continue;
            a.push_back(p0);
            b.push_back(p1);
            c.push_back(p2);
            normal.push_back(n * (1.0f / len));
            src_tri.push_back(static_cast<u32>(t));
        }
        (void)slots;
    }

    [[nodiscard]] bool empty() const noexcept { return a.empty(); }
    [[nodiscard]] usize size() const noexcept { return a.size(); }

    [[nodiscard]] f32 surface_area() const noexcept {
        f32 area = 0.0f;
        for (usize i = 0; i < a.size(); ++i) {
            area += 0.5f * math::length(math::cross(b[i] - a[i], c[i] - a[i]));
        }
        return area;
    }
};

struct ClosestPoint {
    f32 d2 = kFar;
    Vec3 p{};
    Vec3 n{0.0f, 1.0f, 0.0f};
    u32 tri = 0;
};

struct BvhNode {
    Vec3 lo{};
    Vec3 hi{};
    u32 first = 0;
    u32 count = 0;
    i32 left = -1;
    i32 right = -1;
};

class TriangleBvh {
public:
    void build(const TriangleSoup& soup) {
        soup_ = &soup;
        nodes_.clear();
        order_.resize(soup.size());
        for (usize i = 0; i < order_.size(); ++i) order_[i] = static_cast<u32>(i);
        if (!order_.empty()) {
            nodes_.reserve(order_.size() * 2);
            (void)build_node(0, static_cast<u32>(order_.size()));
        }
    }

    [[nodiscard]] ClosestPoint closest(const Vec3& p) const {
        ClosestPoint best;
        if (!soup_ || nodes_.empty()) return best;
        std::array<i32, 128> stack{};
        usize sp = 0;
        stack[sp++] = 0;
        while (sp > 0) {
            const BvhNode& node = nodes_[static_cast<usize>(stack[--sp])];
            if (box_dist2(node, p) >= best.d2) continue;
            if (node.left < 0) {
                for (u32 k = 0; k < node.count; ++k) {
                    const u32 t = order_[node.first + k];
                    Vec3 q{};
                    const f32 d2 = closest_point_triangle_d2(p, soup_->a[t], soup_->b[t],
                                                             soup_->c[t], q);
                    if (d2 < best.d2) {
                        best.d2 = d2;
                        best.p = q;
                        best.n = soup_->normal[t];
                        best.tri = t;
                    }
                }
            } else {
                const f32 dl = box_dist2(nodes_[static_cast<usize>(node.left)], p);
                const f32 dr = box_dist2(nodes_[static_cast<usize>(node.right)], p);
                // Push the farther child first so the nearer one is processed next.
                if (dl < dr) {
                    stack[sp++] = node.right;
                    stack[sp++] = node.left;
                } else {
                    stack[sp++] = node.left;
                    stack[sp++] = node.right;
                }
            }
        }
        return best;
    }

private:
    [[nodiscard]] static f32 box_dist2(const BvhNode& n, const Vec3& p) noexcept {
        const f32 dx = (p.x < n.lo.x) ? (n.lo.x - p.x) : ((p.x > n.hi.x) ? (p.x - n.hi.x) : 0.0f);
        const f32 dy = (p.y < n.lo.y) ? (n.lo.y - p.y) : ((p.y > n.hi.y) ? (p.y - n.hi.y) : 0.0f);
        const f32 dz = (p.z < n.lo.z) ? (n.lo.z - p.z) : ((p.z > n.hi.z) ? (p.z - n.hi.z) : 0.0f);
        return dx * dx + dy * dy + dz * dz;
    }

    i32 build_node(u32 first, u32 count) {
        BvhNode node;
        node.lo = Vec3{kFar, kFar, kFar};
        node.hi = Vec3{-kFar, -kFar, -kFar};
        for (u32 i = 0; i < count; ++i) {
            const u32 t = order_[first + i];
            const Vec3* pts[3] = {&soup_->a[t], &soup_->b[t], &soup_->c[t]};
            for (const Vec3* p : pts) {
                node.lo.x = std::min(node.lo.x, p->x);
                node.lo.y = std::min(node.lo.y, p->y);
                node.lo.z = std::min(node.lo.z, p->z);
                node.hi.x = std::max(node.hi.x, p->x);
                node.hi.y = std::max(node.hi.y, p->y);
                node.hi.z = std::max(node.hi.z, p->z);
            }
        }
        const i32 index = static_cast<i32>(nodes_.size());
        nodes_.push_back(node);
        if (count <= 4) {
            nodes_[static_cast<usize>(index)].first = first;
            nodes_[static_cast<usize>(index)].count = count;
            return index;
        }
        const Vec3 extent = node.hi - node.lo;
        int axis = 0;
        if (extent.y > extent.x) axis = 1;
        if ((axis == 0 ? extent.x : extent.y) < extent.z) axis = 2;
        const auto centroid_axis = [&](u32 t) -> f32 {
            const Vec3 cen = (soup_->a[t] + soup_->b[t] + soup_->c[t]) * (1.0f / 3.0f);
            return axis == 0 ? cen.x : (axis == 1 ? cen.y : cen.z);
        };
        const u32 mid = first + count / 2;
        std::nth_element(order_.begin() + first, order_.begin() + mid,
                         order_.begin() + first + count,
                         [&](u32 l, u32 r) { return centroid_axis(l) < centroid_axis(r); });
        nodes_[static_cast<usize>(index)].count = 0;
        nodes_[static_cast<usize>(index)].left = build_node(first, mid - first);
        nodes_[static_cast<usize>(index)].right = build_node(mid, first + count - mid);
        return index;
    }

    const TriangleSoup* soup_ = nullptr;
    std::vector<u32> order_;
    std::vector<BvhNode> nodes_;
};

// ---------------------------------------------------------------------------
// Signed distance field
// ---------------------------------------------------------------------------
struct SdfGrid {
    u32 nx = 0, ny = 0, nz = 0;
    Vec3 origin{};
    f32 cell = 1.0f;
    f32 band = 1.0f;
    std::vector<f32> dist;
    std::vector<f32> sdf;
    std::vector<i8> sign;

    [[nodiscard]] u32 idx(u32 i, u32 j, u32 k) const noexcept {
        return (k * (ny + 1) + j) * (nx + 1) + i;
    }
    [[nodiscard]] Vec3 pos(u32 i, u32 j, u32 k) const noexcept {
        return {origin.x + static_cast<f32>(i) * cell,
                origin.y + static_cast<f32>(j) * cell,
                origin.z + static_cast<f32>(k) * cell};
    }
    [[nodiscard]] usize corner_count() const noexcept {
        return static_cast<usize>(nx + 1) * (ny + 1) * (nz + 1);
    }
};

[[nodiscard]] f32 aabb_dist2(const Vec3& p, const Vec3& lo, const Vec3& hi) noexcept {
    const f32 dx = (p.x < lo.x) ? (lo.x - p.x) : ((p.x > hi.x) ? (p.x - hi.x) : 0.0f);
    const f32 dy = (p.y < lo.y) ? (lo.y - p.y) : ((p.y > hi.y) ? (p.y - hi.y) : 0.0f);
    const f32 dz = (p.z < lo.z) ? (lo.z - p.z) : ((p.z > hi.z) ? (p.z - hi.z) : 0.0f);
    return dx * dx + dy * dy + dz * dz;
}

[[nodiscard]] bool build_sdf(const TriangleSoup& soup, f32 cell, u32 max_resolution,
                             SdfGrid& g) {
    Vec3 lo{kFar, kFar, kFar};
    Vec3 hi{-kFar, -kFar, -kFar};
    for (usize i = 0; i < soup.size(); ++i) {
        for (const Vec3& p : {soup.a[i], soup.b[i], soup.c[i]}) {
            lo.x = std::min(lo.x, p.x);
            lo.y = std::min(lo.y, p.y);
            lo.z = std::min(lo.z, p.z);
            hi.x = std::max(hi.x, p.x);
            hi.y = std::max(hi.y, p.y);
            hi.z = std::max(hi.z, p.z);
        }
    }
    const Vec3 size = hi - lo;
    const f32 longest = std::max({size.x, size.y, size.z, 1e-5f});
    if (!(cell > 0.0f)) cell = longest / static_cast<f32>(std::max(max_resolution, 8u));
    cell = std::max(cell, longest / 512.0f);

    const f32 pad = cell * 1.5f;
    g.origin = lo - Vec3{pad, pad, pad};
    g.cell = cell;
    g.band = cell * 1.5f;

    const u32 res = static_cast<u32>(std::clamp<f32>(std::ceil(longest / cell), 8.0f,
                                                    static_cast<f32>(std::max(max_resolution, 8u))));
    g.cell = longest / static_cast<f32>(res);
    g.band = g.cell * 1.5f;
    g.nx = static_cast<u32>(std::ceil(size.x / g.cell)) + 3u;
    g.ny = static_cast<u32>(std::ceil(size.y / g.cell)) + 3u;
    g.nz = static_cast<u32>(std::ceil(size.z / g.cell)) + 3u;

    // Hard memory cap: ~14M corners (dist + sdf + sign = 9 bytes each).
    while (static_cast<u64>(g.nx + 1) * (g.ny + 1) * (g.nz + 1) > 14'000'000ull) {
        g.cell *= 1.15f;
        g.band = g.cell * 1.5f;
        g.nx = static_cast<u32>(std::ceil(size.x / g.cell)) + 3u;
        g.ny = static_cast<u32>(std::ceil(size.y / g.cell)) + 3u;
        g.nz = static_cast<u32>(std::ceil(size.z / g.cell)) + 3u;
    }

    const usize corners = g.corner_count();
    g.dist.assign(corners, kFar);
    g.sdf.assign(corners, 0.0f);
    g.sign.assign(corners, 0);

    const f32 band2 = g.band * g.band;
    for (usize t = 0; t < soup.size(); ++t) {
        const Vec3& ta = soup.a[t];
        const Vec3& tb = soup.b[t];
        const Vec3& tc = soup.c[t];
        const Vec3& tn = soup.normal[t];
        Vec3 tlo{std::min({ta.x, tb.x, tc.x}), std::min({ta.y, tb.y, tc.y}),
                 std::min({ta.z, tb.z, tc.z})};
        Vec3 thi{std::max({ta.x, tb.x, tc.x}), std::max({ta.y, tb.y, tc.y}),
                 std::max({ta.z, tb.z, tc.z})};
        const auto axis_range = [&](f32 a, f32 b, f32 origin, u32 n) {
            i32 i0 = static_cast<i32>(std::floor((a - origin) / g.cell)) - 1;
            i32 i1 = static_cast<i32>(std::ceil((b - origin) / g.cell)) + 1;
            i0 = std::clamp(i0, 0, static_cast<i32>(n));
            i1 = std::clamp(i1, 0, static_cast<i32>(n));
            return std::pair<i32, i32>{i0, i1};
        };
        const auto rx = axis_range(tlo.x, thi.x, g.origin.x, g.nx);
        const auto ry = axis_range(tlo.y, thi.y, g.origin.y, g.ny);
        const auto rz = axis_range(tlo.z, thi.z, g.origin.z, g.nz);
        for (i32 k = rz.first; k <= rz.second; ++k) {
            for (i32 j = ry.first; j <= ry.second; ++j) {
                for (i32 i = rx.first; i <= rx.second; ++i) {
                    const Vec3 p = g.pos(static_cast<u32>(i), static_cast<u32>(j),
                                         static_cast<u32>(k));
                    if (aabb_dist2(p, tlo, thi) > band2) continue;
                    Vec3 q{};
                    const f32 d2 = closest_point_triangle_d2(p, ta, tb, tc, q);
                    const u32 id = g.idx(static_cast<u32>(i), static_cast<u32>(j),
                                         static_cast<u32>(k));
                    if (d2 < g.dist[id] * g.dist[id]) {
                        g.dist[id] = std::sqrt(d2);
                        g.sign[id] = (math::dot(p - q, tn) >= 0.0f) ? 1 : -1;
                    }
                }
            }
        }
    }

    std::vector<u32> queue;
    queue.reserve(corners / 8 + 16);
    for (usize i = 0; i < corners; ++i) {
        if (g.sign[i] != 0) queue.push_back(static_cast<u32>(i));
    }
    if (queue.empty()) return false;

    const u32 sx = g.nx + 1;
    const u32 sy = g.ny + 1;
    const u32 sz = g.nz + 1;
    for (usize head = 0; head < queue.size(); ++head) {
        const u32 id = queue[head];
        const u32 i = id % sx;
        const u32 j = (id / sx) % sy;
        const u32 k = id / (sx * sy);
        const i8 s = g.sign[id];
        const auto visit = [&](u32 ni, u32 nj, u32 nk) {
            const u32 nid = g.idx(ni, nj, nk);
            if (g.sign[nid] == 0) {
                g.sign[nid] = s;
                queue.push_back(nid);
            }
        };
        if (i > 0) visit(i - 1, j, k);
        if (i + 1 < sx) visit(i + 1, j, k);
        if (j > 0) visit(i, j - 1, k);
        if (j + 1 < sy) visit(i, j + 1, k);
        if (k > 0) visit(i, j, k - 1);
        if (k + 1 < sz) visit(i, j, k + 1);
    }

    for (usize i = 0; i < corners; ++i) {
        if (g.sign[i] == 0) g.sign[i] = 1;
        const f32 d = (g.dist[i] < kFar * 0.5f) ? std::max(g.dist[i], 1e-5f) : g.band;
        g.sdf[i] = static_cast<f32>(g.sign[i]) * d;
    }
    return true;
}

[[nodiscard]] Vec3 grid_gradient(const SdfGrid& g, u32 i, u32 j, u32 k) noexcept {
    const u32 im = (i > 0) ? i - 1 : i;
    const u32 ip = (i < g.nx) ? i + 1 : i;
    const u32 jm = (j > 0) ? j - 1 : j;
    const u32 jp = (j < g.ny) ? j + 1 : j;
    const u32 km = (k > 0) ? k - 1 : k;
    const u32 kp = (k < g.nz) ? k + 1 : k;
    const f32 gx = g.sdf[g.idx(ip, j, k)] - g.sdf[g.idx(im, j, k)];
    const f32 gy = g.sdf[g.idx(i, jp, k)] - g.sdf[g.idx(i, jm, k)];
    const f32 gz = g.sdf[g.idx(i, j, kp)] - g.sdf[g.idx(i, j, km)];
    return {gx, gy, gz};
}

// ---------------------------------------------------------------------------
// QEF (dual contouring vertex placement)
// ---------------------------------------------------------------------------
void jacobi_eigen(double a[3][3], double v[3][3], double d[3]) {
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) v[i][j] = (i == j) ? 1.0 : 0.0;
    }
    for (int sweep = 0; sweep < 32; ++sweep) {
        const double off = std::abs(a[0][1]) + std::abs(a[0][2]) + std::abs(a[1][2]);
        if (off < 1e-16) break;
        for (int p = 0; p < 3; ++p) {
            const int q = (p + 1) % 3;
            if (std::abs(a[p][q]) < 1e-18) continue;
            const double theta = (a[q][q] - a[p][p]) / (2.0 * a[p][q]);
            const double t = (theta >= 0.0 ? 1.0 : -1.0) /
                             (std::abs(theta) + std::sqrt(theta * theta + 1.0));
            const double c = 1.0 / std::sqrt(t * t + 1.0);
            const double s = t * c;
            const double app = a[p][p];
            const double aqq = a[q][q];
            const double apq = a[p][q];
            a[p][p] = app - t * apq;
            a[q][q] = aqq + t * apq;
            a[p][q] = a[q][p] = 0.0;
            for (int r = 0; r < 3; ++r) {
                if (r == p || r == q) continue;
                const double arp = a[r][p];
                const double arq = a[r][q];
                a[r][p] = a[p][r] = c * arp - s * arq;
                a[r][q] = a[q][r] = s * arp + c * arq;
            }
            for (int r = 0; r < 3; ++r) {
                const double vrp = v[r][p];
                const double vrq = v[r][q];
                v[r][p] = c * vrp - s * vrq;
                v[r][q] = s * vrp + c * vrq;
            }
        }
    }
    d[0] = a[0][0];
    d[1] = a[1][1];
    d[2] = a[2][2];
}

[[nodiscard]] Vec3 solve_qef(const std::vector<Vec3>& pts, const std::vector<Vec3>& normals,
                             const Vec3& mass, bool preserve_sharp) {
    double a[3][3] = {{0.0, 0.0, 0.0}, {0.0, 0.0, 0.0}, {0.0, 0.0, 0.0}};
    double b[3] = {0.0, 0.0, 0.0};
    for (usize i = 0; i < pts.size(); ++i) {
        const Vec3 n = normals[i];
        if (math::dot(n, n) < 1e-12f) continue;
        const double nx = n.x, ny = n.y, nz = n.z;
        a[0][0] += nx * nx;
        a[0][1] += nx * ny;
        a[0][2] += nx * nz;
        a[1][1] += ny * ny;
        a[1][2] += ny * nz;
        a[2][2] += nz * nz;
        const double dp = nx * pts[i].x + ny * pts[i].y + nz * pts[i].z;
        b[0] += nx * dp;
        b[1] += ny * dp;
        b[2] += nz * dp;
    }
    a[1][0] = a[0][1];
    a[2][0] = a[0][2];
    a[2][1] = a[1][2];

    double v[3][3];
    double d[3];
    jacobi_eigen(a, v, d);
    const double dmax = std::max({d[0], d[1], d[2]});
    if (dmax < 1e-12) return mass;
    const double eps = preserve_sharp ? 1e-4 : 0.10;
    Vec3 x{0.0f, 0.0f, 0.0f};
    for (int i = 0; i < 3; ++i) {
        const double di = (d[i] < dmax * eps) ? dmax * eps : d[i];
        const double vi[3] = {v[0][i], v[1][i], v[2][i]};
        const double coeff = (vi[0] * b[0] + vi[1] * b[1] + vi[2] * b[2]) / di;
        x.x += static_cast<f32>(coeff * vi[0]);
        x.y += static_cast<f32>(coeff * vi[1]);
        x.z += static_cast<f32>(coeff * vi[2]);
    }
    return x;
}

// ---------------------------------------------------------------------------
// Mesh helpers
// ---------------------------------------------------------------------------
[[nodiscard]] Vec3 face_newell_normal(const std::vector<Vec3>& verts,
                                      const std::vector<u32>& face) {
    Vec3 n{0.0f, 0.0f, 0.0f};
    const usize count = face.size();
    for (usize i = 0; i < count; ++i) {
        const Vec3& p0 = verts[face[i]];
        const Vec3& p1 = verts[face[(i + 1) % count]];
        n.x += (p0.y - p1.y) * (p0.z + p1.z);
        n.y += (p0.z - p1.z) * (p0.x + p1.x);
        n.z += (p0.x - p1.x) * (p0.y + p1.y);
    }
    return n;
}

[[nodiscard]] Vec3 face_centroid(const std::vector<Vec3>& verts, const std::vector<u32>& face) {
    Vec3 c{0.0f, 0.0f, 0.0f};
    for (u32 v : face) c += verts[v];
    const f32 inv = 1.0f / static_cast<f32>(std::max<usize>(face.size(), 1));
    return c * inv;
}

[[nodiscard]] std::vector<Vec3> compute_vertex_normals(const std::vector<Vec3>& verts,
                                                       const std::vector<std::vector<u32>>& faces) {
    std::vector<Vec3> normals(verts.size(), Vec3{0.0f, 0.0f, 0.0f});
    for (const auto& f : faces) {
        if (f.size() < 3) continue;
        const Vec3 n = face_newell_normal(verts, f);
        for (u32 v : f) {
            if (v < normals.size()) normals[v] += n;
        }
    }
    for (Vec3& n : normals) n = safe_normalize(n);
    return normals;
}

[[nodiscard]] f32 poly_area(const std::vector<Vec3>& verts, const std::vector<u32>& face) {
    return 0.5f * math::length(face_newell_normal(verts, face));
}

// ---------------------------------------------------------------------------
// Adaptive planar dissolve (curvature-aware polygon size)
// ---------------------------------------------------------------------------
[[nodiscard]] u64 edge_key(u32 a, u32 b) noexcept {
    const u32 lo = std::min(a, b);
    const u32 hi = std::max(a, b);
    return (static_cast<u64>(lo) << 32) | static_cast<u64>(hi);
}

[[nodiscard]] bool merge_faces(const std::vector<Vec3>& verts, const std::vector<u32>& fa,
                               const std::vector<u32>& fb, f32 cell, f32 planarity_tol,
                               std::vector<u32>& out) {
    if (fa.size() < 3 || fb.size() < 3) return false;
    // Find the shared edge: fa must contain a->b and fb must contain b->a.
    i32 ua = -1;
    i32 va = -1;
    for (usize i = 0; i < fa.size(); ++i) {
        const u32 u = fa[i];
        const u32 v = fa[(i + 1) % fa.size()];
        bool in_b_reversed = false;
        for (usize j = 0; j < fb.size(); ++j) {
            if (fb[j] == v && fb[(j + 1) % fb.size()] == u) {
                in_b_reversed = true;
                break;
            }
        }
        if (in_b_reversed) {
            ua = static_cast<i32>(i);
            va = static_cast<i32>((i + 1) % fa.size());
            break;
        }
    }
    if (ua < 0) return false;

    const u32 u = fa[static_cast<usize>(ua)];
    const u32 v = fa[static_cast<usize>(va)];
    i32 ub = -1;
    i32 vb = -1;
    for (usize j = 0; j < fb.size(); ++j) {
        if (fb[j] == v && fb[(j + 1) % fb.size()] == u) {
            ub = static_cast<i32>(j);
            vb = static_cast<i32>((j + 1) % fb.size());
            break;
        }
    }
    if (ub < 0) return false;

    out.clear();
    out.push_back(v);
    for (usize i = static_cast<usize>(va + 1) % fa.size(); fa[i] != u; i = (i + 1) % fa.size()) {
        out.push_back(fa[i]);
    }
    out.push_back(u);
    for (usize i = static_cast<usize>(vb + 1) % fb.size(); fb[i] != v; i = (i + 1) % fb.size()) {
        out.push_back(fb[i]);
    }
    if (out.size() < 4 || out.size() > 10) return false;

    // No repeated vertices (a repeated vertex would create a pinch / bow-tie).
    {
        std::vector<u32> sorted = out;
        std::sort(sorted.begin(), sorted.end());
        if (std::adjacent_find(sorted.begin(), sorted.end()) != sorted.end()) return false;
    }

    const Vec3 n = face_newell_normal(verts, out);
    const f32 nlen = math::length(n);
    if (nlen < 1e-12f) return false;
    const Vec3 nn = n * (1.0f / nlen);
    const Vec3 c = face_centroid(verts, out);
    f32 max_dev = 0.0f;
    for (u32 vi : out) max_dev = std::max(max_dev, std::abs(math::dot(verts[vi] - c, nn)));
    if (max_dev > planarity_tol) return false;

    // Convexity: every turn must bend the same way as the face normal.
    f32 max_edge2 = 0.0f;
    for (usize i = 0; i < out.size(); ++i) {
        const Vec3 e = verts[out[(i + 1) % out.size()]] - verts[out[i]];
        max_edge2 = std::max(max_edge2, math::dot(e, e));
    }
    const f32 convex_eps = 1e-4f * std::max(max_edge2, cell * cell);
    for (usize i = 0; i < out.size(); ++i) {
        const Vec3 e0 = verts[out[i]] - verts[out[(i + out.size() - 1) % out.size()]];
        const Vec3 e1 = verts[out[(i + 1) % out.size()]] - verts[out[i]];
        if (math::dot(math::cross(e0, e1), nn) < -convex_eps) return false;
    }
    return true;
}

void adaptive_dissolve(const std::vector<Vec3>& verts, std::vector<std::vector<u32>>& faces,
                       f32 cell, f32 adaptivity, u32 target_faces) {
    if (adaptivity < 0.02f && target_faces == 0) return;
    if (faces.size() < 2) return;
    const f32 planarity_tol = (0.006f + 0.14f * clampf(adaptivity, 0.0f, 1.0f)) * cell;

    std::vector<char> dead(faces.size(), 0);
    usize alive = faces.size();
    const usize hard_face_cap = 200000;

    for (int pass = 0; pass < 6; ++pass) {
        if (target_faces > 0 && alive <= target_faces) break;
        if (faces.size() > hard_face_cap) break;

        // Edge -> up to two live faces.
        std::unordered_map<u64, std::array<i32, 2>> edge_faces;
        edge_faces.reserve(alive * 2 + 16);
        for (usize fi = 0; fi < faces.size(); ++fi) {
            if (dead[fi]) continue;
            const auto& f = faces[fi];
            for (usize i = 0; i < f.size(); ++i) {
                const u64 key = edge_key(f[i], f[(i + 1) % f.size()]);
                auto it = edge_faces.find(key);
                if (it == edge_faces.end()) {
                    edge_faces.emplace(key, std::array<i32, 2>{static_cast<i32>(fi), -1});
                } else if (it->second[1] < 0 && it->second[0] != static_cast<i32>(fi)) {
                    it->second[1] = static_cast<i32>(fi);
                } else {
                    it->second[1] = -2; // non-manifold: never merge across it
                }
            }
        }

        struct Candidate {
            f32 score;
            i32 fa;
            i32 fb;
        };
        std::vector<Candidate> candidates;
        candidates.reserve(edge_faces.size());
        std::vector<u32> merged;
        for (const auto& [key, pair] : edge_faces) {
            (void)key;
            if (pair[0] < 0 || pair[1] <= 0) continue;
            const auto& fa = faces[static_cast<usize>(pair[0])];
            const auto& fb = faces[static_cast<usize>(pair[1])];
            if (!merge_faces(verts, fa, fb, cell, planarity_tol, merged)) continue;
            const Vec3 n = face_newell_normal(verts, merged);
            const f32 nlen = math::length(n);
            if (nlen < 1e-12f) continue;
            const Vec3 nn = n * (1.0f / nlen);
            const Vec3 c = face_centroid(verts, merged);
            f32 dev = 0.0f;
            for (u32 vi : merged) dev = std::max(dev, std::abs(math::dot(verts[vi] - c, nn)));
            candidates.push_back({dev, pair[0], pair[1]});
        }
        if (candidates.empty()) break;
        std::sort(candidates.begin(), candidates.end(),
                  [](const Candidate& l, const Candidate& r) { return l.score < r.score; });

        std::vector<char> used(faces.size(), 0);
        usize merged_this_pass = 0;
        for (const Candidate& cand : candidates) {
            if (target_faces > 0 && alive <= target_faces) break;
            const usize ia = static_cast<usize>(cand.fa);
            const usize ib = static_cast<usize>(cand.fb);
            if (dead[ia] || dead[ib] || used[ia] || used[ib]) continue;
            if (!merge_faces(verts, faces[ia], faces[ib], cell, planarity_tol, merged)) continue;
            dead[ia] = 1;
            dead[ib] = 1;
            used[ia] = 1;
            used[ib] = 1;
            faces.push_back(merged);
            dead.push_back(0);
            --alive;
            ++merged_this_pass;
        }
        if (merged_this_pass == 0) break;
    }

    // Compact.
    std::vector<std::vector<u32>> kept;
    kept.reserve(alive);
    for (usize i = 0; i < faces.size(); ++i) {
        if (!dead[i]) kept.push_back(std::move(faces[i]));
    }
    faces = std::move(kept);
}

// ---------------------------------------------------------------------------
// Symmetry + weld
// ---------------------------------------------------------------------------
void enforce_symmetry(std::vector<Vec3>& verts, f32 cell) {
    for (Vec3& p : verts) {
        if (std::abs(p.x) < cell * 0.35f) p.x = 0.0f;
    }
    struct Key {
        i64 x, y, z;
        bool operator==(const Key& o) const noexcept {
            return x == o.x && y == o.y && z == o.z;
        }
    };
    struct KeyHash {
        usize operator()(const Key& k) const noexcept {
            u64 h = static_cast<u64>(k.x) * 0x9E3779B185EBCA87ull;
            h ^= static_cast<u64>(k.y) * 0xC2B2AE3D27D4EB4Full;
            h ^= static_cast<u64>(k.z) * 0x165667B19E3779F9ull;
            return static_cast<usize>(h ^ (h >> 32));
        }
    };
    const f32 q = std::max(cell * 0.02f, 1e-6f);
    const auto quant = [&](f32 v) { return static_cast<i64>(std::llround(v / q)); };
    std::unordered_map<Key, u32, KeyHash> positive;
    positive.reserve(verts.size());
    for (u32 i = 0; i < verts.size(); ++i) {
        if (verts[i].x >= 0.0f) positive.emplace(Key{quant(verts[i].x), quant(verts[i].y),
                                                    quant(verts[i].z)}, i);
    }
    for (Vec3& p : verts) {
        if (p.x >= 0.0f) continue;
        const i64 qx = quant(-p.x);
        const i64 qy = quant(p.y);
        const i64 qz = quant(p.z);
        u32 best = 0;
        f32 best_d2 = cell * cell * 0.25f;
        bool found = false;
        for (i64 dx = -1; dx <= 1; ++dx) {
            for (i64 dy = -1; dy <= 1; ++dy) {
                for (i64 dz = -1; dz <= 1; ++dz) {
                    auto it = positive.find(Key{qx + dx, qy + dy, qz + dz});
                    if (it == positive.end()) continue;
                    const Vec3 mirrored{-p.x, p.y, p.z};
                    const f32 d2 = math::dot(verts[it->second] - mirrored,
                                             verts[it->second] - mirrored);
                    if (d2 < best_d2) {
                        best_d2 = d2;
                        best = it->second;
                        found = true;
                    }
                }
            }
        }
        if (found) {
            const Vec3 mirror = verts[best];
            const f32 ax = 0.5f * (std::abs(p.x) + std::abs(mirror.x));
            const f32 ay = 0.5f * (p.y + mirror.y);
            const f32 az = 0.5f * (p.z + mirror.z);
            p = Vec3{-ax, ay, az};
            verts[best] = Vec3{ax, ay, az};
        }
    }
}

void weld_vertices(std::vector<Vec3>& verts, std::vector<std::vector<u32>>& faces, f32 cell) {
    const f32 q = std::max(cell * 0.01f, 1e-7f);
    struct Key {
        i64 x, y, z;
        bool operator==(const Key& o) const noexcept {
            return x == o.x && y == o.y && z == o.z;
        }
    };
    struct KeyHash {
        usize operator()(const Key& k) const noexcept {
            u64 h = static_cast<u64>(k.x) * 0x9E3779B185EBCA87ull;
            h ^= static_cast<u64>(k.y) * 0xC2B2AE3D27D4EB4Full;
            h ^= static_cast<u64>(k.z) * 0x165667B19E3779F9ull;
            return static_cast<usize>(h ^ (h >> 32));
        }
    };
    std::unordered_map<Key, u32, KeyHash> map;
    map.reserve(verts.size());
    std::vector<u32> remap(verts.size(), 0);
    std::vector<Vec3> out;
    out.reserve(verts.size());
    for (u32 i = 0; i < verts.size(); ++i) {
        const Key key{static_cast<i64>(std::llround(verts[i].x / q)),
                      static_cast<i64>(std::llround(verts[i].y / q)),
                      static_cast<i64>(std::llround(verts[i].z / q))};
        auto it = map.find(key);
        if (it == map.end()) {
            const u32 id = static_cast<u32>(out.size());
            map.emplace(key, id);
            remap[i] = id;
            out.push_back(verts[i]);
        } else {
            remap[i] = it->second;
        }
    }
    verts = std::move(out);
    for (auto& f : faces) {
        for (u32& v : f) v = remap[v];
        // Drop consecutive duplicates introduced by welding.
        f.erase(std::unique(f.begin(), f.end()), f.end());
        if (f.size() > 2 && f.front() == f.back()) f.pop_back();
    }
    faces.erase(std::remove_if(faces.begin(), faces.end(),
                               [](const std::vector<u32>& f) { return f.size() < 3; }),
                faces.end());
}

// ---------------------------------------------------------------------------
// Consistent outward orientation (propagation + signed volume)
// ---------------------------------------------------------------------------
void orient_faces_consistently(const std::vector<Vec3>& verts,
                               std::vector<std::vector<u32>>& faces) {
    if (faces.size() < 2) return;
    std::unordered_map<u64, std::vector<u32>> edge_faces;
    edge_faces.reserve(faces.size() * 2);
    for (u32 fi = 0; fi < static_cast<u32>(faces.size()); ++fi) {
        const auto& f = faces[fi];
        for (usize i = 0; i < f.size(); ++i) {
            edge_faces[edge_key(f[i], f[(i + 1) % f.size()])].push_back(fi);
        }
    }
    const auto traverses = [](const std::vector<u32>& f, u32 u, u32 v) {
        for (usize i = 0; i < f.size(); ++i) {
            if (f[i] == u && f[(i + 1) % f.size()] == v) return true;
        }
        return false;
    };
    std::vector<char> visited(faces.size(), 0);
    std::vector<u32> stack;
    for (u32 seed = 0; seed < static_cast<u32>(faces.size()); ++seed) {
        if (visited[seed]) continue;
        visited[seed] = 1;
        stack.clear();
        stack.push_back(seed);
        while (!stack.empty()) {
            const u32 fi = stack.back();
            stack.pop_back();
            const std::vector<u32> f = faces[fi];
            for (usize i = 0; i < f.size(); ++i) {
                const u32 u = f[i];
                const u32 v = f[(i + 1) % f.size()];
                auto it = edge_faces.find(edge_key(u, v));
                if (it == edge_faces.end()) continue;
                for (u32 g : it->second) {
                    if (g == fi || visited[g]) continue;
                    if (traverses(faces[g], u, v)) {
                        std::reverse(faces[g].begin(), faces[g].end());
                    }
                    visited[g] = 1;
                    stack.push_back(g);
                }
            }
        }
    }
    // Closed mesh: make sure normals point outwards (positive signed volume).
    f64 volume6 = 0.0;
    for (const auto& f : faces) {
        for (usize i = 1; i + 1 < f.size(); ++i) {
            const Vec3& a = verts[f[0]];
            const Vec3& b = verts[f[i]];
            const Vec3& c = verts[f[i + 1]];
            volume6 += static_cast<f64>(math::dot(a, math::cross(b, c)));
        }
    }
    if (volume6 < 0.0) {
        for (auto& f : faces) std::reverse(f.begin(), f.end());
    }
}

// ---------------------------------------------------------------------------
// UV transfer
// ---------------------------------------------------------------------------
[[nodiscard]] bool barycentric_uv(const TriangleSoup& soup, const MeshData& mesh, u32 tri,
                                  const Vec3& p, Vec2& out_uv) {
    const Vec3& a = soup.a[tri];
    const Vec3& b = soup.b[tri];
    const Vec3& c = soup.c[tri];
    const Vec3 v0 = b - a;
    const Vec3 v1 = c - a;
    const Vec3 v2 = p - a;
    const f32 d00 = math::dot(v0, v0);
    const f32 d01 = math::dot(v0, v1);
    const f32 d11 = math::dot(v1, v1);
    const f32 d20 = math::dot(v2, v0);
    const f32 d21 = math::dot(v2, v1);
    const f32 den = d00 * d11 - d01 * d01;
    if (std::abs(den) < 1e-20f) return false;
    f32 v = (d11 * d20 - d01 * d21) / den;
    f32 w = (d00 * d21 - d01 * d20) / den;
    f32 u = 1.0f - v - w;
    u = clampf(u, 0.0f, 1.0f);
    v = clampf(v, 0.0f, 1.0f);
    w = clampf(w, 0.0f, 1.0f);
    const f32 sum = u + v + w;
    if (sum < 1e-8f) return false;
    const f32 inv = 1.0f / sum;
    u *= inv;
    v *= inv;
    w *= inv;
    const u32 base = soup.src_tri[tri] * 3u;
    if (base + 2u >= mesh.indices.size()) return false;
    const Vec2& ta = mesh.vertices[mesh.indices[base + 0]].uv;
    const Vec2& tb = mesh.vertices[mesh.indices[base + 1]].uv;
    const Vec2& tc = mesh.vertices[mesh.indices[base + 2]].uv;
    out_uv = {ta.x * u + tb.x * v + tc.x * w, ta.y * u + tb.y * v + tc.y * w};
    return true;
}

// ---------------------------------------------------------------------------
// Main pipeline
// ---------------------------------------------------------------------------
RetopoResult run_retopo(const MeshData& source, const std::vector<u32>* tri_slots,
                        const RetopoSettings& settings) {
    using clock = std::chrono::steady_clock;
    const auto t0 = clock::now();

    RetopoResult result;
    TriangleSoup soup;
    soup.build(source, tri_slots);
    if (soup.empty()) return result;

    result.stats.input_tris = static_cast<u32>(soup.size());
    result.stats.surface_area = soup.surface_area();

    TriangleBvh bvh;
    bvh.build(soup);

    // --- 1. Choose the voxel size.
    Vec3 lo{kFar, kFar, kFar};
    Vec3 hi{-kFar, -kFar, -kFar};
    for (usize i = 0; i < soup.size(); ++i) {
        for (const Vec3& p : {soup.a[i], soup.b[i], soup.c[i]}) {
            lo.x = std::min(lo.x, p.x);
            lo.y = std::min(lo.y, p.y);
            lo.z = std::min(lo.z, p.z);
            hi.x = std::max(hi.x, p.x);
            hi.y = std::max(hi.y, p.y);
            hi.z = std::max(hi.z, p.z);
        }
    }
    const f32 diag = math::length(hi - lo);
    f32 cell = settings.voxel_size;
    if (!(cell > 0.0f)) {
        if (settings.target_faces > 0 && result.stats.surface_area > 0.0f) {
            cell = std::sqrt(result.stats.surface_area /
                             static_cast<f32>(settings.target_faces));
        } else {
            cell = diag / static_cast<f32>(std::max(settings.max_resolution, 8u));
        }
    }
    if (!(cell > 0.0f) || !std::isfinite(cell)) return result;

    // --- 2. Signed distance field.
    SdfGrid grid;
    if (!build_sdf(soup, cell, settings.max_resolution, grid)) return result;
    cell = grid.cell;

    // --- 3. Dual Contouring.
    static constexpr u8 kEdge[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7},
                                        {0, 2}, {1, 3}, {4, 6}, {5, 7},
                                        {0, 4}, {1, 5}, {2, 6}, {3, 7}};
    const u32 cx_count = grid.nx;
    const u32 cy_count = grid.ny;
    const u32 cz_count = grid.nz;
    std::vector<i32> cell_vert(static_cast<usize>(cx_count) * cy_count * cz_count, -1);

    std::vector<Vec3> verts;
    std::vector<std::vector<u32>> faces;
    verts.reserve(cell_vert.size() / 4 + 16);
    faces.reserve(cell_vert.size() / 2 + 16);

    std::array<f32, 8> s{};
    std::array<Vec3, 8> p{};
    std::array<Vec3, 8> nrm{};
    std::vector<Vec3> crossings;
    std::vector<Vec3> cross_normals;
    crossings.reserve(8);
    cross_normals.reserve(8);

    for (u32 k = 0; k < cz_count; ++k) {
        for (u32 j = 0; j < cy_count; ++j) {
            for (u32 i = 0; i < cx_count; ++i) {
                bool any_negative = false;
                bool any_positive = false;
                for (u32 c = 0; c < 8; ++c) {
                    const u32 ci = i + (c & 1u);
                    const u32 cj = j + ((c >> 1) & 1u);
                    const u32 ck = k + ((c >> 2) & 1u);
                    s[c] = grid.sdf[grid.idx(ci, cj, ck)];
                    if (s[c] < 0.0f) any_negative = true;
                    else any_positive = true;
                }
                if (!any_negative || !any_positive) continue;
                for (u32 c = 0; c < 8; ++c) {
                    const u32 ci = i + (c & 1u);
                    const u32 cj = j + ((c >> 1) & 1u);
                    const u32 ck = k + ((c >> 2) & 1u);
                    p[c] = grid.pos(ci, cj, ck);
                    nrm[c] = grid_gradient(grid, ci, cj, ck);
                }

                crossings.clear();
                cross_normals.clear();
                for (const auto& e : kEdge) {
                    const f32 s0 = s[e[0]];
                    const f32 s1 = s[e[1]];
                    if ((s0 < 0.0f) == (s1 < 0.0f)) continue;
                    const f32 denom = s0 - s1;
                    if (std::abs(denom) < 1e-12f) continue;
                    const f32 t = s0 / denom;
                    const Vec3 pc = p[e[0]] + (p[e[1]] - p[e[0]]) * t;
                    const Vec3 nc = safe_normalize(nrm[e[0]] * (1.0f - t) + nrm[e[1]] * t);
                    crossings.push_back(pc);
                    cross_normals.push_back(nc);
                }
                if (crossings.empty()) continue;

                Vec3 mass{0.0f, 0.0f, 0.0f};
                Vec3 avg_n{0.0f, 0.0f, 0.0f};
                for (usize c = 0; c < crossings.size(); ++c) {
                    mass += crossings[c];
                    avg_n += cross_normals[c];
                }
                mass = mass * (1.0f / static_cast<f32>(crossings.size()));
                avg_n = safe_normalize(avg_n);

                Vec3 pos = solve_qef(crossings, cross_normals, mass, settings.preserve_sharp);
                // Clamp strictly inside the cell. Without the inset, two cells that both want a
                // point outside the cell can land on the same shared edge/corner, which makes the
                // quad between them a zero-area bow-tie and opens a hole in the surface.
                const f32 inset = cell * 0.002f;
                const Vec3 cell_lo = p[0];
                const Vec3 cell_hi = p[7];
                pos.x = clampf(pos.x, cell_lo.x + inset, cell_hi.x - inset);
                pos.y = clampf(pos.y, cell_lo.y + inset, cell_hi.y - inset);
                pos.z = clampf(pos.z, cell_lo.z + inset, cell_hi.z - inset);
                if (math::length(pos - mass) > cell * 2.0f) pos = mass;

                const u32 vid = static_cast<u32>(verts.size());
                verts.push_back(pos);
                cell_vert[(k * cy_count + j) * cx_count + i] = static_cast<i32>(vid);
            }
        }
    }
    if (verts.empty()) return result;

    const auto cell_index = [&](u32 i, u32 j, u32 k) -> i32 {
        return cell_vert[(k * cy_count + j) * cx_count + i];
    };

    // Surface-nets quad emission. The four cells around a sign-changing edge form one quad.
    // Winding is fixed afterwards by global propagation, so the canonical order only has to be
    // a proper cycle (it does not need to be outward).
    const auto emit_quad = [&](i32 v0, i32 v1, i32 v2, i32 v3) {
        if (v0 < 0 || v1 < 0 || v2 < 0 || v3 < 0) return;
        faces.push_back({static_cast<u32>(v0), static_cast<u32>(v1),
                         static_cast<u32>(v2), static_cast<u32>(v3)});
    };

    // One quad per sign-changing grid edge.
    for (u32 k = 0; k <= grid.nz; ++k) {
        for (u32 j = 0; j <= grid.ny; ++j) {
            for (u32 i = 0; i <= grid.nx; ++i) {
                const u32 ci = std::min(i, grid.nx - 1);
                const u32 cj = std::min(j, grid.ny - 1);
                const u32 ck = std::min(k, grid.nz - 1);

                // X edge: corner (i,j,k)-(i+1,j,k)
                if (i < grid.nx && j >= 1 && k >= 1 && j < grid.ny && k < grid.nz) {
                    const f32 a0 = grid.sdf[grid.idx(i, j, k)];
                    const f32 a1 = grid.sdf[grid.idx(i + 1, j, k)];
                    if ((a0 < 0.0f) != (a1 < 0.0f)) {
                        emit_quad(cell_index(ci, cj - 1, ck - 1), cell_index(ci, cj, ck - 1),
                                  cell_index(ci, cj, ck), cell_index(ci, cj - 1, ck));
                    }
                }
                // Y edge: corner (i,j,k)-(i,j+1,k)
                if (j < grid.ny && i >= 1 && k >= 1 && i < grid.nx && k < grid.nz) {
                    const f32 a0 = grid.sdf[grid.idx(i, j, k)];
                    const f32 a1 = grid.sdf[grid.idx(i, j + 1, k)];
                    if ((a0 < 0.0f) != (a1 < 0.0f)) {
                        emit_quad(cell_index(ci - 1, cj, ck), cell_index(ci, cj, ck),
                                  cell_index(ci, cj, ck - 1), cell_index(ci - 1, cj, ck - 1));
                    }
                }
                // Z edge: corner (i,j,k)-(i,j,k+1)
                if (k < grid.nz && i >= 1 && j >= 1 && i < grid.nx && j < grid.ny) {
                    const f32 a0 = grid.sdf[grid.idx(i, j, k)];
                    const f32 a1 = grid.sdf[grid.idx(i, j, k + 1)];
                    if ((a0 < 0.0f) != (a1 < 0.0f)) {
                        emit_quad(cell_index(ci - 1, cj - 1, ck), cell_index(ci, cj - 1, ck),
                                  cell_index(ci, cj, ck), cell_index(ci - 1, cj, ck));
                    }
                }
            }
        }
    }
    if (faces.empty()) return result;

    // Drop degenerate faces before orientation propagation.
    faces.erase(std::remove_if(faces.begin(), faces.end(),
                               [&](const std::vector<u32>& f) {
                                   return f.size() < 3 || poly_area(verts, f) < 1e-14f;
                               }),
                faces.end());

    orient_faces_consistently(verts, faces);

    // --- 4. Tangential relaxation + surface projection.
    const u32 relax = std::min(settings.relax_iterations, 10u);
    for (u32 it = 0; it < relax; ++it) {
        const std::vector<Vec3> normals = compute_vertex_normals(verts, faces);
        std::vector<Vec3> sum(verts.size(), Vec3{0.0f, 0.0f, 0.0f});
        std::vector<u32> count(verts.size(), 0);
        for (const auto& f : faces) {
            for (usize i = 0; i < f.size(); ++i) {
                const u32 a = f[i];
                const u32 b = f[(i + 1) % f.size()];
                sum[a] += verts[b];
                sum[b] += verts[a];
                ++count[a];
                ++count[b];
            }
        }
        std::vector<Vec3> next = verts;
        for (usize i = 0; i < verts.size(); ++i) {
            if (count[i] == 0) continue;
            const Vec3 avg = sum[i] * (1.0f / static_cast<f32>(count[i]));
            Vec3 delta = avg - verts[i];
            delta -= normals[i] * math::dot(delta, normals[i]);
            next[i] = verts[i] + delta * 0.55f;
        }
        if (settings.project_to_surface) {
            for (usize i = 0; i < next.size(); ++i) {
                const ClosestPoint cp = bvh.closest(next[i]);
                if (cp.d2 < cell * cell * 9.0f) {
                    const Vec3 moved = cp.p - next[i];
                    if (math::dot(moved, moved) < cell * cell * 4.0f) next[i] = cp.p;
                }
            }
        }
        verts = std::move(next);
    }

    if (settings.symmetry_x) enforce_symmetry(verts, cell);
    weld_vertices(verts, faces, cell);
    if (verts.empty() || faces.empty()) return result;

    // --- 5. Adaptive planar dissolve.
    adaptive_dissolve(verts, faces, cell, settings.adaptivity, settings.target_faces);

    // --- 6. Build the PolyMesh.
    PolyMesh out;
    out.vertices = std::move(verts);
    out.faces.reserve(faces.size());
    out.smooth_shading = true;
    out.auto_smooth_angle_deg = 38.0f;
    out.weighted_normals = true;

    for (auto& f : faces) {
        PolyFace pf;
        pf.verts = std::move(f);
        pf.material_slot = 0;
        out.faces.push_back(std::move(pf));
    }

    // Material slots + UVs from the closest source triangle.
    bool source_has_uv = false;
    for (const Vertex& v : source.vertices) {
        if (v.uv.x != 0.0f || v.uv.y != 0.0f) {
            source_has_uv = true;
            break;
        }
    }
    const f32 uv_max_dist = cell * 2.0f;
    for (PolyFace& pf : out.faces) {
        const Vec3 c = face_centroid(out.vertices, pf.verts);
        const ClosestPoint cp = bvh.closest(c);
        if (tri_slots && cp.tri < soup.src_tri.size()) {
            const u32 src = soup.src_tri[cp.tri];
            if (src < tri_slots->size()) pf.material_slot = (*tri_slots)[src];
        }
        if (settings.transfer_uvs && source_has_uv && cp.d2 < uv_max_dist * uv_max_dist) {
            std::vector<Vec2> uvs(pf.verts.size());
            bool ok = true;
            for (usize i = 0; i < pf.verts.size(); ++i) {
                const ClosestPoint cv = bvh.closest(out.vertices[pf.verts[i]]);
                if (cv.d2 > uv_max_dist * uv_max_dist ||
                    !barycentric_uv(soup, source, cv.tri, cv.p, uvs[i])) {
                    ok = false;
                    break;
                }
            }
            if (ok) pf.uvs = std::move(uvs);
        }
    }

    if (settings.preserve_sharp) out.mark_sharp_by_angle(40.0f);

    // --- 7. Stats.
    result.stats.output_verts = static_cast<u32>(out.vertices.size());
    result.stats.output_faces = static_cast<u32>(out.faces.size());
    result.stats.output_tris = 0;
    f64 error_sum = 0.0;
    f32 max_error = 0.0f;
    for (const PolyFace& pf : out.faces) {
        result.stats.output_tris += static_cast<u32>(pf.verts.size() >= 3 ? pf.verts.size() - 2 : 0);
        if (pf.verts.size() == 4) ++result.stats.output_quads;
    }
    for (const Vec3& vp : out.vertices) {
        const ClosestPoint cp = bvh.closest(vp);
        const f32 d = std::sqrt(std::max(cp.d2, 0.0f));
        error_sum += d;
        max_error = std::max(max_error, d);
    }
    f64 mean_error = error_sum / static_cast<f64>(std::max<usize>(out.vertices.size(), 1));

    // Reverse error (source -> retopo) catches detail that the new topology lost. Output
    // vertices sit exactly on the source when projection is on, so the forward pass alone
    // would always report 0.
    {
        MeshData out_tri;
        out_tri.vertices.reserve(out.vertices.size());
        for (const Vec3& op : out.vertices) {
            Vertex v{};
            v.position = op;
            out_tri.vertices.push_back(v);
        }
        for (const PolyFace& pf : out.faces) {
            for (usize i = 1; i + 1 < pf.verts.size(); ++i) {
                out_tri.indices.push_back(pf.verts[0]);
                out_tri.indices.push_back(pf.verts[i]);
                out_tri.indices.push_back(pf.verts[i + 1]);
            }
        }
        TriangleSoup out_soup;
        out_soup.build(out_tri, nullptr);
        if (!out_soup.empty()) {
            TriangleBvh out_bvh;
            out_bvh.build(out_soup);
            const usize src_n = source.vertices.size();
            const usize step = std::max<usize>(1, src_n / 40000);
            f64 rev_sum = 0.0;
            f32 rev_max = 0.0f;
            usize sampled = 0;
            for (usize i = 0; i < src_n; i += step) {
                const ClosestPoint cp = out_bvh.closest(source.vertices[i].position);
                const f32 d = std::sqrt(std::max(cp.d2, 0.0f));
                rev_sum += d;
                rev_max = std::max(rev_max, d);
                ++sampled;
            }
            if (sampled > 0) {
                const f64 rev_mean = rev_sum / static_cast<f64>(sampled);
                mean_error = std::max(mean_error, rev_mean);
                max_error = std::max(max_error, rev_max);
            }
        }
    }
    result.stats.mean_error = static_cast<f32>(mean_error);
    result.stats.max_error = max_error;
    result.stats.elapsed_ms =
        std::chrono::duration<f32, std::milli>(clock::now() - t0).count();

    result.mesh = std::move(out);
    result.ok = true;
    return result;
}

} // namespace

RetopoResult smart_retopology(const MeshData& source, const RetopoSettings& settings) {
    return run_retopo(source, nullptr, settings);
}

RetopoResult smart_retopology(const PolyMesh& source, const RetopoSettings& settings) {
    if (source.empty()) return {};
    // Retopo always works on the base cage: never bake preview subdivision in.
    PolyMesh base = source;
    base.subdivision_levels = 0;
    const MeshData mesh = base.to_mesh_data();
    // Triangulate the poly faces in the same order to recover material slots.
    std::vector<u32> tri_slots;
    tri_slots.reserve(mesh.indices.size() / 3);
    for (const PolyFace& f : base.faces) {
        if (f.verts.size() < 3) continue;
        for (usize i = 1; i + 1 < f.verts.size(); ++i) tri_slots.push_back(f.material_slot);
    }
    if (tri_slots.size() != mesh.indices.size() / 3) tri_slots.clear();
    return run_retopo(mesh, tri_slots.empty() ? nullptr : &tri_slots, settings);
}

} // namespace nova::renderer
