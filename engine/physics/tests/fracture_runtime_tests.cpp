#include "nova/physics/fracture.hpp"
#include "nova/physics/fracture_bridge.hpp"
#include "nova/physics/fracture_runtime.hpp"
#include "nova/physics/mass_properties.hpp"

#include <array>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <chrono>
#include <map>

using namespace nova;
using namespace nova::physics;
using math::Vec3;

#ifdef NOVA_FRACTURE_TEST_STUBS
std::string FractureAsset::validate() const { return {}; }
f64 FractureAsset::total_piece_volume() const noexcept {
    f64 v = 0;
    for (const auto& p : pieces) v += p.mass.volume;
    return v;
}
#endif

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)
static bool near(double a, double b, double tol) { return std::abs(a - b) <= tol; }

using Cell = std::array<int, 3>;

// Unit-lattice cubes of edge `size` at integer cells; bonds between face neighbours.
static std::shared_ptr<FractureAsset> make_cells(const std::vector<Cell>& cells, f32 size,
                                                 const FractureMaterialSpec& mat) {
    auto a = std::make_shared<FractureAsset>();
    a->material = mat;
    const f32 h = size * 0.5f;
    const u32 f[12][3] = {{0,2,1},{1,2,3},{4,5,6},{5,7,6},{0,1,4},{1,5,4},{2,6,3},{3,6,7},{0,4,2},{2,4,6},{1,3,5},{3,7,5}};
    std::map<Cell, u32> index;
    for (const Cell& c : cells) {
        FracturePiece p;
        const Vec3 ctr{(c[0] + 0.5f) * size, (c[1] + 0.5f) * size, (c[2] + 0.5f) * size};
        for (int k = 0; k < 8; ++k)
            p.vertices.push_back({ctr.x + ((k & 1) ? h : -h), ctr.y + ((k & 2) ? h : -h), ctr.z + ((k & 4) ? h : -h)});
        for (auto& t : f) for (u32 v : t) p.indices.push_back(v);
        p.mass = compute_mass_properties(p.vertices, p.indices);
        // Complete per-triangle data so the asset passes the real FractureAsset::validate().
        p.triangle_interior.assign(p.indices.size() / 3u, 0u);
        for (usize t = 0; t < p.indices.size(); t += 3u) {
            const Vec3 a0 = p.vertices[p.indices[t]], a1 = p.vertices[p.indices[t + 1u]], a2 = p.vertices[p.indices[t + 2u]];
            const Vec3 n = nova::math::normalize(nova::math::cross(a1 - a0, a2 - a0));
            for (usize k = 0; k < 3u; ++k)
                p.render_vertices.push_back({p.vertices[p.indices[t + k]], n, {0.0f, 0.0f}, {1.0f, 0.0f, 0.0f, 1.0f}, 0u});
        }
        p.bounds_min = ctr - Vec3{h, h, h};
        p.bounds_max = ctr + Vec3{h, h, h};
        p.exterior_area = 6.0f * size * size;
        p.total_area = p.exterior_area;
        index[c] = static_cast<u32>(a->pieces.size());
        a->pieces.push_back(std::move(p));
    }
    for (const auto& [c, i] : index) {
        for (int ax = 0; ax < 3; ++ax) {
            Cell n = c;
            n[ax] += 1;
            const auto it = index.find(n);
            if (it == index.end()) continue;
            FractureBond b;
            b.a = i;
            b.b = it->second;
            b.area = size * size;
            Vec3 ctr{(c[0] + 0.5f) * size, (c[1] + 0.5f) * size, (c[2] + 0.5f) * size};
            Vec3 nrm{};
            (ax == 0 ? nrm.x : ax == 1 ? nrm.y : nrm.z) = 1.0f;
            b.centroid = ctr + nrm * h;
            b.normal = nrm;
            a->bonds.push_back(b);
        }
    }
    std::sort(a->bonds.begin(), a->bonds.end(), [](const FractureBond& x, const FractureBond& y) {
        return x.a != y.a ? x.a < y.a : x.b < y.b;
    });
    a->source_volume = a->total_piece_volume();
    if (const std::string err = a->validate(); !err.empty()) std::printf("fixture invalid: %s\n", err.c_str());
    return a;
}

static FractureMaterialSpec strong() {
    FractureMaterialSpec m;
    m.density = 2400.0f; m.tensile_strength = 1.0e6f; m.fracture_energy = 100.0f; m.fatigue_threshold = 0.5f;
    return m;
}

