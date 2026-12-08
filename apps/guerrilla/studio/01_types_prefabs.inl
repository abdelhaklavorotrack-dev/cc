#pragma once

// NOVA Craft — Built-In Zero-Restart Live 2K Studio Panel UI & 3D Transform Gizmos
// - Drag & Drop PBR Assets directly onto the 3D terrain/scene (plus OS Windows Explorer .glb / .png / 2x2 atlas drop!)
// - 3D Interactive Move [W] / Rotate [E] / Scale [R] Viewport Gizmos + Wireframe Selection Box
// - Live 120 FPS UV & PBR Texture Editor (Tile, Offset, Rotation, World-Lock UV, NOVA PRISM Steep POM Depth, Normal, Roughness, Tint)
// - Instant ▶ PLAY / ⏹ STOP state snapshotting + Undo (Ctrl+Z) + Save (.nova.json)

#include "nova/anim/anim_io.hpp"
#include "../scene_container.hpp"
#include "nova/anim/anim_library.hpp"
#include "nova/audio/spatial_audio.hpp"
#include "nova/audio/audio_file.hpp"
#include "nova/core/log.hpp"
#include "nova/math/math.hpp"
#include "nova/physics/cloth.hpp"
#include "nova/physics/explosion.hpp"
#include <chrono>
#include "nova/physics/liquid.hpp"
#include "nova/physics/rigid_body_world.hpp"
#include "nova/physics/rigid_body_emitter.hpp"
#include "nova/physics/disintegration.hpp"
#include "nova/physics/active_ragdoll.hpp"
#include "nova/physics/fracture_bridge.hpp"
#include "nova/physics/jolt_buoyancy.hpp"
#include "nova/physics/whitewater.hpp"
#include "nova/platform/input.hpp"
#include "nova/editor/asset_vfs.hpp"
#include "nova/editor/commands.hpp"
#include "nova/editor/log_buffer.hpp"
#include "nova/editor/thumbnail_cache.hpp"
#include "nova/renderer/asset_exporter.hpp"
#include "nova/renderer/lod.hpp"
#include "nova/renderer/mesh.hpp"
#include "nova/renderer/model.hpp"
#include "nova/renderer/nova_ui.hpp"
#include "nova/renderer/poly_mesh.hpp"
#include "nova/renderer/retopo.hpp"
#include "nova/renderer/procedural_pbr.hpp"
#include "nova/renderer/ui_overlay.hpp"
#include "nova/renderer/vgeo.hpp"
#include "nova/renderer/water.hpp"
#include "nova/renderer/grid_material_box.hpp"
#include "nova/renderer/smart_building.hpp"
#include "nova/renderer/world_renderer.hpp"
#include "nova/gameplay/pawn_system.hpp"
#include "nova/gameplay/ai_pawn.hpp"
#include "nova/rig/auto_rig_human.hpp"
#include "nova/core/fs_atomic.hpp"
#include "nova/editor/ui_layout.hpp"
#include "nova/editor/guid_remap.hpp"
#include "nova/editor/snapshot_history.hpp"
#include "nova/editor/field_overrides.hpp"
#include "nova/gameplay/actor/actor_overrides.hpp"
#include "nova/world/actor_runtime.hpp"
#include "nova/world/actor_behaviors.hpp"
#include "nova/scripting/script_engine.hpp"
#include "audio_device.hpp"
#include "clay_test_scene.hpp"
#include "district_strike.hpp"
#include "file_dialog.hpp"
#include "shader_benchmark_scene.hpp"
#include "village_scene.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <format>
#include <fstream>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#ifdef NOVA_WITH_SKINTOKENS
#include <skintokens/skintokens.hpp>
#endif

