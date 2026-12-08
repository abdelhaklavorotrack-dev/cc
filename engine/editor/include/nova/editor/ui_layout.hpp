#pragma once

// Editor layout helpers that do not depend on the renderer, so they can be unit-tested headless:
//  - compute_ui_scale: resolution- and OS-DPI-aware UI scale for the Studio shell.
//  - LayoutStore: tiny key=value store used to persist dock sizes, panel visibility and window rects
//    between sessions. Unknown keys are preserved, malformed lines are ignored, saves are atomic.

#include "nova/core/types.hpp"

#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace nova::editor {

struct UiScaleInput {
    f32 screen_w = 1920.0f;
    f32 screen_h = 1080.0f;
    f32 os_scale = 1.0f;   // platform display scale (1.0 = 100 %)
    f32 user_pref = 1.0f;  // Window > UI Scale multiplier
};

// Rules:
//  - The OS scale wins when the user configured one (> 100 %): that already encodes physical pixel density.
//  - At 100 % OS scale, screens above 1080p get a sub-linear boost so 1440p / 4K are not tiny and sparse.
//  - Never larger than what fits a 1280x720 layout; snapped to 1/8 steps so hairlines land on whole pixels.
[[nodiscard]] f32 compute_ui_scale(const UiScaleInput& in) noexcept;

class LayoutStore {
public:
    [[nodiscard]] static LayoutStore parse(std::string_view text);
    [[nodiscard]] std::string serialize() const;

    [[nodiscard]] bool load(const std::filesystem::path& path);
    [[nodiscard]] bool save(const std::filesystem::path& path) const;

    void set_f32(std::string_view key, f32 value);
    void set_bool(std::string_view key, bool value);
    void set_int(std::string_view key, i32 value);

    [[nodiscard]] std::optional<f32> get_f32(std::string_view key) const;
    [[nodiscard]] std::optional<bool> get_bool(std::string_view key) const;
    [[nodiscard]] std::optional<i32> get_int(std::string_view key) const;

    [[nodiscard]] bool empty() const noexcept { return kv_.empty(); }
    [[nodiscard]] usize size() const noexcept { return kv_.size(); }

private:
    std::map<std::string, std::string, std::less<>> kv_; // ordered => byte-stable files
};

} // namespace nova::editor