static FractureInstanceId add(FractureSystem& s, std::shared_ptr<FractureAsset> a, bool ground = true) {
    FractureInstanceDesc d;
    d.asset = std::move(a);
    d.anchor_to_ground = ground;
    return s.add_instance(d);
}

static void t_column() {
    FractureMaterialSpec m; // defaults: concrete-like 3e6 Pa
    auto a = make_cells({{0,0,0},{0,1,0},{0,2,0},{0,3,0}}, 1.0f, m);
    FractureSystem s;
    const auto id = add(s, a);
    s.update();
    // Worst bond carries 3 cubes: 3*2400*9.81 = 70632 N << 3e6 N.
    CHECK(id == 1);
    CHECK(s.bond_breaks().empty());
    CHECK(s.clusters_of(id).size() == 1);
    CHECK(s.cluster_changes().size() == 1 && s.cluster_changes()[0].removed == 0);
    const FractureCluster* c = s.cluster(s.clusters_of(id)[0]);
    CHECK(c && c->anchored && c->pieces.size() == 4 && near(c->mass_kg, 9600.0, 1e-2));
    CHECK(s.stats().intact_bonds == 3 && s.stats().instances == 1 && s.stats().clusters == 1);
    CHECK(!s.cluster_changes().empty());
    s.update();
    CHECK(s.cluster_changes().empty()); // events cleared
}

static void t_cantilever() {
    // Column {0:(0,0,0), 1:(0,1,0)} + arm {2:(1,1,0), 3:(2,1,0)}; cell order is sorted by map key.
    FractureMaterialSpec m = strong();
    m.tensile_strength = 60000.0f; // 60 kPa: very weak, so the arm cannot cantilever
    auto a = make_cells({{0,0,0},{0,1,0},{1,1,0},{2,1,0}}, 1.0f, m);
    // Load-path model: the column top (1) BEARS on (0): axial 3 cubes = 70.6 kN << crushing 10 x 60 kPa x 1 m^2,
    // so it holds. The arm hangs on the SIDE contact 1-2: moment = 2 cubes (47.1 kN) x 1 m lever = 47.1 kN m
    // >> bending capacity 60 kPa x 1^1.5 / 6 = 10 kN m -> the arm breaks off at its root, as ONE body.
    FractureSystem s;
    const auto id = add(s, a);
    s.update();
    CHECK(s.bond_breaks().size() == 1 && s.bond_breaks()[0].cause == FractureBondBreak::Cause::Support);
    CHECK(s.clusters_of(id).size() == 2);
    const auto arm = s.cluster(s.cluster_of_piece(id, 2));
    const auto col = s.cluster(s.cluster_of_piece(id, 0));
    CHECK(arm && col && arm != col && s.cluster_of_piece(id, 3) == arm->id && s.cluster_of_piece(id, 1) == col->id);
    CHECK(!arm->anchored && col->anchored);
    CHECK(s.cluster_changes().size() == 1 && s.cluster_changes()[0].created.size() == 2);
    CHECK(near(arm->mass_kg, 4800.0, 1e-2));
    CHECK(near(col->mass_kg, 4800.0, 1e-2));
    CHECK(near(arm->mass.center_of_mass.x, 2.0, 1e-4) && near(arm->mass.center_of_mass.y, 1.5, 1e-4));
    const Vec3 b = s.bond_breaks()[0].position;
    CHECK(near(b.x, 1.0, 1e-5) && near(b.y, 1.5, 1e-5) && near(b.z, 0.5, 1e-5)); // face between cubes 1 and 2
    CHECK(near(s.bond_breaks()[0].energy, 100.0, 1e-3));                       // fracture_energy 100 * 1 m^2
    // Strong concrete (3 MPa): the same 2 m arm holds (47 kN m < 500 kN m).
    FractureSystem s2;
    const auto id2 = add(s2, make_cells({{0,0,0},{0,1,0},{1,1,0},{2,1,0}}, 1.0f, FractureMaterialSpec{}));
    s2.update();
    CHECK(s2.bond_breaks().empty() && s2.clusters_of(id2).size() == 1);
}

