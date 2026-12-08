#pragma once

// =====================================================================================
//  NOVA-LuminaRT :: nova::scripting :: AI-First Sandboxed Lua 5.4 Gameplay Scripting v2
//  - Real Official Lua 5.4.7 VM (sandboxed: no os.execute / io / arbitrary filesystem)
//  - Zero-Compile Instant Hot-Reload via file mtime polling (< 0.5 ms reload!)
//  - Protected lua_pcall execution: script syntax/runtime errors NEVER crash the engine
//  - Clean Unity/Unreal-style lifecycle: on_start(self), on_update(self, dt), events
//  - Full Gameplay API: Input, Raycast, Physics Impulses, Damage, Spawn/Destroy Prefabs,
//    Entity Lookup/Messaging, Player Health/Teleport, Global/HUD Vars, Scene Load, Save/Load
// =====================================================================================

#include "nova/core/types.hpp"
#include "nova/math/math.hpp"

#include <cstddef>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <variant>
#include <vector>

struct lua_State;

namespace nova::scripting {

struct ScriptInputState {
    bool key_e = false;
    bool key_f = false;
    bool key_space = false;
    bool lmb = false;
    bool rmb = false;
    bool key_w = false;
    bool key_a = false;
    bool key_s = false;
    bool key_d = false;
    bool key_shift = false;
    bool key_ctrl = false;
    bool key_r = false;
    f32 mouse_dx = 0.0f;
    f32 mouse_dy = 0.0f;
};

struct ScriptEntityState {
    u64 entity_uid = 0;
    std::string name{};
    math::Vec3 position{0.0f, 0.0f, 0.0f};
    math::Vec3 rotation_deg{0.0f, 0.0f, 0.0f};
    math::Vec3 scale{1.0f, 1.0f, 1.0f};
    bool visible = true;
    f32 light_intensity = 0.0f;
    f32 light_range = 8.0f;
    math::Vec3 light_color{1.0f, 0.9f, 0.8f};
    std::string tag{};
    f32 health = 100.0f;
    f32 max_health = 100.0f;
};

struct ScriptRaycastHit {
    bool hit = false;
    u64 entity_uid = 0;
    std::string entity_name{};
    math::Vec3 point{0.0f, 0.0f, 0.0f};
    math::Vec3 normal{0.0f, 1.0f, 0.0f};
    f32 distance = 0.0f;
};

struct ScriptEntityInfo {
    u64 entity_uid = 0;
    std::string name{};
    std::string tag{};
    math::Vec3 position{0.0f, 0.0f, 0.0f};
    math::Vec3 rotation_deg{0.0f, 0.0f, 0.0f};
    math::Vec3 scale{1.0f, 1.0f, 1.0f};
    bool visible = true;
    f32 health = 100.0f;
    f32 max_health = 100.0f;
};

struct ScriptPlayerState {
    math::Vec3 position{0.0f, 0.0f, 0.0f};
    math::Vec3 forward{0.0f, 0.0f, -1.0f};
    f32 health = 100.0f;
    f32 max_health = 100.0f;
    f32 stamina = 100.0f;
};

using ScriptVar = std::variant<f64, bool, std::string>;

struct ScriptHostCallbacks {
    std::function<void(std::string_view)> on_log;
    std::function<void(std::string_view)> on_toast;
    std::function<void(const math::Vec3&, f32)> on_play_sound;

    // Input queries (any key/mouse name: "W", "E", "Space", "Shift", "1", "LMB", "RMB", ...)
    std::function<bool(std::string_view key_name)> is_key_down;
    std::function<bool(std::string_view key_name)> was_key_pressed;

    // Physics & combat
    std::function<ScriptRaycastHit(const math::Vec3& origin, const math::Vec3& dir, f32 max_dist, u64 ignore_uid)> raycast;
    std::function<bool(u64 uid, std::string_view name, const math::Vec3& impulse)> add_impulse;
    std::function<bool(u64 uid, std::string_view name, f32 amount, const math::Vec3& hit_pos, const math::Vec3& dir)> damage_entity;

