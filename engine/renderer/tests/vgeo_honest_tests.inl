// ============================================================================================
// Honest VGEO cook tests: the cases that actually break cluster-LOD DAGs.
//   1) OPEN mesh with a REAL UV seam (split vertices, two UV islands) and a non-linear UV map:
//      - every open edge of every LOD cut must lie on the outer border (anything else is a crack),
//      - no triangle may mix the two UV islands (would smear the texture across the seam),
//      - UV interpolation error at triangle centroids is measured per cut (meshopt never creates
//        new vertices, so per-vertex UVs are always exact; distortion shows up INSIDE triangles).
//   2) KITBASH: hundreds of small disconnected closed boxes (flat normals, split vertices):
//      - every cut must stay watertight (0 open edges),
//      - reports how far the DAG can reduce it (border-locked DAGs often cannot).
// Included inside the anonymous namespace of vgeo_tests.cpp (uses CHECK, PosKey, quant_key).
// ============================================================================================

struct HonestCut {
    u32 clusters = 0;
    u32 tris = 0;
    u32 open_edges = 0;
    u32 bad_open_edges = 0;     // open edges NOT on the allowed border
    u32 cross_island_tris = 0;  // triangles whose vertices come from different UV islands
    f32 max_centroid_uv_err = 0.0f;
};

template <class IsBorderEdge, class IslandOf, class ExpectedUv>
HonestCut honest_eval_cut(const VGeoAsset& a, f32 thresh, IsBorderEdge&& is_border, IslandOf&& island_of,
                          ExpectedUv&& expected_uv) {
    HonestCut r;
    std::map<std::pair<PosKey, PosKey>, u32> edges;
    std::map<std::pair<PosKey, PosKey>, std::pair<Vec3, Vec3>> edge_pos;
    for (const VGeoCluster& c : a.clusters) {
        if (!(c.self_error <= thresh && c.parent_error > thresh)) continue;
        ++r.clusters;
        r.tris += c.index_count / 3u;
        for (u32 t = 0; t + 2 < c.index_count; t += 3) {
            const Vertex* v[3];
            for (u32 k = 0; k < 3; ++k) v[k] = &a.vertices[a.indices[c.index_offset + t + k]];
            const int i0 = island_of(*v[0]);
            if (island_of(*v[1]) != i0 || island_of(*v[2]) != i0) ++r.cross_island_tris;
            for (u32 k = 0; k < 3; ++k) {
                PosKey ka = quant_key(v[k]->position), kb = quant_key(v[(k + 1) % 3]->position);
                Vec3 pa = v[k]->position, pb = v[(k + 1) % 3]->position;
                if (kb < ka) { std::swap(ka, kb); std::swap(pa, pb); }
                ++edges[{ka, kb}];
                edge_pos[{ka, kb}] = {pa, pb};
            }
            const Vec3 cp = (v[0]->position + v[1]->position + v[2]->position) * (1.0f / 3.0f);
            const Vec2 cu{(v[0]->uv.x + v[1]->uv.x + v[2]->uv.x) / 3.0f, (v[0]->uv.y + v[1]->uv.y + v[2]->uv.y) / 3.0f};
            Vec2 eu{};
            if (expected_uv(cp, i0, eu)) {
                r.max_centroid_uv_err = std::max(r.max_centroid_uv_err, std::max(std::fabs(cu.x - eu.x), std::fabs(cu.y - eu.y)));
            }
        }
    }
    for (const auto& [k, n] : edges) {
        if (n != 1u) continue;
        ++r.open_edges;
        const auto& pp = edge_pos[k];
        if (!is_border(pp.first, pp.second)) {
            if (r.bad_open_edges < 6 && std::getenv("VGEO_DUMP")) std::printf("      bad edge (%.3f %.3f %.3f)-(%.3f %.3f %.3f)\n", pp.first.x, pp.first.y, pp.first.z, pp.second.x, pp.second.y, pp.second.z);
            ++r.bad_open_edges;
        }
    }
    return r;
}

