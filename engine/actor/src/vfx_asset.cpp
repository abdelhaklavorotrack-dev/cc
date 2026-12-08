#include "nova/gameplay/actor/vfx_asset.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>
#include <sstream>

namespace nova::gameplay::actor {

using json = nlohmann::json;

namespace {

json vec3_to_json(const math::Vec3& v) {
    return json::array({v.x, v.y, v.z});
}

math::Vec3 json_to_vec3(const json& j, const math::Vec3& def) {
    if (!j.is_array() || j.size() < 3u) return def;
    math::Vec3 out = def;
    if (j[0].is_number()) out.x = j[0].get<f32>();
    if (j[1].is_number()) out.y = j[1].get<f32>();
    if (j[2].is_number()) out.z = j[2].get<f32>();
    return out;
}

template <typename T>
T jget(const json& obj, const char* key, T def) {
    if (!obj.is_object()) return def;
    const auto it = obj.find(key);
    if (it == obj.end() || it->is_null()) return def;
    if constexpr (std::is_same_v<T, bool>) {
        return it->is_boolean() ? it->get<bool>() : def;
    } else if constexpr (std::is_same_v<T, std::string>) {
        return it->is_string() ? it->get<std::string>() : def;
    } else {
        return it->is_number() ? it->get<T>() : def;
    }
}

void clamp_fx(ParticleFxAsset& fx) {
    fx.billow.count = std::min(fx.billow.count, 64u);
    fx.billow.spawn_radius = std::clamp(fx.billow.spawn_radius, 0.0f, 6.0f);
    fx.billow.speed_min = std::clamp(fx.billow.speed_min, 0.0f, 30.0f);
    fx.billow.speed_max = std::clamp(fx.billow.speed_max, fx.billow.speed_min, 35.0f);
    fx.billow.upward_min = std::clamp(fx.billow.upward_min, -10.0f, 25.0f);
    fx.billow.upward_max = std::clamp(fx.billow.upward_max, fx.billow.upward_min, 30.0f);
    fx.billow.radius_start = std::clamp(fx.billow.radius_start, 0.04f, 4.0f);
    fx.billow.radius_end = std::clamp(fx.billow.radius_end, 0.05f, 6.0f);
    fx.billow.life_min = std::clamp(fx.billow.life_min, 0.1f, 15.0f);
    fx.billow.life_max = std::clamp(fx.billow.life_max, fx.billow.life_min, 20.0f);
    fx.billow.opacity = std::clamp(fx.billow.opacity, 0.02f, 1.0f);
    fx.billow.ring_r0 = std::clamp(fx.billow.ring_r0, 0.1f, 6.0f);
    fx.billow.ring_r1 = std::clamp(fx.billow.ring_r1, fx.billow.ring_r0, 14.0f);
    fx.billow.ring_life = std::clamp(fx.billow.ring_life, 0.2f, 10.0f);
    fx.billow.ring_opacity = std::clamp(fx.billow.ring_opacity, 0.05f, 1.0f);

    fx.chips.count = std::min(fx.chips.count, 128u);
    fx.chips.spawn_radius = std::clamp(fx.chips.spawn_radius, 0.0f, 6.0f);
    fx.chips.speed_min = std::clamp(fx.chips.speed_min, 0.0f, 35.0f);
    fx.chips.speed_max = std::clamp(fx.chips.speed_max, fx.chips.speed_min, 40.0f);
    fx.chips.upward_min = std::clamp(fx.chips.upward_min, -10.0f, 30.0f);
    fx.chips.upward_max = std::clamp(fx.chips.upward_max, fx.chips.upward_min, 35.0f);
    fx.chips.scale_min = std::clamp(fx.chips.scale_min, 0.008f, 0.40f);
    fx.chips.scale_max = std::clamp(fx.chips.scale_max, fx.chips.scale_min, 0.50f);
    fx.chips.life_min = std::clamp(fx.chips.life_min, 0.2f, 20.0f);
    fx.chips.life_max = std::clamp(fx.chips.life_max, fx.chips.life_min, 25.0f);

    fx.loop_interval = std::clamp(fx.loop_interval, 0.10f, 10.0f);
}

} // namespace

const char* vfx_starter_name(VfxStarterTemplate t) noexcept {
    switch (t) {
        case VfxStarterTemplate::CrackBurst:  return "Crack Burst";
        case VfxStarterTemplate::TntPlume:    return "TNT Plume";
        case VfxStarterTemplate::DebrisBurst: return "Debris Burst";
        case VfxStarterTemplate::GroundSlam:  return "Ground Slam";
        case VfxStarterTemplate::DustPuff:    return "Dust Puff";
        case VfxStarterTemplate::FireSparks:  return "Fire Sparks";
        case VfxStarterTemplate::SteamVent:   return "Steam Vent";
        case VfxStarterTemplate::PlasmaBurst: return "Plasma Burst";
        case VfxStarterTemplate::Count:       break;
    }
    return "Custom Effect";
}

ParticleFxAsset make_vfx_starter(VfxStarterTemplate t) {
    ParticleFxAsset fx{};
    fx.name = vfx_starter_name(t);
    switch (t) {
        case VfxStarterTemplate::CrackBurst:
            fx.billow = {2u, 0.14f, 0.2f, 0.9f, 0.25f, 1.15f, 0.24f, 1.65f, 2.2f, 4.2f, 0.42f, {0.72f, 0.71f, 0.68f}};
            fx.chips  = {5u, 0.14f, 1.2f, 4.2f, 0.8f, 4.0f, 0.024f, 0.085f, 7.0f, 13.0f, {0.72f, 0.71f, 0.68f}};
            break;
        case VfxStarterTemplate::TntPlume:
            fx.billow = {26u, 0.45f, 1.2f, 5.8f, 0.35f, 3.2f, 0.55f, 3.6f, 3.0f, 5.8f, 0.58f, {0.68f, 0.65f, 0.60f},
                         true, 0.8f, 5.2f, 2.2f, 0.48f};
            fx.chips  = {56u, 0.50f, 4.0f, 14.5f, 1.2f, 12.0f, 0.025f, 0.11f, 8.0f, 15.0f, {0.72f, 0.68f, 0.62f}};
            break;
        case VfxStarterTemplate::DebrisBurst:
            fx.billow = {4u, 0.22f, 0.5f, 1.8f, 0.3f, 1.4f, 0.32f, 2.0f, 2.4f, 4.4f, 0.48f, {0.68f, 0.67f, 0.64f}};
            fx.chips  = {18u, 0.24f, 2.5f, 7.2f, 1.5f, 6.8f, 0.030f, 0.105f, 8.0f, 14.0f, {0.68f, 0.67f, 0.64f}};
            break;
        case VfxStarterTemplate::GroundSlam:
            fx.billow = {7u, 0.28f, 1.2f, 3.8f, 0.15f, 0.95f, 0.35f, 2.6f, 2.6f, 4.8f, 0.46f, {0.70f, 0.69f, 0.66f},
                         true, 0.45f, 3.4f, 1.4f, 0.38f};
            fx.chips  = {10u, 0.20f, 1.5f, 5.5f, 1.0f, 4.2f, 0.025f, 0.085f, 7.0f, 12.0f, {0.70f, 0.69f, 0.66f}};
            break;
        case VfxStarterTemplate::DustPuff:
            fx.billow = {3u, 0.25f, 0.2f, 0.7f, 0.30f, 0.90f, 0.30f, 1.35f, 2.4f, 3.6f, 0.42f, {0.72f, 0.71f, 0.68f}};
            fx.chips  = {0u};
            break;
        case VfxStarterTemplate::FireSparks:
            fx.billow = {5u, 0.18f, 0.3f, 1.4f, 0.8f, 2.4f, 0.22f, 1.15f, 0.9f, 1.8f, 0.55f, {1.45f, 0.62f, 0.18f}};
            fx.chips  = {28u, 0.14f, 2.2f, 8.5f, 2.0f, 7.5f, 0.014f, 0.036f, 1.2f, 2.8f, {1.65f, 0.82f, 0.22f}};
            fx.loop = true;
            fx.loop_interval = 0.65f;
            break;
        case VfxStarterTemplate::SteamVent:
            fx.billow = {6u, 0.12f, 0.15f, 0.55f, 1.6f, 3.4f, 0.22f, 1.85f, 1.8f, 3.2f, 0.36f, {0.86f, 0.90f, 0.96f}};
            fx.chips  = {0u};
            fx.loop = true;
            fx.loop_interval = 0.45f;
            break;
        case VfxStarterTemplate::PlasmaBurst:
            fx.billow = {10u, 0.22f, 0.8f, 3.2f, 0.4f, 2.2f, 0.30f, 2.2f, 0.8f, 1.6f, 0.62f, {0.26f, 0.88f, 1.55f},
                         true, 0.35f, 4.2f, 0.9f, 0.55f};
            fx.chips  = {24u, 0.18f, 3.0f, 10.0f, 1.5f, 8.0f, 0.016f, 0.044f, 1.5f, 3.5f, {0.35f, 0.96f, 1.65f}};
            break;
        case VfxStarterTemplate::Count:
            break;
    }
    clamp_fx(fx);
    return fx;
}

ParticleFxAsset make_vfx_from_preset(VfxPreset p) {
    switch (p) {
        case VfxPreset::CrackBurst:  return make_vfx_starter(VfxStarterTemplate::CrackBurst);
        case VfxPreset::TntPlume:    return make_vfx_starter(VfxStarterTemplate::TntPlume);
        case VfxPreset::DebrisBurst: return make_vfx_starter(VfxStarterTemplate::DebrisBurst);
        case VfxPreset::GroundSlam:  return make_vfx_starter(VfxStarterTemplate::GroundSlam);
        case VfxPreset::DustPuff:
        case VfxPreset::Count:
        default:                     return make_vfx_starter(VfxStarterTemplate::DustPuff);
    }
}

bool save_vfx_asset(const std::filesystem::path& path, const ParticleFxAsset& in_fx, std::string* out_err) {
    ParticleFxAsset fx = in_fx;
    clamp_fx(fx);

    json j = json::object();
    j["format"] = "nova.fx";
    j["version"] = fx.version;
    j["name"] = fx.name;
    j["loop"] = fx.loop;
    j["loop_interval"] = fx.loop_interval;

    j["billow"] = json{
        {"count", fx.billow.count},
        {"spawn_radius", fx.billow.spawn_radius},
        {"speed_min", fx.billow.speed_min},
        {"speed_max", fx.billow.speed_max},
        {"upward_min", fx.billow.upward_min},
        {"upward_max", fx.billow.upward_max},
        {"radius_start", fx.billow.radius_start},
        {"radius_end", fx.billow.radius_end},
        {"life_min", fx.billow.life_min},
        {"life_max", fx.billow.life_max},
        {"opacity", fx.billow.opacity},
        {"tint", vec3_to_json(fx.billow.tint)},
        {"shockwave_ring", fx.billow.shockwave_ring},
        {"ring_r0", fx.billow.ring_r0},
        {"ring_r1", fx.billow.ring_r1},
        {"ring_life", fx.billow.ring_life},
        {"ring_opacity", fx.billow.ring_opacity},
    };
    j["chips"] = json{
        {"count", fx.chips.count},
        {"spawn_radius", fx.chips.spawn_radius},
        {"speed_min", fx.chips.speed_min},
        {"speed_max", fx.chips.speed_max},
        {"upward_min", fx.chips.upward_min},
        {"upward_max", fx.chips.upward_max},
        {"scale_min", fx.chips.scale_min},
        {"scale_max", fx.chips.scale_max},
        {"life_min", fx.chips.life_min},
        {"life_max", fx.chips.life_max},
        {"tint", vec3_to_json(fx.chips.tint)},
    };

    std::error_code ec;
    if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
        if (out_err) *out_err = "Could not open file for writing: " + path.string();
        return false;
    }
    const std::string dump = j.dump(2);
    out.write(dump.data(), static_cast<std::streamsize>(dump.size()));
    if (!out.good()) {
        if (out_err) *out_err = "Write failed: " + path.string();
        return false;
    }
    return true;
}

