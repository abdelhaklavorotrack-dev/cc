// =====================================================================================
// NOVA-LuminaRT :: nova::physics :: real-time volumetric explosions
// Header-only C++23 control/data module. No Vulkan headers, renderer calls, or third-party
// libraries. Pair with the GLSL 450 compute and volume/particle shaders delivered beside it.
//
// GPU solver: low-Mach incompressible flow (semi-Lagrangian advection + pressure projection),
// buoyant hot gas, cooling/fuel combustion, vorticity confinement and density transport.
// One shared world-space 3D field receives up to six new burst sources per dispatch batch;
// overlapping smoke/fire therefore mixes naturally and costs one field, not six volumes.
// Quality presets: 64^3 / 96^3 / 128^3, RGBA16F velocity+scalar ping-pong, R16F pressure.
// C++ owns deterministic events, bursts, particles, light/shock/audio data and a fixed GPU
// dispatch plan. The host owns images, descriptors, command buffers, barriers and rendering.
//
// Coordinates and SI contract: world positions/domain are engine units; world_scale is
// engine units per metre. Config radii, speed, gravity, density rates and audio distance use
// SI units and are converted at the interface. Right-handed, +Y up.
//
// Host integration sketch (10 lines):
//   nova::physics::ExplosionSystem fx;
//   fx.attach_destructibles(&buildingSim);
//   fx.set_listener(cameraWorldPosition);
//   fx.detonate(nova::physics::ExplosionPreset::GroundImpact, hitPoint, 42);
//   fx.step(frameDt, cameraWorldPosition);
//   auto plan = fx.consume_gpu_plan(); // no Vulkan calls here
//   for (const auto& pass : plan.dispatches) host.dispatch_explosion_pass(pass, plan);
//   host.insert_compute_image_barriers_between_passes();
//   host.raymarch_volume(plan); host.draw_particles(fx.particles());
//   // Consume fx.visuals() and fx.consume_audio_cues() for camera/light/audio.
// =====================================================================================
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>

#include "nova/math/math.hpp"
#include "nova/physics/fracture_runtime.hpp"