// Open 20 m x 20 m wavy grid, n x n quads. Left half and right half are separate UV islands
// (vertices on the centre column are duplicated with different UVs = a real seam). v is non-linear.
ModelData make_honest_seam_grid(u32 n) {
    MeshData md;
    const f32 inv = 1.0f / static_cast<f32>(n);
    const u32 half = n / 2u;
    auto make_v = [&](u32 x, u32 z, int island) {
        const f32 fx = static_cast<f32>(x) * inv, fz = static_cast<f32>(z) * inv;
        Vertex v{};
        v.position = {(fx - 0.5f) * 20.0f, 0.6f * std::sin(fx * 12.566f) * std::cos(fz * 12.566f), (fz - 0.5f) * 20.0f};
        v.normal = {0.0f, 1.0f, 0.0f};
        v.color = {1.0f, 1.0f, 1.0f, 0.0f};
        v.uv = {island == 0 ? fx * 2.0f : 5.0f + (fx - 0.5f) * 2.0f, fz * fz * 4.0f};
        return v;
    };
    std::vector<u32> idx_a((n + 1) * (n + 1), ~0u), idx_b((n + 1) * (n + 1), ~0u);
    auto vid = [&](u32 x, u32 z, int island) {
        auto& tab = island == 0 ? idx_a : idx_b;
        u32& slot = tab[z * (n + 1) + x];
        if (slot == ~0u) { slot = static_cast<u32>(md.vertices.size()); md.vertices.push_back(make_v(x, z, island)); }
        return slot;
    };
    for (u32 z = 0; z < n; ++z) {
        for (u32 x = 0; x < n; ++x) {
            const int isl = x < half ? 0 : 1;
            const u32 a = vid(x, z, isl), b = vid(x + 1, z, isl), c = vid(x, z + 1, isl), d = vid(x + 1, z + 1, isl);
            md.indices.insert(md.indices.end(), {a, c, b, b, c, d});
        }
    }
    compute_tangents(md);
    ModelData model;
    ModelPrimitive prim;
    prim.mesh = std::move(md);
    prim.material = 0;
    model.primitives.push_back(std::move(prim));
    model.materials.push_back({});
    return model;
}

ModelData make_honest_kitbash(u32 per_side) {
    MeshData md;
    const MeshData cube = make_cube(0.3f);
    for (u32 z = 0; z < per_side; ++z) {
        for (u32 x = 0; x < per_side; ++x) {
            const f32 ang = static_cast<f32>((x * 7u + z * 13u) % 17u) * 0.31f;
            const Mat4 xf = math::translate({static_cast<f32>(x) * 0.5f, 0.0f, static_cast<f32>(z) * 0.5f}) *
                            math::rotate({0.0f, 1.0f, 0.0f}, ang);
            append(md, cube, xf, {0.7f, 0.7f, 0.7f, 0.0f});
        }
    }
    compute_tangents(md);
    ModelData model;
    ModelPrimitive prim;
    prim.mesh = std::move(md);
    prim.material = 0;
    model.primitives.push_back(std::move(prim));
    model.materials.push_back({});
    return model;
}

