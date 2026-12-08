#include "nova/renderer/water.hpp"

#include "nova/renderer/world_renderer.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace nova::renderer {
namespace {

constexpr f32 kGravity = 9.81f;
constexpr f32 kTwoPi = 6.2831853071795864769f;
// MUST match shaders/modules/water_waves.slang (kNovaWave*): the GPU displaces the water mesh with these
// six waves, so buoyancy and the underwater camera only agree with the picture if the tables are equal.
constexpr std::array<f32, 6> kWaveOffsets{-0.14f, 0.21f, -0.38f, 0.44f, -0.58f, 0.29f};
constexpr std::array<f32, 6> kWaveWeights{0.36f, 0.24f, 0.16f, 0.11f, 0.08f, 0.05f};
constexpr std::array<f32, 6> kWaveScales{1.00f, 0.67f, 0.43f, 0.27f, 0.17f, 0.11f};

f32 finite_clamp(f32 value, f32 low, f32 high, f32 fallback) noexcept {
    return std::isfinite(value) ? std::clamp(value, low, high) : fallback;
}

// C++ twin of nova_wave_displacement() / nova_wave_normal() (slope only).
math::Vec3 evaluate_waves(const math::Vec3& position, const WaterSettings& settings, f32 time_seconds,
                          f32* slope_x, f32* slope_z) noexcept {
    const f32 height = finite_clamp(settings.wave_height, 0.0f, 20.0f, 0.0f);
    if (height <= 0.0f) {
        if (slope_x) *slope_x = 0.0f;
        if (slope_z) *slope_z = 0.0f;
        return {};
    }
    const f32 wavelength = finite_clamp(settings.wavelength, 0.5f, 10000.0f, 18.0f);
    const f32 choppiness = finite_clamp(settings.choppiness, 0.0f, 1.5f, 0.75f);
    const f32 wind = math::radians(finite_clamp(settings.wind_direction_deg, -36000.0f, 36000.0f, 0.0f));
    const f32 time = std::isfinite(time_seconds) ? time_seconds : 0.0f;
    math::Vec3 displacement{};
    f32 dx = 0.0f;
    f32 dz = 0.0f;
    for (usize i = 0; i < kWaveWeights.size(); ++i) {
        const f32 angle = wind + kWaveOffsets[i];
        const f32 dir_x = std::cos(angle);
        const f32 dir_z = std::sin(angle);
        const f32 k = kTwoPi / std::max(0.5f, wavelength * kWaveScales[i]);
        const f32 amplitude = std::min(height * kWaveWeights[i], 0.42f / k);   // steepness clamp
        const f32 q_amp = std::min(choppiness * amplitude, 0.24f / k);
        const f32 phase = k * (dir_x * position.x + dir_z * position.z) - std::sqrt(kGravity * k) * time +
                          static_cast<f32>(i) * 1.13f;
        const f32 sine = std::sin(phase);
        const f32 cosine = std::cos(phase);
        displacement.x += dir_x * q_amp * cosine;
        displacement.y += amplitude * sine;
        displacement.z += dir_z * q_amp * cosine;
        dx += amplitude * k * dir_x * cosine;
        dz += amplitude * k * dir_z * cosine;
    }
    if (slope_x) *slope_x = dx;
    if (slope_z) *slope_z = dz;
    return displacement;
}

} // namespace

math::Vec3 water_displacement(const math::Vec3& world_position, const WaterSettings& settings,
                              f32 time_seconds) noexcept {
    return evaluate_waves(world_position, settings, time_seconds, nullptr, nullptr);
}

f32 water_height(const math::Vec3& world_position, const WaterSettings& settings, f32 time_seconds) noexcept {
    return world_position.y + water_displacement(world_position, settings, time_seconds).y;
}

MeshData make_water_mesh(f32 width, f32 depth, u32 columns, u32 rows, f32 base_height) {
    MeshData mesh;
    if (!std::isfinite(width) || !std::isfinite(depth) || width <= 0.0f || depth <= 0.0f) return mesh;
    columns = std::clamp(columns, 2u, 1024u);
    rows = std::clamp(rows, 2u, 1024u);
    const usize count = static_cast<usize>(columns) * static_cast<usize>(rows);
    mesh.vertices.reserve(count);
    mesh.indices.reserve(static_cast<usize>(columns - 1u) * static_cast<usize>(rows - 1u) * 6u);
    const f32 y = std::isfinite(base_height) ? base_height : 0.0f;
    for (u32 row = 0; row < rows; ++row) {
        const f32 v = static_cast<f32>(row) / static_cast<f32>(rows - 1u);
        for (u32 column = 0; column < columns; ++column) {
            const f32 u = static_cast<f32>(column) / static_cast<f32>(columns - 1u);
            const math::Vec3 pos{(u - 0.5f) * width, y, (v - 0.5f) * depth};
            mesh.vertices.push_back({pos, {0.0f, 1.0f, 0.0f}, material_color(Material::Water, {1.0f, 0.0f, 0.0f}),
                                     {u, v}, {1.0f, 0.0f, 0.0f, 1.0f}});
        }
    }
    for (u32 row = 0; row + 1u < rows; ++row) {
        for (u32 column = 0; column + 1u < columns; ++column) {
            const u32 a = row * columns + column;
            const u32 b = a + 1u;
            const u32 c = a + columns;
            const u32 d = c + 1u;
            mesh.indices.insert(mesh.indices.end(), {a, c, b, b, c, d});
        }
    }
    return mesh;
}

} // namespace nova::renderer
