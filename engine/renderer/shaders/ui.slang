// NOVA UI Rendering v2 — Native 2K/4K UI Shader
// Unified sRGB-accurate compositing for:
//   mode 0: Standard RGBA / Hinted GDI 1:1 Text / Thumbnails / Pixel-Snapped Vector Geometry
//   mode 1: Analytic Single-Channel SDF Icon Atlas (resolution-independent sharp icons)
//   mode 2: Multi-Channel MSDF Typography (razor-sharp corners at any display/zoom scale)

struct UiPush {
    float2 inv_size;
    float  mode;      // 0 = Standard, 1 = SDF Icon, 2 = MSDF Text
    float  px_range;  // SDF/MSDF distance range in atlas texels (unused for mode 0)
};
[[vk::push_constant]] ConstantBuffer<UiPush> ui_push;

[[vk::binding(0, 0)]] Sampler2D<float4> ui_tex;

struct VSInput {
    [[vk::location(0)]] float2 pos;
    [[vk::location(1)]] float2 uv;
    [[vk::location(2)]] float4 color;
};

struct VSOutput {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
    float4 color : COLOR0;
};

[shader("vertex")]
VSOutput uiVS(VSInput input) {
    VSOutput o;
    float2 ndc = input.pos * ui_push.inv_size * 2.0 - 1.0;
    o.position = float4(ndc, 0.0, 1.0);
    o.uv = input.uv;
    o.color = input.color;
    return o;
}

// Exact sRGB EOTF; pow 2.2 darkened dark UI colours on the sRGB swapchain.
float3 srgb_to_linear(float3 c) {
    return select(c <= 0.04045, c / 12.92, pow(max((c + 0.055) / 1.055, 0.0), 2.4));
}

float median3(float a, float b, float c) {
    return max(min(a, b), min(max(a, b), c));
}

[shader("fragment")]
float4 uiFS(VSOutput input) : SV_Target {
    float4 tex = ui_tex.Sample(input.uv);
    float3 base_col = srgb_to_linear(input.color.rgb);

    if (ui_push.mode > 1.5) {
        // Mode 2: Multi-Channel MSDF Typography (sRGB-calibrated coverage avoids optical fattening on dark UI)
        float sd = median3(tex.r, tex.g, tex.b) - 0.5;
        float w = max(fwidth(sd) * 0.85, 1e-4);
        float cov = saturate(sd / w + 0.5);
        cov = pow(cov, 1.35);
        return float4(base_col, input.color.a * cov);
    }

    if (ui_push.mode > 0.5) {
        // Mode 1: Single-Channel Analytic SDF Icon Atlas (crisp slender strokes on dark chrome)
        float sd = tex.a - 0.5;
        float w = max(fwidth(sd) * 0.85, 1e-4);
        float cov = saturate(sd / w + 0.5);
        cov = pow(cov, 1.35);
        return float4(base_col, input.color.a * cov);
    }

    // Mode 0: Standard RGBA / Hinted 1:1 Text / Thumbnails / Analytic AA Geometry
    // Use sharp -0.65 mip bias on Standard textures so 2x Retina UI icons/borders stay razor-sharp without trilinear mush!
    float4 tex_sharp = ui_tex.SampleBias(input.uv, -0.65);
    return float4(base_col * tex_sharp.rgb, input.color.a * tex_sharp.a);
}
