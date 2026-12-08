#include "ui_sdf_icons.hpp"

#include <algorithm>
#include <cmath>
#include <thread>
#include <vector>

namespace nova::renderer::detail {

namespace {

using math::Vec2;

[[nodiscard]] inline f32 len2(Vec2 v) noexcept { return std::sqrt(v.x * v.x + v.y * v.y); }
[[nodiscard]] inline f32 dot2(Vec2 a, Vec2 b) noexcept { return a.x * b.x + a.y * b.y; }

[[nodiscard]] inline f32 sd_circle(Vec2 p, Vec2 c, f32 r) noexcept {
    return len2({p.x - c.x, p.y - c.y}) - r;
}

[[nodiscard]] inline f32 sd_ring(Vec2 p, Vec2 c, f32 r, f32 half_w) noexcept {
    return std::abs(len2({p.x - c.x, p.y - c.y}) - r) - half_w;
}

[[nodiscard]] inline f32 sd_segment(Vec2 p, Vec2 a, Vec2 b, f32 half_w) noexcept {
    const Vec2 pa{p.x - a.x, p.y - a.y};
    const Vec2 ba{b.x - a.x, b.y - a.y};
    const f32 denom = std::max(dot2(ba, ba), 1e-8f);
    const f32 h = std::clamp(dot2(pa, ba) / denom, 0.0f, 1.0f);
    return len2({pa.x - ba.x * h, pa.y - ba.y * h}) - half_w;
}

[[nodiscard]] inline f32 sd_round_box(Vec2 p, Vec2 c, Vec2 b, f32 r) noexcept {
    const Vec2 q{std::abs(p.x - c.x) - b.x + r, std::abs(p.y - c.y) - b.y + r};
    const f32 out = len2({std::max(q.x, 0.0f), std::max(q.y, 0.0f)});
    const f32 in  = std::min(std::max(q.x, q.y), 0.0f);
    return out + in - r;
}

[[nodiscard]] inline f32 sd_round_box_outline(Vec2 p, Vec2 c, Vec2 b, f32 r, f32 half_w) noexcept {
    return std::abs(sd_round_box(p, c, b, r)) - half_w;
}

[[nodiscard]] inline f32 sd_triangle(Vec2 p, Vec2 p0, Vec2 p1, Vec2 p2) noexcept {
    const Vec2 e0{p1.x - p0.x, p1.y - p0.y};
    const Vec2 e1{p2.x - p1.x, p2.y - p1.y};
    const Vec2 e2{p0.x - p2.x, p0.y - p2.y};
    const Vec2 v0{p.x - p0.x, p.y - p0.y};
    const Vec2 v1{p.x - p1.x, p.y - p1.y};
    const Vec2 v2{p.x - p2.x, p.y - p2.y};

    auto edge_vec = [](Vec2 v, Vec2 e) -> Vec2 {
        const f32 t = std::clamp(dot2(v, e) / std::max(dot2(e, e), 1e-8f), 0.0f, 1.0f);
        return {v.x - e.x * t, v.y - e.y * t};
    };
    const Vec2 pq0 = edge_vec(v0, e0);
    const Vec2 pq1 = edge_vec(v1, e1);
    const Vec2 pq2 = edge_vec(v2, e2);

    const f32 s = (e0.x * e2.y - e0.y * e2.x) >= 0.0f ? 1.0f : -1.0f;
    const f32 d0 = dot2(pq0, pq0);
    const f32 d1 = dot2(pq1, pq1);
    const f32 d2 = dot2(pq2, pq2);
    const f32 c0 = s * (v0.x * e0.y - v0.y * e0.x);
    const f32 c1 = s * (v1.x * e1.y - v1.y * e1.x);
    const f32 c2 = s * (v2.x * e2.y - v2.y * e2.x);

    const f32 dist = std::sqrt(std::min({d0, d1, d2}));
    const f32 inside = std::min({c0, c1, c2});
    return (inside >= 0.0f) ? -dist : dist;
}

[[nodiscard]] inline f32 sd_arc(Vec2 p, Vec2 c, f32 r, f32 a_start, f32 a_end, f32 half_w) noexcept {
    // Arc from a_start to a_end (radians, a_end > a_start)
    const Vec2 q{p.x - c.x, p.y - c.y};
    const f32 mid = 0.5f * (a_start + a_end);
    const f32 half_span = 0.5f * (a_end - a_start);
    const f32 cm = std::cos(-mid), sm = std::sin(-mid);
    Vec2 rot{q.x * cm - q.y * sm, std::abs(q.x * sm + q.y * cm)};
    const Vec2 sc{std::cos(half_span), std::sin(half_span)};
    if (sc.y * rot.x > sc.x * rot.y) {
        return std::abs(len2(rot) - r) - half_w;
    }
    return len2({rot.x - sc.x * r, rot.y - sc.y * r}) - half_w;
}

[[nodiscard]] inline f32 op_u(f32 a, f32 b) noexcept { return std::min(a, b); }
[[nodiscard]] inline f32 op_sub(f32 a, f32 b) noexcept { return std::max(a, -b); }

// Point at (u along `axis`, v across it) for icons drawn on a diagonal.
[[nodiscard]] inline Vec2 on_axis(Vec2 axis, f32 u, f32 v) noexcept {
    return {axis.x * u - axis.y * v, axis.y * u + axis.x * v};
}

// Evaluates signed distance for each NOVA Studio icon in normalized [-1, +1]^2 (y down), as designed.
// Centring is not done here: bake_sdf_icon_atlas measures each icon's ink and centres it in its cell.
[[nodiscard]] f32 eval_icon_sdf(UiIcon id, Vec2 p) noexcept {
    constexpr f32 t = 0.078f; // uniform half-stroke width (~1.25 px at 14 px) for every outline icon
    f32 d = 10.0f;

    switch (id) {
    case UiIcon::Move: {
        d = op_u(sd_segment(p, {-0.62f, 0.0f}, {0.62f, 0.0f}, t),
                 sd_segment(p, {0.0f, -0.62f}, {0.0f, 0.62f}, t));
        d = op_u(d, sd_triangle(p, { 0.84f,  0.00f}, { 0.52f, -0.22f}, { 0.52f,  0.22f}));
        d = op_u(d, sd_triangle(p, {-0.84f,  0.00f}, {-0.52f,  0.22f}, {-0.52f, -0.22f}));
        d = op_u(d, sd_triangle(p, { 0.00f, -0.84f}, { 0.22f, -0.52f}, {-0.22f, -0.52f}));
        d = op_u(d, sd_triangle(p, { 0.00f,  0.84f}, {-0.22f,  0.52f}, { 0.22f,  0.52f}));
        break;
    }
    case UiIcon::Rotate:
    case UiIcon::Reset: {
        // Circular arrow: 315 degree arc ending in an open corner arrow (Reset is the mirror image).
        const Vec2 q{id == UiIcon::Reset ? -p.x : p.x, p.y};
        d = sd_arc(q, {0.0f, 0.0f}, 0.62f, 0.0f, 5.50f, t);
        const Vec2 tail{0.62f * std::cos(5.50f), 0.62f * std::sin(5.50f)};
        const Vec2 corner{0.62f, -0.30f};
        d = op_u(d, sd_segment(q, tail, corner, t));
        d = op_u(d, sd_segment(q, corner, {0.62f, -0.70f}, t));
        d = op_u(d, sd_segment(q, corner, {0.22f, -0.30f}, t));
        break;
    }
    case UiIcon::Scale: {
        d = sd_round_box_outline(p, {0.0f, 0.0f}, {0.62f, 0.62f}, 0.10f, t);
        d = op_u(d, sd_segment(p, {-0.38f, 0.38f}, {0.38f, -0.38f}, t));
        d = op_u(d, sd_round_box(p, {0.58f, -0.58f}, {0.20f, 0.20f}, 0.04f));
        d = op_u(d, sd_round_box(p, {-0.58f, 0.58f}, {0.16f, 0.16f}, 0.04f));
        break;
    }
    case UiIcon::Camera: {
        d = sd_round_box_outline(p, {-0.14f, 0.04f}, {0.56f, 0.42f}, 0.12f, t);
        d = op_u(d, sd_ring(p, {-0.14f, 0.04f}, 0.18f, t));
        d = op_u(d, sd_segment(p, {0.42f, -0.14f}, {0.78f, -0.34f}, t));
        d = op_u(d, sd_segment(p, {0.78f, -0.34f}, {0.78f,  0.42f}, t));
        d = op_u(d, sd_segment(p, {0.78f,  0.42f}, {0.42f,  0.22f}, t));
        break;
    }
    case UiIcon::Sun: {
        d = sd_ring(p, {0.0f, 0.0f}, 0.30f, t);
        for (int i = 0; i < 8; ++i) {
            const f32 a = static_cast<f32>(i) * (math::kPi * 0.25f);
            const f32 ca = std::cos(a), sa = std::sin(a);
            d = op_u(d, sd_segment(p, {ca * 0.54f, sa * 0.54f}, {ca * 0.78f, sa * 0.78f}, t));
        }
        break;
    }
    case UiIcon::Cube: {
        const Vec2 top{0.0f, -0.78f}, bot{0.0f, 0.78f};
        const Vec2 ul{-0.68f, -0.38f}, ur{0.68f, -0.38f};
        const Vec2 ll{-0.68f,  0.38f}, lr{0.68f,  0.38f};
        const Vec2 mid{0.0f, 0.02f};
        d = op_u(sd_segment(p, top, ur, t), sd_segment(p, ur, lr, t));
        d = op_u(d, sd_segment(p, lr, bot, t));
        d = op_u(d, sd_segment(p, bot, ll, t));
        d = op_u(d, sd_segment(p, ll, ul, t));
        d = op_u(d, sd_segment(p, ul, top, t));
        d = op_u(d, sd_segment(p, ul, mid, t));
        d = op_u(d, sd_segment(p, ur, mid, t));
        d = op_u(d, sd_segment(p, mid, bot, t));
        break;
    }
    case UiIcon::Render: {
        // Camera aperture: ring + six blades.
        d = sd_ring(p, {0.0f, 0.0f}, 0.68f, t);
        constexpr f32 s = 0.068f;
        constexpr f32 blades[6][4] = {{2.31f, -4.0f, 8.05f, 5.94f},   {-2.31f, -4.0f, 9.17f, -4.0f},
                                      {-4.62f, 0.0f, 1.12f, -9.94f},  {-2.31f, 4.0f, -8.05f, -5.94f},
                                      {2.31f, 4.0f, -9.17f, 4.0f},    {4.62f, 0.0f, -1.12f, 9.94f}};
        for (const auto& b : blades) d = op_u(d, sd_segment(p, {b[0] * s, b[1] * s}, {b[2] * s, b[3] * s}, t));
        d = std::max(d, len2(p) - 0.68f - t); // blade ends stay inside the ring
        break;
    }
    case UiIcon::Physics: {
        // Stylized atom / orbits + nucleus
        d = sd_circle(p, {0.0f, 0.0f}, 0.18f);
        auto sd_ellipse_ring = [&](Vec2 q, f32 ang) {
            const f32 c = std::cos(ang), s = std::sin(ang);
            Vec2 r{q.x * c - q.y * s, (q.x * s + q.y * c) * 2.15f};
            return std::abs(len2(r) - 0.74f) / 1.55f - t;
        };
        d = op_u(d, sd_ellipse_ring(p,  0.55f));
        d = op_u(d, sd_ellipse_ring(p, -0.55f));
        break;
    }
    case UiIcon::Eye:
    case UiIcon::EyeOff: {
        // Almond eye contour from two intersecting arcs
        const f32 c1 = len2({p.x, p.y - 0.56f}) - 0.92f;
        const f32 c2 = len2({p.x, p.y + 0.56f}) - 0.92f;
        const f32 eye_shape = std::max(c1, c2);
        d = std::abs(eye_shape) - t;
        d = op_u(d, sd_circle(p, {0.0f, 0.0f}, 0.22f));
        if (id == UiIcon::EyeOff) {
            d = op_u(d, sd_segment(p, {-0.72f, 0.64f}, {0.72f, -0.64f}, t));
        }
        break;
    }
    case UiIcon::Lock: {
        d = sd_round_box_outline(p, {0.0f, 0.26f}, {0.54f, 0.44f}, 0.12f, t);
        d = op_u(d, sd_arc(p, {0.0f, -0.18f}, 0.34f, -math::kPi, 0.0f, t));
        d = op_u(d, sd_segment(p, {-0.34f, -0.18f}, {-0.34f, -0.08f}, t));
        d = op_u(d, sd_segment(p, { 0.34f, -0.18f}, { 0.34f, -0.08f}, t));
        d = op_u(d, sd_circle(p, {0.0f, 0.26f}, 0.11f));
        break;
    }
    case UiIcon::Play: {
        d = sd_triangle(p, {-0.46f, -0.66f}, {0.68f, 0.0f}, {-0.46f, 0.66f}) - 0.04f;
        break;
    }
    case UiIcon::Close: {
        d = op_u(sd_segment(p, {-0.54f, -0.54f}, {0.54f, 0.54f}, t),
                 sd_segment(p, { 0.54f, -0.54f}, {-0.54f, 0.54f}, t));
        break;
    }
    case UiIcon::ChevronDown: {
        d = op_u(sd_segment(p, {-0.52f, -0.22f}, {0.0f, 0.32f}, t),
                 sd_segment(p, { 0.0f,   0.32f}, {0.52f, -0.22f}, t));
        break;
    }
    case UiIcon::ChevronRight: {
        d = op_u(sd_segment(p, {-0.22f, -0.52f}, {0.32f, 0.0f}, t),
                 sd_segment(p, { 0.32f,  0.0f}, {-0.22f, 0.52f}, t));
        break;
    }
    case UiIcon::Grid: {
        d = sd_round_box_outline(p, {0.0f, 0.0f}, {0.68f, 0.68f}, 0.08f, t);
        d = op_u(d, sd_segment(p, {0.0f, -0.68f}, {0.0f, 0.68f}, t));
        d = op_u(d, sd_segment(p, {-0.68f, 0.0f}, {0.68f, 0.0f}, t));
        break;
    }
    case UiIcon::Layers: {
        d = op_u(sd_segment(p, {0.0f, -0.68f}, {0.72f, -0.22f}, t),
                 sd_segment(p, {0.72f, -0.22f}, {0.0f, 0.22f}, t));
        d = op_u(d, sd_segment(p, {0.0f, 0.22f}, {-0.72f, -0.22f}, t));
        d = op_u(d, sd_segment(p, {-0.72f, -0.22f}, {0.0f, -0.68f}, t));
        d = op_u(d, sd_segment(p, {-0.72f, 0.22f}, {0.0f, 0.66f}, t));
        d = op_u(d, sd_segment(p, { 0.0f,  0.66f}, {0.72f, 0.22f}, t));
        break;
    }
    case UiIcon::Plus: {
        d = op_u(sd_segment(p, {-0.62f, 0.0f}, {0.62f, 0.0f}, t),
                 sd_segment(p, {0.0f, -0.62f}, {0.0f, 0.62f}, t));
        break;
    }
    case UiIcon::Focus: {
        d = sd_ring(p, {0.0f, 0.0f}, 0.42f, t);
        d = op_u(d, sd_segment(p, {-0.80f, 0.0f}, {-0.44f, 0.0f}, t));
        d = op_u(d, sd_segment(p, { 0.44f, 0.0f}, { 0.80f, 0.0f}, t));
        d = op_u(d, sd_segment(p, {0.0f, -0.80f}, {0.0f, -0.44f}, t));
        d = op_u(d, sd_segment(p, {0.0f,  0.44f}, {0.0f,  0.80f}, t));
        break;
    }
    case UiIcon::Folder:
    case UiIcon::FolderPlus: {
        const f32 body = sd_round_box(p, {0.0f, 0.14f}, {0.74f, 0.52f}, 0.12f);
        const f32 tab  = sd_round_box(p, {-0.34f, -0.42f}, {0.36f, 0.18f}, 0.08f);
        d = std::abs(op_u(body, tab)) - t;
        if (id == UiIcon::FolderPlus) {
            d = op_u(d, sd_segment(p, {-0.26f, 0.16f}, {0.26f, 0.16f}, t));
            d = op_u(d, sd_segment(p, {0.0f, -0.10f}, {0.0f, 0.42f}, t));
        }
        break;
    }
    case UiIcon::Import: {
        d = sd_segment(p, {0.0f, -0.72f}, {0.0f, 0.30f}, t);
        d = op_u(d, sd_segment(p, {-0.36f, -0.06f}, {0.0f, 0.32f}, t));
        d = op_u(d, sd_segment(p, { 0.36f, -0.06f}, {0.0f, 0.32f}, t));
        d = op_u(d, sd_segment(p, {-0.68f, 0.38f}, {-0.68f, 0.68f}, t));
        d = op_u(d, sd_segment(p, {-0.68f, 0.68f}, { 0.68f, 0.68f}, t));
        d = op_u(d, sd_segment(p, { 0.68f, 0.38f}, { 0.68f, 0.68f}, t));
        break;
    }
    case UiIcon::Back: {
        d = sd_segment(p, {0.64f, 0.0f}, {-0.54f, 0.0f}, t);
        d = op_u(d, sd_segment(p, {-0.10f, -0.46f}, {-0.58f, 0.0f}, t));
        d = op_u(d, sd_segment(p, {-0.10f,  0.46f}, {-0.58f, 0.0f}, t));
        break;
    }
    case UiIcon::Forward: {
        d = sd_segment(p, {-0.64f, 0.0f}, {0.54f, 0.0f}, t);
        d = op_u(d, sd_segment(p, {0.10f, -0.46f}, {0.58f, 0.0f}, t));
        d = op_u(d, sd_segment(p, {0.10f,  0.46f}, {0.58f, 0.0f}, t));
        break;
    }
    case UiIcon::Search: {
        d = sd_ring(p, {-0.14f, -0.14f}, 0.44f, t);
        d = op_u(d, sd_segment(p, {0.19f, 0.19f}, {0.70f, 0.70f}, t));
        break;
    }
    case UiIcon::GridView: {
        d = sd_round_box_outline(p, {-0.38f, -0.38f}, {0.26f, 0.26f}, 0.06f, t);
        d = op_u(d, sd_round_box_outline(p, { 0.38f, -0.38f}, {0.26f, 0.26f}, 0.06f, t));
        d = op_u(d, sd_round_box_outline(p, {-0.38f,  0.38f}, {0.26f, 0.26f}, 0.06f, t));
        d = op_u(d, sd_round_box_outline(p, { 0.38f,  0.38f}, {0.26f, 0.26f}, 0.06f, t));
        break;
    }
    case UiIcon::ListView: {
        for (int k = -1; k <= 1; ++k) {
            const f32 ly = static_cast<f32>(k) * 0.46f;
            d = op_u(d, sd_circle(p, {-0.58f, ly}, 0.095f));
            d = op_u(d, sd_segment(p, {-0.26f, ly}, {0.68f, ly}, t));
        }
        break;
    }
    case UiIcon::SelectCursor: {
        d = op_u(sd_triangle(p, {-0.46f, -0.68f}, {0.62f, -0.02f}, {-0.04f, 0.16f}),
                 sd_triangle(p, {-0.46f, -0.68f}, {-0.04f, 0.16f}, {-0.20f, 0.72f}));
        break;
    }
    case UiIcon::Build: {
        // Hammer on a 45 degree axis: handle + head.
        const Vec2 ax{0.70710678f, -0.70710678f};
        d = sd_segment(p, on_axis(ax, -0.80f, 0.0f), on_axis(ax, 0.22f, 0.0f), t);
        const Vec2 hc = on_axis(ax, 0.38f, -0.10f);
        const Vec2 rel{p.x - hc.x, p.y - hc.y};
        const Vec2 local{rel.x * ax.x + rel.y * ax.y, -rel.x * ax.y + rel.y * ax.x};
        d = op_u(d, sd_round_box_outline(local, {0.0f, 0.0f}, {0.16f, 0.42f}, 0.08f, t));
        break;
    }
    case UiIcon::Material: {
        // Shader ball: sphere outline + specular highlight arc.
        d = sd_ring(p, {0.0f, 0.0f}, 0.68f, t);
        d = op_u(d, sd_arc(p, {0.0f, 0.0f}, 0.40f, math::kPi * 1.08f, math::kPi * 1.42f, t));
        break;
    }
    case UiIcon::Audio: {
        d = sd_segment(p, {-0.58f, -0.22f}, {-0.58f, 0.22f}, t);
        d = op_u(d, sd_segment(p, {-0.29f, -0.54f}, {-0.29f, 0.54f}, t));
        d = op_u(d, sd_segment(p, { 0.00f, -0.74f}, { 0.00f, 0.74f}, t));
        d = op_u(d, sd_segment(p, { 0.29f, -0.44f}, { 0.29f, 0.44f}, t));
        d = op_u(d, sd_segment(p, { 0.58f, -0.24f}, { 0.58f, 0.24f}, t));
        break;
    }
    case UiIcon::Script: {
        d = sd_segment(p, {-0.34f, -0.40f}, {-0.74f, 0.0f}, t);
        d = op_u(d, sd_segment(p, {-0.74f, 0.0f}, {-0.34f, 0.40f}, t));
        d = op_u(d, sd_segment(p, { 0.34f, -0.40f}, { 0.74f, 0.0f}, t));
        d = op_u(d, sd_segment(p, { 0.74f, 0.0f}, { 0.34f, 0.40f}, t));
        d = op_u(d, sd_segment(p, { 0.14f, -0.62f}, {-0.14f, 0.62f}, t));
        break;
    }
    case UiIcon::Scene: {
        // Environment frame: mountains + sun inside a rounded frame.
        d = sd_round_box_outline(p, {0.0f, 0.0f}, {0.72f, 0.60f}, 0.12f, t);
        d = op_u(d, sd_segment(p, {-0.72f, 0.44f}, {-0.22f, -0.06f}, t));
        d = op_u(d, sd_segment(p, {-0.22f, -0.06f}, {0.12f, 0.28f}, t));
        d = op_u(d, sd_segment(p, {0.12f, 0.28f}, {0.34f, 0.06f}, t));
        d = op_u(d, sd_segment(p, {0.34f, 0.06f}, {0.72f, 0.44f}, t));
        d = op_u(d, sd_ring(p, {0.32f, -0.26f}, 0.10f, t));
        break;
    }
    case UiIcon::Snap: {
        // Horseshoe magnet with pole marks.
        d = sd_arc(p, {0.0f, 0.06f}, 0.50f, 0.0f, math::kPi, t);
        d = op_u(d, sd_segment(p, {-0.50f, 0.06f}, {-0.50f, -0.66f}, t));
        d = op_u(d, sd_segment(p, { 0.50f, 0.06f}, { 0.50f, -0.66f}, t));
        d = op_u(d, sd_segment(p, {-0.72f, -0.34f}, {-0.28f, -0.34f}, t));
        d = op_u(d, sd_segment(p, { 0.28f, -0.34f}, { 0.72f, -0.34f}, t));
        break;
    }
    case UiIcon::Settings: {
        d = sd_ring(p, {0.0f, 0.0f}, 0.26f, t);
        d = op_u(d, sd_ring(p, {0.0f, 0.0f}, 0.58f, t));
        for (int i = 0; i < 8; ++i) {
            const f32 a = static_cast<f32>(i) * (math::kPi * 0.25f);
            const f32 ca = std::cos(a), sa = std::sin(a);
            d = op_u(d, sd_segment(p, {ca * 0.56f, sa * 0.56f}, {ca * 0.80f, sa * 0.80f}, t));
        }
        break;
    }
    case UiIcon::Cloud: {
        // Outline like every other icon (was a solid fill).
        const f32 c1 = sd_circle(p, {-0.36f, 0.16f}, 0.30f);
        const f32 c2 = sd_circle(p, { 0.36f, 0.18f}, 0.28f);
        const f32 c3 = sd_circle(p, {-0.02f, -0.08f}, 0.38f);
        const f32 base = sd_round_box(p, {0.0f, 0.24f}, {0.50f, 0.22f}, 0.10f);
        d = std::abs(op_u(op_u(c1, c2), op_u(c3, base))) - t;
        break;
    }
    case UiIcon::Trash: {
        d = sd_segment(p, {-0.64f, -0.44f}, {0.64f, -0.44f}, t);
        d = op_u(d, sd_segment(p, {-0.24f, -0.66f}, {0.24f, -0.66f}, t));
        d = op_u(d, sd_segment(p, {-0.24f, -0.66f}, {-0.24f, -0.44f}, t));
        d = op_u(d, sd_segment(p, { 0.24f, -0.66f}, { 0.24f, -0.44f}, t));
        d = op_u(d, sd_round_box_outline(p, {0.0f, 0.14f}, {0.48f, 0.56f}, 0.08f, t));
        d = op_u(d, sd_segment(p, {-0.18f, -0.16f}, {-0.18f, 0.44f}, t));
        d = op_u(d, sd_segment(p, { 0.18f, -0.16f}, { 0.18f, 0.44f}, t));
        break;
    }
    case UiIcon::Rename: {
        // Pencil on a 45 degree axis: body, ferrule line and tip.
        const Vec2 ax{0.70710678f, -0.70710678f};
        const Vec2 b0 = on_axis(ax, -0.44f, -0.17f), b1 = on_axis(ax, 0.74f, -0.17f);
        const Vec2 b2 = on_axis(ax, 0.74f, 0.17f), b3 = on_axis(ax, -0.44f, 0.17f);
        const Vec2 tip = on_axis(ax, -0.80f, 0.0f);
        d = op_u(sd_segment(p, b0, b1, t), sd_segment(p, b1, b2, t));
        d = op_u(d, sd_segment(p, b2, b3, t));
        d = op_u(d, sd_segment(p, b3, tip, t));
        d = op_u(d, sd_segment(p, tip, b0, t));
        d = op_u(d, sd_segment(p, on_axis(ax, 0.46f, -0.17f), on_axis(ax, 0.46f, 0.17f), t));
        break;
    }
    case UiIcon::Gamepad: {
        const f32 body = sd_round_box_outline(p, {0.0f, 0.04f}, {0.72f, 0.44f}, 0.28f, t);
        d = op_u(body, sd_segment(p, {-0.44f, 0.04f}, {-0.16f, 0.04f}, t));
        d = op_u(d, sd_segment(p, {-0.30f, -0.10f}, {-0.30f, 0.18f}, t));
        d = op_u(d, sd_circle(p, {0.24f, -0.06f}, 0.09f));
        d = op_u(d, sd_circle(p, {0.42f,  0.14f}, 0.09f));
        break;
    }
    case UiIcon::Expand: {
        d = sd_segment(p, {-0.64f, -0.64f}, {-0.22f, -0.64f}, t);
        d = op_u(d, sd_segment(p, {-0.64f, -0.64f}, {-0.64f, -0.22f}, t));
        d = op_u(d, sd_segment(p, { 0.64f, -0.64f}, { 0.22f, -0.64f}, t));
        d = op_u(d, sd_segment(p, { 0.64f, -0.64f}, { 0.64f, -0.22f}, t));
        d = op_u(d, sd_segment(p, {-0.64f,  0.64f}, {-0.22f,  0.64f}, t));
        d = op_u(d, sd_segment(p, {-0.64f,  0.64f}, {-0.64f,  0.22f}, t));
        d = op_u(d, sd_segment(p, { 0.64f,  0.64f}, { 0.22f,  0.64f}, t));
        d = op_u(d, sd_segment(p, { 0.64f,  0.64f}, { 0.64f,  0.22f}, t));
        break;
    }
    case UiIcon::Save: {
        // Floppy disk: body, shutter on top, label at the bottom.
        d = sd_round_box_outline(p, {0.0f, 0.0f}, {0.70f, 0.70f}, 0.14f, t);
        d = op_u(d, sd_segment(p, {-0.36f, -0.70f}, {-0.36f, -0.36f}, t));
        d = op_u(d, sd_segment(p, {-0.36f, -0.36f}, {0.26f, -0.36f}, t));
        d = op_u(d, sd_segment(p, {0.26f, -0.36f}, {0.26f, -0.70f}, t));
        d = op_u(d, sd_segment(p, {-0.40f, 0.70f}, {-0.40f, 0.16f}, t));
        d = op_u(d, sd_segment(p, {-0.40f, 0.16f}, {0.40f, 0.16f}, t));
        d = op_u(d, sd_segment(p, {0.40f, 0.16f}, {0.40f, 0.70f}, t));
        break;
    }
    case UiIcon::Document:
    default: {
        d = sd_round_box_outline(p, {0.0f, 0.0f}, {0.56f, 0.70f}, 0.10f, t);
        d = op_u(d, sd_segment(p, {-0.28f, -0.26f}, {0.28f, -0.26f}, t));
        d = op_u(d, sd_segment(p, {-0.28f,  0.04f}, {0.28f,  0.04f}, t));
        d = op_u(d, sd_segment(p, {-0.28f,  0.34f}, {0.10f,  0.34f}, t));
        break;
    }
    }
    return d;
}

// Shift that puts an icon's ink bounding box on the cell centre (measured on a fine grid), plus a small
// optical nudge for shapes whose visual weight sits off their box (play triangle).
[[nodiscard]] Vec2 icon_centering_shift(UiIcon id) noexcept {
    constexpr int kN = 256;
    f32 x0 = 2.0f, y0 = 2.0f, x1 = -2.0f, y1 = -2.0f;
    for (int j = 0; j < kN; ++j) {
        const f32 y = (static_cast<f32>(j) + 0.5f) * (2.0f / kN) - 1.0f;
        for (int i = 0; i < kN; ++i) {
            const f32 x = (static_cast<f32>(i) + 0.5f) * (2.0f / kN) - 1.0f;
            if (eval_icon_sdf(id, {x, y}) <= 0.0f) {
                x0 = std::min(x0, x); x1 = std::max(x1, x);
                y0 = std::min(y0, y); y1 = std::max(y1, y);
            }
        }
    }
    if (x1 < x0) return {0.0f, 0.0f};
    Vec2 s{0.5f * (x0 + x1), 0.5f * (y0 + y1)};
    if (id == UiIcon::Play) s.x -= 0.06f;
    return s;
}

} // namespace

SdfIconAtlas bake_sdf_icon_atlas() {
    SdfIconAtlas atlas{};
    const u32 w = SdfIconAtlas::kCols * SdfIconAtlas::kCellPx;
    const u32 h = SdfIconAtlas::kRows * SdfIconAtlas::kCellPx;
    atlas.image.width = w;
    atlas.image.height = h;
    atlas.image.rgba.assign(static_cast<usize>(w) * static_cast<usize>(h) * 4u, 255u);
    for (usize k = 3u; k < atlas.image.rgba.size(); k += 4u) {
        atlas.image.rgba[k] = 0u;
    }

    const f32 inv_w = 1.0f / static_cast<f32>(w);
    const f32 inv_h = 1.0f / static_cast<f32>(h);
    for (u32 i = 0; i < SdfIconAtlas::kIconCount; ++i) {
        const u32 col = i % SdfIconAtlas::kCols;
        const u32 row = i / SdfIconAtlas::kCols;
        const u32 x0 = col * SdfIconAtlas::kCellPx;
        const u32 y0 = row * SdfIconAtlas::kCellPx;
        atlas.uvs[i] = {
            static_cast<f32>(x0) * inv_w,
            static_cast<f32>(y0) * inv_h,
            static_cast<f32>(x0 + SdfIconAtlas::kCellPx) * inv_w,
            static_cast<f32>(y0 + SdfIconAtlas::kCellPx) * inv_h,
        };
    }

    // Distance spread in normalized [-1,+1] units corresponding to kPxRange texels
    const f32 norm_range = (SdfIconAtlas::kPxRange / static_cast<f32>(SdfIconAtlas::kCellPx)) * 2.0f;
    const f32 inv_range = 1.0f / norm_range;

    auto bake_range = [&](u32 i0, u32 i1) {
        const f32 inv_cell = 2.0f / static_cast<f32>(SdfIconAtlas::kCellPx);
        for (u32 idx = i0; idx < i1; ++idx) {
            const UiIcon icon_id = static_cast<UiIcon>(idx);
            const Vec2 shift = icon_centering_shift(icon_id);
            const u32 col = idx % SdfIconAtlas::kCols;
            const u32 row = idx / SdfIconAtlas::kCols;
            const u32 ox = col * SdfIconAtlas::kCellPx;
            const u32 oy = row * SdfIconAtlas::kCellPx;
            for (u32 py = 0; py < SdfIconAtlas::kCellPx; ++py) {
                const f32 ny = (static_cast<f32>(py) + 0.5f) * inv_cell - 1.0f;
                for (u32 px = 0; px < SdfIconAtlas::kCellPx; ++px) {
                    const f32 nx = (static_cast<f32>(px) + 0.5f) * inv_cell - 1.0f;
                    const f32 sd = eval_icon_sdf(icon_id, {nx + shift.x, ny + shift.y});
                    const f32 encoded = std::clamp(0.5f - sd * inv_range, 0.0f, 1.0f);
                    const usize dst = (static_cast<usize>(oy + py) * w + (ox + px)) * 4u;
                    atlas.image.rgba[dst + 3u] = static_cast<u8>(encoded * 255.0f + 0.5f);
                }
            }
        }
    };

    const u32 hw = std::max(1u, std::thread::hardware_concurrency());
    const u32 n_threads = std::min(hw, 6u);
    if (n_threads <= 1u) {
        bake_range(0u, SdfIconAtlas::kIconCount);
    } else {
        std::vector<std::thread> workers;
        workers.reserve(n_threads);
        const u32 chunk = (SdfIconAtlas::kIconCount + n_threads - 1u) / n_threads;
        for (u32 ti = 0; ti < n_threads; ++ti) {
            const u32 a = ti * chunk;
            const u32 b = std::min(SdfIconAtlas::kIconCount, a + chunk);
            if (a < b) workers.emplace_back(bake_range, a, b);
        }
        for (auto& th : workers) th.join();
    }

    return atlas;
}

} // namespace nova::renderer::detail
