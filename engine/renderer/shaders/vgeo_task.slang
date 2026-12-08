// NOVA Geometry (VGEO) — Phase 2 + 3 + 4: Hardware VK_EXT_mesh_shader Mega-Instance Task Shader
// 2D Dispatch: gid.x = cluster tile (32 clusters/warp), gid.y = instance within Mega-Batch (up to 65,535 instances in 1 draw call!)
// 32 threads = 1 NVIDIA Warp:
//  1. GPU-Driven Crack-Free DAG LOD Cut
//  2. GPU-Driven 6-Plane Local Frustum Culling
//  3. GPU-Driven Perspective Backface Normal Cone Culling
//  4. GPU-Driven Two-Pass Conservative HZB Occlusion Culling (zero 1-frame popping!)
//  5. Warp Ballot Stream Compaction -> DispatchMesh with inst_idx + compacted cluster_ids!

// Exact 144-byte std430 mirror of nova::renderer::VGeoCluster (9 x float4).
struct VGeoClusterGpu {
    float4 cull;            // xyz center, w radius
    float4 lod_self;        // xyz center, w radius
    float4 lod_parent;      // xyz center, w radius
    float4 cone_apex_cut;   // xyz cone_apex, w cone_cutoff (>= 1.0 disables cone cull)
    float4 cone_axis_pack;  // xyz cone_axis, w asfloat(cone_packed)
    float4 quant_min_err;   // xyz quant_min, w self_error
    float4 quant_ext_perr;  // xyz quant_extent, w parent_error
    uint4 counts0;          // x index_offset, y index_count, z compact_vertex_offset, w compact_vertex_count
    uint4 counts1;          // x compact_tri_offset, y material_slot, z level, w two_sided
};

// Exact 336-byte std430 mirror of nova::renderer::WorldRenderer::VGeoInstanceGpu (21 x float4).
struct VGeoInstanceGpu {
    float4 lfrustum[6];     // 6 local-space frustum planes (nx, ny, nz, d)
    float4 cam_local_proj;  // xyz camera pos in object local space, w proj_scale
    float4 err_params;      // x err_thresh, y min_dist_local, zw unused
    uint4 slice_info;       // x cluster_offset, y cluster_count, z flags (bit0=enable_lod, bit1=frustum_cull, bit2=two_sided), w unused
    float4x4 cur_mvp;       // current frame view_proj * model
    float4x4 prev_mvp;      // previous frame prev_view_proj * model
    float4x4 model;         // object-to-world transform (read by vgeoMeshMS!)
};

// Reuses the first 16 bytes of ObjectPush (where object.model column 0 lives; fragment shaders never read object.model!).
struct VGeoBatchPush {
    uint4 batch_info;       // x=base_instance, y=instance_count, z=cluster_offset, w=cluster_count
};

// Static per-pass HZB mode, atlas dimensions & Phase 5 SW micro-triangle split threshold (32 bytes).
struct VGeoHzbPass {
    uint4 info;             // x=mode (0=off,1=pass1,2=pass2,3=main_fwd), y=hzb_w (512), z=hzb_h (256), w=max_mip (8)
    float4 sw_params;       // x=sw_px_thresh (>0 skips micro-clusters handled by GPU SW rasterizer), yzw=0
};

struct VGeoTaskPayload {
    uint inst_idx;
    uint cluster_ids[32];
};

[[vk::binding(43, 0)]] StructuredBuffer<VGeoClusterGpu> vgeo_clusters;
[[vk::binding(46, 0)]] StructuredBuffer<VGeoInstanceGpu> vgeo_instances;
[[vk::binding(47, 0)]] Sampler2D<float> hzb_prev_tex;
[[vk::binding(48, 0)]] Sampler2D<float> hzb_cur_tex;
[[vk::binding(49, 0)]] ConstantBuffer<VGeoHzbPass> hzb_pass;
[[vk::push_constant]]  ConstantBuffer<VGeoBatchPush> batch_push;

groupshared VGeoTaskPayload s_payload;

float proj_error_gpu(float4 sphere, float err, float3 cam_local, float proj_scale, float min_dist_local) {
    if (err >= 1.0e28) return 1.0e30;
    if (err <= 0.0) return 0.0;
    const float d = max(length(sphere.xyz - cam_local) - sphere.w, min_dist_local);
    return (err / d) * proj_scale;
}

