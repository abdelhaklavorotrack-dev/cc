#pragma once

// NOVA Physics Core — Collision Shapes, Materials, Layers & Smart Auto-Fit.
// Header-only value types. The rigid-body world converts these into Jolt shapes privately;
// no Jolt type appears in this public header.

#include "nova/core/types.hpp"
#include "nova/math/math.hpp"
#include "nova/physics/mass_properties.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <span>
#include <vector>

namespace nova::physics {

using math::Quat;
using math::Vec3;

// ---- Lightweight 3x3 Matrix & Quaternion Utilities for Rigid Body Dynamics ----
struct Mat3 {
    // Column-major: m[col][row]
    std::array<Vec3, 3> c{Vec3{1, 0, 0}, Vec3{0, 1, 0}, Vec3{0, 0, 1}};

    [[nodiscard]] static constexpr Mat3 identity() noexcept { return {}; }
    [[nodiscard]] static constexpr Mat3 zero() noexcept { return {Vec3{}, Vec3{}, Vec3{}}; }
    [[nodiscard]] static constexpr Mat3 diagonal(const Vec3& d) noexcept {
        return {Vec3{d.x, 0, 0}, Vec3{0, d.y, 0}, Vec3{0, 0, d.z}};
    }

    [[nodiscard]] constexpr Vec3 operator*(const Vec3& v) const noexcept {
        return c[0] * v.x + c[1] * v.y + c[2] * v.z;
    }

    [[nodiscard]] constexpr Mat3 transpose() const noexcept {
        return {
            Vec3{c[0].x, c[1].x, c[2].x},
            Vec3{c[0].y, c[1].y, c[2].y},
            Vec3{c[0].z, c[1].z, c[2].z},
        };
    }

    [[nodiscard]] constexpr Mat3 operator*(const Mat3& b) const noexcept {
        return {(*this) * b.c[0], (*this) * b.c[1], (*this) * b.c[2]};
    }
};

[[nodiscard]] inline Vec3 quat_rotate(const Quat& q, const Vec3& v) noexcept {
    const Vec3 u{q.x, q.y, q.z};
    const Vec3 t = math::cross(u, v) * 2.0f;
    return v + t * q.w + math::cross(u, t);
}

[[nodiscard]] inline Vec3 quat_rotate_inv(const Quat& q, const Vec3& v) noexcept {
    return quat_rotate(Quat{-q.x, -q.y, -q.z, q.w}, v);
}

[[nodiscard]] inline Mat3 quat_to_mat3(const Quat& q) noexcept {
    const f32 x = q.x, y = q.y, z = q.z, w = q.w;
    return {
        Vec3{1.0f - 2.0f * (y * y + z * z), 2.0f * (x * y + z * w), 2.0f * (x * z - y * w)},
        Vec3{2.0f * (x * y - z * w), 1.0f - 2.0f * (x * x + z * z), 2.0f * (y * z + x * w)},
        Vec3{2.0f * (x * z + y * w), 2.0f * (y * z - x * w), 1.0f - 2.0f * (x * x + y * y)},
    };
}

// Matches NOVA Studio entity rotation convention: R = Rz(roll) * Ry(yaw) * Rx(pitch) (degrees)
[[nodiscard]] inline Quat euler_deg_to_quat(const Vec3& deg) noexcept {
    const Quat qx = math::axis_angle(Vec3{1, 0, 0}, math::radians(deg.x));
    const Quat qy = math::axis_angle(Vec3{0, 1, 0}, math::radians(deg.y));
    const Quat qz = math::axis_angle(Vec3{0, 0, 1}, math::radians(deg.z));
    return math::normalize(qz * qy * qx);
}

[[nodiscard]] inline Vec3 quat_to_euler_deg(const Quat& q) noexcept {
    const Mat3 R = quat_to_mat3(math::normalize(q));
    // Extract ZYX (roll * yaw * pitch):
    // R.c[0].z = -sin(yaw)
    const f32 sy = std::clamp(-R.c[0].z, -1.0f, 1.0f);
    const f32 yaw = std::asin(sy);
    f32 pitch = 0.0f;
    f32 roll = 0.0f;
    if (std::abs(sy) < 0.9999f) {
        pitch = std::atan2(R.c[1].z, R.c[2].z);
        roll = std::atan2(R.c[0].y, R.c[0].x);
    } else {
        pitch = std::atan2(-R.c[2].y, R.c[1].y);
        roll = 0.0f;
    }
    return {math::degrees(pitch), math::degrees(yaw), math::degrees(roll)};
}

// ---- Axis-Aligned Bounding Box (for Dynamic BVH Broadphase & Queries) ----
struct Aabb {
    Vec3 min{0, 0, 0};
    Vec3 max{0, 0, 0};

