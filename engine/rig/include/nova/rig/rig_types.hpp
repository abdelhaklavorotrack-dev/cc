#pragma once

// =====================================================================================
//  NOVA-LuminaRT :: nova::rig :: Core Rigging & Skeleton Types
//  Native C++23 bridge to nova::math (column-major Mat4 m[col][row], Vec3, f32/i32/u32)
// =====================================================================================

#include "nova/core/types.hpp"
#include "nova/math/math.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <vector>

namespace nova::rig {

using nova::f32;
using nova::f64;
using nova::i32;
using nova::u32;
using nova::u64;
using nova::usize;
using nova::math::Mat4;
using nova::math::Vec3;

inline constexpr f32 kPi = 3.14159265358979323846f;

[[nodiscard]] inline constexpr f32 clampf(f32 v, f32 lo, f32 hi) noexcept {
    return v < lo ? lo : (v > hi ? hi : v);
}

[[nodiscard]] inline Mat4 mul(const Mat4& a, const Mat4& b) noexcept {
    return a * b;
}

[[nodiscard]] inline Mat4 make_frame(const Vec3& ax, const Vec3& ay, const Vec3& az, const Vec3& p) noexcept {
    Mat4 m = Mat4::identity();
    m.m[0][0] = ax.x; m.m[0][1] = ax.y; m.m[0][2] = ax.z; m.m[0][3] = 0.0f;
    m.m[1][0] = ay.x; m.m[1][1] = ay.y; m.m[1][2] = ay.z; m.m[1][3] = 0.0f;
    m.m[2][0] = az.x; m.m[2][1] = az.y; m.m[2][2] = az.z; m.m[2][3] = 0.0f;
    m.m[3][0] = p.x;  m.m[3][1] = p.y;  m.m[3][2] = p.z;  m.m[3][3] = 1.0f;
    return m;
}

[[nodiscard]] inline Mat4 inverse_rigid(const Mat4& m) noexcept {
    Mat4 inv = Mat4::identity();
    // R^T
    for (int c = 0; c < 3; ++c) {
        for (int r = 0; r < 3; ++r) {
            inv.m[c][r] = m.m[r][c];
        }
    }
    const Vec3 t{m.m[3][0], m.m[3][1], m.m[3][2]};
    const Vec3 rx{m.m[0][0], m.m[0][1], m.m[0][2]};
    const Vec3 ry{m.m[1][0], m.m[1][1], m.m[1][2]};
    const Vec3 rz{m.m[2][0], m.m[2][1], m.m[2][2]};
    inv.m[3][0] = -nova::math::dot(rx, t);
    inv.m[3][1] = -nova::math::dot(ry, t);
    inv.m[3][2] = -nova::math::dot(rz, t);
    inv.m[3][3] = 1.0f;
    return inv;
}

struct Joint {
    std::string name{};
    i32 parent = -1;
    Vec3 pos{0.0f, 0.0f, 0.0f};
    Vec3 ax{1.0f, 0.0f, 0.0f};
    Vec3 ay{0.0f, 1.0f, 0.0f};
    Vec3 az{0.0f, 0.0f, 1.0f};
};

struct Skeleton {
    std::vector<Joint> joints;
    std::vector<Mat4> inverse_bind;
};

} // namespace nova::rig