namespace nova::craft {

using math::Mat4;
using math::Vec2;
using math::Vec3;
using math::Vec4;

enum class GizmoMode : u8 { Move = 0, Rotate = 1, Scale = 2 };
enum class WindowAction : u8 { None = 0, Minimize, ToggleMaximize, ToggleFullscreen, Close };
enum class EyedropperMode : u8 {
    None = 0,
    DisintegratorTarget, // Pick ANY Character / Mesh / GLB in Viewport or Outliner to dissolve
    EmitterSourceMesh,   // Pick ANY Mesh / GLB as Emitter source geometry
    EmitterSurfaceMesh,  // Pick ANY Mesh as MeshSurface emission target
    EmitterForceObject,  // Pick ANY Scene Object for Rigid Body -> Forces (Include / Exclude list!)
    EntityTagCopy,       // Suck / copy Tag directly from ANY clicked entity
};

enum class EntityKind : u8 { Mesh = 0, Plane, Terrain, PointLight, Water, Cloth, DestructibleWall, CineCamera, PlayerPawn, GridBox, RigidEmitter, Disintegrator };
enum class LeftTab : u8 { Scene = 0, Files = 1, Tasks = 2 };
enum class OutlinerFilter : u8 { All = 0, Visible = 1, Hidden = 2 };
enum class ImportScaleMode : u8 { Smart = 0, Real1to1 = 1, Fit2m = 2, Fit80m = 3 };

struct RenderControls {
    f32 lod_pixel_error = 1.6f;
    u32 texture_quality = 0u;         // 0 Auto (by VRAM), 1 Ultra (full), 2 High 2048, 3 Medium 1024, 4 Low 512
    bool texture_streaming = true;    // mip streaming by distance within a VRAM budget (render item 4.B)
    bool vsync = true;                // editor present mode: on = capped to the display refresh, off = uncapped (MAILBOX)
    bool mesh_streaming = true;       // far meshes keep only their coarsest LOD in VRAM (render item 6)
    bool frustum_culling = true;
    bool ray_tracing = true;
    bool pure_rt = false;             // Pure RT: every light term ray traced (multi-ray shadows, 4-ray GI, RT reflections,
                                      // no screen-space AO / colour bleed). Applies on top of ray_tracing, not with PT.
    bool path_tracing = false;        // NOVA Real-Time & Reference Path Tracer (F10)
    bool nextgen_pt = false;          // Standalone NextGenRenderer Path Tracer (Ctrl+F10)
    bool nextgen_dlss_rr = true;      // Use NVIDIA DLSS Ray Reconstruction in NextGen real-time mode (falls back to SVGF)
    bool nextgen_dlss_rr_active = false; // Live status reported by NextGenRenderer::stats().dlss_rr_active
    u32  nextgen_rr_quality = 2u;     // DLSS-RR trace resolution: 0 Native, 1 Quality, 2 Balanced, 3 Performance, 4 Ultra Perf
    bool nextgen_furnace = false;     // NextGenRenderer live White Furnace check (auto-Reference, grey <1%)
    u32  nextgen_mis = 0u;            // 0 = Balanced MIS, 1 = Light Sampling Only, 2 = BSDF Sampling Only
    u32  nextgen_spp_display = 0u;    // Live accumulated SPP reported by NextGenRenderer in Reference mode
    bool nextgen_smart_vol = false;         // NOVA Smart Focus / Posing Volume PT (priority ray/bounce budget)
    u32  nextgen_smart_vol_mode = 0u;       // 0 = Camera Cone, 1 = Selected Actor
    f32  nextgen_smart_vol_radius = 10.0f;  // Focus radius in meters (default 10m)
    f32  nextgen_smart_vol_cone = 120.0f;   // Focus cone angle in degrees (default 120 deg)
    bool nextgen_smart_vol_2x = false;      // Hero 2x SPP inside focus volume (1 SPP outside)
    bool nextgen_smart_vol_preview = false; // Subtle 3D cyan holographic focus boundary ring
    bool pt_restore = true;           // NOVA CARR: contact-shadow restoring, converges to ground truth when still
    bool pt_denoise = true;           // true = Real-Time PT (Dual-Stream + Radiance Cache); false = Raw Reference (Shift+F10)
    u32 pt_max_bounces = 5;           // 1..8 indirect bounces
    u32 pt_samples_per_frame = 4u;    // 1..8 SPP/frame in Unbiased Reference PT (Cycles/Arnold Clean Mode)
    // Hybrid RT controls (Render tab -> Ray Tracing & Path Tracing)
    u32 pt_motion_bounces = 7u;       // bounce cap while moving: 7 = same as still (no flash), lower = faster but flashes
    f32 pt_firefly_clamp = 3.0f;      // white-dot (firefly) luminance cap for glass caustics, 0 = off
    f32 rt_indirect = 1.0f;           // GI / sky-light intensity scale
    f32 rt_gi_distance = 16.0f;       // metres a GI ray may travel before it reads the sky
    f32 rt_ao_radius = 0.9f;          // metres
    u32 rt_gi_rays = 4u;              // GI rays per pixel per frame (1..4)
    bool rt_reflections = true;       // ray-traced water reflections
    renderer::AntiAliasing anti_aliasing = renderer::AntiAliasing::TAA;
    renderer::Upscaler upscaler = renderer::Upscaler::Off;
    renderer::UpscaleQuality upscale_quality = renderer::UpscaleQuality::Quality;
    u32 rt_debug_view = 0; // 0: Final Lit, 3: Pure RT GI, 1: RT Shadows, 2: RT AO
    bool player_collision = true;     // Global Player Collision System ON/OFF (F8)
    bool collide_when_hidden = false; // If false, hiding an entity [H] also lets the player walk through it; if true, hidden entities with COL:ON act as invisible barriers!
};

// One render mode at a time. RenderControls keeps independent flags (older code and hotkeys toggle them
// directly); these helpers are the single place that reads and switches the active mode.
enum class RenderMode : u8 { Raster = 0, HybridRT = 1, PureRT = 2, PathTracing = 3, NextGenPT = 4 };

[[nodiscard]] inline RenderMode render_mode_of(const RenderControls& rc) noexcept {
    if (rc.nextgen_pt) return RenderMode::NextGenPT;
    if (rc.path_tracing) return RenderMode::PathTracing;
    if (!rc.ray_tracing) return RenderMode::Raster;
    return rc.pure_rt ? RenderMode::PureRT : RenderMode::HybridRT;
}

inline void set_render_mode(RenderControls& rc, RenderMode m) noexcept {
    rc.nextgen_pt = (m == RenderMode::NextGenPT);
    rc.path_tracing = (m == RenderMode::PathTracing);
    rc.ray_tracing = (m != RenderMode::Raster);
    rc.pure_rt = (m == RenderMode::PureRT);
    if (m == RenderMode::PathTracing || m == RenderMode::NextGenPT) rc.rt_debug_view = 0u;
}

[[nodiscard]] inline const char* render_mode_name(RenderMode m) noexcept {
    switch (m) {
    case RenderMode::Raster: return "Raster";
    case RenderMode::HybridRT: return "Hybrid RT";
    case RenderMode::PureRT: return "Pure RT";
    case RenderMode::PathTracing: return "Path Tracing";
    case RenderMode::NextGenPT: return "NextGen PT";
    }
    return "?";
}

[[nodiscard]] inline const char* render_mode_summary(RenderMode m) noexcept {
    switch (m) {
    case RenderMode::Raster: return "Shadow map + screen-space AO/GI. Fastest.";
    case RenderMode::HybridRT: return "RT shadows, AO, GI & reflections + raster fallbacks.";
    case RenderMode::PureRT: return "All lighting ray traced: 4+ shadow rays, 4 GI rays, no SSAO.";
    case RenderMode::PathTracing: return "Multi-bounce path tracer (real-time or reference).";
    case RenderMode::NextGenPT: return "Standalone NextGen path tracer (SVGF / DLSS-RR).";
    }
    return "";
}

struct TaskRecord {
    std::string filename;
    std::string status; // "CACHE", "VGEO", "LOD", "CANCEL", "ERR"
    std::string detail;
    f64 seconds = 0.0;
    bool ok = true;
};

struct RecentFile {
    std::filesystem::path path;
    std::string filename;
    usize tris = 0;
};

// Smart Scale solver: keeps realistic assets (0.10m..250m) at exact 1:1 meters instead of shrinking cities to 1.85m!
inline f32 compute_import_scale(f32 max_dim, ImportScaleMode mode, f32 override_val = 0.0f) noexcept {
    if (override_val > 0.0f) return override_val;
    const f32 d = std::max(max_dim, 1e-4f);
    switch (mode) {
        case ImportScaleMode::Real1to1: return 1.0f;
        case ImportScaleMode::Fit2m:    return 2.0f / d;
        case ImportScaleMode::Fit80m:   return 80.0f / d;
        case ImportScaleMode::Smart:
        default:
            if (d < 0.10f) return 2.0f / d;       // tiny millimeter export -> 2m
            if (d > 250.0f) return 120.0f / d;    // giant cm/mm city export -> navigable 120m world
            return 1.0f;                          // authentic 1:1 real-world meters!
    }
}

struct SkyConfig {
    f32 sun_hour = 15.65f;
    f32 sun_azimuth = 138.0f;      // Full 0..360 deg compass rotation for the 360 Dynamic Sky Dome!
    f32 sun_tilt = 58.0f;          // Max noon solar elevation (15..88 deg latitude inclination)
    bool dynamic_360_sky = true;   // Auto-sync physical sun/moon/sky/ambient lighting across full 24h & 360 deg!
    bool animate_day_cycle = false;// Live 24h celestial orbit time-lapse
    f32 day_cycle_speed = 0.45f;   // Hours per second when Live 24h Orbit is ON
    f32 sun_intensity = 3.35f;    Vec3 sun_color{1.0f, 0.86f, 0.66f};
    Vec3 sky_zenith{0.10f, 0.28f, 0.74f};
    Vec3 sky_horizon{0.46f, 0.66f, 0.90f};
    Vec3 ground_color{0.32f, 0.28f, 0.23f};
    f32 ambient = 0.64f;
    f32 fog_density = 0.00050f;
    f32 exposure = 0.72f;
    f32 sky_gain = 1.14f;
    // Pure-Sky / Hillaire 2020 live atmosphere & 3-layer cloud controls:
    f32 atmo_air = 1.00f;
    f32 atmo_dust = 1.00f;
    f32 atmo_ozone = 1.00f;
    f32 cloud_coverage = 0.52f;
    f32 cloud_size = 1.00f;
    f32 cloud_spread = 1.00f;
    f32 cloud_altitude = 1.80f;
    f32 cloud_density = 1.00f;
    f32 bloom = 0.06f;
    f32 saturation = 1.00f;
    int preset_id = 0; // 0=Golden Hour, 1=Day, 2=Sunset, 3=Night, 4=Studio, 5=Neutral, 6=Overcast, 7=Runway Sunset
    // Pure Blender-4 Filmic AgX Photographic Defaults (100% true-color, silky shadows, zero fake split-tone!)
    f32 auto_exposure = 0.15f;
    f32 lumina_living = 0.00f;
    f32 temperature = 0.0f;
    f32 tint = 0.0f;
    f32 contrast = 1.00f;
    f32 shadow_lift = 0.00f;
    f32 sun_softness = 0.00465f; // solar disc angular radius in radians (0.00465 = the real sun; also sets RT shadow softness)
    f32 shadow_samples = 1.0f;   // RT shadow rays per pixel per frame (1-16), like Unreal's light "Samples Per Pixel"
    int tonemap_mode = 3; // 0=AgX (True Color), 1=ACES Filmic, 2=PBR Neutral, 3=NOVA Look (default identity)
    // Universal 360 HDRI / EXR Environment Map (.hdr, .exr, .pfm, .rgbe, .pic, .dds, 16-bit/8-bit panoramas)
    std::string hdri_path;
    f32 hdri_intensity = 1.00f;    // user multiplier (1 = calibrated)
    f32 hdri_calibration = 1.00f;  // automatic: brings any HDRI file's exposure to the engine's daylight scale
    f32 hdri_rotation_deg = 0.0f;
    f32 hdri_backdrop_blur = 0.0f;
    f32 hdri_bg_brightness = 1.00f;
    // Raster Horizon Skylight AO + Global World-Space Smart Weathering style weights
    f32 contact_ao_strength = 0.70f;
    f32 weather_edge_wear = 1.00f;
    f32 weather_rain_streaks = 1.00f;
    f32 weather_ground_dirt = 1.00f;
    f32 weather_cavity_grime = 1.00f;
};

// ---- Entity rotation convention (single source of truth for render, gizmo, inspector and physics)
// R = Ry(yaw) * Rx(pitch) * Rz(roll), column vectors, right-handed, degrees.
[[nodiscard]] inline math::Quat studio_euler_to_quat(const Vec3& deg) noexcept {
    const math::Quat qx = math::axis_angle(Vec3{1, 0, 0}, math::radians(deg.x));
    const math::Quat qy = math::axis_angle(Vec3{0, 1, 0}, math::radians(deg.y));
    const math::Quat qz = math::axis_angle(Vec3{0, 0, 1}, math::radians(deg.z));
    return math::normalize(qy * qx * qz);
}
[[nodiscard]] inline Vec3 studio_quat_to_euler(const math::Quat& q) noexcept {
    const physics::Mat3 R = physics::quat_to_mat3(math::normalize(q));
    // m[row][col] = R.c[col].row ; m12 = -sin(pitch), m02 = sin(yaw)cos(pitch), m22 = cos(yaw)cos(pitch),
    // m10 = cos(pitch)sin(roll), m11 = cos(pitch)cos(roll)
    const f32 sp = std::clamp(-R.c[2].y, -1.0f, 1.0f);
    const f32 pitch = std::asin(sp);
    f32 yaw = 0.0f, roll = 0.0f;
    if (std::abs(sp) < 0.99995f) {
        yaw = std::atan2(R.c[2].x, R.c[2].z);
        roll = std::atan2(R.c[0].y, R.c[1].y);
    } else {
        yaw = std::atan2(-R.c[0].z, R.c[0].x); // gimbal lock: fold roll into yaw
    }
    auto clean = [](f32 d) { const f32 r = std::round(d * 1000.0f) * 0.001f; return (r == -0.0f) ? 0.0f : r; };
    return {clean(math::degrees(pitch)), clean(math::degrees(yaw)), clean(math::degrees(roll))};
}

enum class SmartActorRole : u8 {
    None = 0,
    ExplosiveBarrel,
    InteractiveDoor,
    TacticalCover,
    SecurityTurret,
    CustomPrefab,
    KeypadSwitch,
    TriggerZone,
    EnemyGuard,
    MedkitPickup,
    ElevatorPlatform,
};

enum class SmartLinkAction : u8 {
    Toggle = 0,     // Toggle Door / Light / Turret
    UnlockAndOpen,  // Unlock & Open a Locked Door
    LockAndClose,   // Close & Lock a Door
    Detonate,       // Detonate an Explosive Smart Actor
    ToggleLight,    // Switch Point/Spot Light visibility
    AlertAI,        // Wireless radio alarm to nearby Smart AI
    SpawnAmbushAI,  // Spawn a Smart AI guard at the target location
};

struct SmartActorData {
    bool enabled = false;
    SmartActorRole role = SmartActorRole::None;
    std::string prefab_path{};        // Relative path in Assets/Prefabs/*.nova.prefab.json
    u32 prefab_instance_id = 0u;      // Unique per-instance ID
    u64 override_mask = 0u;           // fields this instance overrides (bits of Studio::smart_override_fields)
    bool overrides_known = false;     // false: older scene without a saved mask

    // Exposed Gameplay Parameters (Unity/UE Prefab Overrides)
    f32 max_health = 100.0f;
    f32 health = 100.0f;
    bool destructible = false;
    bool explosive = false;
    f32 blast_radius = 8.0f;
    f32 blast_tnt_kg = 5.0f;
    bool destroyed = false;

    // Interactive / Trigger / Door
    bool interactable = false;
    std::string interact_prompt = "Interact";
    f32 trigger_radius = 2.8f;
    bool auto_trigger = false;
    bool locked_actor = false;
    bool door_sliding = false;
    f32 open_amount = 95.0f;          // degrees (hinged) or meters (sliding)
    f32 open_speed = 3.4f;
    bool is_open = false;
    f32 state_t = 0.0f;
    Vec3 rest_pos{0.0f, 0.0f, 0.0f};
    Vec3 rest_rot{0.0f, 0.0f, 0.0f};
    bool rest_captured = false;

    // GTA Smart Objects & Uncharted Traversal Markup
    bool ai_cover_slot = false;
    bool vaultable = false;
    f32 scan_arc_deg = 60.0f;
    f32 scan_range = 15.0f;
    f32 scan_speed = 1.2f;
    std::string ai_pawn_asset{};      // Enemy Guard: .nova.pawn.json it spawns as (Assets-relative); empty = default
    nova::gameplay::actor::AiBrainSettings ai_brain{}; // Enemy Guard: perception, combat, patrol path, flee (Phase G)
    f32 scan_phase = 0.0f;
    bool alert_active = false;
    f32 alert_cooldown = 0.0f;
    std::string mesh_tag{};           // Built-in mesh identifier for lossless .nova.prefab.json reload

