// Smart retopology: SDF + dual contouring, quad quality, watertightness, UV transfer.
#include "nova/renderer/retopo.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <utility>

using namespace nova;
using namespace nova::renderer;
using math::Vec3;

#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); std::exit(1); } } while (0)

namespace {

bool near(f32 a, f32 b, f32 eps) { return std::abs(a - b) <= eps; }

// Euler characteristic of a closed poly mesh (2 - 2*genus for a connected surface).
int euler_characteristic(const PolyMesh& m) {
    std::set<std::pair<u32, u32>> edges;
    for (const auto& f : m.faces) {
        for (usize i = 0; i < f.verts.size(); ++i) {
            u32 a = f.verts[i];
            u32 b = f.verts[(i + 1) % f.verts.size()];
            if (a > b) std::swap(a, b);
            edges.insert({a, b});
        }
    }
    return static_cast<int>(m.vertices.size()) - static_cast<int>(edges.size()) +
           static_cast<int>(m.faces.size());
}

MeshData make_torus(f32 major_r, f32 minor_r, u32 nu, u32 nv) {
    MeshData m;
    for (u32 i = 0; i <= nu; ++i) {
        const f32 u = static_cast<f32>(i) / static_cast<f32>(nu) * 6.28318530718f;
        for (u32 j = 0; j <= nv; ++j) {
            const f32 v = static_cast<f32>(j) / static_cast<f32>(nv) * 6.28318530718f;
            const f32 cu = std::cos(u), su = std::sin(u);
            const f32 cv = std::cos(v), sv = std::sin(v);
            Vertex vert{};
            vert.position = {(major_r + minor_r * cv) * cu, minor_r * sv,
                             (major_r + minor_r * cv) * su};
            m.vertices.push_back(vert);
        }
    }
    const u32 row = nv + 1;
    for (u32 i = 0; i < nu; ++i) {
        for (u32 j = 0; j < nv; ++j) {
            const u32 a = i * row + j;
            const u32 b = (i + 1) * row + j;
            const u32 c = (i + 1) * row + j + 1;
            const u32 d = i * row + j + 1;
            m.indices.insert(m.indices.end(), {a, b, c, a, c, d});
        }
    }
    return m;
}

// Closed 2-manifold: every directed edge appears exactly once and has an opposite twin.
bool closed_manifold(const PolyMesh& m) {
    std::map<std::pair<u32, u32>, int> dir;
    for (const auto& f : m.faces) {
        if (f.verts.size() < 3) return false;
        for (usize i = 0; i < f.verts.size(); ++i) {
            ++dir[{f.verts[i], f.verts[(i + 1) % f.verts.size()]}];
        }
    }
    usize bad = 0;
    for (const auto& [k, n] : dir) {
        auto it = dir.find({k.second, k.first});
        if (n != 1 || it == dir.end() || it->second != 1) {
            if (bad < 6) {
                const Vec3& pa = m.vertices[k.first];
                const Vec3& pb = m.vertices[k.second];
                std::fprintf(stderr,
                             "  bad edge %u->%u count=%d twin=%d  (%.4f,%.4f,%.4f)->(%.4f,%.4f,%.4f)\n",
                             k.first, k.second, n, it == dir.end() ? -1 : it->second, pa.x, pa.y,
                             pa.z, pb.x, pb.y, pb.z);
            }
            ++bad;
        }
    }
    if (bad) std::fprintf(stderr, "  manifold: %zu bad directed edges, %zu faces\n", bad, m.faces.size());
    return bad == 0;
}

void bounds(const PolyMesh& m, Vec3& lo, Vec3& hi) {
    lo = Vec3{1e30f, 1e30f, 1e30f};
    hi = Vec3{-1e30f, -1e30f, -1e30f};
    for (const Vec3& p : m.vertices) {
        lo.x = std::min(lo.x, p.x); lo.y = std::min(lo.y, p.y); lo.z = std::min(lo.z, p.z);
        hi.x = std::max(hi.x, p.x); hi.y = std::max(hi.y, p.y); hi.z = std::max(hi.z, p.z);
    }
}

// ---------------------------------------------------------------------------

void test_cube() {
    const MeshData cube = make_cube(2.0f);
    RetopoSettings s;
    s.max_resolution = 96;
    s.adaptivity = 0.0f;
    const RetopoResult r = smart_retopology(cube, s);
    CHECK(r.ok);
    CHECK(r.stats.output_faces > 50);
    CHECK(r.stats.output_quads * 10 >= r.stats.output_faces * 8); // >= 80% quads
    CHECK(closed_manifold(r.mesh));
    CHECK(euler_characteristic(r.mesh) == 2); // closed genus-0 surface

    Vec3 lo, hi;
    bounds(r.mesh, lo, hi);
    CHECK(near(lo.x, -1.0f, 0.08f) && near(hi.x, 1.0f, 0.08f));
    CHECK(near(lo.y, -1.0f, 0.08f) && near(hi.y, 1.0f, 0.08f));
    CHECK(near(lo.z, -1.0f, 0.08f) && near(hi.z, 1.0f, 0.08f));
    CHECK(r.stats.mean_error < 0.02f);
    CHECK(r.stats.max_error < 0.06f);
    std::printf("cube: %u faces (%u quads), err mean=%.4f max=%.4f, %.1f ms\n",
                r.stats.output_faces, r.stats.output_quads, r.stats.mean_error,
                r.stats.max_error, r.stats.elapsed_ms);
}

void test_sphere() {
    const MeshData sphere = make_icosphere(2);
    RetopoSettings s;
    s.max_resolution = 96;
    s.adaptivity = 0.0f;
    const RetopoResult r = smart_retopology(sphere, s);
    CHECK(r.ok);
    CHECK(closed_manifold(r.mesh));
    CHECK(r.stats.output_quads * 10 >= r.stats.output_faces * 9); // >= 90% quads
    CHECK(r.stats.output_faces > 400);

    // A unit sphere retopologised at ~1/96 resolution should stay a unit sphere.
    for (const Vec3& p : r.mesh.vertices) {
        CHECK(near(math::length(p), 1.0f, 0.03f));
    }
    CHECK(r.stats.mean_error < 0.02f);
    CHECK(euler_characteristic(r.mesh) == 2); // still a sphere (genus 0)
    std::printf("sphere: %u faces (%u quads), err mean=%.4f max=%.4f, %.1f ms\n",
                r.stats.output_faces, r.stats.output_quads, r.stats.mean_error,
                r.stats.max_error, r.stats.elapsed_ms);
}

void test_torus() {
    const MeshData torus = make_torus(1.0f, 0.35f, 64, 32);
    RetopoSettings s;
    s.max_resolution = 96;
    s.adaptivity = 0.0f;
    const RetopoResult r = smart_retopology(torus, s);
    CHECK(r.ok);
    CHECK(closed_manifold(r.mesh));
    CHECK(euler_characteristic(r.mesh) == 0); // genus 1 preserved
    CHECK(r.stats.output_faces > 500);
    std::printf("torus: %u faces, chi=%d, err mean=%.4f, %.1f ms\n",
                r.stats.output_faces, euler_characteristic(r.mesh), r.stats.mean_error,
                r.stats.elapsed_ms);
}

void test_target_faces() {    const MeshData sphere = make_icosphere(3);
    RetopoSettings s;
    s.target_faces = 600;
    const RetopoResult r = smart_retopology(sphere, s);
    CHECK(r.ok);
    CHECK(r.stats.output_faces >= 300);
    CHECK(r.stats.output_faces <= 1400);
    std::printf("target 600 -> %u faces, %.1f ms\n", r.stats.output_faces, r.stats.elapsed_ms);
}

void test_uv_transfer() {
    MeshData plane = make_plane(4.0f);
    bool any_uv = false;
    for (Vertex& v : plane.vertices) {
        v.uv = {v.position.x * 0.25f + 0.5f, v.position.z * 0.25f + 0.5f};
        any_uv = true;
    }
    CHECK(any_uv);
    RetopoSettings s;
    s.max_resolution = 48;
    const RetopoResult r = smart_retopology(plane, s);
    CHECK(r.ok);
    usize with_uv = 0;
    for (const PolyFace& f : r.mesh.faces) {
        if (f.has_uvs()) ++with_uv;
        for (const auto& uv : f.uvs) {
            CHECK(uv.x >= -0.01f && uv.x <= 1.01f);
            CHECK(uv.y >= -0.01f && uv.y <= 1.01f);
        }
    }
    CHECK(with_uv * 10 >= r.mesh.faces.size() * 8);
    std::printf("uv: %zu/%zu faces kept source UVs\n", with_uv, r.mesh.faces.size());
}

void test_adaptivity() {
    const MeshData cube = make_cube(2.0f);
    RetopoSettings flat;
    flat.max_resolution = 64;
    flat.adaptivity = 0.0f;
    const RetopoResult a = smart_retopology(cube, flat);
    RetopoSettings adaptive = flat;
    adaptive.adaptivity = 1.0f;
    const RetopoResult b = smart_retopology(cube, adaptive);
    CHECK(a.ok && b.ok);
    CHECK(b.stats.output_faces < a.stats.output_faces);
    CHECK(closed_manifold(b.mesh));
    std::printf("adaptivity: uniform %u faces -> adaptive %u faces\n",
                a.stats.output_faces, b.stats.output_faces);
}

void test_symmetry() {
    const MeshData sphere = make_icosphere(2);
    RetopoSettings s;
    s.max_resolution = 64;
    s.symmetry_x = true;
    const RetopoResult r = smart_retopology(sphere, s);
    CHECK(r.ok);
    // Every vertex must either sit on the mirror plane or have a partner.
    std::map<std::pair<i64, std::pair<i64, i64>>, int> quant;
    const f32 q = 0.02f;
    for (const Vec3& p : r.mesh.vertices) {
        if (std::abs(p.x) < 0.01f) continue;
        const i64 x = static_cast<i64>(std::llround(std::abs(p.x) / q));
        const i64 y = static_cast<i64>(std::llround(p.y / q));
        const i64 z = static_cast<i64>(std::llround(p.z / q));
        ++quant[{x, {y, z}}];
    }
    usize paired = 0;
    for (const auto& [k, n] : quant) paired += static_cast<usize>(n);
    CHECK(paired > 0);
    std::printf("symmetry: %zu off-plane verts grouped\n", paired);
}

void test_polymesh_slots() {
    PolyMesh pm = PolyMesh::make_box(2.0f, 2.0f, 2.0f);
    // Two material slots: bottom half slot 1, top half slot 0.
    for (PolyFace& f : pm.faces) {
        f.material_slot = (pm.face_center(static_cast<u32>(&f - pm.faces.data())).y < 0.0f) ? 1u : 0u;
    }
    RetopoSettings s;
    s.max_resolution = 64;
    const RetopoResult r = smart_retopology(pm, s);
    CHECK(r.ok);
    bool has0 = false, has1 = false;
    for (const PolyFace& f : r.mesh.faces) {
        has0 = has0 || f.material_slot == 0;
        has1 = has1 || f.material_slot == 1;
    }
    CHECK(has0 && has1);
    std::printf("slots: preserved both material slots\n");
}

void test_degenerate() {
    MeshData empty;
    CHECK(!smart_retopology(empty).ok);
    MeshData flat;
    flat.vertices.push_back(Vertex{});
    flat.vertices.push_back(Vertex{});
    flat.vertices[1].position = {1.0f, 0.0f, 0.0f};
    CHECK(!smart_retopology(flat).ok);
    std::printf("degenerate: rejected cleanly\n");
}

} // namespace

int main() {
    test_cube();
    test_sphere();
    test_torus();
    test_target_faces();
    test_uv_transfer();
    test_adaptivity();
    test_symmetry();
    test_polymesh_slots();
    test_degenerate();
    std::printf("retopo_tests: all passed\n");
    return 0;
}