static void t_contact() {
    // Column of 3 anchored cubes, strong material: Fmax = 1e6 N per bond, fatigue threshold 0.5.
    auto a = make_cells({{0,0,0},{0,1,0},{0,2,0}}, 1.0f, strong());
    FractureSystem s;
    const auto id = add(s, a);
    s.update();
    const auto c0 = s.clusters_of(id)[0];
    const Vec3 top{0.5f, 2.5f, 0.5f};
    // J=0.1e6, tau=1 -> F=1e5 -> s=0.1 < thr: nothing, no damage.
    s.apply_contact_impulse(c0, top, {1e5f, 0, 0}, 1.0f);
    s.update();
    CHECK(s.bond_breaks().empty() && s.bond_damage(id, 1) == 0.0f);
    // s=0.75 -> damage += (0.75-0.5)/(0.5) = 0.5 per hit; second hit reaches 1.0 -> Fatigue.
    s.apply_contact_impulse(c0, top, {7.5e5f, 0, 0}, 1.0f);
    s.update();
    CHECK(s.bond_breaks().empty() && near(s.bond_damage(id, 1), 0.5, 1e-6));
    s.apply_contact_impulse(c0, top, {0, 7.5e5f, 0}, 1.0f);
    s.update();
    CHECK(s.bond_breaks().size() == 1 && s.bond_breaks()[0].cause == FractureBondBreak::Cause::Fatigue);
    CHECK(!s.bond_breaks().empty() && s.bond_breaks()[0].bond == 1 && !s.bond_intact(id, 1)); // bond 1 = pieces (1,2)
    CHECK(s.cluster_changes().size() == 1 && s.cluster_changes()[0].removed == c0 &&
          s.cluster_changes()[0].created.size() == 2);
    CHECK(s.clusters_of(id).size() == 2);
    CHECK(!s.cluster(s.cluster_of_piece(id, 2))->anchored);

    // Overload on a fresh system: F = 1.2e6 (J 0.6e6 over 0.5 s) -> s=1.2 -> Overload.
    FractureSystem s2;
    const auto id2 = add(s2, a);
    s2.update();
    s2.apply_contact_impulse(s2.clusters_of(id2)[0], top, {0.6e6f, 0, 0}, 0.5f);
    s2.update();
    CHECK(s2.bond_breaks().size() == 1 && s2.bond_breaks()[0].cause == FractureBondBreak::Cause::Overload);
    CHECK(s2.bond_breaks()[0].bond == 1);
    // Duration clamps to min_contact_duration (1/240 s): J=1000 -> F=240000 -> s=0.24 no damage.
    FractureSystem s3;
    const auto id3 = add(s3, a);
    s3.update();
    s3.apply_contact_impulse(s3.clusters_of(id3)[0], top, {1000.0f, 0, 0}, 0.0f);
    s3.update();
    CHECK(s3.bond_breaks().empty());
    // Middle piece shares force by area between its two bonds: F=1.2e6 -> 0.6e6 each -> s=0.6.
    s3.apply_contact_impulse(s3.clusters_of(id3)[0], {0.5f, 1.5f, 0.5f}, {1.2e6f, 0, 0}, 1.0f);
    s3.update();
    CHECK(s3.bond_breaks().empty() && near(s3.bond_damage(id3, 0), 0.2, 1e-6) &&
          near(s3.bond_damage(id3, 1), 0.2, 1e-6)); // (0.6-0.5)/0.5
}

static void t_blast() {
    FractureMaterialSpec m = strong();
    m.fatigue_threshold = 0.35f;
    auto a = make_cells({{0,0,0},{1,0,0},{2,0,0},{3,0,0},{4,0,0}}, 1.0f, m);
    FractureSystem s;
    const auto id = add(s, a);
    s.update();
    CHECK(s.clusters_of(id).size() == 1);
    // Centre on piece 0, R=1.5, p0=1e6, exterior 6 m^2.
    // piece0: d=0 -> p=1e6 -> F=6e6 on bond 0 (0-1) -> s=6 break.
    // piece1: d=1 -> p=1e6*(1/3)^2=111111 -> F=666667 on bond 1 (1-2) -> s=0.6667
    //         damage=(0.6667-0.35)/0.65=0.48718. piece2 d=2 > R untouched.
    s.apply_blast({0.5f, 0.5f, 0.5f}, 1.5f, 1.0e6f);
    s.update();
    CHECK(s.bond_breaks().size() == 1 && s.bond_breaks()[0].bond == 0);
    CHECK(!s.bond_intact(id, 0) && s.bond_intact(id, 1));
    CHECK(near(s.bond_damage(id, 1), 0.48718, 1e-4));
    CHECK(s.bond_damage(id, 2) == 0.0f && s.bond_damage(id, 3) == 0.0f);
    CHECK(s.clusters_of(id).size() == 2);
}

