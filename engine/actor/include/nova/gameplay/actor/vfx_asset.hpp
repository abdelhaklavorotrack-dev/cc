#pragma once

// =====================================================================================
//  NOVA PRISM :: nova::gameplay::actor :: Data-Driven Particle FX Asset (.nova.fx.json)
//  Replaces hardcoded VFX presets with editable, serializable effect files shared
//  between Particle FX Studio, Actor Studio VFX slots, PlayFX rules, and Lua.
// =====================================================================================

#include "nova/gameplay/actor/actor_asset.hpp"
#include "nova/math/math.hpp"

#include <filesystem>
#include <string>
#include <string_view>

namespace nova::gameplay::actor {

struct ParticleBillowLayer {
    u32 count = 3u;
    f32 spawn_radius = 0.25f;
    f32 speed_min = 0.3f;
    f32 speed_max = 1.2f;
    f32 upward_min = 0.25f;
    f32 upward_max = 0.95f;
    f32 radius_start = 0.30f;
    f32 radius_end = 1.45f;
    f32 life_min = 2.2f;
    f32 life_max = 3.8f;
    f32 opacity = 0.45f;
    math::Vec3 tint{0.72f, 0.71f, 0.68f};
    bool shockwave_ring = false;
    f32 ring_r0 = 0.8f;
    f32 ring_r1 = 5.0f;
    f32 ring_life = 2.2f;
    f32 ring_opacity = 0.48f;
};

struct ParticleChipLayer {
    u32 count = 6u;
    f32 spawn_radius = 0.16f;
    f32 speed_min = 1.5f;
    f32 speed_max = 5.5f;
    f32 upward_min = 0.8f;
    f32 upward_max = 4.2f;
    f32 scale_min = 0.025f;
    f32 scale_max = 0.085f;
    f32 life_min = 6.0f;
    f32 life_max = 12.0f;
    math::Vec3 tint{0.72f, 0.71f, 0.68f};
};

struct ParticleFxAsset {
    u32 version = 1u;
    std::string name{"Custom Effect"};
    ParticleBillowLayer billow{};
    ParticleChipLayer chips{};
    bool loop = false;
    f32 loop_interval = 1.2f;
};

enum class VfxStarterTemplate : u8 {
    CrackBurst = 0,
    TntPlume,
    DebrisBurst,
    GroundSlam,
    DustPuff,
    FireSparks,
    SteamVent,
    PlasmaBurst,
    Count
};

[[nodiscard]] const char* vfx_starter_name(VfxStarterTemplate t) noexcept;
[[nodiscard]] ParticleFxAsset make_vfx_starter(VfxStarterTemplate t);
[[nodiscard]] ParticleFxAsset make_vfx_from_preset(VfxPreset p);

[[nodiscard]] bool save_vfx_asset(const std::filesystem::path& path, const ParticleFxAsset& fx, std::string* out_err = nullptr);
[[nodiscard]] bool load_vfx_asset(const std::filesystem::path& path, ParticleFxAsset& out_fx, std::string* out_err = nullptr);

} // namespace nova::gameplay::actor
