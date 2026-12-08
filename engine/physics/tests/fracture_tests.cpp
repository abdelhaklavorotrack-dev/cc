#include "nova/physics/fracture.hpp"
#include "nova/physics/mass_properties.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>

using namespace nova;
using namespace nova::physics;

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)
static bool near(double a, double b, double rel) { return std::abs(a - b) <= rel * std::max(1e-30, std::abs(b)); }

static FractureMaterialSpec mat() { return fracture_material(FractureMaterialPreset::Concrete); }

static bool run(std::vector<ConvexMesh> parts, const FractureParams& p, FractureAsset& a, const char* name) {
    std::string err;
    const bool ok = fracture(parts, p, mat(), a, &err);
    if (!ok) std::printf("  %s: fracture failed: %s\n", name, err.c_str());
    return ok;
}

static bool same_bytes(const FractureAsset& a, const FractureAsset& b) {
    if (a.pieces.size() != b.pieces.size() || a.bonds.size() != b.bonds.size()) return false;
    for (size_t i = 0; i < a.pieces.size(); ++i) {
        const auto &p = a.pieces[i], &q = b.pieces[i];
        if (p.vertices.size() != q.vertices.size() || p.indices != q.indices || p.triangle_interior != q.triangle_interior ||
            p.render_vertices.size() != q.render_vertices.size() || p.source_part != q.source_part || p.seed_index != q.seed_index)
            return false;
        if (std::memcmp(p.vertices.data(), q.vertices.data(), p.vertices.size() * sizeof(math::Vec3)) != 0) return false;
        if (std::memcmp(p.render_vertices.data(), q.render_vertices.data(), p.render_vertices.size() * sizeof(FractureRenderVertex)) != 0) return false;
        if (std::memcmp(&p.mass.volume, &q.mass.volume, sizeof(double)) != 0) return false;
        if (p.mass.inertia != q.mass.inertia || !(p.mass.center_of_mass == q.mass.center_of_mass)) return false;
        if (p.exterior_area != q.exterior_area || p.total_area != q.total_area) return false;
        if (!(p.bounds_min == q.bounds_min) || !(p.bounds_max == q.bounds_max)) return false;
    }
    for (size_t i = 0; i < a.bonds.size(); ++i) {
        const auto &x = a.bonds[i], &y = b.bonds[i];
        if (x.a != y.a || x.b != y.b || x.area != y.area || !(x.centroid == y.centroid) || !(x.normal == y.normal)) return false;
    }
    return a.source_volume == b.source_volume && a.version == b.version && a.material.density == b.material.density;
}