    // World / entities / prefabs
    std::function<std::optional<ScriptEntityInfo>(u64 uid, std::string_view name_or_tag)> find_entity;
    std::function<std::vector<ScriptEntityInfo>(std::string_view tag)> find_entities_by_tag;
    std::function<bool(u64 uid, std::string_view name, const math::Vec3& pos)> set_entity_pos;
    std::function<bool(u64 uid, std::string_view name, bool visible)> set_entity_visible;
    std::function<u64(std::string_view prefab_name_or_rel, const math::Vec3& pos, f32 yaw_deg)> spawn_prefab;
    std::function<bool(u64 uid, std::string_view name)> destroy_entity;
    std::function<bool(u64 uid, std::string_view name, std::string_view event_fn, std::string_view arg_str, f32 arg_num)> send_event;
    // Actor Graph bridge (nova.signal / nova.broadcast): raises On Signal (tag, value) on the actor given by uid or
    // name, or on every running actor when both are empty. False when nothing received it.
    std::function<bool(u64 uid, std::string_view name, std::string_view tag, f32 value)> actor_signal;

    // Player stats & teleport
    std::function<ScriptPlayerState()> get_player_state;
    std::function<void(f32 hp)> set_player_health;
    std::function<void(f32 amount)> damage_player;
    std::function<void(const math::Vec3& pos)> teleport_player;

    // Global game vars -> HUD/Blueprint bridge + Scene switching + Sandboxed Save/Load + NavMesh
    std::function<void(std::string_view key, const ScriptVar& value)> on_var_changed;
    std::function<bool(std::string_view scene_name_or_rel)> load_scene;
    // Music & mixer (Phase I.1): nova.play_music(path [, fade_s]), nova.stop_music([fade_s]),
    // nova.set_volume(bus, 0..1), nova.get_volume(bus); bus = "master", "music", "sfx", "voice", "ambient", "ui".
    std::function<bool(std::string_view path, f32 fade_s)> play_music;
    std::function<void(f32 fade_s)> stop_music;
    std::function<bool(std::string_view bus, f32 volume)> set_volume;
    std::function<bool(std::string_view bus, f32& out_volume)> get_volume;
    std::function<std::filesystem::path()> get_saves_dir;
    std::function<std::vector<math::Vec3>(const math::Vec3& start, const math::Vec3& goal)> find_path;

    // Game UI & HUD bridge (NOVA-WebUI: World Notifications, Panels, Dynamic PNG/JPG, 3D World Markers)
    std::function<void(std::string_view title, std::string_view subtitle, std::string_view channel,
                       f32 duration_s, std::string_view icon_path)> ui_notify;
    std::function<void(std::string_view panel_name, bool show)> ui_panel;
    std::function<void(std::string_view slot_id, std::string_view image_path)> ui_set_image;
    std::function<void(std::string_view id, std::string_view template_name, const math::Vec3& pos,
                       std::string_view title, f32 progress01, bool clamp_to_edge)> ui_world_marker;
    std::function<void()> ui_clear_markers;

    // Real-Time 3D Volumetric Explosions & Continuous 3D Fire
    std::function<void(const math::Vec3& pos, f32 tnt_kg, f32 radius_m, int preset_id)> trigger_explosion;
    std::function<void(const math::Vec3& pos, f32 radius_m, f32 height_m, int preset_id, f32 duration_sec)> spawn_fire;
    std::function<void(const math::Vec3& pos, f32 radius_m)> extinguish_fire;

    // Localization / String Tables (Phase I.4): nova.loc(key), nova.set_locale(code), nova.get_locale()
    std::function<std::string(std::string_view key)> localize;
    std::function<void(std::string_view code)> set_locale;
    std::function<std::string()> get_locale;
};

struct ScriptInstanceStatus {
    bool loaded = false;
    bool has_error = false;
    std::string last_error{};
    u32 reload_count = 0;
};

enum class ScriptTemplate : u8 {
    SpinHover = 0,
    ProximityDoor,
    FlickerLight,
    LookAtPlayer,
    KeyPickup,
    RaycastShooter,
};

class ScriptEngine {
public:
    ScriptEngine();
    ~ScriptEngine();
    ScriptEngine(const ScriptEngine&) = delete;
    ScriptEngine& operator=(const ScriptEngine&) = delete;

    void set_callbacks(ScriptHostCallbacks cb);

    // Clears all running script instances & global game variables (e.g. when stopping Play mode).
    void reset_instances();

