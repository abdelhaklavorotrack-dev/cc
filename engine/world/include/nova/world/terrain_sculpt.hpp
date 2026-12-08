#pragma once
// ============================================================================
// NOVA Pro Terrain Heightfield & Sculpt/Paint Brush Engine
//
// Pure CPU core (zero Vulkan/renderer dependency) living in Nova::world so it
// compiles and unit-tests cleanly in every configuration.
// Provides:
//   - Mutable heightfield + 4-layer biome splatmap (Grass / Dirt / Rock / Snow)
//   - 9 Pro Brushes: Raise, Lower, Smooth, Flatten, Terrace, Noise, Erode, Paint, Ramp
//   - 5 Falloff Curves: Smooth, Linear, Spherical, Sharp, Plateau
//   - 6 Procedural Generators: Alpine, Hills, Canyon, Island, Dunes, Flat
//   - Bilinear height/normal sampling + accurate raymarch/bisection raycast
//   - Built-in 24-step Undo/Redo snapshot stack
//   - Lossless grid resampling (65 / 129 / 193) and compact binary serialization
// ============================================================================

#include "nova/core/types.hpp"
#include "nova/math/math.hpp"

#include <cstdint>
#include <deque>
#include <span>
#include <vector>

namespace nova::world {

enum class TerrainBrushKind : u8 {
    Raise = 0,
    Lower = 1,
    Smooth = 2,
    Flatten = 3,
    Terrace = 4,
    Noise = 5,
    Erode = 6,
    Paint = 7,
    Ramp = 8,
    Count = 9
};

enum class TerrainFalloff : u8 {
    Smooth = 0,
    Linear = 1,
    Spherical = 2,
    Sharp = 3,
    Plateau = 4,
    Count = 5
};

enum class TerrainLayer : u8 {
    Grass = 0,
    Dirt = 1,
    Rock = 2,
    Snow = 3,
    Count = 4
};

enum class TerrainPreset : u8 {
    Alpine = 0,
    Hills = 1,
    Canyon = 2,
    Island = 3,
    Dunes = 4,
    Flat = 5,
    Count = 6
};

enum class TerrainShaderMode : u8 {
    PaintedBiome = 0, // Vertex biome splat colors + GPU MAT_DIRT 3D fBM & normal bump
    WorldAlpine = 1,  // Legacy MAT_TERRAIN procedural alpine world shader
    PbrMaterial = 2,  // Custom PBR texture material assigned in Material & UV
    Count = 3
};

struct TerrainBrushSettings {
    TerrainBrushKind kind = TerrainBrushKind::Raise;
    TerrainFalloff falloff = TerrainFalloff::Smooth;
    TerrainLayer paint_layer = TerrainLayer::Grass;
    f32 radius = 8.0f;           // meters in terrain local XZ
    f32 strength = 0.65f;        // 0.05..2.0
    f32 target_height = 2.0f;    // Flatten target height (local Y)
    f32 terrace_step = 2.0f;     // Terrace vertical step size (m)
    f32 noise_freq = 0.16f;      // Noise brush frequency
    f32 erosion_talus = 36.0f;   // Degrees for thermal erosion slope threshold
    f32 ramp_width = 5.0f;       // Ramp / road half-width (m)
    bool auto_biome_on_sculpt = true;
    bool ramp_paint_dirt = true;
};

struct TerrainDirtyRect {
    u32 min_x = 0;
    u32 max_x = 0;
    u32 min_z = 0;
    u32 max_z = 0;
    bool valid = false;

    void expand(u32 x0, u32 x1, u32 z0, u32 z1) noexcept {
        if (!valid) {
            min_x = x0; max_x = x1; min_z = z0; max_z = z1;
            valid = true;
        } else {
            if (x0 < min_x) min_x = x0;
            if (x1 > max_x) max_x = x1;
            if (z0 < min_z) min_z = z0;
            if (z1 > max_z) max_z = z1;
        }
    }
};

struct TerrainVertexSample {
    math::Vec3 position{};
    math::Vec3 normal{0.0f, 1.0f, 0.0f};
    math::Vec3 biome_rgb{0.35f, 0.42f, 0.24f};
    math::Vec2 uv{};
    math::Vec4 tangent{1.0f, 0.0f, 0.0f, -1.0f};
};

class TerrainHeightfield {
public:
    static constexpr u32 kMinGrid = 17;
    static constexpr u32 kMaxGrid = 257;
    static constexpr usize kMaxUndoSteps = 24;

    TerrainHeightfield() = default;
    explicit TerrainHeightfield(u32 grid_verts, f32 world_size = 120.0f);

    void init(u32 grid_verts, f32 world_size);
    void resize_grid(u32 new_grid_verts);
    void set_size(f32 new_world_size) noexcept { size_ = (new_world_size < 10.0f) ? 10.0f : new_world_size; }

    [[nodiscard]] bool empty() const noexcept { return grid_ < 2 || heights_.size() != static_cast<usize>(grid_) * grid_; }
    [[nodiscard]] u32 grid() const noexcept { return grid_; }
    [[nodiscard]] f32 size() const noexcept { return size_; }
    [[nodiscard]] f32 cell_size() const noexcept { return (grid_ > 1) ? size_ / static_cast<f32>(grid_ - 1) : 1.0f; }
    [[nodiscard]] usize vertex_count() const noexcept { return heights_.size(); }
    [[nodiscard]] usize triangle_count() const noexcept {
        return (grid_ > 1) ? static_cast<usize>(grid_ - 1) * (grid_ - 1) * 2u : 0u;
    }