    // Unreal/Frostbite Event Wiring (Sender -> Primary + Secondary Target + Delay Timer, zero code!)
    u64 link_target_guid = 0u;
    u64 link_target_guid_2 = 0u;
    SmartLinkAction link_action = SmartLinkAction::UnlockAndOpen;
    f32 signal_delay_sec = 0.0f;      // Optional timed delay before firing (e.g. 2.0s bomb/door countdown!)
    f32 pending_delay_t = 0.0f;
    bool delay_armed = false;
    Vec3 delay_player_pos{0.0f, 0.0f, 0.0f};
    bool trigger_one_shot = true;
    bool trigger_fired = false;
    bool was_inside_trigger = false;
    // Play only (never saved): this actor has an authored Actor Studio graph, which makes its decisions while the
    // built-in components execute them. Set by spawn_play_actor_graphs(), cleared with the Play snapshot.
    bool graph_driven = false;
    bool operator==(const SmartActorData&) const = default;
};

// ---- Optional entity component (entity unification plan, step 3.3) ----
// Held on the heap: an entity pays one pointer for each component it does not use (lights do not carry
// emitter, cloth or terrain data any more, which halves the size of undo / Play snapshots).
// Reading an absent component returns the default values, exactly what every entity carried before, so no
// behaviour changes. Writing through a non-const entity creates the component. trim() drops a component that
// equals its defaults again (Studio::sync_entity_identity does this once per frame).
template <class T>
class EntityComponent {
public:
    EntityComponent() = default;
    EntityComponent(const EntityComponent& o) : p_(o.p_ ? std::make_unique<T>(*o.p_) : nullptr) {}
    EntityComponent(EntityComponent&&) noexcept = default;
    EntityComponent& operator=(const EntityComponent& o) {
        if (this != &o) p_ = o.p_ ? std::make_unique<T>(*o.p_) : nullptr;
        return *this;
    }
    EntityComponent& operator=(EntityComponent&&) noexcept = default;
    EntityComponent& operator=(const T& v) {
        p_ = std::make_unique<T>(v);
        return *this;
    }

    [[nodiscard]] bool has() const noexcept { return p_ != nullptr; }
    [[nodiscard]] T& get() {
        if (!p_) p_ = std::make_unique<T>();
        return *p_;
    }
    [[nodiscard]] const T& get() const noexcept { return p_ ? *p_ : defaults(); }
    T* operator->() { return &get(); }
    const T* operator->() const noexcept { return &get(); }
    T& operator*() { return get(); }
    const T& operator*() const noexcept { return get(); }
    void reset() noexcept { p_.reset(); }
    // Drops the component when it holds nothing but defaults. Returns true if it was dropped.
    bool trim() {
        if (p_ && *p_ == defaults()) {
            p_.reset();
            return true;
        }
        return false;
    }
    [[nodiscard]] static const T& defaults() noexcept {
        static const T d{};
        return d;
    }
    // Value comparison: an absent component equals one that holds only defaults (trim() never changes ==).
    [[nodiscard]] friend bool operator==(const EntityComponent& a, const EntityComponent& b) {
        return a.p_ == b.p_ || a.get() == b.get();
    }

private:
    std::unique_ptr<T> p_;
};

// ---- Component groups of CraftEntity (entity unification plan, step 3.2) ----
// Fields that belong to one kind of entity live together; later steps make them optional components.
struct EntityPhysics {
    physics::BodyType body_type = physics::BodyType::Static;
    physics::ShapeType shape = physics::ShapeType::Box;
    physics::PhysicsMaterialPreset material = physics::PhysicsMaterialPreset::Wood;
    f32 mass = 0.0f; // <= 0 -> Smart Auto-Mass from Volume * Material Density
    f32 friction = 0.45f;
    f32 restitution = 0.18f;
    f32 gravity_scale = 1.0f;
    bool is_trigger = false;
    bool ccd = true;
    bool lock_rot_xz = false;
    bool start_sleeping = false;
    std::vector<Vec3> hull_points; // Exact local convex vertices for Jolt ConvexHullShape (Voronoi shards!)
    physics::BodyId body_id = physics::kInvalidBody;
    bool operator==(const EntityPhysics&) const = default;
};

struct EntityLight {
    renderer::LightType type = renderer::LightType::Point;
    renderer::IesProfile ies = renderer::IesProfile::None;
    Vec3 color{1.0f, 0.68f, 0.32f};
    f32 intensity = 16.0f;
    f32 range = 16.0f;
    f32 radius = 0.16f; // Emitter radius (Point/Spot) or Rect half-width (m)
    f32 height = 0.60f; // Rect half-height (m)
    f32 inner_deg = 22.0f; // Spot inner half-angle (deg)
    f32 outer_deg = 44.0f; // Spot outer half-angle (deg)
    bool shadows = true; // Hardware RT MegaLights soft area shadow
    bool operator==(const EntityLight&) const = default;
};

struct EntityTerrain {
    f32 size = 120.0f;
    f32 amp = 16.0f;
    f32 freq = 0.032f;
    f32 seed = 42.0f;
    u32 grid = 129u;
    world::TerrainPreset preset = world::TerrainPreset::Alpine;
    world::TerrainShaderMode shader_mode = world::TerrainShaderMode::PaintedBiome;
    bool alpine_shader = true; // legacy compat: true when PaintedBiome or WorldAlpine; false = PBR material
    bool operator==(const EntityTerrain&) const = default;
};

struct EntityCamera {
    f32 focal_mm = 35.0f;
    f32 aperture = 2.8f;
    f32 focus_dist = 8.0f;
    f32 dof_strength = 0.0f;
    renderer::SensorFormat sensor = renderer::SensorFormat::FullFrame35mm;
    bool operator==(const EntityCamera&) const = default;
};

struct EntityPawnSpawn {
    f32 walk_speed = 4.6f;
    f32 sprint_speed = 8.5f;
    f32 eye_height = 1.65f;
    bool third_person = false;
    f32 tps_distance = 3.8f;
    bool active_spawn = true;
    bool operator==(const EntityPawnSpawn&) const = default;
};

struct CraftEntity {
    u64 guid = 0; // Stable FrostEd-style entity GUID (auto-generated on inspect/save)
    std::string name;
    std::string tag = "Default";
    std::string layer = "Default";
    EntityKind kind = EntityKind::Mesh;
    renderer::MeshId mesh;
    renderer::VGeoId vgeo;
    renderer::MaterialId material;
    std::optional<renderer::PolyMesh> poly_mesh; // Live editable quad/n-gon mesh for 3D MODEL mode!
    // Multi-material editable meshes: one GPU mesh per PolyMesh material slot. Slot 0 is `mesh`/`material`;
    // slots 1.. are drawn as extra items. Colours carry the source vertex colour / procedural material id.
    std::vector<renderer::MeshId> poly_slot_meshes;
    std::vector<renderer::MaterialId> poly_slot_materials;
    std::vector<Vec4> poly_slot_colors;
    Vec3 position{0, 0, 0};
    Vec3 rotation_deg{0, 0, 0}; // pitch (X), yaw (Y), roll (Z)
    math::Quat rotation_quat{0, 0, 0, 1};
    bool use_quat_rotation = false; // Exact Jolt quaternion sync (zero Euler-order drift on asset-frame fracture meshes!)
    Vec3 quat_src_deg{0, 0, 0};     // rotation_deg at the moment rotation_quat was written; any later Euler edit wins
    Vec3 scale{1, 1, 1};
    Vec3 local_center{0, 0, 0};
    Vec3 half_extents{0.5f, 0.5f, 0.5f};
    Vec2 uv_tile{1.0f, 1.0f};
    Vec2 uv_offset{0.0f, 0.0f};
    f32 uv_rotation_deg = 0.0f;
    f32 pom_depth = 0.024f;
    bool world_lock_uv = true;
    bool two_sided = false;
    bool casts_shadow = true;
    bool visible = true;        // hide/show entity completely (skips raster + RT TLAS + shadows + selection!)
    bool locked = false;        // prevent accidental click/move/delete
    bool scale_uniform = true;  // Link XYZ proportional scaling
    bool expanded = false;      // Outliner expand state for multi-layer VGEO assets
    u64 vgeo_slice_mask = ~0ull;     // Per-material-layer RENDER visibility bitmask for VGEO assets
    u64 vgeo_collision_mask = ~0ull; // Per-material-layer PHYSICS collision bitmask (independent of render visibility!)
    std::vector<std::string> vgeo_layer_names;
    std::vector<Vec3> vgeo_layer_colors;
    std::string source_path;    // Original .glb/.gltf path in Assets/Models/ for scene Save/Load & Content Browser link
    std::string material_path;  // Assigned .nova.mat.json path in Assets/Materials/ for Inspector & Content Browser link
    f32 native_scale_inv = 1.0f; // 1 / auto_scale so [1:1 REAL] snaps back to authentic file meters
    bool is_static_village = false; // village base mesh (already world-positioned; transform defaults to identity)
    bool has_collider = true;
    bool use_complex_collision = false; // Exact per-triangle Jolt MeshShape BVH (shared/instanced across city assets!)
    bool float_on_water = false;        // 1-Click Archimedes Buoyancy on any Water Surface!
    f32 buoyancy_density = 380.0f;      // kg/m^3 (<1000 floats like bottle/wood, >1000 sinks like steel/stone!)
    bool water_buoyancy_enabled = true; // 1-Click toggle on EntityKind::Water surfaces!
    EntityPhysics phys{}; // Rigid body + collider (Jolt).
    u32 fracture_asset_slot = ~0u;          // Index into studio fracture_placed_instances_ (if part of FractureSystem)
    u32 fracture_piece_idx = ~0u;           // Piece index inside FractureAsset
    EntityComponent<renderer::GridBoxConfig> grid_box_cfg; // Native NOVA Grid Material Box parameters (used when kind == EntityKind::GridBox)
    // Hierarchy (entity unification plan, step 3.4). position / rotation / scale stay the WORLD transform, so every
    // system keeps reading them as before; Studio::update_entity_hierarchy keeps children attached to their parent.
    u64 parent_guid = 0u;              // 0 = root
    Mat4 hier_local = Mat4::identity();      // runtime: transform relative to the parent (not saved)
    Mat4 hier_last_world = Mat4::identity(); // runtime: world transform after the last hierarchy pass
    bool hier_valid = false;                 // runtime: hier_local matches the current parent
    u32 group_id = 0; // non-zero links multi-primitive imported .glb models so Move/Rotate/Scale transforms all parts together!
    // Dynamic Clustered Forward+ / MegaLights RT light properties (used when kind == EntityKind::PointLight)
    EntityComponent<EntityLight> light; // Point / Spot / Rect light (kind == PointLight).
    // Terrain procedural & sculptable heightfield parameters (used when kind == EntityKind::Terrain)
    EntityComponent<EntityTerrain> terrain; // Procedural terrain (kind == Terrain).
    // Placeable Unreal-style Cine Camera Actor properties (used when kind == EntityKind::CineCamera)
    EntityComponent<EntityCamera> camera; // Cine camera lens (kind == CineCamera).
    // Placeable Unreal-style Player Pawn / PlayerStart properties (used when kind == EntityKind::PlayerPawn)
    EntityComponent<EntityPawnSpawn> pawn; // Player spawn settings (kind == PlayerPawn).
    // AI-First Sandboxed Lua 5.4 Gameplay Script Component (Zero-Compile Instant Hot-Reload)
    std::string script_path{};      // Relative to Assets root (e.g. "Scripts/spin_hover.lua") or absolute path
    bool script_enabled = true;
    bool script_run_in_editor = false;
    // Persistent XPBD Cloth properties (saved/loaded in .nscene ENTX when kind == EntityKind::Cloth)
    struct ClothSavedProps {
        bool saved = false;
        u32 fabric_type = 0;
        u32 color_idx = 0;
        u32 grid_res = 44;
        u32 pin_mode = 0;
        bool horizontal = true;
        f32 uv_tile = 5.0f;
        f32 mass = 0.62f;
        f32 stiffness = 0.98f;
        f32 bending = 0.22f;
        f32 damping = 0.011f;
        f32 pin_slack = 0.025f;
        f32 gravity_y = -7.2f;
        f32 wind_strength = 2.85f;
        f32 wind_turbulence = 0.95f;
        f32 wind_yaw_deg = 32.0f;
        f32 wind_pitch_deg = 14.0f;
        bool sync_scene_wind = false;
        bool self_collision = true;
        bool strain_limiting = true;
        bool tethers = true;
        f32 friction = 0.22f;
        bool operator==(const ClothSavedProps&) const = default;
    };
    EntityComponent<ClothSavedProps> cloth;
    // NOVA Rigid Body Emitter Pro (single Outliner entity managing up to 4,000 Jolt bodies!)
    struct RigidEmitterData {
        physics::RigidEmitterConfig cfg{};
        u8 mesh_preset = 0u; // 0=Cube, 1=Sphere, 2=Cylinder, 3=Cone, 4=Torus, 5=Crate, 6=Custom
        renderer::MeshId emit_mesh{};
        renderer::MaterialId emit_material{};
        std::string emit_material_path;
        std::string source_label = "Cube";
        bool casts_shadow = true;
        // Phase 2 Pro: Multi-Mesh Weighted Pool, Color Palettes, Mesh Surface, Cache & Physics Brush
        bool multi_mesh_mode = false;
        std::array<u8, 6> multi_weights{10u, 10u, 6u, 5u, 4u, 0u};
        bool color_variation = false;
        u8 color_palette = 0u; // 0=Pastels, 1=Jewel, 2=Metals, 3=Industrial
        std::string surface_source_label;
        bool cache_autoplay = false;
        bool brush_mode = false;
        f32 brush_radius = 0.65f;
        f32 brush_drop_height = 0.85f;
        // Phase 3 Pro: Disk .novasim Cache link & Custom GLB slot 5 in Multi-Mesh Pool
        std::string cache_file_path;
        renderer::MeshId custom_slot_mesh{};
        Vec3 custom_slot_half_extents{0.5f, 0.5f, 0.5f};
        std::string custom_slot_label = "Crate";
        // Phase 6 Pro: Tabbed Kinetic Particle Emitter + Rigid Body Attribute Inspector (Particle/Emitter/Forces/Scene/Cache)
        bool pro_studio_mode = true;
        u8 pro_tab = 0u;
        std::vector<u64> force_object_guids; // Scene entity GUIDs picked into Forces -> Objects (Include/Exclude)
        bool operator==(const RigidEmitterData&) const = default;
    };
    EntityComponent<RigidEmitterData> emitter;
    // NOVA Disintegration FX (Logo / Mesh Dissolve Tool — works on custom 3D text OR any scene Mesh/GLB!)
    struct DisintegratorData {
        physics::DisintegrationConfig cfg{};
        std::string text = "NOVA";
        std::string target_mesh_label;
        u64 source_entity_guid = 0u;
        u32 source_group_id = 0u;
        bool hide_source_on_bind = false; // Default FALSE = keep real original Car/Jet/Character & erode it LIVE in GPU shader!
        bool from_mesh = false;
        f32 letter_height = 1.45f;
        f32 letter_depth = 0.28f;
        bool casts_shadow = true;
        bool emit_mist = true;
        bool operator==(const DisintegratorData&) const = default;
    };
    EntityComponent<DisintegratorData> disintegrator;
    // NOVA Smart Actor / Prefab Component (Unity Prefab + Unreal Blueprint Actor + GTA/Uncharted Smart Object)
    EntityComponent<SmartActorData> smart; // Smart Actor role + tuning + runtime state (absent = not an actor)