    // Shared global game variable store (accessible by all scripts via nova.set_var / nova.get_var).
    void set_var(const std::string& key, ScriptVar value);
    [[nodiscard]] std::optional<ScriptVar> get_var(std::string_view key) const;
    void clear_vars();
    [[nodiscard]] const std::unordered_map<std::string, ScriptVar>& vars() const noexcept { return vars_; }

    // Sandboxed JSON save/load of global game variables + player state inside get_saves_dir()/<slot>.nova.save.json
    bool save_game(std::string_view slot_name);
    bool load_game(std::string_view slot_name);

    // Ensures `entity_uid` has a loaded instance of `script_path`, hot-reloading automatically
    // if the file's mtime changed on disk. Returns true if ready to run.
    bool ensure_loaded(u64 entity_uid, const std::filesystem::path& script_path, bool force_reload = false);

    // Runs `on_start(self)` (first time / after hot-reload) and `on_update(self, dt)` in a sandboxed pcall.
    // Returns true if `entity` was modified or ran cleanly without error.
    bool tick_entity(ScriptEntityState& entity, const std::filesystem::path& script_path,
                     const math::Vec3& player_pos, const ScriptInputState& input,
                     f32 dt, f32 elapsed_time, bool allow_hot_reload_check = true);

    // Invokes a named Smart Actor Lua callback (e.g. `on_interact(self)`, `on_damage(self, dmg)`,
    // `on_trigger_enter(self)`, `on_signal(self, action)`) safely in its sandboxed environment.
    bool fire_event(ScriptEntityState& entity, const std::filesystem::path& script_path,
                    std::string_view event_fn, std::string_view arg_str, f32 arg_num,
                    const math::Vec3& player_pos, f32 elapsed_time);

    void remove_entity(u64 entity_uid);

    // Evaluates an inline Lua snippet (useful for unit tests & AI console commands).
    bool run_string(std::string_view code, std::string* out_error = nullptr);

    [[nodiscard]] ScriptInstanceStatus status_of(u64 entity_uid) const;
    [[nodiscard]] usize active_instance_count() const noexcept { return instances_.size(); }

    // Hard cap on bytes the Lua VM may hold. Allocations past the cap fail inside the VM, which raises
    // a catchable "not enough memory" error in the running script instead of exhausting the process.
    static constexpr usize kDefaultMemoryLimitBytes = 256ull * 1024ull * 1024ull;
    void set_memory_limit(usize bytes) noexcept { mem_.limit = bytes; }
    [[nodiscard]] usize memory_limit() const noexcept { return mem_.limit; }
    [[nodiscard]] usize memory_used() const noexcept { return mem_.used; }

    // Generates clean, well-commented AI-friendly starter Lua scripts!
    [[nodiscard]] static const char* template_filename(ScriptTemplate t) noexcept;
    [[nodiscard]] static const char* template_source(ScriptTemplate t) noexcept;

    // Internal accessors for C-function bindings
    [[nodiscard]] ScriptHostCallbacks& callbacks() noexcept { return callbacks_; }
    [[nodiscard]] u64 current_entity_uid() const noexcept { return current_entity_uid_; }

private:
    struct Instance {
        std::filesystem::path path{};
        std::filesystem::file_time_type last_mtime{};
        int env_ref = -1; // Lua registry ref to per-entity isolated environment table
        bool started = false;
        bool has_error = false;
        std::string last_error{};
        u32 reload_count = 0;
    };

    void init_vm();
    void shutdown_vm();
    void push_entity_table(const ScriptEntityState& e, const math::Vec3& player_pos,
                           const ScriptInputState& input, f32 elapsed_time);
    void read_entity_table(ScriptEntityState& e, int table_idx);
    void release_instance_env(Instance& inst);
    static void* budget_alloc(void* ud, void* ptr, std::size_t osize, std::size_t nsize) noexcept;

    lua_State* L_ = nullptr;
    struct MemoryBudget {
        usize used = 0;
        usize limit = kDefaultMemoryLimitBytes; // 0 = unlimited
    } mem_{}; // address passed to the Lua allocator; ScriptEngine is non-copyable/non-movable
    ScriptHostCallbacks callbacks_{};
    std::unordered_map<u64, Instance> instances_;
    std::unordered_map<std::string, ScriptVar> vars_;
    u64 current_entity_uid_ = 0;
    f32 hot_reload_accum_ = 0.0f;
};

} // namespace nova::scripting
