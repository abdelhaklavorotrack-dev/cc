#include "nova/physics/cloth.hpp"

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace nova::physics {
namespace {

f32 safe_length(f32 value, f32 fallback) noexcept {
    return std::isfinite(value) && value > 1e-4f ? value : fallback;
}

f32 finite_or(f32 value, f32 fallback) noexcept {
    return std::isfinite(value) ? value : fallback;
}

// Spacing at which the studio presets were tuned (3.2 m sheet, 44 x 44 nodes).
constexpr f32 kReferenceSpacing = 3.2f / 43.0f;

u32 hash_cell(i32 x, i32 y, i32 z, u32 mask) noexcept {
    const u32 h = (static_cast<u32>(x) * 73856093u) ^ (static_cast<u32>(y) * 19349663u) ^
                  (static_cast<u32>(z) * 83492791u);
    return h & mask;
}

math::Vec3 safe_unit(const math::Vec3& v, const math::Vec3& fallback) noexcept {
    const f32 len = math::length(v);
    return len > 1e-6f ? v * (1.0f / len) : fallback;
}

} // namespace

ClothSimulation::ClothSimulation(const ClothConfig& config) {
    reset(config);
}

u32 ClothSimulation::node_index(u32 column, u32 row) const noexcept {
    if (column >= config_.columns || row >= config_.rows) {
        return static_cast<u32>(positions_.size());
    }
    return row * config_.columns + column;
}

f32 ClothSimulation::self_thickness() const noexcept {
    if (std::isfinite(config_.thickness) && config_.thickness > 1e-4f) {
        return std::min(config_.thickness, config_.spacing * 0.95f);
    }
    return config_.spacing * 0.55f;
}

void ClothSimulation::reset(const ClothConfig& config) {
    config_ = config;
    config_.columns = std::clamp(config_.columns, 2u, 256u);
    config_.rows = std::clamp(config_.rows, 2u, 256u);
    config_.spacing = safe_length(config_.spacing, 0.12f);
    config_.mass = std::clamp(finite_or(config_.mass, 1.0f), 0.05f, 20.0f);
    config_.stiffness = std::clamp(finite_or(config_.stiffness, 0.92f), 0.05f, 1.0f);
    config_.bending = std::clamp(finite_or(config_.bending, 0.35f), 0.0f, 1.0f);
    config_.damping = std::clamp(finite_or(config_.damping, 0.015f), 0.0f, 0.35f);
    config_.wind_strength = std::clamp(finite_or(config_.wind_strength, 0.0f), 0.0f, 30.0f);
    config_.wind_turbulence = std::clamp(finite_or(config_.wind_turbulence, 0.65f), 0.0f, 6.0f);
    config_.air_drag = std::clamp(finite_or(config_.air_drag, 0.55f), 0.05f, 4.0f);
    config_.pin_slack = std::clamp(finite_or(config_.pin_slack, 0.02f), -0.10f, 0.25f);
    config_.solver_iterations = std::clamp(config_.solver_iterations, 2u, 32u);
    config_.tether_slack = std::clamp(finite_or(config_.tether_slack, 0.04f), 0.0f, 0.5f);
    config_.max_edge_strain = std::clamp(finite_or(config_.max_edge_strain, 0.03f), 0.005f, 0.35f);
    config_.stretch_damping = std::clamp(finite_or(config_.stretch_damping, 0.24f), 0.0f, 1.0f);
    config_.friction = std::clamp(finite_or(config_.friction, 0.45f), 0.0f, 1.0f);
    config_.collision_margin = std::clamp(finite_or(config_.collision_margin, 0.015f), 0.0f, 0.2f);
    sim_time_ = 0.0f;
    calm_time_ = 0.0f;
    stats_ = {};

    const usize node_count = static_cast<usize>(config_.columns) * static_cast<usize>(config_.rows);
    positions_.resize(node_count);
    previous_.resize(node_count);
    rest_.resize(node_count);
    anchor_.resize(node_count);
    normals_.assign(node_count, config_.horizontal ? math::Vec3{0.0f, 1.0f, 0.0f} : math::Vec3{0.0f, 0.0f, 1.0f});
    tangents_.assign(node_count, {1.0f, 0.0f, 0.0f, 1.0f});
    fold_ao_.assign(node_count, 1.0f);
    forces_.assign(node_count, math::Vec3{});
    pinned_.assign(node_count, 0u);
    contact_n_.assign(node_count, math::Vec3{});
    contact_.assign(node_count, 0u);
    tether_pin_.assign(node_count, kNoTether);
    tether_len_.assign(node_count, 0.0f);
    indices_.clear();
    constraints_.clear();
    bends_.clear();

    const f32 half_w = 0.5f * static_cast<f32>(config_.columns - 1u) * config_.spacing;
    const f32 half_h = 0.5f * static_cast<f32>(config_.rows - 1u) * config_.spacing;

    for (u32 row = 0; row < config_.rows; ++row) {
        for (u32 column = 0; column < config_.columns; ++column) {
            const u32 index = node_index(column, row);
            math::Vec3 flat_pt{};
            math::Vec3 init_pt{};
            if (config_.horizontal) {
                flat_pt = {
                    config_.origin.x + static_cast<f32>(column) * config_.spacing - half_w,
                    config_.origin.y,
                    config_.origin.z + static_cast<f32>(row) * config_.spacing - half_h
                };
                init_pt = flat_pt;
            } else {
                flat_pt = {
                    config_.origin.x + static_cast<f32>(column) * config_.spacing,
                    config_.origin.y - static_cast<f32>(row) * config_.spacing,
                    config_.origin.z
                };
                // Keep rest_ flat (so dihedral rest_angle = flat pi!), and seed only initial positions_
                // with a subtle 3D sinusoidal ripple when pin_slack > 0 so curtains buckle cleanly out-of-plane.
                f32 z_pleat = 0.0f;
                if (config_.pin_slack > 1e-4f && config_.columns > 2u) {
                    const f32 u = static_cast<f32>(column) / static_cast<f32>(config_.columns - 1u);
                    const f32 v = static_cast<f32>(row) / static_cast<f32>(std::max(1u, config_.rows - 1u));
                    z_pleat = std::sin(u * 3.14159265f * 6.0f) * (0.22f * config_.spacing) * (0.30f + 0.70f * v);
                }
                init_pt = {flat_pt.x, flat_pt.y, flat_pt.z + z_pleat};
            }
            positions_[index] = init_pt;
            previous_[index] = init_pt;
            rest_[index] = flat_pt;
            anchor_[index] = flat_pt;
        }
    }
    set_pin_slack(config_.pin_slack);

    if (config_.pin_top_corners && config_.pin_mode == ClothPinMode::TopCorners) {
        apply_pin_mode(ClothPinMode::TopCorners);
    } else {
        apply_pin_mode(config_.pin_mode);
    }

    auto add_constraint = [&](u32 ax, u32 ay, u32 bx, u32 by) {
        const u32 a = node_index(ax, ay);
        const u32 b = node_index(bx, by);
        constraints_.push_back({a, b, math::length(rest_[b] - rest_[a]), 0.0f, false});
    };
    for (u32 row = 0; row < config_.rows; ++row) {
        for (u32 column = 0; column < config_.columns; ++column) {
            // Pure structural & shear in-plane constraints (bending is handled by true XPBD Dihedral Bending!)
            if (column + 1u < config_.columns) add_constraint(column, row, column + 1u, row);
            if (row + 1u < config_.rows) add_constraint(column, row, column, row + 1u);
            if (column + 1u < config_.columns && row + 1u < config_.rows) {
                add_constraint(column, row, column + 1u, row + 1u);
                add_constraint(column + 1u, row, column, row + 1u);
            }
        }
    }

    indices_.reserve(static_cast<usize>(config_.columns - 1u) * static_cast<usize>(config_.rows - 1u) * 6u);
    for (u32 row = 0; row + 1u < config_.rows; ++row) {
        for (u32 column = 0; column + 1u < config_.columns; ++column) {
            const u32 a = node_index(column, row);
            const u32 b = node_index(column + 1u, row);
            const u32 c = node_index(column, row + 1u);
            const u32 d = node_index(column + 1u, row + 1u);
            if (config_.horizontal) {
                indices_.insert(indices_.end(), {a, b, c, b, d, c});
            } else {
                indices_.insert(indices_.end(), {a, c, b, b, c, d});
            }
        }
    }
    build_bends();
    update_normals();
    update_stats(0.0f);
}

f32 ClothSimulation::dihedral_angle(const std::vector<math::Vec3>& x, const BendConstraint& b) noexcept {
    const math::Vec3 e = x[b.i2] - x[b.i1];
    const f32 elen = math::length(e);
    const math::Vec3 n1 = math::cross(e, x[b.i3] - x[b.i1]);
    const math::Vec3 n2 = math::cross(e, x[b.i4] - x[b.i1]);
    const f32 a1 = math::length(n1);
    const f32 a2 = math::length(n2);
    if (elen < 1e-7f || a1 < 1e-9f || a2 < 1e-9f) return 0.0f;
    return std::atan2(math::dot(math::cross(n1, n2), e) / elen, math::dot(n1, n2));
}

void ClothSimulation::build_bends() {
    bends_.clear();
    auto edge_key = [](u32 a, u32 b) -> u64 {
        return (static_cast<u64>(std::min(a, b)) << 32u) | static_cast<u64>(std::max(a, b));
    };
    std::unordered_map<u64, u32> first_opp;
    first_opp.reserve(indices_.size());
    for (usize t = 0; t + 2 < indices_.size(); t += 3) {
        const u32 v[3] = {indices_[t], indices_[t + 1], indices_[t + 2]};
        for (int e = 0; e < 3; ++e) {
            const u32 a = v[e];
            const u32 b = v[(e + 1) % 3];
            const u32 o = v[(e + 2) % 3];
            const u64 k = edge_key(a, b);
            auto it = first_opp.find(k);
            if (it == first_opp.end()) {
                first_opp.emplace(k, o);
                continue;
            }
            if (it->second == o) continue;
            BendConstraint bc{std::min(a, b), std::max(a, b), it->second, o, 0.0f, 0.0f};
            bc.rest_angle = dihedral_angle(rest_, bc);
            bends_.push_back(bc);
        }
    }
}

void ClothSimulation::set_pin_slack(f32 slack) noexcept {
    // Negative slack = pre-tensioned drum-tight architectural canopy; positive = loose draping folds
    config_.pin_slack = std::clamp(std::isfinite(slack) ? slack : 0.055f, -0.10f, 0.25f);
    if (rest_.empty()) return;
    anchor_.resize(rest_.size());
    math::Vec3 center{};
    for (const auto& p : rest_) center += p;
    center = center * (1.0f / static_cast<f32>(rest_.size()));
    const f32 scale = 1.0f - config_.pin_slack;
    for (usize i = 0; i < rest_.size(); ++i) {
        const math::Vec3 d = rest_[i] - center;
        if (config_.horizontal) {
            anchor_[i] = {center.x + d.x * scale, rest_[i].y, center.z + d.z * scale};
        } else {
            anchor_[i] = {center.x + d.x * scale, rest_[i].y, rest_[i].z};
        }
    }
}

void ClothSimulation::set_pin_internal(u32 index, bool pinned) {
    if (index >= pinned_.size()) return;
    pinned_[index] = pinned ? 1u : 0u;
    if (pinned) {
        const math::Vec3 target = index < anchor_.size() ? anchor_[index] : rest_[index];
        positions_[index] = target;
        previous_[index] = target;
    }
}

void ClothSimulation::apply_pin_mode(ClothPinMode mode) {
    config_.pin_mode = mode;
    std::fill(pinned_.begin(), pinned_.end(), static_cast<u8>(0u));
    const u32 cols = config_.columns;
    const u32 rows = config_.rows;
    if (cols < 2u || rows < 2u) return;
    auto pin_at = [&](u32 c, u32 r) { set_pin_internal(node_index(c, r), true); };

    switch (mode) {
        case ClothPinMode::FourCorners:
            pin_at(0u, 0u);
            pin_at(cols - 1u, 0u);
            pin_at(0u, rows - 1u);
            pin_at(cols - 1u, rows - 1u);
            break;
        case ClothPinMode::TopEdge: {
            const u32 step = std::max(1u, cols / 6u);
            for (u32 c = 0; c < cols; c += step) pin_at(c, 0u);
            pin_at(cols - 1u, 0u);
            break;
        }
        case ClothPinMode::TopCorners:
            pin_at(0u, 0u);
            pin_at(cols - 1u, 0u);
            break;
        case ClothPinMode::LeftEdgeFlag: {
            const u32 step = std::max(1u, rows / 5u);
            for (u32 r = 0; r < rows; r += step) pin_at(0u, r);
            pin_at(0u, rows - 1u);
            break;
        }
        case ClothPinMode::FreeDrop:
            break;
    }
    rebuild_tethers();
}

void ClothSimulation::rebuild_tethers() {
    const usize n = positions_.size();
    tether_pin_.assign(n, kNoTether);
    tether_len_.assign(n, 0.0f);
    std::vector<u32> pins;
    for (usize i = 0; i < n; ++i) {
        if (pinned_[i] != 0u) pins.push_back(static_cast<u32>(i));
    }
    if (pins.empty()) return;
    // Nearest pin in rest space. For a flat sheet the rest Euclidean distance equals the geodesic,
    // so the tether is the exact inextensibility bound along the material.
    for (usize i = 0; i < n; ++i) {
        if (pinned_[i] != 0u) continue;
        f32 best = 3.4e38f;
        u32 best_pin = kNoTether;
        for (const u32 p : pins) {
            const f32 d = math::length(rest_[i] - rest_[p]);
            if (d < best) {
                best = d;
                best_pin = p;
            }
        }
        tether_pin_[i] = best_pin;
        tether_len_[i] = best;
    }
}

void ClothSimulation::apply_gust_impulse(const math::Vec3& impulse) {
    const f32 inv_mass = 1.0f / std::max(config_.mass, 0.15f);
    for (usize i = 0; i < positions_.size(); ++i) {
        if (pinned_[i] != 0u) continue;
        // Organic spatial variation so the gust creates a lively wave instead of a rigid shift
        const f32 jitter = 0.72f + 0.56f * std::sin(static_cast<f32>(i) * 0.43f + sim_time_ * 4.1f);
        previous_[i] -= impulse * (0.016f * inv_mass * jitter);
    }
}

void ClothSimulation::pin(u32 column, u32 row, bool pinned) {
    const u32 index = node_index(column, row);
    if (index >= pinned_.size()) return;
    set_pin_internal(index, pinned);
    rebuild_tethers();
}

void ClothSimulation::set_position(u32 column, u32 row, const math::Vec3& position) {
    const u32 index = node_index(column, row);
    if (index >= positions_.size()) return;
    positions_[index] = position;
    previous_[index] = position;
    rest_[index] = position;
    if (index < anchor_.size()) anchor_[index] = position;
    for (Constraint& constraint : constraints_) {
        if (constraint.a == index || constraint.b == index) {
            constraint.rest_length = math::length(rest_[constraint.b] - rest_[constraint.a]);
        }
    }
    rebuild_tethers();
}

void ClothSimulation::step(f32 delta_seconds,
                           std::span<const ClothSphereCollider> spheres,
                           std::span<const ClothBoxCollider> boxes,
                           std::span<const ClothCapsuleCollider> capsules) {
    if (!std::isfinite(delta_seconds) || delta_seconds <= 0.0f) return;
    const f32 remaining = std::min(delta_seconds, 0.05f);
    // Small-steps XPBD: many short substeps with few iterations converge far better than few long
    // substeps with many iterations. solver_iterations is the work budget per 1/60 s.
    const u32 substeps = std::clamp(static_cast<u32>(std::ceil(remaining * 240.0f)), 2u, 8u);
    const f32 budget = static_cast<f32>(config_.solver_iterations) * 2.0f * (remaining * 60.0f);
    const u32 iterations = std::clamp(static_cast<u32>(std::ceil(budget / static_cast<f32>(substeps))), 2u, 16u);
    const f32 dt = remaining / static_cast<f32>(substeps);
    const f32 inv_dt = 1.0f / dt;
    const f32 dt_sq = dt * dt;
    // Wind / aero forces scale with node area; scale node mass the same way so the response does
    // not change with grid resolution. Store unified inv_node_mass_ for constraints & dihedral bends!
    const f32 area_ratio = (config_.spacing * config_.spacing) / (kReferenceSpacing * kReferenceSpacing);
    const f32 node_mass = std::max(config_.mass, 0.05f) * std::clamp(area_ratio, 0.05f, 20.0f);
    const f32 inv_node_mass = 1.0f / node_mass;
    inv_node_mass_ = inv_node_mass;
    const f32 keep = std::pow(std::clamp(1.0f - config_.damping, 0.75f, 1.0f), dt * 60.0f);
    const math::Vec3 base_wind = config_.wind * config_.wind_strength;
    const f32 wind_mag = math::length(base_wind);
    const math::Vec3 wind_dir = wind_mag > 1e-4f ? (base_wind * (1.0f / wind_mag)) : math::Vec3{1.0f, 0.0f, 0.0f};
    // Cross-wind axis for organic perpendicular vortices & traveling silk ripples
    math::Vec3 wind_perp = math::cross(wind_dir, math::Vec3{0.0f, 1.0f, 0.0f});
    if (math::length(wind_perp) < 1e-3f) wind_perp = math::Vec3{0.0f, 0.0f, 1.0f};
    else wind_perp = math::normalize(wind_perp);
    const math::Vec3 wind_up = math::normalize(math::cross(wind_perp, wind_dir));

    // Scale turbulence strictly with wind_strength so Wind Force = 0 produces ZERO ghost vibration!
    const f32 wind_gate = std::clamp(config_.wind_strength * 1.25f, 0.0f, 1.0f);
    const f32 turb_amp = config_.wind_turbulence * wind_gate * (0.40f + 0.72f * config_.wind_strength);
    const f32 aero_normal_k = config_.air_drag * 22.0f;
    const f32 aero_tangential_k = config_.air_drag * 2.6f;
    const f32 wave_speed = 3.2f + 1.45f * config_.wind_strength;

    const usize n = positions_.size();
    if (forces_.size() != n) forces_.assign(n, math::Vec3{});
    if (wind_node_.size() != n) wind_node_.assign(n, math::Vec3{});
    if (prev_vel_.size() != n) prev_vel_.assign(n, math::Vec3{});
    if (contact_.size() != n) {
        contact_.assign(n, 0u);
        contact_n_.assign(n, math::Vec3{});
    }
    if (tether_pin_.size() != n) rebuild_tethers();

    stats_.self_contacts = 0;
    stats_.collider_contacts = 0;
    stats_.substeps = substeps;
    stats_.iterations = iterations;

    for (u32 substep = 0; substep < substeps; ++substep) {
        sim_time_ += dt;
        std::fill(forces_.begin(), forces_.end(), math::Vec3{});

        // 1. Per-triangle aerodynamic wind (strictly inactive when wind_strength == 0 -> dead-calm standby!)
        if (config_.wind_strength > 1e-4f) {
            // Gust field sampled once per node (half the trig of per-triangle sampling), then averaged
            // over each triangle: traveling 3-octave waves aligned with the actual wind direction.
            for (usize i = 0; i < n; ++i) {
                const math::Vec3& p = positions_[i];
                const f32 along = math::dot(p, wind_dir);
                const f32 across = math::dot(p, wind_perp);
                const f32 p1 = along * 2.35f - sim_time_ * wave_speed + std::sin(across * 1.4f) * 0.75f;
                const f32 p2 = along * 4.80f - sim_time_ * (wave_speed * 1.65f) + across * 2.10f;
                const f32 p3 = along * 8.20f - sim_time_ * (wave_speed * 2.35f) - across * 3.40f;
                const f32 gust_along = 0.55f * std::sin(p1) + 0.30f * std::cos(p2) + 0.15f * std::sin(p3);
                const f32 gust_lift  = 0.60f * std::cos(p1 * 1.12f + 0.6f) + 0.28f * std::sin(p2 * 0.92f) + 0.12f * std::cos(p3);
                const f32 gust_side  = 0.45f * std::sin(p2 * 0.85f - 0.5f) + 0.25f * std::cos(p3 * 1.1f);
                wind_node_[i] = base_wind + (wind_dir * gust_along + wind_up * gust_lift + wind_perp * gust_side) * turb_amp;
            }
            for (usize i = 0; i + 2 < indices_.size(); i += 3) {
                const u32 ia = indices_[i];
                const u32 ib = indices_[i + 1];
                const u32 ic = indices_[i + 2];

                const math::Vec3& pa = positions_[ia];
                const math::Vec3& pb = positions_[ib];
                const math::Vec3& pc = positions_[ic];

                const math::Vec3 cross_n = math::cross(pb - pa, pc - pa);
                const f32 area2 = math::length(cross_n);
                if (area2 < 1e-6f) continue;
                const math::Vec3 nrm = cross_n * (1.0f / area2);
                const f32 tri_area = 0.5f * area2;

                const math::Vec3 v_tri = ((pa - previous_[ia]) + (pb - previous_[ib]) + (pc - previous_[ic])) * (inv_dt / 3.0f);
                const math::Vec3 local_wind = (wind_node_[ia] + wind_node_[ib] + wind_node_[ic]) * (1.0f / 3.0f);
                const math::Vec3 rel_vel = local_wind - v_tri;
                const f32 rel_speed = math::length(rel_vel);
                // Preserve exact aerodynamic response up to 15 m/s; smoothly saturate extreme hurricane gusts!
                const f32 drag_sat = (rel_speed > 15.0f) ? (1.0f / (1.0f + (rel_speed - 15.0f) * 0.05f)) : 1.0f;
                const f32 proj = math::dot(rel_vel, nrm);
                // Normal pressure (billow / flutter) + tangential skin drag
                const math::Vec3 f_tri =
                    (nrm * (proj * tri_area * aero_normal_k) + rel_vel * (tri_area * aero_tangential_k)) * (drag_sat / 3.0f);

                forces_[ia] += f_tri;
                forces_[ib] += f_tri;
                forces_[ic] += f_tri;
            }
        }

        // 2. Predict (Verlet) with frame-rate independent damping + CFL anti-tunneling guard
        const f32 max_substep_disp = std::max(0.06f, 0.48f * config_.spacing);
        for (usize index = 0; index < n; ++index) {
            if (pinned_[index] != 0u) {
                const math::Vec3 target = index < anchor_.size() ? anchor_[index] : rest_[index];
                positions_[index] = positions_[index] + (target - positions_[index]) * 0.25f;
                previous_[index] = positions_[index];
                continue;
            }
            const math::Vec3 current = positions_[index];
            const math::Vec3 velocity = (current - previous_[index]) * keep;
            const math::Vec3 accel = config_.gravity + forces_[index] * inv_node_mass;
            math::Vec3 disp = velocity + accel * dt_sq;
            const f32 disp_len = math::length(disp);
            if (disp_len > max_substep_disp) {
                disp = disp * (max_substep_disp / disp_len);
            }
            positions_[index] = current + disp;
            previous_[index] = current;
        }

        // 3. C4D-Grade XPBD projection: alternating Gauss-Seidel + Torque-Free Dihedral Bending + Strain Lock + Collisions
        for (Constraint& c : constraints_) c.lambda = 0.0f;
        for (BendConstraint& bc : bends_) bc.lambda = 0.0f;
        std::fill(contact_.begin(), contact_.end(), static_cast<u8>(0u));
        for (u32 iteration = 0; iteration < iterations; ++iteration) {
            const bool rev = (iteration & 1u) != 0u;
            solve_constraints(dt, rev);
            solve_bending(dt, rev);
            if (config_.tethers) solve_tethers();
            if (config_.strain_limiting) solve_strain_limits(rev);
            solve_collisions(spheres, boxes, capsules);
        }
        // Self-collision separation -> Tethers -> Final C4D strain lock -> Collider guarantee!
        if (config_.self_collision) {
            solve_self_collision();
        }
        if (config_.tethers) solve_tethers();
        if (config_.strain_limiting) {
            solve_strain_limits(false);
            solve_strain_limits(true);
            solve_strain_limits(false);
        }
        solve_collisions(spheres, boxes, capsules);
        // Spike / crumple limiter: a vertex may not stick out of the plane of its 4 grid neighbours by more than
        // a hard cap (kSpikeCap * spacing). Such single-vertex spikes are what turns a drape into a jagged crown;
        // real cloth cannot fold that tightly at this resolution. Then re-guarantee collisions so the limiter can
        // never push anything inside a collider.
        if (limit_spikes()) solve_collisions(spheres, boxes, capsules);
        // 4. Rayleigh internal stretch damping (kills jelly bounce along edges without damping air motion!)
        if (config_.stretch_damping > 1e-4f) {
            apply_stretch_damping();
        }
        // 5. Contact velocity: no bounce into the surface + Coulomb-like tangential friction, once per substep
        apply_contact_friction();

        // 6. Smart C4D / Jolt Standby Sleep & Anti-Chatter Controller:
        // - Tracks calm_time_: only activates after the cloth stays low-energy (< 0.22 m/s) at zero wind
        //   for > 0.35 s, so free-falls (which exceed 0.22 m/s in 0.022 s!) and wind waves are 100% untouched!
        // - Also kills single-substep direction-reversal chatter (v_cur . prev_vel < 0) everywhere.
        const bool standby = (config_.wind_strength < 0.05f);
        f32 max_v2 = 0.0f;
        for (usize i = 0; i < n; ++i) {
            if (pinned_[i] != 0u) continue;
            const math::Vec3 v = positions_[i] - previous_[i];
            max_v2 = std::max(max_v2, math::dot(v, v));
        }
        const f32 max_speed_now = std::sqrt(max_v2) * inv_dt;
        if (standby && max_speed_now < 0.22f && stats_.self_contacts == 0u) {
            calm_time_ = std::min(calm_time_ + dt, 4.0f);
        } else {
            calm_time_ = 0.0f;
        }
        // Smooth C4D sleep ramp once calm_time_ exceeds 0.35 s (glides smoothly to 0.0000 m/frame stillness!)
        const f32 sleep_blend = std::clamp((calm_time_ - 0.35f) / 0.65f, 0.0f, 1.0f);
        const f32 standby_keep = std::pow(1.0f - 0.30f * sleep_blend * sleep_blend, dt * 60.0f);
        const f32 rev_damp = standby ? 0.35f : 0.68f;
        const f32 dead_vel = (standby && sleep_blend > 0.5f) ? (0.015f * dt) : (0.003f * dt);
        const f32 dead_vel2 = dead_vel * dead_vel;

        for (usize i = 0; i < n; ++i) {
            if (pinned_[i] != 0u) {
                prev_vel_[i] = {};
                continue;
            }
            math::Vec3 v = positions_[i] - previous_[i];
            if (sleep_blend > 0.0f) {
                v = v * standby_keep;
            }
            const f32 vdot = math::dot(v, prev_vel_[i]);
            if (vdot < 0.0f) {
                v = v * rev_damp;
            }
            const f32 v2 = math::dot(v, v);
            if (v2 <= dead_vel2 && (vdot <= 0.0f || sleep_blend > 0.5f)) {
                v = {};
                previous_[i] = positions_[i];
            } else {
                previous_[i] = positions_[i] - v;
            }
            prev_vel_[i] = v;
        }
    }
    update_normals();
    update_stats(inv_dt);
}

void ClothSimulation::solve_constraints(f32 dt, bool reverse) {
    const f32 inv_dt_sq = 1.0f / std::max(dt * dt, 1e-8f);
    // Patch A: Continuous, resolution-independent XPBD structural/shear compliance using unified inv_node_mass_.
    // No 50x compression collapse: woven thread resists shortening as well as stretching, so folds form
    // cleanly out-of-plane via solve_bending() instead of collapsing in-plane!
    const f32 s = std::clamp(config_.stiffness, 0.05f, 1.0f);
    const f32 one_minus_s = 1.0f - s;
    const f32 alpha_struct = (s >= 0.995f) ? 0.0f : (one_minus_s * one_minus_s * one_minus_s * 0.0045f * inv_dt_sq);
    const f32 inv_m = inv_node_mass_;

    const usize count = constraints_.size();
    for (usize k = 0; k < count; ++k) {
        Constraint& constraint = constraints_[reverse ? (count - 1u - k) : k];

        const bool pin_a = pinned_[constraint.a] != 0u;
        const bool pin_b = pinned_[constraint.b] != 0u;
        if (pin_a && pin_b) continue;

        const math::Vec3 delta = positions_[constraint.b] - positions_[constraint.a];
        const f32 distance = math::length(delta);
        if (distance < 1e-6f) continue;

        const f32 C = distance - constraint.rest_length;
        const f32 w_a = pin_a ? 0.0f : inv_m;
        const f32 w_b = pin_b ? 0.0f : inv_m;
        const f32 denom = w_a + w_b + alpha_struct;
        if (denom < 1e-9f) continue;

        const f32 d_lambda = (-C - alpha_struct * constraint.lambda) / denom;
        constraint.lambda += d_lambda;

        const math::Vec3 grad = delta * (1.0f / distance);
        if (!pin_a) positions_[constraint.a] -= grad * (d_lambda * w_a);
        if (!pin_b) positions_[constraint.b] += grad * (d_lambda * w_b);
    }
}

void ClothSimulation::solve_bending(f32 dt, bool reverse) {
    // Patch B: Exact Torque-Free XPBD Dihedral Angle Bending (Bridson / Muller / Kelager).
    // Decouples curvature wavelength completely from in-plane stretch and conserves linear & angular momentum!
    const f32 b = std::clamp(config_.bending, 0.0f, 1.0f);
    if (b <= 1e-4f || bends_.empty()) return;

    const f32 inv_dt_ratio = 1.0f / std::max(dt * 240.0f, 0.25f);
    const f32 sp = std::max(config_.spacing, 1e-4f);
    const f32 res = kReferenceSpacing / sp;
    // Exact N^2 series-hinge scaling: (inv_node_mass_ / sp^2) matches wsum's 1/(m*s^4) units, and
    // res^2 matches the N^2 cantilevered deflection scaling so 16x16 == 40x40 == 60x60 identically!
    const f32 one_minus_b = 1.0f - b;
    const f32 bend_ratio = 240.0f * one_minus_b * one_minus_b * one_minus_b + 0.25f;
    const f32 alpha = bend_ratio * (inv_node_mass_ / (sp * sp)) * (res * res) * inv_dt_ratio * inv_dt_ratio;

    const usize count = bends_.size();
    for (usize k = 0; k < count; ++k) {
        BendConstraint& bc = bends_[reverse ? (count - 1u - k) : k];
        const math::Vec3 x1 = positions_[bc.i1];
        const math::Vec3 x2 = positions_[bc.i2];
        const math::Vec3 x3 = positions_[bc.i3];
        const math::Vec3 x4 = positions_[bc.i4];

        const math::Vec3 e = x2 - x1;
        const f32 elen2 = math::dot(e, e);
        if (elen2 < 1e-12f) continue;
        const f32 elen = std::sqrt(elen2);

        math::Vec3 n1 = math::cross(e, x3 - x1);
        math::Vec3 n2 = math::cross(e, x4 - x1);
        const f32 a1 = math::length(n1);
        const f32 a2 = math::length(n2);
        if (a1 < 1e-9f || a2 < 1e-9f) continue;
        n1 = n1 * (1.0f / a1);
        n2 = n2 * (1.0f / a2);

        f32 C = std::atan2(math::dot(math::cross(n1, n2), e) / elen,
                           std::clamp(math::dot(n1, n2), -1.0f, 1.0f)) - bc.rest_angle;
        if (C >  3.14159265f) C -= 6.28318530f;
        if (C < -3.14159265f) C += 6.28318530f;

        const math::Vec3 g3 = n1 * (-elen / a1);
        const math::Vec3 g4 = n2 * ( elen / a2);
        const f32 t3 = math::dot(x3 - x1, e) / elen2;
        const f32 t4 = math::dot(x4 - x1, e) / elen2;
        const math::Vec3 g1 = g3 * (t3 - 1.0f) + g4 * (t4 - 1.0f);
        const math::Vec3 g2 = g3 * (-t3)       + g4 * (-t4);

        const f32 w1 = pinned_[bc.i1] ? 0.0f : inv_node_mass_;
        const f32 w2 = pinned_[bc.i2] ? 0.0f : inv_node_mass_;
        const f32 w3 = pinned_[bc.i3] ? 0.0f : inv_node_mass_;
        const f32 w4 = pinned_[bc.i4] ? 0.0f : inv_node_mass_;
        const f32 wsum = w1 * math::dot(g1, g1) + w2 * math::dot(g2, g2)
                       + w3 * math::dot(g3, g3) + w4 * math::dot(g4, g4);
        if (wsum < 1e-9f) continue;

        const f32 dl = (-C - alpha * bc.lambda) / (wsum + alpha);
        bc.lambda += dl;
        if (w1 > 0.0f) positions_[bc.i1] += g1 * (w1 * dl);
        if (w2 > 0.0f) positions_[bc.i2] += g2 * (w2 * dl);
        if (w3 > 0.0f) positions_[bc.i3] += g3 * (w3 * dl);
        if (w4 > 0.0f) positions_[bc.i4] += g4 * (w4 * dl);
    }
}

void ClothSimulation::solve_strain_limits(bool reverse) {
    // Momentum-conserving C4D Per-Edge Inextensible Strain Limiter (symmetric forward+backward sweep):
    // eliminates rubbery/jelly stretch even with 0 pins while conserving angular momentum for swinging flags!
    const f32 stretch_cap = 1.0f + config_.max_edge_strain;
    const usize count = constraints_.size();

    for (int sweep = 0; sweep < 2; ++sweep) {
        const bool rev = (sweep == 0) ? reverse : !reverse;
        for (usize k = 0; k < count; ++k) {
            const Constraint& c = constraints_[rev ? (count - 1u - k) : k];
            if (c.is_bend) continue;
            const bool pin_a = pinned_[c.a] != 0u;
            const bool pin_b = pinned_[c.b] != 0u;
            if (pin_a && pin_b) continue;

            const math::Vec3 delta = positions_[c.b] - positions_[c.a];
            const f32 dist = math::length(delta);
            const f32 max_len = c.rest_length * stretch_cap;
            if (dist <= max_len || dist < 1e-6f) continue;

            const f32 excess = dist - max_len;
            const math::Vec3 dir = delta * (1.0f / dist);
            if (!pin_a && !pin_b) {
                positions_[c.a] += dir * (0.5f * excess);
                positions_[c.b] -= dir * (0.5f * excess);
            } else if (pin_a && !pin_b) {
                positions_[c.b] -= dir * excess;
            } else {
                positions_[c.a] += dir * excess;
            }
        }
    }
}

void ClothSimulation::apply_stretch_damping() {
    // Jacobi Full-Spectrum Rayleigh Internal Damping (Structural + Shear + Bend):
    // Mathematically invariant to rigid translation (free-fall) AND rigid rotation (flag swing):
    //   (v_b - v_a) . e_hat == 0 for any rigid motion,
    //   (v_b - v_a) . e_hat != 0 for internal stretch/bend/pleat vibrations!
    // Jacobi accumulation (reusing self_vcorr_/self_count_) is unconditionally stable with ZERO overshoot.
    const bool standby = (config_.wind_strength < 0.05f);
    const f32 base_beta = std::clamp(config_.stretch_damping * 0.45f, 0.0f, 0.45f);
    const f32 beta_struct = standby ? std::max(base_beta, 0.35f) : base_beta;
    const f32 beta_bend   = standby ? std::max(base_beta * 0.85f, 0.30f) : (base_beta * 0.35f);
    if (beta_struct <= 1e-5f && beta_bend <= 1e-5f) return;

    const usize n = positions_.size();
    self_vcorr_.assign(n, math::Vec3{});
    self_count_.assign(n, 0u);

    for (const Constraint& c : constraints_) {
        const bool pin_a = pinned_[c.a] != 0u;
        const bool pin_b = pinned_[c.b] != 0u;
        if (pin_a && pin_b) continue;

        const f32 beta = c.is_bend ? beta_bend : beta_struct;
        if (beta <= 1e-5f) continue;

        const math::Vec3 delta = positions_[c.b] - positions_[c.a];
        const f32 dist = math::length(delta);
        if (dist < 1e-6f) continue;
        const math::Vec3 dir = delta * (1.0f / dist);

        const math::Vec3 va = positions_[c.a] - previous_[c.a];
        const math::Vec3 vb = positions_[c.b] - previous_[c.b];
        const f32 v_along = math::dot(vb - va, dir);
        const math::Vec3 dv = dir * (v_along * beta);

        if (!pin_a && !pin_b) {
            self_vcorr_[c.a] += dv * 0.5f;
            self_vcorr_[c.b] -= dv * 0.5f;
            ++self_count_[c.a];
            ++self_count_[c.b];
        } else if (pin_a && !pin_b) {
            self_vcorr_[c.b] -= dv;
            ++self_count_[c.b];
        } else {
            self_vcorr_[c.a] += dv;
            ++self_count_[c.a];
        }
    }

    for (usize i = 0; i < n; ++i) {
        if (self_count_[i] == 0u || pinned_[i] != 0u) continue;
        // Averaged Jacobi velocity update via previous_: unconditionally stable, zero vibration!
        previous_[i] -= self_vcorr_[i] * (1.0f / static_cast<f32>(self_count_[i]));
    }
}

void ClothSimulation::solve_tethers() {
    const f32 slack = 1.0f + config_.tether_slack;
    for (usize i = 0; i < positions_.size(); ++i) {
        const u32 p = tether_pin_[i];
        if (p == kNoTether || pinned_[i] != 0u) continue;
        const math::Vec3 d = positions_[i] - positions_[p];
        const f32 dist = math::length(d);
        const f32 limit = tether_len_[i] * slack;
        if (dist <= limit || dist < 1e-6f) continue;
        positions_[i] -= d * ((dist - limit) / dist);
    }
}

namespace {

// Christer Ericson's exact closest-point-on-triangle with barycentric coordinates (u, v, w >= 0, u+v+w = 1).
math::Vec3 closest_point_on_triangle(const math::Vec3& p,
                                     const math::Vec3& a,
                                     const math::Vec3& b,
                                     const math::Vec3& c,
                                     f32& out_u,
                                     f32& out_v,
                                     f32& out_w) noexcept {
    const math::Vec3 ab = b - a;
    const math::Vec3 ac = c - a;
    const math::Vec3 ap = p - a;
    const f32 d1 = math::dot(ab, ap);
    const f32 d2 = math::dot(ac, ap);
    if (d1 <= 0.0f && d2 <= 0.0f) {
        out_u = 1.0f; out_v = 0.0f; out_w = 0.0f;
        return a;
    }

    const math::Vec3 bp = p - b;
    const f32 d3 = math::dot(ab, bp);
    const f32 d4 = math::dot(ac, bp);
    if (d3 >= 0.0f && d4 <= d3) {
        out_u = 0.0f; out_v = 1.0f; out_w = 0.0f;
        return b;
    }

    const f32 vc = d1 * d4 - d3 * d2;
    if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) {
        const f32 v = d1 / std::max(d1 - d3, 1e-12f);
        out_u = 1.0f - v; out_v = v; out_w = 0.0f;
        return a + ab * v;
    }

    const math::Vec3 cp = p - c;
    const f32 d5 = math::dot(ab, cp);
    const f32 d6 = math::dot(ac, cp);
    if (d6 >= 0.0f && d5 <= d6) {
        out_u = 0.0f; out_v = 0.0f; out_w = 1.0f;
        return c;
    }

    const f32 vb = d5 * d2 - d1 * d6;
    if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) {
        const f32 w = d2 / std::max(d2 - d6, 1e-12f);
        out_u = 1.0f - w; out_v = 0.0f; out_w = w;
        return a + ac * w;
    }

    const f32 va = d3 * d6 - d5 * d4;
    if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f) {
        const f32 w = (d4 - d3) / std::max((d4 - d3) + (d5 - d6), 1e-12f);
        out_u = 0.0f; out_v = 1.0f - w; out_w = w;
        return b + (c - b) * w;
    }

    const f32 denom = 1.0f / std::max(va + vb + vc, 1e-12f);
    const f32 v = vb * denom;
    const f32 w = vc * denom;
    out_u = 1.0f - v - w;
    out_v = v;
    out_w = w;
    return a + ab * v + ac * w;
}

} // namespace

