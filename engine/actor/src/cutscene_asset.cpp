#include "nova/gameplay/actor/cutscene_asset.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>
#include <sstream>

namespace nova::gameplay::actor {

using json = nlohmann::json;

namespace {

json v3_to_j(const math::Vec3& v) { return json::array({v.x, v.y, v.z}); }

math::Vec3 j_to_v3(const json& j, const math::Vec3& def) {
    if (!j.is_array() || j.size() < 3u) return def;
    math::Vec3 out = def;
    if (j[0].is_number()) out.x = j[0].get<f32>();
    if (j[1].is_number()) out.y = j[1].get<f32>();
    if (j[2].is_number()) out.z = j[2].get<f32>();
    return out;
}

template <typename T>
T jval(const json& obj, const char* key, T def) {
    if (!obj.is_object()) return def;
    const auto it = obj.find(key);
    if (it == obj.end() || it->is_null()) return def;
    if constexpr (std::is_same_v<T, bool>) return it->is_boolean() ? it->get<bool>() : def;
    else if constexpr (std::is_same_v<T, std::string>) return it->is_string() ? it->get<std::string>() : def;
    else return it->is_number() ? it->get<T>() : def;
}

} // namespace

bool save_cutscene_asset(const std::filesystem::path& path, const CutsceneAsset& cs, std::string* out_err) {
    json j = json::object();
    j["format"] = "nova.cutscene";
    j["version"] = cs.version;
    j["name"] = cs.name;
    j["duration_sec"] = std::max(0.5f, cs.duration_sec);
    j["loop"] = cs.loop;
    j["letterbox"] = cs.letterbox;

    json shots = json::array();
    for (const auto& s : cs.camera_shots) {
        shots.push_back(json{
            {"camera_name", s.camera_name},
            {"start_sec", s.start_sec},
            {"duration_sec", s.duration_sec},
            {"blend_sec", s.blend_sec},
            {"focal_mm", s.focal_mm},
            {"fallback_pos", v3_to_j(s.fallback_pos)},
            {"fallback_rot_deg", v3_to_j(s.fallback_rot_deg)},
        });
    }
    j["camera_shots"] = std::move(shots);

    json anims = json::array();
    for (const auto& a : cs.anim_cues) {
        anims.push_back(json{{"time_sec", a.time_sec}, {"target_actor", a.target_actor}, {"clip_or_state", a.clip_or_state}});
    }
    j["anim_cues"] = std::move(anims);

    json auds = json::array();
    for (const auto& a : cs.audio_cues) {
        auds.push_back(json{{"time_sec", a.time_sec}, {"audio_path", a.audio_path}, {"volume", a.volume}});
    }
    j["audio_cues"] = std::move(auds);

    json evs = json::array();
    for (const auto& e : cs.event_cues) {
        evs.push_back(json{
            {"time_sec", e.time_sec},
            {"signal_tag", e.signal_tag},
            {"fx_spec", e.fx_spec},
            {"value", e.value},
            {"subtitle", e.subtitle},
            {"subtitle_dur", e.subtitle_dur},
        });
    }
    j["event_cues"] = std::move(evs);

    std::error_code ec;
    if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
        if (out_err) *out_err = "Could not open cutscene file for writing: " + path.string();
        return false;
    }
    const std::string dump = j.dump(2);
    out.write(dump.data(), static_cast<std::streamsize>(dump.size()));
    return out.good();
}

bool load_cutscene_asset(const std::filesystem::path& path, CutsceneAsset& out_cs, std::string* out_err) {
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) {
        if (out_err) *out_err = "Could not open cutscene file: " + path.string();
        return false;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    const json j = json::parse(ss.str(), nullptr, false);
    if (j.is_discarded() || !j.is_object()) {
        if (out_err) *out_err = "Invalid JSON in cutscene file: " + path.filename().string();
        return false;
    }

    CutsceneAsset cs{};
    cs.version = jval<u32>(j, "version", 1u);
    cs.name = jval<std::string>(j, "name", path.stem().string());
    cs.duration_sec = std::clamp(jval<f32>(j, "duration_sec", 10.0f), 0.5f, 600.0f);
    cs.loop = jval<bool>(j, "loop", false);
    cs.letterbox = jval<bool>(j, "letterbox", true);

    if (const auto it = j.find("camera_shots"); it != j.end() && it->is_array()) {
        for (const auto& s : *it) {
            if (!s.is_object()) continue;
            CutsceneCameraShot sh{};
            sh.camera_name = jval<std::string>(s, "camera_name", "");
            sh.start_sec = std::max(0.0f, jval<f32>(s, "start_sec", 0.0f));
            sh.duration_sec = std::max(0.1f, jval<f32>(s, "duration_sec", 3.0f));
            sh.blend_sec = std::max(0.0f, jval<f32>(s, "blend_sec", 0.5f));
            sh.focal_mm = std::clamp(jval<f32>(s, "focal_mm", 35.0f), 12.0f, 300.0f);
            if (const auto pi = s.find("fallback_pos"); pi != s.end()) sh.fallback_pos = j_to_v3(*pi, sh.fallback_pos);
            if (const auto ri = s.find("fallback_rot_deg"); ri != s.end()) sh.fallback_rot_deg = j_to_v3(*ri, sh.fallback_rot_deg);
            cs.camera_shots.push_back(std::move(sh));
        }
    }
    if (const auto it = j.find("anim_cues"); it != j.end() && it->is_array()) {
        for (const auto& a : *it) {
            if (!a.is_object()) continue;
            cs.anim_cues.push_back(CutsceneAnimCue{
                std::max(0.0f, jval<f32>(a, "time_sec", 0.0f)),
                jval<std::string>(a, "target_actor", "Player"),
                jval<std::string>(a, "clip_or_state", "Idle"),
            });
        }
    }
    if (const auto it = j.find("audio_cues"); it != j.end() && it->is_array()) {
        for (const auto& a : *it) {
            if (!a.is_object()) continue;
            cs.audio_cues.push_back(CutsceneAudioCue{
                std::max(0.0f, jval<f32>(a, "time_sec", 0.0f)),
                jval<std::string>(a, "audio_path", ""),
                std::clamp(jval<f32>(a, "volume", 1.0f), 0.0f, 2.0f),
            });
        }
    }
    if (const auto it = j.find("event_cues"); it != j.end() && it->is_array()) {
        for (const auto& e : *it) {
            if (!e.is_object()) continue;
            cs.event_cues.push_back(CutsceneEventCue{
                std::max(0.0f, jval<f32>(e, "time_sec", 0.0f)),
                jval<std::string>(e, "signal_tag", ""),
                jval<std::string>(e, "fx_spec", ""),
                jval<f32>(e, "value", 1.0f),
                jval<std::string>(e, "subtitle", ""),
                std::clamp(jval<f32>(e, "subtitle_dur", 2.5f), 0.2f, 20.0f),
            });
        }
    }
    out_cs = std::move(cs);
    return true;
}

} // namespace nova::gameplay::actor
