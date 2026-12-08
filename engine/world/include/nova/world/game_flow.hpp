#pragma once

// =====================================================================================
//  NOVA :: nova::world :: Game flow (Phase H)
//  The state of one play-through: Playing / Paused / Won / Lost, lives, the last checkpoint,
//  play time and the level being played, plus the save-game file format. No renderer, no scene:
//  the host (Studio or an exported game) owns the world and asks this what to do.
// =====================================================================================

#include "nova/core/types.hpp"
#include "nova/math/math.hpp"

#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace nova::world {

enum class GameState : u8 { Playing, Paused, Won, Lost };

[[nodiscard]] const char* game_state_name(GameState s) noexcept;

struct GameRules {
    i32 lives = 0;               // lives per play-through; 0 = unlimited
    f32 respawn_delay = 4.0f;    // seconds the player stays down before respawning
    bool keep_vars_between_levels = true; // level variables carry over to the next level
    bool autosave_at_checkpoint = true;   // a new checkpoint also writes the "auto" save slot
};

struct Checkpoint {
    bool valid = false;
    std::string name{};          // the actor that set it (shown in the HUD / save list)
    math::Vec3 pos{0.0f, 0.0f, 0.0f};
    f32 yaw = 0.0f;              // radians
};

// One save file (Saves/<slot>.nova.game.json).
struct GameSave {
    i32 version = 1;
    std::string level{};         // scene file, relative to the project's Assets folder
    Checkpoint checkpoint{};
    math::Vec3 player_pos{0.0f, 0.0f, 0.0f};
    f32 player_yaw = 0.0f;
    f32 player_health = 100.0f;
    i32 lives_left = 0;
    f64 play_time = 0.0;
    std::map<std::string, f32> vars{};   // level variables (SetVar / AddVar)
    std::vector<u64> destroyed{};        // scene actors removed in this level (Destroy, picked up, blown up)
    i64 saved_unix = 0;                  // when it was written (seconds since 1970, UTC); 0 = unknown
};

// One entry of the save list (Load menu, Continue).
struct GameSaveInfo {
    std::string slot{};          // file name without ".nova.game.json"
    std::string level{};
    f64 play_time = 0.0;
    i64 saved_unix = 0;
    i32 lives_left = 0;
    bool has_checkpoint = false;
};

inline constexpr std::string_view kGameSaveExt = ".nova.game.json";

// Every readable save in `dir`, newest first (then by slot name). Other files are skipped.
[[nodiscard]] std::vector<GameSaveInfo> list_game_saves(const std::filesystem::path& dir);

inline constexpr i32 kGameSaveVersion = 1;

[[nodiscard]] std::string game_save_to_json(const GameSave& s);
// Missing keys keep their defaults. False (with a reason) on text that is not a save file.
[[nodiscard]] bool game_save_from_json(std::string_view text, GameSave& out, std::string* error = nullptr);

// Letters, digits, '-' and '_' only (max 40); empty -> "auto".
[[nodiscard]] std::string sanitize_save_slot(std::string_view slot);
// "m:ss" below an hour, "h:mm:ss" above.
[[nodiscard]] std::string format_play_time(f64 seconds);

enum class DeathOutcome : u8 { Respawn, GameOver };

class GameFlow {
public:
    GameRules rules{};

    // A new play-through on `level`: Playing, full lives, no checkpoint, clock at 0.
    void start(std::string_view level);
    // The game moved on to another level: lives and clock carry over, the checkpoint does not.
    void enter_level(std::string_view level);
    // A save was loaded: everything it records about the play-through, and Playing again.
    void restore(const GameSave& s);
    // Writes level, checkpoint, lives and clock into `s` (the host adds player, vars and destroyed actors).
    void fill_save(GameSave& s) const;

    [[nodiscard]] GameState state() const noexcept { return state_; }
    [[nodiscard]] bool playing() const noexcept { return state_ == GameState::Playing; }
    [[nodiscard]] bool ended() const noexcept { return state_ == GameState::Won || state_ == GameState::Lost; }
    // Simulation stops while paused or after the game ended.
    [[nodiscard]] bool frozen() const noexcept { return state_ != GameState::Playing; }

    bool pause() noexcept;       // Playing -> Paused
    bool resume() noexcept;      // Paused -> Playing
    bool toggle_pause() noexcept;
    // The first of Win / Lose decides; later calls are ignored until retry / start.
    bool win(std::string_view message);
    bool lose(std::string_view message);
    [[nodiscard]] const std::string& message() const noexcept { return message_; }
    // Back to Playing after Won / Lost; lives are refilled when they had run out.
    void retry();

    void set_checkpoint(std::string_view name, const math::Vec3& pos, f32 yaw);
    void clear_checkpoint() { checkpoint_ = {}; }
    [[nodiscard]] const Checkpoint& checkpoint() const noexcept { return checkpoint_; }

    // The player died: one life gone (when limited). No lives left -> Lost ("Out of lives").
    DeathOutcome player_died();
    [[nodiscard]] bool lives_limited() const noexcept { return rules.lives > 0; }
    [[nodiscard]] i32 lives_left() const noexcept { return lives_left_; }

    void tick(f32 dt) noexcept;  // play time runs only while Playing
    [[nodiscard]] f64 play_time() const noexcept { return play_time_; }
    [[nodiscard]] const std::string& level() const noexcept { return level_; }
    [[nodiscard]] u32 deaths() const noexcept { return deaths_; }

private:
    GameState state_ = GameState::Playing;
    std::string message_{};
    std::string level_{};
    Checkpoint checkpoint_{};
    i32 lives_left_ = 0;
    u32 deaths_ = 0;
    f64 play_time_ = 0.0;
};

} // namespace nova::world
