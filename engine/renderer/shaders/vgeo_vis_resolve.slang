// NOVA Geometry (VGEO) — Phase 5: Visibility Buffer Prepass Resolve (writes exact SV_Depth + rt_normal)
// Runs as a single fullscreen pass at the end of rt_prepass, seamlessly compositing SW-rasterized micro-triangles
// with HW-rasterized large clusters via hardware depth test (CompareOp::Less)!

struct VGeoClusterGpu {
    float4 cull;
    float4 lod_self;
    float4 lod_parent;
    float4 cone_apex_cut;
    float4 cone_axis_pack;
    float4 quant_min_err;
    float4 quant_ext_perr;
    uint4 counts0;
    uint4 counts1;
};

struct VGeoInstanceGpu {
    float4 lfrustum[6];
    float4 cam_local_proj;
    float4 err_params;
    uint4 slice_info;
    float4x4 cur_mvp;
    float4x4 prev_mvp;
    float4x4 model;
};

struct VGeoVisPush {
    uint4 dims; // x=width, y=height, z=0, w=0
};

struct VisVSOut {
    float4 pos : SV_Position;
};

struct VisPrepassOut {
    float4 normal : SV_Target0;
    float depth : SV_Depth;
};

[[vk::binding(0, 0)]] StructuredBuffer<VGeoClusterGpu> vgeo_clusters;
[[vk::binding(1, 0)]] StructuredBuffer<uint4> vgeo_compact_verts;
[[vk::binding(2, 0)]] StructuredBuffer<uint> vgeo_compact_tris;
[[vk::binding(3, 0)]] StructuredBuffer<VGeoInstanceGpu> vgeo_instances;
[[vk::binding(4, 0)]] StructuredBuffer<uint64_t> vis_buf;
[[vk::binding(5, 0)]] StructuredBuffer<uint2> sw_queue;
[[vk::push_constant]] ConstantBuffer<VGeoVisPush> pc;

float3 oct_decode_snorm8_vis(int ox_i, int oy_i) {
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

uint read_tri_byte_vis(uint byte_idx) {
    const uint word = vgeo_compact_tris[byte_idx >> 2u];
    return (word >> ((byte_idx & 3u) * 8u)) & 0xFFu;
}

void unpack_pos_nrm(VGeoClusterGpu c, uint v_idx, out float3 pos, out float3 nrm) {
    const uint4 w = vgeo_compact_verts[c.counts0.z + v_idx];
    const float kInv65535 = 1.0 / 65535.0;
    const float3 q01 = float3(float(w.x & 0xFFFFu), float(w.x >> 16u), float(w.y & 0xFFFFu)) * kInv65535;
    pos = c.quant_min_err.xyz + q01 * c.quant_ext_perr.xyz;
    const int onx = int(w.z << 8u) >> 24;
    const int ony = int(w.z) >> 24;
    nrm = oct_decode_snorm8_vis(onx, ony);
}

[shader("vertex")]
VisVSOut vgeoVisPrepassVS(uint vid : SV_VertexID) {
    VisVSOut o;
    const float2 uv = float2((vid << 1u) & 2u, vid & 2u);
    o.pos = float4(uv * 2.0 - 1.0, 0.0, 1.0);
    return o;
}

[shader("fragment")]
VisPrepassOut vgeoVisPrepassFS(VisVSOut input) {
    const uint px = uint(input.pos.x);
    const uint py = uint(input.pos.y);
    if (px >= pc.dims.x || py >= pc.dims.y) discard;
    const uint64_t vis = vis_buf[py * pc.dims.x + px];
    if (vis == 0xFFFFFFFFFFFFFFFFull) discard;

    const float z = asfloat(uint(vis >> 32ull));
    const uint payload = uint(vis & 0xFFFFFFFFull);
    const uint q_idx = payload >> 7u;
    const uint ti = payload & 0x7Fu;

    const uint2 job = sw_queue[q_idx];
    const VGeoInstanceGpu inst = vgeo_instances[job.x];
    const VGeoClusterGpu c = vgeo_clusters[job.y];

    const uint bo = c.counts1.x + ti * 3u;
    float3 lp0, lp1, lp2, ln0, ln1, ln2;
    unpack_pos_nrm(c, read_tri_byte_vis(bo), lp0, ln0);
    unpack_pos_nrm(c, read_tri_byte_vis(bo + 1u), lp1, ln1);
    unpack_pos_nrm(c, read_tri_byte_vis(bo + 2u), lp2, ln2);

    const float4 c0 = mul(inst.cur_mvp, float4(lp0, 1.0));
    const float4 c1 = mul(inst.cur_mvp, float4(lp1, 1.0));
    const float4 c2 = mul(inst.cur_mvp, float4(lp2, 1.0));
    const float iw0 = 1.0 / max(c0.w, 1.0e-5);
    const float iw1 = 1.0 / max(c1.w, 1.0e-5);
    const float iw2 = 1.0 / max(c2.w, 1.0e-5);

    const float2 dim = float2(float(pc.dims.x), float(pc.dims.y));
    const float2 s0 = (c0.xy * iw0 * 0.5 + 0.5) * dim;
    const float2 s1 = (c1.xy * iw1 * 0.5 + 0.5) * dim;
    const float2 s2 = (c2.xy * iw2 * 0.5 + 0.5) * dim;

    const float2 p = float2(float(px) + 0.5, float(py) + 0.5);
    const float area = (s1.x - s0.x) * (s2.y - s0.y) - (s1.y - s0.y) * (s2.x - s0.x);
    float b0 = 0.3333, b1 = 0.3333, b2 = 0.3334;
    if (abs(area) > 1.0e-6) {
        const float inv_a = 1.0 / area;
        const float l0 = ((s2.x - s1.x) * (p.y - s1.y) - (s2.y - s1.y) * (p.x - s1.x)) * inv_a;
        const float l1 = ((s0.x - s2.x) * (p.y - s2.y) - (s0.y - s2.y) * (p.x - s2.x)) * inv_a;
        const float l2 = 1.0 - l0 - l1;
        // Perspective-correct barycentric weights
        const float p0w = l0 * iw0;
        const float p1w = l1 * iw1;
        const float p2w = l2 * iw2;
        const float inv_sum = 1.0 / max(p0w + p1w + p2w, 1.0e-8);
        b0 = p0w * inv_sum;
        b1 = p1w * inv_sum;
        b2 = p2w * inv_sum;
    }

    const float3 local_n = normalize(ln0 * b0 + ln1 * b1 + ln2 * b2);
    const float3 world_n = normalize(mul((float3x3)inst.model, local_n));

    VisPrepassOut out;
    out.normal = float4(world_n, 1.0);
    out.depth = z;
    return out;
}