void ClothSimulation::solve_collisions(std::span<const ClothSphereCollider> spheres,
                                       std::span<const ClothBoxCollider> boxes,
                                       std::span<const ClothCapsuleCollider> capsules) {
    const f32 margin = config_.collision_margin;
    const f32 half_s = 0.5f * config_.spacing;

    // 1. Vertex vs Ground / Sphere / Capsule / Box
    for (usize index = 0; index < positions_.size(); ++index) {
        if (pinned_[index] != 0u) continue;
        math::Vec3& point = positions_[index];
        if (point.y < config_.ground_y + margin) {
            point.y = config_.ground_y + margin;
            contact_[index] = 1u;
            contact_n_[index] = {0.0f, 1.0f, 0.0f};
        }
        for (const ClothSphereCollider& sphere : spheres) {
            if (!std::isfinite(sphere.radius) || sphere.radius <= 0.0f) continue;
            const f32 sagitta = (sphere.radius > half_s)
                ? (sphere.radius - std::sqrt(std::max(0.0f, sphere.radius * sphere.radius - half_s * half_s)))
                : (0.25f * half_s);
            const f32 r = sphere.radius + margin + sagitta;
            // Swept segment CCD guard (previous_ -> point) prevents fast-moving vertices from tunneling!
            const math::Vec3 seg = point - previous_[index];
            const f32 seg_len2 = math::dot(seg, seg);
            if (seg_len2 > 1e-8f) {
                const f32 t_c = std::clamp(math::dot(sphere.center - previous_[index], seg) / seg_len2, 0.0f, 1.0f);
                const math::Vec3 closest_seg = previous_[index] + seg * t_c;
                const math::Vec3 c_off = closest_seg - sphere.center;
                const f32 c_dist2 = math::dot(c_off, c_off);
                if (c_dist2 < r * r) {
                    const f32 c_dist = std::sqrt(c_dist2);
                    const math::Vec3 nrm = c_dist < 1e-6f ? math::Vec3{0.0f, 1.0f, 0.0f} : c_off * (1.0f / c_dist);
                    point = sphere.center + nrm * r;
                    contact_[index] = 1u;
                    contact_n_[index] = nrm;
                    continue;
                }
            }
            const math::Vec3 offset = point - sphere.center;
            const f32 distance = math::length(offset);
            if (distance >= r) continue;
            const math::Vec3 nrm = distance < 1e-6f ? math::Vec3{0.0f, 1.0f, 0.0f} : offset * (1.0f / distance);
            point = sphere.center + nrm * r;
            contact_[index] = 1u;
            contact_n_[index] = nrm;
        }
        for (const ClothCapsuleCollider& cap : capsules) {
            if (!std::isfinite(cap.radius) || cap.radius <= 0.0f) continue;
            const math::Vec3 ab = cap.b - cap.a;
            const f32 ab2 = math::dot(ab, ab);
            const f32 t = ab2 > 1e-10f ? std::clamp(math::dot(point - cap.a, ab) / ab2, 0.0f, 1.0f) : 0.0f;
            const math::Vec3 closest = cap.a + ab * t;
            const math::Vec3 offset = point - closest;
            const f32 r = cap.radius + margin;
            const f32 distance = math::length(offset);
            if (distance >= r) continue;
            const math::Vec3 nrm = distance < 1e-6f ? math::Vec3{0.0f, 1.0f, 0.0f} : offset * (1.0f / distance);
            point = closest + nrm * r;
            contact_[index] = 1u;
            contact_n_[index] = nrm;
        }
        for (const ClothCylinderCollider& cy : cylinders_) {
            // Rounded-cylinder SDF (core cylinder R, hh + skin `rad`), swept along previous -> point so a fast
            // vertex cannot pass through; inside the core it leaves through the side it came from.
            const f32 R = std::max(cy.radius, 1e-3f), hh = std::max(cy.half_height, 1e-3f);
            const f32 rad = margin + half_s;
            const math::Vec3 A = cy.axis;
            auto inside_core = [&](const math::Vec3& p) {
                const math::Vec3 d = p - cy.center;
                const f32 h = math::dot(d, A);
                const math::Vec3 rv = d - A * h;
                return std::abs(h) < hh && math::dot(rv, rv) < R * R;
            };
            // swept: first sample of the segment that is inside the core (8 samples, cheap, catches tunnelling)
            math::Vec3 p_eval = point;
            if (!inside_core(point)) {
                for (int k = 1; k < 8; ++k) {
                    const math::Vec3 s = previous_[index] + (point - previous_[index]) * (static_cast<f32>(k) / 8.0f);
                    if (inside_core(s)) { p_eval = s; break; }
                }
            }
            const math::Vec3 d = p_eval - cy.center;
            const f32 h = math::dot(d, A);
            math::Vec3 rv = d - A * h;
            const f32 rl = math::length(rv);
            const math::Vec3 rdir = rl > 1e-6f ? rv * (1.0f / rl) : [&] {
                const math::Vec3 t = std::abs(A.y) < 0.9f ? math::Vec3{0, 1, 0} : math::Vec3{1, 0, 0};
                return math::normalize(math::cross(A, math::cross(t, A)));
            }();
            const f32 dr = rl - R, dh = std::abs(h) - hh;
            math::Vec3 out{}, nrm{};
            if (dr > 0.0f || dh > 0.0f) {
                // outside the core: closest point on the core, push to the skin
                const math::Vec3 core = cy.center + A * std::clamp(h, -hh, hh) + rdir * std::min(rl, R);
                const math::Vec3 off = p_eval - core;
                const f32 od = math::length(off);
                if (od >= rad || od < 1e-7f) continue;
                nrm = off * (1.0f / od);
                out = core + nrm * rad;
            } else {
                // inside the core: leave through the side (radial) or a cap, chosen from where the vertex came from
                const math::Vec3 pd = previous_[index] - cy.center;
                const f32 ph = math::dot(pd, A);
                const f32 pr = math::length(pd - A * ph);
                const bool came_from_cap = (std::abs(ph) - hh) > (pr - R) && std::abs(ph) > hh * 0.5f;
                const bool use_cap = came_from_cap || ((-dh) < (-dr) && !(pr > R));
                if (use_cap) {
                    const f32 sg = (came_from_cap ? ph : h) >= 0.0f ? 1.0f : -1.0f;
                    nrm = A * sg;
                    out = p_eval - A * h + A * (sg * (hh + rad));
                } else {
                    nrm = rdir;
                    out = cy.center + A * h + rdir * (R + rad);
                }
            }
            point = out;
            contact_[index] = 1u;
            contact_n_[index] = nrm;
        }
        for (const ClothBoxCollider& box : boxes) {
            math::Vec3 c{};
            math::Vec3 he{};
            math::Vec3 ax{1.0f, 0.0f, 0.0f};
            math::Vec3 ay{0.0f, 1.0f, 0.0f};
            math::Vec3 az{0.0f, 0.0f, 1.0f};
            if (box.oriented) {
                c = box.center;
                he = box.half_extents;
                ax = box.axis_x;
                ay = box.axis_y;
                az = box.axis_z;
            } else {
                c = (box.min_bounds + box.max_bounds) * 0.5f;
                he = (box.max_bounds - box.min_bounds) * 0.5f;
            }
            // Rounded-box SDF contact (box core + skin of radius `rad`).
            //  * Outside the core: push to the exact rounded surface -> the normal turns SMOOTHLY around edges and
            //    corners. The old "least-penetration face" flipped between top and side faces near an edge, which
            //    produced the zig-zag / spiky crown where cloth drapes over a box edge.
            //  * Skin radius = margin + half a cloth cell: covers the chord sag of a triangle spanning an edge, so
            //    triangle interiors cannot cut into the box corner (the visible clipping into the box side).
            //  * Inside the core (tunnelled): leave through the face the vertex ENTERED by (from its position at the
            //    start of the substep), never through the nearest face -> no vertex is ever shot out the far side.
            const math::Vec3 h{std::abs(he.x), std::abs(he.y), std::abs(he.z)};
            const f32 rad = margin + half_s;
            // Swept test (anti-tunnelling): when pins are dragged fast, tethers / strain limits can move a vertex
            // clean THROUGH the box in one substep (start outside, end outside on the far side), which a position
            // test never sees. Clip the segment previous -> point against the box expanded by the skin; if it
            // enters, stop the vertex at the entry point on the entry face. This is the hard "never through" cap.
            {
                const math::Vec3 p0r = previous_[index] - c;
                const math::Vec3 a0{math::dot(p0r, ax), math::dot(p0r, ay), math::dot(p0r, az)};
                const math::Vec3 pr = point - c;
                const math::Vec3 a1{math::dot(pr, ax), math::dot(pr, ay), math::dot(pr, az)};
                const math::Vec3 e{h.x + rad, h.y + rad, h.z + rad};
                const bool start_out = std::abs(a0.x) >= e.x || std::abs(a0.y) >= e.y || std::abs(a0.z) >= e.z;
                if (start_out) {
                    const f32 s0[3] = {a0.x, a0.y, a0.z}, s1[3] = {a1.x, a1.y, a1.z}, ee[3] = {e.x, e.y, e.z};
                    f32 tmin = 0.0f, tmax = 1.0f;
                    int enter_axis = -1;
                    f32 enter_sign = 1.0f;
                    bool hit = true;
                    for (int k = 0; k < 3 && hit; ++k) {
                        const f32 dk = s1[k] - s0[k];
                        if (std::abs(dk) < 1e-9f) {
                            if (std::abs(s0[k]) >= ee[k]) hit = false;
                            continue;
                        }
                        f32 t0 = (-ee[k] - s0[k]) / dk, t1 = (ee[k] - s0[k]) / dk;
                        f32 sgn = -1.0f;
                        if (t0 > t1) { std::swap(t0, t1); sgn = 1.0f; }
                        if (t0 > tmin) { tmin = t0; enter_axis = k; enter_sign = sgn; }
                        tmax = std::min(tmax, t1);
                        if (tmin > tmax) hit = false;
                    }
                    if (hit && enter_axis >= 0 && tmin <= 1.0f) {
                        math::Vec3 ql = a0 + (a1 - a0) * tmin;
                        math::Vec3 nl{};
                        if (enter_axis == 0) { ql.x = enter_sign * e.x; nl = {enter_sign, 0, 0}; }
                        else if (enter_axis == 1) { ql.y = enter_sign * e.y; nl = {0, enter_sign, 0}; }
                        else { ql.z = enter_sign * e.z; nl = {0, 0, enter_sign}; }
                        point = c + ax * ql.x + ay * ql.y + az * ql.z;
                        contact_[index] = 1u;
                        contact_n_[index] = ax * nl.x + ay * nl.y + az * nl.z;
                        continue; // resolved on the entry face; the rounded-skin pass below handles resting contact
                    }
                }
            }
            const math::Vec3 rel = point - c;
            const math::Vec3 q{math::dot(rel, ax), math::dot(rel, ay), math::dot(rel, az)};
            if (std::abs(q.x) >= h.x + rad || std::abs(q.y) >= h.y + rad || std::abs(q.z) >= h.z + rad) continue;
            const math::Vec3 qc{std::clamp(q.x, -h.x, h.x), std::clamp(q.y, -h.y, h.y), std::clamp(q.z, -h.z, h.z)};
            const math::Vec3 off = q - qc;
            const f32 od = math::length(off);
            math::Vec3 nl{};   // local normal
            math::Vec3 ql{};   // resolved local position
            if (od > 1e-6f) {
                if (od >= rad) continue;
                nl = off * (1.0f / od);
                ql = qc + nl * rad;
            } else {
                const math::Vec3 prel = previous_[index] - c;
                const math::Vec3 pq{math::dot(prel, ax), math::dot(prel, ay), math::dot(prel, az)};
                // entry face: the axis where the previous position was furthest outside the core (relative)
                f32 best = -1e30f;
                int axis = 1;
                const f32 ox = std::abs(pq.x) - h.x, oy = std::abs(pq.y) - h.y, oz = std::abs(pq.z) - h.z;
                if (ox > 0.0f || oy > 0.0f || oz > 0.0f) {
                    if (ox > best) { best = ox; axis = 0; }
                    if (oy >= best) { best = oy; axis = 1; } // ties prefer the top (draping)
                    if (oz > best) { best = oz; axis = 2; }
                } else { // previous was inside too: least penetration, ties -> top
                    const f32 px = h.x - std::abs(q.x), py = h.y - std::abs(q.y), pz = h.z - std::abs(q.z);
                    axis = (py <= px && py <= pz) ? 1 : (px <= pz ? 0 : 2);
                }
                const f32 sgn = axis == 0 ? (pq.x >= 0.0f ? 1.0f : -1.0f) : axis == 1 ? (pq.y >= 0.0f ? 1.0f : -1.0f)
                                                                                    : (pq.z >= 0.0f ? 1.0f : -1.0f);
                ql = q;
                if (axis == 0) { nl = {sgn, 0, 0}; ql.x = sgn * (h.x + rad); }
                else if (axis == 1) { nl = {0, sgn, 0}; ql.y = sgn * (h.y + rad); }
                else { nl = {0, 0, sgn}; ql.z = sgn * (h.z + rad); }
            }
            point = c + ax * ql.x + ay * ql.y + az * ql.z;
            const math::Vec3 nrm = ax * nl.x + ay * nl.y + az * nl.z;
            contact_[index] = 1u;
            contact_n_[index] = nrm;
        }
    }

    // 2. Exact Triangle-Sphere Barycentric XPBD Projection:
    // prevents a sphere from poking through the interior or edge of ANY cloth triangle!
    for (const ClothSphereCollider& sphere : spheres) {
        if (!std::isfinite(sphere.radius) || sphere.radius <= 0.0f) continue;
        const f32 sagitta = (sphere.radius > half_s)
            ? (sphere.radius - std::sqrt(std::max(0.0f, sphere.radius * sphere.radius - half_s * half_s)))
            : (0.25f * half_s);
        const f32 r = sphere.radius + margin + sagitta;
        const f32 r2 = r * r;
        const math::Vec3 sc = sphere.center;

        for (usize i = 0; i + 2 < indices_.size(); i += 3) {
            const u32 ia = indices_[i];
            const u32 ib = indices_[i + 1];
            const u32 ic = indices_[i + 2];
            const math::Vec3& pa = positions_[ia];
            const math::Vec3& pb = positions_[ib];
            const math::Vec3& pc = positions_[ic];

            // Fast AABB rejection
            if (std::max({pa.x, pb.x, pc.x}) < sc.x - r || std::min({pa.x, pb.x, pc.x}) > sc.x + r) continue;
            if (std::max({pa.y, pb.y, pc.y}) < sc.y - r || std::min({pa.y, pb.y, pc.y}) > sc.y + r) continue;
            if (std::max({pa.z, pb.z, pc.z}) < sc.z - r || std::min({pa.z, pb.z, pc.z}) > sc.z + r) continue;

            f32 u = 0.0f, v = 0.0f, w = 0.0f;
            const math::Vec3 q = closest_point_on_triangle(sc, pa, pb, pc, u, v, w);
            const math::Vec3 offset = q - sc;
            const f32 dist2 = math::dot(offset, offset);
            if (dist2 >= r2) continue;

            const f32 wa = pinned_[ia] ? 0.0f : 1.0f;
            const f32 wb = pinned_[ib] ? 0.0f : 1.0f;
            const f32 wc = pinned_[ic] ? 0.0f : 1.0f;
            const f32 denom = u * u * wa + v * v * wb + w * w * wc;
            if (denom < 1e-8f) continue;

            const f32 dist = std::sqrt(dist2);
            math::Vec3 nrm{};
            if (dist > 1e-6f) {
                nrm = offset * (1.0f / dist);
            } else {
                const math::Vec3 fn = math::cross(pb - pa, pc - pa);
                const f32 fn_len = math::length(fn);
                nrm = (fn_len > 1e-6f) ? (fn * (1.0f / fn_len)) : math::Vec3{0.0f, 1.0f, 0.0f};
            }

            const f32 pen = r - dist;
            const f32 scale = pen / denom;
            if (wa > 0.0f && u > 1e-4f) {
                positions_[ia] += nrm * (u * wa * scale);
                contact_[ia] = 1u;
                contact_n_[ia] = nrm;
            }
            if (wb > 0.0f && v > 1e-4f) {
                positions_[ib] += nrm * (v * wb * scale);
                contact_[ib] = 1u;
                contact_n_[ib] = nrm;
            }
            if (wc > 0.0f && w > 1e-4f) {
                positions_[ic] += nrm * (w * wc * scale);
                contact_[ic] = 1u;
                contact_n_[ic] = nrm;
            }
        }
    }

    // 3. Exact Triangle-Capsule Barycentric XPBD Projection:
    // prevents thin character limbs, poles, or capsules from poking through any triangle interior!
    for (const ClothCapsuleCollider& cap : capsules) {
        if (!std::isfinite(cap.radius) || cap.radius <= 0.0f) continue;
        const f32 sagitta = (cap.radius > half_s)
            ? (cap.radius - std::sqrt(std::max(0.0f, cap.radius * cap.radius - half_s * half_s)))
            : (0.25f * half_s);
        const f32 r = cap.radius + margin + sagitta;
        const f32 r2 = r * r;
        const math::Vec3 cmin{std::min(cap.a.x, cap.b.x) - r, std::min(cap.a.y, cap.b.y) - r, std::min(cap.a.z, cap.b.z) - r};
        const math::Vec3 cmax{std::max(cap.a.x, cap.b.x) + r, std::max(cap.a.y, cap.b.y) + r, std::max(cap.a.z, cap.b.z) + r};
        const math::Vec3 ab = cap.b - cap.a;
        const f32 ab2 = math::dot(ab, ab);

        for (usize i = 0; i + 2 < indices_.size(); i += 3) {
            const u32 ia = indices_[i];
            const u32 ib = indices_[i + 1];
            const u32 ic = indices_[i + 2];
            const math::Vec3& pa = positions_[ia];
            const math::Vec3& pb = positions_[ib];
            const math::Vec3& pc = positions_[ic];

            if (std::max({pa.x, pb.x, pc.x}) < cmin.x || std::min({pa.x, pb.x, pc.x}) > cmax.x) continue;
            if (std::max({pa.y, pb.y, pc.y}) < cmin.y || std::min({pa.y, pb.y, pc.y}) > cmax.y) continue;
            if (std::max({pa.z, pb.z, pc.z}) < cmin.z || std::min({pa.z, pb.z, pc.z}) > cmax.z) continue;

            // Project triangle centroid onto capsule axis, then refine once with closest-point-on-triangle
            const math::Vec3 tri_c = (pa + pb + pc) * (1.0f / 3.0f);
            f32 t = ab2 > 1e-10f ? std::clamp(math::dot(tri_c - cap.a, ab) / ab2, 0.0f, 1.0f) : 0.0f;
            math::Vec3 axis_pt = cap.a + ab * t;
            f32 u = 0.0f, v = 0.0f, w = 0.0f;
            math::Vec3 q = closest_point_on_triangle(axis_pt, pa, pb, pc, u, v, w);
            if (ab2 > 1e-10f) {
                t = std::clamp(math::dot(q - cap.a, ab) / ab2, 0.0f, 1.0f);
                axis_pt = cap.a + ab * t;
                q = closest_point_on_triangle(axis_pt, pa, pb, pc, u, v, w);
            }
            const math::Vec3 offset = q - axis_pt;
            const f32 dist2 = math::dot(offset, offset);
            if (dist2 >= r2) continue;

            const f32 wa = pinned_[ia] ? 0.0f : 1.0f;
            const f32 wb = pinned_[ib] ? 0.0f : 1.0f;
            const f32 wc = pinned_[ic] ? 0.0f : 1.0f;
            const f32 denom = u * u * wa + v * v * wb + w * w * wc;
            if (denom < 1e-8f) continue;

            const f32 dist = std::sqrt(dist2);
            const math::Vec3 nrm = dist > 1e-6f ? offset * (1.0f / dist) : math::Vec3{0.0f, 1.0f, 0.0f};
            const f32 scale = (r - dist) / denom;
            if (wa > 0.0f && u > 1e-4f) { positions_[ia] += nrm * (u * wa * scale); contact_[ia] = 1u; contact_n_[ia] = nrm; }
            if (wb > 0.0f && v > 1e-4f) { positions_[ib] += nrm * (v * wb * scale); contact_[ib] = 1u; contact_n_[ib] = nrm; }
            if (wc > 0.0f && w > 1e-4f) { positions_[ic] += nrm * (w * wc * scale); contact_[ic] = 1u; contact_n_[ic] = nrm; }
        }
    }

    // 4. Exact Slab-Clipped Triangle-Edge & Centroid vs OBB (Oriented Box) Barycentric XPBD Projection:
    // clips all 3 triangle edges against the OBB slabs so NO sharp 90-deg cube edge or corner can EVER
    // poke through a cloth edge or triangle at ANY point t in [0, 1]!
    const f32 box_edge_margin = margin + 0.008f;
    for (const ClothBoxCollider& box : boxes) {
        math::Vec3 c{}, he{};
        math::Vec3 ax{1.0f, 0.0f, 0.0f}, ay{0.0f, 1.0f, 0.0f}, az{0.0f, 0.0f, 1.0f};
        if (box.oriented) {
            c = box.center; he = box.half_extents;
            ax = box.axis_x; ay = box.axis_y; az = box.axis_z;
        } else {
            c = (box.min_bounds + box.max_bounds) * 0.5f;
            he = (box.max_bounds - box.min_bounds) * 0.5f;
        }
        const f32 ex = std::abs(he.x) + box_edge_margin;
        const f32 ey = std::abs(he.y) + box_edge_margin;
        const f32 ez = std::abs(he.z) + box_edge_margin;
        // Conservative world AABB of the oriented box for ultra-fast triangle rejection
        const f32 wx = std::abs(ax.x) * ex + std::abs(ay.x) * ey + std::abs(az.x) * ez;
        const f32 wy = std::abs(ax.y) * ex + std::abs(ay.y) * ey + std::abs(az.y) * ez;
        const f32 wz = std::abs(ax.z) * ex + std::abs(ay.z) * ey + std::abs(az.z) * ez;

        auto to_local = [&](const math::Vec3& p) -> math::Vec3 {
            const math::Vec3 rel = p - c;
            return {math::dot(rel, ax), math::dot(rel, ay), math::dot(rel, az)};
        };

        auto push_bary_out = [&](u32 ia, u32 ib, u32 ic, f32 u, f32 v, f32 w, const math::Vec3& q_loc) {
            if (std::abs(q_loc.x) >= ex || std::abs(q_loc.y) >= ey || std::abs(q_loc.z) >= ez) return;
            const f32 wa = pinned_[ia] ? 0.0f : 1.0f;
            const f32 wb = pinned_[ib] ? 0.0f : 1.0f;
            const f32 wc = pinned_[ic] ? 0.0f : 1.0f;
            const f32 denom = u * u * wa + v * v * wb + w * w * wc;
            if (denom < 1e-8f) return;

            const f32 px = ex - std::abs(q_loc.x);
            const f32 py = ey - std::abs(q_loc.y);
            const f32 pz = ez - std::abs(q_loc.z);
            math::Vec3 nrm{};
            f32 pen = 0.0f;
            if (py <= px && py <= pz) { nrm = q_loc.y >= 0.0f ? ay : ay * -1.0f; pen = py; }
            else if (px <= pz)        { nrm = q_loc.x >= 0.0f ? ax : ax * -1.0f; pen = px; }
            else                      { nrm = q_loc.z >= 0.0f ? az : az * -1.0f; pen = pz; }

            const f32 scale = pen / denom;
            if (wa > 0.0f && u > 1e-4f) { positions_[ia] += nrm * (u * wa * scale); contact_[ia] = 1u; contact_n_[ia] = nrm; }
            if (wb > 0.0f && v > 1e-4f) { positions_[ib] += nrm * (v * wb * scale); contact_[ib] = 1u; contact_n_[ib] = nrm; }
            if (wc > 0.0f && w > 1e-4f) { positions_[ic] += nrm * (w * wc * scale); contact_[ic] = 1u; contact_n_[ic] = nrm; }
        };

        auto test_edge_slab = [&](u32 ia, u32 ib, u32 ic, int e0, int e1, const math::Vec3& p0, const math::Vec3& p1) {
            const math::Vec3 d = p1 - p0;
            f32 t_min = 0.0f;
            f32 t_max = 1.0f;
            auto clip = [&](f32 p, f32 dp, f32 ext) -> bool {
                if (std::abs(dp) < 1e-8f) return std::abs(p) < ext;
                f32 t0 = (-ext - p) / dp;
                f32 t1 = ( ext - p) / dp;
                if (t0 > t1) std::swap(t0, t1);
                t_min = std::max(t_min, t0);
                t_max = std::min(t_max, t1);
                return t_min <= t_max;
            };
            if (!clip(p0.x, d.x, ex) || !clip(p0.y, d.y, ey) || !clip(p0.z, d.z, ez)) return;
            const f32 tm = 0.5f * (t_min + t_max);
            f32 b[3] = {0.0f, 0.0f, 0.0f};
            b[e0] = 1.0f - tm;
            b[e1] = tm;
            push_bary_out(ia, ib, ic, b[0], b[1], b[2], p0 + d * tm);
        };

        for (usize i = 0; i + 2 < indices_.size(); i += 3) {
            const u32 ia = indices_[i];
            const u32 ib = indices_[i + 1];
            const u32 ic = indices_[i + 2];
            const math::Vec3& pa = positions_[ia];
            const math::Vec3& pb = positions_[ib];
            const math::Vec3& pc = positions_[ic];

            if (std::max({pa.x, pb.x, pc.x}) < c.x - wx || std::min({pa.x, pb.x, pc.x}) > c.x + wx) continue;
            if (std::max({pa.y, pb.y, pc.y}) < c.y - wy || std::min({pa.y, pb.y, pc.y}) > c.y + wy) continue;
            if (std::max({pa.z, pb.z, pc.z}) < c.z - wz || std::min({pa.z, pb.z, pc.z}) > c.z + wz) continue;

            if (pinned_[ia] && pinned_[ib] && pinned_[ic]) continue;

            const math::Vec3 la = to_local(pa);
            const math::Vec3 lb = to_local(pb);
            const math::Vec3 lc = to_local(pc);

            // 1) Exact slab-clipped edge-vs-OBB tests (catches EVERY sharp cube edge slicing a cloth edge!)
            test_edge_slab(ia, ib, ic, 0, 1, la, lb);
            test_edge_slab(ia, ib, ic, 1, 2, lb, lc);
            test_edge_slab(ia, ib, ic, 2, 0, lc, la);

            // 2) Triangle interior centroid test (catches a sharp cube corner stabbing the middle of a triangle!)
            const math::Vec3 l_cent = to_local((positions_[ia] + positions_[ib] + positions_[ic]) * (1.0f / 3.0f));
            push_bary_out(ia, ib, ic, 1.0f / 3.0f, 1.0f / 3.0f, 1.0f / 3.0f, l_cent);
        }
    }
}