namespace nova::physics {

using nova::math::Vec3;
using nova::math::Vec4;

inline constexpr u32 kExplosionMaxSources = 6;
inline constexpr u32 kExplosionMaxDispatches = 128;
inline constexpr u32 kExplosionMaxRaidDrops = 24;
inline constexpr u32 kExplosionParticlesPerBurst = 128;
inline constexpr u32 kExplosionMaxParticles = kExplosionMaxSources * kExplosionParticlesPerBurst;
inline constexpr u32 kExplosionMaxVisuals = 12;
inline constexpr u32 kExplosionMaxAudioCues = 24;
inline constexpr u32 kExplosionMaxPendingSources = 24;
inline constexpr u32 kExplosionInvalidId = 0;

namespace explosion_detail {
struct V3 { f32 x=0, y=0, z=0; };
[[nodiscard]] constexpr V3 add(V3 a, V3 b) noexcept { return {a.x+b.x,a.y+b.y,a.z+b.z}; }
[[nodiscard]] constexpr V3 sub(V3 a, V3 b) noexcept { return {a.x-b.x,a.y-b.y,a.z-b.z}; }
[[nodiscard]] constexpr V3 mul(V3 a, f32 s) noexcept { return {a.x*s,a.y*s,a.z*s}; }
[[nodiscard]] constexpr f32 dot(V3 a, V3 b) noexcept { return a.x*b.x+a.y*b.y+a.z*b.z; }
[[nodiscard]] inline f32 length(V3 a) noexcept { return std::sqrt(dot(a,a)); }
[[nodiscard]] inline V3 normalized(V3 a) noexcept { const f32 l=length(a); return l>1e-8f?mul(a,1.0f/l):V3{0,1,0}; }
[[nodiscard]] inline bool finite(V3 a) noexcept { return std::isfinite(a.x)&&std::isfinite(a.y)&&std::isfinite(a.z); }
[[nodiscard]] inline V3 from(const Vec3& v) noexcept { return {v.x,v.y,v.z}; }
[[nodiscard]] inline Vec3 to_vec3(V3 v) noexcept { return Vec3{v.x,v.y,v.z}; }

class Rng {
public:
    explicit constexpr Rng(std::uint64_t s) noexcept : state_(s ^ 0x9E3779B97F4A7C15ull) {}
    constexpr std::uint64_t next() noexcept {
        std::uint64_t z=(state_+=0x9E3779B97F4A7C15ull);
        z=(z^(z>>30))*0xBF58476D1CE4E5B9ull; z=(z^(z>>27))*0x94D049BB133111EBull;
        return z^(z>>31);
    }
    [[nodiscard]] constexpr f32 unit() noexcept { return static_cast<f32>(next()>>40)*(1.0f/16777216.0f); }
    [[nodiscard]] constexpr f32 range(f32 a,f32 b) noexcept { return a+(b-a)*unit(); }
private: std::uint64_t state_;
};

[[nodiscard]] inline f32 finite_or(f32 x, f32 fallback) noexcept { return std::isfinite(x)?x:fallback; }
} // namespace explosion_detail

enum class ExplosionQuality : u8 { Low=0, Medium=1, High=2 };
enum class ExplosionPreset : u8 { HighExplosive=0, GroundImpact=1, BuriedCharge=2 };
enum class ExplosionParticleKind : u8 { Spark=0, Ember=1, Debris=2 };
enum class ExplosionPass : u8 {
    Initialize=0, Inject=1, AdvectVelocity=2, Vorticity=3, Divergence=4,
    PressureClear=5, PressureJacobi=6, ProjectVelocity=7,
    AdvectScalars=8, Combustion=9
};
enum class ExplosionFieldSlot : u8 { A=0, B=1 };

struct ExplosionDomain {
    Vec3 origin{-16.0f,0.0f,-16.0f};  // world/engine units
    Vec3 extent{32.0f,20.0f,32.0f};  // world/engine units
    f32 ground_y=0.0f;               // world/engine units
};

struct ExplosionConfig {
    ExplosionQuality quality=ExplosionQuality::Medium;
    ExplosionDomain domain{};
    f32 world_scale=1.0f;             // engine units per metre
    f32 gravity=9.81f;                // m/s^2
    f32 world_buoyancy=2.2f;          // engine acceleration per normalized temperature
    f32 vorticity=0.22f;              // confinement coefficient
    f32 velocity_dissipation=0.035f;  // 1/s exponential velocity decay, shader interprets consistently
    f32 smoke_dissipation=0.18f;     // 1/s
    f32 temperature_cooling=1.15f;    // 1/s
    u32 pressure_iterations_low=8;
    u32 pressure_iterations_medium=14;
    u32 pressure_iterations_high=22;
    f32 explosion_radius=5.5f;       // m
    f32 blast_speed=8.0f;             // m/s impact speed passed to DestructionSim
    f32 peak_temperature=1.0f;        // normalized fuel/heat injection
    f32 smoke_yield=0.72f;
    f32 sound_speed=343.0f;           // m/s
    f32 burst_duration=8.0f;          // seconds of light/shock effect metadata
    f32 max_particle_speed=34.0f;     // m/s
    f32 particle_drag=0.55f;          // 1/s
    f32 restitution=0.22f;
    f32 friction=0.66f;
};

// Must match std430 GLSL Source exactly: four 16-byte vectors, total 64 bytes.
struct alignas(16) ExplosionGpuSource {
    f32 center_radius[4]{};   // xyz engine units, radius engine units
    f32 impulse_heat[4]{};    // xyz engine units/s, normalized heat
    f32 smoke_fuel_soot[4]{}; // density, fuel, soot, preset id
    f32 age_seed_meta[4]{};   // age seconds, seed [0,1), normalized world_scale, spare
};
static_assert(sizeof(ExplosionGpuSource)==64);

// Must match the std140 simulation UBO declared in the compute shaders (80 bytes).
struct alignas(16) ExplosionSimUniform {
    f32 domain_min[4]{};              // xyz origin, ground_y
    f32 domain_size[4]{};             // xyz extent, world_scale
    u32 dims_source_count[4]{};       // xyz voxel resolution, source count
    f32 dt_vorticity_buoyancy_cooling[4]{}; // dt, vorticity, buoyancy, temperature cooling
    f32 dissipation[4]{};             // velocity, smoke, fuel, soot decay (1/s)
};
static_assert(sizeof(ExplosionSimUniform)==80);

struct ExplosionDispatch {
    ExplosionPass pass=ExplosionPass::Inject;
    ExplosionFieldSlot velocity_read=ExplosionFieldSlot::A;
    ExplosionFieldSlot velocity_write=ExplosionFieldSlot::B;
    ExplosionFieldSlot scalar_read=ExplosionFieldSlot::A;
    ExplosionFieldSlot scalar_write=ExplosionFieldSlot::B;
    ExplosionFieldSlot pressure_read=ExplosionFieldSlot::A;
    ExplosionFieldSlot pressure_write=ExplosionFieldSlot::B;
    u32 iteration=0;               // pressure Jacobi iteration index
    u32 shader_mode=0;             // push constant consumed by initialize/advect/pressure shader
    u32 workgroups_x=0, workgroups_y=0, workgroups_z=0; // local size 8x8x8
};

struct ExplosionFramePlan {
    ExplosionQuality quality=ExplosionQuality::Medium;
    u32 resolution=96;
    u32 source_count=0;
    u32 dispatch_count=0;
    u32 pressure_iterations=0;
    f32 dt=0.0f;
    ExplosionSimUniform uniforms{};
    std::array<ExplosionGpuSource,kExplosionMaxSources> sources{};
    std::array<ExplosionDispatch,kExplosionMaxDispatches> dispatches{};
    bool active=false;
};

struct ExplosionParticle {
    Vec3 position{};
    Vec3 velocity{};
    Vec4 color{};                 // linear HDR rgb and alpha
    f32 size=0.0f;                // engine units
    f32 age=0.0f, lifetime=0.0f;
    f32 seed=0.0f;                // stable per-particle random [0,1): use for sprite variation (never derive it from position)
    u8 material=0;                // debris only: 0 concrete, 1 brick, 2 wood splinter, 3 glass shard, 4 metal plate
    ExplosionParticleKind kind=ExplosionParticleKind::Spark;
    bool active=false;
};

struct ExplosionVisual {
    u32 id=0;
    Vec3 origin{};
    f32 age=0.0f;
    f32 shock_radius=0.0f;       // engine units
    f32 shock_strength=0.0f;     // normalized; feed camera/lens effect
    f32 light_intensity=0.0f;    // HDR scalar
    f32 light_radius=0.0f;       // engine units
    Vec3 light_color{1.0f,0.48f,0.16f};
    ExplosionPreset preset=ExplosionPreset::HighExplosive;
};

struct ExplosionAudioCue {
    u32 id=0;
    Vec3 origin{};
    f32 delay_seconds=0.0f;      // schedule boom after distance / sound_speed
    f32 low_frequency=0.0f;      // normalized bass / rumble amount
    f32 high_frequency=0.0f;     // normalized transient amount
    bool active=false;
};
struct ExplosionAudioBatch {
    std::array<ExplosionAudioCue,kExplosionMaxAudioCues> cues{};
    u32 count=0;
};

struct ExplosionBomb {
    u32 id=0;
    Vec3 position{};
    Vec3 velocity{};
    Vec3 target{};
    f32 lifetime=0.0f;
    f32 age=0.0f;
    std::uint64_t seed=0;
    ExplosionPreset impact_preset=ExplosionPreset::GroundImpact;
    bool active=false;
};

// Optional world query so sparks / embers / debris bounce off buildings and terrain instead of falling through them.
// Cast a ray from `origin` along unit `dir` up to `max_dist`; return true and fill `point` / `normal` on a hit.
using ExplosionRayHitFn = bool (*)(void* user, const Vec3& origin, const Vec3& dir, f32 max_dist, Vec3& point, Vec3& normal);

class ExplosionSystem {
public:
    explicit ExplosionSystem(const ExplosionConfig& config={}) noexcept { configure(config); }

