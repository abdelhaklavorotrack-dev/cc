// NOVA Geometry (VGEO) — Phase 2 + 4: Hardware VK_EXT_mesh_shader Mega-Instance Mesh Shader
// Reads per-instance transform directly from vgeo_instances[pl.inst_idx].model (SSBO binding 46)
// so thousands of instances render in a SINGLE vkCmdDrawMeshTasksEXT call!

struct VGeoFrameHead {
    float4x4 view_proj;
};

// Exact 144-byte std430 mirror of nova::renderer::VGeoCluster (9 x float4).
struct VGeoClusterGpu {
    float4 cull;
    float4 lod_self;
    float4 lod_parent;
    float4 cone_apex_cut;
    float4 cone_axis_pack;
    float4 quant_min_err;
    float4 quant_ext_perr;
    uint4 counts0;          // x index_offset, y index_count, z compact_vertex_offset, w compact_vertex_count
    uint4 counts1;          // x compact_tri_offset, y material_slot, z level, w two_sided
};

// Exact 336-byte std430 mirror of nova::renderer::WorldRenderer::VGeoInstanceGpu (21 x float4).
struct VGeoInstanceGpu {
    float4 lfrustum[6];
    float4 cam_local_proj;
    float4 err_params;
    uint4 slice_info;
    float4x4 cur_mvp;
    float4x4 prev_mvp;
    float4x4 model;
};

// Exact inter-stage mirror of VSOutput in 02_main_pbr.slang (paired directly with asset/rtPrepass FS!).
struct VSOutput {
    float4 position : SV_Position;
    float3 world_pos : POSITION0;
    float3 normal : NORMAL0;
    float4 color : COLOR0;
    float2 uv : TEXCOORD0;
    float4 tangent : TANGENT0;
};

struct VGeoTaskPayload {
    uint inst_idx;
    uint cluster_ids[32];
};

[[vk::binding(0, 0)]]  ConstantBuffer<VGeoFrameHead> frame;
[[vk::binding(43, 0)]] StructuredBuffer<VGeoClusterGpu> vgeo_clusters;
[[vk::binding(44, 0)]] StructuredBuffer<uint4> vgeo_compact_verts;
[[vk::binding(45, 0)]] StructuredBuffer<uint> vgeo_compact_tris;
[[vk::binding(46, 0)]] StructuredBuffer<VGeoInstanceGpu> vgeo_instances;

// Pure 32-bit IEEE-754 binary16 -> float32 decode (avoids Float16/Int16 Vulkan device feature requirement).
float half_to_float_u16(uint h) {
    const uint sign = (h & 0x8000u) << 16u;
    const uint exp  = (h >> 10u) & 0x1Fu;
    const uint mant = h & 0x03FFu;
    if (exp == 0u) {
        if (mant == 0u) return asfloat(sign);
        float v = float(mant) * exp2(-24.0);
        return (sign != 0u) ? -v : v;
    }
    if (exp == 31u) {
        return asfloat(sign | 0x7F800000u | (mant << 13u));
    }
    return asfloat(sign | ((exp + 112u) << 23u) | (mant << 13u));
}

float3 oct_decode_snorm8_gpu(int ox_i, int oy_i) {
    float ox = clamp(float(ox_i) * (1.0 / 127.0), -1.0, 1.0);
    float oy = clamp(float(oy_i) * (1.0 / 127.0), -1.0, 1.0);
    const float oz = 1.0 - abs(ox) - abs(oy);
    if (oz < 0.0) {
        const float nx = (1.0 - abs(oy)) * (ox >= 0.0 ? 1.0 : -1.0);
        const float ny = (1.0 - abs(ox)) * (oy >= 0.0 ? 1.0 : -1.0);
        ox = nx;
        oy = ny;
    }
    const float3 v = float3(ox, oy, oz);
    const float len2 = dot(v, v);
    return len2 > 1e-12 ? (v * rsqrt(len2)) : float3(0.0, 1.0, 0.0);
}

uint read_tri_byte(uint byte_idx) {
    const uint word = vgeo_compact_tris[byte_idx >> 2u];
    return (word >> ((byte_idx & 3u) * 8u)) & 0xFFu;
}

[shader("mesh")]
[outputtopology("triangle")]
[numthreads(64, 1, 1)]
void vgeoMeshMS(uint3 gid : SV_GroupID, uint3 gtid : SV_GroupThreadID,
                in payload VGeoTaskPayload pl,
                out vertices VSOutput verts[64],
                out indices uint3 tris[124]) {
    const uint ci = pl.cluster_ids[gid.x];
    const VGeoClusterGpu c = vgeo_clusters[ci];
    const uint v_cnt = min(c.counts0.w, 64u);
    const uint t_cnt = min(c.counts0.y / 3u, 124u);
    SetMeshOutputCounts(v_cnt, t_cnt);

    // 1. Unpack 16-byte VGeoCompactVertex (1 coalesced 128-bit load per vertex!)
    if (gtid.x < v_cnt) {
        const float4x4 model = vgeo_instances[pl.inst_idx].model;
        const uint4 w = vgeo_compact_verts[c.counts0.z + gtid.x];
        const float kInv65535 = 1.0 / 65535.0;
        const float3 q01 = float3(float(w.x & 0xFFFFu), float(w.x >> 16u), float(w.y & 0xFFFFu)) * kInv65535;
        const float3 local_pos = c.quant_min_err.xyz + q01 * c.quant_ext_perr.xyz;
        const float2 uv = float2(half_to_float_u16(w.y >> 16u), half_to_float_u16(w.z & 0xFFFFu));

        // Sign-extend i8 octahedral normal (bits 16..23 and 24..31 of w.z)
        const int onx = int(w.z << 8u) >> 24;
        const int ony = int(w.z) >> 24;
        const float3 local_n = oct_decode_snorm8_gpu(onx, ony);

        float4 local_t = float4(0.0, 0.0, 0.0, 0.0);
        if (((w.w >> 24u) & 1u) != 0u) {
            const int otx = int(w.w << 24u) >> 24;
            const int oty = int(w.w << 16u) >> 24;
            const float3 tv = oct_decode_snorm8_gpu(otx, oty);
            const float tsign = (((w.w >> 16u) & 0xFFu) < 128u) ? -1.0 : 1.0;
            local_t = float4(tv, tsign);
        }

        const float4 world = mul(model, float4(local_pos, 1.0));
        VSOutput o;
        o.world_pos = world.xyz;
        o.position = mul(frame.view_proj, world);
        o.normal = mul((float3x3)model, local_n);
        o.color = float4(1.0, 1.0, 1.0, 0.0);
        o.uv = uv;
        o.tangent = float4(mul((float3x3)model, local_t.xyz), local_t.w);
        verts[gtid.x] = o;
    }

    // 2. Unpack 8-bit local meshlet triangle indices (4x smaller than u32!)
    const uint base_byte = c.counts1.x;
    for (uint ti = gtid.x; ti < t_cnt; ti += 64u) {
        const uint bo = base_byte + ti * 3u;
        tris[ti] = uint3(read_tri_byte(bo), read_tri_byte(bo + 1u), read_tri_byte(bo + 2u));
    }
}