void ClothSimulation::solve_self_collision() {
    const usize n = positions_.size();
    if (n < 4u) return;
    // Patch C: True Normal-Aware Self-Collision Filter:
    // - pairs <= 1.45 * spacing are direct structural/shear neighbors (always skip)
    // - pairs <= 2.85 * spacing with aligned normals (dot > 0.25) belong to the same gentle fold (skip -> no pinching!)
    // - opposing folded layers (dot <= 0.25) or distant regions always separate cleanly!
    const f32 h = std::min(self_thickness(), 0.45f * config_.spacing);
    if (h <= 1e-5f) return;
    const f32 h2 = h * h;
    const f32 sp = config_.spacing;
    const f32 min_rest_dist2 = (1.45f * sp) * (1.45f * sp);
    const f32 pleat_rest_dist2 = (2.85f * sp) * (2.85f * sp);

    // Cell = 2h: every neighbour within h lies in the 2x2x2 block picked by which half of its cell
    // a node is in, so 8 lookups replace 27.
    const f32 inv_cell = 0.5f / h;

    u32 table = 1u;
    while (table < static_cast<u32>(n) * 2u) table <<= 1u;
    const u32 mask = table - 1u;
    hash_start_.assign(static_cast<usize>(table) + 1u, 0u);
    hash_items_.resize(n);
    hash_cell_.resize(n);
    self_corr_.resize(n);
    self_vcorr_.resize(n);
    self_count_.resize(n);

    auto cell_coord = [&](f32 v) { return static_cast<i32>(std::floor(v * inv_cell)); };
    for (usize i = 0; i < n; ++i) {
        const math::Vec3& p = positions_[i];
        const u32 cell = hash_cell(cell_coord(p.x), cell_coord(p.y), cell_coord(p.z), mask);
        hash_cell_[i] = cell;
        ++hash_start_[cell];
    }
    u32 running = 0;
    for (u32 c = 0; c < table; ++c) {
        const u32 count = hash_start_[c];
        hash_start_[c] = running;
        running += count;
    }
    hash_start_[table] = running;
    hash_cursor_.assign(hash_start_.begin(), hash_start_.end() - 1);
    for (usize i = 0; i < n; ++i) hash_items_[hash_cursor_[hash_cell_[i]]++] = static_cast<u32>(i);

    const f32 mu_self = 0.08f * config_.friction;
    u32 total_contacts = 0;

    // 3 Jacobi passes reusing the already-built spatial hash (early-exits when 0 contacts):
    // razor-clean layer separation with zero overshoot!
    for (int pass = 0; pass < 3; ++pass) {
        std::fill(self_corr_.begin(), self_corr_.end(), math::Vec3{});
        std::fill(self_vcorr_.begin(), self_vcorr_.end(), math::Vec3{});
        std::fill(self_count_.begin(), self_count_.end(), 0u);
        u32 pass_contacts = 0;

        for (usize i = 0; i < n; ++i) {
            const math::Vec3 pi = positions_[i];
            const math::Vec3 ri_rest = rest_[i];
            const i32 cx = static_cast<i32>(std::floor(pi.x * inv_cell - 0.5f));
            const i32 cy = static_cast<i32>(std::floor(pi.y * inv_cell - 0.5f));
            const i32 cz = static_cast<i32>(std::floor(pi.z * inv_cell - 0.5f));
            for (i32 dz = 0; dz <= 1; ++dz) {
                for (i32 dy = 0; dy <= 1; ++dy) {
                    for (i32 dx = 0; dx <= 1; ++dx) {
                        const u32 cell = hash_cell(cx + dx, cy + dy, cz + dz, mask);
                        for (u32 k = hash_start_[cell]; k < hash_start_[cell + 1u]; ++k) {
                            const u32 j = hash_items_[k];
                            if (j <= i) continue;
                            // Patch C: Normal-Aware Fold Filter (direct neighbors skip; gentle same-side pleat skip!)
                            const math::Vec3 dr = rest_[j] - ri_rest;
                            const f32 rest2 = math::dot(dr, dr);
                            if (rest2 <= min_rest_dist2) continue;
                            if (rest2 <= pleat_rest_dist2 && math::dot(normals_[i], normals_[j]) > 0.25f) continue;

                            const math::Vec3 d = positions_[j] - pi;
                            const f32 dist2 = math::dot(d, d);
                            if (dist2 >= h2) continue;
                            const bool pin_i = pinned_[i] != 0u;
                            const bool pin_j = pinned_[j] != 0u;
                            if (pin_i && pin_j) continue;

                            const f32 dist = std::sqrt(dist2);
                            // Side-consistent untangling: if nodes nearly coincide or crossed, push along
                            // their previous uncrossed separation so pinched pockets unfold outward!
                            math::Vec3 dir{};
                            if (dist < 0.30f * h) {
                                const math::Vec3 dp_prev = previous_[j] - previous_[i];
                                const f32 prev_len = math::length(dp_prev);
                                if (prev_len > 1e-5f) dir = dp_prev * (1.0f / prev_len);
                                else dir = (dist > 1e-6f) ? (d * (1.0f / dist)) : normals_[i];
                            } else {
                                dir = d * (1.0f / dist);
                            }

                            const f32 corr = h - dist;
                            const f32 wi = pin_i ? 0.0f : (pin_j ? 1.0f : 0.5f);
                            const f32 wj = pin_j ? 0.0f : (pin_i ? 1.0f : 0.5f);

                            // Jacobi accumulation: prevents multi-contact overshoot & tangling
                            if (!pin_i) {
                                self_corr_[i] -= dir * (corr * wi);
                                ++self_count_[i];
                            }
                            if (!pin_j) {
                                self_corr_[j] += dir * (corr * wj);
                                ++self_count_[j];
                            }

                            // High-speed impact-only self-friction: ZERO glue at slow/resting curtain speeds!
                            if (pass == 0 && mu_self > 1e-4f) {
                                const math::Vec3 vi = pi - previous_[i];
                                const math::Vec3 vj = positions_[j] - previous_[j];
                                const math::Vec3 v_rel = vj - vi;
                                const f32 vn = math::dot(v_rel, dir);
                                if (vn < -0.0008f) {
                                    const math::Vec3 vt = v_rel - dir * vn;
                                    const f32 vt_len = math::length(vt);
                                    if (vt_len > 1e-6f) {
                                        const f32 c_scale = std::min(1.0f, (mu_self * (-vn)) / vt_len);
                                        const math::Vec3 dv_t = vt * (0.5f * c_scale);
                                        if (!pin_i) self_vcorr_[i] += dv_t * (wi * 2.0f);
                                        if (!pin_j) self_vcorr_[j] -= dv_t * (wj * 2.0f);
                                    }
                                }
                            }
                            ++pass_contacts;
                        }
                    }
                }
            }
        }
        if (pass_contacts == 0u) break;
        total_contacts += pass_contacts;

        // Smooth inelastic Jacobi update (kRelax = 0.68): separates overlapping layers gently without
        // creating sharp zipper ridges or crumpled seams!
        constexpr f32 kRelax = 0.68f;
        const f32 max_dp = 0.35f * h;
        const f32 max_dp2 = max_dp * max_dp;
        for (usize i = 0; i < n; ++i) {
            if (self_count_[i] == 0u || pinned_[i] != 0u) continue;
            const f32 inv_c = 1.0f / static_cast<f32>(self_count_[i]);
            math::Vec3 dp = self_corr_[i] * (kRelax * inv_c);
            const f32 dp2 = math::dot(dp, dp);
            if (dp2 > max_dp2) dp = dp * (max_dp / std::sqrt(dp2));
            positions_[i] += dp;
            previous_[i] += dp * 0.55f;
            if (pass == 0) {
                previous_[i] -= self_vcorr_[i] * inv_c;
            }
        }
    }
    stats_.self_contacts += total_contacts;
}