    void configure(const ExplosionConfig& config) noexcept {
        cfg_=sanitize(config);
        reset();
    }
    [[nodiscard]] const ExplosionConfig& config() const noexcept { return cfg_; }
    void notify_gpu_resources_reset() noexcept { gpu_initialized_=false; velocity_slot_=scalar_slot_=pressure_slot_=0; }
    void attach_destructibles(FractureSystem* sim) noexcept { destructibles_=sim; }
    // Keeps sparks / bombs on the real ground height of the scene without resetting running effects.
    void set_collision_query(ExplosionRayHitFn fn, void* user) noexcept { hit_fn_=fn; hit_user_=user; }
    void set_ground_y(f32 y) noexcept { if (std::isfinite(y)) cfg_.domain.ground_y=y; }
    void set_listener(Vec3 world_position) noexcept {
        if (explosion_detail::finite(explosion_detail::from(world_position))) listener_=world_position;
    }

    // Creates the fire/smoke source, deterministic CPU particles, light/shock metadata,
    // delayed audio cue, and (if attached) applies the matching impulse to DestructionSim.
    [[nodiscard]] u32 detonate(ExplosionPreset preset, Vec3 world_position,
                              std::uint64_t seed=0xE7710510ull) noexcept {
        using namespace explosion_detail;
        if (!finite(from(world_position))) return kExplosionInvalidId;
        const u32 id=next_id_++;
        Event* ev=allocate_event();
        *ev=Event{}; ev->id=id; ev->origin=world_position; ev->seed=seed; ev->preset=preset;
        ev->active=true; ev->time=clock_;
        ev->radius_m=cfg_.explosion_radius*(preset==ExplosionPreset::BuriedCharge?0.86f:1.0f);
        ev->source_age=0.0f;
        append_source(*ev);
        spawn_particles(*ev);
        gpu_active_until_=std::max(gpu_active_until_,clock_+cfg_.burst_duration+2.0f);
        if (destructibles_) {
            const f32 peak_pa = std::max(1.0e6f, cfg_.blast_speed * cfg_.blast_speed * 2.5e5f);
            destructibles_->apply_blast(world_position, ev->radius_m, peak_pa);
        }
        push_audio(*ev);
        return id;
    }

    // A deterministic bomber-stick/air-raid preset. Bombs are exposed for host rendering;
    // each bomb follows a ballistic path and detonates when it reaches domain.ground_y.
    // count is clamped to 24, spacing/interval are metres/seconds, seed never uses rand().
    void schedule_air_raid(Vec3 center, u32 count=9, f32 spacing_m=7.0f,
                           f32 interval=0.42f, std::uint64_t seed=0xA17A1Dull) noexcept {
        using namespace explosion_detail;
        if (!finite(from(center))) return;
        count=std::clamp<u32>(count,1u,kExplosionMaxRaidDrops);
        spacing_m=std::max(0.5f,finite_or(spacing_m,7.0f));
        interval=std::max(0.05f,finite_or(interval,0.42f));
        Rng rng(seed);
        const f32 ws=cfg_.world_scale, flight=2.4f;
        for (u32 i=0;i<count;++i) {
            ScheduledDrop* d=allocate_drop();
            *d=ScheduledDrop{}; d->active=true; d->due=clock_+static_cast<f64>(i)*interval;
            const f32 lane=(static_cast<f32>(i)-0.5f*static_cast<f32>(count-1))*spacing_m*ws;
            const f32 jitter=rng.range(-0.22f,0.22f)*spacing_m*ws;
            d->target=Vec3{center.x+lane,cfg_.domain.ground_y,center.z+jitter};
            const f32 initial_down=2.0f*ws;
            const f32 h=std::max(12.0f,0.5f*cfg_.gravity*flight*flight+2.0f*flight)*ws;
            const f32 sx=d->target.x+rng.range(-2.0f,2.0f)*ws;
            const f32 sz=d->target.z-6.0f*ws;
            d->start=Vec3{sx,cfg_.domain.ground_y+h,sz};
            d->velocity=Vec3{(d->target.x-sx)/flight,-initial_down,(d->target.z-sz)/flight};
            d->flight=flight; d->seed=rng.next();
        }
    }