    // Value comparison over every field (undo uses it to find the entities an edit changed).
    bool operator==(const CraftEntity&) const = default;

    // True while rotation_quat is the authoritative orientation (set by physics / gizmo and not edited since).
    [[nodiscard]] bool quat_is_current() const noexcept {
        return use_quat_rotation && rotation_deg.x == quat_src_deg.x && rotation_deg.y == quat_src_deg.y &&
               rotation_deg.z == quat_src_deg.z;
    }
    [[nodiscard]] math::Quat orientation() const noexcept {
        return quat_is_current() ? math::normalize(rotation_quat) : studio_euler_to_quat(rotation_deg);
    }
    void set_orientation(const math::Quat& q) noexcept {
        rotation_quat = math::normalize(q);
        rotation_deg = studio_quat_to_euler(rotation_quat);
        quat_src_deg = rotation_deg;
        use_quat_rotation = true;
    }

    [[nodiscard]] Mat4 rotation_matrix() const noexcept {
        if (quat_is_current()) {
            const physics::Mat3 R = physics::quat_to_mat3(math::normalize(rotation_quat));
            Mat4 m = Mat4::identity();
            m.m[0] = {R.c[0].x, R.c[0].y, R.c[0].z, 0.0f};
            m.m[1] = {R.c[1].x, R.c[1].y, R.c[1].z, 0.0f};
            m.m[2] = {R.c[2].x, R.c[2].y, R.c[2].z, 0.0f};
            return m;
        }
        return math::rotate({0, 1, 0}, math::radians(rotation_deg.y))
             * math::rotate({1, 0, 0}, math::radians(rotation_deg.x))
             * math::rotate({0, 0, 1}, math::radians(rotation_deg.z));
    }

    // Forward (-Z local), Right (+X local), Up (+Y local) — matches standard 3D camera & pawn orientation!
    [[nodiscard]] Vec3 forward_dir() const noexcept {
        return math::normalize(math::transform_point(rotation_matrix(), {0.0f, 0.0f, -1.0f}));
    }
    [[nodiscard]] Vec3 right_dir() const noexcept {
        return math::normalize(math::transform_point(rotation_matrix(), {1.0f, 0.0f, 0.0f}));
    }
    [[nodiscard]] Vec3 up_dir() const noexcept {
        return math::normalize(math::transform_point(rotation_matrix(), {0.0f, 1.0f, 0.0f}));
    }

    [[nodiscard]] Mat4 model_matrix() const noexcept {
        return math::translate(position)
             * rotation_matrix()
             * math::scale(scale);
    }

    [[nodiscard]] Vec3 world_center() const noexcept {
        return math::transform_point(model_matrix(), local_center);
    }

    [[nodiscard]] Vec3 world_size() const noexcept {
        return {std::abs(half_extents.x * 2.0f * scale.x),
                std::abs(half_extents.y * 2.0f * scale.y),
                std::abs(half_extents.z * 2.0f * scale.z)};
    }

    [[nodiscard]] f32 bounding_radius() const noexcept {
        return math::length(Vec3{half_extents.x * scale.x, half_extents.y * scale.y, half_extents.z * scale.z});
    }

    [[nodiscard]] renderer::WorldDrawItem to_draw_item() const noexcept {
        renderer::WorldDrawItem item;
        item.mesh = mesh;
        item.vgeo = vgeo;
        item.vgeo_slice_mask = vgeo_slice_mask;
        item.transform = model_matrix();
        item.two_sided = two_sided;
        item.casts_shadow = casts_shadow;
        item.material = (kind == EntityKind::Terrain &&
                         terrain->shader_mode != world::TerrainShaderMode::PbrMaterial &&
                         terrain->alpine_shader)
                            ? renderer::MaterialId{}
                            : material;
        item.uv_tile = uv_tile;
        item.uv_offset = uv_offset;
        item.uv_rotation_deg = uv_rotation_deg;
        item.pom_depth = pom_depth;
        item.world_lock_uv = world_lock_uv && !is_static_village && kind != EntityKind::Terrain;
        item.motion_id = guid; // stable key for per-object motion vectors (0 = renderer picks mesh + order)
        return item;
    }
};

// Detects dedicated collision proxy layers embedded inside multi-material GLB/VGEO assets
// (e.g. "M_Collision (170k)", "UCX_Building", "UBX_Wall", "COL_City", "Collider").
[[nodiscard]] inline bool is_collision_layer_name(std::string_view name) noexcept {
    std::string lo;
    lo.reserve(name.size());
    for (char c : name) lo.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    return lo.find("collision") != std::string::npos ||
           lo.find("collider") != std::string::npos ||
           lo.find("ucx_") != std::string::npos ||
           lo.find("ubx_") != std::string::npos ||
           lo.find("usp_") != std::string::npos ||
           lo.find("col_") != std::string::npos ||
           lo.find("_col ") != std::string::npos ||
           lo.find("_col(") != std::string::npos ||
           lo.ends_with("_col");
}

// Returns bitmask of collision-proxy layers when the asset has BOTH visual layers AND collision proxy layers.
[[nodiscard]] inline u64 detect_vgeo_collision_layer_mask(const std::vector<std::string>& layer_names) noexcept {
    const usize n = std::min<usize>(layer_names.size(), 64u);
    if (n <= 1u) return 0ull;
    u64 col_mask = 0ull;
    u32 col_cnt = 0u;
    for (usize i = 0; i < n; ++i) {
        if (is_collision_layer_name(layer_names[i])) {
            col_mask |= (1ull << i);
            ++col_cnt;
        }
    }
    return (col_cnt > 0u && col_cnt < static_cast<u32>(n)) ? col_mask : 0ull;
}

// Hierarchy helpers (entity unification plan, step 3.4): exact-enough matrix equality, and setting an entity's
// world transform from a matrix (position, rotation as quaternion, per-axis scale; mirroring kept on X).
[[nodiscard]] inline bool hier_mat_equal(const Mat4& a, const Mat4& b) noexcept {
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r)
            if (std::abs(a.m[c][r] - b.m[c][r]) > 1e-6f * std::max(1.0f, std::abs(a.m[c][r]))) return false;
    return true;
}

