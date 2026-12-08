#pragma once

// NOVA Whitewater — Phase 3: unified spray, foam and bubbles (Ihmsen et al. 2012, adapted to
// heightfield ocean + shallow-water + rigid-body impact sources).
//
// Units: SI (metres, seconds, m/s). Deterministic, zero per-frame heap allocation.
//
// Emission per source cell per step:
//   I_ta = clamp01((trapped_air   - ta_min) / (ta_max - ta_min))
//   I_wc = clamp01((wave_crest    - wc_min) / (wc_max - wc_min))
//   I_k  = clamp01((0.5 * |v|^2   - ke_min) / (ke_max - ke_min))
//   n    = I_k * (k_ta * I_ta + k_wc * I_wc) * dt   (stochastically rounded via deterministic RNG)
//
// Classification & transitions every step (dz = pos.y - surface_height):
//   dz >  +foam_band  -> Spray:  ballistic gravity (-g) + quadratic air drag (-k_air * |v| * v)
//   |dz| <= foam_band -> Foam:   locked to surface, advected by surface current, decays & deposits foam on death
//   dz <  -foam_band  -> Bubble: rises with buoyancy (+b_accel) + water drag; converts to Foam at surface

#include "nova/core/types.hpp"
#include "nova/math/math.hpp"

#include <functional>
#include <span>
#include <vector>

namespace nova::physics {

enum class WhitewaterKind : u8 {
    Spray = 0,
    Foam = 1,
    Bubble = 2,
};

struct WhitewaterParticle {
    math::Vec3 position{0.0f, 0.0f, 0.0f};
    math::Vec3 velocity{0.0f, 0.0f, 0.0f};
    f32 radius = 0.04f;       // m
    f32 age = 0.0f;           // s
    f32 lifetime = 3.0f;      // s
    WhitewaterKind kind = WhitewaterKind::Spray;
    bool active = false;
};

struct WhitewaterSourceSample {
    math::Vec3 position{0.0f, 0.0f, 0.0f}; // world cell / impact position
    math::Vec3 velocity{0.0f, 0.0f, 0.0f}; // local fluid or impact velocity (m/s)
    math::Vec3 normal{0.0f, 1.0f, 0.0f};   // local surface normal
    f32 trapped_air = 0.0f;                // SWE vorticity / ocean Jacobian deficit (1 - J)
    f32 wave_crest = 0.0f;                 // curvature * max(dot(v, n_horiz), 0)
};

struct WhitewaterSurfaceQueryResult {
    f32 height = 0.0f;                     // world water elevation y (m)
    math::Vec3 velocity{0.0f, 0.0f, 0.0f}; // surface current / orbital velocity (m/s)
};
using WhitewaterSurfaceQuery = std::function<WhitewaterSurfaceQueryResult(f32 x, f32 z)>;

struct WhitewaterFoamDeposit {
    f32 x = 0.0f;
    f32 z = 0.0f;
    f32 amount = 0.0f;
};

struct WhitewaterParams {
    u32 capacity = 65536;
    f32 gravity = 9.81f;            // m/s^2
    f32 foam_band = 0.06f;          // half-thickness of surface foam band (m)
    f32 spray_drag = 0.18f;         // quadratic air drag coeff k_d (1/m): a_drag = -k_d * |v| * v
    f32 bubble_buoyancy = 2.4f;     // net upward acceleration of rising bubbles (m/s^2)
    f32 bubble_drag = 4.5f;         // linear water drag on bubbles (1/s)
    f32 foam_advect_rate = 12.0f;   // rate at which foam relaxes to surface current (1/s)
    f32 ta_min = 0.10f, ta_max = 1.0f;
    f32 wc_min = 0.08f, wc_max = 0.8f;
    f32 ke_min = 0.50f, ke_max = 20.0f;
    f32 k_ta = 18.0f;               // emission rate scale for trapped air (particles/s)
    f32 k_wc = 14.0f;               // emission rate scale for wave crests (particles/s)
    f32 spray_lifetime = 2.4f;      // s
    f32 foam_lifetime = 4.5f;       // s
    f32 bubble_lifetime = 2.0f;     // s
    f32 foam_deposit_amount = 0.25f;
    u64 seed = 0x5748495445ull;
};

struct WhitewaterStats {
    u32 active_total = 0;
    u32 active_spray = 0;
    u32 active_foam = 0;
    u32 active_bubble = 0;
    u32 emitted_last_step = 0;
    u32 deposited_last_step = 0;
};

class WhitewaterSim {
public:
    explicit WhitewaterSim(WhitewaterParams params = {});

    void clear() noexcept;
    void set_params(const WhitewaterParams& p);
    [[nodiscard]] const WhitewaterParams& params() const noexcept { return params_; }

    void spawn(const WhitewaterParticle& p) noexcept;
    u32 emit(std::span<const WhitewaterSourceSample> sources, f32 dt) noexcept;
    void step(const WhitewaterSurfaceQuery& surface, f32 dt);

    [[nodiscard]] std::span<const WhitewaterParticle> particles() const noexcept { return particles_; }
    [[nodiscard]] const std::vector<WhitewaterFoamDeposit>& foam_deposits() const noexcept { return deposits_; }
    [[nodiscard]] const WhitewaterStats& stats() const noexcept { return stats_; }

private:
    [[nodiscard]] f32 rand01() noexcept;
    static f32 clamp01(f32 x) noexcept;
    static f32 potential(f32 x, f32 lo, f32 hi) noexcept;

    WhitewaterParams params_{};
    std::vector<WhitewaterParticle> particles_;
    std::vector<WhitewaterFoamDeposit> deposits_;
    u32 cursor_ = 0;
    u64 rng_ = 1;
    WhitewaterStats stats_{};
};

} // namespace nova::physics
