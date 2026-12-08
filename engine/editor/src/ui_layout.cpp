#include "nova/editor/ui_layout.hpp"

#include "nova/core/fs_atomic.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>
#include <fstream>
#include <sstream>

namespace nova::editor {

f32 compute_ui_scale(const UiScaleInput& in) noexcept {
    const f32 sw = std::max(in.screen_w, 1.0f);
    const f32 sh = std::max(in.screen_h, 1.0f);
    const f32 os = std::max(in.os_scale, 0.5f);
    const f32 pref = std::clamp(in.user_pref, 0.5f, 2.5f);

    // How much larger than 1080p the screen is (never below 1: small screens are handled by fit_max).
    const f32 density = std::clamp(std::min(sw / 1920.0f, sh / 1080.0f), 1.0f, 2.5f);
    const f32 auto_scale = (os > 1.01f) ? os : std::pow(density, 0.8f);

    const f32 fit_max = std::max(std::min(sw / 1280.0f, sh / 720.0f), 0.6f);
    const f32 want = std::min(auto_scale * pref, fit_max);
    return std::clamp(std::round(want * 8.0f) / 8.0f, 0.6f, 3.0f);
}

namespace {

std::string_view trim(std::string_view s) noexcept {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
    return s;
}

bool valid_key(std::string_view k) noexcept {
    if (k.empty()) return false;
    for (char c : k) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                        c == '_' || c == '.' || c == '-';
        if (!ok) return false;
    }
    return true;
}

} // namespace

LayoutStore LayoutStore::parse(std::string_view text) {
    LayoutStore out;
    usize pos = 0;
    while (pos <= text.size()) {
        const usize nl = text.find('\n', pos);
        const std::string_view line = trim(text.substr(pos, nl == std::string_view::npos ? std::string_view::npos : nl - pos));
        pos = (nl == std::string_view::npos) ? text.size() + 1 : nl + 1;
        if (line.empty() || line.front() == '#') continue;
        const usize eq = line.find('=');
        if (eq == std::string_view::npos) continue;
        const std::string_view key = trim(line.substr(0, eq));
        const std::string_view val = trim(line.substr(eq + 1));
        if (!valid_key(key)) continue;
        out.kv_[std::string(key)] = std::string(val);
    }
    return out;
}

std::string LayoutStore::serialize() const {
    std::string s = "# NOVA Studio layout (auto-saved)\n";
    for (const auto& [k, v] : kv_) {
        s += k;
        s += '=';
        s += v;
        s += '\n';
    }
    return s;
}

bool LayoutStore::load(const std::filesystem::path& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::ostringstream buf;
    buf << f.rdbuf();
    *this = parse(buf.str());
    return true;
}

bool LayoutStore::save(const std::filesystem::path& path) const {
    return core::write_file_atomic(path, serialize()).has_value();
}

void LayoutStore::set_f32(std::string_view key, f32 value) {
    if (!valid_key(key) || !std::isfinite(value)) return;
    kv_[std::string(key)] = std::format("{:.3f}", value);
}

void LayoutStore::set_bool(std::string_view key, bool value) {
    if (!valid_key(key)) return;
    kv_[std::string(key)] = value ? "1" : "0";
}

void LayoutStore::set_int(std::string_view key, i32 value) {
    if (!valid_key(key)) return;
    kv_[std::string(key)] = std::to_string(value);
}

std::optional<f32> LayoutStore::get_f32(std::string_view key) const {
    const auto it = kv_.find(key);
    if (it == kv_.end()) return std::nullopt;
    const std::string& s = it->second;
    f32 v = 0.0f;
    const auto [p, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
    if (ec != std::errc{} || p != s.data() + s.size() || !std::isfinite(v)) return std::nullopt;
    return v;
}

std::optional<bool> LayoutStore::get_bool(std::string_view key) const {
    const auto it = kv_.find(key);
    if (it == kv_.end()) return std::nullopt;
    if (it->second == "1" || it->second == "true") return true;
    if (it->second == "0" || it->second == "false") return false;
    return std::nullopt;
}

std::optional<i32> LayoutStore::get_int(std::string_view key) const {
    const auto it = kv_.find(key);
    if (it == kv_.end()) return std::nullopt;
    const std::string& s = it->second;
    i32 v = 0;
    const auto [p, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
    if (ec != std::errc{} || p != s.data() + s.size()) return std::nullopt;
    return v;
}

} // namespace nova::editor