static void t_projectile() {
    FractureMaterialSpec m = strong();
    auto a = make_cells({{0,0,0},{1,0,0},{2,0,0},{3,0,0}}, 1.0f, m);
    FractureSystem s;
    const auto id = add(s, a);
    s.update();
    const auto c = s.clusters_of(id)[0];
    // Point (1.25,.5,.5) r=1: bond0 centroid x=1 -> d=.25, w=.5625; bond1 x=2 -> d=.75, w=.0625;
    // bond2 d=1.75 out. Fractions 0.9 / 0.1. E_max = 100*1 = 100 J.
    s.apply_projectile(c, {1.25f, 0.5f, 0.5f}, 100.0f, 1.0f);
    s.update();
    CHECK(s.bond_breaks().empty());
    CHECK(near(s.bond_damage(id, 0), 0.9, 1e-5) && near(s.bond_damage(id, 1), 0.1, 1e-5) && s.bond_damage(id, 2) == 0.0f);
    // +12 J: bond0 += 10.8 -> 100.8 >= 100 break (Energy); bond1 = 11.2.
    s.apply_projectile(c, {1.25f, 0.5f, 0.5f}, 12.0f, 1.0f);
    s.update();
    CHECK(s.bond_breaks().size() == 1 && s.bond_breaks()[0].bond == 0 &&
          s.bond_breaks()[0].cause == FractureBondBreak::Cause::Energy);
    CHECK(near(s.bond_damage(id, 1), 0.112, 1e-5));
    // Out-of-range falls back to the nearest piece's bonds: piece 3 has bond 2 only.
    const auto c2 = s.cluster_of_piece(id, 3);
    s.apply_projectile(c2, {4.5f, 0.5f, 0.5f}, 40.0f, 0.1f);
    s.update();
    CHECK(near(s.bond_damage(id, 2), 0.4, 1e-5));
}


// Bending: a 3 m concrete arm on a 1 m^2 joint. Axially the joint could hold 300 t, so the old pure
// tension check kept it floating; its bending capacity (3 MPa * 1^1.5 / 6 = 500 kN m) is exceeded by
// the arm's moment (3 cubes * 2400 kg * 9.81 * 2 m lever = 141 kN m)? No -> holds. A 9 m arm
// (9 * 2400 * 9.81 * 5 m = 1.06 MN m) must fail.
static void t_bending() {
    FractureMaterialSpec m; // concrete 3 MPa
    auto make_arm = [&](int len) {
        std::vector<Cell> cells{{0,0,0}, {0,1,0}};
        for (int i = 1; i <= len; ++i) cells.push_back({i, 1, 0});
        return make_cells(cells, 1.0f, m);
    };
    FractureSystem s;
    const auto id = add(s, make_arm(3));
    s.update();
    CHECK(s.bond_breaks().empty() && s.clusters_of(id).size() == 1);
    FractureSystem s2;
    const auto id2 = add(s2, make_arm(9));
    s2.update();
    CHECK(!s2.bond_breaks().empty() && s2.bond_breaks()[0].cause == FractureBondBreak::Cause::Support);
    CHECK(s2.clusters_of(id2).size() == 2);
    // Detached at the root: the whole arm (+ column top) falls as one body.
    CHECK(s2.cluster_of_piece(id2, 2) == s2.cluster_of_piece(id2, 10));
    CHECK(!s2.cluster(s2.cluster_of_piece(id2, 10))->anchored);
}

// Kinney & Graham sanity against published free-air TNT values.
static void t_blast_physics() {
    // 1 kg TNT at 3 m (Z = 3): side-on ~80 kPa, impulse ~60-70 Pa s.
    CHECK(near(blast_overpressure_pa(3.0), 82e3, 8e3));
    CHECK(near(blast_impulse_pa_s(3.0, 1.0), 63.0, 6.0));
    // Z = 1: ~1 MPa side-on. Acoustic limit of reflection = 2, strong shock -> 8.
    CHECK(near(blast_overpressure_pa(1.0), 1.0e6, 0.15e6));
    CHECK(near(blast_reflection_coefficient(10.0), 2.0, 1e-3));
    CHECK(blast_reflection_coefficient(1e9) > 7.9);
    // Monotonic in distance.
    CHECK(blast_overpressure_pa(2.0) > blast_overpressure_pa(4.0));
}

