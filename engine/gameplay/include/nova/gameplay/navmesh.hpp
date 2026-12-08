#pragma once

// ============================================================================
// NOVA Gameplay Engine — 3D Multi-Floor Voxel NavMesh & A* Pathfinder
// Features:
//   - Recast-style Multi-Floor Open-Span Heightfield (rooms, doorways, stairs, bridges)
//   - Rasterizes world triangles, solid obstacle boxes, and optional terrain heightfn
//   - Filters by walkable slope, agent height clearance, and step-climb height
//   - Wall-clearance bias + optional boundary erosion so AI walks cleanly through doorways
//   - Fast Binary-Heap A* + 3D Walkable String-Pulling Smoother (zero jagged zigzags)
//   - Debug wireframe segments for live Viewport NavMesh visualization
// ============================================================================

#include "nova/core/types.hpp"
#include "nova/math/math.hpp"

#include <array>
#include <functional>
#include <optional>
#include <vector>

namespace nova::gameplay {

using math::Vec3;

struct NavMeshConfig {
    f32 cell_size = 0.45f;      // horizontal voxel size (m)
    f32 cell_height = 0.15f;    // vertical height quantization (m)
    f32 agent_height = 1.75f;   // minimum floor-to-ceiling clearance (m)
    f32 agent_radius = 0.35f;   // horizontal wall clearance / erosion (m)
    f32 max_climb = 0.55f;      // maximum step height between neighbors (stairs/curbs)
    f32 max_slope_deg = 46.0f;  // maximum walkable surface slope (degrees)
    Vec3 bounds_min{-64.0f, -8.0f, -64.0f};
    Vec3 bounds_max{ 64.0f, 32.0f,  64.0f};
    u32 max_grid_dim = 280u;    // auto-scales cell_size if bounds exceed max_grid_dim
    bool erode_boundary = false; // strict 1-cell erosion (false uses soft center-of-corridor bias)
};

struct NavObstacleBox {
    Vec3 center{0.0f, 0.0f, 0.0f};
    Vec3 half_extents{0.5f, 0.5f, 0.5f};
    bool walkable_top = true; // true for floors/tables/stairs, false for tall walls/blocking props
};

struct NavMeshBuildInput {
    std::vector<Vec3> vertices;
    std::vector<u32> indices; // triangle list (multiple of 3)
    std::vector<NavObstacleBox> boxes;
    std::function<f32(f32 x, f32 z)> ground_height_fn; // optional continuous terrain height
};

struct NavMeshStats {
    u32 grid_w = 0;
    u32 grid_d = 0;
    u32 node_count = 0;
    u32 edge_count = 0;
    u32 max_floor_layers = 0;
    f32 cell_size = 0.45f;
    f64 bake_ms = 0.0;
};

struct NavDebugEdge {
    Vec3 a{};
    Vec3 b{};
    bool is_climb = false; // true for stairs / elevation transitions
};

class NavMesh {
public:
    NavMesh() = default;

    // Builds the 3D multi-floor navigation graph from scene triangles, obstacle boxes, and optional terrain.
    bool build(const NavMeshBuildInput& input, const NavMeshConfig& cfg = {});
    void clear();

    [[nodiscard]] bool valid() const noexcept { return !nodes_.empty(); }
    [[nodiscard]] const NavMeshStats& stats() const noexcept { return stats_; }
    [[nodiscard]] const NavMeshConfig& config() const noexcept { return cfg_; }

    // Finds the nearest walkable surface position to `pos` (returns std::nullopt if no NavMesh or too far).
    [[nodiscard]] std::optional<Vec3> sample_position(const Vec3& pos, f32 search_radius = 4.0f) const;

    // Finds a smooth 3D path from `start` to `goal` (including multi-floor stairs and doorways).
    // Returns empty vector if unreachable or NavMesh is empty.
    [[nodiscard]] std::vector<Vec3> find_path(const Vec3& start, const Vec3& goal,
                                              u32 max_expansions = 16000u) const;

    // Generates debug line segments around `focus` within `radius` for live Viewport visualization.
    [[nodiscard]] std::vector<NavDebugEdge> debug_edges(const Vec3& focus, f32 radius = 36.0f,
                                                        usize max_edges = 6000u) const;

private:
    struct NavNode {
        u16 gx = 0;
        u16 gz = 0;
        f32 y = 0.0f;
        f32 ceiling = 1e6f;
        u8 boundary_dist = 0; // distance in cells to nearest wall/drop (0 = edge)
        std::array<i32, 8> neighbors{-1, -1, -1, -1, -1, -1, -1, -1};
    };

    [[nodiscard]] i32 find_nearest_node(const Vec3& pos, f32 search_radius) const;
    [[nodiscard]] bool walkable_line_clear(i32 from_idx, i32 to_idx) const;
    [[nodiscard]] Vec3 node_pos(const NavNode& n) const noexcept;

    NavMeshConfig cfg_{};
    NavMeshStats stats_{};
    u32 grid_w_ = 0;
    u32 grid_d_ = 0;
    Vec3 origin_{0.0f, 0.0f, 0.0f};
    std::vector<NavNode> nodes_;
    // Per column (gz * grid_w_ + gx): range [col_offset_[c], col_offset_[c+1]) into nodes_
    std::vector<u32> col_offset_;
};

} // namespace nova::gameplay