    // Fixed-step CPU particles, bomb trajectories, event ages, and visual lifetimes.
    // No heap allocations. `listener_world` can be updated each frame for sound delay.
    void step(f32 dt, Vec3 listener_world) noexcept {
        if (explosion_detail::finite(explosion_detail::from(listener_world))) listener_=listener_world;
        if (!(dt>0.0f)||!std::isfinite(dt)) return;
        dt=std::min(dt,0.1f);
        const u32 n=std::clamp<u32>(static_cast<u32>(std::ceil(dt*120.0f)),1u,12u);
        const f32 h=dt/static_cast<f32>(n);
        std::array<Vec3,kExplosionMaxParticles> prev_pos;
        if (hit_fn_) for (u32 i=0;i<kExplosionMaxParticles;++i) prev_pos[i]=particles_[i].position;
        for (u32 i=0;i<n;++i) { clock_+=h; substep(h); }
        if (hit_fn_) collide_particles_with_world(prev_pos);
        last_dt_=dt;
        for (Event& e:events_) if (e.active) {
            e.age=static_cast<f32>(std::max(0.0,clock_-e.time));
            e.source_age=e.age;
            if (e.age>cfg_.burst_duration) e.active=false;
        }
        if (clock_>gpu_active_until_ && pending_count_==0) gpu_is_active_=false;
    }
    void step(f32 dt) noexcept { step(dt,listener_); }

    // Returns a self-contained fixed-capacity plan. The host creates/binds the documented
    // 3D images and dispatches these passes in order with compute write->read barriers.
    // Pending source packets are consumed once; simulated fields persist on the GPU.
    [[nodiscard]] ExplosionFramePlan consume_gpu_plan() noexcept {
        ExplosionFramePlan p{};
        p.quality=cfg_.quality;
        p.resolution=resolution(cfg_.quality);
        p.dt=last_dt_>0.0f?last_dt_:1.0f/60.0f;
        p.active=gpu_is_active_ || pending_count_>0;
        p.source_count=std::min<u32>(pending_count_,kExplosionMaxSources);
        for (u32 i=0;i<p.source_count;++i) p.sources[i]=pending_sources_[i];
        for (u32 i=p.source_count;i<pending_count_;++i) pending_sources_[i-p.source_count]=pending_sources_[i];
        pending_count_-=p.source_count;
        p.uniforms.domain_min[0]=cfg_.domain.origin.x; p.uniforms.domain_min[1]=cfg_.domain.origin.y;
        p.uniforms.domain_min[2]=cfg_.domain.origin.z; p.uniforms.domain_min[3]=cfg_.domain.ground_y;
        p.uniforms.domain_size[0]=cfg_.domain.extent.x; p.uniforms.domain_size[1]=cfg_.domain.extent.y;
        p.uniforms.domain_size[2]=cfg_.domain.extent.z; p.uniforms.domain_size[3]=cfg_.world_scale;
        p.uniforms.dims_source_count[0]=p.resolution; p.uniforms.dims_source_count[1]=p.resolution;
        p.uniforms.dims_source_count[2]=p.resolution; p.uniforms.dims_source_count[3]=p.source_count;
        p.uniforms.dt_vorticity_buoyancy_cooling[0]=p.dt;
        p.uniforms.dt_vorticity_buoyancy_cooling[1]=cfg_.vorticity;
        p.uniforms.dt_vorticity_buoyancy_cooling[2]=cfg_.world_buoyancy*cfg_.world_scale;
        p.uniforms.dt_vorticity_buoyancy_cooling[3]=cfg_.temperature_cooling;
        p.uniforms.dissipation[0]=cfg_.velocity_dissipation;
        p.uniforms.dissipation[1]=cfg_.smoke_dissipation;
        p.uniforms.dissipation[2]=0.08f;
        p.uniforms.dissipation[3]=0.035f;
        if (!p.active) return p;

        p.pressure_iterations=pressure_iterations(cfg_.quality);
        const u32 groups=(p.resolution+7u)/8u;
        auto push=[&](ExplosionPass pass,u32 iteration=0u,u32 mode=0u) {
            if (p.dispatch_count>=kExplosionMaxDispatches) return;
            ExplosionDispatch d{}; d.pass=pass; d.iteration=iteration; d.shader_mode=mode;
            d.workgroups_x=groups; d.workgroups_y=groups; d.workgroups_z=groups;
            d.velocity_read=static_cast<ExplosionFieldSlot>(velocity_slot_);
            d.scalar_read=static_cast<ExplosionFieldSlot>(scalar_slot_);
            d.pressure_read=static_cast<ExplosionFieldSlot>(pressure_slot_);
            d.velocity_write=static_cast<ExplosionFieldSlot>(1u-velocity_slot_);
            d.scalar_write=static_cast<ExplosionFieldSlot>(1u-scalar_slot_);
            d.pressure_write=static_cast<ExplosionFieldSlot>(1u-pressure_slot_);
            p.dispatches[p.dispatch_count++]=d;
        };
        if (!gpu_initialized_) {
            velocity_slot_=scalar_slot_=pressure_slot_=1;
            push(ExplosionPass::Initialize,0u,0u); // writes slot A
            velocity_slot_=scalar_slot_=pressure_slot_=0;
            push(ExplosionPass::Initialize,1u,1u); // writes slot B
            velocity_slot_=scalar_slot_=pressure_slot_=0;
            gpu_initialized_=true;
        }
        if (p.source_count>0) {
            push(ExplosionPass::Inject); velocity_slot_^=1u; scalar_slot_^=1u;
        }
        push(ExplosionPass::AdvectVelocity); velocity_slot_^=1u;
        push(ExplosionPass::Vorticity); velocity_slot_^=1u;
        push(ExplosionPass::Divergence);
        pressure_slot_=1; push(ExplosionPass::PressureClear); pressure_slot_=0;
        for (u32 i=0;i<p.pressure_iterations;++i) { push(ExplosionPass::PressureJacobi,i,1u); pressure_slot_^=1u; }
        push(ExplosionPass::ProjectVelocity); velocity_slot_^=1u;
        push(ExplosionPass::AdvectScalars,0u,1u); scalar_slot_^=1u;
        push(ExplosionPass::Combustion); scalar_slot_^=1u;
        gpu_is_active_=true;
        return p;
    }

