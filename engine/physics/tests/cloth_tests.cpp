#include "nova/physics/cloth.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

#define CHECK(cond, ...)                                                                                   \
    do {                                                                                                   \
        if (!(cond)) {                                                                                     \
            std::fprintf(stderr, "FAIL %s:%d: %s | ", __FILE__, __LINE__, #cond);                          \
            std::fprintf(stderr, __VA_ARGS__);                                                             \
            std::fprintf(stderr, "\n");                                                                    \
            std::exit(1);                                                                                  \
        }                                                                                                  \
    } while (0)

using namespace nova;
using namespace nova::physics;

namespace {

bool all_finite(const ClothSimulation& sim) {
    for (const auto& p : sim.positions()) {
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) return false;
    }
    return true;
}

math::Vec3 centroid(const ClothSimulation& sim) {
    math::Vec3 c{};
    for (const auto& p : sim.positions()) c += p;
    return c * (1.0f / static_cast<f32>(sim.positions().size()));
}

ClothConfig hanging_config() {
    ClothConfig cfg{};
    cfg.columns = 24;
    cfg.rows = 24;
    cfg.spacing = 0.05f;
    cfg.origin = {0.0f, 2.0f, 0.0f};
    cfg.wind_strength = 0.0f;
    cfg.wind_turbulence = 0.0f;
    cfg.pin_slack = 0.0f;
    cfg.pin_mode = ClothPinMode::TopEdge;
    cfg.pin_top_corners = false;
    return cfg;
}

ClothConfig drop_config(f32 y) {
    ClothConfig cfg{};
    cfg.columns = 28;
    cfg.rows = 28;
    cfg.spacing = 0.05f;
    cfg.origin = {0.0f, y, 0.0f};
    cfg.horizontal = true;
    cfg.wind_strength = 0.0f;
    cfg.wind_turbulence = 0.0f;
    cfg.pin_mode = ClothPinMode::FreeDrop;
    cfg.pin_top_corners = false;
    return cfg;
}

// Count non-neighbour node pairs closer than d (brute force reference for the hash).
u32 close_pairs(const ClothSimulation& sim, f32 d) {
    const auto& p = sim.positions();
    const u32 cols = sim.config().columns;
    u32 count = 0;
    for (usize i = 0; i < p.size(); ++i) {
        for (usize j = i + 1; j < p.size(); ++j) {
            const int ri = static_cast<int>(i / cols), ci = static_cast<int>(i % cols);
            const int rj = static_cast<int>(j / cols), cj = static_cast<int>(j % cols);
            if (std::abs(ri - rj) <= 1 && std::abs(ci - cj) <= 1) continue;
            if (math::length(p[i] - p[j]) < d) ++count;
        }
    }
    return count;
}

} // namespace

