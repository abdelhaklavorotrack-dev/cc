#pragma once

// NOVA Cinema Camera & Multi-Lens Optics System:
// Physically accurate thin-lens focal length <-> FOV conversion across standard cinema sensors,
// 7-lens prime kit (14mm..200mm), optical lens effects (vignette, chromatic aberration, distortion,
// film grain, physical bokeh DOF, cinema letterbox), composition guides, and 6-slot multi-camera rig.

#include "nova/math/math.hpp"
#include "nova/renderer/renderer.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <string>

namespace nova::renderer {

enum class SensorFormat : u8 {
    FullFrame35mm = 0,   // 36.0 x 24.0 mm (standard 35mm full-frame)
    Super35Cinema = 1,   // 24.89 x 18.66 mm (Hollywood Super 35)
    ArriAlexaLF = 2,     // 36.70 x 25.54 mm (Large Format cinema)
    Imax70mm = 3,        // 70.41 x 52.63 mm (IMAX 15-perf 70mm)
    MicroFourThirds = 4, // 17.30 x 13.00 mm (compact telephoto crop)
    Anamorphic2x = 5,    // 36.0 x 24.0 mm + 2.39:1 scope framing
};

enum class AspectGuide : u8 {
    Native = 0,    // Full viewport (no letterbox)
    Cinema185 = 1, // 1.85:1 Academy Flat
    Scope239 = 2,  // 2.39:1 Anamorphic Cinemascope
    Classic43 = 3, // 4:3 Pillarboxed classic cinema
};

enum class CompositionOverlay : u8 {
    None = 0,
    RuleOfThirds = 1,
    GoldenRatio = 2,
    Crosshair = 3,
    SafeFrames = 4,
};

struct SensorSpec {
    const char* name;
    const char* short_name;
    f32 width_mm;
    f32 height_mm;
    f32 coc_mm; // circle of confusion diameter for hyperfocal calculation
};

[[nodiscard]] constexpr SensorSpec sensor_spec(SensorFormat fmt) noexcept {
    switch (fmt) {
    case SensorFormat::FullFrame35mm:   return {"Full Frame 35mm", "FF 35mm", 36.00f, 24.00f, 0.030f};
    case SensorFormat::Super35Cinema:   return {"Super 35 Cinema", "S35",     24.89f, 18.66f, 0.020f};
    case SensorFormat::ArriAlexaLF:     return {"ARRI Alexa LF",   "ALEXA LF",36.70f, 25.54f, 0.031f};
    case SensorFormat::Imax70mm:        return {"IMAX 70mm",       "IMAX 70", 70.41f, 52.63f, 0.060f};
    case SensorFormat::MicroFourThirds: return {"Micro 4/3",       "M4/3",    17.30f, 13.00f, 0.015f};
    case SensorFormat::Anamorphic2x:    return {"Anamorphic 2x",   "ANAM 2x", 36.00f, 24.00f, 0.030f};
    }
    return {"Full Frame 35mm", "FF 35mm", 36.00f, 24.00f, 0.030f};
}

[[nodiscard]] constexpr f32 aspect_guide_ratio(AspectGuide g) noexcept {
    switch (g) {
    case AspectGuide::Native:    return 0.0f;
    case AspectGuide::Cinema185: return 1.85f;
    case AspectGuide::Scope239:  return 2.39f;
    case AspectGuide::Classic43: return 4.0f / 3.0f;
    }
    return 0.0f;
}

[[nodiscard]] constexpr const char* to_string(AspectGuide g) noexcept {
    switch (g) {
    case AspectGuide::Native:    return "16:9";
    case AspectGuide::Cinema185: return "1.85";
    case AspectGuide::Scope239:  return "2.39";
    case AspectGuide::Classic43: return "4:3";
    }
    return "16:9";
}

[[nodiscard]] constexpr const char* to_string(CompositionOverlay c) noexcept {
    switch (c) {
    case CompositionOverlay::None:         return "OFF";
    case CompositionOverlay::RuleOfThirds: return "3RDS";
    case CompositionOverlay::GoldenRatio:  return "GOLD";
    case CompositionOverlay::Crosshair:    return "CROSS";
    case CompositionOverlay::SafeFrames:   return "SAFE";
    }
    return "OFF";
}

struct LensPreset {
    const char* label;
    const char* role;
    f32 focal_length_mm;
    f32 f_stop;
    f32 distortion;
    f32 vignette;
    f32 chromatic_aberration;
};

inline constexpr std::array<LensPreset, 7> kPrimeLensKit = {{
    {"14mm",  "Ultra-Wide",     14.0f, 2.8f,  0.07f, 0.24f, 0.22f},
    {"24mm",  "Wide Cinema",    24.0f, 2.0f,  0.02f, 0.16f, 0.10f},
    {"35mm",  "Classic Cinema", 35.0f, 1.8f,  0.00f, 0.12f, 0.06f},
    {"50mm",  "Natural Eye",    50.0f, 1.4f,  0.00f, 0.10f, 0.04f},
    {"85mm",  "Portrait Prime", 85.0f, 1.4f, -0.01f, 0.14f, 0.03f},
    {"135mm", "Telephoto",     135.0f, 2.0f, -0.01f, 0.16f, 0.02f},
    {"200mm", "Super-Tele",    200.0f, 2.8f,  0.00f, 0.18f, 0.02f},
}};

// GPU-side optical camera lens parameters (embedded in WorldSettings -> uploaded to FrameData).
// Defaults preserve 100% bit-identical output with existing renderer tests!
struct CameraLensSettings {
    f32 vignette = 0.10f;             // 0.0..1.0 radial lens light falloff (default 0.10 matches legacy postFS)
    f32 chromatic_aberration = 0.0f;  // 0.0..1.0 lateral R/B fringe at screen edges
    f32 distortion = 0.0f;            // -0.25..+0.25 barrel (+) / pincushion (-) lens distortion
    f32 film_grain = 0.05f;            // 0.0..1.0 organic cinema grain
    f32 dof_strength = 0.0f;          // 0.0 = off, 0.0..1.0 physical bokeh depth-of-field
    f32 focus_distance = 10.0f;       // metres to sharp focal plane (when gpu_auto_focus == false)
    f32 aperture_fstop = 2.8f;        // f/1.4..f/16 (lower = shallower DOF)
    f32 letterbox_aspect = 0.0f;      // 0 = native viewport, else target aspect (1.85, 2.39, 1.333)
    bool gpu_auto_focus = false;      // true = pixel-exact GPU depth buffer focus at focus_uv!
    math::Vec2 focus_uv{0.5f, 0.5f};  // normalized screen UV [0..1]^2 for GPU pixel-exact AF / Focus Wand
};

// Physically accurate thin-lens optics equations.
[[nodiscard]] inline f32 vertical_fov_from_focal(f32 focal_length_mm, SensorFormat fmt) noexcept {
    const f32 h = sensor_spec(fmt).height_mm;
    const f32 f = std::clamp(focal_length_mm, 8.0f, 400.0f);
    return std::clamp(2.0f * std::atan(h / (2.0f * f)), math::radians(4.0f), math::radians(135.0f));
}

[[nodiscard]] inline f32 focal_from_vertical_fov(f32 fov_y_rad, SensorFormat fmt) noexcept {
    const f32 h = sensor_spec(fmt).height_mm;
    const f32 clamped = std::clamp(fov_y_rad, math::radians(4.0f), math::radians(135.0f));
    return std::clamp(h / (2.0f * std::tan(clamped * 0.5f)), 8.0f, 400.0f);
}

[[nodiscard]] inline f32 horizontal_fov_from_vertical(f32 fov_y_rad, f32 viewport_aspect) noexcept {
    const f32 a = std::max(viewport_aspect, 0.1f);
    return 2.0f * std::atan(std::tan(fov_y_rad * 0.5f) * a);
}

[[nodiscard]] inline f32 hyperfocal_distance_m(f32 focal_length_mm, f32 f_stop, SensorFormat fmt) noexcept {
    const f32 f = std::max(focal_length_mm, 1.0f);
    const f32 n = std::max(f_stop, 0.7f);
    const f32 coc = std::max(sensor_spec(fmt).coc_mm, 0.005f);
    return ((f * f) / (n * coc) + f) * 0.001f;
}

struct CameraSlot {
    bool occupied = false;
    math::Vec3 position{0.0f, 2.0f, 5.0f};
    f32 yaw = 0.0f;
    f32 pitch = 0.0f;
    f32 roll_deg = 0.0f;
    f32 focal_length_mm = 24.0f;
    SensorFormat sensor = SensorFormat::FullFrame35mm;
    f32 f_stop = 2.8f;
    f32 focus_distance = 10.0f;
    AspectGuide aspect = AspectGuide::Native;
};

struct CameraRig {
    static constexpr usize kSlotCount = 6;

