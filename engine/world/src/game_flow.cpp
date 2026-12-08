#include "nova/world/game_flow.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace nova::world {

namespace {

using Json = nlohmann::json;

f32 finite_or(f64 v, f32 fallback) {
    return std::isfinite(v) ? static_cast<f32>(v) : fallback;
}

bool rd_num(const Json& o, const char* key, f64& out) {
    const auto it = o.find(key);
    if (it == o.end() || !it->is_number()) return false;
    out = it->get<double>();
    return std::isfinite(out);
}

bool rd_vec3(const Json& o, const char* key, math::Vec3& out) {
    const auto it = o.find(key);
    if (it == o.end() || !it->is_array() || it->size() != 3u) return false;
    f32 v[3] = {0.0f, 0.0f, 0.0f};
    for (usize i = 0; i < 3u; ++i) {
        const Json& e = (*it)[i];
        if (!e.is_number()) return false;
        const double d = e.get<double>();
        if (!std::isfinite(d)) return false;
        v[i] = static_cast<f32>(d);
    }
    out = {v[0], v[1], v[2]};
    return true;
}

Json vec3_json(const math::Vec3& v) {
    return Json::array({v.x, v.y, v.z});
}

} // namespace

const char* game_state_name(GameState s) noexcept {
    switch (s) {
    case GameState::Playing: return "Playing";
    case GameState::Paused:  return "Paused";
    case GameState::Won:     return "Won";
    case GameState::Lost:    return "Lost";
    default:                 return "?";
    }
}

std::string game_save_to_json(const GameSave& s) {
    Json j = Json::object();
    j["format"] = "NOVA_GAME_SAVE";
    j["version"] = kGameSaveVersion;
    j["level"] = s.level;
    if (s.checkpoint.valid) {
        j["checkpoint"] = Json{{"name", s.checkpoint.name}, {"pos", vec3_json(s.checkpoint.pos)}, {"yaw", s.checkpoint.yaw}};
    }
    j["player"] = Json{{"pos", vec3_json(s.player_pos)}, {"yaw", s.player_yaw}, {"health", s.player_health}};
    j["lives"] = s.lives_left;
    j["play_time"] = s.play_time;
    if (s.saved_unix > 0) j["saved_at"] = s.saved_unix;
    Json vars = Json::object();
    for (const auto& [k, v] : s.vars) vars[k] = std::isfinite(v) ? v : 0.0f;
    j["vars"] = std::move(vars);
    Json dead = Json::array();
    for (u64 g : s.destroyed) dead.push_back(g);
    j["destroyed"] = std::move(dead);
    // replace: a name with broken UTF-8 must never abort the save (exceptions are off)
    return j.dump(2, ' ', false, Json::error_handler_t::replace) + "\n";
}

bool game_save_from_json(std::string_view text, GameSave& out, std::string* error) {
    const Json doc = Json::parse(text.begin(), text.end(), nullptr, /*allow_exceptions=*/false);
    auto fail = [error](const char* why) {
        if (error) *error = why;
        return false;
    };
    if (doc.is_discarded() || !doc.is_object()) return fail("not valid JSON");
    const auto fmt = doc.find("format");
    if (fmt == doc.end() || !fmt->is_string() || fmt->get_ref<const std::string&>() != "NOVA_GAME_SAVE") {
        return fail("not a NOVA game save");
    }
    GameSave s{};
    f64 n = 0.0;
    if (rd_num(doc, "version", n)) s.version = static_cast<i32>(n);
    if (const auto it = doc.find("level"); it != doc.end() && it->is_string()) s.level = it->get<std::string>();
    if (const auto it = doc.find("checkpoint"); it != doc.end() && it->is_object()) {
        s.checkpoint.valid = rd_vec3(*it, "pos", s.checkpoint.pos);
        if (const auto nm = it->find("name"); nm != it->end() && nm->is_string()) s.checkpoint.name = nm->get<std::string>();
        if (rd_num(*it, "yaw", n)) s.checkpoint.yaw = finite_or(n, 0.0f);
    }
    if (const auto it = doc.find("player"); it != doc.end() && it->is_object()) {
        (void)rd_vec3(*it, "pos", s.player_pos);
        if (rd_num(*it, "yaw", n)) s.player_yaw = finite_or(n, 0.0f);
        if (rd_num(*it, "health", n)) s.player_health = finite_or(n, 100.0f);
    }
    if (rd_num(doc, "lives", n)) s.lives_left = static_cast<i32>(std::clamp(n, -1.0, 1000000.0));
    if (rd_num(doc, "play_time", n)) s.play_time = std::max(0.0, n);
    if (const auto it = doc.find("saved_at"); it != doc.end() && it->is_number_integer()) s.saved_unix = std::max<i64>(0, it->get<i64>());
    if (const auto it = doc.find("vars"); it != doc.end() && it->is_object()) {
        for (auto v = it->begin(); v != it->end(); ++v) {
            if (v.value().is_number()) s.vars[v.key()] = finite_or(v.value().get<double>(), 0.0f);
            else if (v.value().is_boolean()) s.vars[v.key()] = v.value().get<bool>() ? 1.0f : 0.0f;
        }
    }
    if (const auto it = doc.find("destroyed"); it != doc.end() && it->is_array()) {
        for (const Json& g : *it) {
            if (g.is_number_unsigned()) s.destroyed.push_back(g.get<u64>());
            else if (g.is_number_integer() && g.get<i64>() > 0) s.destroyed.push_back(static_cast<u64>(g.get<i64>()));
        }
    }
    out = std::move(s);
    if (error) error->clear();
    return true;
}