bool is_hzb_occluded(Sampler2D<float> hzb, float4x4 mvp, float3 sc, float sr, uint hzb_w, uint hzb_h, uint max_mip) {
    const float4 cc = mul(mvp, float4(sc, 1.0));
    const float4 dx = mul(mvp, float4(sr, 0.0, 0.0, 0.0));
    const float4 dy = mul(mvp, float4(0.0, sr, 0.0, 0.0));
    const float4 dz = mul(mvp, float4(0.0, 0.0, sr, 0.0));

    float2 uv_min = float2(1.0e9, 1.0e9);
    float2 uv_max = float2(-1.0e9, -1.0e9);
    float z_min = 1.0e9;

    [unroll]
    for (int i = 0; i < 8; ++i) {
        const float sx = ((i & 1) != 0) ? 1.0 : -1.0;
        const float sy = ((i & 2) != 0) ? 1.0 : -1.0;
        const float sz = ((i & 4) != 0) ? 1.0 : -1.0;
        const float4 p = cc + dx * sx + dy * sy + dz * sz;
        if (p.w <= 1.0e-4) {
            return false;
        }
        const float inv_w = 1.0 / p.w;
        const float2 uv = p.xy * inv_w * 0.5 + 0.5;
        const float z = p.z * inv_w;
        uv_min = min(uv_min, uv);
        uv_max = max(uv_max, uv);
        z_min = min(z_min, z);
    }

    if (z_min <= 0.0) {
        return false;
    }
    if (uv_max.x <= 0.0 || uv_min.x >= 1.0 || uv_max.y <= 0.0 || uv_min.y >= 1.0) {
        return false;
    }

    uv_min = clamp(uv_min, 0.0, 1.0);
    uv_max = clamp(uv_max, 0.0, 1.0);

    const float px_w = (uv_max.x - uv_min.x) * float(hzb_w);
    const float px_h = (uv_max.y - uv_min.y) * float(hzb_h);
    const float max_span = max(max(px_w, px_h), 1.0);
    const uint mip = min(uint(ceil(log2(max_span))), max_mip);

    uint ox = 0u;
    uint oy = 0u;
    uint mw = hzb_w;
    uint mh = hzb_h;
    if (mip > 0u) {
        ox = hzb_w;
        oy = hzb_h - (hzb_h >> (mip - 1u));
        mw = max(hzb_w >> mip, 1u);
        mh = max(hzb_h >> mip, 1u);
    }

    const uint x0 = min(uint(uv_min.x * float(mw)), mw - 1u);
    const uint y0 = min(uint(uv_min.y * float(mh)), mh - 1u);
    const uint x1 = min(uint(uv_max.x * float(mw)), mw - 1u);
    const uint y1 = min(uint(uv_max.y * float(mh)), mh - 1u);

    const float d00 = hzb.Load(int3(int(ox + x0), int(oy + y0), 0));
    const float d10 = hzb.Load(int3(int(ox + x1), int(oy + y0), 0));
    const float d01 = hzb.Load(int3(int(ox + x0), int(oy + y1), 0));
    const float d11 = hzb.Load(int3(int(ox + x1), int(oy + y1), 0));
    const float hzb_max = max(max(d00, d10), max(d01, d11));

    return z_min > (hzb_max + 2.0e-5);
}

