// PolyMesh export quality: smart normals, Catmull-Clark, triangulation, tangents, sharp edges.
#include "nova/renderer/poly_mesh.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <tuple>
#include <unordered_map>

using namespace nova;
using namespace nova::renderer;
using math::Vec3;

#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); std::exit(1); } } while (0)

namespace {

bool near(f32 a, f32 b, f32 eps = 1e-4f) { return std::abs(a - b) <= eps; }
bool near(const Vec3& a, const Vec3& b, f32 eps = 1e-4f) {
    return near(a.x, b.x, eps) && near(a.y, b.y, eps) && near(a.z, b.z, eps);
}

// Every triangle CCW from outside agrees with its vertex normals, tangents are unit, orthogonal
// to the normal, and cross(N,T)*w points along -dP/dv (glTF convention, v = 0 at the top).
void check_frames(const MeshData& m, bool check_tbn = true) {
    CHECK(m.indices.size() % 3 == 0);
    for (usize i = 0; i < m.indices.size(); i += 3) {
        const Vertex& a = m.vertices[m.indices[i]];
        const Vertex& b = m.vertices[m.indices[i + 1]];
        const Vertex& c = m.vertices[m.indices[i + 2]];
        const Vec3 e1 = b.position - a.position, e2 = c.position - a.position;
        const Vec3 gn = math::cross(e1, e2);
        if (math::length(gn) < 1e-8f) continue;
        for (const Vertex* v : {&a, &b, &c}) {
            CHECK(math::dot(gn, v->normal) > 0.0f);
            CHECK(near(math::length(v->normal), 1.0f, 1e-3f));
        }
        if (!check_tbn) continue;
        const f32 du1 = b.uv.x - a.uv.x, dv1 = b.uv.y - a.uv.y, du2 = c.uv.x - a.uv.x, dv2 = c.uv.y - a.uv.y;
        const f32 det = du1 * dv2 - du2 * dv1;
        if (std::abs(det) < 1e-8f) continue;
        const Vec3 dpdu = (e1 * dv2 - e2 * dv1) * (1.0f / det);
        const Vec3 dpdv = (e2 * du1 - e1 * du2) * (1.0f / det);
        for (const Vertex* v : {&a, &b, &c}) {
            const Vec3 t{v->tangent.x, v->tangent.y, v->tangent.z};
            CHECK(near(math::length(t), 1.0f, 1e-3f));
            CHECK(std::abs(math::dot(t, v->normal)) < 1e-3f);
            CHECK(math::dot(t, dpdu) > 0.0f);
            const Vec3 bt = math::cross(v->normal, t) * v->tangent.w;
            CHECK(math::dot(bt, dpdv) < 0.0f);
        }
    }
}

// Manifold check: each undirected edge in exactly two faces, used once in each direction.
bool closed_manifold(const PolyMesh& m) {
    std::map<std::pair<u32, u32>, int> dir;
    for (const auto& f : m.faces) {
        for (usize i = 0; i < f.verts.size(); ++i) ++dir[{f.verts[i], f.verts[(i + 1) % f.verts.size()]}];
    }
    for (const auto& [k, n] : dir) {
        if (n != 1) return false;
        auto it = dir.find({k.second, k.first});
        if (it == dir.end() || it->second != 1) return false;
    }
    return true;
}

f32 mesh_area(const MeshData& m) {
    f32 a = 0.0f;
    for (usize i = 0; i < m.indices.size(); i += 3) {
        const Vec3 p0 = m.vertices[m.indices[i]].position, p1 = m.vertices[m.indices[i + 1]].position,
                   p2 = m.vertices[m.indices[i + 2]].position;
        a += 0.5f * math::length(math::cross(p1 - p0, p2 - p0));
    }
    return a;
}

} // namespace