inline void hier_set_world(CraftEntity& e, const Mat4& w) {
    const Vec3 c0{w.m[0][0], w.m[0][1], w.m[0][2]};
    const Vec3 c1{w.m[1][0], w.m[1][1], w.m[1][2]};
    const Vec3 c2{w.m[2][0], w.m[2][1], w.m[2][2]};
    Vec3 s{math::length(c0), math::length(c1), math::length(c2)};
    if (math::dot(math::cross(c0, c1), c2) < 0.0f) s.x = -s.x; // mirrored
    const Vec3 x = c0 * (1.0f / std::max(std::abs(s.x), 1e-8f)) * (s.x < 0.0f ? -1.0f : 1.0f);
    const Vec3 y = c1 * (1.0f / std::max(s.y, 1e-8f));
    const Vec3 z = c2 * (1.0f / std::max(s.z, 1e-8f));
    // Rotation matrix (columns x, y, z) -> quaternion.
    math::Quat q{};
    const f32 tr = x.x + y.y + z.z;
    if (tr > 0.0f) {
        const f32 k = std::sqrt(tr + 1.0f) * 2.0f;
        q = {(y.z - z.y) / k, (z.x - x.z) / k, (x.y - y.x) / k, 0.25f * k};
    } else if (x.x > y.y && x.x > z.z) {
        const f32 k = std::sqrt(1.0f + x.x - y.y - z.z) * 2.0f;
        q = {0.25f * k, (y.x + x.y) / k, (z.x + x.z) / k, (y.z - z.y) / k};
    } else if (y.y > z.z) {
        const f32 k = std::sqrt(1.0f + y.y - x.x - z.z) * 2.0f;
        q = {(y.x + x.y) / k, 0.25f * k, (z.y + y.z) / k, (z.x - x.z) / k};
    } else {
        const f32 k = std::sqrt(1.0f + z.z - x.x - y.y) * 2.0f;
        q = {(z.x + x.z) / k, (z.y + y.z) / k, 0.25f * k, (x.y - y.x) / k};
    }
    e.position = {w.m[3][0], w.m[3][1], w.m[3][2]};
    e.scale = s;
    e.set_orientation(q);
}


// Authored physics / script / Smart Actor fields that the Inspector and Actor Studio edit in place.
// Works on CraftEntity and EntityGameplaySlice alike (same member names), so the undo change
// detector and the Inspector undo probe share one field list.
[[nodiscard]] inline const SmartActorData& smart_data_of(const SmartActorData& s) noexcept { return s; }
[[nodiscard]] inline const SmartActorData& smart_data_of(const EntityComponent<SmartActorData>& c) noexcept { return c.get(); }

template <class A, class B>
[[nodiscard]] bool gameplay_fields_differ(const A& a, const B& b) noexcept {
    const auto fne = [](f32 x, f32 y) { return std::abs(x - y) > 1e-4f; };
    const SmartActorData& sa = smart_data_of(a.smart);
    const SmartActorData& sb = smart_data_of(b.smart);
    return a.has_collider != b.has_collider || a.phys.body_type != b.phys.body_type ||
           a.phys.shape != b.phys.shape || a.phys.material != b.phys.material ||
           fne(a.phys.mass, b.phys.mass) || fne(a.phys.friction, b.phys.friction) ||
           fne(a.phys.restitution, b.phys.restitution) || fne(a.phys.gravity_scale, b.phys.gravity_scale) ||
           a.phys.is_trigger != b.phys.is_trigger || a.phys.ccd != b.phys.ccd ||
           a.phys.lock_rot_xz != b.phys.lock_rot_xz || a.phys.start_sleeping != b.phys.start_sleeping ||
           a.script_path != b.script_path || a.script_enabled != b.script_enabled ||
           a.script_run_in_editor != b.script_run_in_editor ||
           sa.enabled != sb.enabled || sa.role != sb.role || sa.prefab_path != sb.prefab_path ||
           fne(sa.max_health, sb.max_health) || sa.destructible != sb.destructible || sa.explosive != sb.explosive ||
           fne(sa.blast_radius, sb.blast_radius) || fne(sa.blast_tnt_kg, sb.blast_tnt_kg) ||
           sa.interactable != sb.interactable || sa.interact_prompt != sb.interact_prompt ||
           fne(sa.trigger_radius, sb.trigger_radius) || sa.auto_trigger != sb.auto_trigger ||
           sa.locked_actor != sb.locked_actor || sa.door_sliding != sb.door_sliding ||
           fne(sa.open_amount, sb.open_amount) || fne(sa.open_speed, sb.open_speed) ||
           sa.ai_cover_slot != sb.ai_cover_slot || sa.vaultable != sb.vaultable ||
           fne(sa.scan_arc_deg, sb.scan_arc_deg) || fne(sa.scan_range, sb.scan_range) ||
           fne(sa.scan_speed, sb.scan_speed) || sa.mesh_tag != sb.mesh_tag || sa.ai_brain != sb.ai_brain ||
           sa.link_target_guid != sb.link_target_guid || sa.link_target_guid_2 != sb.link_target_guid_2 ||
           sa.link_action != sb.link_action || fne(sa.signal_delay_sec, sb.signal_delay_sec) ||
           sa.trigger_one_shot != sb.trigger_one_shot;
}

// Copy of the gameplay fields above, cheap enough to take every frame for the selected entity.
struct EntityGameplaySlice {
    bool has_collider = true;
    EntityPhysics phys{}; // authored settings only (body_id / hull_points are runtime, never captured)
    std::string script_path{};
    bool script_enabled = true;
    bool script_run_in_editor = false;
    SmartActorData smart{};

    [[nodiscard]] static EntityGameplaySlice capture(const CraftEntity& e) {
        EntityGameplaySlice s;
        s.has_collider = e.has_collider;
        s.phys = e.phys;
        s.phys.body_id = physics::kInvalidBody;
        s.phys.hull_points.clear();
        s.script_path = e.script_path;
        s.script_enabled = e.script_enabled;
        s.script_run_in_editor = e.script_run_in_editor;
        s.smart = e.smart.get();
        return s;
    }

    void apply_to(CraftEntity& e) const {
        e.has_collider = has_collider;
        const physics::BodyId keep_id = e.phys.body_id;
        std::vector<Vec3> keep_hull = std::move(e.phys.hull_points);
        e.phys = phys;
        e.phys.body_id = keep_id;
        e.phys.hull_points = std::move(keep_hull);
        e.script_path = script_path;
        e.script_enabled = script_enabled;
        e.script_run_in_editor = script_run_in_editor;
        e.smart = smart;
    }
};

struct MatCpuMapsCacheEntry {
    std::string name{};
    std::array<std::string, 5> tex_rel{};
    std::array<renderer::ImageData, 5> tex_img{};
};

// Full copy of the editable state, taken when an edit starts (Studio::push_undo) and compared when it ends.
struct ChronoCapture {
    std::string label;
    std::vector<CraftEntity> entities;
    SkyConfig sky{};
    int selected = -1;
    std::unordered_set<int> multi_selected;
};

// One entity an undo step changed, found by GUID. `before` empty: the step created it; `after` empty: it deleted it.
struct ChronoEntityChange {
    u64 guid = 0;
    std::optional<CraftEntity> before;
    std::optional<CraftEntity> after;
};

// A history state. Node 0 is the baseline; every later node stores only the step from the node before it
// (entity plan step 3.7): the entities that changed, the entity order when it changed, and the sky.
struct ChronoNode {
    std::string label;
    std::vector<ChronoEntityChange> changes;
    std::vector<u64> order_before; // entity GUIDs in scene order; both empty when the order did not change
    std::vector<u64> order_after;
    std::optional<SkyConfig> sky_before;
    std::optional<SkyConfig> sky_after;
    int selected = -1; // selection in this state
    std::unordered_set<int> multi_selected;
};

struct ChronoGlide {
    Vec3 pos{0.0f, 0.0f, 0.0f};
    Vec3 rot{0.0f, 0.0f, 0.0f};
    Vec3 scale{1.0f, 1.0f, 1.0f};
};

struct AssetPrefab {
    std::string label;
    std::string sublabel;
    renderer::MeshId mesh;
    renderer::MaterialId material;
    rhi::TextureHandle thumb;
    Vec3 default_scale{1, 1, 1};
    Vec3 local_center{0, 0.5f, 0};
    Vec3 half_extents{0.5f, 0.5f, 0.5f};
    f32 y_offset = 0.0f;
    f32 pom_depth = 0.028f;
    bool casts_shadow = true;
    bool has_collider = true;
    Vec4 fallback_tint{0.7f, 0.7f, 0.7f, 1.0f};
    EntityKind kind = EntityKind::Mesh;
};

// Assign clean planar/box UVs and exact tangent frames to procedural prefabs so Normal + Steep POM work out-of-the-box!
inline renderer::MeshData make_pbr_cube(f32 sx = 1.0f, f32 sy = 1.0f, f32 sz = 1.0f) {
    renderer::MeshData m = renderer::make_cube(1.0f);
    for (auto& v : m.vertices) {
        v.position.x *= sx;
        v.position.y = (v.position.y + 0.5f) * sy; // pivot cleanly at bottom y = 0!
        v.position.z *= sz;
        v.color = {1.0f, 1.0f, 1.0f, 0.0f};
        const Vec3 n = v.normal;
        if (std::abs(n.y) > 0.5f) {
            v.uv = {v.position.x / std::max(sx, 0.1f) + 0.5f, v.position.z / std::max(sz, 0.1f) + 0.5f};
            v.tangent = {1.0f, 0.0f, 0.0f, n.y > 0.0f ? -1.0f : 1.0f};
        } else if (std::abs(n.x) > 0.5f) {
            v.uv = {v.position.z / std::max(sz, 0.1f) + 0.5f, 1.0f - v.position.y / std::max(sy, 0.1f)};
            v.tangent = {0.0f, 0.0f, 1.0f, n.x > 0.0f ? -1.0f : 1.0f};
        } else {
            v.uv = {v.position.x / std::max(sx, 0.1f) + 0.5f, 1.0f - v.position.y / std::max(sy, 0.1f)};
            v.tangent = {1.0f, 0.0f, 0.0f, n.z > 0.0f ? 1.0f : -1.0f};
        }
    }
    return m;
}