    SensorFormat sensor = SensorFormat::FullFrame35mm;
    f32 focal_length_mm = 18.0f; // ~67.4 deg vFOV on Full Frame 35mm (matches default editor view!)
    f32 active_focal_mm = 18.0f; // smoothly damped optical zoom
    f32 active_fov_rad = math::radians(68.0f); // smoothly damped final vFOV across Free <-> Pilot transitions
    f32 roll_deg = 0.0f;         // Dutch angle (-45..+45 deg)
    f32 active_roll_deg = 0.0f;
    f32 z_near = 0.08f;
    f32 z_far = 600.0f;
    bool custom_clip = false;
    bool smooth_zoom = true;
    f32 zoom_speed = 10.0f;
    bool pilot_camera = false; // false = Free Editor Viewport (68 deg clean), true = Active Cinema Camera
    bool prev_pilot_camera = false;
    bool apply_in_play_mode = false;
    int active_preset = -1; // 0..6 when matching a prime lens preset, -1 when custom
    AspectGuide aspect = AspectGuide::Native;
    CompositionOverlay guide = CompositionOverlay::None;
    CameraLensSettings lens{};
    // IMAX Cinema Auto-Focus (AF-C) + Focus Picker Wand ("عصا التأشير") state
    bool auto_focus = true;              // Continuous smooth cinema rack-focus (AF-C)
    bool focus_pick_mode = false;        // Active Focus Picker Wand cursor mode (click anywhere in 3D to focus!)
    bool focus_point_locked = false;     // Locked onto a specific 3D world point picked with the Focus Wand
    f32 target_focus_distance = 6.0f;    // Target focal distance (m) driven by AF-C or Focus Wand
    f32 focus_speed = 6.5f;              // Cinema follow-focus motor speed (smooth rack-focus damping)
    math::Vec2 focus_point_uv{0.5f, 0.5f};
    math::Vec3 focus_world_pos{0.0f, 0.0f, 0.0f};
    std::string focus_target_name{};
    std::array<CameraSlot, kSlotCount> slots{};
    int active_slot = -1;