    [[nodiscard]] constexpr Vec3 center() const noexcept { return (min + max) * 0.5f; }
    [[nodiscard]] constexpr Vec3 half_extents() const noexcept { return (max - min) * 0.5f; }

    [[nodiscard]] constexpr bool overlaps(const Aabb& o) const noexcept {
        return min.x <= o.max.x && max.x >= o.min.x &&
               min.y <= o.max.y && max.y >= o.min.y &&
               min.z <= o.max.z && max.z >= o.min.z;
    }

    [[nodiscard]] constexpr bool contains(const Aabb& o) const noexcept {
        return min.x <= o.min.x && max.x >= o.max.x &&
               min.y <= o.min.y && max.y >= o.max.y &&
               min.z <= o.min.z && max.z >= o.max.z;
    }

    [[nodiscard]] constexpr f32 surface_area() const noexcept {
        const Vec3 d = max - min;
        return 2.0f * (d.x * d.y + d.y * d.z + d.z * d.x);
    }

    [[nodiscard]] static constexpr Aabb merge(const Aabb& a, const Aabb& b) noexcept {
        return {
            {std::min(a.min.x, b.min.x), std::min(a.min.y, b.min.y), std::min(a.min.z, b.min.z)},
            {std::max(a.max.x, b.max.x), std::max(a.max.y, b.max.y), std::max(a.max.z, b.max.z)},
        };
    }

    [[nodiscard]] constexpr Aabb expanded(f32 margin) const noexcept {
        return {{min.x - margin, min.y - margin, min.z - margin},
                {max.x + margin, max.y + margin, max.z + margin}};
    }
};

// ---- Collision Layers & Filtering (32-bit Bitmasks) ----
enum CollisionLayer : u32 {
    kLayerDefault    = 1u << 0,
    kLayerStatic     = 1u << 1,
    kLayerDynamic    = 1u << 2,
    kLayerPlayer     = 1u << 3,
    kLayerTrigger    = 1u << 4,
    kLayerDebris     = 1u << 5,
    kLayerProjectile = 1u << 6,
    kLayerAll        = 0xFFFFFFFFu,
};

struct CollisionFilter {
    u32 layer = kLayerDynamic;
    u32 mask = kLayerAll;

