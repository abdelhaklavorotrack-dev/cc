#pragma once

// Exact rigid-body mass properties of closed polyhedra.
//
// Volume, centre of mass and the full inertia tensor are integrated analytically over a closed,
// outward-wound (CCW seen from outside) triangle mesh using the divergence theorem
// (Eberly, "Polyhedral Mass Properties (Revisited)", 2002). Everything is accumulated in f64,
// so pieces with millimetre detail inside a 100 m building stay exact to f32 precision.
//
// All quantities are for UNIT DENSITY; multiply mass and inertia by the material density
// (kg/m^3) to get kg and kg*m^2.

#include "nova/core/types.hpp"
#include "nova/math/math.hpp"

#include <array>
#include <span>

namespace nova::physics {

// Symmetric 3x3 tensor stored row-major: {xx, xy, xz, yx, yy, yz, zx, zy, zz}.
using Tensor3 = std::array<f64, 9>;

struct MassProperties {
    f64 volume = 0.0;                         // m^3 (== mass at unit density)
    math::Vec3 center_of_mass{0.0f, 0.0f, 0.0f};
    Tensor3 inertia{};                        // about the centre of mass, unit density
    math::Vec3 principal_moments{0.0f, 0.0f, 0.0f}; // eigenvalues of `inertia`, ascending
    math::Quat principal_rotation{0.0f, 0.0f, 0.0f, 1.0f}; // principal frame -> local frame

    [[nodiscard]] bool valid() const noexcept { return volume > 0.0; }
    [[nodiscard]] f64 mass(f64 density) const noexcept { return volume * density; }
};

// Closed triangle mesh, outward CCW winding. Returns an invalid (volume == 0) result when the
// mesh is empty, degenerate or inside-out.
[[nodiscard]] MassProperties compute_mass_properties(std::span<const math::Vec3> vertices,
                                                     std::span<const u32> triangle_indices) noexcept;

// Merges parts expressed in the same frame (parallel-axis theorem). Invalid parts are skipped.
[[nodiscard]] MassProperties combine_mass_properties(std::span<const MassProperties> parts) noexcept;

// Inertia of `props` about an arbitrary point (parallel-axis theorem), unit density.
[[nodiscard]] Tensor3 inertia_about(const MassProperties& props, const math::Vec3& point) noexcept;

// Symmetric eigen-decomposition (cyclic Jacobi). Moments ascending; rotation maps the principal
// frame into the tensor's frame (columns of its matrix are the eigenvectors, right-handed).
void diagonalize(const Tensor3& tensor, math::Vec3& out_moments, math::Quat& out_rotation) noexcept;

} // namespace nova::physics