bool load_vfx_asset(const std::filesystem::path& path, ParticleFxAsset& out_fx, std::string* out_err) {
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) {
        if (out_err) *out_err = "Could not open FX file: " + path.string();
        return false;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    const json j = json::parse(ss.str(), nullptr, false);
    if (j.is_discarded() || !j.is_object()) {
        if (out_err) *out_err = "Invalid JSON in FX file: " + path.filename().string();
        return false;
    }

    ParticleFxAsset fx{};
    fx.version = jget<u32>(j, "version", 1u);
    fx.name = jget<std::string>(j, "name", path.stem().string());
    fx.loop = jget<bool>(j, "loop", false);
    fx.loop_interval = jget<f32>(j, "loop_interval", 1.2f);

    if (const auto it = j.find("billow"); it != j.end() && it->is_object()) {
        const json& b = *it;
        fx.billow.count = jget<u32>(b, "count", fx.billow.count);
        fx.billow.spawn_radius = jget<f32>(b, "spawn_radius", fx.billow.spawn_radius);
        fx.billow.speed_min = jget<f32>(b, "speed_min", fx.billow.speed_min);
        fx.billow.speed_max = jget<f32>(b, "speed_max", fx.billow.speed_max);
        fx.billow.upward_min = jget<f32>(b, "upward_min", fx.billow.upward_min);
        fx.billow.upward_max = jget<f32>(b, "upward_max", fx.billow.upward_max);
        fx.billow.radius_start = jget<f32>(b, "radius_start", fx.billow.radius_start);
        fx.billow.radius_end = jget<f32>(b, "radius_end", fx.billow.radius_end);
        fx.billow.life_min = jget<f32>(b, "life_min", fx.billow.life_min);
        fx.billow.life_max = jget<f32>(b, "life_max", fx.billow.life_max);
        fx.billow.opacity = jget<f32>(b, "opacity", fx.billow.opacity);
        if (const auto ti = b.find("tint"); ti != b.end()) fx.billow.tint = json_to_vec3(*ti, fx.billow.tint);
        fx.billow.shockwave_ring = jget<bool>(b, "shockwave_ring", fx.billow.shockwave_ring);
        fx.billow.ring_r0 = jget<f32>(b, "ring_r0", fx.billow.ring_r0);
        fx.billow.ring_r1 = jget<f32>(b, "ring_r1", fx.billow.ring_r1);
        fx.billow.ring_life = jget<f32>(b, "ring_life", fx.billow.ring_life);
        fx.billow.ring_opacity = jget<f32>(b, "ring_opacity", fx.billow.ring_opacity);
    }
    if (const auto it = j.find("chips"); it != j.end() && it->is_object()) {
        const json& c = *it;
        fx.chips.count = jget<u32>(c, "count", fx.chips.count);
        fx.chips.spawn_radius = jget<f32>(c, "spawn_radius", fx.chips.spawn_radius);
        fx.chips.speed_min = jget<f32>(c, "speed_min", fx.chips.speed_min);
        fx.chips.speed_max = jget<f32>(c, "speed_max", fx.chips.speed_max);
        fx.chips.upward_min = jget<f32>(c, "upward_min", fx.chips.upward_min);
        fx.chips.upward_max = jget<f32>(c, "upward_max", fx.chips.upward_max);
        fx.chips.scale_min = jget<f32>(c, "scale_min", fx.chips.scale_min);
        fx.chips.scale_max = jget<f32>(c, "scale_max", fx.chips.scale_max);
        fx.chips.life_min = jget<f32>(c, "life_min", fx.chips.life_min);
        fx.chips.life_max = jget<f32>(c, "life_max", fx.chips.life_max);
        if (const auto ti = c.find("tint"); ti != c.end()) fx.chips.tint = json_to_vec3(*ti, fx.chips.tint);
    }

    clamp_fx(fx);
    out_fx = std::move(fx);
    return true;
}

} // namespace nova::gameplay::actor