void test_honest_open_seam_mesh() {
    ModelData m = make_honest_seam_grid(128); // 32,768 tris, open border, real UV seam
    const VGeoAsset a = cook_vgeo(m, Mat4::identity());
    CHECK(!a.clusters.empty(), "seam grid must cook");
    // An open edge is legitimate only if BOTH endpoints lie on the mesh's outer border (a simplified
    // border may cut a corner); an open edge with an interior endpoint is a crack.
    auto on_border = [](const Vec3& p, const Vec3& q) {
        auto at_border = [](const Vec3& v) {
            return std::fabs(std::fabs(v.x) - 10.0f) < 1e-3f || std::fabs(std::fabs(v.z) - 10.0f) < 1e-3f;
        };
        return at_border(p) && at_border(q);
    };
    auto island = [](const Vertex& v) { return v.uv.x >= 4.0f ? 1 : 0; };
    auto expect = [](const Vec3& p, int isl, Vec2& out) {
        const f32 fx = p.x / 20.0f + 0.5f, fz = p.z / 20.0f + 0.5f;
        out = {isl == 0 ? fx * 2.0f : 5.0f + (fx - 0.5f) * 2.0f, fz * fz * 4.0f};
        return true;
    };
    const f32 thresholds[] = {0.0f, 0.002f, 0.01f, 0.05f, 0.2f, 1.0f, 1e20f};
    std::printf("vgeo_tests[honest]: OPEN seam grid leaf=%u tris, max_level=%u\n", a.leaf_triangles, a.max_level);
    for (f32 th : thresholds) {
        const HonestCut r = honest_eval_cut(a, th, on_border, island, expect);
        std::printf("  thresh=%-8.3g clusters=%5u tris=%6u open=%5u CRACKS(off-border open)=%u cross-island=%u centroid_uv_err=%.4f\n",
                    th, r.clusters, r.tris, r.open_edges, r.bad_open_edges, r.cross_island_tris, r.max_centroid_uv_err);
        CHECK(r.clusters > 0, "open seam grid: every cut must contain clusters");
        CHECK(r.bad_open_edges == 0u, "open seam grid: LOD cut has cracks (open edges away from the mesh border)");
        CHECK(r.cross_island_tris == 0u, "open seam grid: triangle spans two UV islands (texture smear across seam)");
    }
}

void test_honest_kitbash() {
    ModelData m = make_honest_kitbash(20); // 400 closed boxes, 4,800 tris
    const VGeoAsset a = cook_vgeo(m, Mat4::identity());
    CHECK(!a.clusters.empty(), "kitbash must cook");
    auto never_border = [](const Vec3&, const Vec3&) { return false; };
    auto one_island = [](const Vertex&) { return 0; };
    auto no_uv = [](const Vec3&, int, Vec2&) { return false; };
    const f32 thresholds[] = {0.0f, 0.002f, 0.01f, 0.05f, 0.2f, 1.0f, 1e20f};
    std::printf("vgeo_tests[honest]: KITBASH 400 boxes leaf=%u tris, max_level=%u\n", a.leaf_triangles, a.max_level);
    u32 coarsest = 0;
    for (f32 th : thresholds) {
        const HonestCut r = honest_eval_cut(a, th, never_border, one_island, no_uv);
        std::printf("  thresh=%-8.3g clusters=%5u tris=%6u open(CRACKS)=%u\n", th, r.clusters, r.tris, r.open_edges);
        CHECK(r.open_edges == 0u, "kitbash: LOD cut is not watertight (cracks / missing faces)");
        coarsest = r.tris;
    }
    std::printf("  kitbash reduction: leaf %u -> coarsest cut %u tris (%.1f%%)\n", a.leaf_triangles, coarsest,
                100.0 * static_cast<f64>(coarsest) / static_cast<f64>(std::max(a.leaf_triangles, 1u)));
}

void test_honest_closed_sphere() {
    MeshData md = make_icosphere(4);
    for (Vertex& v : md.vertices) {
        v.normal = math::normalize(v.position);
        v.uv = {std::atan2(v.normal.z, v.normal.x) / (2.0f * math::kPi) + 0.5f, std::acos(std::clamp(v.normal.y, -1.0f, 1.0f)) / math::kPi};
    }
    compute_tangents(md);
    ModelData m;
    ModelPrimitive prim;
    prim.mesh = std::move(md);
    prim.material = 0;
    m.primitives.push_back(std::move(prim));
    m.materials.push_back({});
    const VGeoAsset a = cook_vgeo(m, Mat4::identity());
    auto never_border = [](const Vec3&, const Vec3&) { return false; };
    auto one_island = [](const Vertex&) { return 0; };
    auto no_uv = [](const Vec3&, int, Vec2&) { return false; };
    std::printf("vgeo_tests[honest]: CLOSED sphere leaf=%u tris, max_level=%u\n", a.leaf_triangles, a.max_level);
    for (f32 th : {0.0f, 0.002f, 0.01f, 0.05f, 0.2f, 1.0f, 1e20f}) {
        const HonestCut r = honest_eval_cut(a, th, never_border, one_island, no_uv);
        std::printf("  thresh=%-8.3g clusters=%5u tris=%6u open(CRACKS)=%u\n", th, r.clusters, r.tris, r.open_edges);
        CHECK(r.open_edges == 0u, "closed sphere: LOD cut has cracks");
    }
}