int main() {
    // 1. Flat box: 24 shared corners, 12 triangles, exact face normals and correct TBN.
    {
        PolyMesh box = PolyMesh::make_box(2.0f, 1.0f, 3.0f);
        const MeshData m = box.to_mesh_data();
        CHECK(m.vertices.size() == 24 && m.indices.size() == 36);
        check_frames(m);
        std::printf("flat box: %zu verts, %zu tris\n", m.vertices.size(), m.indices.size() / 3);
    }
    // 2. Smooth box: 30 deg auto smooth keeps all 90 deg edges hard; 180 deg welds to 8 corner normals.
    {
        PolyMesh box = PolyMesh::make_box();
        box.smooth_shading = true;
        CHECK(box.to_mesh_data().vertices.size() == 24);
        box.auto_smooth_angle_deg = 180.0f;
        box.weighted_normals = false;
        const MeshData m = box.to_mesh_data();
        std::set<std::tuple<f32, f32, f32>> normals;
        for (const Vertex& v : m.vertices) {
            const f32 k = 1.0f / std::sqrt(3.0f);
            CHECK(near(std::abs(v.normal.x), k) && near(std::abs(v.normal.y), k) && near(std::abs(v.normal.z), k));
            normals.insert({v.normal.x, v.normal.y, v.normal.z});
        }
        CHECK(normals.size() == 8);
        // The fully smoothed box keeps box UV seams but shares normals across them.
        check_frames(m, false);
        std::printf("smooth box (180 deg): %zu distinct normals\n", normals.size());
    }
    // 3. Cylinder: sides smooth (22.5 deg between facets), caps hard. Side normals are exactly radial.
    {
        PolyMesh cyl = PolyMesh::make_cylinder(16, 0.5f, 2.0f);
        cyl.smooth_shading = true;
        const MeshData m = cyl.to_mesh_data();
        check_frames(m);
        int radial = 0, cap = 0;
        for (const Vertex& v : m.vertices) {
            if (near(std::abs(v.normal.y), 1.0f)) {
                ++cap;
            } else {
                const Vec3 r = math::normalize(Vec3{v.position.x, 0.0f, v.position.z});
                CHECK(near(v.normal, r, 1e-4f));
                ++radial;
            }
        }
        CHECK(cap == 32 && radial >= 32); // box-projection UV seams may duplicate side verts (same normal)
        std::printf("cylinder: %d radial-normal verts, %d cap verts\n", radial, cap);
    }
    // 4. Weighted normals keep big faces flat next to a narrow bevel.
    {
        PolyMesh box = PolyMesh::make_box();
        const auto r = box.bevel_edges({PolyEdge::make(6, 7)}, 0.05f, 1); // top-front edge
        CHECK(r.ok);
        box.smooth_shading = true;
        box.auto_smooth_angle_deg = 60.0f; // bevel faces meet at 45 deg -> smoothed into neighbours
        auto worst_top = [&](bool weighted) {
            box.weighted_normals = weighted;
            const MeshData m = box.to_mesh_data();
            check_frames(m, false);
            f32 worst = 1.0f;
            for (const Vertex& v : m.vertices) {
                if (v.position.y > 0.499f && v.normal.y > 0.5f) worst = std::min(worst, v.normal.y);
            }
            return worst;
        };
        const f32 plain = worst_top(false), weighted = worst_top(true);
        std::printf("bevel: top-face normal.y min  angle-only %.4f  weighted %.4f\n", plain, weighted);
        CHECK(plain < 0.95f && weighted > 0.99f);
    }
    // 5. Marked sharp edges split shading even at 180 deg and survive editing.
    {
        PolyMesh plane = PolyMesh::make_plane(2.0f, 2.0f);
        plane.subdivide_faces({}, 1); // 2x2 grid
        plane.smooth_shading = true;
        plane.auto_smooth_angle_deg = 180.0f;
        const usize base = plane.to_mesh_data().vertices.size();
        // mark all edges on the x = 0 line
        std::vector<PolyEdge> mid;
        for (const PolyEdge& e : plane.unique_edges()) {
            if (near(plane.vertices[e.a].x, 0.0f) && near(plane.vertices[e.b].x, 0.0f)) mid.push_back(e);
        }
        CHECK(mid.size() == 2);
        plane.set_sharp(mid, true);
        CHECK(plane.is_sharp(mid[0]) && plane.sharp_edges.size() == 2);
        // Planar: split adds vertices only where the UV/normal differ; here normals are equal, so check
        // the corner grouping through a bent version.
        for (Vec3& p : plane.vertices) p.y = std::abs(p.x) * 0.5f;
        const MeshData bent = plane.to_mesh_data();
        CHECK(bent.vertices.size() == base + 3);
        plane.subdivide_faces({}, 1);
        CHECK(plane.sharp_edges.size() == 4);
        plane.compact_vertices();
        CHECK(plane.sharp_edges.size() == 4);
        std::printf("sharp edges: %zu -> %zu verts with split; %zu after subdivide\n", base, bent.vertices.size(),
                    plane.sharp_edges.size());
    }
    // 6. Catmull-Clark: topology, exact first-level positions, creases and boundaries.
    {
        const PolyMesh cube = PolyMesh::make_box();
        const PolyMesh s1 = cube.catmull_clark(1);
        CHECK(s1.vertices.size() == 26 && s1.faces.size() == 24 && closed_manifold(s1));
        // Corner (0.5,0.5,0.5): (Q + 2R + 0*S)/3 = 5/18 per axis.
        bool found = false;
        for (const Vec3& p : s1.vertices) found |= near(p, Vec3{5.0f / 18.0f, 5.0f / 18.0f, 5.0f / 18.0f});
        CHECK(found);
        const PolyMesh s3 = cube.catmull_clark(3);
        CHECK(s3.faces.size() == 6u * 64u && closed_manifold(s3));
        const i64 V = static_cast<i64>(s3.vertices.size()), F = static_cast<i64>(s3.faces.size());
        const i64 E = static_cast<i64>(s3.unique_edges().size());
        CHECK(V - E + F == 2);

        PolyMesh hard = cube;
        CHECK(hard.mark_sharp_by_angle(30.0f) == 12);
        const PolyMesh h2 = hard.catmull_clark(2);
        for (const Vec3& p : h2.vertices) {
            CHECK(near(std::max({std::abs(p.x), std::abs(p.y), std::abs(p.z)}), 0.5f));
        }
        CHECK(h2.sharp_edges.size() == 12u * 4u);

        PolyMesh plane = PolyMesh::make_plane(2.0f, 2.0f);
        const PolyMesh p2 = plane.catmull_clark(2);
        int corners = 0;
        for (const Vec3& p : p2.vertices) corners += (near(std::abs(p.x), 1.0f) && near(std::abs(p.z), 1.0f)) ? 1 : 0;
        CHECK(corners == 4);

        PolyMesh live = cube;
        live.subdivision_levels = 2;
        live.smooth_shading = true;
        const MeshData lm = live.to_mesh_data();
        check_frames(lm, false);
        CHECK(lm.indices.size() / 3 == 96u * 2u);
        std::printf("catmull-clark: cube L1 corner 5/18 ok, L3 chi=%lld, creased cube stays boxy\n",
                    static_cast<long long>(V - E + F));
    }
    // 7. Triangulation of concave faces covers the polygon exactly with no flipped triangles.
    {
        PolyMesh L;
        L.vertices = {{0, 0, 0}, {2, 0, 0}, {2, 0, -1}, {1, 0, -1}, {1, 0, -2}, {0, 0, -2}};
        L.faces = {{{0, 1, 2, 3, 4, 5}, 0}};
        const MeshData m = L.to_mesh_data();
        CHECK(m.indices.size() == 12);
        CHECK(near(mesh_area(m), 3.0f));
        check_frames(m);
        PolyMesh arrow; // concave quad: only the 1-3 diagonal is valid
        arrow.vertices = {{0, 0, 0}, {1, 0, -0.2f}, {2, 0, 0}, {1, 0, -2}};
        arrow.faces = {{{0, 1, 2, 3}, 0}};
        // Winding 0->1->2->3 seen from +y: make sure it is CCW, else reverse.
        if (arrow.face_normal(0).y < 0.0f) arrow.faces[0].verts = {3, 2, 1, 0};
        const MeshData am = arrow.to_mesh_data();
        check_frames(am);
        CHECK(near(mesh_area(am), arrow.face_area(0), 1e-3f) || near(mesh_area(am), 1.8f, 1e-3f));
        std::printf("triangulation: L-shape area %.3f (expected 3), concave quad ok\n", mesh_area(m));
    }
    // 8. compute_tangents reproduces the hand-built cube frames; mirrored append keeps outward normals.
    {
        MeshData cube = make_cube(1.0f);
        MeshData again = cube;
        compute_tangents(again);
        for (usize i = 0; i < cube.vertices.size(); ++i) {
            const auto& a = cube.vertices[i].tangent;
            const auto& b = again.vertices[i].tangent;
            CHECK(near(a.x, b.x) && near(a.y, b.y) && near(a.z, b.z) && a.w == b.w);
        }
        check_frames(cube);
        MeshData mirrored;
        math::Mat4 mir = math::Mat4::identity();
        mir.m[0][0] = -1.0f;
        append(mirrored, cube, mir);
        check_frames(mirrored);
        MeshData cyl = make_cylinder(24, 0.5f, 0.3f, 1.0f);
        check_frames(cyl);
        std::printf("tangents: cube frames reproduced; mirrored append and cone frames valid\n");
    }
    // 9. Watertight 2-manifold bevel_edges across all topologies (single edge, L-corner, top ring, all 12 edges, valence-4 loop-cut)
    {
        auto check_watertight = [&](const PolyMesh& pm, const char* label) {
            std::unordered_map<u64, int> directed;
            auto pk = [](u32 a, u32 b) -> u64 { return (static_cast<u64>(a) << 32) | static_cast<u64>(b); };
            for (u32 fi = 0; fi < static_cast<u32>(pm.faces.size()); ++fi) {
                const auto& fv = pm.faces[fi].verts;
                CHECK(fv.size() >= 3u);
                if (pm.face_area(fi) <= 1e-6f) {
                    std::fprintf(stderr, "BEVEL ZERO-AREA [%s] face=%u verts=%zu area=%.6g\n",
                                 label, fi, fv.size(), pm.face_area(fi));
                }
                CHECK(pm.face_area(fi) > 1e-6f);
                for (usize i = 0; i < fv.size(); ++i) {
                    const u32 a = fv[i];
                    const u32 b = fv[(i + 1) % fv.size()];
                    CHECK(a != b);
                    ++directed[pk(a, b)];
                }
            }
            int open_edges = 0;
            int non_manifold = 0;
            for (const auto& [k, cnt] : directed) {
                const u32 a = static_cast<u32>(k >> 32);
                const u32 b = static_cast<u32>(k & 0xFFFFFFFFu);
                if (cnt != 1) ++non_manifold;
                auto rev = directed.find(pk(b, a));
                if (rev == directed.end() || rev->second != 1) ++open_edges;
            }
            if (open_edges != 0 || non_manifold != 0) {
                std::fprintf(stderr, "BEVEL FAIL [%s]: open_edges=%d non_manifold=%d faces=%zu\n",
                             label, open_edges, non_manifold, pm.faces.size());
            }
            CHECK(open_edges == 0);
            CHECK(non_manifold == 0);
        };

        // 9a. Single edge on a cube (segments 1 and 4)
        for (u32 seg : {1u, 4u}) {
            PolyMesh b = PolyMesh::make_box(2.0f, 2.0f, 2.0f);
            const auto edges = b.unique_edges();
            const auto res = b.bevel_edges({edges[0]}, 0.2f, seg);
            CHECK(res.ok);
            check_watertight(b, seg == 1u ? "cube_1edge_s1" : "cube_1edge_s4");
        }
        // 9b. Two adjacent edges sharing a corner on a cube (segments 1 and 4)
        for (u32 seg : {1u, 4u}) {
            PolyMesh b = PolyMesh::make_box(2.0f, 2.0f, 2.0f);
            const auto& top = b.faces[0].verts;
            std::vector<PolyEdge> pair = {PolyEdge::make(top[0], top[1]), PolyEdge::make(top[1], top[2])};
            const auto res = b.bevel_edges(pair, 0.2f, seg);
            CHECK(res.ok);
            check_watertight(b, seg == 1u ? "cube_2adj_s1" : "cube_2adj_s4");
        }
        // 9c. All 4 edges of one cube face (closed ring, segments 1 and 4)
        for (u32 seg : {1u, 4u}) {
            PolyMesh b = PolyMesh::make_box(2.0f, 2.0f, 2.0f);
            const auto& top = b.faces[0].verts;
            std::vector<PolyEdge> ring;
            for (usize i = 0; i < 4; ++i) ring.push_back(PolyEdge::make(top[i], top[(i + 1) % 4]));
            const auto res = b.bevel_edges(ring, 0.18f, seg);
            CHECK(res.ok);
            check_watertight(b, seg == 1u ? "cube_top4_s1" : "cube_top4_s4");
        }
        // 9d. All 12 edges of a cube (valence-3 corners, segments 1 and 4)
        for (u32 seg : {1u, 4u}) {
            PolyMesh b = PolyMesh::make_box(2.0f, 2.0f, 2.0f);
            const auto res = b.bevel_edges(b.unique_edges(), 0.15f, seg);
            CHECK(res.ok);
            check_watertight(b, seg == 1u ? "cube_all12_s1" : "cube_all12_s4");
        }
        // 9e. Single edge on a loop-cut subdivided box (valence-4 interior vertices, segments 1 and 3)
        for (u32 seg : {1u, 3u}) {
            PolyMesh b = PolyMesh::make_box(2.0f, 2.0f, 2.0f);
            const auto lc = b.loop_cut(b.unique_edges()[0], 0.5f, 1u);
            CHECK(lc.ok && !lc.new_edges.empty());
            const auto res = b.bevel_edges({lc.new_edges[0]}, 0.12f, seg);
            CHECK(res.ok);
            check_watertight(b, seg == 1u ? "loopcut_val4_s1" : "loopcut_val4_s3");
        }
        std::printf("bevel_edges: all 10 watertight 2-manifold topology cases passed\n");
    }
    std::printf("poly_mesh_tests: all passed\n");
    return 0;
}
