#pragma once
// NOVA Craft — modal free-surface liquid solver + buoyant ice + bubble field.
#include "nova/math/math.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace nova::physics {

struct LiquidConfig {
    f32 inner_radius = 0.0360f;
    f32 inner_height = 0.1850f;
    f32 fill         = 0.62f;
    f32 gravity      = 9.81f;
    f32 damping      = 0.055f;
    f32 ripple_gain  = 1.00f;
    f32 bubble_rate  = 0.35f;
};

struct LiquidBubble { math::Vec3 p{0, 0, 0}; f32 r = 0.0012f; f32 life = 0.0f; f32 seed = 0.0f; };

struct LiquidIce {
    math::Vec3 p{0, 0, 0}, v{0, 0, 0}, rot{0, 0, 0}, omega{0, 0, 0};
    f32 half = 0.0130f;
    bool active = false;
};

class LiquidSimulation {
public:
    static constexpr usize kModes = 6;

    void reset(const LiquidConfig& cfg) {
        cfg_ = cfg;
        for (auto& m : modes_) { m.q = 0.0f; m.qd = 0.0f; }
        bubbles_.clear();
        ice_.clear();
        tilt_ = {0.0f, 0.0f};
        shake_ = 0.0f; time_ = 0.0f; pour_rate_ = 0.0f;
        cork_out_ = false;
    }

    [[nodiscard]] const LiquidConfig& config() const noexcept { return cfg_; }
    LiquidConfig& config() noexcept { return cfg_; }
    [[nodiscard]] f32 fill() const noexcept { return cfg_.fill; }
    [[nodiscard]] f32 depth() const noexcept { return std::max(cfg_.fill * cfg_.inner_height, 0.0008f); }
    [[nodiscard]] f32 shake_energy() const noexcept { return shake_; }
    [[nodiscard]] f32 pour_rate() const noexcept { return pour_rate_; }
    [[nodiscard]] math::Vec2 tilt() const noexcept { return tilt_; }
    [[nodiscard]] const std::vector<LiquidIce>& ice() const noexcept { return ice_; }
    [[nodiscard]] const std::vector<LiquidBubble>& bubbles() const noexcept { return bubbles_; }
    [[nodiscard]] std::array<f32, kModes> mode_amps() const noexcept {
        std::array<f32, kModes> a{};
        for (usize i = 0; i < kModes; ++i) a[i] = modes_[i].q;
        return a;
    }

    void set_cork_out(bool out) noexcept { cork_out_ = out; }
    [[nodiscard]] bool cork_out() const noexcept { return cork_out_; }

    void knock(f32 strength) {
        const f32 s = std::clamp(strength, 0.0f, 3.0f) * cfg_.ripple_gain;
        modes_[0].qd += 0.055f * s;
        modes_[3].qd += 0.030f * s;
        modes_[5].qd += 0.018f * s;
        shake_ = std::min(shake_ + s * 0.5f, 3.0f);
    }

    void shake(f32 energy) {
        const f32 e = std::clamp(energy, 0.0f, 3.0f);
        shake_ = std::min(shake_ + e, 3.0f);
        modes_[0].qd += 0.09f * e;
        modes_[1].qd += 0.05f * e;
        modes_[2].qd += 0.04f * e;
        const u32 spawn = static_cast<u32>(e * 26.0f * cfg_.bubble_rate);
        for (u32 i = 0; i < spawn && bubbles_.size() < 96u; ++i) {
            const f32 fi = static_cast<f32>(i);
            const f32 a = hash(time_ * 91.7f + fi) * 6.2831853f;
            const f32 rr = std::sqrt(hash(time_ * 13.1f + fi * 3.3f)) * cfg_.inner_radius * 0.86f;
            LiquidBubble b;
            b.p = {std::cos(a) * rr, hash(fi * 7.7f) * depth() * 0.7f, std::sin(a) * rr};
            b.r = 0.0007f + hash(fi * 2.1f) * 0.0016f;
            b.seed = hash(fi * 5.5f);
            bubbles_.push_back(b);
        }
    }