int main() {
    const math::Vec3 half{1.0f, 1.5f, 0.15f}; // 2 x 3 x 0.3 m
    const double V = 8.0 * 1.0 * 1.5 * 0.15;
    const double S = 2.0 * (2.0 * 3.0 + 2.0 * 0.3 + 3.0 * 0.3);

    // ---- materials & box helper ----
    {
        const auto g = fracture_material(FractureMaterialPreset::Glass), w = fracture_material(FractureMaterialPreset::Wood);
        CHECK(g.fatigue_threshold == 0.9f && w.fatigue_threshold == 0.25f && g.density == 2500.0f);
        CHECK(fracture_material(FractureMaterialPreset::Concrete).tensile_strength == 3.0e6f);
        const ConvexMesh b = make_box_mesh(half, {5, 6, 7});
        CHECK(b.vertices.size() == 8 && b.indices.size() == 36);
        CHECK(near(compute_mass_properties(b.vertices, b.indices).volume, V, 1e-6));
    }

    // ---- every pattern on the slab ----
    struct Case { const char* name; FractureParams p; size_t min_n, max_n; };
    std::vector<Case> cases;
    { FractureParams p; p.pattern = FracturePattern::Uniform; p.cell_count = 64; cases.push_back({"uniform", p, 40, 90}); }
    { FractureParams p; p.pattern = FracturePattern::Clustered; p.cell_count = 64; p.impact_point = {0.2f, 0.3f, 0.15f}; p.impact_radius = 0.4f; cases.push_back({"clustered", p, 30, 90}); }
    { FractureParams p; p.pattern = FracturePattern::Radial; p.impact_point = {0.1f, 0.2f, 0.0f}; p.impact_radius = 0.15f; cases.push_back({"radial", p, 20, 400}); }
    { FractureParams p; p.pattern = FracturePattern::Brick; cases.push_back({"brick", p, 100, 2000}); }
    { FractureParams p; p.pattern = FracturePattern::Splinter; p.cell_count = 64; cases.push_back({"splinter", p, 20, 100}); }
    for (const Case& c : cases) {
        FractureAsset a;
        const bool ok = run({make_box_mesh(half)}, c.p, a, c.name);
        CHECK(ok);
        if (!ok) continue;
        const std::string v = a.validate();
        if (!v.empty()) std::printf("  %s validate: %s\n", c.name, v.c_str());
        CHECK(v.empty());
        CHECK(near(a.total_piece_volume(), V, 1e-6));
        CHECK(a.pieces.size() >= c.min_n && a.pieces.size() <= c.max_n);
        std::printf("  %-9s pieces=%zu bonds=%zu vol_err=%.2e\n", c.name, a.pieces.size(), a.bonds.size(),
                    std::abs(a.total_piece_volume() - V) / V);
        // exterior area never exceeds the source surface, bonds are sane
        double ext = 0;
        for (auto& p : a.pieces) ext += p.exterior_area;
        CHECK(near(ext, S, 1e-5));
        for (auto& b : a.bonds) CHECK(near(std::sqrt(b.normal.x * b.normal.x + b.normal.y * b.normal.y + b.normal.z * b.normal.z), 1.0, 1e-5));
    }

    // ---- determinism ----
    {
        FractureParams p; p.cell_count = 50; p.seed = 1234;
        FractureAsset a, b, c;
        CHECK(run({make_box_mesh(half)}, p, a, "det1") && run({make_box_mesh(half)}, p, b, "det2"));
        CHECK(same_bytes(a, b));
        p.seed = 4321;
        CHECK(run({make_box_mesh(half)}, p, c, "det3"));
        CHECK(!same_bytes(a, c));
    }

    // ---- two touching boxes as separate parts: bonds across the boundary ----
    {
        FractureParams p; p.cell_count = 40;
        FractureAsset a;
        const bool ok = run({make_box_mesh({0.5f, 0.5f, 0.5f}, {-0.5f, 0, 0}), make_box_mesh({0.5f, 0.5f, 0.5f}, {0.5f, 0, 0})}, p, a, "two-part");
        CHECK(ok);
        if (ok) {
            CHECK(a.validate().empty());
            double cross_area = 0, any = 0;
            for (auto& b : a.bonds) {
                if (a.pieces[b.a].source_part != a.pieces[b.b].source_part) {
                    cross_area += b.area;
                    CHECK(std::abs(b.centroid.x) < 1e-5f);
                    CHECK(std::abs(std::abs(b.normal.x) - 1.0f) < 1e-5f);
                }
                any += b.area;
            }
            CHECK(near(cross_area, 1.0, 1e-5));
            CHECK(any > cross_area);
            std::printf("  two-part: pieces=%zu bonds=%zu cross-boundary area=%.7f (expected 1)\n", a.pieces.size(), a.bonds.size(), cross_area);
        }
    }

    // ---- surface identity: sum(total_area) == surface + 2 * bond area ----
    for (FracturePattern pat : {FracturePattern::Uniform, FracturePattern::Splinter, FracturePattern::Clustered}) {
        FractureParams p; p.pattern = pat; p.cell_count = 120; p.impact_point = {0.3f, 0.2f, 0.0f};
        FractureAsset a;
        CHECK(run({make_box_mesh(half)}, p, a, "area-identity"));
        double tot = 0, bonds = 0;
        for (auto& pc : a.pieces) tot += pc.total_area;
        for (auto& b : a.bonds) bonds += b.area;
        std::printf("  area identity (pattern %d): total=%.6f surface+2*bonds=%.6f\n", int(pat), tot, S + 2 * bonds);
        CHECK(near(tot, S + 2 * bonds, 1e-5));
    }

    // ---- brick: interior pieces are exact brick-sized boxes ----
    {
        FractureParams p; p.pattern = FracturePattern::Brick; // 0.24 x 0.075 x 0.12
        FractureAsset a;
        CHECK(run({make_box_mesh({1.0f, 1.5f, 0.15f})}, p, a, "brick"));
        int full = 0;
        for (auto& pc : a.pieces) {
            const math::Vec3 e = pc.bounds_max - pc.bounds_min;
            CHECK(e.x <= 0.24f + 1e-5f && e.y <= 0.075f + 1e-5f && e.z <= 0.12f + 1e-5f);
            CHECK(pc.vertices.size() == 8 && pc.indices.size() == 36); // always an axis-aligned box
            if (std::abs(e.x - 0.24f) < 1e-5f && std::abs(e.y - 0.075f) < 1e-5f && std::abs(e.z - 0.12f) < 1e-5f) {
                ++full;
                CHECK(near(pc.mass.volume, 0.24 * 0.075 * 0.12, 1e-5));
            }
        }
        CHECK(full > 50);
        std::printf("  brick: %zu pieces, %d full-size bricks\n", a.pieces.size(), full);
        // running bond: bricks in adjacent courses are offset by half a brick
        double c0 = 1e9, c1 = 1e9;
        for (auto& pc : a.pieces) {
            const math::Vec3 e = pc.bounds_max - pc.bounds_min;
            if (std::abs(e.x - 0.24f) > 1e-5f || std::abs(e.y - 0.075f) > 1e-5f) continue;
            const double cy = 0.5 * (pc.bounds_min.y + pc.bounds_max.y);
            const double course = std::floor((cy + 1.5) / 0.075);
            const double ph = std::fmod(pc.bounds_min.x + 1.0 + 100.0 * 0.24, 0.24);
            (static_cast<int>(course) % 2 ? c1 : c0) = std::min(static_cast<int>(course) % 2 ? c1 : c0, std::min(ph, 0.24 - ph));
        }
        CHECK(std::abs(std::abs(c0 - c1) - 0.12) < 1e-3); // course phases differ by half a brick
    }

    // ---- splinter: elongated along grain ----
    {
        FractureParams p; p.pattern = FracturePattern::Splinter; p.cell_count = 120; p.grain_axis = {0, 1, 0}; p.grain_stretch = 4.0f;
        FractureAsset a;
        CHECK(run({make_box_mesh({1, 1, 1})}, p, a, "splinter"));
        double ex = 0, ey = 0, ez = 0;
        for (auto& pc : a.pieces) {
            ex += pc.bounds_max.x - pc.bounds_min.x; ey += pc.bounds_max.y - pc.bounds_min.y; ez += pc.bounds_max.z - pc.bounds_min.z;
        }
        const double ratio = ey / (0.5 * (ex + ez));
        std::printf("  splinter: grain/across extent ratio = %.2f (%zu pieces)\n", ratio, a.pieces.size());
        CHECK(ratio > 1.5);
        FractureParams u = p; u.pattern = FracturePattern::Uniform;
        FractureAsset b;
        CHECK(run({make_box_mesh({1, 1, 1})}, u, b, "uniform-ref"));
        double ux = 0, uy = 0, uz = 0;
        for (auto& pc : b.pieces) { ux += pc.bounds_max.x - pc.bounds_min.x; uy += pc.bounds_max.y - pc.bounds_min.y; uz += pc.bounds_max.z - pc.bounds_min.z; }
        std::printf("  uniform reference ratio = %.2f\n", uy / (0.5 * (ux + uz)));
        CHECK(uy / (0.5 * (ux + uz)) < ratio);
    }

    // ---- rejection of bad input ----
    {
        FractureParams p; p.cell_count = 16;
        FractureAsset a;
        std::string err;
        ConvexMesh dent = make_box_mesh({1, 1, 1});
        dent.vertices[7] = {0.2f, 0.2f, 0.2f}; // push one corner inside: still closed, no longer convex
        CHECK(compute_mass_properties(dent.vertices, dent.indices).valid());
        std::vector<ConvexMesh> parts{dent};
        CHECK(!fracture(parts, p, mat(), a, &err) && err.find("convex") != std::string::npos);
        std::printf("  nonconvex error: %s\n", err.c_str());

        ConvexMesh inv = make_box_mesh({1, 1, 1});
        for (size_t i = 0; i < inv.indices.size(); i += 3) std::swap(inv.indices[i + 1], inv.indices[i + 2]);
        parts = {inv};
        err.clear();
        CHECK(!fracture(parts, p, mat(), a, &err) && !err.empty());
        std::printf("  inside-out error: %s\n", err.c_str());

        ConvexMesh open = make_box_mesh({1, 1, 1});
        open.indices.resize(open.indices.size() - 3);
        parts = {open};
        err.clear();
        CHECK(!fracture(parts, p, mat(), a, &err) && !err.empty());
        parts = {};
        CHECK(!fracture(parts, p, mat(), a, &err));
        ConvexMesh oor = make_box_mesh({1, 1, 1});
        oor.indices[0] = 99;
        parts = {oor};
        CHECK(!fracture(parts, p, mat(), a, &err) && err.find("range") != std::string::npos);
        p.cell_count = 1;
        parts = {make_box_mesh({1, 1, 1})};
        CHECK(!fracture(parts, p, mat(), a, &err));
    }

    // ---- validate() catches corruption ----
    {
        FractureParams p; p.cell_count = 8;
        FractureAsset a;
        CHECK(run({make_box_mesh({1, 1, 1})}, p, a, "val"));
        FractureAsset b = a; b.pieces[0].indices[0] = 9999; CHECK(!b.validate().empty());
        b = a; b.pieces.pop_back(); CHECK(b.validate().find("volume") != std::string::npos);
        b = a; std::swap(b.pieces[0].indices[1], b.pieces[0].indices[2]); CHECK(!b.validate().empty());
        b = a; if (b.bonds.size() > 1) { std::swap(b.bonds[0], b.bonds[1]); CHECK(!b.validate().empty()); }
        b = a; b.version = 99; CHECK(!b.validate().empty());
        b = a; b.bonds.at(0).area = -1; CHECK(!b.validate().empty());
    }

    // ---- save / load ----
    {
        FractureParams p; p.cell_count = 30;
        FractureAsset a;
        CHECK(run({make_box_mesh(half)}, p, a, "io"));
        const auto path = std::filesystem::temp_directory_path() / "nova_fracture_test.nfrac";
        std::string err;
        CHECK(save_fracture_asset(a, path, &err));
        CHECK(!std::filesystem::exists(path.string() + ".tmp"));
        FractureAsset b;
        CHECK(load_fracture_asset(b, path, &err));
        CHECK(same_bytes(a, b));
        CHECK(b.bounds_min == a.bounds_min && b.bounds_max == a.bounds_max);
        CHECK(std::memcmp(&a.pieces[0].mass.principal_moments, &b.pieces[0].mass.principal_moments, sizeof(math::Vec3)) == 0);
        CHECK(a.material.tensile_strength == b.material.tensile_strength && a.material.fatigue_threshold == b.material.fatigue_threshold);

        const auto sz = std::filesystem::file_size(path);
        std::vector<char> bytes(sz);
        { std::ifstream f(path, std::ios::binary); f.read(bytes.data(), static_cast<std::streamsize>(sz)); }
        auto write = [&](const std::vector<char>& d) { std::ofstream f(path, std::ios::binary | std::ios::trunc); f.write(d.data(), static_cast<std::streamsize>(d.size())); };
        FractureAsset junk;
        for (size_t cut : {sz / 2, sz - 1, size_t(10), size_t(0)}) {
            write(std::vector<char>(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(cut)));
            err.clear();
            CHECK(!load_fracture_asset(junk, path, &err) && !err.empty());
        }
        std::printf("  truncated load error: %s\n", err.c_str());
        auto bad = bytes; bad[0] = 'X'; write(bad); CHECK(!load_fracture_asset(junk, path, &err));
        bad = bytes; bad[4] = 7; write(bad); CHECK(!load_fracture_asset(junk, path, &err) && err.find("version") != std::string::npos);
        bad = bytes; for (int i = 0; i < 8; ++i) bad[static_cast<size_t>(60 + i)] = static_cast<char>(0xFF); write(bad); // corrupt count region
        CHECK(!load_fracture_asset(junk, path, &err));
        bad = bytes; bad.push_back(0); write(bad); CHECK(!load_fracture_asset(junk, path, &err));
        CHECK(!load_fracture_asset(junk, path.string() + ".missing", &err));
        std::filesystem::remove(path);
    }

    // ---- performance ----
    {
        FractureParams p; p.pattern = FracturePattern::Uniform; p.cell_count = 1000;
        FractureAsset a;
        const auto t0 = std::chrono::steady_clock::now();
        const bool ok = run({make_box_mesh(half)}, p, a, "perf");
        const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        CHECK(ok);
        std::printf("  perf: 1000-cell uniform -> %zu pieces, %zu bonds in %.3f s\n", a.pieces.size(), a.bonds.size(), s);
        if (std::getenv("NOVA_PERF_ASSERTS")) CHECK(s < 3.0); // wall-clock budget, opt-in (P0-07)
        FractureParams q; q.pattern = FracturePattern::Uniform; q.cell_count = 2000;
        FractureAsset b;
        const auto t1 = std::chrono::steady_clock::now();
        CHECK(run({make_box_mesh(half)}, q, b, "perf2000"));
        std::printf("  perf: 2000-cell uniform -> %zu pieces, %zu bonds in %.3f s\n", b.pieces.size(), b.bonds.size(),
                    std::chrono::duration<double>(std::chrono::steady_clock::now() - t1).count());
    }

    if (failures == 0) std::printf("fracture: all passed\n");
    return failures == 0 ? 0 : 1;
}
