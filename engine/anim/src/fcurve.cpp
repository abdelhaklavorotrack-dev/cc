#include "nova/anim/anim_types.hpp"

#include <algorithm>
#include <cmath>

namespace nova::anim {
namespace {

constexpr f64 kPi = 3.14159265358979323846;

// ---------------------------------------------------------------- Penner easing (t in [0,1]) ----
f64 pow_in(f64 t, f64 p) { return std::pow(t, p); }
f64 pow_out(f64 t, f64 p) { return 1.0 - std::pow(1.0 - t, p); }
f64 pow_inout(f64 t, f64 p) {
    return t < 0.5 ? std::pow(2.0, p - 1.0) * std::pow(t, p) : 1.0 - std::pow(-2.0 * t + 2.0, p) * 0.5;
}

f64 bounce_out(f64 t) {
    constexpr f64 n1 = 7.5625, d1 = 2.75;
    if (t < 1.0 / d1) return n1 * t * t;
    if (t < 2.0 / d1) { t -= 1.5 / d1; return n1 * t * t + 0.75; }
    if (t < 2.5 / d1) { t -= 2.25 / d1; return n1 * t * t + 0.9375; }
    t -= 2.625 / d1;
    return n1 * t * t + 0.984375;
}

// Elastic "out": amplitude/period as Blender (period measured in frames, d = span length in frames).
f64 elastic_out(f64 t, f64 d, f64 amp, f64 period) {
    if (t <= 0.0) return 0.0;
    if (t >= 1.0) return 1.0;
    const f64 p = std::max(period, 1e-3) / std::max(d, 1e-6); // period as a fraction of the span
    f64 a = amp, s;
    if (a < 1.0) { a = 1.0; s = p * 0.25; }
    else { s = p / (2.0 * kPi) * std::asin(1.0 / a); }
    return a * std::pow(2.0, -10.0 * t) * std::sin((t - s) * (2.0 * kPi) / p) + 1.0;
}

f64 ease_in(Interp ip, f64 t, f64 d, f32 back, f32 amp, f32 period) {
    switch (ip) {
        case Interp::Sine:    return 1.0 - std::cos(t * kPi * 0.5);
        case Interp::Quad:    return pow_in(t, 2.0);
        case Interp::Cubic:   return pow_in(t, 3.0);
        case Interp::Quart:   return pow_in(t, 4.0);
        case Interp::Quint:   return pow_in(t, 5.0);
        case Interp::Expo:    return t <= 0.0 ? 0.0 : std::pow(2.0, 10.0 * t - 10.0);
        case Interp::Circ:    return 1.0 - std::sqrt(std::max(0.0, 1.0 - t * t));
        case Interp::Back:    { const f64 s = back; return t * t * ((s + 1.0) * t - s); }
        case Interp::Bounce:  return 1.0 - bounce_out(1.0 - t);
        case Interp::Elastic: return 1.0 - elastic_out(1.0 - t, d, amp, period);
        default:              return t;
    }
}

f64 ease_out(Interp ip, f64 t, f64 d, f32 back, f32 amp, f32 period) {
    switch (ip) {
        case Interp::Sine:    return std::sin(t * kPi * 0.5);
        case Interp::Quad:    return pow_out(t, 2.0);
        case Interp::Cubic:   return pow_out(t, 3.0);
        case Interp::Quart:   return pow_out(t, 4.0);
        case Interp::Quint:   return pow_out(t, 5.0);
        case Interp::Expo:    return t >= 1.0 ? 1.0 : 1.0 - std::pow(2.0, -10.0 * t);
        case Interp::Circ:    return std::sqrt(std::max(0.0, 1.0 - (t - 1.0) * (t - 1.0)));
        case Interp::Back:    { const f64 s = back; const f64 u = t - 1.0; return 1.0 + u * u * ((s + 1.0) * u + s); }
        case Interp::Bounce:  return bounce_out(t);
        case Interp::Elastic: return elastic_out(t, d, amp, period);
        default:              return t;
    }
}

f64 ease_inout(Interp ip, f64 t, f64 d, f32 back, f32 amp, f32 period) {
    switch (ip) {
        case Interp::Sine:    return -(std::cos(kPi * t) - 1.0) * 0.5;
        case Interp::Quad:    return pow_inout(t, 2.0);
        case Interp::Cubic:   return pow_inout(t, 3.0);
        case Interp::Quart:   return pow_inout(t, 4.0);
        case Interp::Quint:   return pow_inout(t, 5.0);
        case Interp::Expo:
            if (t <= 0.0) return 0.0;
            if (t >= 1.0) return 1.0;
            return t < 0.5 ? std::pow(2.0, 20.0 * t - 10.0) * 0.5 : (2.0 - std::pow(2.0, -20.0 * t + 10.0)) * 0.5;
        case Interp::Circ:
            return t < 0.5 ? (1.0 - std::sqrt(std::max(0.0, 1.0 - 4.0 * t * t))) * 0.5
                           : (std::sqrt(std::max(0.0, 1.0 - std::pow(-2.0 * t + 2.0, 2.0))) + 1.0) * 0.5;
        case Interp::Back: {
            const f64 c = static_cast<f64>(back) * 1.525;
            return t < 0.5 ? (std::pow(2.0 * t, 2.0) * ((c + 1.0) * 2.0 * t - c)) * 0.5
                           : (std::pow(2.0 * t - 2.0, 2.0) * ((c + 1.0) * (t * 2.0 - 2.0) + c) + 2.0) * 0.5;
        }
        case Interp::Bounce:
            return t < 0.5 ? (1.0 - bounce_out(1.0 - 2.0 * t)) * 0.5 : (1.0 + bounce_out(2.0 * t - 1.0)) * 0.5;
        case Interp::Elastic:
            return t < 0.5 ? ease_in(ip, 2.0 * t, d, back, amp, period) * 0.5
                           : 0.5 + ease_out(ip, 2.0 * t - 1.0, d, back, amp, period) * 0.5;
        default: return t;
    }
}

// Blender "Auto" easing: transition types ease IN, dynamic types (Back/Bounce/Elastic) ease OUT.
Easing resolve_auto(Interp ip, Easing e) {
    if (e != Easing::Auto) return e;
    return (ip == Interp::Back || ip == Interp::Bounce || ip == Interp::Elastic) ? Easing::Out : Easing::In;
}

// ------------------------------------------------------------------------------- Bezier ----------
struct Cubic2 { f64 p0x, p1x, p2x, p3x, p0y, p1y, p2y, p3y; };

Cubic2 corrected_span(const Keyframe& a, const Keyframe& b) {
    f64 p1x = a.handle_right.x, p1y = a.handle_right.y;
    f64 p2x = b.handle_left.x, p2y = b.handle_left.y;
    const f64 p0x = a.co.x, p0y = a.co.y, p3x = b.co.x, p3y = b.co.y;

    // Handles may never point backwards in time...
    p1x = std::max(p1x, p0x);
    p2x = std::min(p2x, p3x);
    // ...and together may not be longer than the span (Blender: BKE_fcurve_correct_bezpart).
    const f64 len = p3x - p0x;
    const f64 la = p1x - p0x, lb = p3x - p2x;
    if (la + lb > len && la + lb > 0.0) {
        const f64 f = len / (la + lb);
        p1x = p0x + f * (p1x - p0x);
        p1y = p0y + f * (p1y - p0y);
        p2x = p3x + f * (p2x - p3x);
        p2y = p3y + f * (p2y - p3y);
    }
    return {p0x, p1x, p2x, p3x, p0y, p1y, p2y, p3y};
}

inline f64 cubic(f64 a, f64 b, f64 c, f64 d, f64 u) {
    const f64 v = 1.0 - u;
    return v * v * v * a + 3.0 * v * v * u * b + 3.0 * v * u * u * c + u * u * u * d;
}
inline f64 cubic_d(f64 a, f64 b, f64 c, f64 d, f64 u) {
    const f64 v = 1.0 - u;
    return 3.0 * (v * v * (b - a) + 2.0 * v * u * (c - b) + u * u * (d - c));
}

// ----------------------------------------------------------------------------- Noise ------------
f64 hash01(i64 n) {
    u64 x = static_cast<u64>(n) * 0x9E3779B97F4A7C15ull;
    x ^= x >> 29; x *= 0xBF58476D1CE4E5B9ull; x ^= x >> 32;
    return static_cast<f64>(x & 0xFFFFFFull) / static_cast<f64>(0x1000000);
}
f64 value_noise(f64 x) {
    const f64 fl = std::floor(x);
    const f64 f = x - fl;
    const f64 s = f * f * (3.0 - 2.0 * f);
    const i64 i = static_cast<i64>(fl);
    return hash01(i) + (hash01(i + 1) - hash01(i)) * s;
}

bool mod_active(const FModifier& m, Frame t) {
    if (m.mute) return false;
    if (m.use_range && (t < m.range_start || t > m.range_end)) return false;
    return true;
}

// Cycles: remap the time into the key range. Returns the offset to add for RepeatOffset.
Frame apply_cycles(const FCurve& c, const FModifier& m, Frame t, f64& value_offset) {
    value_offset = 0.0;
    if (c.keys.size() < 2) return t;
    const f64 x0 = c.keys.front().co.x, x1 = c.keys.back().co.x;
    const f64 L = x1 - x0;
    if (L <= 1e-9) return t;
    const bool is_before = t < x0;
    const bool is_after = t > x1;
    if (!is_before && !is_after) return t;
    const FModifier::CycleMode mode = is_before ? m.before : m.after;
    const i32 limit = is_before ? m.cycles_before : m.cycles_after;
    f64 n = std::floor((t - x0) / L); // negative before the range
    bool held = false;
    if (limit > 0) {
        const f64 away = is_before ? -n : n;
        if (away > static_cast<f64>(limit)) { n = is_before ? -static_cast<f64>(limit) : static_cast<f64>(limit); held = true; }
    }
    f64 tp = held ? (is_before ? x0 : x1) : t - n * L;
    if (!held && mode == FModifier::CycleMode::Mirror && (static_cast<i64>(std::llround(n)) & 1)) tp = x1 - (tp - x0);
    if (mode == FModifier::CycleMode::RepeatOffset) {
        const f64 y0 = c.keys.front().co.y, y1 = c.keys.back().co.y;
        value_offset = n * (y1 - y0);
    }
    return tp;
}

} // namespace

// ============================================================================ public easing / bezier
f64 ease_value(Interp ip, Easing easing, f64 t, f64 duration, f32 back, f32 amplitude, f32 period) noexcept {
    t = std::clamp(t, 0.0, 1.0);
    switch (resolve_auto(ip, easing)) {
        case Easing::In:    return ease_in(ip, t, duration, back, amplitude, period);
        case Easing::Out:   return ease_out(ip, t, duration, back, amplitude, period);
        default:            return ease_inout(ip, t, duration, back, amplitude, period);
    }
}

f64 bezier_eval(const Keyframe& k0, const Keyframe& k1, f64 t) noexcept {
    const Cubic2 c = corrected_span(k0, k1);
    if (t <= c.p0x) return c.p0y;
    if (t >= c.p3x) return c.p3y;
    // Solve x(u) = t. x is monotonic after correction: Newton with bisection safeguard (|dx| < 1e-9 frames).
    f64 lo = 0.0, hi = 1.0;
    f64 u = (t - c.p0x) / std::max(c.p3x - c.p0x, 1e-12);
    for (int it = 0; it < 32; ++it) {
        const f64 x = cubic(c.p0x, c.p1x, c.p2x, c.p3x, u) - t;
        if (std::abs(x) < 1e-9) break;
        if (x > 0.0) hi = u; else lo = u;
        const f64 dx = cubic_d(c.p0x, c.p1x, c.p2x, c.p3x, u);
        f64 next = std::abs(dx) > 1e-12 ? u - x / dx : 0.5 * (lo + hi);
        if (next <= lo || next >= hi) next = 0.5 * (lo + hi);
        u = next;
    }
    return cubic(c.p0y, c.p1y, c.p2y, c.p3y, u);
}

// ====================================================================================== FCurve ====
i32 FCurve::find_key(Frame frame) const noexcept {
    for (usize i = 0; i < keys.size(); ++i)
        if (std::abs(static_cast<f64>(keys[i].co.x) - frame) <= static_cast<f64>(kSameFrameEps)) return static_cast<i32>(i);
    return -1;
}

void FCurve::sort_keys() {
    std::stable_sort(keys.begin(), keys.end(), [](const Keyframe& a, const Keyframe& b) { return a.co.x < b.co.x; });
}

i32 FCurve::insert(Frame frame, f32 value, Interp interp, HandleType handles) {
    const f32 fx = static_cast<f32>(frame);
    i32 idx = find_key(frame);
    if (idx >= 0) {
        Keyframe& k = keys[static_cast<usize>(idx)];
        const f32 dv = value - k.co.y;
        k.co.y = value;
        k.handle_left.y += dv; // free / aligned handles travel with the key; auto ones are rebuilt below
        k.handle_right.y += dv;
        recalc_handles();
        return idx;
    }
    Keyframe k;
    k.co = {fx, value};
    k.handle_left = {fx - 1.0f, value};
    k.handle_right = {fx + 1.0f, value};
    k.h_left = k.h_right = handles;
    k.interp = interp;
    auto it = std::upper_bound(keys.begin(), keys.end(), k, [](const Keyframe& a, const Keyframe& b) { return a.co.x < b.co.x; });
    idx = static_cast<i32>(it - keys.begin());
    keys.insert(it, k);
    recalc_handles();
    return idx;
}

bool FCurve::remove_key(i32 index) {
    if (index < 0 || static_cast<usize>(index) >= keys.size()) return false;
    keys.erase(keys.begin() + index);
    recalc_handles();
    return true;
}

std::pair<Frame, Frame> FCurve::frame_range() const noexcept {
    if (keys.empty()) return {0.0, 0.0};
    return {static_cast<Frame>(keys.front().co.x), static_cast<Frame>(keys.back().co.x)};
}

void FCurve::recalc_handles() noexcept {
    const usize n = keys.size();
    if (n == 0) return;
    for (usize i = 0; i < n; ++i) {
        Keyframe& k = keys[i];
        const bool auto_l = k.h_left == HandleType::Auto || k.h_left == HandleType::AutoClamped;
        const bool auto_r = k.h_right == HandleType::Auto || k.h_right == HandleType::AutoClamped;
        const bool vec_l = k.h_left == HandleType::Vector;
        const bool vec_r = k.h_right == HandleType::Vector;
        if (!(auto_l || auto_r || vec_l || vec_r)) continue;

        const f64 p2x = k.co.x, p2y = k.co.y;
        // Neighbours; the first / last key gets a mirrored phantom neighbour like Blender.
        f64 p1x, p1y, p3x, p3y;
        if (n == 1) { p1x = p2x - 1.0; p1y = p2y; p3x = p2x + 1.0; p3y = p2y; }
        else if (i == 0) { p3x = keys[1].co.x; p3y = keys[1].co.y; p1x = 2.0 * p2x - p3x; p1y = 2.0 * p2y - p3y; }
        else if (i == n - 1) { p1x = keys[i - 1].co.x; p1y = keys[i - 1].co.y; p3x = 2.0 * p2x - p1x; p3y = 2.0 * p2y - p1y; }
        else { p1x = keys[i - 1].co.x; p1y = keys[i - 1].co.y; p3x = keys[i + 1].co.x; p3y = keys[i + 1].co.y; }

        // Vector handles point a third of the way to the neighbour.
        if (vec_l) { k.handle_left = {static_cast<f32>(p2x + (p1x - p2x) / 3.0), static_cast<f32>(p2y + (p1y - p2y) / 3.0)}; }
        if (vec_r) { k.handle_right = {static_cast<f32>(p2x + (p3x - p2x) / 3.0), static_cast<f32>(p2y + (p3y - p2y) / 3.0)}; }
        if (!(auto_l || auto_r)) continue;

        // Blender BKE_nurb_handle_calc, F-Curve variant: lengths along X only.
        const f64 dax = p2x - p1x, day = p2y - p1y;
        const f64 dbx = p3x - p2x, dby = p3y - p2y;
        f64 len_a = dax, len_b = dbx;
        if (std::abs(len_a) < 1e-9) len_a = 1.0;
        if (std::abs(len_b) < 1e-9) len_b = 1.0;
        const f64 tx = dax / len_a + dbx / len_b;
        const f64 ty = day / len_a + dby / len_b;
        const f64 len = tx * 2.5614;
        f64 hlx = p2x - 1.0 / 3.0, hly = p2y, hrx = p2x + 1.0 / 3.0, hry = p2y;
        if (std::abs(len) > 1e-12) {
            const f64 la = len_a / len, lb = len_b / len;
            hlx = p2x - tx * la; hly = p2y - ty * la;
            hrx = p2x + tx * lb; hry = p2y + ty * lb;
        }

        const bool clamped = (k.h_left == HandleType::AutoClamped) || (k.h_right == HandleType::AutoClamped);
        if (clamped && n > 1) {
            const f64 ydiff1 = p1y - p2y, ydiff2 = p3y - p2y;
            if ((ydiff1 <= 0.0 && ydiff2 <= 0.0) || (ydiff1 >= 0.0 && ydiff2 >= 0.0)) {
                hly = hry = p2y; // local extremum (or flat): flat handles, no overshoot
            } else {
                // Handles must not go beyond the neighbours' values.
                if (ydiff1 <= 0.0) { if (p1y > hly) { hly = p1y; hry = p2y + (p2y - hly); } }
                else               { if (p1y < hly) { hly = p1y; hry = p2y + (p2y - hly); } }
                if (ydiff2 <= 0.0) { if (p3y > hry) { hry = p3y; hly = p2y - (hry - p2y); } }
                else               { if (p3y < hry) { hry = p3y; hly = p2y - (hry - p2y); } }
            }
        }
        // Blender: first / last auto key gets flat handles (automatic ease in/out) with constant extrapolation.
        if (extrap == Extrapolation::Constant && (i == 0 || i == n - 1)) { hly = hry = p2y; }
        if (auto_l) k.handle_left = {static_cast<f32>(hlx), static_cast<f32>(hly)};
        if (auto_r) k.handle_right = {static_cast<f32>(hrx), static_cast<f32>(hry)};
    }
}

f32 FCurve::eval(Frame t) const noexcept {
    if (keys.empty()) return 0.0f;

    // Pre-pass: modifiers that remap time.
    f64 value_offset = 0.0;
    f64 tt = t;
    for (const FModifier& m : modifiers) {
        if (!mod_active(m, t)) continue;
        if (m.kind == FModifier::Kind::Cycles) {
            f64 off = 0.0;
            tt = apply_cycles(*this, m, tt, off);
            value_offset += off;
        } else if (m.kind == FModifier::Kind::Stepped && m.step > 1e-6f) {
            tt = std::floor((tt - static_cast<f64>(m.step_offset)) / static_cast<f64>(m.step)) * static_cast<f64>(m.step) + static_cast<f64>(m.step_offset);
        }
    }

    f64 v;
    const Keyframe& first = keys.front();
    const Keyframe& last = keys.back();
    if (tt <= first.co.x) {
        v = first.co.y;
        if (extrap == Extrapolation::Linear && keys.size() >= 1) {
            f64 dx, dy;
            if (first.interp == Interp::Bezier) { dx = first.co.x - first.handle_left.x; dy = first.co.y - first.handle_left.y; }
            else if (keys.size() > 1) { dx = keys[1].co.x - first.co.x; dy = keys[1].co.y - first.co.y; }
            else { dx = 0.0; dy = 0.0; }
            if (std::abs(dx) > 1e-9) v = first.co.y - (dy / dx) * (first.co.x - tt);
        }
    } else if (tt >= last.co.x) {
        v = last.co.y;
        if (extrap == Extrapolation::Linear) {
            f64 dx = 0.0, dy = 0.0;
            if (last.interp == Interp::Bezier) { dx = last.handle_right.x - last.co.x; dy = last.handle_right.y - last.co.y; }
            else if (keys.size() > 1) { const Keyframe& pv = keys[keys.size() - 2]; dx = last.co.x - pv.co.x; dy = last.co.y - pv.co.y; }
            if (std::abs(dx) > 1e-9) v = last.co.y + (dy / dx) * (tt - last.co.x);
        }
    } else {
        // Binary search: first key with co.x > tt.
        usize lo = 0, hi = keys.size();
        while (lo < hi) {
            const usize mid = (lo + hi) / 2;
            if (static_cast<f64>(keys[mid].co.x) <= tt) lo = mid + 1; else hi = mid;
        }
        const Keyframe& a = keys[lo - 1];
        const Keyframe& b = keys[lo];
        const f64 span = static_cast<f64>(b.co.x) - static_cast<f64>(a.co.x);
        switch (a.interp) {
            case Interp::Constant: v = a.co.y; break;
            case Interp::Linear: {
                const f64 u = (tt - a.co.x) / std::max(span, 1e-12);
                v = a.co.y + (static_cast<f64>(b.co.y) - a.co.y) * u;
                break;
            }
            case Interp::Bezier: v = bezier_eval(a, b, tt); break;
            default: {
                const f64 u = (tt - a.co.x) / std::max(span, 1e-12);
                const f64 e = ease_value(a.interp, a.easing, u, span, a.back, a.amplitude, a.period);
                v = a.co.y + (static_cast<f64>(b.co.y) - a.co.y) * e;
                break;
            }
        }
    }
    v += value_offset;

    // Post-pass: modifiers that change the value. Applied in list order, blended by influence.
    for (const FModifier& m : modifiers) {
        if (!mod_active(m, t)) continue;
        f64 nv = v;
        switch (m.kind) {
            case FModifier::Kind::Noise: {
                f64 amp = 1.0, freq = 1.0, sum = 0.0, norm = 0.0;
                const i32 octaves = std::max(0, m.depth) + 1;
                for (i32 o = 0; o < octaves; ++o) {
                    sum += (value_noise((t - m.offset) / std::max(static_cast<f64>(m.scale), 1e-6) * freq + m.phase + 17.0 * o) - 0.5) * amp;
                    norm += amp; amp *= 0.5; freq *= 2.0;
                }
                nv = v + (sum / std::max(norm, 1e-9)) * static_cast<f64>(m.strength);
                break;
            }
            case FModifier::Kind::Generator: {
                f64 poly = 0.0, pw = 1.0;
                for (f32 c : m.coeffs) { poly += static_cast<f64>(c) * pw; pw *= t; }
                nv = m.additive ? v + poly : poly;
                break;
            }
            case FModifier::Kind::Limits: {
                if (m.use_limits & 4) nv = std::max(nv, static_cast<f64>(m.min_y));
                if (m.use_limits & 8) nv = std::min(nv, static_cast<f64>(m.max_y));
                break;
            }
            default: break; // Cycles / Stepped acted on time
        }
        v = v + (nv - v) * static_cast<f64>(std::clamp(m.influence, 0.0f, 1.0f));
    }
    return static_cast<f32>(v);
}

// ====================================================================================== Action ====
std::pair<Frame, Frame> Action::frame_range() const noexcept {
    bool any = false;
    Frame lo = 0.0, hi = 0.0;
    for (const FCurve& c : curves) {
        if (c.keys.empty()) continue;
        const auto [a, b] = c.frame_range();
        if (!any) { lo = a; hi = b; any = true; }
        else { lo = std::min(lo, a); hi = std::max(hi, b); }
    }
    return {lo, hi};
}

FCurve* Action::find(u32 prop_id, u8 array_index) noexcept {
    for (FCurve& c : curves) if (c.prop_id == prop_id && c.array_index == array_index) return &c;
    return nullptr;
}
const FCurve* Action::find(u32 prop_id, u8 array_index) const noexcept {
    for (const FCurve& c : curves) if (c.prop_id == prop_id && c.array_index == array_index) return &c;
    return nullptr;
}

} // namespace nova::anim