inline renderer::MeshData make_pbr_cylinder(f32 radius, f32 height, u32 segs = 20) {
    renderer::MeshData m = renderer::make_cylinder(segs, radius, radius * 0.92f, height);
    for (auto& v : m.vertices) {
        v.color = {1.0f, 1.0f, 1.0f, 0.0f};
        const f32 ang = std::atan2(v.position.z, v.position.x);
        v.uv = {(ang / (2.0f * math::kPi) + 0.5f) * 2.0f, 1.0f - v.position.y / std::max(height, 0.1f)};
        Vec3 t{-std::sin(ang), 0.0f, std::cos(ang)};
        v.tangent = {t.x, t.y, t.z, 1.0f};
    }
    return m;
}

// Exact 1:1 double-walled lathe bottle shell from "Glass Bottle (10).html" (baseR / Rout / Rin):
// heel chamfer -> straight cylinder -> smooth S-curve shoulder -> slender neck -> flared pouring lip + thick glass base!
inline renderer::MeshData make_bottle_shell(f32 scale_m = 0.075f) {
    // Source HTML profile runs h in [0 .. 3.87]; scale_m = 0.075 -> H = 0.290m, R_outer = 0.045m, R_inner = 0.0409m
    // Cinema-grade 128-segment x 80-row lathe + sculpted thick crystal pouring collar + curved punt base!
    renderer::MeshData m;
    constexpr int SEG = 128;
    constexpr int ROWS = 80;
    constexpr f32 H_SRC = 3.87f;
    auto sst = [](f32 a, f32 b, f32 x) -> f32 {
        const f32 t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
        return t * t * (3.0f - 2.0f * t);
    };
    auto baseR = [&](f32 h) -> f32 {
        const f32 hh = std::max(h, 0.0f);
        const f32 t = std::clamp(1.0f - hh / 0.22f, 0.0f, 1.0f);
        const f32 heel = 0.60f - 0.12f * t * t * t;
        const f32 sh = 0.20f + 0.40f * (1.0f - sst(2.35f, 3.20f, hh));
        return std::min(heel, sh);
    };
    auto Rout = [&](f32 h) -> f32 {
        const f32 hh = std::max(h, 0.0f);
        // Sculpted luxury crystal bottle pouring collar ring at top of neck!
        const f32 lt = (hh - 3.56f) / 0.31f;
        return baseR(h) + 0.115f * sst(0.0f, 0.24f, lt) * (1.0f - sst(0.78f, 1.0f, lt));
    };
    auto Rin = [&](f32 h) -> f32 {
        const f32 hh = std::max(h, 0.0f);
        return baseR(h) - (0.062f - 0.014f * sst(3.0f, 3.4f, hh));
    };

    const Vec4 col{1.0f, 1.0f, 1.0f, 13.0f}; // MAT_GLASS
    for (int side = 0; side < 2; ++side) {
        const f32 h0 = (side == 0) ? 0.0f : 0.16f; // thick luxury crystal punt base on inside!
        const f32 h1 = H_SRC;
        for (int i = 0; i < ROWS; ++i) {
            const f32 t = static_cast<f32>(i) / static_cast<f32>(ROWS - 1);
            const f32 h = h0 + t * (h1 - h0);
            const f32 r_src = (side == 0) ? Rout(h) : Rin(h);
            const f32 r = std::max(r_src * scale_m, 0.003f);
            const f32 y = h * scale_m;
            const f32 eps = 0.03f;
            const f32 r_p = (side == 0) ? Rout(std::min(h + eps, H_SRC)) : Rin(std::min(h + eps, H_SRC));
            const f32 r_m = (side == 0) ? Rout(std::max(h - eps, 0.0f))  : Rin(std::max(h - eps, 0.0f));
            const f32 dr = (r_p - r_m) / (2.0f * eps);
            for (int s = 0; s <= SEG; ++s) {
                const f32 a = static_cast<f32>(s) / static_cast<f32>(SEG) * 2.0f * math::kPi;
                Vec3 n = math::normalize(Vec3{std::cos(a), -dr, std::sin(a)});
                if (side == 1) n = n * -1.0f;
                m.vertices.push_back({{std::cos(a) * r, y, std::sin(a) * r}, n, col,
                                      {static_cast<f32>(s) / static_cast<f32>(SEG), t},
                                      {-std::sin(a), 0.0f, std::cos(a), 1.0f}});
            }
        }
    }
    const u32 stride = SEG + 1;
    const u32 base = ROWS * stride;
    for (int side = 0; side < 2; ++side) {
        for (int i = 0; i < ROWS - 1; ++i) {
            for (int s = 0; s < SEG; ++s) {
                const u32 a = static_cast<u32>(side) * base + static_cast<u32>(i) * stride + static_cast<u32>(s);
                const u32 b = a + 1, c = a + stride, d = c + 1;
                if (side == 0) m.indices.insert(m.indices.end(), {a, c, d, a, d, b});
                else           m.indices.insert(m.indices.end(), {a, d, c, a, b, d});
            }
        }
    }
    // Smooth 4-ring rounded glass mouth lip connecting outer neck wall to inner cavity (Cycles rim highlight!)
    {
        constexpr int kLipSteps = 4;
        const f32 r_out = Rout(H_SRC) * scale_m;
        const f32 r_in  = Rin(H_SRC) * scale_m;
        const f32 r_mid = 0.5f * (r_out + r_in);
        const f32 r_rad = std::max(0.5f * (r_out - r_in), 0.0008f);
        const f32 y_top = H_SRC * scale_m;
        const u32 lip_base = static_cast<u32>(m.vertices.size());
        for (int k = 0; k <= kLipSteps; ++k) {
            const f32 phi = (static_cast<f32>(k) / static_cast<f32>(kLipSteps)) * math::kPi; // 0 (outer) -> pi (inner)
            const f32 cp = std::cos(phi), sp = std::sin(phi);
            const f32 r = r_mid + r_rad * cp;
            const f32 y = y_top + r_rad * sp * 0.85f;
            for (int s = 0; s <= SEG; ++s) {
                const f32 a = static_cast<f32>(s) / static_cast<f32>(SEG) * 2.0f * math::kPi;
                const f32 ca = std::cos(a), sa = std::sin(a);
                Vec3 n = math::normalize(Vec3{ca * cp, sp, sa * cp});
                m.vertices.push_back({{ca * r, y, sa * r}, n, col,
                                      {static_cast<f32>(s) / static_cast<f32>(SEG), static_cast<f32>(k) / static_cast<f32>(kLipSteps)},
                                      {-sa, 0.0f, ca, 1.0f}});
            }
        }
        for (int k = 0; k < kLipSteps; ++k) {
            for (int s = 0; s < SEG; ++s) {
                const u32 a = lip_base + static_cast<u32>(k) * stride + static_cast<u32>(s);
                const u32 b = a + 1, c = a + stride, d = c + 1;
                m.indices.insert(m.indices.end(), {a, c, d, a, d, b});
            }
        }
    }
    // Solid outer bottom disc + inner cavity floor disc (exact 0.13 * scale_m glass punt thickness!)
    auto add_disc = [&](f32 y, f32 rad, f32 ny) {
        const u32 cb = static_cast<u32>(m.vertices.size());
        m.vertices.push_back({{0, y, 0}, {0, ny, 0}, col, {0.5f, 0.5f}, {1, 0, 0, 1}});
        for (int s = 0; s <= SEG; ++s) {
            const f32 a = static_cast<f32>(s) / static_cast<f32>(SEG) * 2.0f * math::kPi;
            m.vertices.push_back({{std::cos(a) * rad, y, std::sin(a) * rad}, {0, ny, 0}, col,
                                  {0.5f + 0.5f * std::cos(a), 0.5f + 0.5f * std::sin(a)}, {1, 0, 0, 1}});
        }
        for (int s = 0; s < SEG; ++s) {
            const u32 v0 = cb + 1u + static_cast<u32>(s);
            const u32 v1 = v0 + 1u;
            if (ny < 0.0f) m.indices.insert(m.indices.end(), {cb, v1, v0});
            else           m.indices.insert(m.indices.end(), {cb, v0, v1});
        }
    };
    add_disc(0.0f, Rout(0.0f) * scale_m, -1.0f);
    add_disc(0.16f * scale_m, Rin(0.16f) * scale_m, 1.0f);
    return m;
}

