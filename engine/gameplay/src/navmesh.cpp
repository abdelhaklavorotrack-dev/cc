#include "nova/gameplay/navmesh.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <queue>

namespace nova::gameplay {

namespace {

constexpr i32 kDx[8] = { 1, -1,  0,  0,  1,  1, -1, -1 };
constexpr i32 kDz[8] = { 0,  0,  1, -1,  1, -1,  1, -1 };
constexpr f32 kStepCost[8] = { 1.0f, 1.0f, 1.0f, 1.0f, 1.41421356f, 1.41421356f, 1.41421356f, 1.41421356f };
// For diagonal index d in [4..7], the two cardinal directions that must be clear:
constexpr i32 kDiagCardA[4] = { 0, 0, 1, 1 }; // +X, +X, -X, -X
constexpr i32 kDiagCardB[4] = { 2, 3, 2, 3 }; // +Z, -Z, +Z, -Z

struct SolidSpan {
    i32 y_min = 0; // quantized in cell_height units
    i32 y_max = 0;
    bool walkable = false;
};

void insert_solid_span(std::vector<SolidSpan>& col, i32 y_min, i32 y_max, bool walkable) {
    if (y_max < y_min) std::swap(y_min, y_max);
    // Merge overlapping or directly touching spans (within 1 quantum).
    usize i = 0;
    while (i < col.size()) {
        SolidSpan& s = col[i];
        if (s.y_max + 1 < y_min) {
            ++i;
            continue;
        }
        if (y_max + 1 < s.y_min) {
            break;
        }
        // Overlapping/touching: the higher top surface determines walkability; on equal top, non-walkable wall wins!
        if (s.y_max > y_max) {
            walkable = s.walkable;
            y_max = s.y_max;
        } else if (s.y_max == y_max) {
            walkable = walkable && s.walkable;
        }
        y_min = std::min(y_min, s.y_min);
        col.erase(col.begin() + static_cast<std::ptrdiff_t>(i));
    }
    col.insert(col.begin() + static_cast<std::ptrdiff_t>(i), SolidSpan{y_min, y_max, walkable});
}

} // namespace

void NavMesh::clear() {
    nodes_.clear();
    col_offset_.clear();
    grid_w_ = 0;
    grid_d_ = 0;
    stats_ = {};
}

Vec3 NavMesh::node_pos(const NavNode& n) const noexcept {
    return {
        origin_.x + (static_cast<f32>(n.gx) + 0.5f) * cfg_.cell_size,
        n.y,
        origin_.z + (static_cast<f32>(n.gz) + 0.5f) * cfg_.cell_size
    };
}

bool NavMesh::build(const NavMeshBuildInput& input, const NavMeshConfig& in_cfg) {
    const auto t0 = std::chrono::steady_clock::now();
    clear();
    cfg_ = in_cfg;
    cfg_.cell_size = std::max(cfg_.cell_size, 0.15f);
    cfg_.cell_height = std::max(cfg_.cell_height, 0.05f);
    cfg_.agent_height = std::max(cfg_.agent_height, 0.5f);
    cfg_.max_climb = std::max(cfg_.max_climb, cfg_.cell_height);
    cfg_.max_grid_dim = std::clamp(cfg_.max_grid_dim, 16u, 512u);

    const f32 span_x = std::max(cfg_.bounds_max.x - cfg_.bounds_min.x, cfg_.cell_size * 2.0f);
    const f32 span_z = std::max(cfg_.bounds_max.z - cfg_.bounds_min.z, cfg_.cell_size * 2.0f);
    const f32 max_span = std::max(span_x, span_z);
    if (max_span / cfg_.cell_size > static_cast<f32>(cfg_.max_grid_dim)) {
        cfg_.cell_size = max_span / static_cast<f32>(cfg_.max_grid_dim);
    }

    grid_w_ = std::clamp(static_cast<u32>(std::ceil(span_x / cfg_.cell_size)), 2u, cfg_.max_grid_dim);
    grid_d_ = std::clamp(static_cast<u32>(std::ceil(span_z / cfg_.cell_size)), 2u, cfg_.max_grid_dim);
    origin_ = cfg_.bounds_min;

    const usize col_count = static_cast<usize>(grid_w_) * grid_d_;
    std::vector<std::vector<SolidSpan>> solid_cols(col_count);

    const f32 inv_cs = 1.0f / cfg_.cell_size;
    const f32 inv_ch = 1.0f / cfg_.cell_height;
    const f32 min_ny = std::cos(math::radians(std::clamp(cfg_.max_slope_deg, 5.0f, 85.0f)));
    const i32 min_y_q = static_cast<i32>(std::floor((cfg_.bounds_min.y - origin_.y) * inv_ch));
    const i32 max_y_q = static_cast<i32>(std::ceil((cfg_.bounds_max.y - origin_.y) * inv_ch));

    auto quant_y = [&](f32 y) -> i32 {
        return std::clamp(static_cast<i32>(std::round((y - origin_.y) * inv_ch)), min_y_q, max_y_q);
    };

    // 1a) Optional continuous ground heightfield
    if (input.ground_height_fn) {
        for (u32 gz = 0; gz < grid_d_; ++gz) {
            const f32 wz = origin_.z + (static_cast<f32>(gz) + 0.5f) * cfg_.cell_size;
            for (u32 gx = 0; gx < grid_w_; ++gx) {
                const f32 wx = origin_.x + (static_cast<f32>(gx) + 0.5f) * cfg_.cell_size;
                const f32 hy = input.ground_height_fn(wx, wz);
                if (hy >= cfg_.bounds_min.y && hy <= cfg_.bounds_max.y) {
                    const i32 yq = quant_y(hy);
                    insert_solid_span(solid_cols[static_cast<usize>(gz) * grid_w_ + gx], yq - 2, yq, true);
                }
            }
        }
    }

    // 1b) Rasterize world triangles (floors, ramps, stairs, walls, ceilings!)
    const usize tri_count = input.indices.size() / 3u;
    for (usize ti = 0; ti < tri_count; ++ti) {
        const u32 i0 = input.indices[ti * 3u + 0u];
        const u32 i1 = input.indices[ti * 3u + 1u];
        const u32 i2 = input.indices[ti * 3u + 2u];
        if (i0 >= input.vertices.size() || i1 >= input.vertices.size() || i2 >= input.vertices.size()) continue;
        const Vec3& a = input.vertices[i0];
        const Vec3& b = input.vertices[i1];
        const Vec3& c = input.vertices[i2];

        const f32 min_x = std::min({a.x, b.x, c.x});
        const f32 max_x = std::max({a.x, b.x, c.x});
        const f32 min_z = std::min({a.z, b.z, c.z});
        const f32 max_z = std::max({a.z, b.z, c.z});
        const f32 min_y = std::min({a.y, b.y, c.y});
        const f32 max_y = std::max({a.y, b.y, c.y});
        if (max_x < cfg_.bounds_min.x || min_x > cfg_.bounds_max.x ||
            max_z < cfg_.bounds_min.z || min_z > cfg_.bounds_max.z ||
            max_y < cfg_.bounds_min.y || min_y > cfg_.bounds_max.y) {
            continue;
        }

        const Vec3 n = math::cross(b - a, c - a);
        const f32 nlen = math::length(n);
        if (nlen < 1e-6f) continue;
        const f32 ny = std::abs(n.y) / nlen;
        const bool walkable = (ny >= min_ny);

        const i32 gx0 = std::clamp(static_cast<i32>(std::floor((min_x - origin_.x) * inv_cs)), 0, static_cast<i32>(grid_w_) - 1);
        const i32 gx1 = std::clamp(static_cast<i32>(std::floor((max_x - origin_.x) * inv_cs)), 0, static_cast<i32>(grid_w_) - 1);
        const i32 gz0 = std::clamp(static_cast<i32>(std::floor((min_z - origin_.z) * inv_cs)), 0, static_cast<i32>(grid_d_) - 1);
        const i32 gz1 = std::clamp(static_cast<i32>(std::floor((max_z - origin_.z) * inv_cs)), 0, static_cast<i32>(grid_d_) - 1);

        if (!walkable) {
            // Steep wall/vertical face: rasterize its 2D segment footprint across cells with full vertical height!
            const i32 y0_q = quant_y(min_y);
            const i32 y1_q = quant_y(max_y);
            auto raster_wall_edge = [&](const Vec3& p0, const Vec3& p1) {
                const f32 elen = std::hypot(p1.x - p0.x, p1.z - p0.z);
                const i32 steps = std::max(1, static_cast<i32>(std::ceil(elen / (cfg_.cell_size * 0.45f))));
                for (i32 s = 0; s <= steps; ++s) {
                    const f32 t = static_cast<f32>(s) / static_cast<f32>(steps);
                    const f32 px = p0.x + (p1.x - p0.x) * t;
                    const f32 pz = p0.z + (p1.z - p0.z) * t;
                    const i32 gx = static_cast<i32>(std::floor((px - origin_.x) * inv_cs));
                    const i32 gz = static_cast<i32>(std::floor((pz - origin_.z) * inv_cs));
                    if (gx >= 0 && gx < static_cast<i32>(grid_w_) && gz >= 0 && gz < static_cast<i32>(grid_d_)) {
                        insert_solid_span(solid_cols[static_cast<usize>(gz) * grid_w_ + static_cast<usize>(gx)],
                                          y0_q, y1_q, false);
                    }
                }
            };
            raster_wall_edge(a, b);
            raster_wall_edge(b, c);
            raster_wall_edge(c, a);
            continue;
        }

        // Walkable triangle: 2D barycentric rasterization per cell center
        const f32 denom = (b.z - c.z) * (a.x - c.x) + (c.x - b.x) * (a.z - c.z);
        if (std::abs(denom) < 1e-7f) continue;
        const f32 inv_denom = 1.0f / denom;
        for (i32 gz = gz0; gz <= gz1; ++gz) {
            const f32 pz = origin_.z + (static_cast<f32>(gz) + 0.5f) * cfg_.cell_size;
            for (i32 gx = gx0; gx <= gx1; ++gx) {
                const f32 px = origin_.x + (static_cast<f32>(gx) + 0.5f) * cfg_.cell_size;
                const f32 w0 = ((b.z - c.z) * (px - c.x) + (c.x - b.x) * (pz - c.z)) * inv_denom;
                const f32 w1 = ((c.z - a.z) * (px - c.x) + (a.x - c.x) * (pz - c.z)) * inv_denom;
                const f32 w2 = 1.0f - w0 - w1;
                // Tiny negative epsilon ensures adjacent floor/stair triangles never drop a seam voxel.
                if (w0 >= -0.02f && w1 >= -0.02f && w2 >= -0.02f) {
                    const f32 py = std::clamp(w0 * a.y + w1 * b.y + w2 * c.y, min_y, max_y);
                    const i32 yq = quant_y(py);
                    insert_solid_span(solid_cols[static_cast<usize>(gz) * grid_w_ + static_cast<usize>(gx)],
                                      yq - 1, yq, true);
                }
            }
        }
    }

    // 1c) Rasterize obstacle boxes (walls, furniture, doors, props, stairs)
    for (const NavObstacleBox& box : input.boxes) {
        const Vec3 bmin = box.center - box.half_extents;
        const Vec3 bmax = box.center + box.half_extents;
        if (bmax.x < cfg_.bounds_min.x || bmin.x > cfg_.bounds_max.x ||
            bmax.z < cfg_.bounds_min.z || bmin.z > cfg_.bounds_max.z ||
            bmax.y < cfg_.bounds_min.y || bmin.y > cfg_.bounds_max.y) {
            continue;
        }
        const i32 gx0 = std::clamp(static_cast<i32>(std::floor((bmin.x - origin_.x) * inv_cs)), 0, static_cast<i32>(grid_w_) - 1);
        const i32 gx1 = std::clamp(static_cast<i32>(std::floor((bmax.x - origin_.x) * inv_cs)), 0, static_cast<i32>(grid_w_) - 1);
        const i32 gz0 = std::clamp(static_cast<i32>(std::floor((bmin.z - origin_.z) * inv_cs)), 0, static_cast<i32>(grid_d_) - 1);
        const i32 gz1 = std::clamp(static_cast<i32>(std::floor((bmax.z - origin_.z) * inv_cs)), 0, static_cast<i32>(grid_d_) - 1);
        const i32 y0_q = quant_y(bmin.y);
        const i32 y1_q = quant_y(bmax.y);
        for (i32 gz = gz0; gz <= gz1; ++gz) {
            for (i32 gx = gx0; gx <= gx1; ++gx) {
                insert_solid_span(solid_cols[static_cast<usize>(gz) * grid_w_ + static_cast<usize>(gx)],
                                  y0_q, y1_q, box.walkable_top);
            }
        }
    }

    // 2) Extract open walkable multi-floor spans with ceiling clearance >= agent_height
    col_offset_.assign(col_count + 1u, 0u);
    nodes_.reserve(col_count);
    u32 max_layers = 0;

    for (u32 gz = 0; gz < grid_d_; ++gz) {
        for (u32 gx = 0; gx < grid_w_; ++gx) {
            const usize ci = static_cast<usize>(gz) * grid_w_ + gx;
            col_offset_[ci] = static_cast<u32>(nodes_.size());
            const auto& col = solid_cols[ci];
            u32 layers_here = 0;
            for (usize si = 0; si < col.size(); ++si) {
                if (!col[si].walkable) continue;
                const f32 floor_y = origin_.y + static_cast<f32>(col[si].y_max) * cfg_.cell_height;
                const f32 ceil_y = (si + 1u < col.size())
                                       ? (origin_.y + static_cast<f32>(col[si + 1u].y_min) * cfg_.cell_height)
                                       : (cfg_.bounds_max.y + 100.0f);
                if (ceil_y - floor_y < cfg_.agent_height) continue;

                NavNode nn{};
                nn.gx = static_cast<u16>(gx);
                nn.gz = static_cast<u16>(gz);
                nn.y = floor_y;
                nn.ceiling = ceil_y;
                nodes_.push_back(nn);
                ++layers_here;
            }
            max_layers = std::max(max_layers, layers_here);
        }
    }
    col_offset_[col_count] = static_cast<u32>(nodes_.size());

    if (nodes_.empty()) {
        stats_.grid_w = grid_w_;
        stats_.grid_d = grid_d_;
        stats_.cell_size = cfg_.cell_size;
        stats_.bake_ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
        return false;
    }

    // Account for voxel quantization on both cells + continuous walkable slope between adjacent cell centers
    const f32 slope_step = cfg_.cell_size * std::tan(math::radians(std::clamp(cfg_.max_slope_deg, 5.0f, 80.0f))) + 2.0f * cfg_.cell_height;
    const f32 eff_max_climb = std::max(cfg_.max_climb, slope_step);

    // Helper: find best matching neighbor span in column (nx, nz) from node `a`
    auto find_neighbor_span = [&](const NavNode& a, i32 nx, i32 nz) -> i32 {
        if (nx < 0 || nx >= static_cast<i32>(grid_w_) || nz < 0 || nz >= static_cast<i32>(grid_d_)) return -1;
        const usize nci = static_cast<usize>(nz) * grid_w_ + static_cast<usize>(nx);
        const u32 beg = col_offset_[nci];
        const u32 end = col_offset_[nci + 1u];
        i32 best = -1;
        f32 best_dy = eff_max_climb + 1e-4f;
        for (u32 ni = beg; ni < end; ++ni) {
            const NavNode& b = nodes_[ni];
            const f32 dy = std::abs(b.y - a.y);
            if (dy > best_dy) continue;
            const f32 top = std::min(a.ceiling, b.ceiling);
            const f32 bot = std::max(a.y, b.y);
            if (top - bot < cfg_.agent_height) continue;
            best_dy = dy;
            best = static_cast<i32>(ni);
        }
        return best;
    };

    // 3a) Connect 4 cardinal neighbors first
    for (usize i = 0; i < nodes_.size(); ++i) {
        for (int dir = 0; dir < 4; ++dir) {
            nodes_[i].neighbors[static_cast<usize>(dir)] =
                find_neighbor_span(nodes_[i], static_cast<i32>(nodes_[i].gx) + kDx[dir],
                                   static_cast<i32>(nodes_[i].gz) + kDz[dir]);
        }
    }

    // 3b) Connect 4 diagonal neighbors ONLY if both adjacent cardinal spans exist (prevents wall corner-clipping!)
    u32 total_edges = 0;
    for (usize i = 0; i < nodes_.size(); ++i) {
        const NavNode& a = nodes_[i];
        for (int d = 0; d < 4; ++d) {
            if (a.neighbors[static_cast<usize>(d)] >= 0) ++total_edges;
        }
        for (int d = 0; d < 4; ++d) {
            const i32 na = a.neighbors[static_cast<usize>(kDiagCardA[d])];
            const i32 nb = a.neighbors[static_cast<usize>(kDiagCardB[d])];
            if (na < 0 || nb < 0) continue;
            const i32 diag = find_neighbor_span(a, static_cast<i32>(a.gx) + kDx[4 + d],
                                                static_cast<i32>(a.gz) + kDz[4 + d]);
            if (diag >= 0) {
                // Verify both cardinal intermediates can also step to `diag`
                const f32 dy_a = std::abs(nodes_[static_cast<usize>(na)].y - nodes_[static_cast<usize>(diag)].y);
                const f32 dy_b = std::abs(nodes_[static_cast<usize>(nb)].y - nodes_[static_cast<usize>(diag)].y);
                if (dy_a <= eff_max_climb && dy_b <= eff_max_climb) {
                    nodes_[i].neighbors[static_cast<usize>(4 + d)] = diag;
                    ++total_edges;
                }
            }
        }
    }

    // 3c) Compute boundary distance field via multi-source BFS (gives center-of-corridor bias + optional erosion)
    std::queue<u32> q;
    for (usize i = 0; i < nodes_.size(); ++i) {
        const bool is_boundary = (nodes_[i].neighbors[0] < 0 || nodes_[i].neighbors[1] < 0 ||
                                  nodes_[i].neighbors[2] < 0 || nodes_[i].neighbors[3] < 0);
        if (is_boundary) {
            nodes_[i].boundary_dist = 0;
            q.push(static_cast<u32>(i));
        } else {
            nodes_[i].boundary_dist = 255;
        }
    }
    while (!q.empty()) {
        const u32 cur = q.front();
        q.pop();
        const u8 next_d = static_cast<u8>(std::min<u32>(254u, static_cast<u32>(nodes_[cur].boundary_dist) + 1u));
        for (int dir = 0; dir < 4; ++dir) {
            const i32 nb = nodes_[cur].neighbors[static_cast<usize>(dir)];
            if (nb >= 0 && nodes_[static_cast<usize>(nb)].boundary_dist > next_d) {
                nodes_[static_cast<usize>(nb)].boundary_dist = next_d;
                q.push(static_cast<u32>(nb));
            }
        }
    }

    // Optional strict boundary erosion (disconnects cells within erode_cells of a wall)
    const u32 erode_cells = cfg_.erode_boundary
                                ? static_cast<u32>(std::max(0, static_cast<int>(std::floor(cfg_.agent_radius / cfg_.cell_size))))
                                : 0u;
    if (erode_cells > 0u) {
        for (usize i = 0; i < nodes_.size(); ++i) {
            if (nodes_[i].boundary_dist < erode_cells) {
                nodes_[i].neighbors.fill(-1);
            } else {
                for (i32& nb : nodes_[i].neighbors) {
                    if (nb >= 0 && nodes_[static_cast<usize>(nb)].boundary_dist < erode_cells) {
                        nb = -1;
                    }
                }
            }
        }
    }

    stats_.grid_w = grid_w_;
    stats_.grid_d = grid_d_;
    stats_.node_count = static_cast<u32>(nodes_.size());
    stats_.edge_count = total_edges;
    stats_.max_floor_layers = max_layers;
    stats_.cell_size = cfg_.cell_size;
    stats_.bake_ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return true;
}

i32 NavMesh::find_nearest_node(const Vec3& pos, f32 search_radius) const {
    if (nodes_.empty() || grid_w_ == 0 || grid_d_ == 0) return -1;
    const f32 inv_cs = 1.0f / cfg_.cell_size;
    const i32 cx = std::clamp(static_cast<i32>(std::floor((pos.x - origin_.x) * inv_cs)), 0, static_cast<i32>(grid_w_) - 1);
    const i32 cz = std::clamp(static_cast<i32>(std::floor((pos.z - origin_.z) * inv_cs)), 0, static_cast<i32>(grid_d_) - 1);
    const i32 r_cells = std::clamp(static_cast<i32>(std::ceil(search_radius * inv_cs)), 1, 24);

    i32 best = -1;
    f32 best_score = 1e30f;

    for (i32 r = 0; r <= r_cells; ++r) {
        const i32 x0 = std::max(0, cx - r);
        const i32 x1 = std::min(static_cast<i32>(grid_w_) - 1, cx + r);
        const i32 z0 = std::max(0, cz - r);
        const i32 z1 = std::min(static_cast<i32>(grid_d_) - 1, cz + r);
        for (i32 gz = z0; gz <= z1; ++gz) {
            for (i32 gx = x0; gx <= x1; ++gx) {
                if (r > 0 && gx > x0 && gx < x1 && gz > z0 && gz < z1) continue; // ring perimeter only
                const usize ci = static_cast<usize>(gz) * grid_w_ + static_cast<usize>(gx);
                for (u32 ni = col_offset_[ci]; ni < col_offset_[ci + 1u]; ++ni) {
                    const NavNode& n = nodes_[ni];
                    // Skip completely isolated/eroded nodes
                    bool has_edge = false;
                    for (i32 nb : n.neighbors) {
                        if (nb >= 0) { has_edge = true; break; }
                    }
                    if (!has_edge) continue;
                    const Vec3 np = node_pos(n);
                    const f32 dx = np.x - pos.x;
                    const f32 dz = np.z - pos.z;
                    const f32 dy = np.y - pos.y;
                    // Heavily weight vertical difference so multi-floor queries stay on the requested floor!
                    const f32 score = dx * dx + dz * dz + (dy * dy) * 6.0f;
                    if (score < best_score) {
                        best_score = score;
                        best = static_cast<i32>(ni);
                    }
                }
            }
        }
        // Early exit once we find a very close match on the right floor
        if (best >= 0 && best_score < cfg_.cell_size * cfg_.cell_size * 2.5f) {
            break;
        }
    }
    return best;
}

std::optional<Vec3> NavMesh::sample_position(const Vec3& pos, f32 search_radius) const {
    const i32 idx = find_nearest_node(pos, search_radius);
    if (idx < 0) return std::nullopt;
    return node_pos(nodes_[static_cast<usize>(idx)]);
}

bool NavMesh::walkable_line_clear(i32 from_idx, i32 to_idx) const {
    if (from_idx < 0 || to_idx < 0) return false;
    if (from_idx == to_idx) return true;
    const Vec3 a = node_pos(nodes_[static_cast<usize>(from_idx)]);
    const Vec3 b = node_pos(nodes_[static_cast<usize>(to_idx)]);
    const f32 slope_step = cfg_.cell_size * std::tan(math::radians(std::clamp(cfg_.max_slope_deg, 5.0f, 80.0f))) + 2.0f * cfg_.cell_height;
    const f32 eff_max_climb = std::max(cfg_.max_climb, slope_step);
    const f32 dist = std::hypot(b.x - a.x, b.z - a.z);
    if (dist < cfg_.cell_size * 0.5f) return std::abs(b.y - a.y) <= eff_max_climb;

    const i32 steps = std::max(2, static_cast<i32>(std::ceil(dist / (cfg_.cell_size * 0.5f))));
    const f32 inv_cs = 1.0f / cfg_.cell_size;
    i32 cur = from_idx;
    for (i32 s = 1; s <= steps; ++s) {
        const f32 t = static_cast<f32>(s) / static_cast<f32>(steps);
        const f32 px = a.x + (b.x - a.x) * t;
        const f32 pz = a.z + (b.z - a.z) * t;
        const i32 gx = static_cast<i32>(std::floor((px - origin_.x) * inv_cs));
        const i32 gz = static_cast<i32>(std::floor((pz - origin_.z) * inv_cs));
        if (gx < 0 || gx >= static_cast<i32>(grid_w_) || gz < 0 || gz >= static_cast<i32>(grid_d_)) return false;

        const NavNode& cn = nodes_[static_cast<usize>(cur)];
        if (gx == static_cast<i32>(cn.gx) && gz == static_cast<i32>(cn.gz)) continue;

        const usize ci = static_cast<usize>(gz) * grid_w_ + static_cast<usize>(gx);
        i32 next_node = -1;
        f32 best_dy = eff_max_climb + 1e-4f;
        for (u32 ni = col_offset_[ci]; ni < col_offset_[ci + 1u]; ++ni) {
            const NavNode& cand = nodes_[ni];
            // Must not be eroded/isolated
            bool ok_edge = false;
            for (i32 nb : cand.neighbors) { if (nb >= 0) { ok_edge = true; break; } }
            if (!ok_edge) continue;
            const f32 dy = std::abs(cand.y - cn.y);
            if (dy > best_dy) continue;
            const f32 top = std::min(cn.ceiling, cand.ceiling);
            const f32 bot = std::max(cn.y, cand.y);
            if (top - bot < cfg_.agent_height) continue;
            best_dy = dy;
            next_node = static_cast<i32>(ni);
        }
        if (next_node < 0) return false;
        // Also verify we didn't jump diagonally across a wall corner
        const i32 dx = gx - static_cast<i32>(cn.gx);
        const i32 dz = gz - static_cast<i32>(cn.gz);
        if (std::abs(dx) <= 1 && std::abs(dz) <= 1) {
            bool direct_link = false;
            for (i32 nb : cn.neighbors) {
                if (nb == next_node) { direct_link = true; break; }
            }
            if (!direct_link) return false;
        }
        cur = next_node;
    }
    return cur == to_idx || std::abs(nodes_[static_cast<usize>(cur)].y - b.y) <= eff_max_climb;
}

std::vector<Vec3> NavMesh::find_path(const Vec3& start, const Vec3& goal, u32 max_expansions) const {
    if (nodes_.empty()) return {};
    const i32 start_idx = find_nearest_node(start, 4.5f);
    const i32 goal_idx = find_nearest_node(goal, 4.5f);
    if (start_idx < 0 || goal_idx < 0) return {};
    if (start_idx == goal_idx) {
        return {node_pos(nodes_[static_cast<usize>(goal_idx)])};
    }

    const Vec3 goal_p = node_pos(nodes_[static_cast<usize>(goal_idx)]);
    auto heuristic = [&](i32 idx) -> f32 {
        const Vec3 p = node_pos(nodes_[static_cast<usize>(idx)]);
        return math::length(goal_p - p);
    };

    const usize n = nodes_.size();
    std::vector<f32> g_cost(n, std::numeric_limits<f32>::infinity());
    std::vector<i32> parent(n, -1);
    std::vector<u8> closed(n, 0);

    struct OpenItem {
        f32 f = 0.0f;
        i32 idx = -1;
        bool operator>(const OpenItem& o) const noexcept { return f > o.f; }
    };
    std::priority_queue<OpenItem, std::vector<OpenItem>, std::greater<OpenItem>> open;

    g_cost[static_cast<usize>(start_idx)] = 0.0f;
    open.push({heuristic(start_idx), start_idx});

    i32 closest_idx = start_idx;
    f32 closest_h = heuristic(start_idx);
    bool reached = false;
    u32 expanded = 0;

    while (!open.empty() && expanded < max_expansions) {
        const OpenItem top = open.top();
        open.pop();
        const i32 cur = top.idx;
        if (closed[static_cast<usize>(cur)]) continue;
        closed[static_cast<usize>(cur)] = 1;
        ++expanded;

        if (cur == goal_idx) {
            reached = true;
            break;
        }

        const f32 cur_h = heuristic(cur);
        if (cur_h < closest_h) {
            closest_h = cur_h;
            closest_idx = cur;
        }

        const NavNode& cn = nodes_[static_cast<usize>(cur)];
        const f32 cg = g_cost[static_cast<usize>(cur)];
        for (int dir = 0; dir < 8; ++dir) {
            const i32 nb = cn.neighbors[static_cast<usize>(dir)];
            if (nb < 0 || closed[static_cast<usize>(nb)]) continue;
            const NavNode& nn = nodes_[static_cast<usize>(nb)];
            const f32 dy = std::abs(nn.y - cn.y);
            // Soft wall-clearance bias keeps AI centered in hallways/doorways without blocking tight doors!
            const f32 wall_bias = (nn.boundary_dist == 0u) ? (cfg_.cell_size * 0.45f) : 0.0f;
            const f32 step_len = std::hypot(kStepCost[dir] * cfg_.cell_size, dy) + wall_bias;
            const f32 ng = cg + step_len;
            if (ng < g_cost[static_cast<usize>(nb)]) {
                g_cost[static_cast<usize>(nb)] = ng;
                parent[static_cast<usize>(nb)] = cur;
                open.push({ng + heuristic(nb), nb});
            }
        }
    }

    const i32 end_idx = reached ? goal_idx : closest_idx;
    if (!reached && end_idx == start_idx) return {};

    // Reconstruct raw node index chain
    std::vector<i32> raw_chain;
    for (i32 cur = end_idx; cur >= 0; cur = parent[static_cast<usize>(cur)]) {
        raw_chain.push_back(cur);
        if (cur == start_idx) break;
    }
    std::reverse(raw_chain.begin(), raw_chain.end());
    if (raw_chain.size() < 2u) {
        return {node_pos(nodes_[static_cast<usize>(end_idx)])};
    }

    // 3D String-Pulling Smoother: collapse collinear / unobstructed spans into clean straight segments
    std::vector<Vec3> smooth;
    smooth.reserve(raw_chain.size());
    usize anchor = 0;
    smooth.push_back(node_pos(nodes_[static_cast<usize>(raw_chain[0])]));
    while (anchor + 1u < raw_chain.size()) {
        usize furthest = anchor + 1u;
        // Look ahead up to 24 nodes for the farthest directly walkable shortcut
        const usize limit = std::min(raw_chain.size() - 1u, anchor + 24u);
        for (usize probe = limit; probe > anchor + 1u; --probe) {
            if (walkable_line_clear(raw_chain[anchor], raw_chain[probe])) {
                furthest = probe;
                break;
            }
        }
        smooth.push_back(node_pos(nodes_[static_cast<usize>(raw_chain[furthest])]));
        anchor = furthest;
    }
    return smooth;
}

std::vector<NavDebugEdge> NavMesh::debug_edges(const Vec3& focus, f32 radius, usize max_edges) const {
    std::vector<NavDebugEdge> out;
    if (nodes_.empty() || max_edges == 0u) return out;
    const f32 r2 = radius * radius;
    out.reserve(std::min<usize>(max_edges, 2048u));
    for (usize i = 0; i < nodes_.size() && out.size() < max_edges; ++i) {
        const NavNode& a = nodes_[i];
        const Vec3 pa = node_pos(a);
        const f32 dx = pa.x - focus.x;
        const f32 dz = pa.z - focus.z;
        if (dx * dx + dz * dz > r2) continue;
        // Emit only +X (0) and +Z (2) cardinal edges so each undirected edge is drawn once!
        for (int dir : {0, 2}) {
            const i32 nb = a.neighbors[static_cast<usize>(dir)];
            if (nb < 0) continue;
            const Vec3 pb = node_pos(nodes_[static_cast<usize>(nb)]);
            const bool climb = std::abs(pb.y - pa.y) > cfg_.cell_height * 0.9f;
            out.push_back({pa + Vec3{0.0f, 0.08f, 0.0f}, pb + Vec3{0.0f, 0.08f, 0.0f}, climb});
            if (out.size() >= max_edges) break;
        }
    }
    return out;
}

} // namespace nova::gameplay
