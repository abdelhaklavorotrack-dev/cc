#pragma once

// NOVA animation core: F-Curves, Actions and scene time. No UI, no renderer, no editor types.
// Behaviour follows Blender 4.x (fcurve.cc / curve.cc) so curves can be compared against Blender
// frame by frame. Time is measured in FRAMES (f64, sub-frame exact), never in seconds.

#include "nova/core/types.hpp"
#include "nova/math/math.hpp"

#include <array>
#include <string>
#include <utility>
#include <vector>

namespace nova::anim {

using Frame = f64;

struct SceneTime {
    f32 fps = 24.0f; // 23.976, 24, 25, 30, 50, 60, 120
    i32 frame_start = 1;
    i32 frame_end = 250;
    i32 preview_start = 0;
    i32 preview_end = 0;
    bool use_preview = false;
    Frame current = 1.0;
    f32 playback_speed = 1.0f;

    [[nodiscard]] f64 seconds() const noexcept { return (current - 1.0) / static_cast<f64>(fps); }
    [[nodiscard]] i32 range_start() const noexcept { return use_preview ? preview_start : frame_start; }
    [[nodiscard]] i32 range_end() const noexcept { return use_preview ? preview_end : frame_end; }
};

enum class Interp : u8 {
    Constant, Linear, Bezier,
    Sine, Quad, Cubic, Quart, Quint, Expo, Circ, Back, Bounce, Elastic
};
enum class Easing : u8 { Auto, In, Out, InOut };
enum class HandleType : u8 { Free, Aligned, Vector, Auto, AutoClamped };
enum class KeyType : u8 { Keyframe, Breakdown, MovingHold, Extreme, Jitter, Generated };
enum class Extrapolation : u8 { Constant, Linear };

inline constexpr u8 kKeySelCo = 1;
inline constexpr u8 kKeySelLeft = 2;
inline constexpr u8 kKeySelRight = 4;

struct Keyframe {
    math::Vec2 co;           // (frame, value)
    math::Vec2 handle_left;  // ABSOLUTE (frame, value), not relative to co
    math::Vec2 handle_right;
    HandleType h_left = HandleType::AutoClamped;
    HandleType h_right = HandleType::AutoClamped;
    Interp interp = Interp::Bezier; // interpolation from THIS key to the next one
    Easing easing = Easing::Auto;
    KeyType type = KeyType::Keyframe;
    f32 back = 1.70158f;
    f32 amplitude = 0.8f;
    f32 period = 4.1f;
    u8 flags = 0;            // kKeySel*
};

struct FModifier {
    enum class Kind : u8 { Cycles, Noise, Stepped, Generator, Limits };
    enum class CycleMode : u8 { Repeat, RepeatOffset, Mirror };

    Kind kind = Kind::Cycles;
    bool mute = false;
    f32 influence = 1.0f;
    bool use_range = false;
    Frame range_start = 0.0;
    Frame range_end = 0.0;
    // Cycles
    CycleMode before = CycleMode::Repeat;
    CycleMode after = CycleMode::Repeat;
    i32 cycles_before = 0; // 0 = infinite
    i32 cycles_after = 0;
    // Noise
    f32 scale = 1.0f;
    f32 strength = 1.0f;
    f32 phase = 1.0f;
    f32 offset = 0.0f;
    i32 depth = 0;
    // Stepped
    f32 step = 2.0f;
    f32 step_offset = 0.0f;
    // Generator (expanded polynomial)
    std::array<f32, 4> coeffs{0.0f, 1.0f, 0.0f, 0.0f};
    bool additive = false;
    // Limits
    f32 min_x = 0.0f;
    f32 max_x = 0.0f;
    f32 min_y = 0.0f;
    f32 max_y = 0.0f;
    u8 use_limits = 0; // bit0 min_x, bit1 max_x, bit2 min_y, bit3 max_y
};

struct FCurve {
    static constexpr u32 kUnresolved = 0xFFFFFFFFu;
    u32 prop_id = 0;           // PropertyRegistry id, kUnresolved when the path is unknown
    std::string unresolved_path; // kept verbatim so a removed property is not silently dropped on save
    u8 array_index = 0;        // component 0..3
    std::string group;         // "Object Transforms"
    std::vector<Keyframe> keys; // ALWAYS sorted by co.x, no two keys within kSameFrameEps
    Extrapolation extrap = Extrapolation::Constant;
    std::vector<FModifier> modifiers;
    bool mute = false;
    bool lock = false;
    bool hide = false;
    bool selected = false;

    static constexpr f32 kSameFrameEps = 1e-4f;

    // Value at frame t. Allocation free. 0 when there are no keys.
    [[nodiscard]] f32 eval(Frame t) const noexcept;
    // Recompute auto / vector handles of the whole curve (call after any edit).
    void recalc_handles() noexcept;
    // Insert a key (replacing one on the same frame). Returns its index.
    i32 insert(Frame frame, f32 value, Interp interp = Interp::Bezier, HandleType handles = HandleType::AutoClamped);
    // Index of the key on this frame (within eps) or -1.
    [[nodiscard]] i32 find_key(Frame frame) const noexcept;
    bool remove_key(i32 index);
    void sort_keys();
    [[nodiscard]] std::pair<Frame, Frame> frame_range() const noexcept;
};

// Scalar easing for the non-Bezier interpolation types, t in [0,1]. `duration` (frames) is only used by Elastic.
[[nodiscard]] f64 ease_value(Interp ip, Easing easing, f64 t, f64 duration, f32 back, f32 amplitude, f32 period) noexcept;

// Solve one Bezier span (handles corrected so x never moves backwards) at frame t.
[[nodiscard]] f64 bezier_eval(const Keyframe& k0, const Keyframe& k1, f64 t) noexcept;

struct Action {
    u64 id = 0;
    std::string name;
    std::vector<FCurve> curves;

    [[nodiscard]] std::pair<Frame, Frame> frame_range() const noexcept;
    [[nodiscard]] FCurve* find(u32 prop_id, u8 array_index) noexcept;
    [[nodiscard]] const FCurve* find(u32 prop_id, u8 array_index) const noexcept;
};

} // namespace nova::anim