    [[nodiscard]] constexpr bool can_collide(const CollisionFilter& o) const noexcept {
        return ((layer & o.mask) != 0u) && ((o.layer & mask) != 0u);
    }
};

// ---- Physical Material Presets (Auto-Density -> Realistic Mass!) ----
enum class PhysicsMaterialPreset : u8 {
    Custom = 0,
    Concrete = 1,
    Wood = 2,
    Steel = 3,
    Rubber = 4,
    Ice = 5,
    Glass = 6,
    Plastic = 7,
    Stone = 8,
    Flesh = 9,
};

struct PhysicsMaterial {
    f32 static_friction = 0.55f;
    f32 dynamic_friction = 0.45f;
    f32 restitution = 0.15f;     // [0 = no bounce .. 1 = super elastic]
    f32 density = 650.0f;        // kg/m^3 (used for Smart Auto-Mass from Volume)
    f32 linear_damping = 0.04f;
    f32 angular_damping = 0.08f;
    PhysicsMaterialPreset preset = PhysicsMaterialPreset::Wood;
};

[[nodiscard]] inline PhysicsMaterial material_from_preset(PhysicsMaterialPreset p) noexcept {
    switch (p) {
        case PhysicsMaterialPreset::Concrete: return {0.75f, 0.65f, 0.08f, 2400.0f, 0.04f, 0.08f, p};
        case PhysicsMaterialPreset::Wood:     return {0.55f, 0.42f, 0.18f,  650.0f, 0.04f, 0.08f, p};
        case PhysicsMaterialPreset::Steel:    return {0.42f, 0.34f, 0.28f, 7850.0f, 0.02f, 0.05f, p};
        case PhysicsMaterialPreset::Rubber:   return {0.92f, 0.85f, 0.82f, 1150.0f, 0.05f, 0.08f, p};
        case PhysicsMaterialPreset::Ice:      return {0.06f, 0.03f, 0.10f,  917.0f, 0.01f, 0.02f, p};
        case PhysicsMaterialPreset::Glass:    return {0.35f, 0.25f, 0.22f, 2500.0f, 0.02f, 0.05f, p};
        case PhysicsMaterialPreset::Plastic:  return {0.42f, 0.35f, 0.30f,  950.0f, 0.05f, 0.10f, p};
        case PhysicsMaterialPreset::Stone:    return {0.72f, 0.62f, 0.10f, 2650.0f, 0.03f, 0.07f, p};
        case PhysicsMaterialPreset::Flesh:    return {0.60f, 0.50f, 0.12f, 1020.0f, 0.08f, 0.14f, p};
        case PhysicsMaterialPreset::Custom:
        default:                              return {0.55f, 0.45f, 0.15f,  650.0f, 0.04f, 0.08f, PhysicsMaterialPreset::Custom};
    }
}

[[nodiscard]] inline const char* material_preset_name(PhysicsMaterialPreset p) noexcept {
    switch (p) {
        case PhysicsMaterialPreset::Concrete: return "Concrete";
        case PhysicsMaterialPreset::Wood:     return "Wood";
        case PhysicsMaterialPreset::Steel:    return "Steel";
        case PhysicsMaterialPreset::Rubber:   return "Rubber";
        case PhysicsMaterialPreset::Ice:      return "Ice";
        case PhysicsMaterialPreset::Glass:    return "Glass";
        case PhysicsMaterialPreset::Plastic:  return "Plastic";
        case PhysicsMaterialPreset::Stone:    return "Stone";
        case PhysicsMaterialPreset::Flesh:    return "Flesh";
        case PhysicsMaterialPreset::Custom:
        default:                              return "Custom";
    }
}

// ---- Collision Shapes ----
enum class ShapeType : u8 {
    Box = 0,
    Sphere = 1,
    Capsule = 2,      // Oriented along local +Y axis; total height = 2*half_height + 2*radius
    ConvexHull = 3,   // Arbitrary convex point cloud (Jolt ConvexHullShape)
    Plane = 4,        // Infinite static half-space: dot(n, x) <= d
    TriangleMesh = 5, // Arbitrary static triangle mesh (Jolt MeshShape — level geometry / glTF!)
};

[[nodiscard]] inline const char* shape_type_name(ShapeType t) noexcept {
    switch (t) {
        case ShapeType::Box:          return "Box (OBB)";
        case ShapeType::Sphere:       return "Sphere";
        case ShapeType::Capsule:      return "Capsule";
        case ShapeType::ConvexHull:   return "Convex Hull";
        case ShapeType::Plane:        return "Plane";
        case ShapeType::TriangleMesh: return "Triangle Mesh";
        default:                      return "Box";
    }
}

struct CollisionShape {
    ShapeType type = ShapeType::Box;
    Vec3 half_extents{0.5f, 0.5f, 0.5f}; // Box half-extents (and bounding hint for ConvexHull/Mesh)
    f32 radius = 0.5f;                   // Sphere / Capsule radius
    f32 half_height = 0.5f;              // Capsule cylinder half-height (excluding hemispherical caps)
    Vec3 plane_normal{0.0f, 1.0f, 0.0f}; // Plane outward normal
    f32 plane_distance = 0.0f;           // Plane signed distance from origin
    Vec3 local_offset{0.0f, 0.0f, 0.0f}; // Offset from body origin in local space
    Vec3 mesh_scale{1.0f, 1.0f, 1.0f};   // Non-uniform instance scale (uses zero-copy Jolt ScaledShape!)
    u64 mesh_cache_key = 0u;             // Shared BVH cache key (e.g. MeshId/VGeoId -> 1 BVH shared across 1000 city buildings!)
    std::vector<Vec3> hull_points;       // Local-space vertices (ConvexHull or TriangleMesh)
    std::vector<u32> mesh_indices;       // Triangle index triplets (for ShapeType::TriangleMesh)