    [[nodiscard]] std::array<ExplosionVisual,kExplosionMaxVisuals> visuals(u32& count) const noexcept {
        std::array<ExplosionVisual,kExplosionMaxVisuals> out{}; count=0;
        for (const Event& e:events_) if (e.active && count<out.size()) {
            ExplosionVisual v{}; v.id=e.id; v.origin=e.origin; v.age=e.age; v.preset=e.preset;
            const f32 ws=cfg_.world_scale, t=e.age;
            const f32 grow=1.0f-std::exp(-t/0.16f);
            v.shock_radius=e.radius_m*ws*(0.2f+1.9f*grow);
            v.shock_strength=std::exp(-t*2.8f)*(1.0f-grow*0.55f);
            const f32 heat=std::exp(-t/(e.preset==ExplosionPreset::BuriedCharge?0.42f:0.72f));
            v.light_intensity=18.0f*heat;
            v.light_radius=e.radius_m*ws*(0.75f+0.65f*grow);
            if (e.preset==ExplosionPreset::BuriedCharge) v.light_color=Vec3{1.0f,0.30f,0.075f};
            else if (e.preset==ExplosionPreset::GroundImpact) v.light_color=Vec3{1.0f,0.48f,0.17f};
            out[count++]=v;
        }
        return out;
    }
    [[nodiscard]] const std::array<ExplosionParticle,kExplosionMaxParticles>& particles() const noexcept { return particles_; }
    [[nodiscard]] const std::array<ExplosionBomb,kExplosionMaxRaidDrops>& bombs() const noexcept { return bombs_; }
    [[nodiscard]] u32 active_particle_count() const noexcept { u32 n=0; for (const auto& p:particles_) n+=p.active?1u:0u; return n; }
    [[nodiscard]] u32 active_bomb_count() const noexcept { u32 n=0; for (const auto& b:bombs_) n+=b.active?1u:0u; return n; }
    [[nodiscard]] u32 scheduled_drop_count() const noexcept { u32 n=0; for (const auto& d:scheduled_drops_) n+=d.active?1u:0u; return n; }
    [[nodiscard]] f64 simulation_time() const noexcept { return clock_; }

    [[nodiscard]] ExplosionAudioBatch consume_audio_cues() noexcept {
        ExplosionAudioBatch out{}; out.count=audio_count_;
        for (u32 i=0;i<audio_count_;++i) out.cues[i]=audio_[i];
        audio_count_=0;
        return out;
    }

    void reset() noexcept {
        for (auto& e:events_) e=Event{};
        for (auto& p:particles_) p=ExplosionParticle{};
        for (auto& b:bombs_) b=ExplosionBomb{};
        for (auto& d:scheduled_drops_) d=ScheduledDrop{};
        for (auto& s:pending_sources_) s=ExplosionGpuSource{};
        for (auto& a:audio_) a=ExplosionAudioCue{};
        pending_count_=audio_count_=0; particle_cursor_=0; next_id_=1; clock_=0.0;
        gpu_active_until_=0.0; gpu_is_active_=false; gpu_initialized_=false;
        velocity_slot_=scalar_slot_=pressure_slot_=0; last_dt_=1.0f/60.0f;
    }

private:
    struct Event {
        u32 id=0; Vec3 origin{}; std::uint64_t seed=0; ExplosionPreset preset=ExplosionPreset::HighExplosive;
        f64 time=0.0; f32 age=0.0f, source_age=0.0f, radius_m=0.0f; bool active=false;
    };
    struct ScheduledDrop {
        Vec3 start{}, velocity{}, target{}; f64 due=0.0; f32 flight=0.0f;
        std::uint64_t seed=0; bool active=false;
    };

