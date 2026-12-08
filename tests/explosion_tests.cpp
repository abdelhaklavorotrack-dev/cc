// NOVA-LuminaRT explosion module tests. Build in the engine's doctest runner.
// Define NOVA_EXPLOSION_TESTS_STANDALONE to let doctest provide main().
// Define NOVA_EXPLOSION_NO_ALLOC_HOOK if the runner already overrides global new.
#ifdef NOVA_EXPLOSION_TESTS_STANDALONE
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#endif
#define NOVA_EXPLOSION_NO_ALLOC_HOOK
#include <doctest/doctest.h>
#include "nova/physics/explosion.hpp"

#include <atomic>
#include <cmath>
#include <cstdlib>
#include <new>
#include <limits>
#include <utility>

#ifndef NOVA_EXPLOSION_NO_ALLOC_HOOK
namespace { std::atomic<unsigned long long> g_explosion_allocs{0}; }
void* operator new(std::size_t n) {
    g_explosion_allocs.fetch_add(1,std::memory_order_relaxed);
    if(void* p=std::malloc(n?n:1)) return p;
    throw std::bad_alloc{};
}
void* operator new[](std::size_t n) {
    g_explosion_allocs.fetch_add(1,std::memory_order_relaxed);
    if(void* p=std::malloc(n?n:1)) return p;
    throw std::bad_alloc{};
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p,std::size_t) noexcept { std::free(p); }
void operator delete[](void* p,std::size_t) noexcept { std::free(p); }
#define NOVA_EXPLOSION_ALLOC_HOOK 1
#endif

using namespace nova;
using namespace nova::physics;
using nova::math::Vec3;

namespace {
bool finite3(const Vec3& p){return std::isfinite(p.x)&&std::isfinite(p.y)&&std::isfinite(p.z);}
}

TEST_CASE("GPU quality presets and frame plan have the expected pass order") {
    ExplosionConfig cfg{};
    cfg.quality=ExplosionQuality::High;
    ExplosionSystem fx(cfg);
    CHECK(fx.detonate(ExplosionPreset::HighExplosive,{1.0f,2.0f,3.0f},77)!=kExplosionInvalidId);
    const auto plan=fx.consume_gpu_plan();
    REQUIRE(plan.active);
    CHECK(plan.resolution==128);
    CHECK(plan.source_count==1);
    CHECK(plan.pressure_iterations==22);
    REQUIRE(plan.dispatch_count==2+1+1+1+1+1+22+1+1+1);
    CHECK(plan.dispatches[0].pass==ExplosionPass::Initialize);
    CHECK(plan.dispatches[0].velocity_write==ExplosionFieldSlot::A);
    CHECK(plan.dispatches[1].pass==ExplosionPass::Initialize);
    CHECK(plan.dispatches[1].velocity_write==ExplosionFieldSlot::B);
    CHECK(plan.dispatches[2].pass==ExplosionPass::Inject);
    CHECK(plan.dispatches[3].pass==ExplosionPass::AdvectVelocity);
    CHECK(plan.dispatches[4].pass==ExplosionPass::Vorticity);
    CHECK(plan.dispatches[5].pass==ExplosionPass::Divergence);
    CHECK(plan.dispatches[6].pass==ExplosionPass::PressureClear);
    CHECK(plan.dispatches[7].pass==ExplosionPass::PressureJacobi);
    CHECK(plan.dispatches[29].pass==ExplosionPass::ProjectVelocity);
    CHECK(plan.dispatches[30].pass==ExplosionPass::AdvectScalars);
    CHECK(plan.dispatches[31].pass==ExplosionPass::Combustion);
    CHECK(plan.uniforms.dims_source_count[3]==1);
    CHECK(plan.sources[0].center_radius[0]==doctest::Approx(1.0f));
    CHECK(plan.sources[0].center_radius[3]>0.0f);
}

TEST_CASE("source batches and maximum pressure budget never truncate the pass plan") {
    ExplosionConfig cfg{};
    cfg.quality=ExplosionQuality::High;
    cfg.pressure_iterations_high=80;
    ExplosionSystem fx(cfg);
    for(u32 i=0;i<7;++i) (void)fx.detonate(ExplosionPreset::HighExplosive,{static_cast<f32>(i),1.0f,0.0f},i+1);
    const auto first=fx.consume_gpu_plan();
    REQUIRE(first.source_count==6);
    CHECK(first.pressure_iterations==80);
    CHECK(first.dispatch_count==90);
    CHECK(first.dispatch_count<kExplosionMaxDispatches);
    const auto second=fx.consume_gpu_plan();
    CHECK(second.source_count==1);
}

TEST_CASE("source packet is consumed once and low/medium grids scale") {
    for (auto [quality,n] : {std::pair{ExplosionQuality::Low,64u},std::pair{ExplosionQuality::Medium,96u}}) {
        ExplosionConfig cfg{}; cfg.quality=quality; ExplosionSystem fx(cfg);
        (void)fx.detonate(ExplosionPreset::GroundImpact,{0,1,0},123);
        const auto first=fx.consume_gpu_plan();
        REQUIRE(first.source_count==1);
        const auto second=fx.consume_gpu_plan();
        CHECK(second.source_count==0);
        CHECK(first.resolution==n);
        CHECK(second.active);
    }
}