    [[nodiscard]] const std::vector<f32>& heights() const noexcept { return heights_; }
    [[nodiscard]] std::vector<f32>& heights() noexcept { return heights_; }
    [[nodiscard]] const std::vector<math::Vec4>& splat() const noexcept { return splat_; }
    [[nodiscard]] std::vector<math::Vec4>& splat() noexcept { return splat_; }

    [[nodiscard]] f32 height_at_index(u32 ix, u32 iz) const noexcept;
    [[nodiscard]] math::Vec4 splat_at_index(u32 ix, u32 iz) const noexcept;
    [[nodiscard]] f32 min_height() const noexcept;
    [[nodiscard]] f32 max_height() const noexcept;

    // Bilinear local-space queries (lx, lz in [-size/2, +size/2])
    [[nodiscard]] f32 sample_height(f32 lx, f32 lz) const noexcept;
    [[nodiscard]] math::Vec3 sample_normal(f32 lx, f32 lz) const noexcept;
    [[nodiscard]] math::Vec4 sample_splat(f32 lx, f32 lz) const noexcept;

    // Exact raycast against the heightfield in terrain local space
    [[nodiscard]] bool raycast(const math::Vec3& local_o, const math::Vec3& local_d,
                               f32 max_dist, math::Vec3& out_hit) const noexcept;

    // Procedural generators & global passes
    void generate_preset(TerrainPreset preset, f32 amp, f32 freq, f32 seed);
    void auto_paint_biomes(f32 snow_line_ratio = 0.68f);
    void apply_global_erosion(u32 iterations = 8, f32 talus_deg = 36.0f, f32 rate = 0.35f);
    void flatten_all(f32 target_y = 0.0f);

    // Real-time brush sculpting & layer painting (returns dirty grid region)
    TerrainDirtyRect apply_brush(f32 lx, f32 lz, const TerrainBrushSettings& brush,
                                 f32 dt, bool invert = false, u32 stroke_seed = 0);

    // Click-drag graded road / ramp between two terrain-local XZ endpoints
    TerrainDirtyRect apply_ramp(const math::Vec2& start_xz, const math::Vec2& end_xz,
                                f32 half_width, f32 strength = 1.0f, bool paint_dirt = true);

    // Falloff curve evaluation for t in [0, 1] (0 = center, 1 = outer edge)
    [[nodiscard]] static f32 eval_falloff(f32 t, TerrainFalloff curve) noexcept;

    // Biome color synthesis for vertex (ix, iz) given its normal and splat weights
    [[nodiscard]] math::Vec3 compute_biome_rgb(u32 ix, u32 iz, const math::Vec3& normal) const noexcept;

    // Build full vertex sample array + triangle index buffer (matches NOVA's winding)
    void build_mesh_samples(std::vector<TerrainVertexSample>& out_verts,
                            std::vector<u32>& out_indices) const;

    // Fast dirty-rect vertex update (recomputes normals, tangents, biome colors only in affected rect + 1-cell border)
    void update_mesh_samples(std::vector<TerrainVertexSample>& verts,
                             const TerrainDirtyRect& dirty) const;

    // Undo / Redo snapshots
    void push_undo();
    bool undo();
    bool redo();
    void clear_history() noexcept { undo_stack_.clear(); redo_stack_.clear(); }
    [[nodiscard]] bool can_undo() const noexcept { return !undo_stack_.empty(); }
    [[nodiscard]] bool can_redo() const noexcept { return !redo_stack_.empty(); }
    [[nodiscard]] usize undo_depth() const noexcept { return undo_stack_.size(); }

    // Compact lossless binary serialization for .nscene TERR chunk
    void serialize(std::vector<u8>& out_bytes) const;
    [[nodiscard]] bool deserialize(std::span<const u8> bytes);

    // Human-readable names for UI
    [[nodiscard]] static const char* brush_name(TerrainBrushKind k) noexcept;
    [[nodiscard]] static const char* falloff_name(TerrainFalloff f) noexcept;
    [[nodiscard]] static const char* layer_name(TerrainLayer l) noexcept;
    [[nodiscard]] static const char* preset_name(TerrainPreset p) noexcept;

private:
    struct Snapshot {
        u32 grid = 0;
        f32 size = 0.0f;
        std::vector<f32> heights;
        std::vector<math::Vec4> splat;
    };

    [[nodiscard]] math::Vec3 compute_grid_normal(u32 ix, u32 iz) const noexcept;
    void normalize_splat_at(usize idx) noexcept;
    void auto_biome_vertex(u32 ix, u32 iz, f32 h_min, f32 h_span, f32 snow_line_ratio, f32 blend_alpha) noexcept;

    u32 grid_ = 0;
    f32 size_ = 120.0f;
    std::vector<f32> heights_;
    std::vector<math::Vec4> splat_; // x=Grass, y=Dirt, z=Rock, w=Snow
    std::deque<Snapshot> undo_stack_;
    std::deque<Snapshot> redo_stack_;
};

} // namespace nova::world