// A free-standing 1 m concrete column of 0.5 m cubes: 1 kg TNT 10 m away does nothing; 5 kg at 0.6 m
// tears the near pieces loose AND throws them away from the charge (debris momentum reported).
static void t_explosion() {
    FractureMaterialSpec m;
    std::vector<Cell> cells;
    for (int y = 0; y < 4; ++y) for (int x = 0; x < 2; ++x) cells.push_back({x, y, 0});
    auto a = make_cells(cells, 0.5f, m);
    FractureSystem s;
    const auto id = add(s, a);
    s.update();
    s.apply_explosion({0.5f, 1.0f, 10.25f}, 1.0f);
    s.update();
    CHECK(s.bond_breaks().empty() && s.clusters_of(id).size() == 1);
    s.apply_explosion({0.5f, 1.0f, 0.85f}, 5.0f);
    s.update();
    CHECK(!s.bond_breaks().empty());
    CHECK(s.clusters_of(id).size() >= 2);
    bool thrown_away = false;
    for (const FractureClusterImpulse& imp : s.cluster_impulses()) {
        const FractureCluster* c = s.cluster(imp.cluster);
        CHECK(c && !c->anchored);
        if (imp.linear.z < 0.0f) thrown_away = true; // charge at +z -> debris pushed to -z
    }
    CHECK(thrown_away);
}

// Rifle (3.3 kJ) on concrete: chips (damage) but no breach; on glass it shatters.
static void t_ballistic() {
    FractureMaterialSpec m; // concrete
    auto a = make_cells({{0,0,0},{0,1,0},{0,2,0}}, 0.5f, m);
    FractureSystem s;
    const auto id = add(s, a);
    s.update();
    const auto c = s.clusters_of(id)[0];
    for (int i = 0; i < 10; ++i) s.apply_ballistic_impact(c, {0.25f, 0.75f, 0.5f}, {0, 0, -1}, 3300.0f);
    s.update();
    CHECK(s.bond_breaks().empty());
    CHECK(s.bond_damage(id, 0) > 0.0f);
    FractureMaterialSpec glass = fracture_material(FractureMaterialPreset::Glass);
    auto g = make_cells({{0,0,0},{1,0,0},{2,0,0}}, 0.3f, glass);
    FractureSystem s2;
    const auto id2 = add(s2, g, false);
    s2.update();
    s2.apply_ballistic_impact(s2.clusters_of(id2)[0], {0.45f, 0.15f, 0.3f}, {0, 0, -1}, 3300.0f);
    s2.update();
    CHECK(!s2.bond_breaks().empty());
}

// Regression: the studio's 4-storey Voronoi tower (walls with windows, slabs) must stand under its own
// weight with the bending-aware load path, and a 5 kg TNT charge 1 m from the facade must breach it.
static void t_tower() {
    const int kStories = 4;
    const f32 kStoryH = 2.25f, kSlabH = 0.24f, kHalfW = 2.2f, kT = 0.28f, kWinH = 1.18f, kSillH = 0.42f, kPierW = 0.88f;
    std::vector<ConvexMesh> parts;
    auto add_part = [&](Vec3 c, Vec3 h) { parts.push_back(make_box_mesh(h, c)); };
    for (int st = 0; st < kStories; ++st) {
        const f32 y0 = st * kStoryH, wy0 = y0 + kSillH, wy1 = wy0 + kWinH, hh = (y0 + kStoryH - kSlabH) - wy1;
        for (int side : {-1, 1}) {
            const f32 z = side * (kHalfW - kT * 0.5f);
            add_part({0, y0 + kSillH * 0.5f, z}, {kHalfW, kSillH * 0.5f, kT * 0.5f});
            add_part({-kHalfW + kPierW * 0.5f, wy0 + kWinH * 0.5f, z}, {kPierW * 0.5f, kWinH * 0.5f, kT * 0.5f});
            add_part({0, wy0 + kWinH * 0.5f, z}, {0.34f, kWinH * 0.5f, kT * 0.5f});
            add_part({kHalfW - kPierW * 0.5f, wy0 + kWinH * 0.5f, z}, {kPierW * 0.5f, kWinH * 0.5f, kT * 0.5f});
            if (hh > 0.05f) add_part({0, wy1 + hh * 0.5f, z}, {kHalfW, hh * 0.5f, kT * 0.5f});
        }
        const f32 is = kHalfW - kT;
        for (int side : {-1, 1}) {
            const f32 x = side * (kHalfW - kT * 0.5f);
            add_part({x, y0 + kSillH * 0.5f, 0}, {kT * 0.5f, kSillH * 0.5f, is});
            add_part({x, wy0 + kWinH * 0.5f, -is + 0.34f}, {kT * 0.5f, kWinH * 0.5f, 0.34f});
            add_part({x, wy0 + kWinH * 0.5f, 0}, {kT * 0.5f, kWinH * 0.5f, 0.34f});
            add_part({x, wy0 + kWinH * 0.5f, is - 0.34f}, {kT * 0.5f, kWinH * 0.5f, 0.34f});
            if (hh > 0.05f) add_part({x, wy1 + hh * 0.5f, 0}, {kT * 0.5f, hh * 0.5f, is});
        }
        add_part({0, y0 + kStoryH - kSlabH * 0.5f, 0}, {kHalfW, kSlabH * 0.5f, kHalfW});
    }
    FractureParams fp;
    fp.pattern = FracturePattern::Clustered;
    fp.cell_count = 220;
    fp.seed = 0x400D1000ull;
    fp.impact_point = {-1.2f, 1.8f, kHalfW};
    fp.impact_radius = 2.6f;
    auto a = std::make_shared<FractureAsset>();
    CHECK(fracture(parts, fp, fracture_material(FractureMaterialPreset::Concrete), *a));
    FractureInstanceDesc d;
    d.asset = a;
    d.anchor_tolerance = 0.06f;
    FractureSystem s;
    const auto id = s.add_instance(d);
    usize breaks = 0;
    for (int i = 0; i < 6; ++i) { s.update(); breaks += s.bond_breaks().size(); }
    CHECK(breaks == 0 && s.clusters_of(id).size() == 1);
    s.apply_explosion({-1.2f, 1.5f, kHalfW + 1.0f}, 5.0f);
    s.update();
    CHECK(!s.bond_breaks().empty() && s.clusters_of(id).size() >= 2 && !s.cluster_impulses().empty());
}