void test_honest_flat_open_wall_doorway() {
    // Regression test for architectural flat open-border wall with a doorway cutout alongside a detailed column:
    // the flat wall must NEVER shrink or collapse to 0 triangles at normal viewing thresholds!
    MeshData md;
    auto add_quad = [&](Vec3 p0, Vec3 p1, Vec3 p2, Vec3 p3) {
        const u32 base = static_cast<u32>(md.vertices.size());
        const Vec3 n{0.0f, 0.0f, 1.0f};
        auto mk = [&](Vec3 p) {
            Vertex v{};
            v.position = p;
            v.normal = n;
            v.color = {1.0f, 1.0f, 1.0f, 0.0f};
            v.uv = {p.x * 0.1f, p.y * 0.1f};
            return v;
        };
        md.vertices.push_back(mk(p0));
        md.vertices.push_back(mk(p1));
        md.vertices.push_back(mk(p2));
        md.vertices.push_back(mk(p3));
        md.indices.insert(md.indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
    };
    // 10m x 8m flat wall at z=0 with 2m x 4m central doorway cutout (left pillar, right pillar, top lintel)
    add_quad({-5.0f, 0.0f, 0.0f}, {-1.0f, 0.0f, 0.0f}, {-1.0f, 8.0f, 0.0f}, {-5.0f, 8.0f, 0.0f});
    add_quad({1.0f, 0.0f, 0.0f}, {5.0f, 0.0f, 0.0f}, {5.0f, 8.0f, 0.0f}, {1.0f, 8.0f, 0.0f});
    add_quad({-1.0f, 4.0f, 0.0f}, {1.0f, 4.0f, 0.0f}, {1.0f, 8.0f, 0.0f}, {-1.0f, 8.0f, 0.0f});
    // Add nearby detailed spheres in the same material slice so groups merge & simplify across levels
    const MeshData sph = make_icosphere(3);
    for (int i = 0; i < 4; ++i) {
        append(md, sph, math::translate({-4.0f + static_cast<f32>(i) * 2.6f, 2.0f, -6.0f}), {1.0f, 1.0f, 1.0f, 0.0f});
    }
    compute_tangents(md);
    ModelData m;
    ModelPrimitive prim;
    prim.mesh = std::move(md);
    prim.material = 0;
    m.primitives.push_back(std::move(prim));
    m.materials.push_back({});
    const VGeoAsset a = cook_vgeo(m, Mat4::identity());
    CHECK(!a.clusters.empty(), "flat wall + doorway must cook");
    for (f32 th : {0.0f, 0.005f, 0.02f, 0.1f, 0.5f}) {
        f32 wall_area = 0.0f;
        for (const VGeoCluster& c : a.clusters) {
            if (!(c.self_error <= th && c.parent_error > th)) continue;
            for (u32 t = 0; t + 2 < c.index_count; t += 3) {
                const Vec3& p0 = a.vertices[a.indices[c.index_offset + t + 0]].position;
                const Vec3& p1 = a.vertices[a.indices[c.index_offset + t + 1]].position;
                const Vec3& p2 = a.vertices[a.indices[c.index_offset + t + 2]].position;
                if (std::fabs(p0.z) < 0.05f && std::fabs(p1.z) < 0.05f && std::fabs(p2.z) < 0.05f) {
                    wall_area += 0.5f * math::length(math::cross(p1 - p0, p2 - p0));
                }
            }
        }
        // Full wall area = 4*8 + 4*8 + 2*4 = 72 m^2; must stay intact!
        CHECK(wall_area >= 70.0f, "flat open wall must NOT collapse or vanish at normal LOD thresholds");
    }
    std::printf("vgeo_tests[honest]: FLAT OPEN WALL + DOORWAY preserved intact across LODs (PASS)\n");
}
