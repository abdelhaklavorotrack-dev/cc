#pragma once

#include "nova/math/math.hpp"
#include "nova/renderer/mesh.hpp"

namespace nova::renderer {

struct WaterSettings {
    f32 wave_height = 0.0f;
    f32 wavelength = 18.0f;
    f32 choppiness = 0.75f;
    f32 wind_direction_deg = 0.0f;
    f32 foam = 0.45f;
    // Physical water column optics (1/m):
    //   deep_color    = Dissolved Absorption (CDOM / algae / silt extra absorption, 1/m)
    //   shallow_color = Turbidity / Particles (suspended particle scattering sigma_s, 1/m)
    math::Vec3 deep_color{0.005f, 0.002f, 0.000f};    // Default: Jerlov I Tropical Clear
    math::Vec3 shallow_color{0.006f, 0.022f, 0.030f};
};

// Four deterministic Gerstner waves shared conceptually by the CPU query and GPU shader.
[[nodiscard]] math::Vec3 water_displacement(const math::Vec3& world_position, const WaterSettings& settings,
                                            f32 time_seconds) noexcept;
[[nodiscard]] f32 water_height(const math::Vec3& world_position, const WaterSettings& settings,
                               f32 time_seconds) noexcept;

// Generates an upward-facing, tessellated XZ surface tagged as Material::Water.
[[nodiscard]] MeshData make_water_mesh(f32 width, f32 depth, u32 columns, u32 rows, f32 base_height = 0.0f);

} // namespace nova::renderer