static void t_cap() {
    FractureSystem::Config cfg;
    cfg.max_bonds_broken_per_update = 2;
    FractureSystem s(cfg);
    auto a = make_cells({{0,0,0},{1,0,0},{2,0,0},{3,0,0},{4,0,0}}, 1.0f, strong());
    const auto id = add(s, a, false);
    s.update();
    const auto c = s.clusters_of(id)[0];
    s.apply_contact_impulse(c, {0.5f, 0.5f, 0.5f}, {2e6f, 0, 0}, 1.0f); // breaks bond 0
    s.apply_contact_impulse(c, {4.5f, 0.5f, 0.5f}, {2e6f, 0, 0}, 1.0f); // breaks bond 3
    s.apply_contact_impulse(c, {2.5f, 0.5f, 0.5f}, {4e6f, 0, 0}, 1.0f); // 2e6 on bonds 1,2
    s.update();
    CHECK(s.bond_breaks().size() == 2 && s.stats().bonds_broken_last_update == 2);
    CHECK(s.bond_intact(id, 1) && s.bond_intact(id, 2));
    s.update(); // third load carried over (cluster was replaced; fallback piece used)
    CHECK(s.bond_breaks().size() == 2 && !s.bond_intact(id, 1) && !s.bond_intact(id, 2));
    CHECK(s.clusters_of(id).size() == 5);
    CHECK(s.stats().broken_bonds == 4 && s.stats().intact_bonds == 0);
}

static std::string dump(const FractureSystem& s) {
    std::string o;
    char buf[160];
    for (const auto& b : s.bond_breaks()) {
        std::snprintf(buf, sizeof buf, "B%u %u %.6f %.6f %.6f %d|", b.instance, b.bond, b.position.x, b.position.y,
                      b.position.z, static_cast<int>(b.cause));
        o += buf;
    }
    for (const auto& c : s.cluster_changes()) {
        std::snprintf(buf, sizeof buf, "C%u %u:", c.instance, c.removed);
        o += buf;
        for (auto x : c.created) o += std::to_string(x) + ",";
        o += "|";
    }
    return o;
}

static void t_determinism() {
    FractureMaterialSpec m = strong();
    m.tensile_strength = 4.0e4f;
    std::vector<Cell> cells;
    for (int x = 0; x < 6; ++x) for (int y = 0; y < 4; ++y) for (int z = 0; z < 3; ++z) cells.push_back({x, y, z});
    auto a = make_cells(cells, 0.5f, m);
    std::string out[2];
    for (int run = 0; run < 2; ++run) {
        FractureSystem s;
        const auto id = add(s, a);
        s.update();
        out[run] += dump(s);
        for (int i = 0; i < 4; ++i) {
            s.apply_blast({1.0f + 0.3f * i, 0.5f, 0.7f}, 1.2f, 3e5f);
            s.apply_projectile(s.cluster_of_piece(id, 30), {1.5f, 1.0f, 0.5f}, 300.0f, 0.6f);
            s.apply_contact_impulse(s.cluster_of_piece(id, 60), {2.0f, 1.0f, 0.7f}, {2e4f, 0, 0}, 0.01f);
            s.update();
            out[run] += dump(s);
        }
    }
    CHECK(out[0] == out[1]);
    CHECK(out[0].find('B') != std::string::npos);
}