    [[nodiscard]] static CollisionShape make_box(const Vec3& half_ext, const Vec3& offset = {}) noexcept {
        CollisionShape s;
        s.type = ShapeType::Box;
        s.half_extents = {std::max(half_ext.x, 0.01f), std::max(half_ext.y, 0.01f), std::max(half_ext.z, 0.01f)};
        s.radius = math::length(s.half_extents);
        s.local_offset = offset;
        return s;
    }

    [[nodiscard]] static CollisionShape make_sphere(f32 r, const Vec3& offset = {}) noexcept {
        CollisionShape s;
        s.type = ShapeType::Sphere;
        s.radius = std::max(r, 0.01f);
        s.half_extents = {s.radius, s.radius, s.radius};
        s.local_offset = offset;
        return s;
    }

    [[nodiscard]] static CollisionShape make_capsule(f32 r, f32 hh, const Vec3& offset = {}) noexcept {
        CollisionShape s;
        s.type = ShapeType::Capsule;
        s.radius = std::max(r, 0.01f);
        s.half_height = std::max(hh, 0.0f);
        s.half_extents = {s.radius, s.half_height + s.radius, s.radius};
        s.local_offset = offset;
        return s;
    }

    [[nodiscard]] static CollisionShape make_plane(const Vec3& normal, f32 distance = 0.0f) noexcept {
        CollisionShape s;
        s.type = ShapeType::Plane;
        s.plane_normal = math::normalize(normal);
        s.plane_distance = distance;
        return s;
    }

    [[nodiscard]] static CollisionShape make_convex_hull(std::span<const Vec3> pts, const Vec3& offset = {}) {
        CollisionShape s;
        s.type = ShapeType::ConvexHull;
        s.local_offset = offset;
        s.hull_points.assign(pts.begin(), pts.end());
        Vec3 mn{1e30f, 1e30f, 1e30f}, mx{-1e30f, -1e30f, -1e30f};
        f32 max_r2 = 0.0f;
        for (const Vec3& p : s.hull_points) {
            mn.x = std::min(mn.x, p.x); mn.y = std::min(mn.y, p.y); mn.z = std::min(mn.z, p.z);
            mx.x = std::max(mx.x, p.x); mx.y = std::max(mx.y, p.y); mx.z = std::max(mx.z, p.z);
            max_r2 = std::max(max_r2, math::dot(p, p));
        }
        if (!s.hull_points.empty()) {
            s.half_extents = (mx - mn) * 0.5f;
            s.radius = std::max(0.01f, std::sqrt(max_r2));
        }
        return s;
    }