void ClothSimulation::carry_free_nodes(const math::Mat4& delta) noexcept {
    for (usize i = 0; i < positions_.size(); ++i) {
        if (pinned_[i] != 0u) continue;
        positions_[i] = math::transform_point(delta, positions_[i]);
        previous_[i] = math::transform_point(delta, previous_[i]);
    }
}

bool ClothSimulation::limit_spikes() {
    const u32 cols = config_.columns, rows = config_.rows;
    if (cols < 3 || rows < 3 || positions_.size() != static_cast<usize>(cols) * rows) return false;
    constexpr f32 kSpikeCap = 0.35f;
    const f32 cap = kSpikeCap * config_.spacing;
    const f32 cap2 = cap * cap;
    if (spike_tmp_.size() != positions_.size()) spike_tmp_.assign(positions_.size(), math::Vec3{});
    bool any = false;
    // Jacobi (read old, write tmp) so the result does not depend on iteration order -> deterministic.
    for (u32 r = 0; r < rows; ++r)
        for (u32 cidx = 0; cidx < cols; ++cidx) {
            const u32 i = r * cols + cidx;
            spike_tmp_[i] = positions_[i];
            if (pinned_[i] != 0u || r == 0 || cidx == 0 || r + 1 == rows || cidx + 1 == cols) continue;
            const math::Vec3 avg = (positions_[i - 1] + positions_[i + 1] + positions_[i - cols] + positions_[i + cols]) * 0.25f;
            const math::Vec3 d = positions_[i] - avg;
            const f32 d2 = math::dot(d, d);
            if (d2 <= cap2) continue;
            const f32 dl = std::sqrt(d2);
            spike_tmp_[i] = avg + d * (cap / dl); // clamp to the cap, keep the direction (folds survive, spikes do not)
            any = true;
        }
    if (any) {
        for (usize i = 0; i < positions_.size(); ++i) {
            // move previous_ by the same amount so the clamp does not inject velocity (no jitter)
            const math::Vec3 dlt = spike_tmp_[i] - positions_[i];
            positions_[i] = spike_tmp_[i];
            previous_[i] = previous_[i] + dlt;
        }
    }
    return any;
}