inline renderer::MeshData make_drinking_cup() {
    // Cycles-grade high-res 96-segment crystal drinking tumbler with smooth rounded lip & thick curved punt base!
    renderer::MeshData m;
    constexpr int kSegs = 96;
    constexpr int kRows = 36;
    constexpr f32 scale_m = 0.075f; // matches bottle scale_m (cup height = 0.1125m)
    constexpr f32 kHMax = 1.50f;
    const Vec4 col{1.0f, 1.0f, 1.0f, 13.0f}; // MAT_GLASS
    auto sst = [](f32 a, f32 b, f32 x) {
        const f32 t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
        return t * t * (3.0f - 2.0f * t);
    };
    auto Rout = [&](f32 h) { return (0.50f + 0.07f * (h / kHMax) + 0.02f * sst(1.30f, kHMax, h)) * scale_m; };
    auto Rin  = [&](f32 h) { return (0.45f + 0.07f * (h / kHMax)) * scale_m; };

    auto add_lathe = [&](auto rad_fn, f32 h0, f32 h1, bool invert) {
        const u32 base = static_cast<u32>(m.vertices.size());
        for (int r = 0; r <= kRows; ++r) {
            const f32 t = static_cast<f32>(r) / static_cast<f32>(kRows);
            const f32 h = h0 + (h1 - h0) * t;
            const f32 y = h * scale_m;
            const f32 rad = rad_fn(h);
            const f32 dh = 0.01f;
            const f32 dr = (rad_fn(std::min(h + dh, h1)) - rad_fn(std::max(h - dh, h0)))
                         / std::max((std::min(h + dh, h1) - std::max(h - dh, h0)) * scale_m, 1e-5f);
            for (int s = 0; s <= kSegs; ++s) {
                const f32 u = static_cast<f32>(s) / static_cast<f32>(kSegs);
                const f32 a = u * 2.0f * math::kPi;
                const f32 ca = std::cos(a), sa = std::sin(a);
                Vec3 n = math::normalize(Vec3{ca, -dr, sa});
                if (invert) n = n * -1.0f;
                renderer::Vertex v{};
                v.position = {rad * ca, y, rad * sa};
                v.normal = n;
                v.uv = {u, t};
                v.tangent = {-sa, 0.0f, ca, 1.0f};
                v.color = col;
                m.vertices.push_back(v);
            }
        }
        const u32 stride = static_cast<u32>(kSegs + 1);
        for (int r = 0; r < kRows; ++r) {
            for (int s = 0; s < kSegs; ++s) {
                const u32 i0 = base + static_cast<u32>(r) * stride + static_cast<u32>(s);
                const u32 i1 = i0 + 1;
                const u32 i2 = i0 + stride;
                const u32 i3 = i2 + 1;
                if (!invert) {
                    m.indices.insert(m.indices.end(), {i0, i2, i1, i1, i2, i3});
                } else {
                    m.indices.insert(m.indices.end(), {i0, i1, i2, i1, i3, i2});
                }
            }
        }
    };
    add_lathe(Rout, 0.0f, kHMax, false);
    add_lathe(Rin, 0.14f, kHMax, true);

    // Smooth 4-ring rounded drinking lip (crisp Cycles dark/bright glass rim ring!)
    {
        constexpr int kLipSteps = 4;
        const f32 y_top = kHMax * scale_m;
        const f32 ro = Rout(kHMax), ri = Rin(kHMax);
        const f32 r_mid = 0.5f * (ro + ri);
        const f32 r_rad = std::max(0.5f * (ro - ri), 0.0007f);
        const u32 b = static_cast<u32>(m.vertices.size());
        const u32 stride = static_cast<u32>(kSegs + 1);
        for (int k = 0; k <= kLipSteps; ++k) {
            const f32 phi = (static_cast<f32>(k) / static_cast<f32>(kLipSteps)) * math::kPi;
            const f32 cp = std::cos(phi), sp = std::sin(phi);
            const f32 r = r_mid + r_rad * cp;
            const f32 y = y_top + r_rad * sp * 0.85f;
            for (int s = 0; s <= kSegs; ++s) {
                const f32 u = static_cast<f32>(s) / static_cast<f32>(kSegs);
                const f32 a = u * 2.0f * math::kPi;
                const f32 ca = std::cos(a), sa = std::sin(a);
                renderer::Vertex v{};
                v.position = {r * ca, y, r * sa};
                v.normal = math::normalize(Vec3{ca * cp, sp, sa * cp});
                v.uv = {u, static_cast<f32>(k) / static_cast<f32>(kLipSteps)};
                v.tangent = {-sa, 0, ca, 1};
                v.color = col;
                m.vertices.push_back(v);
            }
        }
        for (int k = 0; k < kLipSteps; ++k) {
            for (int s = 0; s < kSegs; ++s) {
                const u32 i0 = b + static_cast<u32>(k) * stride + static_cast<u32>(s);
                const u32 i1 = i0 + 1, i2 = i0 + stride, i3 = i2 + 1;
                m.indices.insert(m.indices.end(), {i0, i2, i1, i1, i2, i3});
            }
        }
    }
    // Bottom outer disc & thick inner base disc
    auto add_disc = [&](f32 y, f32 rad, f32 ny) {
        const u32 cb = static_cast<u32>(m.vertices.size());
        renderer::Vertex c{};
        c.position = {0.0f, y, 0.0f}; c.normal = {0, ny, 0}; c.uv = {0.5f, 0.5f}; c.tangent = {1, 0, 0, 1}; c.color = col;
        m.vertices.push_back(c);
        for (int s = 0; s <= kSegs; ++s) {
            const f32 a = (static_cast<f32>(s) / static_cast<f32>(kSegs)) * 2.0f * math::kPi;
            renderer::Vertex v{};
            v.position = {rad * std::cos(a), y, rad * std::sin(a)};
            v.normal = {0, ny, 0}; v.uv = {0.5f, 0.5f}; v.tangent = {1, 0, 0, 1}; v.color = col;
            m.vertices.push_back(v);
        }
        for (int s = 0; s < kSegs; ++s) {
            const u32 v0 = cb + 1 + static_cast<u32>(s);
            const u32 v1 = v0 + 1;
            if (ny > 0.0f) m.indices.insert(m.indices.end(), {cb, v1, v0});
            else           m.indices.insert(m.indices.end(), {cb, v0, v1});
        }
    };
    add_disc(0.0f, Rout(0.0f), -1.0f);
    add_disc(0.14f * scale_m, Rin(0.14f), 1.0f);
    return m;
}

inline renderer::MeshData make_cup_liquid() {
    // Ray-traced liquid volume inside GlassCup (MAT_LIQUID = 14).
    // Unit height [0..0.095m] scaled dynamically by cup_fill_ in tick().
    renderer::MeshData m;
    constexpr int kSegs = 40;
    constexpr f32 scale_m = 0.075f;
    constexpr f32 kH = 0.095f;
    const f32 r_bot = 0.442f * scale_m;
    const f32 r_top = 0.502f * scale_m;
    const Vec4 col{0.92f, 0.65f, 0.25f, 14.0f}; // MAT_LIQUID

    const u32 base = static_cast<u32>(m.vertices.size());
    for (int row = 0; row <= 1; ++row) {
        const f32 y = row == 0 ? 0.0f : kH;
        const f32 rad = row == 0 ? r_bot : r_top;
        for (int s = 0; s <= kSegs; ++s) {
            const f32 u = static_cast<f32>(s) / static_cast<f32>(kSegs);
            const f32 a = u * 2.0f * math::kPi;
            const f32 ca = std::cos(a), sa = std::sin(a);
            renderer::Vertex v{};
            v.position = {rad * ca, y, rad * sa};
            v.normal = math::normalize(Vec3{ca, -0.04f, sa});
            v.uv = {u, static_cast<f32>(row)};
            v.tangent = {-sa, 0.0f, ca, 1.0f};
            v.color = col;
            m.vertices.push_back(v);
        }
    }
    const u32 stride = static_cast<u32>(kSegs + 1);
    for (int s = 0; s < kSegs; ++s) {
        const u32 i0 = base + static_cast<u32>(s);
        m.indices.insert(m.indices.end(), {i0, i0 + stride, i0 + 1, i0 + 1, i0 + stride, i0 + stride + 1});
    }
    auto add_cap = [&](f32 y, f32 rad, f32 ny) {
        const u32 cb = static_cast<u32>(m.vertices.size());
        renderer::Vertex c{};
        c.position = {0.0f, y, 0.0f}; c.normal = {0, ny, 0}; c.uv = {0.5f, 0.5f}; c.tangent = {1, 0, 0, 1}; c.color = col;
        m.vertices.push_back(c);
        for (int s = 0; s <= kSegs; ++s) {
            const f32 a = (static_cast<f32>(s) / static_cast<f32>(kSegs)) * 2.0f * math::kPi;
            renderer::Vertex v{};
            v.position = {rad * std::cos(a), y, rad * std::sin(a)};
            v.normal = {0, ny, 0}; v.uv = {0.5f, 0.5f}; v.tangent = {1, 0, 0, 1}; v.color = col;
            m.vertices.push_back(v);
        }
        for (int s = 0; s < kSegs; ++s) {
            const u32 v0 = cb + 1 + static_cast<u32>(s);
            const u32 v1 = v0 + 1;
            if (ny > 0.0f) m.indices.insert(m.indices.end(), {cb, v1, v0});
            else           m.indices.insert(m.indices.end(), {cb, v0, v1});
        }
    };
    add_cap(kH, r_top, 1.0f);
    add_cap(0.0f, r_bot, -1.0f);
    return m;
}

inline renderer::MeshData make_pour_stream() {
    // Smooth parabolic liquid stream from (0,0,0) curving down to (+1, -1, 0) (MAT_LIQUID = 14).
    // Scaled dynamically between bottle lip and cup water surface during pouring!
    renderer::MeshData m;
    constexpr int kSteps = 20;
    constexpr int kSegs = 14;
    const Vec4 col{0.92f, 0.65f, 0.25f, 14.0f}; // MAT_LIQUID
    for (int i = 0; i <= kSteps; ++i) {
        const f32 t = static_cast<f32>(i) / static_cast<f32>(kSteps);
        // Parabolic trajectory: x = t, y = -t*t
        const Vec3 center{t, -t * t, 0.0f};
        const Vec3 tang = math::normalize(Vec3{1.0f, -2.0f * t, 0.0f});
        const Vec3 nrm = math::normalize(Vec3{2.0f * t, 1.0f, 0.0f});
        const Vec3 bin{0.0f, 0.0f, 1.0f};
        // Stream tapers slightly as gravity accelerates it
        const f32 rad = 0.045f * (1.0f - 0.35f * t);
        for (int s = 0; s <= kSegs; ++s) {
            const f32 u = static_cast<f32>(s) / static_cast<f32>(kSegs);
            const f32 a = u * 2.0f * math::kPi;
            const Vec3 dir = nrm * std::cos(a) + bin * std::sin(a);
            renderer::Vertex v{};
            v.position = center + dir * rad;
            v.normal = dir;
            v.uv = {u, t};
            v.tangent = {tang.x, tang.y, tang.z, 1.0f};
            v.color = col;
            m.vertices.push_back(v);
        }
    }
    const u32 stride = static_cast<u32>(kSegs + 1);
    for (int i = 0; i < kSteps; ++i) {
        for (int s = 0; s < kSegs; ++s) {
            const u32 i0 = static_cast<u32>(i) * stride + static_cast<u32>(s);
            const u32 i1 = i0 + 1;
            const u32 i2 = i0 + stride;
            const u32 i3 = i2 + 1;
            m.indices.insert(m.indices.end(), {i0, i2, i1, i1, i2, i3});
        }
    }
    return m;
}

inline renderer::MeshData make_ice_cube(f32 half = 0.0145f) {
    // Sculpted rounded-bevel crystal ice cube (superellipsoid, MAT_ICE = 16) matching Glass Bottle (10).html
    renderer::MeshData m = renderer::make_icosphere(2);
    const Vec4 col{0.93f, 0.97f, 1.0f, 16.0f}; // MAT_ICE
    for (auto& v : m.vertices) {
        // Superellipsoid mapping: smooth rounded cube corners that catch realistic specular highlights
        auto spow = [](f32 x, f32 p) { return (x >= 0.0f ? 1.0f : -1.0f) * std::pow(std::abs(x), p); };
        Vec3 q{spow(v.position.x, 0.42f), spow(v.position.y, 0.42f), spow(v.position.z, 0.42f)};
        const f32 m_max = std::max({std::abs(q.x), std::abs(q.y), std::abs(q.z), 1e-4f});
        // Subtle organic ice melt irregularity
        const f32 melt = 1.0f + 0.035f * std::sin(v.position.x * 7.0f + v.position.y * 5.0f) * std::cos(v.position.z * 6.0f);
        v.position = (q * (half / m_max)) * melt;
        Vec3 n{spow(v.normal.x, 1.8f), spow(v.normal.y, 1.8f), spow(v.normal.z, 1.8f)};
        v.normal = math::normalize(n);
        v.color = col;
    }
    return m;
}