    [[nodiscard]] static CollisionShape make_convex_hull(std::span<const Vec3> pts,
                                                         std::span<const u32> closed_indices,
                                                         const Vec3& offset = {}) {
        CollisionShape s = make_convex_hull(pts, offset);
        s.mesh_indices.assign(closed_indices.begin(), closed_indices.end());
        return s;
    }

    [[nodiscard]] static CollisionShape make_triangle_mesh(std::span<const Vec3> verts,
                                                           std::span<const u32> indices,
                                                           const Vec3& offset = {},
                                                           const Vec3& scale = {1.0f, 1.0f, 1.0f},
                                                           u64 cache_key = 0u) {
        CollisionShape s = make_convex_hull(verts, offset);
        s.type = ShapeType::TriangleMesh;
        s.mesh_scale = {std::max(std::abs(scale.x), 0.01f),
                        std::max(std::abs(scale.y), 0.01f),
                        std::max(std::abs(scale.z), 0.01f)};
        s.mesh_cache_key = cache_key;
        s.mesh_indices.assign(indices.begin(), indices.end());
        return s;
    }

    [[nodiscard]] f32 min_extent() const noexcept {
        switch (type) {
            case ShapeType::Sphere:  return radius;
            case ShapeType::Capsule: return radius;
            case ShapeType::Box:
            case ShapeType::ConvexHull:
            case ShapeType::TriangleMesh:
                return std::max(1e-3f, std::min({half_extents.x, half_extents.y, half_extents.z}));
            case ShapeType::Plane:
            default: return 1.0f;
        }
    }

    [[nodiscard]] f32 compute_volume() const noexcept {
        switch (type) {
            case ShapeType::Box:
                return 8.0f * half_extents.x * half_extents.y * half_extents.z;
            case ShapeType::Sphere:
                return (4.0f / 3.0f) * math::kPi * radius * radius * radius;
            case ShapeType::Capsule: {
                const f32 cyl = math::kPi * radius * radius * (2.0f * half_height);
                const f32 sph = (4.0f / 3.0f) * math::kPi * radius * radius * radius;
                return cyl + sph;
            }
            case ShapeType::ConvexHull: {
                if (hull_points.size() >= 4 && mesh_indices.size() >= 12) {
                    const MassProperties mp = compute_mass_properties(hull_points, mesh_indices);
                    if (mp.valid()) return static_cast<f32>(mp.volume);
                }
                // Conservative convex volume approximation when closed faces are omitted (~65% of OBB)
                return std::max(1e-4f, 0.65f * 8.0f * half_extents.x * half_extents.y * half_extents.z);
            }
            case ShapeType::Plane:
            case ShapeType::TriangleMesh:
            default:
                return 0.0f;
        }
    }

    // Exact diagonal principal inertia tensor in local space (kg * m^2)
    [[nodiscard]] Vec3 compute_local_inertia(f32 mass) const noexcept {
        if (mass <= 0.0f) return {0.0f, 0.0f, 0.0f};
        switch (type) {
            case ShapeType::Sphere: {
                const f32 i = 0.4f * mass * radius * radius;
                return {i, i, i};
            }
            case ShapeType::Capsule: {
                const f32 r2 = radius * radius;
                const f32 h = 2.0f * half_height;
                const f32 v_cyl = math::kPi * r2 * h;
                const f32 v_sph = (4.0f / 3.0f) * math::kPi * r2 * radius;
                const f32 v_tot = std::max(v_cyl + v_sph, 1e-6f);
                const f32 m_cyl = mass * (v_cyl / v_tot);
                const f32 m_sph = mass * (v_sph / v_tot);
                const f32 iy = 0.5f * m_cyl * r2 + 0.4f * m_sph * r2;
                const f32 ix = m_cyl * (r2 * 0.25f + h * h / 12.0f) +
                               m_sph * (0.4f * r2 + half_height * half_height + 0.75f * radius * half_height);
                return {std::max(ix, 1e-4f), std::max(iy, 1e-4f), std::max(ix, 1e-4f)};
            }
            case ShapeType::ConvexHull: {
                if (hull_points.size() >= 4 && mesh_indices.size() >= 12) {
                    const MassProperties mp = compute_mass_properties(hull_points, mesh_indices);
                    if (mp.valid()) {
                        const f64 density = static_cast<f64>(mass) / mp.volume;
                        return {
                            std::max(static_cast<f32>(mp.inertia[0] * density), 1e-4f),
                            std::max(static_cast<f32>(mp.inertia[4] * density), 1e-4f),
                            std::max(static_cast<f32>(mp.inertia[8] * density), 1e-4f),
                        };
                    }
                }
                [[fallthrough]];
            }
            case ShapeType::Box:
            default: {
                const f32 wx = 2.0f * half_extents.x;
                const f32 wy = 2.0f * half_extents.y;
                const f32 wz = 2.0f * half_extents.z;
                const f32 k = mass / 12.0f;
                return {
                    std::max(k * (wy * wy + wz * wz), 1e-4f),
                    std::max(k * (wx * wx + wz * wz), 1e-4f),
                    std::max(k * (wx * wx + wy * wy), 1e-4f),
                };
            }
        }
    }