    // Saved Free Editor Camera & Cinema Pilot Camera transforms for seamless Enter/Exit gliding
    bool free_saved = false;
    math::Vec3 free_pos{0.0f, 2.0f, 5.0f};
    f32 free_yaw = 0.0f;
    f32 free_pitch = 0.0f;

    bool pilot_saved = false;
    math::Vec3 pilot_pos{0.0f, 2.0f, 5.0f};
    f32 pilot_yaw = 0.0f;
    f32 pilot_pitch = 0.0f;

    // Smooth camera-to-camera transition state when recalling a saved CameraSlot or toggling Pilot/Free
    bool transitioning = false;
    math::Vec3 target_pos{0.0f, 2.0f, 5.0f};
    f32 target_yaw = 0.0f;
    f32 target_pitch = 0.0f;

    [[nodiscard]] f32 target_fov_y_rad() const noexcept {
        return vertical_fov_from_focal(focal_length_mm, sensor);
    }

    [[nodiscard]] f32 active_fov_y_rad() const noexcept {
        return active_fov_rad;
    }

    [[nodiscard]] f32 target_fov_y_deg() const noexcept {
        return math::degrees(target_fov_y_rad());
    }

    void set_fov_y_deg(f32 fov_deg) noexcept {
        focal_length_mm = focal_from_vertical_fov(math::radians(std::clamp(fov_deg, 10.0f, 120.0f)), sensor);
        active_preset = -1;
    }