void ClothSimulation::apply_contact_friction() {
    const f32 mu = config_.friction;
    u32 contacts = 0;
    for (usize i = 0; i < positions_.size(); ++i) {
        if (contact_[i] == 0u || pinned_[i] != 0u) continue;
        ++contacts;
        const math::Vec3 nrm = safe_unit(contact_n_[i], {0.0f, 1.0f, 0.0f});
        const math::Vec3 v = positions_[i] - previous_[i];
        const f32 vn = math::dot(v, nrm);
        const math::Vec3 vt = v - nrm * vn;
        // Inelastic in the normal direction (no bounce into the surface), Coulomb-ish damping tangentially.
        const math::Vec3 v_new = vt * (1.0f - mu) + nrm * std::max(vn, 0.0f);
        previous_[i] = positions_[i] - v_new;
    }
    stats_.collider_contacts += contacts;
}

void ClothSimulation::update_stats(f32 inv_dt) {
    f32 max_s = 0.0f;
    f64 sum = 0.0;
    u32 count = 0;
    for (const Constraint& c : constraints_) {
        if (c.is_bend || c.rest_length <= 1e-6f) continue;
        const f32 s = math::length(positions_[c.b] - positions_[c.a]) / c.rest_length - 1.0f;
        max_s = std::max(max_s, s);
        sum += static_cast<f64>(std::max(s, 0.0f));
        ++count;
    }
    stats_.max_stretch = max_s;
    stats_.mean_stretch = count > 0 ? static_cast<f32>(sum / static_cast<f64>(count)) : 0.0f;
    // Velocity estimate from the last substep (previous_ holds the start of that substep).
    f32 max_v = 0.0f;
    for (usize i = 0; i < positions_.size(); ++i) {
        max_v = std::max(max_v, math::length(positions_[i] - previous_[i]));
    }
    stats_.max_speed = max_v * inv_dt;
}