struct FakeBackend : FractureBodyBackend {
    struct Body {
        FractureBodyCreateInfo info;
        math::Vec3 pos, lin, ang;
        math::Quat rot;
    };
    std::map<FractureBodyHandle, Body> bodies;
    FractureBodyHandle next = 100;
    std::vector<FractureBodyHandle> destroyed;
    FractureBodyHandle create_body(const FractureBodyCreateInfo& i) override {
        Body b{i, i.position, i.linear_velocity, i.angular_velocity, i.rotation};
        bodies[next] = b;
        return next++;
    }
    void destroy_body(FractureBodyHandle h) override { destroyed.push_back(h); bodies.erase(h); }
    void get_transform(FractureBodyHandle h, math::Vec3& p, math::Quat& q) const override {
        p = bodies.at(h).pos; q = bodies.at(h).rot;
    }
    void get_velocity(FractureBodyHandle h, math::Vec3& l, math::Vec3& a) const override {
        l = bodies.at(h).lin; a = bodies.at(h).ang;
    }
};

static void t_bridge() {
    // Free-floating (no ground anchors) 4-cube row, plus anchored? Use two instances' worth in one:
    // row of 4 floating cubes; a contact breaks bond 1 (pieces 1-2) -> two dynamic halves.
    auto a = make_cells({{0,0,0},{1,0,0},{2,0,0},{3,0,0}}, 1.0f, strong());
    FractureSystem s;
    FakeBackend be;
    FractureBridge br(s, be);
    const auto id = add(s, a, false);
    br.update();
    CHECK(be.bodies.size() == 1 && br.body_count() == 1);
    const auto c0 = s.clusters_of(id)[0];
    const auto h0 = br.body_of(c0);
    CHECK(h0 != kInvalidFractureBody && br.cluster_of(h0) == c0);
    CHECK(!be.bodies[h0].info.is_static && be.bodies[h0].info.pieces.size() == 4);
    CHECK(near(be.bodies[h0].info.mass_kg, 9600.0, 1e-2));
    // inertia about COM, unit-density cube row 4x1x1: Ixx = V(b^2+d^2)/12 = 4*2/12 = 0.6667 * 2400 = 1600
    CHECK(near(be.bodies[h0].info.inertia[0], 1600.0, 1e-2));
    // Spin the parent about +y at 2 rad/s, moving +x at 1 m/s, shifted by (0,10,0).
    be.bodies[h0].pos = {0, 10, 0};
    be.bodies[h0].lin = {1, 0, 0};
    be.bodies[h0].ang = {0, 2, 0};
    s.apply_contact_impulse(c0, {3.5f, 10.5f, 0.5f}, {2e6f, 0, 0}, 1.0f); // piece 3: one bond (2-3)
    br.update();
    CHECK(be.destroyed.size() == 1 && be.destroyed[0] == h0);
    CHECK(be.bodies.size() == 2 && br.body_count() == 2);
    CHECK(br.body_of(c0) == kInvalidFractureBody);
    const Vec3 parent_com{2.0f, 10.5f, 0.5f}; // 4 cubes: x centre 2.0
    for (auto& [h, b] : be.bodies) {
        const auto cid = br.cluster_of(h);
        CHECK(cid != kInvalidFractureCluster && !b.info.is_static);
        const Vec3 child_com = s.cluster_world_com(cid);
        const Vec3 expect = inherited_velocity({1, 0, 0}, {0, 2, 0}, parent_com, child_com);
        CHECK(near(b.info.linear_velocity.x, expect.x, 1e-5) && near(b.info.linear_velocity.z, expect.z, 1e-5));
        CHECK(near(b.info.angular_velocity.y, 2.0, 1e-6));
        CHECK(near(b.info.position.y, 10.0, 1e-6));
    }
    // Children {0,1,2} COM x=1.5, {3} COM x=3.5; r_x = -0.5 / +1.5, w=(0,2,0):
    // cross(w, r) = (0, 0, -2*r_x) -> z = +1 (left), -3 (right); linear x stays 1.
    {
        const auto left = br.body_of(s.cluster_of_piece(id, 0));
        const auto right = br.body_of(s.cluster_of_piece(id, 3));
        CHECK(near(be.bodies[left].info.linear_velocity.z, 1.0, 1e-5));
        CHECK(near(be.bodies[right].info.linear_velocity.z, -3.0, 1e-5));
        CHECK(near(be.bodies[left].info.linear_velocity.x, 1.0, 1e-5));
    }

    // Anchored child is static and gets zero velocity.
    auto col = make_cells({{0,0,0},{0,1,0},{0,2,0}}, 1.0f, strong());
    FractureSystem s2;
    FakeBackend be2;
    FractureBridge br2(s2, be2);
    const auto id2 = add(s2, col, true);
    br2.update();
    CHECK(be2.bodies.size() == 1 && be2.bodies.begin()->second.info.is_static);
    s2.apply_contact_impulse(s2.clusters_of(id2)[0], {0.5f, 2.5f, 0.5f}, {2e6f, 0, 0}, 1.0f);
    br2.update();
    CHECK(be2.bodies.size() == 2);
    for (auto& [h, b] : be2.bodies) {
        const auto cid = br2.cluster_of(h);
        CHECK(b.info.is_static == s2.cluster(cid)->anchored);
        if (b.info.is_static) CHECK(b.info.linear_velocity == Vec3{});
    }

    // Instance removal destroys bodies.
    s2.remove_instance(id2);
    br2.update();
    CHECK(be2.bodies.empty() && br2.body_count() == 0);
}

