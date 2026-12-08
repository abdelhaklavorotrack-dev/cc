#include "nova/physics/mass_properties.hpp"

#include <algorithm>
#include <cmath>

namespace nova::physics {
namespace {

struct D3 {
    f64 x = 0.0, y = 0.0, z = 0.0;
};

D3 to_d3(const math::Vec3& v) noexcept { return {v.x, v.y, v.z}; }
math::Vec3 to_vec3(const D3& v) noexcept {
    return {static_cast<f32>(v.x), static_cast<f32>(v.y), static_cast<f32>(v.z)};
}

// Eberly's per-axis subexpressions for the polynomial integrals over one triangle.
void subexpressions(f64 w0, f64 w1, f64 w2, f64& f1, f64& f2, f64& f3, f64& g0, f64& g1, f64& g2) noexcept {
    const f64 t0 = w0 + w1;
    f1 = t0 + w2;
    const f64 t1 = w0 * w0;
    const f64 t2 = t1 + w1 * t0;
    f2 = t2 + w2 * f1;
    f3 = w0 * t1 + w1 * t2 + w2 * f2;
    g0 = f2 + w0 * (f1 + w0);
    g1 = f2 + w1 * (f1 + w1);
    g2 = f2 + w2 * (f1 + w2);
}

// Parallel-axis term V * (|d|^2 E - d d^T).
void add_shift(Tensor3& t, f64 volume, const D3& d) noexcept {
    const f64 d2 = d.x * d.x + d.y * d.y + d.z * d.z;
    t[0] += volume * (d2 - d.x * d.x);
    t[4] += volume * (d2 - d.y * d.y);
    t[8] += volume * (d2 - d.z * d.z);
    t[1] -= volume * d.x * d.y;
    t[3] -= volume * d.x * d.y;
    t[2] -= volume * d.x * d.z;
    t[6] -= volume * d.x * d.z;
    t[5] -= volume * d.y * d.z;
    t[7] -= volume * d.y * d.z;
}

// Rotation matrix (columns = basis vectors) to quaternion, f64 Shepperd method.
math::Quat matrix_to_quat(const f64 (&m)[3][3]) noexcept {
    // m[row][col]
    const f64 tr = m[0][0] + m[1][1] + m[2][2];
    f64 x, y, z, w;
    if (tr > 0.0) {
        const f64 s = std::sqrt(tr + 1.0) * 2.0;
        w = 0.25 * s;
        x = (m[2][1] - m[1][2]) / s;
        y = (m[0][2] - m[2][0]) / s;
        z = (m[1][0] - m[0][1]) / s;
    } else if (m[0][0] > m[1][1] && m[0][0] > m[2][2]) {
        const f64 s = std::sqrt(1.0 + m[0][0] - m[1][1] - m[2][2]) * 2.0;
        w = (m[2][1] - m[1][2]) / s;
        x = 0.25 * s;
        y = (m[0][1] + m[1][0]) / s;
        z = (m[0][2] + m[2][0]) / s;
    } else if (m[1][1] > m[2][2]) {
        const f64 s = std::sqrt(1.0 + m[1][1] - m[0][0] - m[2][2]) * 2.0;
        w = (m[0][2] - m[2][0]) / s;
        x = (m[0][1] + m[1][0]) / s;
        y = 0.25 * s;
        z = (m[1][2] + m[2][1]) / s;
    } else {
        const f64 s = std::sqrt(1.0 + m[2][2] - m[0][0] - m[1][1]) * 2.0;
        w = (m[1][0] - m[0][1]) / s;
        x = (m[0][2] + m[2][0]) / s;
        y = (m[1][2] + m[2][1]) / s;
        z = 0.25 * s;
    }
    const f64 n = std::sqrt(x * x + y * y + z * z + w * w);
    if (!(n > 0.0)) return {0.0f, 0.0f, 0.0f, 1.0f};
    return {static_cast<f32>(x / n), static_cast<f32>(y / n), static_cast<f32>(z / n), static_cast<f32>(w / n)};
}

} // namespace

MassProperties compute_mass_properties(std::span<const math::Vec3> vertices,
                                       std::span<const u32> triangle_indices) noexcept {
    MassProperties out;
    if (vertices.empty() || triangle_indices.size() < 12u || triangle_indices.size() % 3u != 0u) return out;

    // Integrate relative to the vertex centroid: keeps the cubic terms well conditioned when the
    // piece sits far from the origin.
    D3 ref{};
    for (const math::Vec3& v : vertices) {
        ref.x += v.x;
        ref.y += v.y;
        ref.z += v.z;
    }
    const f64 inv_n = 1.0 / static_cast<f64>(vertices.size());
    ref = {ref.x * inv_n, ref.y * inv_n, ref.z * inv_n};

    f64 intg[10] = {};
    for (usize t = 0; t + 2u < triangle_indices.size(); t += 3u) {
        const u32 i0 = triangle_indices[t], i1 = triangle_indices[t + 1u], i2 = triangle_indices[t + 2u];
        if (i0 >= vertices.size() || i1 >= vertices.size() || i2 >= vertices.size()) return MassProperties{};
        const D3 p0{vertices[i0].x - ref.x, vertices[i0].y - ref.y, vertices[i0].z - ref.z};
        const D3 p1{vertices[i1].x - ref.x, vertices[i1].y - ref.y, vertices[i1].z - ref.z};
        const D3 p2{vertices[i2].x - ref.x, vertices[i2].y - ref.y, vertices[i2].z - ref.z};

        const D3 e1{p1.x - p0.x, p1.y - p0.y, p1.z - p0.z};
        const D3 e2{p2.x - p0.x, p2.y - p0.y, p2.z - p0.z};
        const D3 d{e1.y * e2.z - e1.z * e2.y, e1.z * e2.x - e1.x * e2.z, e1.x * e2.y - e1.y * e2.x};

        f64 f1x, f2x, f3x, g0x, g1x, g2x;
        f64 f1y, f2y, f3y, g0y, g1y, g2y;
        f64 f1z, f2z, f3z, g0z, g1z, g2z;
        subexpressions(p0.x, p1.x, p2.x, f1x, f2x, f3x, g0x, g1x, g2x);
        subexpressions(p0.y, p1.y, p2.y, f1y, f2y, f3y, g0y, g1y, g2y);
        subexpressions(p0.z, p1.z, p2.z, f1z, f2z, f3z, g0z, g1z, g2z);

        intg[0] += d.x * f1x;
        intg[1] += d.x * f2x;
        intg[2] += d.y * f2y;
        intg[3] += d.z * f2z;
        intg[4] += d.x * f3x;
        intg[5] += d.y * f3y;
        intg[6] += d.z * f3z;
        intg[7] += d.x * (p0.y * g0x + p1.y * g1x + p2.y * g2x);
        intg[8] += d.y * (p0.z * g0y + p1.z * g1y + p2.z * g2y);
        intg[9] += d.z * (p0.x * g0z + p1.x * g1z + p2.x * g2z);
    }
    static constexpr f64 kMult[10] = {1.0 / 6.0,  1.0 / 24.0, 1.0 / 24.0,  1.0 / 24.0,  1.0 / 60.0,
                                      1.0 / 60.0, 1.0 / 60.0, 1.0 / 120.0, 1.0 / 120.0, 1.0 / 120.0};
    for (int i = 0; i < 10; ++i) intg[i] *= kMult[i];

    const f64 volume = intg[0];
    if (!std::isfinite(volume) || volume <= 1e-18) return MassProperties{}; // empty or inside-out

    const D3 c{intg[1] / volume, intg[2] / volume, intg[3] / volume};
    Tensor3 inertia{};
    inertia[0] = intg[5] + intg[6] - volume * (c.y * c.y + c.z * c.z);
    inertia[4] = intg[4] + intg[6] - volume * (c.z * c.z + c.x * c.x);
    inertia[8] = intg[4] + intg[5] - volume * (c.x * c.x + c.y * c.y);
    inertia[1] = inertia[3] = -(intg[7] - volume * c.x * c.y);
    inertia[5] = inertia[7] = -(intg[8] - volume * c.y * c.z);
    inertia[2] = inertia[6] = -(intg[9] - volume * c.z * c.x);

    out.volume = volume;
    out.center_of_mass = to_vec3({c.x + ref.x, c.y + ref.y, c.z + ref.z});
    out.inertia = inertia;
    diagonalize(out.inertia, out.principal_moments, out.principal_rotation);
    return out;
}

MassProperties combine_mass_properties(std::span<const MassProperties> parts) noexcept {
    MassProperties out;
    f64 volume = 0.0;
    D3 moment{};
    for (const MassProperties& p : parts) {
        if (!p.valid()) continue;
        volume += p.volume;
        moment.x += p.volume * p.center_of_mass.x;
        moment.y += p.volume * p.center_of_mass.y;
        moment.z += p.volume * p.center_of_mass.z;
    }
    if (!(volume > 0.0)) return out;
    const D3 c{moment.x / volume, moment.y / volume, moment.z / volume};
    Tensor3 inertia{};
    for (const MassProperties& p : parts) {
        if (!p.valid()) continue;
        for (int i = 0; i < 9; ++i) inertia[static_cast<usize>(i)] += p.inertia[static_cast<usize>(i)];
        add_shift(inertia, p.volume, {p.center_of_mass.x - c.x, p.center_of_mass.y - c.y, p.center_of_mass.z - c.z});
    }
    out.volume = volume;
    out.center_of_mass = to_vec3(c);
    out.inertia = inertia;
    diagonalize(out.inertia, out.principal_moments, out.principal_rotation);
    return out;
}

Tensor3 inertia_about(const MassProperties& props, const math::Vec3& point) noexcept {
    Tensor3 t = props.inertia;
    if (props.valid()) {
        add_shift(t, props.volume, to_d3(props.center_of_mass - point));
    }
    return t;
}

void diagonalize(const Tensor3& tensor, math::Vec3& out_moments, math::Quat& out_rotation) noexcept {
    f64 a[3][3] = {{tensor[0], tensor[1], tensor[2]}, {tensor[3], tensor[4], tensor[5]}, {tensor[6], tensor[7], tensor[8]}};
    // Symmetrise defensively.
    for (int i = 0; i < 3; ++i) {
        for (int j = i + 1; j < 3; ++j) {
            const f64 s = 0.5 * (a[i][j] + a[j][i]);
            a[i][j] = a[j][i] = s;
        }
    }
    f64 v[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    const f64 scale = std::abs(a[0][0]) + std::abs(a[1][1]) + std::abs(a[2][2]) + 1e-300;
    for (int sweep = 0; sweep < 32; ++sweep) {
        const f64 off = std::abs(a[0][1]) + std::abs(a[0][2]) + std::abs(a[1][2]);
        if (off <= 1e-15 * scale) break;
        for (int p = 0; p < 2; ++p) {
            for (int q = p + 1; q < 3; ++q) {
                if (std::abs(a[p][q]) <= 1e-300) continue;
                const f64 theta = (a[q][q] - a[p][p]) / (2.0 * a[p][q]);
                const f64 t = (theta >= 0.0 ? 1.0 : -1.0) / (std::abs(theta) + std::sqrt(theta * theta + 1.0));
                const f64 c = 1.0 / std::sqrt(t * t + 1.0);
                const f64 s = t * c;
                for (int k = 0; k < 3; ++k) {
                    const f64 akp = a[k][p], akq = a[k][q];
                    a[k][p] = c * akp - s * akq;
                    a[k][q] = s * akp + c * akq;
                }
                for (int k = 0; k < 3; ++k) {
                    const f64 apk = a[p][k], aqk = a[q][k];
                    a[p][k] = c * apk - s * aqk;
                    a[q][k] = s * apk + c * aqk;
                }
                for (int k = 0; k < 3; ++k) {
                    const f64 vkp = v[k][p], vkq = v[k][q];
                    v[k][p] = c * vkp - s * vkq;
                    v[k][q] = s * vkp + c * vkq;
                }
            }
        }
    }
    int order[3] = {0, 1, 2};
    std::sort(order, order + 3, [&](int i, int j) { return a[i][i] < a[j][j]; });
    f64 m[3][3];
    for (int c = 0; c < 3; ++c) {
        for (int r = 0; r < 3; ++r) m[r][c] = v[r][order[c]];
    }
    // Right-handed: third axis = first x second.
    m[0][2] = m[1][0] * m[2][1] - m[2][0] * m[1][1];
    m[1][2] = m[2][0] * m[0][1] - m[0][0] * m[2][1];
    m[2][2] = m[0][0] * m[1][1] - m[1][0] * m[0][1];
    out_moments = {static_cast<f32>(a[order[0]][order[0]]), static_cast<f32>(a[order[1]][order[1]]),
                   static_cast<f32>(a[order[2]][order[2]])};
    out_rotation = matrix_to_quat(m);
}

} // namespace nova::physics