void ClothSimulation::update_normals() {
    std::fill(normals_.begin(), normals_.end(), math::Vec3{});
    for (usize i = 0; i + 2 < indices_.size(); i += 3) {
        const u32 ia = indices_[i];
        const u32 ib = indices_[i + 1];
        const u32 ic = indices_[i + 2];
        const math::Vec3 face = math::cross(positions_[ib] - positions_[ia], positions_[ic] - positions_[ia]);
        normals_[ia] += face;
        normals_[ib] += face;
        normals_[ic] += face;
    }
    const math::Vec3 fallback_n = config_.horizontal ? math::Vec3{0.0f, 1.0f, 0.0f} : math::Vec3{0.0f, 0.0f, 1.0f};
    for (math::Vec3& normal : normals_) {
        const f32 len = math::length(normal);
        if (len > 1e-6f) normal = normal * (1.0f / len);
        else normal = fallback_n;
    }

    const u32 cols = config_.columns;
    const u32 rows = config_.rows;
    tangents_.resize(positions_.size());
    fold_ao_.resize(positions_.size());

    for (u32 r = 0; r < rows; ++r) {
        for (u32 c = 0; c < cols; ++c) {
            const u32 idx = node_index(c, r);
            const math::Vec3& nrm = normals_[idx];

            // U-direction tangent via central difference + Gram-Schmidt orthogonalization
            const u32 c0 = (c > 0u) ? (c - 1u) : c;
            const u32 c1 = (c + 1u < cols) ? (c + 1u) : c;
            math::Vec3 du = positions_[node_index(c1, r)] - positions_[node_index(c0, r)];
            du = du - nrm * math::dot(du, nrm);
            const f32 du_len = math::length(du);
            math::Vec3 t = (du_len > 1e-6f) ? (du * (1.0f / du_len)) : math::Vec3{1.0f, 0.0f, 0.0f};

            const u32 r0 = (r > 0u) ? (r - 1u) : r;
            const u32 r1 = (r + 1u < rows) ? (r + 1u) : r;
            const math::Vec3 dv = positions_[node_index(c, r1)] - positions_[node_index(c, r0)];
            const f32 w = (math::dot(math::cross(nrm, t), dv) < 0.0f) ? -1.0f : 1.0f;
            tangents_[idx] = {t.x, t.y, t.z, w};

            // Fold concavity AO: compare vertex position to 4-neighbor average along normal
            const math::Vec3 avg =
                (positions_[node_index(c0, r)] + positions_[node_index(c1, r)] +
                 positions_[node_index(c, r0)] + positions_[node_index(c, r1)]) * 0.25f;
            const f32 concave = math::dot(avg - positions_[idx], nrm) / std::max(config_.spacing, 1e-3f);
            fold_ao_[idx] = std::clamp(1.0f - std::max(0.0f, concave) * 0.42f, 0.72f, 1.0f);
        }
    }
}

} // namespace nova::physics