    void set_focal_mm(f32 mm) noexcept {
        focal_length_mm = std::clamp(mm, 10.0f, 300.0f);
        active_preset = -1;
    }

    void set_sensor(SensorFormat fmt) noexcept {
        sensor = fmt;
        if (fmt == SensorFormat::Anamorphic2x && aspect == AspectGuide::Native) {
            aspect = AspectGuide::Scope239;
        }
    }

    void select_prime_lens(int idx) noexcept {
        if (idx < 0 || idx >= static_cast<int>(kPrimeLensKit.size())) return;
        const LensPreset& p = kPrimeLensKit[static_cast<usize>(idx)];
        focal_length_mm = p.focal_length_mm;
        lens.aperture_fstop = p.f_stop;
        lens.distortion = p.distortion;
        lens.vignette = p.vignette;
        lens.chromatic_aberration = p.chromatic_aberration;
        active_preset = idx;
        pilot_camera = true;
    }

    void enter_pilot(const math::Vec3& cur_pos, f32 cur_yaw, f32 cur_pitch, bool glide_to_saved_pilot = true) noexcept {
        if (!pilot_camera) {
            free_pos = cur_pos;
            free_yaw = cur_yaw;
            free_pitch = cur_pitch;
            free_saved = true;
        }
        pilot_camera = true;
        prev_pilot_camera = true;
        if (glide_to_saved_pilot && pilot_saved) {
            target_pos = pilot_pos;
            target_yaw = pilot_yaw;
            target_pitch = pilot_pitch;
            transitioning = smooth_zoom;
        }
    }

    void exit_pilot() noexcept {
        pilot_camera = false;
    }

    void exit_pilot(const math::Vec3& cur_pos, f32 cur_yaw, f32 cur_pitch) noexcept {
        if (pilot_camera) {
            pilot_pos = cur_pos;
            pilot_yaw = cur_yaw;
            pilot_pitch = cur_pitch;
            pilot_saved = true;
        }
        pilot_camera = false;
        prev_pilot_camera = false;
        if (free_saved) {
            target_pos = free_pos;
            target_yaw = free_yaw;
            target_pitch = free_pitch;
            transitioning = smooth_zoom;
        } else {
            transitioning = false;
        }
    }

    void reset_defaults() noexcept {
        sensor = SensorFormat::FullFrame35mm;
        focal_length_mm = 18.0f;
        active_focal_mm = 18.0f;
        roll_deg = 0.0f;
        active_roll_deg = 0.0f;
        z_near = 0.08f;
        z_far = 600.0f;
        custom_clip = false;
        active_preset = -1;
        aspect = AspectGuide::Native;
        guide = CompositionOverlay::None;
        lens = CameraLensSettings{};
        transitioning = false;
    }

    void save_slot(usize idx, const math::Vec3& pos, f32 yaw, f32 pitch) noexcept {
        if (idx >= kSlotCount) return;
        CameraSlot& s = slots[idx];
        s.occupied = true;
        s.position = pos;
        s.yaw = yaw;
        s.pitch = pitch;
        s.roll_deg = roll_deg;
        s.focal_length_mm = focal_length_mm;
        s.sensor = sensor;
        s.f_stop = lens.aperture_fstop;
        s.focus_distance = lens.focus_distance;
        s.aspect = aspect;
        active_slot = static_cast<int>(idx);
    }