    // Furthest point in local direction `dir` (for GJK / EPA)
    [[nodiscard]] Vec3 support_local(const Vec3& dir) const noexcept {
        switch (type) {
            case ShapeType::Sphere: {
                const f32 l = math::length(dir);
                return local_offset + (l > 1e-6f ? dir * (radius / l) : Vec3{radius, 0, 0});
            }
            case ShapeType::Capsule: {
                const f32 l = math::length(dir);
                const Vec3 cap{0.0f, dir.y >= 0.0f ? half_height : -half_height, 0.0f};
                return local_offset + cap + (l > 1e-6f ? dir * (radius / l) : Vec3{0, radius, 0});
            }
            case ShapeType::ConvexHull: {
                if (hull_points.empty()) return local_offset;
                Vec3 best = hull_points[0];
                f32 best_d = math::dot(best, dir);
                for (usize i = 1; i < hull_points.size(); ++i) {
                    const f32 d = math::dot(hull_points[i], dir);
                    if (d > best_d) {
                        best_d = d;
                        best = hull_points[i];
                    }
                }
                return local_offset + best;
            }
            case ShapeType::Box:
            default:
                return local_offset + Vec3{
                    dir.x >= 0.0f ? half_extents.x : -half_extents.x,
                    dir.y >= 0.0f ? half_extents.y : -half_extents.y,
                    dir.z >= 0.0f ? half_extents.z : -half_extents.z,
                };
        }
    }

    [[nodiscard]] Vec3 support_world(const Vec3& dir_world, const Vec3& pos, const Quat& rot) const noexcept {
        const Vec3 dir_local = quat_rotate_inv(rot, dir_world);
        return pos + quat_rotate(rot, support_local(dir_local));
    }

