#include "nova/physics/whitewater.hpp"

#include <algorithm>
#include <cmath>

namespace nova::physics {

WhitewaterSim::WhitewaterSim(WhitewaterParams params) : params_(params) {
    params_.capacity = std::max(params_.capacity, 1u);
    particles_.resize(params_.capacity);
    deposits_.reserve(1024u);
    rng_ = params_.seed != 0u ? params_.seed : 0x5748495445ull;
}

void WhitewaterSim::clear() noexcept {
    for (auto& p : particles_) p.active = false;
    deposits_.clear();
    cursor_ = 0;
    stats_ = {};
}

void WhitewaterSim::set_params(const WhitewaterParams& p) {
    const u32 old_cap = params_.capacity;
    params_ = p;
    params_.capacity = std::max(params_.capacity, 1u);
    if (params_.capacity != old_cap) {
        particles_.assign(params_.capacity, WhitewaterParticle{});
        cursor_ = 0;
    }
}

f32 WhitewaterSim::rand01() noexcept {
    u64 x = rng_;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    rng_ = x;
    return static_cast<f32>((x * 2685821657736338717ull) >> 40) * (1.0f / 16777216.0f);
}

f32 WhitewaterSim::clamp01(f32 x) noexcept {
    return std::clamp(x, 0.0f, 1.0f);
}

f32 WhitewaterSim::potential(f32 x, f32 lo, f32 hi) noexcept {
    const f32 span = hi - lo;
    if (span <= 1e-6f) return x >= hi ? 1.0f : 0.0f;
    return clamp01((x - lo) / span);
}

void WhitewaterSim::spawn(const WhitewaterParticle& p) noexcept {
    if (particles_.empty()) return;
    WhitewaterParticle& dst = particles_[cursor_];
    cursor_ = (cursor_ + 1u) % static_cast<u32>(particles_.size());
    dst = p;
    dst.active = true;
}

u32 WhitewaterSim::emit(std::span<const WhitewaterSourceSample> sources, f32 dt) noexcept {
    if (dt <= 0.0f || particles_.empty()) {
        stats_.emitted_last_step = 0;
        return 0;
    }
    u32 emitted = 0;
    for (const WhitewaterSourceSample& s : sources) {
        const f32 ke = 0.5f * math::dot(s.velocity, s.velocity);
        const f32 i_k  = potential(ke, params_.ke_min, params_.ke_max);
        if (i_k <= 0.0f) continue;

        const f32 i_ta = potential(s.trapped_air, params_.ta_min, params_.ta_max);
        const f32 i_wc = potential(s.wave_crest,  params_.wc_min, params_.wc_max);
        const f32 rate = i_k * (params_.k_ta * i_ta + params_.k_wc * i_wc);
        if (rate <= 0.0f) continue;

        const f32 expected = rate * dt;
        const u32 whole = static_cast<u32>(std::floor(expected));
        const f32 frac = expected - static_cast<f32>(whole);
        const u32 count = whole + (rand01() < frac ? 1u : 0u);
        for (u32 k = 0; k < count; ++k) {
            const f32 r1 = rand01() * 2.0f - 1.0f;
            const f32 r2 = rand01();
            const f32 r3 = rand01() * 2.0f - 1.0f;
            const math::Vec3 n = math::length(s.normal) > 1e-5f ? math::normalize(s.normal) : math::Vec3{0.0f, 1.0f, 0.0f};
            WhitewaterParticle wp{};
            wp.position = s.position + math::Vec3{r1 * 0.08f, r2 * 0.06f, r3 * 0.08f};
            wp.velocity = s.velocity + n * (0.4f + 1.2f * r2) + math::Vec3{r1 * 0.45f, 0.25f * r2, r3 * 0.45f};
            wp.radius = 0.025f + 0.045f * rand01();
            wp.age = 0.0f;
            wp.kind = (i_ta > i_wc && r2 < 0.35f) ? WhitewaterKind::Bubble : WhitewaterKind::Spray;
            wp.lifetime = (wp.kind == WhitewaterKind::Bubble)
                              ? params_.bubble_lifetime * (0.7f + 0.6f * rand01())
                              : params_.spray_lifetime * (0.7f + 0.6f * rand01());
            wp.active = true;
            spawn(wp);
            ++emitted;
        }
    }
    stats_.emitted_last_step = emitted;
    return emitted;
}

void WhitewaterSim::step(const WhitewaterSurfaceQuery& surface, f32 dt) {
    deposits_.clear();
    if (dt <= 0.0f) return;

    u32 n_spray = 0, n_foam = 0, n_bubble = 0, n_dep = 0;
    const f32 band = std::max(params_.foam_band, 1e-4f);

    for (WhitewaterParticle& p : particles_) {
        if (!p.active) continue;
        p.age += dt;
        if (p.age >= p.lifetime || !std::isfinite(p.position.x) || !std::isfinite(p.position.y) || !std::isfinite(p.position.z)) {
            if (p.kind == WhitewaterKind::Foam && std::isfinite(p.position.x) && std::isfinite(p.position.z)) {
                deposits_.push_back({p.position.x, p.position.z, params_.foam_deposit_amount});
                ++n_dep;
            }
            p.active = false;
            continue;
        }

        const WhitewaterSurfaceQueryResult surf = surface ? surface(p.position.x, p.position.z)
                                                          : WhitewaterSurfaceQueryResult{};
        const f32 dz = p.position.y - surf.height;

        // Classify particle by height relative to local water surface (transitions allowed every step)
        if (dz > band) {
            p.kind = WhitewaterKind::Spray;
        } else if (dz < -band) {
            p.kind = WhitewaterKind::Bubble;
        } else {
            if (p.kind != WhitewaterKind::Foam) {
                p.kind = WhitewaterKind::Foam;
                p.lifetime = std::max(p.lifetime, p.age + params_.foam_lifetime * 0.5f);
            }
        }

        if (p.kind == WhitewaterKind::Spray) {
            // Semi-implicit Euler with quadratic air drag: a = (0, -g, 0) - k_d * |v| * v
            const f32 speed = math::length(p.velocity);
            const f32 drag_scale = params_.spray_drag * speed;
            const math::Vec3 acc{
                -drag_scale * p.velocity.x,
                -params_.gravity - drag_scale * p.velocity.y,
                -drag_scale * p.velocity.z,
            };
            p.velocity = p.velocity + acc * dt;
            p.position = p.position + p.velocity * dt;
            ++n_spray;
        } else if (p.kind == WhitewaterKind::Foam) {
            // Advected along the water surface by local current velocity
            const f32 alpha = 1.0f - std::exp(-params_.foam_advect_rate * dt);
            p.velocity.x += (surf.velocity.x - p.velocity.x) * alpha;
            p.velocity.z += (surf.velocity.z - p.velocity.z) * alpha;
            p.velocity.y = surf.velocity.y;
            p.position.x += p.velocity.x * dt;
            p.position.z += p.velocity.z * dt;
            p.position.y = surf.height;
            ++n_foam;
        } else {
            // Bubble: rises toward the surface under buoyancy + water drag toward current
            const f32 alpha = 1.0f - std::exp(-params_.bubble_drag * dt);
            p.velocity.x += (surf.velocity.x - p.velocity.x) * alpha;
            p.velocity.z += (surf.velocity.z - p.velocity.z) * alpha;
            const f32 target_vy = surf.velocity.y + params_.bubble_buoyancy / std::max(params_.bubble_drag, 0.1f);
            p.velocity.y += (target_vy - p.velocity.y) * alpha;
            p.position = p.position + p.velocity * dt;
            // If bubble crosses into the surface band, immediately convert to Foam
            if (p.position.y >= surf.height - band) {
                p.position.y = surf.height;
                p.kind = WhitewaterKind::Foam;
                p.lifetime = std::max(p.lifetime, p.age + params_.foam_lifetime);
                ++n_foam;
            } else {
                ++n_bubble;
            }
        }
    }

    stats_.active_spray = n_spray;
    stats_.active_foam = n_foam;
    stats_.active_bubble = n_bubble;
    stats_.active_total = n_spray + n_foam + n_bubble;
    stats_.deposited_last_step = n_dep;
}

} // namespace nova::physics