int main() {
    // 1) API compatibility: default config, colliders omitted, no NaNs over 5 s
    {
        ClothSimulation sim;
        for (int f = 0; f < 300; ++f) sim.step(1.0f / 60.0f);
        std::printf("[1] default 5 s: finite=%d max_stretch=%.4f\n", all_finite(sim) ? 1 : 0, sim.stats().max_stretch);
        CHECK(all_finite(sim), "default cloth produced NaN/Inf");
    }

    // 2) Tethers stop the rubber-sheet sag: hanging cloth, structural strain small with tethers on
    {
        ClothConfig cfg = hanging_config();
        cfg.stiffness = 0.6f; // deliberately soft membrane
        ClothSimulation with(cfg);
        cfg.tethers = false;
        ClothSimulation without(cfg);
        for (int f = 0; f < 240; ++f) {
            with.step(1.0f / 60.0f);
            without.step(1.0f / 60.0f);
        }
        const f32 drop_with = 2.0f - centroid(with).y;
        const f32 drop_without = 2.0f - centroid(without).y;
        const f32 rest_drop = 0.5f * 23.0f * 0.05f; // centroid of an unstretched hanging sheet
        std::printf("[2] centroid drop: tethers %.3f m, no tethers %.3f m, unstretched %.3f m\n",
                    drop_with, drop_without, rest_drop);
        CHECK(drop_with < rest_drop * 1.06f, "tethered cloth over-stretched: %.3f", drop_with);
        CHECK(drop_with < drop_without, "tethers did not reduce sag (%.3f vs %.3f)", drop_with, drop_without);
    }

    // 3) Ground: free-falling sheet never ends below ground and comes to rest
    {
        ClothSimulation sim(drop_config(1.0f));
        sim.set_ground_y(0.0f);
        f32 min_y = 1e9f;
        for (int f = 0; f < 180; ++f) {
            sim.step(1.0f / 60.0f);
            for (const auto& p : sim.positions()) min_y = std::min(min_y, p.y);
        }
        std::printf("[3] ground: min_y=%.4f max_speed=%.3f m/s\n", min_y, sim.stats().max_speed);
        CHECK(min_y > -1e-3f, "node penetrated ground: %.4f", min_y);
        CHECK(sim.stats().max_speed < 0.3f, "cloth did not settle on ground: %.3f m/s", sim.stats().max_speed);
    }

    // 4) Sphere drape: no node inside the sphere, sheet centre rests on top
    {
        ClothSimulation sim(drop_config(1.0f));
        const ClothSphereCollider sphere{{0.0f, 0.0f, 0.0f}, 0.4f};
        f32 worst = 1e9f;
        for (int f = 0; f < 180; ++f) {
            sim.step(1.0f / 60.0f, {&sphere, 1});
            for (const auto& p : sim.positions()) worst = std::min(worst, math::length(p - sphere.center));
        }
        const auto& cfg = sim.config();
        const f32 top = sim.positions()[sim.node_index(cfg.columns / 2, cfg.rows / 2)].y;
        std::printf("[4] sphere: min dist %.4f (r=0.4) centre y %.3f\n", worst, top);
        CHECK(worst > 0.4f - 2e-3f, "node inside sphere: %.4f", worst);
        CHECK(top > 0.38f && top < 0.48f, "centre not resting on sphere: %.3f", top);
    }

    // 5) Oriented box (45 deg about Y): no node inside after draping
    {
        ClothSimulation sim(drop_config(1.0f));
        const f32 s = std::sqrt(0.5f);
        const ClothBoxCollider box = ClothBoxCollider::make_oriented(
            {0.0f, 0.2f, 0.0f}, {0.25f, 0.2f, 0.25f}, {s, 0.0f, s}, {0.0f, 1.0f, 0.0f}, {-s, 0.0f, s});
        u32 inside = 0;
        for (int f = 0; f < 180; ++f) sim.step(1.0f / 60.0f, {}, {&box, 1});
        for (const auto& p : sim.positions()) {
            const math::Vec3 r = p - box.center;
            if (std::abs(math::dot(r, box.axis_x)) < 0.249f && std::abs(math::dot(r, box.axis_y)) < 0.199f &&
                std::abs(math::dot(r, box.axis_z)) < 0.249f) {
                ++inside;
            }
        }
        std::printf("[5] oriented box: nodes inside = %u\n", inside);
        CHECK(inside == 0u, "%u nodes inside oriented box", inside);
    }

    // 6) Capsule (e.g. a character arm) pushes the cloth out
    {
        ClothSimulation sim(drop_config(1.0f));
        const ClothCapsuleCollider cap{{-0.5f, 0.3f, 0.0f}, {0.5f, 0.3f, 0.0f}, 0.12f};
        f32 worst = 1e9f;
        for (int f = 0; f < 120; ++f) {
            sim.step(1.0f / 60.0f, {}, {}, {&cap, 1});
            for (const auto& p : sim.positions()) {
                const f32 t = std::clamp(p.x, -0.5f, 0.5f);
                worst = std::min(worst, math::length(p - math::Vec3{t, 0.3f, 0.0f}));
            }
        }
        std::printf("[6] capsule: min dist %.4f (r=0.12)\n", worst);
        CHECK(worst > 0.12f - 2e-3f, "node inside capsule: %.4f", worst);
    }

    // 7) Self collision: a hanging sheet collapsing onto the floor piles up without interpenetrating layers
    {
        ClothConfig cfg = hanging_config();
        cfg.pin_mode = ClothPinMode::FreeDrop;
        cfg.origin = {0.0f, 1.3f, 0.0f};
        cfg.ground_y = 0.0f;
        cfg.friction = 0.8f;
        ClothSimulation with(cfg);
        cfg.self_collision = false;
        ClothSimulation without(cfg);
        for (int f = 0; f < 240; ++f) {
            with.step(1.0f / 60.0f);
            without.step(1.0f / 60.0f);
        }
        const f32 d = 0.35f * cfg.spacing;
        const u32 pw = close_pairs(with, d);
        const u32 pwo = close_pairs(without, d);
        std::printf("[7] self collision: overlapping pairs %u (on) vs %u (off), thickness %.3f m\n", pw, pwo,
                    with.self_thickness());
        CHECK(all_finite(with), "self-collision produced NaN");
        CHECK(pw * 4u <= pwo + 4u, "self collision did not separate layers (%u vs %u)", pw, pwo);
    }

    // 8) Frame-rate independence: 30 Hz vs 144 Hz settle to the same drape
    {
        ClothConfig cfg = hanging_config();
        cfg.pin_mode = ClothPinMode::TopCorners;
        cfg.pin_top_corners = true;
        ClothSimulation a(cfg);
        ClothSimulation b(cfg);
        for (int f = 0; f < 90; ++f) a.step(1.0f / 30.0f);
        for (int f = 0; f < 432; ++f) b.step(1.0f / 144.0f);
        const f32 diff = math::length(centroid(a) - centroid(b));
        std::printf("[8] 30 Hz vs 144 Hz centroid difference: %.4f m\n", diff);
        CHECK(diff < 0.03f, "frame-rate dependent drape: %.4f m", diff);
    }

    // 9) Determinism: identical inputs give bit-identical output
    {
        ClothConfig cfg = hanging_config();
        cfg.wind = {1.0f, 0.0f, 0.3f};
        cfg.wind_strength = 2.0f;
        cfg.wind_turbulence = 0.9f;
        ClothSimulation a(cfg);
        ClothSimulation b(cfg);
        for (int f = 0; f < 120; ++f) {
            a.step(1.0f / 60.0f);
            b.step(1.0f / 60.0f);
        }
        bool same = true;
        for (usize i = 0; i < a.positions().size(); ++i) {
            const auto pa = a.positions()[i];
            const auto pb = b.positions()[i];
            same = same && pa.x == pb.x && pa.y == pb.y && pa.z == pb.z;
        }
        std::printf("[9] determinism: %s\n", same ? "identical" : "DIFFERENT");
        CHECK(same, "simulation is not deterministic");
    }

    // 10) Grid-resolution independence of the wind response (area-normalised node mass)
    {
        auto flag_tip_x = [](u32 res) {
            ClothConfig cfg{};
            cfg.columns = res;
            cfg.rows = res;
            cfg.spacing = 1.2f / static_cast<f32>(res - 1u);
            cfg.origin = {0.0f, 2.0f, 0.0f};
            cfg.pin_mode = ClothPinMode::LeftEdgeFlag;
            cfg.pin_top_corners = false;
            cfg.pin_slack = 0.0f;
            cfg.wind = {0.0f, 0.0f, 1.0f};
            cfg.wind_strength = 14.0f;
            cfg.wind_turbulence = 0.0f;
            cfg.mass = 0.5f;
            ClothSimulation sim(cfg);
            for (int f = 0; f < 180; ++f) sim.step(1.0f / 60.0f);
            return centroid(sim).z;
        };
        const f32 lo = flag_tip_x(16);
        const f32 hi = flag_tip_x(40);
        std::printf("[10] wind push (centroid z): 16x16 %.3f m, 40x40 %.3f m\n", lo, hi);
        CHECK(lo > 0.05f && hi > 0.05f, "wind barely moved the flag (%.3f, %.3f)", lo, hi);
        CHECK(std::abs(lo - hi) < 0.35f * std::max(std::abs(lo), std::abs(hi)) + 0.02f,
              "wind response depends on resolution (%.3f vs %.3f)", lo, hi);
    }

    // 11) Exact Triangle-Sphere collision: a small sphere pushing into the center of a coarse triangle
    // must NEVER poke through the triangle surface (not just vertices!).
    {
        ClothConfig cfg{};
        cfg.columns = 9;
        cfg.rows = 9;
        cfg.spacing = 0.18f;
        cfg.origin = {0.0f, 1.0f, 0.0f};
        cfg.horizontal = true;
        cfg.pin_mode = ClothPinMode::FourCorners;
        cfg.pin_top_corners = false;
        cfg.pin_slack = 0.04f;
        cfg.gravity = {0.0f, -9.81f, 0.0f};
        ClothSimulation sim(cfg);

        // Place a small sphere (r=0.075m < spacing/2!) directly under the interior of a center triangle
        const ClothSphereCollider sph{{0.06f, 0.90f, 0.06f}, 0.075f};
        auto tri_dist = [](const math::Vec3& p, const math::Vec3& a, const math::Vec3& b, const math::Vec3& c) -> f32 {
            // Compute exact point-to-triangle distance via clamping barycentric projection
            const math::Vec3 ab = b - a, ac = c - a, ap = p - a;
            const f32 d1 = math::dot(ab, ap), d2 = math::dot(ac, ap);
            if (d1 <= 0.0f && d2 <= 0.0f) return math::length(p - a);
            const math::Vec3 bp = p - b;
            const f32 d3 = math::dot(ab, bp), d4 = math::dot(ac, bp);
            if (d3 >= 0.0f && d4 <= d3) return math::length(p - b);
            const f32 vc = d1 * d4 - d3 * d2;
            if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) {
                const f32 v = d1 / std::max(d1 - d3, 1e-12f);
                return math::length(p - (a + ab * v));
            }
            const math::Vec3 cp = p - c;
            const f32 d5 = math::dot(ab, cp), d6 = math::dot(ac, cp);
            if (d6 >= 0.0f && d5 <= d6) return math::length(p - c);
            const f32 vb = d5 * d2 - d1 * d6;
            if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) {
                const f32 w = d2 / std::max(d2 - d6, 1e-12f);
                return math::length(p - (a + ac * w));
            }
            const f32 va = d3 * d6 - d5 * d4;
            if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f) {
                const f32 w = (d4 - d3) / std::max((d4 - d3) + (d5 - d6), 1e-12f);
                return math::length(p - (b + (c - b) * w));
            }
            const f32 denom = 1.0f / std::max(va + vb + vc, 1e-12f);
            const f32 v = vb * denom, w = vc * denom;
            return math::length(p - (a + ab * v + ac * w));
        };

        f32 worst_tri_d = 1e9f;
        for (int f = 0; f < 120; ++f) {
            sim.step(1.0f / 60.0f, {&sph, 1});
            const auto& pos = sim.positions();
            const auto& idx = sim.indices();
            for (usize i = 0; i + 2 < idx.size(); i += 3) {
                worst_tri_d = std::min(worst_tri_d, tri_dist(sph.center, pos[idx[i]], pos[idx[i + 1]], pos[idx[i + 2]]));
            }
        }
        std::printf("[11] small sphere vs triangle interior: min tri dist %.4f m (r=%.3f)\n", worst_tri_d, sph.radius);
        CHECK(all_finite(sim), "triangle-sphere collision produced NaN");
        CHECK(worst_tri_d >= sph.radius - 1e-3f, "sphere poked through triangle interior: %.4f < %.4f", worst_tri_d, sph.radius);
    }

    // 12) Anti-sticking & anti-tangling: a cloth crumpled into self-contact must smoothly unfold
    // to match a freely-unfurling reference cloth (zero glue / zero fold locking!).
    {
        auto run_unfurl = [](bool self_col) {
            ClothConfig cfg = hanging_config();
            cfg.pin_mode = ClothPinMode::TopEdge;
            cfg.pin_top_corners = false;
            cfg.origin = {0.0f, 1.35f, 0.0f}; // starts cleanly above ground (bottom_y = 0.20 m)
            cfg.ground_y = 0.0f;
            cfg.friction = 0.75f;
            cfg.wind = {0.0f, 0.0f, 1.0f};
            cfg.wind_strength = 0.35f; // gentle breeze breaks exact 2D symmetry so cloth folds into real 3D pleats
            cfg.self_collision = self_col;
            ClothSimulation sim(cfg);

            // Smoothly raise the floor up to 0.85 m so the lower half folds & bunches into self-contact
            for (int f = 0; f < 90; ++f) {
                const f32 gy = 0.85f * std::min(1.0f, static_cast<f32>(f) / 50.0f);
                sim.set_ground_y(gy);
                sim.step(1.0f / 60.0f);
            }
            // Drop the floor away so the folded lower half unfurls under gravity
            sim.set_ground_y(-10.0f);
            for (int f = 0; f < 180; ++f) sim.step(1.0f / 60.0f);

            f32 bottom_y = 0.0f;
            for (u32 c = 0; c < cfg.columns; ++c) {
                bottom_y += sim.positions()[sim.node_index(c, cfg.rows - 1u)].y;
            }
            bottom_y /= static_cast<f32>(cfg.columns);
            CHECK(all_finite(sim), "anti-sticking unfurl produced NaN");
            return cfg.origin.y - bottom_y;
        };
        const f32 with_sc = run_unfurl(true);
        const f32 without_sc = run_unfurl(false);
        std::printf("[12] anti-sticking unfurl: hang len %.3f m (self-col ON) vs %.3f m (OFF)\n", with_sc, without_sc);
        CHECK(with_sc > without_sc * 0.92f,
              "cloth stayed stuck/tangled after unfurl: %.3f m vs %.3f m", with_sc, without_sc);
    }

    // 13) C4D-Grade Stress Test: 22 m/s hurricane gale + edge strain lock (non-jelly tautness, zero tearing)
    {
        ClothConfig cfg = hanging_config();
        cfg.pin_mode = ClothPinMode::LeftEdgeFlag;
        cfg.pin_top_corners = false;
        cfg.stiffness = 1.0f;
        cfg.strain_limiting = true;
        cfg.max_edge_strain = 0.02f;
        cfg.stretch_damping = 0.30f;
        cfg.wind = {1.0f, 0.15f, 0.35f};
        cfg.wind_strength = 22.0f;
        cfg.wind_turbulence = 3.5f;
        ClothSimulation sim(cfg);
        f32 peak_stretch = 0.0f;
        for (int f = 0; f < 180; ++f) {
            sim.step(1.0f / 60.0f);
            peak_stretch = std::max(peak_stretch, sim.stats().max_stretch);
        }
        std::printf("[13] C4D 22 m/s hurricane strain lock: peak_stretch=%.3f (finite=%d)\n",
                    peak_stretch, all_finite(sim) ? 1 : 0);
        CHECK(all_finite(sim), "hurricane wind caused NaN/explosion");
        CHECK(peak_stretch < 0.07f, "cloth stretched like jelly under hurricane wind: %.3f", peak_stretch);
    }

    // 14) Sharp rotated OBB corner vs coarse cloth triangle interior (zero box-corner poke-through!)
    {
        ClothConfig cfg{};
        cfg.columns = 11;
        cfg.rows = 11;
        cfg.spacing = 0.16f;
        cfg.origin = {0.0f, 1.0f, 0.0f};
        cfg.horizontal = true;
        cfg.pin_mode = ClothPinMode::FreeDrop;
        cfg.pin_top_corners = false;
        cfg.stiffness = 1.0f;
        cfg.strain_limiting = true;
        cfg.max_edge_strain = 0.02f;
        ClothSimulation sim(cfg);

        // Cube rotated 45 deg around X & Z so a sharp corner points straight UP into a triangle interior!
        const f32 s = 0.70710678f;
        const math::Vec3 ax{s, s, 0.0f};
        const math::Vec3 ay{-s * s, s * s, s};
        const math::Vec3 az{s * s, -s * s, s};
        const ClothBoxCollider obb = ClothBoxCollider::make_oriented(
            {0.05f, 0.45f, 0.05f}, {0.25f, 0.25f, 0.25f},
            math::normalize(ax), math::normalize(ay), math::normalize(az));

        u32 tri_centroids_inside = 0;
        for (int f = 0; f < 150; ++f) {
            sim.step(1.0f / 60.0f, {}, {&obb, 1});
            const auto& pos = sim.positions();
            const auto& idx = sim.indices();
            for (usize i = 0; i + 2 < idx.size(); i += 3) {
                const math::Vec3 tc = (pos[idx[i]] + pos[idx[i + 1]] + pos[idx[i + 2]]) * (1.0f / 3.0f);
                const math::Vec3 rel = tc - obb.center;
                if (std::abs(math::dot(rel, obb.axis_x)) < obb.half_extents.x - 3e-3f &&
                    std::abs(math::dot(rel, obb.axis_y)) < obb.half_extents.y - 3e-3f &&
                    std::abs(math::dot(rel, obb.axis_z)) < obb.half_extents.z - 3e-3f) {
                    ++tri_centroids_inside;
                }
            }
        }
        std::printf("[14] sharp rotated OBB corner vs triangles: inside=%u\n", tri_centroids_inside);
        CHECK(all_finite(sim), "OBB triangle collision produced NaN");
        CHECK(tri_centroids_inside == 0u, "OBB corner poked through %u cloth triangles", tri_centroids_inside);
    }

    // 15) Standby Zero-Vibration Test: with wind_strength = 0 (even if wind_turbulence = 1.5!),
    // a settled hanging cloth must reach rock-solid stillness (< 0.1 mm frame-to-frame jitter).
    {
        ClothConfig cfg = hanging_config();
        cfg.pin_mode = ClothPinMode::TopEdge;
        cfg.pin_top_corners = false;
        cfg.pin_slack = 0.06f;       // natural curtain pleats
        cfg.wind_strength = 0.0f;    // STANDBY
        cfg.wind_turbulence = 1.5f;  // must NOT cause ghost vibration when wind_strength == 0!
        cfg.self_collision = true;
        ClothSimulation sim(cfg);
        for (int f = 0; f < 300; ++f) sim.step(1.0f / 60.0f);

        std::vector<math::Vec3> prev_pos = sim.positions();
        f32 max_frame_jitter = 0.0f;
        usize worst_i = 0;
        math::Vec3 worst_dv{};
        for (int f = 0; f < 30; ++f) {
            sim.step(1.0f / 60.0f);
            for (usize i = 0; i < prev_pos.size(); ++i) {
                const math::Vec3 dv = sim.positions()[i] - prev_pos[i];
                const f32 j = math::length(dv);
                if (j > max_frame_jitter) { max_frame_jitter = j; worst_i = i; worst_dv = dv; }
            }
            prev_pos = sim.positions();
        }
        std::printf("[15] standby zero-vibration: max_jitter=%.6f m max_speed=%.4f m/s (node %u,%u dv=%.5f,%.5f,%.5f self=%u)\n",
                    max_frame_jitter, sim.stats().max_speed,
                    static_cast<u32>(worst_i % cfg.columns), static_cast<u32>(worst_i / cfg.columns),
                    worst_dv.x, worst_dv.y, worst_dv.z, sim.stats().self_contacts);
        CHECK(all_finite(sim), "standby produced NaN");
        CHECK(max_frame_jitter < 5e-4f, "cloth vibrates in standby: %.6f m/frame", max_frame_jitter);
    }

    // 16) Pleated Curtain Anti-Pinch / Zero-Sticking Test: deep pleats + self_collision ON must settle
    // cleanly without any pinched stuck pockets along the free vertical edges.
    {
        ClothConfig cfg = hanging_config();
        cfg.pin_mode = ClothPinMode::TopEdge;
        cfg.pin_top_corners = false;
        cfg.pin_slack = 0.09f; // deep vertical curtain pleats
        cfg.wind_strength = 0.0f;
        cfg.self_collision = true;
        ClothSimulation sim(cfg);
        for (int f = 0; f < 240; ++f) sim.step(1.0f / 60.0f);
        // Check that left and right vertical edges drop monotonically downward without pinched loop-backs!
        u32 edge_inversions = 0;
        for (u32 r = 1; r < cfg.rows; ++r) {
            if (sim.positions()[sim.node_index(0u, r)].y > sim.positions()[sim.node_index(0u, r - 1u)].y + 0.005f) {
                ++edge_inversions;
            }
            if (sim.positions()[sim.node_index(cfg.columns - 1u, r)].y >
                sim.positions()[sim.node_index(cfg.columns - 1u, r - 1u)].y + 0.005f) {
                ++edge_inversions;
            }
        }
        std::printf("[16] curtain anti-pinch: edge_inversions=%u self_contacts=%u\n",
                    edge_inversions, sim.stats().self_contacts);
        CHECK(all_finite(sim), "curtain anti-pinch produced NaN");
        CHECK(edge_inversions == 0u, "curtain edge pinched/stuck with %u loop inversions", edge_inversions);
    }

    // 17) 44x44 Wind-Blown Silk Curtain Smoothness Test (reproduces sideways-wind curtain):
    // verifies smooth flowing waves with ZERO sharp crumpled tin-foil / zipper kinks!
    {
        ClothConfig cfg{};
        cfg.columns = 44;
        cfg.rows = 44;
        cfg.spacing = 3.20f / 43.0f;
        cfg.origin = {-1.60f, 1.60f, 0.0f};
        cfg.horizontal = false;
        cfg.pin_mode = ClothPinMode::TopEdge;
        cfg.pin_top_corners = false;
        cfg.mass = 0.62f;
        cfg.stiffness = 0.98f;
        cfg.bending = 0.22f;
        cfg.damping = 0.014f;
        cfg.pin_slack = 0.055f;
        cfg.gravity = {0.0f, -7.2f, 0.0f};
        cfg.wind = {0.95f, 0.05f, 0.30f}; // sideways + slight diagonal wind across curtain!
        cfg.wind_strength = 3.2f;
        cfg.wind_turbulence = 0.95f;
        cfg.self_collision = true;
        ClothSimulation sim(cfg);

        for (int f = 0; f < 180; ++f) sim.step(1.0f / 60.0f);

        // Count razor-sharp normal inversions between adjacent grid vertices (dot(n_a, n_b) < -0.25 = zipper kink!)
        const auto& nrm = sim.normals();
        u32 zipper_kinks = 0;
        for (u32 r = 0; r < cfg.rows; ++r) {
            for (u32 c = 0; c < cfg.columns; ++c) {
                const u32 i = sim.node_index(c, r);
                if (c + 1u < cfg.columns && math::dot(nrm[i], nrm[sim.node_index(c + 1u, r)]) < -0.25f) ++zipper_kinks;
                if (r + 1u < cfg.rows    && math::dot(nrm[i], nrm[sim.node_index(c, r + 1u)]) < -0.25f) ++zipper_kinks;
            }
        }
        std::printf("[17] 44x44 wind-blown silk curtain smoothness: zipper_kinks=%u max_stretch=%.3f\n",
                    zipper_kinks, sim.stats().max_stretch);
        CHECK(all_finite(sim), "44x44 curtain produced NaN");
        CHECK(zipper_kinks <= 6u, "curtain crumpled into %u sharp zipper kinks!", zipper_kinks);
    }

    // 18) Acceptance Test: Curtain bottom/top width ratio >= 92% (zero in-plane collapse!)
    // + Exact Slab-Clipped Cube-Edge Anti-Penetration (zero wooden cube edge poke-through!).
    {
        // Part A: Curtain width preservation (wind = 0, pin_slack = 0.02, Dihedral Bending active)
        ClothConfig cfg = hanging_config();
        cfg.columns = 32;
        cfg.rows = 32;
        cfg.spacing = 3.20f / 31.0f;
        cfg.origin = {-1.60f, 1.60f, 0.0f};
        cfg.pin_mode = ClothPinMode::TopEdge;
        cfg.pin_top_corners = false;
        cfg.pin_slack = 0.02f;
        cfg.bending = 0.30f;
        cfg.wind_strength = 0.0f;
        cfg.self_collision = true;
        ClothSimulation curtain(cfg);
        for (int f = 0; f < 240; ++f) curtain.step(1.0f / 60.0f);

        const f32 top_w = std::abs(curtain.positions()[curtain.node_index(cfg.columns - 1u, 0u)].x -
                                   curtain.positions()[curtain.node_index(0u, 0u)].x);
        const f32 bot_w = std::abs(curtain.positions()[curtain.node_index(cfg.columns - 1u, cfg.rows - 1u)].x -
                                   curtain.positions()[curtain.node_index(0u, cfg.rows - 1u)].x);
        const f32 ratio = bot_w / std::max(top_w, 1e-4f);

        // Part B: Draped cloth over sharp 90-deg cube — verify ZERO cloth edges slice inside the cube!
        ClothConfig dcfg{};
        dcfg.columns = 20;
        dcfg.rows = 20;
        dcfg.spacing = 0.14f;
        dcfg.origin = {0.0f, 1.15f, 0.0f};
        dcfg.horizontal = true;
        dcfg.pin_mode = ClothPinMode::FreeDrop;
        dcfg.pin_top_corners = false;
        dcfg.bending = 0.28f;
        dcfg.ground_y = 0.0f;
        ClothSimulation drape(dcfg);
        const ClothBoxCollider cube{{-0.35f, 0.0f, -0.35f}, {0.35f, 0.70f, 0.35f}};
        for (int f = 0; f < 180; ++f) drape.step(1.0f / 60.0f, {}, {&cube, 1});

        // Sample 5 points along every triangle edge against the inner cube bounds (-0.345..+0.345)
        u32 edge_slices = 0;
        const auto& dp = drape.positions();
        const auto& di = drape.indices();
        for (usize i = 0; i + 2 < di.size(); i += 3) {
            const u32 v[3] = {di[i], di[i + 1], di[i + 2]};
            for (int e = 0; e < 3; ++e) {
                const math::Vec3 a = dp[v[e]];
                const math::Vec3 b = dp[v[(e + 1) % 3]];
                for (int s = 1; s <= 4; ++s) {
                    const math::Vec3 q = a + (b - a) * (static_cast<f32>(s) * 0.2f);
                    if (q.x > -0.345f && q.x < 0.345f && q.y > 0.005f && q.y < 0.695f && q.z > -0.345f && q.z < 0.345f) {
                        ++edge_slices;
                    }
                }
            }
        }
        std::printf("[18] acceptance: curtain width_ratio=%.1f%% stretch=%.3f | cube edge_slices=%u\n",
                    ratio * 100.0f, curtain.stats().max_stretch, edge_slices);
        CHECK(all_finite(curtain) && all_finite(drape), "acceptance test produced NaN");
        CHECK(ratio >= 0.92f, "curtain collapsed in-plane: width_ratio=%.3f < 0.92", ratio);
        CHECK(curtain.stats().max_stretch <= 0.035f, "curtain stretch too high: %.3f", curtain.stats().max_stretch);
        CHECK(edge_slices == 0u, "sharp cube edge poked through %u cloth edge samples!", edge_slices);
    }

    std::printf("cloth_tests: all passed\n");
    return 0;
}