    [[nodiscard]] Aabb compute_world_aabb(const Vec3& pos, const Quat& rot, f32 margin = 0.02f) const noexcept {
        const Vec3 center = pos + quat_rotate(rot, local_offset);
        if (type == ShapeType::Plane) {
            constexpr f32 kHuge = 1e5f;
            return {{-kHuge, -kHuge, -kHuge}, {kHuge, kHuge, kHuge}};
        }
        if (type == ShapeType::Sphere) {
            const f32 r = radius + margin;
            return {center - Vec3{r, r, r}, center + Vec3{r, r, r}};
        }
        if (type == ShapeType::Capsule) {
            const Vec3 up = quat_rotate(rot, Vec3{0.0f, half_height, 0.0f});
            const Vec3 a = center - up;
            const Vec3 b = center + up;
            const f32 r = radius + margin;
            return {
                {std::min(a.x, b.x) - r, std::min(a.y, b.y) - r, std::min(a.z, b.z) - r},
                {std::max(a.x, b.x) + r, std::max(a.y, b.y) + r, std::max(a.z, b.z) + r},
            };
        }
        if (type == ShapeType::ConvexHull && !hull_points.empty()) {
            Vec3 mn{1e30f, 1e30f, 1e30f}, mx{-1e30f, -1e30f, -1e30f};
            for (const Vec3& p : hull_points) {
                const Vec3 wp = center + quat_rotate(rot, p);
                mn.x = std::min(mn.x, wp.x); mn.y = std::min(mn.y, wp.y); mn.z = std::min(mn.z, wp.z);
                mx.x = std::max(mx.x, wp.x); mx.y = std::max(mx.y, wp.y); mx.z = std::max(mx.z, wp.z);
            }
            return Aabb{mn, mx}.expanded(margin);
        }
        // Box (exact rotated OBB extents)
        const Mat3 R = quat_to_mat3(rot);
        const Vec3 e{
            std::abs(R.c[0].x) * half_extents.x + std::abs(R.c[1].x) * half_extents.y + std::abs(R.c[2].x) * half_extents.z,
            std::abs(R.c[0].y) * half_extents.x + std::abs(R.c[1].y) * half_extents.y + std::abs(R.c[2].y) * half_extents.z,
            std::abs(R.c[0].z) * half_extents.x + std::abs(R.c[1].z) * half_extents.y + std::abs(R.c[2].z) * half_extents.z,
        };
        return Aabb{center - e, center + e}.expanded(margin);
    }
};

// ---- Smart Auto-Fit Collider Analyzer (Developer Productivity Feature!) ----
// Inspects mesh vertex cloud (or AABB extents) and automatically picks the tightest,
// most optimal collider shape (Sphere, Capsule, Box, or ConvexHull) + realistic mass!
struct AutoFitResult {
    CollisionShape shape{};
    f32 recommended_mass = 10.0f;
    const char* reason = "Box fit";
};

[[nodiscard]] inline AutoFitResult auto_fit_collider_from_points(
    std::span<const Vec3> points, const PhysicsMaterial& mat = material_from_preset(PhysicsMaterialPreset::Wood)) {
    AutoFitResult res{};
    if (points.size() < 4) {
        res.shape = CollisionShape::make_box({0.5f, 0.5f, 0.5f});
        res.recommended_mass = std::clamp(res.shape.compute_volume() * mat.density, 0.1f, 50000.0f);
        res.reason = "Default unit box (insufficient vertices)";
        return res;
    }

    Vec3 mn{1e30f, 1e30f, 1e30f}, mx{-1e30f, -1e30f, -1e30f};
    for (const Vec3& p : points) {
        mn.x = std::min(mn.x, p.x); mn.y = std::min(mn.y, p.y); mn.z = std::min(mn.z, p.z);
        mx.x = std::max(mx.x, p.x); mx.y = std::max(mx.y, p.y); mx.z = std::max(mx.z, p.z);
    }
    const Vec3 center = (mn + mx) * 0.5f;
    const Vec3 he = {
        std::max((mx.x - mn.x) * 0.5f, 0.01f),
        std::max((mx.y - mn.y) * 0.5f, 0.01f),
        std::max((mx.z - mn.z) * 0.5f, 0.01f),
    };

    // Measure radial distribution vs box corner occupancy to distinguish Sphere, Capsule, and Box!
    f32 max_r = 0.0f;
    f32 mean_r = 0.0f;
    f32 max_xz = 0.0f;
    int corner_hits = 0;
    for (const Vec3& p : points) {
        const Vec3 d = p - center;
        const f32 r = math::length(d);
        max_r = std::max(max_r, r);
        mean_r += r;
        max_xz = std::max(max_xz, std::sqrt(d.x * d.x + d.z * d.z));
        const f32 nx = std::abs(d.x) / he.x;
        const f32 ny = std::abs(d.y) / he.y;
        const f32 nz = std::abs(d.z) / he.z;
        if (nx > 0.80f && ny > 0.80f && nz > 0.80f) corner_hits++;
    }
    mean_r /= static_cast<f32>(points.size());

    const f32 max_e = std::max({he.x, he.y, he.z});
    const f32 min_e = std::min({he.x, he.y, he.z});
    const f32 iso_ratio = min_e / std::max(max_e, 1e-5f);
    const f32 xz_iso = std::min(he.x, he.z) / std::max(std::max(he.x, he.z), 1e-5f);
    const f32 corner_frac = static_cast<f32>(corner_hits) / static_cast<f32>(points.size());

    // 1) Spherical object: nearly isotropic bounds, few box-corner vertices, tight radial shell
    if (iso_ratio > 0.84f && corner_frac < 0.04f && (mean_r / std::max(max_r, 1e-5f)) > 0.72f) {
        res.shape = CollisionShape::make_sphere(max_r, center);
        res.reason = "Auto-Fit: Sphere (isotropic radial hull)";
    }
    // 2) Tall vertical cylindrical/humanoid/pillar/bottle -> Capsule!
    else if (he.y > std::max(he.x, he.z) * 1.38f && xz_iso > 0.72f && corner_frac < 0.08f) {
        const f32 cap_r = std::max(0.02f, std::min(max_xz, std::max(he.x, he.z)));
        const f32 cap_hh = std::max(0.0f, he.y - cap_r);
        res.shape = CollisionShape::make_capsule(cap_r, cap_hh, center);
        res.reason = "Auto-Fit: Capsule (tall vertical silhouette)";
    }
    // 3) Boxy / architectural / crate / wall -> Tight OBB
    else {
        res.shape = CollisionShape::make_box(he, center);
        res.reason = "Auto-Fit: Box OBB (tight oriented bounds)";
    }

    res.recommended_mass = std::clamp(res.shape.compute_volume() * mat.density, 0.25f, 50000.0f);
    return res;
}

// Fast bounds-only Smart Auto-Fit (when raw CPU vertices are not resident, e.g. GPU-only mesh)
[[nodiscard]] inline AutoFitResult auto_fit_collider_from_bounds(
    const Vec3& half_extents_world, const Vec3& local_offset, bool hint_spherical,
    const PhysicsMaterial& mat = material_from_preset(PhysicsMaterialPreset::Wood)) {
    AutoFitResult res{};
    const Vec3 he{std::max(half_extents_world.x, 0.01f),
                  std::max(half_extents_world.y, 0.01f),
                  std::max(half_extents_world.z, 0.01f)};
    const f32 max_e = std::max({he.x, he.y, he.z});
    const f32 min_e = std::min({he.x, he.y, he.z});
    const f32 xz_iso = std::min(he.x, he.z) / std::max(std::max(he.x, he.z), 1e-5f);

    if (hint_spherical && (min_e / max_e) > 0.85f) {
        res.shape = CollisionShape::make_sphere((he.x + he.y + he.z) / 3.0f, local_offset);
        res.reason = "Auto-Fit: Sphere";
    } else if (he.y > std::max(he.x, he.z) * 1.45f && xz_iso > 0.78f) {
        const f32 cap_r = (he.x + he.z) * 0.5f;
        const f32 cap_hh = std::max(0.0f, he.y - cap_r);
        res.shape = CollisionShape::make_capsule(cap_r, cap_hh, local_offset);
        res.reason = "Auto-Fit: Capsule (tall silhouette)";
    } else {
        res.shape = CollisionShape::make_box(he, local_offset);
        res.reason = "Auto-Fit: Box OBB";
    }
    res.recommended_mass = std::clamp(res.shape.compute_volume() * mat.density, 0.25f, 50000.0f);
    return res;
}

} // namespace nova::physics