std::vector<GameSaveInfo> list_game_saves(const std::filesystem::path& dir) {
    std::vector<GameSaveInfo> out;
    std::error_code ec;
    if (dir.empty() || !std::filesystem::is_directory(dir, ec)) return out;
    for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        const std::string name = it->path().filename().string();
        if (name.size() <= kGameSaveExt.size() || !name.ends_with(kGameSaveExt)) continue;
        std::ifstream f(it->path(), std::ios::binary);
        if (!f) continue;
        std::ostringstream ss;
        ss << f.rdbuf();
        GameSave s;
        if (!game_save_from_json(ss.str(), s)) continue;
        GameSaveInfo info;
        info.slot = name.substr(0, name.size() - kGameSaveExt.size());
        info.level = std::move(s.level);
        info.play_time = s.play_time;
        info.saved_unix = s.saved_unix;
        info.lives_left = s.lives_left;
        info.has_checkpoint = s.checkpoint.valid;
        out.push_back(std::move(info));
    }
    std::sort(out.begin(), out.end(), [](const GameSaveInfo& a, const GameSaveInfo& b) {
        return a.saved_unix != b.saved_unix ? a.saved_unix > b.saved_unix : a.slot < b.slot;
    });
    return out;
}

std::string sanitize_save_slot(std::string_view slot) {
    std::string out;
    for (char c : slot) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
        if (ok) out.push_back(c);
        else if (c == ' ' && !out.empty() && out.back() != '_') out.push_back('_');
        if (out.size() >= 40u) break;
    }
    while (!out.empty() && out.back() == '_') out.pop_back();
    return out.empty() ? std::string("auto") : out;
}

std::string format_play_time(f64 seconds) {
    const i64 t = std::isfinite(seconds) && seconds > 0.0 ? static_cast<i64>(seconds) : 0;
    const i64 h = t / 3600, m = (t / 60) % 60, s = t % 60;
    char buf[32];
    if (h > 0) std::snprintf(buf, sizeof(buf), "%lld:%02lld:%02lld", static_cast<long long>(h), static_cast<long long>(m), static_cast<long long>(s));
    else std::snprintf(buf, sizeof(buf), "%lld:%02lld", static_cast<long long>(m), static_cast<long long>(s));
    return buf;
}

void GameFlow::start(std::string_view level) {
    state_ = GameState::Playing;
    message_.clear();
    level_ = std::string(level);
    checkpoint_ = {};
    lives_left_ = std::max(0, rules.lives);
    deaths_ = 0;
    play_time_ = 0.0;
}

void GameFlow::enter_level(std::string_view level) {
    level_ = std::string(level);
    checkpoint_ = {};
    if (state_ == GameState::Paused) state_ = GameState::Playing;
}

void GameFlow::restore(const GameSave& s) {
    state_ = GameState::Playing;
    message_.clear();
    level_ = s.level;
    checkpoint_ = s.checkpoint;
    lives_left_ = lives_limited() ? std::clamp(s.lives_left, 1, std::max(1, rules.lives)) : 0;
    play_time_ = s.play_time;
}

void GameFlow::fill_save(GameSave& s) const {
    s.version = kGameSaveVersion;
    s.level = level_;
    s.checkpoint = checkpoint_;
    s.lives_left = lives_left_;
    s.play_time = play_time_;
}

bool GameFlow::pause() noexcept {
    if (state_ != GameState::Playing) return false;
    state_ = GameState::Paused;
    return true;
}

bool GameFlow::resume() noexcept {
    if (state_ != GameState::Paused) return false;
    state_ = GameState::Playing;
    return true;
}

bool GameFlow::toggle_pause() noexcept {
    return state_ == GameState::Paused ? resume() : pause();
}

bool GameFlow::win(std::string_view message) {
    if (ended()) return false;
    state_ = GameState::Won;
    message_ = message.empty() ? std::string("Mission complete") : std::string(message);
    return true;
}

bool GameFlow::lose(std::string_view message) {
    if (ended()) return false;
    state_ = GameState::Lost;
    message_ = message.empty() ? std::string("Mission failed") : std::string(message);
    return true;
}

void GameFlow::retry() {
    if (!ended() && state_ != GameState::Paused) return;
    state_ = GameState::Playing;
    message_.clear();
    if (lives_limited() && lives_left_ <= 0) lives_left_ = rules.lives;
}

void GameFlow::set_checkpoint(std::string_view name, const math::Vec3& pos, f32 yaw) {
    checkpoint_.valid = true;
    checkpoint_.name = std::string(name);
    checkpoint_.pos = pos;
    checkpoint_.yaw = yaw;
}

DeathOutcome GameFlow::player_died() {
    ++deaths_;
    if (!lives_limited()) return DeathOutcome::Respawn;
    lives_left_ = std::max(0, lives_left_ - 1);
    if (lives_left_ > 0) return DeathOutcome::Respawn;
    (void)lose("Out of lives");
    return DeathOutcome::GameOver;
}

void GameFlow::tick(f32 dt) noexcept {
    if (state_ == GameState::Playing && std::isfinite(dt) && dt > 0.0f) play_time_ += static_cast<f64>(dt);
}

} // namespace nova::world