static void t_remove() {
    auto a = make_cells({{0,0,0},{0,1,0},{5,0,0}}, 1.0f, strong()); // two components
    FractureSystem s;
    const auto id = add(s, a);
    s.update();
    const auto cl = s.clusters_of(id);
    CHECK(cl.size() == 2);
    s.remove_instance(id);
    CHECK(s.clusters_of(id).empty() && s.asset_of(id) == nullptr && s.cluster(cl[0]) == nullptr);
    s.update();
    CHECK(s.cluster_changes().size() == 2);
    for (const auto& c : s.cluster_changes()) CHECK(c.instance == id && c.removed != 0 && c.created.empty());
    CHECK(s.stats().instances == 0 && s.stats().clusters == 0);
    // set_piece_anchored: toggling emits remove + single replacement, unchanged emits nothing.
    FractureSystem s2;
    const auto id2 = add(s2, make_cells({{0,0,0},{0,1,0}}, 1.0f, strong()), true);
    s2.update();
    const auto old = s2.clusters_of(id2)[0];
    s2.set_piece_anchored(id2, 0, true);
    s2.update();
    CHECK(s2.cluster_changes().empty());
    s2.set_piece_anchored(id2, 0, false);
    s2.update();
    CHECK(s2.cluster_changes().size() == 1 && s2.cluster_changes()[0].removed == old &&
          s2.cluster_changes()[0].created.size() == 1);
    CHECK(!s2.cluster(s2.cluster_changes()[0].created[0])->anchored);
    // Null asset rejected.
    CHECK(s2.add_instance({}) == kInvalidFractureInstance);
}

static void t_perf() {
    std::vector<Cell> cells;
    for (int z = 0; z < 10; ++z) for (int y = 0; y < 20; ++y) for (int x = 0; x < 20; ++x) cells.push_back({x, y, z});
    FractureMaterialSpec m = strong();
    m.tensile_strength = 3.0e6f;
    auto a = make_cells(cells, 0.5f, m);
    FractureSystem s;
    const auto id = add(s, a);
    const auto t0 = std::chrono::steady_clock::now();
    s.update();
    const double init_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    s.apply_blast({5.0f, 1.0f, 2.5f}, 3.0f, 2.0e7f);
    const auto t1 = std::chrono::steady_clock::now();
    s.update();
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t1).count();
    std::printf("perf: %zu pieces %zu bonds; initial update %.3f ms; blast update %.3f ms (internal %.3f), "
                "broke %u bonds, %zu clusters\n",
                a->pieces.size(), a->bonds.size(), init_ms, ms, static_cast<double>(s.stats().last_update_ms),
                s.stats().bonds_broken_last_update, s.clusters_of(id).size());
    CHECK(a->pieces.size() == 4000 && s.stats().bonds_broken_last_update > 0);
    // Wall-clock budgets only hold on optimized, uninstrumented builds; opt in with NOVA_PERF_ASSERTS=1.
    if (std::getenv("NOVA_PERF_ASSERTS")) CHECK(ms < 5.0);
}

int main() {
    t_column(); t_cantilever(); t_bending(); t_blast_physics(); t_explosion(); t_ballistic(); t_tower(); t_contact(); t_blast(); t_projectile(); t_cap();
    t_determinism(); t_bridge(); t_remove(); t_perf();
    std::printf(failures ? "fracture_runtime: %d failures\n" : "fracture_runtime: all passed\n", failures);
    return failures ? 1 : 0;
}