    void set_ice_count(u32 n) {
        n = std::min(n, 3u);
        while (ice_.size() > n) ice_.pop_back();
        while (ice_.size() < n) {
            LiquidIce c;
            c.active = true;
            const f32 k = static_cast<f32>(ice_.size());
            const f32 a = k * 2.2f;
            c.p = {std::cos(a) * cfg_.inner_radius * 0.34f, depth() * 0.85f,
                   std::sin(a) * cfg_.inner_radius * 0.34f};
            c.rot = {12.0f * k, a * 30.0f, 8.0f};
            c.half = 0.0125f + 0.0018f * k;
            ice_.push_back(c);
        }
    }

    // gravity_local / accel_local are in CONTAINER space (+Y up the neck).
    void step(f32 dt, const math::Vec3& gravity_local, const math::Vec3& accel_local) {
        dt = std::clamp(dt, 0.0005f, 0.020f);
        time_ += dt;
        const f32 R = std::max(cfg_.inner_radius, 0.004f);
        const f32 d = depth();

        const f32 gy = std::min(gravity_local.y, -0.35f);
        tilt_.x = std::clamp(gravity_local.x / -gy, -1.35f, 1.35f);
        tilt_.y = std::clamp(gravity_local.z / -gy, -1.35f, 1.35f);

        const f32 lat  = std::hypot(accel_local.x, accel_local.z);
        const f32 lang = std::atan2(accel_local.z, accel_local.x);

        for (usize i = 0; i < kModes; ++i) {
            Mode& m = modes_[i];
            const f32 k = kXi[i] / R;
            const f32 w = std::sqrt(std::max(cfg_.gravity * k * std::tanh(k * d), 1e-4f));
            const f32 zeta = cfg_.damping * (1.0f + 0.30f * static_cast<f32>(i));
            const f32 fi = static_cast<f32>(i);
            f32 F = 0.0f;
            switch (i) {
                case 0:  F = -lat * std::cos(lang) * 0.85f; break;
                case 1:  F = -lat * std::cos(2.0f * lang) * 0.30f; break;
                case 2:  F = -accel_local.y * 0.55f; break;
                case 3:  F = -lat * std::cos(lang) * 0.22f; break;
                case 4:  F = -lat * std::cos(3.0f * lang) * 0.14f; break;
                default: F = -accel_local.y * 0.20f; break;
            }
            F += shake_ * 0.35f * std::sin(time_ * (29.0f + 11.0f * fi) + fi);
            m.qd += (F - 2.0f * zeta * w * m.qd - w * w * m.q) * dt;
            m.q  += m.qd * dt;
            m.q   = std::clamp(m.q, -0.045f, 0.045f);
        }
        shake_ *= std::exp(-dt * 3.1f);

        const f32 tilt_mag = std::hypot(tilt_.x, tilt_.y);
        pour_rate_ = cork_out_ ? std::max(0.0f, tilt_mag - 0.72f) * 0.42f : 0.0f;
        if (pour_rate_ > 0.0f) {
            cfg_.fill = std::max(0.0f, cfg_.fill - pour_rate_ * dt / std::max(cfg_.inner_height, 1e-3f));
            modes_[0].qd += pour_rate_ * 0.02f;
        }

        step_bubbles(dt);
        step_ice(dt, gravity_local);
    }

    [[nodiscard]] f32 surface(f32 rn, f32 theta) const noexcept {
        const f32 R = cfg_.inner_radius;
        const f32 r2 = rn * rn;
        f32 h = cfg_.fill * cfg_.inner_height;
        h += (tilt_.x * std::cos(theta) + tilt_.y * std::sin(theta)) * rn * R;
        h += modes_[0].q * rn * std::cos(theta);
        h += modes_[1].q * r2 * std::cos(2.0f * theta);
        h += modes_[2].q * (1.0f - 2.0f * r2);
        h += modes_[3].q * rn * (1.0f - 1.20f * r2) * std::cos(theta);
        h += modes_[4].q * r2 * rn * std::cos(3.0f * theta);
        h += modes_[5].q * (1.0f - 4.0f * r2 + 2.60f * r2 * r2);
        return std::clamp(h, 0.0006f, cfg_.inner_height - 0.0015f);
    }

    [[nodiscard]] f32 surface_at(f32 x, f32 z) const noexcept {
        const f32 rn = std::min(std::hypot(x, z) / std::max(cfg_.inner_radius, 1e-4f), 1.0f);
        return surface(rn, std::atan2(z, x));
    }

private:
    struct Mode { f32 q = 0.0f, qd = 0.0f; };
    static constexpr f32 kXi[kModes] = {1.8412f, 3.0542f, 3.8317f, 5.3314f, 4.2012f, 7.0156f};

