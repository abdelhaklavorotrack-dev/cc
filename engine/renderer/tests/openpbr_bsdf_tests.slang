// CPU unit tests for openpbr.slang. Compiled with `slangc -target cpp` and linked into a tiny C++ runner,
// so the exact shader code that runs on the GPU is verified numerically:
//   1. white furnace  : a white material reflects + transmits all energy (albedo 1) for every lobe,
//   2. sampling check : importance-sampled estimator == uniform-sphere estimator (sample() and pdf() agree),
//   3. reciprocity    : f(wo, wi) == f(wi, wo) for the reciprocal lobes.
#include "openpbr.slang" // resolved via -I shaders/bsdf

struct Rng { uint s; };
float rng_next(inout Rng r) {
    r.s = r.s * 747796405u + 2891336453u;
    uint w = ((r.s >> ((r.s >> 28u) + 4u)) ^ r.s) * 277803737u;
    w = (w >> 22u) ^ w;
    return float(w >> 8) * (1.0 / 16777216.0);
}

OpenPBRParams test_preset(int preset, float rough) {
    OpenPBRParams p = openpbr_default();
    p.base_color = float3(1.0, 1.0, 1.0);
    p.specular_roughness = rough;
    switch (preset) {
    case 0: p.specular_weight = 0.0; break;                                   // white Lambert
    case 1: break;                                                             // plastic: spec over white diffuse
    case 2: p.base_metalness = 1.0; break;                                     // white metal
    case 3: p.coat_weight = 1.0; p.coat_roughness = rough; p.specular_roughness = 0.4; break; // coat over plastic
    case 4: p.fuzz_weight = 1.0; p.fuzz_roughness = max(rough, 0.3); p.specular_weight = 0.0; break; // fuzz over diffuse
    case 5: p.transmission_weight = 1.0; break;                                // glass
    case 6: p.base_metalness = 0.3; p.transmission_weight = 0.3; p.coat_weight = 0.5; p.coat_roughness = 0.2;
            p.fuzz_weight = 0.4; break;                                        // everything at once
    case 7: p.base_metalness = 0.3; break;
    case 8: p.transmission_weight = 0.3; break;
    case 9: p.coat_weight = 0.5; p.coat_roughness = 0.2; break;
    case 10: p.fuzz_weight = 0.4; break;
    case 11: p.fuzz_weight = 0.4; p.coat_weight = 0.5; p.coat_roughness = 0.2; break;
    case 12: p.coat_weight = 0.5; p.coat_roughness = 0.2; p.transmission_weight = 0.3; break;
    case 13: p.fuzz_weight = 0.4; p.base_metalness = 0.3; break;
    default: break;
    }
    return p;
}

float3 dir_from_mu(float mu) { return float3(sqrt(max(0.0, 1.0 - mu * mu)), 0.0, mu); }

// mode 0: importance sampling (openpbr_sample), mode 1: uniform sphere sampling of openpbr_eval.
export __extern_cpp float opbr_test_furnace(int preset, float rough, float mu, int n, int mode, int seed) {
    const OpenPBRParams p = test_preset(preset, rough);
    const float3 wo = dir_from_mu(mu);
    Rng r; r.s = uint(seed) * 9781u + 1u;
    float sum = 0.0;
    for (int i = 0; i < n; ++i) {
        const float4 u = float4(rng_next(r), rng_next(r), rng_next(r), rng_next(r));
        if (mode == 0) {
            const OpbrSample s = openpbr_sample(p, wo, u);
            if (s.valid) sum += s.weight.y;
        } else {
            const float z = 1.0 - 2.0 * u.x;
            const float rr = sqrt(max(0.0, 1.0 - z * z));
            const float phi = 2.0 * kOpbrPi * u.y;
            const float3 wi = float3(rr * cos(phi), rr * sin(phi), z);
            sum += openpbr_eval(p, wo, wi).y * abs(z) * (4.0 * kOpbrPi);
        }
    }
    return sum / float(n);
}

// Largest relative asymmetry |f(o,i) - f(i,o)| / max over random upper-hemisphere pairs.
export __extern_cpp float opbr_test_reciprocity(int preset, float rough, int n, int seed) {
    const OpenPBRParams p = test_preset(preset, rough);
    Rng r; r.s = uint(seed) * 31u + 7u;
    float worst = 0.0;
    for (int i = 0; i < n; ++i) {
        const float3 a = sample_cosine(float2(rng_next(r), rng_next(r)));
        const float3 b = sample_cosine(float2(rng_next(r), rng_next(r)));
        if (a.z < 0.05 || b.z < 0.05) continue;
        const float fab = openpbr_eval(p, a, b).y;
        const float fba = openpbr_eval(p, b, a).y;
        const float m = max(max(fab, fba), 1e-6);
        worst = max(worst, abs(fab - fba) / m);
    }
    return worst;
}