    bool recall_slot(usize idx, bool instant, math::Vec3& pos, f32& yaw, f32& pitch) noexcept {
        if (idx >= kSlotCount || !slots[idx].occupied) return false;
        const CameraSlot& s = slots[idx];
        sensor = s.sensor;
        focal_length_mm = s.focal_length_mm;
        roll_deg = s.roll_deg;
        lens.aperture_fstop = s.f_stop;
        lens.focus_distance = s.focus_distance;
        aspect = s.aspect;
        active_slot = static_cast<int>(idx);
        active_preset = -1;
        pilot_camera = true;
        if (instant || !smooth_zoom) {
            pos = s.position;
            yaw = s.yaw;
            pitch = s.pitch;
            active_focal_mm = focal_length_mm;
            active_roll_deg = roll_deg;
            transitioning = false;
        } else {
            target_pos = s.position;
            target_yaw = s.yaw;
            target_pitch = s.pitch;
            transitioning = true;
        }
        return true;
    }

    void update(f32 dt, math::Vec3& pos, f32& yaw, f32& pitch, f32 free_fov_rad = math::radians(68.0f)) noexcept {
        // Detect UI-triggered pilot_camera toggle and kick off smooth Free <-> Pilot transition automatically!
        if (pilot_camera != prev_pilot_camera) {
            if (pilot_camera) {
                free_pos = pos;
                free_yaw = yaw;
                free_pitch = pitch;
                free_saved = true;
                if (pilot_saved && !transitioning) {
                    target_pos = pilot_pos;
                    target_yaw = pilot_yaw;
                    target_pitch = pilot_pitch;
                    transitioning = smooth_zoom;
                }
            } else {
                pilot_pos = pos;
                pilot_yaw = yaw;
                pilot_pitch = pitch;
                pilot_saved = true;
                if (free_saved) {
                    target_pos = free_pos;
                    target_yaw = free_yaw;
                    target_pitch = free_pitch;
                    transitioning = smooth_zoom;
                }
            }
            prev_pilot_camera = pilot_camera;
        }

        const f32 alpha = smooth_zoom ? (1.0f - std::exp(-std::clamp(zoom_speed, 1.0f, 40.0f) * std::max(dt, 0.0f))) : 1.0f;
        active_focal_mm += (focal_length_mm - active_focal_mm) * alpha;
        const f32 desired_fov = pilot_camera ? vertical_fov_from_focal(active_focal_mm, sensor) : free_fov_rad;
        active_fov_rad += (desired_fov - active_fov_rad) * alpha;
        const f32 desired_roll = pilot_camera ? roll_deg : 0.0f;
        active_roll_deg += (desired_roll - active_roll_deg) * alpha;
        if (transitioning) {
            const f32 t = 1.0f - std::exp(-8.5f * std::max(dt, 0.0f));
            pos = pos + (target_pos - pos) * t;
            // Shortest angular wrap for yaw
            f32 dy = target_yaw - yaw;
            while (dy > 3.14159265f) dy -= 6.28318530f;
            while (dy < -3.14159265f) dy += 6.28318530f;
            yaw += dy * t;
            pitch += (target_pitch - pitch) * t;
            if (math::length(target_pos - pos) < 0.008f && std::abs(dy) < 0.0015f && std::abs(target_pitch - pitch) < 0.0015f) {
                pos = target_pos;
                yaw = target_yaw;
                pitch = target_pitch;
                transitioning = false;
            }
        }
        lens.letterbox_aspect = aspect_guide_ratio(aspect);
    }

    // Computes rolled up-vector around forward axis for Dutch angle support.
    [[nodiscard]] math::Vec3 rolled_up(const math::Vec3& forward) const noexcept {
        const math::Vec3 world_up{0.0f, 1.0f, 0.0f};
        const f32 r = math::radians(active_roll_deg);
        if (std::abs(r) < 1e-4f) return world_up;
        const math::Vec3 fwd = math::normalize(forward);
        const math::Vec3 right = math::normalize(math::cross(fwd, world_up));
        const math::Vec3 base_up = math::cross(right, fwd);
        return math::normalize(base_up * std::cos(r) + right * std::sin(r));
    }
};

} // namespace nova::renderer