    static f32 hash(f32 v) noexcept {
        const f32 s = std::sin(v * 127.1f) * 43758.5453f;
        return s - std::floor(s);
    }

    void step_bubbles(f32 dt) {
        for (auto& b : bubbles_) {
            b.life += dt;
            b.p.y += (0.34f + b.r * 190.0f) * dt;
            b.p.x += std::sin(time_ * 7.3f + b.seed * 31.0f) * 0.0035f * dt;
            b.p.z += std::cos(time_ * 6.1f + b.seed * 17.0f) * 0.0035f * dt;
            const f32 rr = std::hypot(b.p.x, b.p.z);
            const f32 lim = cfg_.inner_radius * 0.90f;
            if (rr > lim) { b.p.x *= lim / rr; b.p.z *= lim / rr; }
        }
        std::erase_if(bubbles_, [&](const LiquidBubble& b) {
            return b.p.y >= surface_at(b.p.x, b.p.z) || b.life > 6.0f;
        });
        if (cfg_.bubble_rate > 0.0f && bubbles_.size() < 96u &&
            hash(time_ * 3.7f) < cfg_.bubble_rate * dt * 5.0f) {
            LiquidBubble b;
            const f32 a = hash(time_ * 11.3f) * 6.2831853f;
            const f32 rr = std::sqrt(hash(time_ * 5.1f)) * cfg_.inner_radius * 0.8f;
            b.p = {std::cos(a) * rr, 0.002f, std::sin(a) * rr};
            b.r = 0.0006f + hash(time_ * 2.9f) * 0.0011f;
            b.seed = hash(time_ * 8.8f);
            bubbles_.push_back(b);
        }
    }

    void step_ice(f32 dt, const math::Vec3& g) {
        const f32 R = cfg_.inner_radius;
        for (auto& c : ice_) {
            if (!c.active) continue;
            const f32 sub = std::clamp((surface_at(c.p.x, c.p.z) - (c.p.y - c.half)) / (2.0f * c.half), 0.0f, 1.0f);
            const f32 buoy = -g.y * (sub / 0.917f); // ice 917 vs water 1000 kg/m3
            c.v = c.v + math::Vec3{g.x, g.y + buoy, g.z} * dt;
            c.v = c.v * std::exp(-dt * (1.6f + 5.0f * sub));
            c.p = c.p + c.v * dt;
            c.omega = c.omega * std::exp(-dt * 2.2f);
            c.omega.x += (tilt_.y * 26.0f - c.rot.x * 0.9f) * dt;
            c.omega.z += (-tilt_.x * 26.0f - c.rot.z * 0.9f) * dt;
            c.rot = c.rot + c.omega * dt;
            const f32 rr = std::hypot(c.p.x, c.p.z);
            const f32 lim = std::max(R - c.half * 1.32f, 0.001f);
            if (rr > lim) {
                const f32 s = lim / rr;
                c.p.x *= s; c.p.z *= s;
                c.v.x *= -0.34f; c.v.z *= -0.34f;
            }
            c.p.y = std::clamp(c.p.y, c.half, cfg_.inner_height - c.half);
        }
        for (usize i = 0; i < ice_.size(); ++i) {
            for (usize j = i + 1; j < ice_.size(); ++j) {
                const math::Vec3 dv = ice_[j].p - ice_[i].p;
                const f32 dist = math::length(dv);
                const f32 mind = (ice_[i].half + ice_[j].half) * 1.28f;
                if (dist > 1e-5f && dist < mind) {
                    const math::Vec3 n = dv * (1.0f / dist);
                    const f32 push = (mind - dist) * 0.5f;
                    ice_[i].p = ice_[i].p - n * push;
                    ice_[j].p = ice_[j].p + n * push;
                    ice_[i].v = ice_[i].v - n * 0.35f;
                    ice_[j].v = ice_[j].v + n * 0.35f;
                }
            }
        }
    }

    LiquidConfig cfg_{};
    std::array<Mode, kModes> modes_{};
    std::vector<LiquidBubble> bubbles_;
    std::vector<LiquidIce> ice_;
    math::Vec2 tilt_{0, 0};
    f32 shake_ = 0.0f, time_ = 0.0f, pour_rate_ = 0.0f;
    bool cork_out_ = false;
};

} // namespace nova::physics