inline renderer::MeshData make_cork_stopper(f32 r = 0.0135f, f32 h = 0.030f) {
    renderer::MeshData m = renderer::make_cylinder(24, r, r * 0.90f, h);
    const Vec4 col{0.72f, 0.57f, 0.38f, 17.0f}; // MAT_CORK
    for (auto& v : m.vertices) v.color = col;
    return m;
}

inline renderer::MeshData make_pbr_boulder(f32 rx, f32 ry, f32 rz) {
    renderer::MeshData m = renderer::make_icosphere(2);
    for (auto& v : m.vertices) {
        v.position = {v.position.x * rx, (v.position.y + 0.65f) * ry, v.position.z * rz};
        v.color = {1.0f, 1.0f, 1.0f, 0.0f};
        const f32 ang = std::atan2(v.position.z, v.position.x);
        v.uv = {ang / (2.0f * math::kPi) + 0.5f, 0.5f - v.normal.y * 0.5f};
        Vec3 t{-std::sin(ang), 0.0f, std::cos(ang)};
        v.tangent = {t.x, t.y, t.z, 1.0f};
    }
    return m;
}

inline renderer::MeshData make_mirror_puddle_mesh(f32 radius) {
    renderer::MeshData m;
    constexpr int kSegs = 32;
    const Vec4 col = renderer::material_color(renderer::Material::Water, {0.03f, 0.025f, 0.02f});
    m.vertices.push_back({{0, 0.035f, 0}, {0, 1, 0}, col, {0.5f, 0.5f}, {1, 0, 0, 1}});
    for (int i = 0; i <= kSegs; ++i) {
        const f32 a = (static_cast<f32>(i) / kSegs) * 2.0f * math::kPi;
        const f32 w = 0.78f + 0.22f * std::sin(a * 3.0f + 0.5f) + 0.12f * std::cos(a * 5.0f - 0.8f);
        m.vertices.push_back({{std::cos(a) * radius * w, 0.035f, std::sin(a) * radius * 1.25f * w},
                              {0, 1, 0}, col, {0.5f + 0.5f * std::cos(a), 0.5f + 0.5f * std::sin(a)}, {1, 0, 0, 1}});
    }
    for (int i = 1; i <= kSegs; ++i) {
        m.indices.insert(m.indices.end(), {0, static_cast<u32>(i + 1), static_cast<u32>(i)});
    }
    return m;
}

// Subdivided 3D PBR Ground Plane (with exact UVs & Tangents for Normal + Steep POM + World-Lock UV)
inline renderer::MeshData make_pbr_plane(f32 size = 16.0f, int segs = 16, f32 uv_repeat = 0.0f) {
    renderer::MeshData m;
    const f32 half = size * 0.5f;
    const f32 uv_rep = (uv_repeat > 0.0f) ? uv_repeat : (size * 0.35f);
    m.vertices.reserve(static_cast<usize>((segs + 1) * (segs + 1)));
    for (int j = 0; j <= segs; ++j) {
        const f32 tz = static_cast<f32>(j) / static_cast<f32>(segs);
        for (int i = 0; i <= segs; ++i) {
            const f32 tx = static_cast<f32>(i) / static_cast<f32>(segs);
            const f32 x = -half + tx * size;
            const f32 z = -half + tz * size;
            m.vertices.push_back({{x, 0.0f, z}, {0.0f, 1.0f, 0.0f}, {1.0f, 1.0f, 1.0f, 0.0f},
                                  {tx * uv_rep, tz * uv_rep}, {1.0f, 0.0f, 0.0f, -1.0f}});
        }
    }
    for (int j = 0; j < segs; ++j) {
        for (int i = 0; i < segs; ++i) {
            const u32 a = static_cast<u32>(j * (segs + 1) + i);
            const u32 b = a + 1;
            const u32 c = a + static_cast<u32>(segs + 1);
            const u32 d = c + 1;
            m.indices.insert(m.indices.end(), {a, c, d, a, d, b});
        }
    }
    return m;
}

// Glowing Emissive Light Bulb Orb for draggable 3D Point Lights
inline renderer::MeshData make_light_orb(f32 radius = 0.28f, const Vec3& color = {1.0f, 0.78f, 0.42f}) {
    renderer::MeshData m = renderer::make_icosphere(2);
    const Vec4 col = renderer::material_color(renderer::Material::Emissive, color);
    for (auto& v : m.vertices) {
        v.position = v.position * radius;
        v.color = col;
    }
    return m;
}

// Procedural Terrain height function (smooth valley basin at center + ridged mountains around perimeter!)
inline f32 craft_terrain_height(f32 x, f32 z, f32 amp, f32 freq, f32 seed) noexcept {
    auto h2 = [](int ix, int iz, u32 s) noexcept -> f32 {
        u32 h = static_cast<u32>(ix) * 374761393u + static_cast<u32>(iz) * 668265263u + s * 1442695041u;
        h = (h ^ (h >> 13u)) * 1274126177u;
        return static_cast<f32>((h ^ (h >> 16u)) & 0xFFFFu) / 65535.0f;
    };
    auto vnoise = [&](f32 px, f32 pz, u32 s) noexcept -> f32 {
        const f32 fx = std::floor(px), fz = std::floor(pz);
        const int ix = static_cast<int>(fx), iz = static_cast<int>(fz);
        const f32 tx = px - fx, tz = pz - fz;
        const f32 ux = tx * tx * (3.0f - 2.0f * tx);
        const f32 uz = tz * tz * (3.0f - 2.0f * tz);
        const f32 a = h2(ix, iz, s), b = h2(ix + 1, iz, s), c = h2(ix, iz + 1, s), d = h2(ix + 1, iz + 1, s);
        return math::lerp(math::lerp(a, b, ux), math::lerp(c, d, ux), uz);
    };
    const u32 s = static_cast<u32>(std::max(1.0f, seed * 17.0f));
    f32 sum = 0.0f, a = 0.55f, f = freq;
    for (int oct = 0; oct < 5; ++oct) {
        const f32 n = vnoise(x * f + seed * 3.1f, z * f - seed * 1.9f, s + static_cast<u32>(oct * 29));
        const f32 rid = 1.0f - std::abs(n * 2.0f - 1.0f);
        sum += a * (rid * rid * 0.65f + n * 0.35f);
        f *= 2.05f;
        a *= 0.48f;
    }
    // Flat playable studio clearing near the origin so Planes & imported .glb models sit cleanly flush in the valley!
    const f32 dist = std::hypot(x, z);
    const f32 clearing = std::clamp((dist - 12.0f) / 18.0f, 0.0f, 1.0f);
    const f32 rim_boost = 1.0f + std::clamp((dist - 22.0f) / 38.0f, 0.0f, 1.8f);
    return (sum - 0.18f) * amp * (0.015f + 0.985f * clearing * clearing) * rim_boost;
}

inline renderer::MeshData make_procedural_terrain(f32 size = 110.0f, int segs = 104,
                                                  f32 amp = 16.0f, f32 freq = 0.032f, f32 seed = 42.0f) {
    renderer::MeshData m;
    const f32 half = size * 0.5f;
    const f32 step = size / static_cast<f32>(segs);
    const f32 uv_rep = size * 0.14f;
    m.vertices.reserve(static_cast<usize>((segs + 1) * (segs + 1)));
    for (int j = 0; j <= segs; ++j) {
        const f32 tz = static_cast<f32>(j) / static_cast<f32>(segs);
        const f32 z = -half + tz * size;
        for (int i = 0; i <= segs; ++i) {
            const f32 tx = static_cast<f32>(i) / static_cast<f32>(segs);
            const f32 x = -half + tx * size;
            const f32 y = craft_terrain_height(x, z, amp, freq, seed);
            const f32 e = step * 0.65f;
            const f32 hx0 = craft_terrain_height(x - e, z, amp, freq, seed);
            const f32 hx1 = craft_terrain_height(x + e, z, amp, freq, seed);
            const f32 hz0 = craft_terrain_height(x, z - e, amp, freq, seed);
            const f32 hz1 = craft_terrain_height(x, z + e, amp, freq, seed);
            const Vec3 n = math::normalize(Vec3{hx0 - hx1, 2.0f * e, hz0 - hz1});
            const Vec3 t = math::normalize(Vec3{1.0f, (hx1 - hx0) / (2.0f * e), 0.0f});
            const Vec4 col = renderer::material_color(renderer::Material::Terrain, {1.0f, 1.0f, 1.0f});
            m.vertices.push_back({{x, y, z}, n, col, {tx * uv_rep, tz * uv_rep}, {t.x, t.y, t.z, -1.0f}});
        }
    }
    for (int j = 0; j < segs; ++j) {
        for (int i = 0; i < segs; ++i) {
            const u32 a = static_cast<u32>(j * (segs + 1) + i);
            const u32 b = a + 1;
            const u32 c = a + static_cast<u32>(segs + 1);
            const u32 d = c + 1;
            m.indices.insert(m.indices.end(), {a, c, d, a, d, b});
        }
    }
    return m;
}

struct TerrainRuntime {
    world::TerrainHeightfield hf;
    std::vector<world::TerrainVertexSample> samples;
    std::vector<renderer::Vertex> gpu_verts;
    world::TerrainShaderMode uploaded_shader_mode = world::TerrainShaderMode::PaintedBiome;
    u32 uploaded_grid = 0u;
};

struct TerrainSculptState {
    bool active = false;
    world::TerrainBrushSettings brush{};
    bool hover_valid = false;
    Vec3 hover_local{};
    Vec3 hover_world{};
    Vec3 hover_normal{0.0f, 1.0f, 0.0f};
    bool stroke_active = false;
    u32 stroke_counter = 0u;
    bool ramp_dragging = false;
    Vec2 ramp_start_local{};
    Vec2 ramp_end_local{};
    bool ramp_end_valid = false;
    f32 snow_line_ratio = 0.68f;
};

