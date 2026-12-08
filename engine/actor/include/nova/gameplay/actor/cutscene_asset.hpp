#pragma once

// =====================================================================================
//  NOVA PRISM :: nova::gameplay::actor :: Cutscene Sequencer Asset (.nova.cutscene.json)
//  Multi-track cinematic timeline: Camera Shots (with smooth blends), Animation Cues,
//  Audio Cues, and Gameplay Events / VFX / Subtitles.
// =====================================================================================

#include "nova/core/types.hpp"
#include "nova/math/math.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace nova::gameplay::actor {

struct CutsceneCameraShot {
    std::string camera_name{};
    f32 start_sec = 0.0f;
    f32 duration_sec = 3.0f;
    f32 blend_sec = 0.5f;   // 0 = hard cut, >0 = smoothstep blend from previous shot
    f32 focal_mm = 35.0f;   // used if camera entity is not found or overridden
    math::Vec3 fallback_pos{0.0f, 2.0f, 6.0f};
    math::Vec3 fallback_rot_deg{0.0f, 0.0f, 0.0f};
};

struct CutsceneAnimCue {
    f32 time_sec = 0.0f;
    std::string target_actor{"Player"};
    std::string clip_or_state{"Idle"};
};

struct CutsceneAudioCue {
    f32 time_sec = 0.0f;
    std::string audio_path{};
    f32 volume = 1.0f;
};

struct CutsceneEventCue {
    f32 time_sec = 0.0f;
    std::string signal_tag{};
    std::string fx_spec{};
    f32 value = 1.0f;
    std::string subtitle{};
    f32 subtitle_dur = 2.5f;
};

struct CutsceneAsset {
    u32 version = 1u;
    std::string name{"Cutscene_01"};
    f32 duration_sec = 10.0f;
    bool loop = false;
    bool letterbox = true;
    std::vector<CutsceneCameraShot> camera_shots{};
    std::vector<CutsceneAnimCue> anim_cues{};
    std::vector<CutsceneAudioCue> audio_cues{};
    std::vector<CutsceneEventCue> event_cues{};
};

[[nodiscard]] bool save_cutscene_asset(const std::filesystem::path& path, const CutsceneAsset& cs, std::string* out_err = nullptr);
[[nodiscard]] bool load_cutscene_asset(const std::filesystem::path& path, CutsceneAsset& out_cs, std::string* out_err = nullptr);

} // namespace nova::gameplay::actor