    [[nodiscard]] static ExplosionConfig sanitize(ExplosionConfig c) noexcept {
        using explosion_detail::finite_or;
        if (static_cast<u8>(c.quality)>static_cast<u8>(ExplosionQuality::High)) c.quality=ExplosionQuality::Medium;
        c.world_scale=finite_or(c.world_scale,1.0f); if (!(c.world_scale>1e-5f)) c.world_scale=1.0f;
        c.gravity=std::max(0.0f,finite_or(c.gravity,9.81f));
        c.world_buoyancy=std::max(0.0f,finite_or(c.world_buoyancy,2.2f));
        c.vorticity=std::clamp(finite_or(c.vorticity,0.22f),0.0f,2.0f);
        c.velocity_dissipation=std::max(0.0f,finite_or(c.velocity_dissipation,0.035f));
        c.smoke_dissipation=std::max(0.0f,finite_or(c.smoke_dissipation,0.18f));
        c.temperature_cooling=std::max(0.0f,finite_or(c.temperature_cooling,1.15f));
        c.explosion_radius=std::max(0.1f,finite_or(c.explosion_radius,5.5f));
        c.blast_speed=std::max(0.0f,finite_or(c.blast_speed,8.0f));
        c.peak_temperature=std::clamp(finite_or(c.peak_temperature,1.0f),0.0f,8.0f);
        c.smoke_yield=std::clamp(finite_or(c.smoke_yield,0.72f),0.0f,4.0f);
        c.sound_speed=std::max(1.0f,finite_or(c.sound_speed,343.0f));
        c.burst_duration=std::clamp(finite_or(c.burst_duration,8.0f),1.0f,30.0f);
        c.max_particle_speed=std::max(0.0f,finite_or(c.max_particle_speed,34.0f));
        c.particle_drag=std::max(0.0f,finite_or(c.particle_drag,0.55f));
        c.restitution=std::clamp(finite_or(c.restitution,0.22f),0.0f,1.0f);
        c.friction=std::max(0.0f,finite_or(c.friction,0.66f));
        c.pressure_iterations_low=std::clamp<u32>(c.pressure_iterations_low,4u,80u);
        c.pressure_iterations_medium=std::clamp<u32>(c.pressure_iterations_medium,4u,80u);
        c.pressure_iterations_high=std::clamp<u32>(c.pressure_iterations_high,4u,80u);
        auto clean_vec=[](Vec3 v,Vec3 d) { return explosion_detail::finite(explosion_detail::from(v))?v:d; };
        c.domain.origin=clean_vec(c.domain.origin,Vec3{-16,0,-16});
        c.domain.extent=clean_vec(c.domain.extent,Vec3{32,20,32});
        c.domain.extent.x=std::max(0.1f,std::abs(c.domain.extent.x));
        c.domain.extent.y=std::max(0.1f,std::abs(c.domain.extent.y));
        c.domain.extent.z=std::max(0.1f,std::abs(c.domain.extent.z));
        c.domain.ground_y=finite_or(c.domain.ground_y,0.0f);
        return c;
    }
    [[nodiscard]] static u32 resolution(ExplosionQuality q) noexcept { return q==ExplosionQuality::Low?64u:(q==ExplosionQuality::High?128u:96u); }
    [[nodiscard]] u32 pressure_iterations(ExplosionQuality q) const noexcept {
        return q==ExplosionQuality::Low?cfg_.pressure_iterations_low:(q==ExplosionQuality::High?cfg_.pressure_iterations_high:cfg_.pressure_iterations_medium);
    }
    [[nodiscard]] Event* allocate_event() noexcept {
        for (Event& e:events_) if (!e.active) return &e;
        Event* oldest=&events_[0]; for (Event& e:events_) if (e.time<oldest->time) oldest=&e;
        return oldest;
    }
    [[nodiscard]] ExplosionBomb* allocate_bomb() noexcept {
        for (auto& b:bombs_) if (!b.active) return &b;
        ExplosionBomb* oldest=&bombs_[0]; for (auto& b:bombs_) if (b.age>oldest->age) oldest=&b;
        return oldest;
    }
    [[nodiscard]] ScheduledDrop* allocate_drop() noexcept {
        for (auto& d:scheduled_drops_) if (!d.active) return &d;
        ScheduledDrop* oldest=&scheduled_drops_[0];
        for (auto& d:scheduled_drops_) if (d.due<oldest->due) oldest=&d;
        return oldest;
    }
    void launch_due_drops() noexcept {
        for (ScheduledDrop& d:scheduled_drops_) if (d.active && d.due<=clock_) {
            ExplosionBomb* b=allocate_bomb(); *b=ExplosionBomb{};
            b->id=next_id_++; b->position=d.start; b->velocity=d.velocity; b->target=d.target;
            b->lifetime=d.flight; b->seed=d.seed; b->impact_preset=ExplosionPreset::GroundImpact; b->active=true;
            d.active=false;
        }
    }
    void append_source(const Event& e) noexcept {
        using namespace explosion_detail;
        if (pending_count_>=pending_sources_.size()) {
            for (u32 i=1;i<pending_count_;++i) pending_sources_[i-1]=pending_sources_[i];
            --pending_count_;
        }
        const f32 ws=cfg_.world_scale;
        const f32 radius=e.radius_m*ws;
        ExplosionGpuSource s{};
        s.center_radius[0]=e.origin.x; s.center_radius[1]=e.origin.y; s.center_radius[2]=e.origin.z; s.center_radius[3]=radius;
        const f32 lift=e.preset==ExplosionPreset::BuriedCharge?0.06f:0.28f;
        V3 dir=normalized(V3{0.0f,1.0f,lift});
        s.impulse_heat[0]=dir.x*cfg_.blast_speed*ws;
        s.impulse_heat[1]=dir.y*cfg_.blast_speed*ws;
        s.impulse_heat[2]=dir.z*cfg_.blast_speed*ws;
        s.impulse_heat[3]=cfg_.peak_temperature*(e.preset==ExplosionPreset::BuriedCharge?0.72f:1.0f);
        s.smoke_fuel_soot[0]=cfg_.smoke_yield;
        s.smoke_fuel_soot[1]=e.preset==ExplosionPreset::BuriedCharge?1.5f:1.0f;
        s.smoke_fuel_soot[2]=e.preset==ExplosionPreset::BuriedCharge?1.25f:0.35f;
        s.smoke_fuel_soot[3]=static_cast<f32>(static_cast<u8>(e.preset));
        Rng r(e.seed); s.age_seed_meta[0]=0.0f; s.age_seed_meta[1]=r.unit();
        s.age_seed_meta[2]=ws; s.age_seed_meta[3]=0.0f;
        pending_sources_[pending_count_++]=s;
    }
    void push_audio(const Event& e) noexcept {
        using namespace explosion_detail;
        if (audio_count_>=audio_.size()) { for (u32 i=1;i<audio_count_;++i) audio_[i-1]=audio_[i]; --audio_count_; }
        const f32 distance_m=length(sub(from(e.origin),from(listener_)))/cfg_.world_scale;
        ExplosionAudioCue cue{}; cue.id=e.id; cue.origin=e.origin;
        cue.delay_seconds=distance_m/cfg_.sound_speed;
        cue.low_frequency=e.preset==ExplosionPreset::BuriedCharge?1.0f:0.72f;
        cue.high_frequency=e.preset==ExplosionPreset::HighExplosive?0.92f:0.55f;
        cue.active=true; audio_[audio_count_++]=cue;
    }
    void spawn_particles(const Event& e) noexcept {
        using namespace explosion_detail;
        Rng rng(e.seed^0xD3B1A5ull);
        const f32 ws=cfg_.world_scale;
        // Many simultaneous bursts (air raids) share the fixed particle pool: shrink each burst instead of letting the
        // ring buffer overwrite - and visibly cut off - the sparks of earlier explosions that are still flying.
        u32 live=0; for (const Event& ev:events_) live+=ev.active?1u:0u;
        const u32 burst=std::clamp<u32>(kExplosionMaxParticles/std::max(live,1u),24u,kExplosionParticlesPerBurst);
        for (u32 i=0;i<burst;++i) {
            ExplosionParticle& p=particles_[particle_cursor_++%particles_.size()];
            p=ExplosionParticle{};
            p.seed=rng.unit();
            const f32 y=rng.range(-0.05f,1.0f), a=rng.range(0.0f,6.2831853f), r=std::sqrt(std::max(0.0f,1.0f-y*y));
            V3 d=normalized(V3{r*std::cos(a),y,r*std::sin(a)});
            const u32 band=i%8;
            p.kind=band<4?ExplosionParticleKind::Spark:(band<6?ExplosionParticleKind::Ember:ExplosionParticleKind::Debris);
            const f32 speed=std::min(cfg_.max_particle_speed,(p.kind==ExplosionParticleKind::Spark?10.0f+rng.unit()*22.0f:(p.kind==ExplosionParticleKind::Ember?3.0f+rng.unit()*8.0f:4.0f+rng.unit()*11.0f)))*ws;
            if (e.preset==ExplosionPreset::BuriedCharge) { d.y=std::max(0.18f,d.y); d=normalized(d); }
            p.position=Vec3{e.origin.x+d.x*0.20f*ws,e.origin.y+d.y*0.20f*ws,e.origin.z+d.z*0.20f*ws};
            p.velocity=Vec3{d.x*speed,d.y*speed,d.z*speed};
            if (p.kind==ExplosionParticleKind::Spark) p.color=Vec4{10.0f,3.8f,0.65f,1.0f};
            else if (p.kind==ExplosionParticleKind::Ember) p.color=Vec4{4.0f,0.82f,0.12f,1.0f};
            else p.color=Vec4{0.30f,0.265f,0.22f,1.0f}; // concrete / rubble tint (lit by the sun in the shard shader)
            p.size=(p.kind==ExplosionParticleKind::Debris?0.035f:0.012f)*ws*(0.55f+0.9f*rng.unit());
            p.lifetime=p.kind==ExplosionParticleKind::Spark?0.6f+rng.unit()*1.4f:(p.kind==ExplosionParticleKind::Ember?1.3f+rng.unit()*2.2f:2.0f+rng.unit()*3.5f);
            if (p.kind==ExplosionParticleKind::Debris) {
                const f32 mu=rng.unit(); // deterministic material pick: concrete 40%, brick 20%, wood 18%, glass 12%, metal 10%
                p.material=mu<0.40f?0u:(mu<0.60f?1u:(mu<0.78f?2u:(mu<0.90f?3u:4u)));
            }
            p.active=true;
        }
    }
    // One world ray per live particle per frame (previous -> current position), capped so a huge raid stays cheap.
    // A hit snaps the particle back to the surface and reflects its velocity with restitution + friction.
    void collide_particles_with_world(const std::array<Vec3,kExplosionMaxParticles>& prev) noexcept {
        using namespace explosion_detail;
        constexpr u32 kBudget=384;
        const u32 total=static_cast<u32>(particles_.size());
        u32 tested=0;
        for (u32 k=0;k<total && tested<kBudget;++k) {
            const u32 i=(collide_cursor_+k)%total;
            ExplosionParticle& p=particles_[i];
            if (!p.active) continue;
            const V3 a=from(prev[i]), b=from(p.position), d=sub(b,a);
            const f32 len=length(d);
            if (!(len>1e-4f)) continue;
            ++tested;
            const Vec3 dir=to_vec3(mul(d,1.0f/len));
            Vec3 pt{}, nrm{0.0f,1.0f,0.0f};
            if (!hit_fn_(hit_user_,prev[i],dir,len,pt,nrm)) continue;
            V3 n=normalized(from(nrm));
            V3 v=from(p.velocity);
            const f32 vn=dot(v,n);
            if (vn<0.0f) v=sub(v,mul(n,(1.0f+cfg_.restitution)*vn));
            const f32 keep=std::max(0.0f,1.0f-cfg_.friction*0.12f);
            const f32 vn2=dot(v,n);
            const V3 vt=sub(v,mul(n,vn2));
            v=add(mul(vt,keep),mul(n,vn2));
            p.position=to_vec3(add(from(pt),mul(n,0.015f*cfg_.world_scale)));
            p.velocity=to_vec3(v);
        }
        collide_cursor_=(collide_cursor_+tested)%total;
    }
    void substep(f32 h) noexcept {
        using namespace explosion_detail;
        const f32 ws=cfg_.world_scale;
        const f32 g=cfg_.gravity*ws;
        launch_due_drops();
        for (ExplosionParticle& p:particles_) if (p.active) {
            p.age+=h;
            if (p.age>=p.lifetime) { p.active=false; continue; }
            V3 v=from(p.velocity), pos=from(p.position);
            v.x/=1.0f+cfg_.particle_drag*h; v.z/=1.0f+cfg_.particle_drag*h;
            v.y=(v.y-g*h)/(1.0f+cfg_.particle_drag*h);
            pos=add(pos,mul(v,h));
            if (pos.y<cfg_.domain.ground_y) {
                pos.y=cfg_.domain.ground_y;
                if (v.y<0.0f) v.y=-v.y*cfg_.restitution;
                v.x*=1.0f-cfg_.friction*h; v.z*=1.0f-cfg_.friction*h;
                if (std::abs(v.y)<0.35f*ws) v.y=0.0f;
            }
            p.position=to_vec3(pos); p.velocity=to_vec3(v);
        }
        for (ExplosionBomb& b:bombs_) if (b.active) {
            b.age+=h;
            V3 p=from(b.position), v=from(b.velocity);
            v.y-=g*h; p=add(p,mul(v,h));
            b.position=to_vec3(p); b.velocity=to_vec3(v);
            if (p.y<=cfg_.domain.ground_y || b.age>=b.lifetime+0.5f) {
                const Vec3 at=b.target; const std::uint64_t seed=b.seed;
                b.active=false; (void)detonate(b.impact_preset,at,seed);
            }
        }
    }

    ExplosionConfig cfg_{};
    FractureSystem* destructibles_=nullptr;
    ExplosionRayHitFn hit_fn_=nullptr; void* hit_user_=nullptr; u32 collide_cursor_=0;
    Vec3 listener_{};
    std::array<Event,kExplosionMaxVisuals> events_{};
    std::array<ExplosionParticle,kExplosionMaxParticles> particles_{};
    std::array<ExplosionBomb,kExplosionMaxRaidDrops> bombs_{};
    std::array<ScheduledDrop,kExplosionMaxRaidDrops> scheduled_drops_{};
    std::array<ExplosionGpuSource,kExplosionMaxPendingSources> pending_sources_{};
    std::array<ExplosionAudioCue,kExplosionMaxAudioCues> audio_{};
    u32 pending_count_=0, audio_count_=0, particle_cursor_=0, next_id_=1;
    f64 clock_=0.0, gpu_active_until_=0.0;
    f32 last_dt_=1.0f/60.0f;
    bool gpu_is_active_=false, gpu_initialized_=false;
    u32 velocity_slot_=0, scalar_slot_=0, pressure_slot_=0;
};

} // namespace nova::physics