[shader("amplification")]
[numthreads(32, 1, 1)]
void vgeoTaskAS(uint3 gid : SV_GroupID, uint3 gtid : SV_GroupThreadID) {
    const uint inst_idx = batch_push.batch_info.x + gid.y;
    const VGeoInstanceGpu inst = vgeo_instances[inst_idx];
    const uint local_idx = gid.x * 32u + gtid.x;
    const uint cluster_count = inst.slice_info.y;
    const uint flags = inst.slice_info.z;
    const bool enable_lod = (flags & 1u) != 0u;
    const bool do_frustum = (flags & 2u) != 0u;
    const bool two_sided = (flags & 4u) != 0u;
    const uint hzb_mode = hzb_pass.info.x;

    bool visible = false;
    uint ci = 0u;
    if (local_idx < cluster_count) {
        ci = inst.slice_info.x + local_idx;
        const VGeoClusterGpu c = vgeo_clusters[ci];
        const float3 cam_local = inst.cam_local_proj.xyz;
        const float proj_scale = inst.cam_local_proj.w;
        const float err_thresh = inst.err_params.x;
        const float min_dist_local = max(inst.err_params.y, 1.0e-4);

        visible = true;
        // 1. GPU-Driven Crack-Free DAG LOD Cut
        if (enable_lod) {
            if (proj_error_gpu(c.lod_self, c.quant_min_err.w, cam_local, proj_scale, min_dist_local) > err_thresh ||
                proj_error_gpu(c.lod_parent, c.quant_ext_perr.w, cam_local, proj_scale, min_dist_local) <= err_thresh) {
                visible = false;
            }
        } else if (c.counts1.z != 0u) {
            visible = false;
        }

        // 2. GPU-Driven 6-Plane Local Frustum Culling
        if (visible && do_frustum) {
            const float3 sc = c.cull.xyz;
            const float sr = c.cull.w;
            [unroll]
            for (int pi = 0; pi < 6; ++pi) {
                const float4 pl = inst.lfrustum[pi];
                if (dot(pl.xyz, sc) + pl.w < -sr) {
                    visible = false;
                }
            }
        }

        // 3. GPU-Driven Perspective Backface Normal Cone Culling (exact meshopt_Bounds formula)
        if (visible && !two_sided && c.counts1.w == 0u && c.cone_apex_cut.w < 1.0) {
            const float3 v = c.cone_apex_cut.xyz - cam_local;
            const float vlen = length(v);
            if (vlen > 1e-6 && dot(v, c.cone_axis_pack.xyz) >= c.cone_apex_cut.w * vlen) {
                visible = false;
            }
        }

        // 3.5 Phase 5 Hybrid HW/SW Split: skip small micro-clusters already claimed by GPU Software Compute Rasterizer!
        if (visible && hzb_pass.sw_params.x > 0.0 && hzb_mode != 2u) {
            const float d_cam = max(length(c.cull.xyz - cam_local) - c.cull.w, min_dist_local);
            const float px_diam = (2.0 * c.cull.w / d_cam) * proj_scale;
            const float4 clip_c = mul(inst.cur_mvp, float4(c.cull.xyz, 1.0));
            if (px_diam <= hzb_pass.sw_params.x && clip_c.w > c.cull.w * 2.0 + 0.25) {
                visible = false;
            }
        }

        // 4. GPU-Driven Two-Pass Conservative HZB Occlusion Culling (zero 1-frame popping!)
        if (visible && hzb_mode != 0u) {
            const uint hzb_w = hzb_pass.info.y;
            const uint hzb_h = hzb_pass.info.z;
            const uint max_mip = hzb_pass.info.w;
            const float3 sc = c.cull.xyz;
            const float sr = c.cull.w;
            if (hzb_mode == 1u) {
                if (is_hzb_occluded(hzb_prev_tex, inst.prev_mvp, sc, sr, hzb_w, hzb_h, max_mip)) {
                    visible = false;
                }
            } else if (hzb_mode == 2u) {
                const bool was_occ = is_hzb_occluded(hzb_prev_tex, inst.prev_mvp, sc, sr, hzb_w, hzb_h, max_mip);
                if (!was_occ || is_hzb_occluded(hzb_cur_tex, inst.cur_mvp, sc, sr, hzb_w, hzb_h, max_mip)) {
                    visible = false;
                }
            } else if (hzb_mode == 3u) {
                if (is_hzb_occluded(hzb_prev_tex, inst.prev_mvp, sc, sr, hzb_w, hzb_h, max_mip) &&
                    is_hzb_occluded(hzb_cur_tex, inst.cur_mvp, sc, sr, hzb_w, hzb_h, max_mip)) {
                    visible = false;
                }
            }
        }
    }

    // Warp-level stream compaction (single instruction on RTX 4070 Ti!)
    const uint out_slot = WavePrefixCountBits(visible);
    const uint total_vis = WaveActiveCountBits(visible);
    if (gtid.x == 0u) {
        s_payload.inst_idx = inst_idx;
    }
    if (visible) {
        s_payload.cluster_ids[out_slot] = ci;
    }
    GroupMemoryBarrierWithGroupSync();
    DispatchMesh(total_vis, 1u, 1u, s_payload);
}