TEST_CASE("detonation is deterministic and produces finite particles and metadata") {
    ExplosionSystem a,b;
    const Vec3 at{3.0f,0.2f,-1.0f};
    const auto ia=a.detonate(ExplosionPreset::BuriedCharge,at,0x12345678ull);
    const auto ib=b.detonate(ExplosionPreset::BuriedCharge,at,0x12345678ull);
    CHECK(ia==ib);
    REQUIRE(a.active_particle_count()==kExplosionParticlesPerBurst);
    REQUIRE(b.active_particle_count()==kExplosionParticlesPerBurst);
    for(u32 i=0;i<kExplosionParticlesPerBurst;++i){
        const auto& pa=a.particles()[i]; const auto& pb=b.particles()[i];
        CHECK(finite3(pa.position)); CHECK(finite3(pa.velocity));
        CHECK(pa.position.x==pb.position.x);
        CHECK(pa.position.y==pb.position.y);
        CHECK(pa.position.z==pb.position.z);
        CHECK(pa.velocity.x==pb.velocity.x);
        CHECK(pa.velocity.y==pb.velocity.y);
        CHECK(pa.velocity.z==pb.velocity.z);
        CHECK(pa.lifetime>0.0f);
    }
    u32 count=0; const auto visual=a.visuals(count);
    REQUIRE(count==1);
    CHECK(visual[0].id==ia);
    CHECK(visual[0].shock_strength>0.0f);
    CHECK(visual[0].light_intensity>0.0f);
    CHECK(visual[0].preset==ExplosionPreset::BuriedCharge);
}

TEST_CASE("audio event includes propagation delay in metres") {
    ExplosionConfig cfg{}; cfg.world_scale=100.0f;
    ExplosionSystem fx(cfg);
    fx.set_listener({34300.0f,0.0f,0.0f});
    (void)fx.detonate(ExplosionPreset::HighExplosive,{0.0f,0.0f,0.0f},1);
    const auto audio=fx.consume_audio_cues();
    REQUIRE(audio.count==1);
    CHECK(audio.cues[0].delay_seconds==doctest::Approx(1.0f).epsilon(1e-4));
    CHECK(audio.cues[0].active);
}

TEST_CASE("air raid drops are staggered and impact automatically") {
    ExplosionConfig cfg{}; cfg.domain.ground_y=0.0f;
    ExplosionSystem fx(cfg);
    fx.schedule_air_raid({0.0f,0.0f,0.0f},4,5.0f,0.5f,42);
    CHECK(fx.scheduled_drop_count()==4);
    CHECK(fx.active_bomb_count()==0);
    fx.step(0.1f);
    CHECK(fx.active_bomb_count()==1);
    CHECK(fx.scheduled_drop_count()==3);
    for(int i=0;i<240;++i) fx.step(1.0f/60.0f);
    CHECK(fx.active_bomb_count()<4);
    CHECK(fx.active_particle_count()>0);
    CHECK(fx.consume_audio_cues().count>0);
    const auto plan=fx.consume_gpu_plan();
    CHECK(plan.source_count>0);
}

TEST_CASE("FractureSystem receives the blast and breaks structural bonds") {
    const ConvexMesh box = make_box_mesh({1.0f, 1.0f, 1.0f}, {0.0f, 1.0f, 0.0f});
    FractureParams fp{}; fp.cell_count = 16; fp.seed = 9;
    auto asset = std::make_shared<FractureAsset>();
    REQUIRE(fracture({&box, 1}, fp, fracture_material(FractureMaterialPreset::Concrete), *asset));
    FractureSystem fs;
    FractureInstanceDesc d{};
    d.asset = asset;
    d.position = {0.0f, 0.0f, 0.0f};
    REQUIRE(fs.add_instance(d) != kInvalidFractureInstance);
    fs.update();
    REQUIRE(fs.stats().intact_bonds > 0);
    ExplosionSystem fx;
    fx.attach_destructibles(&fs);
    (void)fx.detonate(ExplosionPreset::GroundImpact, {0.0f, 1.0f, 0.0f}, 15);
    fs.update();
    CHECK(fs.stats().broken_bonds > 0);
}

#ifdef NOVA_EXPLOSION_ALLOC_HOOK
TEST_CASE("ExplosionSystem::step performs no heap allocations") {
    ExplosionSystem fx;
    fx.detonate(ExplosionPreset::HighExplosive,{0.0f,1.0f,0.0f},77);
    fx.schedule_air_raid({0.0f,0.0f,0.0f},6,4.0f,0.2f,991);
    (void)fx.consume_gpu_plan();
    const auto before=g_explosion_allocs.load(std::memory_order_relaxed);
    for(int i=0;i<240;++i){
        fx.step(1.0f/60.0f,{2.0f,3.0f,4.0f});
        (void)fx.consume_gpu_plan();
        (void)fx.consume_audio_cues();
    }
    CHECK(g_explosion_allocs.load(std::memory_order_relaxed)==before);
}
#endif

TEST_CASE("invalid dt is ignored and reset clears all transient state") {
    ExplosionSystem fx;
    (void)fx.detonate(ExplosionPreset::HighExplosive,{0.0f,1.0f,0.0f},1);
    const f64 t=fx.simulation_time();
    fx.step(std::numeric_limits<f32>::quiet_NaN());
    fx.step(-1.0f);
    CHECK(fx.simulation_time()==t);
    fx.reset();
    CHECK(fx.active_particle_count()==0);
    CHECK(fx.active_bomb_count()==0);
    CHECK(fx.scheduled_drop_count()==0);
    u32 n=0; (void)fx.visuals(n); CHECK(n==0);
}
