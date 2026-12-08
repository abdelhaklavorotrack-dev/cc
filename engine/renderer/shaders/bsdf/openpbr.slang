// ============================================================================
// NOVA OpenPBR BSDF core (Phase 1)
//
// One surface model for every material: glass, metal, car paint, cloth, plastic, stone are different
// PARAMETER VALUES of this model, not different shaders. Parameter names and layering follow the
// OpenPBR Surface specification (Academy Software Foundation, 2024):
//
//      fuzz  (sheen)                      -> cloth, dust, velvet
//      coat  (clear dielectric, tinted)   -> car paint, varnish, lacquer
//      base: metal (Schlick, F0 = base colour)              -> metals
//            dielectric: specular GGX over
//                        opaque diffuse            -> plastic, stone, wood, skin (until subsurface)
//                        or transmission (glass)   -> glass, water surface, ice, gems
//
// Contract
//  - Pure functions, no resource bindings: the same file compiles to SPIR-V for every pass (forward,
//    RT hit shading, path tracer, material preview) and to C++ for CPU unit tests.
//  - Directions are in the LOCAL shading frame (z = shading normal); wo points to the viewer, wi to
//    the light. Use make_frame / to_local / to_world.
//  - eval() returns the physical BSDF f(wo, wi) in 1/sr (diffuse white = 1/pi). The engine's forward
//    pass uses pi-free light units, so radiance there is pi * f * E (see integration notes, phase 1b).
//  - Energy: every layer is energy-conserving with multiple-scattering compensation (Kulla-Conty) and
//    albedo scaling between layers, so a white material in a white furnace returns 1. Rough glass is
//    compensated by normalising with its tabulated directional albedo (kGlassE).
//  - Transmission is energy-preserving (no 1/eta^2 radiance compression), as in most real-time path
//    tracers. Volumes / absorption by depth (liquids, ice, frosted interiors) are a separate medium
//    module, not part of the surface BSDF.
//  - Not yet in this phase (parameters reserved): diffuse roughness (EON), F82 metal edge tint,
//    specular anisotropy, subsurface, thin-film, thin-walled mode.
// ============================================================================

// Zero-stack analytical directional-albedo fits (replaces 32 KB static const arrays that overflowed
// NVIDIA Vulkan local stack and caused vkCreateGraphicsPipelines VkResult -13 / 40-min PSO hangs).

static const float kOpbrPi = 3.14159265358979;
static const float kOpbrInvPi = 0.318309886183791;

struct OpenPBRParams {
    float  base_weight;
    float3 base_color;
    float  base_metalness;
    float  base_diffuse_roughness; // reserved (Lambert for now)

    float  specular_weight;
    float3 specular_color;
    float  specular_roughness;
    float  specular_ior;

    float  transmission_weight;
    float3 transmission_color;     // tint of transmitted light (thin approximation until the medium module)

    float  coat_weight;
    float3 coat_color;
    float  coat_roughness;
    float  coat_ior;

    float  fuzz_weight;
    float3 fuzz_color;
    float  fuzz_roughness;

    float3 emission;               // emitted radiance, added by the caller
};

OpenPBRParams openpbr_default() {
    OpenPBRParams p;
    p.base_weight = 1.0; p.base_color = float3(0.8, 0.8, 0.8); p.base_metalness = 0.0; p.base_diffuse_roughness = 0.0;
    p.specular_weight = 1.0; p.specular_color = float3(1.0, 1.0, 1.0); p.specular_roughness = 0.3; p.specular_ior = 1.5;
    p.transmission_weight = 0.0; p.transmission_color = float3(1.0, 1.0, 1.0);
    p.coat_weight = 0.0; p.coat_color = float3(1.0, 1.0, 1.0); p.coat_roughness = 0.0; p.coat_ior = 1.6;
    p.fuzz_weight = 0.0; p.fuzz_color = float3(1.0, 1.0, 1.0); p.fuzz_roughness = 0.5;
    p.emission = float3(0.0, 0.0, 0.0);
    return p;
}

// ---------------------------------------------------------------- shading frame
struct ShadingFrame { float3 t; float3 b; float3 n; };

ShadingFrame make_frame(float3 n) {
    // Duff et al. 2017, branchless orthonormal basis
    const float s = n.z >= 0.0 ? 1.0 : -1.0;
    const float a = -1.0 / (s + n.z);
    const float bb = n.x * n.y * a;
    ShadingFrame f;
    f.t = float3(1.0 + s * n.x * n.x * a, s * bb, -s * n.x);
    f.b = float3(bb, s + n.y * n.y * a, -n.y);
    f.n = n;
    return f;
}
float3 to_local(ShadingFrame f, float3 v) { return float3(dot(v, f.t), dot(v, f.b), dot(v, f.n)); }
float3 to_world(ShadingFrame f, float3 v) { return f.t * v.x + f.b * v.y + f.n * v.z; }

// ---------------------------------------------------------------- analytical directional albedo (zero stack arrays!)
static const int kTblE1 = 0;
static const int kTblSchA = 1;
static const int kTblSchB = 2;
static const int kTblSheen = 3;

// Karis 2014 / Lazarov 2013 analytical GGX split-sum directional albedo: E(mu, r, F0) = F0 * ab.x + ab.y, E1 = ab.x + ab.y
float2 opbr_ggx_ab(float mu, float rough) {
    const float4 c0 = float4(-1.0, -0.0275, -0.572, 0.022);
    const float4 c1 = float4( 1.0,  0.0425,  1.04, -0.04);
    const float4 r  = saturate(rough) * c0 + c1;
    const float a004 = min(r.x * r.x, exp2(-9.28 * saturate(mu))) * r.x + r.y;
    return saturate(float2(-1.04, 1.04) * a004 + r.zw);
}

// Estevez & Kulla 2017 Charlie sheen directional albedo fit
float opbr_sheen_e(float mu, float rough) {
    const float r = max(saturate(rough), 0.3);
    const float x = 1.0 - saturate(mu);
    return saturate((0.08 + 0.16 * r) + (0.62 - 0.24 * r) * pow(x, 2.2 - 0.7 * r));
}

// Directional-albedo fits of the exact Monte-Carlo tables in openpbr_tables.slang (131072 VNDF samples per cell):
// 7 x 9 tensor polynomials in (2 sqrt(mu) - 1, 2 rough - 1) evaluated with Horner, no arrays (no local-memory
// stack, which is what made the 32 KB tables fail pipeline creation). E1 and Schlick-A share one float2 pass.
// Mean error 0.1 %, max 1.2 % for mu >= 0.06. Kulla-Conty compensation only conserves energy if E1 matches the
// single-scattering lobe it compensates: the previous Karis mobile fit (mean error 11 %) made white metal reflect
// up to 124 % and fuzz 87..112 % in the white furnace test. Generator: tools/bsdf/fit_albedo_tables.py.
// x = white (F = 1) GGX single-scattering albedo E1(mu, rough), y = Schlick split A (E = F0 A + (E1 - A)).
float2 opbr_fit_e1_scha(float mu, float rough) {
    const float x = 2.0 * sqrt(saturate(mu)) - 1.0;
    const float y = 2.0 * saturate(rough) - 1.0;
    float2 acc = ((((((((float2(8.6046176, 4.0310618)) * y + float2(-2.4742736, 0.86416817)) * y + float2(-17.956196, -9.9871824)) * y + float2(5.3370102, -0.81533717)) * y + float2(11.535143, 8.1784231)) * y + float2(-3.4321883, -0.39377726)) * y + float2(-2.219391, -2.3417533)) * y + float2(0.5849654, 0.42946075)) * y + float2(0.034873188, 0.043055437);
    acc = acc * x + (((((((((float2(-10.156131, -5.9759806)) * y + float2(5.1330802, 1.0827956)) * y + float2(20.063935, 13.861621)) * y + float2(-10.321561, -3.4838371)) * y + float2(-11.596425, -10.183565)) * y + float2(6.0878144, 3.3346279)) * y + float2(1.6518421, 2.2617127)) * y + float2(-0.89641124, -0.9551331)) * y + float2(0.050154661, 0.073715236));
    acc = acc * x + (((((((((float2(-7.5105047, -2.6364119)) * y + float2(-0.41966546, -3.1606452)) * y + float2(17.537865, 7.9426834)) * y + float2(-0.2420682, 5.6721147)) * y + float2(-13.394742, -8.3950668)) * y + float2(1.100556, -2.562742)) * y + float2(3.5077288, 3.5106171)) * y + float2(-0.48690856, -0.26016877)) * y + float2(-0.1743075, -0.17504413));
    acc = acc * x + (((((((((float2(10.627989, 6.2354959)) * y + float2(-4.9318018, -0.57435196)) * y + float2(-21.8744, -15.230647)) * y + float2(10.562389, 2.873444)) * y + float2(13.554274, 12.202265)) * y + float2(-6.9081436, -3.6466066)) * y + float2(-2.2414603, -3.2269513)) * y + float2(1.2969018, 1.5404622)) * y + float2(-0.04508338, -0.13525723));
    acc = acc * x + (((((((((float2(0.46411932, -0.68580752)) * y + float2(2.2435166, 2.0588524)) * y + float2(-2.5899249, 0.6232422)) * y + float2(-3.9789862, -4.5006485)) * y + float2(3.7388716, 1.2146678)) * y + float2(1.8373105, 2.938905)) * y + float2(-1.8103228, -1.6631112)) * y + float2(-0.03018417, -0.11289126)) * y + float2(0.25688702, 0.23197714));
    acc = acc * x + (((((((((float2(-2.0744316, -0.98640518)) * y + float2(0.65076385, -0.2095853)) * y + float2(4.6779213, 2.7184669)) * y + float2(-1.7428909, 0.10942821)) * y + float2(-3.27684, -2.7023534)) * y + float2(1.5466054, 0.52392268)) * y + float2(0.5155482, 1.0580043)) * y + float2(-0.66003076, -1.0102978)) * y + float2(-0.046744936, 0.11757417));
    acc = acc * x + (((((((((float2(0.13494014, 0.078560202)) * y + float2(-0.27058379, -0.11761397)) * y + float2(-0.1548092, -0.16391016)) * y + float2(0.56033703, 0.29330916)) * y + float2(-0.095078947, 0.11583387)) * y + float2(-0.33007819, -0.27701076)) * y + float2(0.072076042, -0.11748202)) * y + float2(-0.16226767, 0.01236203)) * y + float2(0.84121494, 0.76105079));
    return acc;
}

// Charlie sheen (Ashikhmin visibility) directional albedo; caller clamps rough to >= 0.3.
float opbr_fit_sheen(float mu, float rough) {
    const float x = 2.0 * sqrt(saturate(mu)) - 1.0;
    const float y = 2.0 * saturate(rough) - 1.0;
    float acc = ((((((((0.060729233) * y - 0.019043758) * y - 0.13939718) * y + 0.048794229) * y + 0.10703861) * y - 0.04619489) * y - 0.029769994) * y + 0.025495533) * y - 0.016480391;
    acc = acc * x + (((((((((-0.091598561) * y - 0.028157784) * y + 0.23133683) * y + 0.030803128) * y - 0.20164754) * y + 0.019100369) * y + 0.066602602) * y - 0.044482406) * y + 0.036183816);
    acc = acc * x + (((((((((0.50031198) * y + 0.27321641) * y - 1.2865047) * y - 0.44448098) * y + 1.1620882) * y + 0.1330173) * y - 0.4266001) * y + 0.10264217) * y - 0.027830635);
    acc = acc * x + (((((((((-0.31842547) * y + 0.11704566) * y + 0.72771047) * y - 0.29728321) * y - 0.55331424) * y + 0.28034291) * y + 0.15066422) * y - 0.15349879) * y + 0.043642912);
    acc = acc * x + (((((((((-1.7089146) * y - 0.52380517) * y + 4.2732733) * y + 0.69950262) * y - 3.7252739) * y + 0.063150705) * y + 1.307568) * y - 0.46665044) * y + 0.096081171);
    acc = acc * x + (((((((((1.4906674) * y + 0.034118654) * y - 3.5878169) * y + 0.26596255) * y + 2.9364531) * y - 0.66542547) * y - 0.87899081) * y + 0.67773256) * y - 0.5328502);
    acc = acc * x + (((((((((0.096448207) * y + 0.087036062) * y - 0.26141446) * y - 0.16126197) * y + 0.2581007) * y + 0.086034141) * y - 0.11886869) * y - 0.023846147) * y + 0.4322591);
    return acc;
}

// Hemispherical averages 2 * int_0^1 E(mu) mu dmu of the fits above, as polynomials in (2 rough - 1):
// x = E1 average, y = Schlick-A average (B average = x - y).
float2 opbr_fit_avg(float rough) {
    const float y = 2.0 * saturate(rough) - 1.0;
    return ((((((((((float2(0.00059870128, -0.0027761029)) * y + float2(-0.0021869858, 0.0014043113)) * y + float2(0.0028453726, 0.0075183477)) * y + float2(0.0025295507, 0.0058118385)) * y + float2(-0.033122417, -0.044927142)) * y + float2(-0.01082272, -0.023680344)) * y + float2(0.1266494, 0.15573326)) * y + float2(0.060936313, 0.054562227)) * y + float2(-0.27634652, -0.30142863)) * y + float2(-0.34630144, -0.31155042)) * y + float2(0.88335995, 0.86474353);
}

float opbr_table(int tbl, float mu, float rough) {
    if (tbl == kTblSheen) {
        return max(opbr_fit_sheen(mu, max(saturate(rough), 0.3)), 0.0);
    }
    const float2 ea = opbr_fit_e1_scha(mu, rough);
    const float e1 = saturate(ea.x);
    const float sa = clamp(ea.y, 0.0, e1);
    if (tbl == kTblSchA) return sa;
    if (tbl == kTblSchB) return e1 - sa;
    return e1;
}

static const int kAvgE1 = 0;
static const int kAvgSchA = 1;
static const int kAvgSchB = 2;

// Hemispherical averages of the same fits (consistent with opbr_table, or the Kulla-Conty lobe is mis-normalised).
float opbr_table1(int tbl, float rough) {
    const float2 avg = opbr_fit_avg(rough);
    const float e1 = saturate(avg.x);
    const float sa = clamp(avg.y, 0.0, e1);
    if (tbl == kAvgSchA) return sa;
    if (tbl == kAvgSchB) return e1 - sa;
    return e1;
}

// Directional albedo (R + T) of the single-scattering rough dielectric lobe: fits of kGlassE (65536 VNDF samples
// per cell) as 6 x 8 x 5 tensor polynomials in (2 sqrt(mu) - 1, 2 rough - 1, ior - 2), one per side (entering /
// exiting with total internal reflection). Mean error 0.3 % entering, 0.6 % exiting. The previous heuristic
// under-estimated it so much that rough glass returned up to 166 % of the light in the furnace test.
float opbr_fit_glass_enter(float x, float y, float z) {
    float acc = ((((((((((((-3.0169024) * z + 2.4689469) * z + 1.257416) * z - 0.77940506) * z + 1.8229659)) * y + (((((0.70619392) * z - 0.7130301) * z - 0.20747733) * z + 0.25237083) * z - 0.88269866)) * y + (((((6.0060167) * z - 4.9464092) * z - 2.4895203) * z + 1.5495093) * z - 3.1852841)) * y + (((((-1.6030272) * z + 1.5238557) * z + 0.54445779) * z - 0.52579188) * z + 1.6036686)) * y + (((((-3.5078943) * z + 2.9199584) * z + 1.4263033) * z - 0.87770605) * z + 1.4247313)) * y + (((((1.0873307) * z - 0.97216541) * z - 0.42448184) * z + 0.34596834) * z - 0.78490639)) * y + (((((0.54239827) * z - 0.458179) * z - 0.21693178) * z + 0.13230853) * z - 0.060966112)) * y + (((((-0.17181541) * z + 0.14864886) * z + 0.068258017) * z - 0.049064048) * z + 0.067524694);
    acc = acc * x + ((((((((((((3.6240811) * z - 2.8600531) * z - 1.7353588) * z + 0.99193692) * z - 1.7970755)) * y + (((((-1.5157146) * z + 1.3208926) * z + 0.59254974) * z - 0.41252995) * z + 1.2501172)) * y + (((((-6.9325008) * z + 5.4610624) * z + 3.347682) * z - 1.8981128) * z + 2.9090321)) * y + (((((3.1233404) * z - 2.6870205) * z - 1.2551128) * z + 0.82569516) * z - 2.1224482)) * y + (((((3.7117095) * z - 2.917078) * z - 1.8141407) * z + 1.000392) * z - 1.0072771)) * y + (((((-1.8837527) * z + 1.5903709) * z + 0.79100394) * z - 0.4912844) * z + 0.90282047)) * y + (((((-0.4333998) * z + 0.3257198) * z + 0.24194959) * z - 0.11932861) * z - 0.1184645)) * y + (((((0.24990907) * z - 0.2169122) * z - 0.09120962) * z + 0.054142844) * z - 0.04716723);
    acc = acc * x + ((((((((((((1.7183157) * z - 1.5251389) * z - 0.49750698) * z + 0.35958219) * z - 1.490648)) * y + (((((0.396386) * z - 0.15818894) * z - 0.33652446) * z + 0.057378311) * z + 0.33887923)) * y + (((((-3.9103684) * z + 3.4759531) * z + 1.1774784) * z - 0.82733482) * z + 2.8884385)) * y + (((((-0.49618879) * z + 0.12418149) * z + 0.51030445) * z - 0.067937255) * z - 0.79091078)) * y + (((((2.884661) * z - 2.5723541) * z - 0.88925689) * z + 0.57877225) * z - 1.5873336)) * y + (((((0.030156925) * z + 0.10284829) * z - 0.15291566) * z - 0.026460567) * z + 0.57226807)) * y + (((((-0.64705884) * z + 0.59822005) * z + 0.16954689) * z - 0.090369776) * z + 0.17605703)) * y + (((((0.11888553) * z - 0.094306163) * z - 0.06326586) * z + 0.058525961) * z - 0.13237733);
    acc = acc * x + ((((((((((((-2.9363544) * z + 2.3492081) * z + 1.3483946) * z - 0.79513055) * z + 1.5725753)) * y + (((((0.96249479) * z - 0.89975166) * z - 0.29205042) * z + 0.22856064) * z - 1.0443517)) * y + (((((5.9300284) * z - 4.7405858) * z - 2.7477975) * z + 1.6102403) * z - 2.6513953)) * y + (((((-2.1632552) * z + 1.9613624) * z + 0.72033578) * z - 0.4844465) * z + 1.8164802)) * y + (((((-3.5505564) * z + 2.8441856) * z + 1.6522045) * z - 0.94307643) * z + 0.99905062)) * y + (((((1.5153186) * z - 1.3198425) * z - 0.56378382) * z + 0.31788194) * z - 0.76619953)) * y + (((((0.48348778) * z - 0.39380148) * z - 0.21634124) * z + 0.090477496) * z + 0.20056391)) * y + (((((-0.38983828) * z + 0.31806254) * z + 0.17377204) * z - 0.10010145) * z + 0.11344491);
    acc = acc * x + ((((((((((((0.44337305) * z - 0.28253102) * z - 0.33127385) * z + 0.17506723) * z + 0.045736976)) * y + (((((-0.6360386) * z + 0.49200293) * z + 0.31977794) * z - 0.1780028) * z + 0.2944828)) * y + (((((-0.67833251) * z + 0.36937103) * z + 0.60489011) * z - 0.30758452) * z - 0.28229669)) * y + (((((1.3006219) * z - 1.0023601) * z - 0.66934603) * z + 0.38086173) * z - 0.4166041)) * y + (((((0.090875953) * z + 0.067389898) * z - 0.26876825) * z + 0.13155441) * z + 0.34584516)) * y + (((((-0.85291153) * z + 0.65032172) * z + 0.46108416) * z - 0.28062484) * z + 0.023463778)) * y + (((((0.20698941) * z - 0.21723486) * z - 0.0066086864) * z - 0.034164321) * z - 0.14407043)) * y + (((((0.2499848) * z - 0.20200518) * z - 0.11267352) * z + 0.042313147) * z + 0.064797521);
    acc = acc * x + ((((((((((((0.14703818) * z - 0.13531567) * z - 0.036230721) * z + 0.030443775) * z - 0.15009139)) * y + (((((0.082010671) * z - 0.043573301) * z - 0.073434949) * z + 0.04330254) * z + 0.030594766)) * y + (((((-0.37685403) * z + 0.34425133) * z + 0.10097932) * z - 0.08046747) * z + 0.32146218)) * y + (((((-0.15816949) * z + 0.078326695) * z + 0.1531049) * z - 0.092034988) * z - 0.056160074)) * y + (((((0.35294545) * z - 0.32279694) * z - 0.096852787) * z + 0.069479972) * z - 0.20393194)) * y + (((((0.11077057) * z - 0.05644365) * z - 0.10592658) * z + 0.059419204) * z - 0.041471146)) * y + (((((-0.14684664) * z + 0.13878813) * z + 0.033841103) * z - 0.026248576) * z - 0.11431853)) * y + (((((-0.057916567) * z + 0.046349343) * z + 0.02770444) * z - 0.017320249) * z + 0.92009217);
    return acc;
}

float opbr_fit_glass_exit(float x, float y, float z) {
    float acc = ((((((((((((-4.3422999) * z + 4.4558978) * z + 1.3911799) * z - 1.8405786) * z + 3.0421524)) * y + (((((-0.39012197) * z - 0.055584963) * z + 1.1402253) * z - 0.62754977) * z - 1.2108713)) * y + (((((8.5366631) * z - 9.0238085) * z - 2.5310285) * z + 3.7415123) * z - 5.740685)) * y + (((((0.64551872) * z + 0.31354961) * z - 2.3808954) * z + 1.3192843) * z + 2.3494425)) * y + (((((-4.3817143) * z + 5.2329669) * z + 0.76228708) * z - 2.1334338) * z + 3.1556141)) * y + (((((-0.44940007) * z - 0.098916769) * z + 1.4989383) * z - 0.96020943) * z - 1.2508539)) * y + (((((0.22566584) * z - 0.59195578) * z + 0.27602163) * z + 0.15812139) * z - 0.39353973)) * y + (((((0.21956466) * z - 0.077472664) * z - 0.35037962) * z + 0.19009548) * z + 0.17784491);
    acc = acc * x + ((((((((((((5.0203238) * z - 4.6945329) * z - 1.6019399) * z + 1.5728593) * z - 3.0295897)) * y + (((((-2.1574783) * z + 1.5337276) * z + 0.89926046) * z - 0.13697657) * z + 1.8050719)) * y + (((((-9.2565536) * z + 9.0082998) * z + 2.5442696) * z - 2.9419148) * z + 5.4318142)) * y + (((((4.8150482) * z - 3.4130876) * z - 2.0957844) * z + 0.37663877) * z - 3.1792736)) * y + (((((4.1562576) * z - 4.6014719) * z - 0.48097712) * z + 1.3961082) * z - 2.661027)) * y + (((((-2.7973945) * z + 1.8853338) * z + 1.2643126) * z - 0.10078982) * z + 1.4509256)) * y + (((((0.11711833) * z + 0.20480491) * z - 0.47361934) * z + 0.060136184) * z + 0.23044862)) * y + (((((0.18779577) * z - 0.097287551) * z - 0.08706931) * z - 0.047674034) * z - 0.10593107);
    acc = acc * x + ((((((((((((1.8662097) * z - 2.7796659) * z + 0.01254772) * z + 1.3104155) * z - 2.9485393)) * y + (((((2.326581) * z - 1.3147635) * z - 2.3307953) * z + 1.1640055) * z + 0.53324676)) * y + (((((-4.4329581) * z + 6.3643613) * z + 0.12540737) * z - 2.9450212) * z + 6.1645536)) * y + (((((-4.7686944) * z + 2.6049187) * z + 4.9235935) * z - 2.5003128) * z - 1.3294399)) * y + (((((3.4118974) * z - 4.8725023) * z - 0.011380808) * z + 2.125051) * z - 4.0768452)) * y + (((((2.8207836) * z - 1.5986495) * z - 2.9775171) * z + 1.7355382) * z + 0.89180595)) * y + (((((-0.80542141) * z + 1.1317699) * z - 0.063358687) * z - 0.32882717) * z + 0.7707597)) * y + (((((-0.33215177) * z + 0.14921676) * z + 0.44100621) * z - 0.23560505) * z - 0.18532619);
    acc = acc * x + ((((((((((((-2.9550152) * z + 3.1452057) * z + 0.4581258) * z - 0.9619267) * z + 2.8357959)) * y + (((((1.4059017) * z - 0.9239316) * z - 0.53632373) * z - 0.10189369) * z - 1.6607473)) * y + (((((5.4700999) * z - 6.1853256) * z - 0.3964493) * z + 1.7720923) * z - 5.2118325)) * y + (((((-3.1805606) * z + 2.115258) * z + 1.2722032) * z + 0.15262675) * z + 3.0849166)) * y + (((((-2.5868347) * z + 3.480535) * z - 0.52529317) * z - 0.80427402) * z + 2.6323061)) * y + (((((2.2540402) * z - 1.4548824) * z - 0.9935202) * z - 0.076703601) * z - 1.585327)) * y + (((((0.065303691) * z - 0.39498147) * z + 0.47500458) * z - 0.072673172) * z - 0.22182535)) * y + (((((-0.48842606) * z + 0.31119666) * z + 0.27163491) * z - 0.042584054) * z + 0.1923537);
    acc = acc * x + ((((((((((((0.33334202) * z + 0.075280987) * z - 0.37581933) * z - 0.13693808) * z + 0.35726225)) * y + (((((-1.2232568) * z + 0.79311389) * z + 0.92060214) * z - 0.42078266) * z + 0.33739018)) * y + (((((-0.24548602) * z - 0.54797339) * z + 0.60491967) * z + 0.42437872) * z - 1.1351784)) * y + (((((2.5393867) * z - 1.6245503) * z - 1.954856) * z + 0.92901504) * z - 0.40148583)) * y + (((((-0.37134641) * z + 0.89782023) * z - 0.28713545) * z - 0.42475045) * z + 1.2132473)) * y + (((((-1.681097) * z + 1.103168) * z + 1.3060185) * z - 0.74544597) * z - 0.03718517)) * y + (((((0.19094211) * z - 0.390095) * z + 0.21836922) * z - 0.050136428) * z - 0.52861238)) * y + (((((0.26951545) * z - 0.23526125) * z - 0.10894973) * z + 0.04914986) * z + 0.0096492628);
    acc = acc * x + ((((((((((((0.01204019) * z - 0.16551536) * z + 0.19925244) * z + 0.0028296984) * z - 0.30461466)) * y + (((((-0.030808235) * z - 0.024920093) * z + 0.021052608) * z + 0.065325432) * z + 0.099162318)) * y + (((((0.047008105) * z + 0.32528403) * z - 0.51701087) * z + 0.056143779) * z + 0.62020844)) * y + (((((0.10521114) * z + 0.022549428) * z - 0.073136926) * z - 0.12841398) * z - 0.2056435)) * y + (((((-0.20729579) * z - 0.14147463) * z + 0.55005467) * z - 0.17458004) * z - 0.33532509)) * y + (((((-0.13591136) * z + 0.011648658) * z + 0.12356486) * z + 0.053771574) * z + 0.053825706)) * y + (((((0.24799114) * z - 0.09232077) * z - 0.30632341) * z + 0.18187031) * z - 0.20355035)) * y + (((((0.16171333) * z - 0.083679229) * z - 0.14594162) * z + 0.075879581) * z + 0.82945615);
    return acc;
}

float glass_albedo(float mu, float rough, float ior, bool exiting) {
    const float x = 2.0 * sqrt(clamp(mu, 1e-3, 1.0)) - 1.0;
    const float y = 2.0 * saturate(rough) - 1.0;
    const float z = clamp(ior, 1.0, 3.0) - 2.0;
    const float e = exiting ? opbr_fit_glass_exit(x, y, z) : opbr_fit_glass_enter(x, y, z);
    return clamp(e, 0.05, 1.0);
}

// ---------------------------------------------------------------- microfacet helpers
float opbr_alpha(float rough) { return max(rough * rough, 1e-4); }

float ggx_d(float3 h, float a) {
    const float a2 = a * a;
    const float c = h.z;
    const float d = c * c * (a2 - 1.0) + 1.0;
    return a2 / max(kOpbrPi * d * d, 1e-12);
}
float ggx_lambda(float cos_t, float a) {
    const float c2 = clamp(cos_t * cos_t, 1e-8, 1.0);
    return 0.5 * (-1.0 + sqrt(1.0 + a * a * (1.0 - c2) / c2));
}
float ggx_g1(float cos_t, float a) { return 1.0 / (1.0 + ggx_lambda(cos_t, a)); }
float ggx_g2(float cos_o, float cos_i, float a) { return 1.0 / (1.0 + ggx_lambda(cos_o, a) + ggx_lambda(cos_i, a)); }

// Visible-normal sampling (Heitz 2018). wo in the upper hemisphere.
float3 ggx_sample_vndf(float3 wo, float a, float2 u) {
    const float3 vh = normalize(float3(a * wo.x, a * wo.y, wo.z));
    const float lensq = vh.x * vh.x + vh.y * vh.y;
    const float3 t1 = lensq > 0.0 ? float3(-vh.y, vh.x, 0.0) / sqrt(lensq) : float3(1.0, 0.0, 0.0);
    const float3 t2 = cross(vh, t1);
    const float r = sqrt(u.x);
    const float phi = 2.0 * kOpbrPi * u.y;
    const float p1 = r * cos(phi);
    float p2 = r * sin(phi);
    const float s = 0.5 * (1.0 + vh.z);
    p2 = (1.0 - s) * sqrt(max(0.0, 1.0 - p1 * p1)) + s * p2;
    const float3 nh = t1 * p1 + t2 * p2 + vh * sqrt(max(0.0, 1.0 - p1 * p1 - p2 * p2));
    return normalize(float3(a * nh.x, a * nh.y, max(1e-6, nh.z)));
}
// pdf of the visible normal h for view wo
float ggx_vndf_pdf(float3 wo, float3 h, float a) {
    return ggx_g1(wo.z, a) * max(0.0, dot(wo, h)) * ggx_d(h, a) / max(wo.z, 1e-6);
}

float3 schlick_f(float3 f0, float cos_t) {
    const float m = saturate(1.0 - cos_t);
    const float m2 = m * m;
    return f0 + (1.0 - f0) * (m2 * m2 * m);
}
float dielectric_f0(float ior) {
    const float r = (ior - 1.0) / (ior + 1.0);
    return r * r;
}
// Exact unpolarised Fresnel for a dielectric interface. cos_i > 0 on the incident side, eta = n_t / n_i.
float fresnel_dielectric(float cos_i, float eta) {
    const float s2 = (1.0 - cos_i * cos_i) / (eta * eta);
    if (s2 >= 1.0) return 1.0;
    const float cos_t = sqrt(1.0 - s2);
    const float rs = (cos_i - eta * cos_t) / (cos_i + eta * cos_t);
    const float rp = (eta * cos_i - cos_t) / (eta * cos_i + cos_t);
    return 0.5 * (rs * rs + rp * rp);
}

// ---------------------------------------------------------------- energy-compensated GGX reflection (Schlick F0)
// Kulla & Conty 2017: single scattering + a multiple-scattering lobe so that F0 = 1 reflects all energy.
float3 spec_ms_factor(float3 f0, float rough) {
    const float e_avg = opbr_table1(kAvgE1, rough);
    const float3 f_avg = f0 + (1.0 - f0) / 21.0;
    return f_avg * f_avg * e_avg / max(1.0 - f_avg * (1.0 - e_avg), 1e-4);
}
float3 spec_albedo(float3 f0, float mu, float rough) {
    const float2 ea = opbr_fit_e1_scha(mu, rough);
    const float e1 = saturate(ea.x);
    const float sa = clamp(ea.y, 0.0, e1);
    return f0 * sa + (e1 - sa) + spec_ms_factor(f0, rough) * (1.0 - e1);
}
float3 spec_albedo_avg(float3 f0, float rough) {
    const float2 avg = opbr_fit_avg(rough);
    const float e1_avg = saturate(avg.x);
    const float sa = clamp(avg.y, 0.0, e1_avg);
    return f0 * sa + (e1_avg - sa) + spec_ms_factor(f0, rough) * (1.0 - e1_avg);
}
float3 eval_spec(float3 wo, float3 wi, float rough, float3 f0) {
    if (wo.z <= 0.0 || wi.z <= 0.0) return float3(0.0, 0.0, 0.0);
    const float a = opbr_alpha(rough);
    const float3 h = normalize(wo + wi);
    const float3 single = schlick_f(f0, dot(wo, h)) * (ggx_d(h, a) * ggx_g2(wo.z, wi.z, a) / (4.0 * wo.z * wi.z));
    const float e_avg = opbr_table1(kAvgE1, rough);
    const float ms = (1.0 - opbr_table(kTblE1, wo.z, rough)) * (1.0 - opbr_table(kTblE1, wi.z, rough)) /
                     max(kOpbrPi * (1.0 - e_avg), 1e-6);
    return single + spec_ms_factor(f0, rough) * ms;
}
// Sampling: VNDF reflection (the small multiple-scattering lobe is covered by the mixture's other lobes /
// the pdf below includes a cosine component so the estimator stays unbiased).
float pdf_spec(float3 wo, float3 wi, float rough) {
    if (wo.z <= 0.0 || wi.z <= 0.0) return 0.0;
    const float a = opbr_alpha(rough);
    const float3 h = normalize(wo + wi);
    const float p_vndf = ggx_vndf_pdf(wo, h, a) / max(4.0 * dot(wo, h), 1e-6);
    const float ms_w = 1.0 - opbr_table(kTblE1, wo.z, rough); // share of the cosine-sampled ms lobe
    return lerp(p_vndf, wi.z * kOpbrInvPi, ms_w);
}
float3 sample_spec(float3 wo, float rough, float3 u) {
    const float ms_w = 1.0 - opbr_table(kTblE1, wo.z, rough);
    if (u.z < ms_w) return sample_cosine(u.xy);
    const float3 h = ggx_sample_vndf(wo, opbr_alpha(rough), u.xy);
    return reflect(-wo, h);
}

// ---------------------------------------------------------------- diffuse + sheen
float3 sample_cosine(float2 u) {
    const float r = sqrt(u.x);
    const float phi = 2.0 * kOpbrPi * u.y;
    return float3(r * cos(phi), r * sin(phi), sqrt(max(0.0, 1.0 - u.x)));
}
float pdf_cosine(float3 wi) { return max(wi.z, 0.0) * kOpbrInvPi; }

// Charlie sheen (Estevez & Kulla 2017) with Ashikhmin visibility; roughness clamped to >= 0.3.
float sheen_rough(float r) { return max(r, 0.3); }
float sheen_raw(float3 wo, float3 wi, float r) {
    if (wo.z <= 0.0 || wi.z <= 0.0) return 0.0;
    const float sa = sheen_rough(r) * sheen_rough(r);
    const float3 h = normalize(wo + wi);
    const float sin_h = sqrt(saturate(1.0 - h.z * h.z));
    const float d = (2.0 + 1.0 / sa) * pow(max(sin_h, 1e-6), 1.0 / sa) / (2.0 * kOpbrPi);
    const float v = 1.0 / (4.0 * (wi.z + wo.z - wi.z * wo.z));
    return d * v;
}
// Normalised so the lobe never reflects more than the incident energy (the raw lobe exceeds 1 at grazing).
float sheen_albedo_raw(float mu, float r) { return opbr_table(kTblSheen, mu, sheen_rough(r)); }
float sheen_albedo(float mu, float r) { return min(sheen_albedo_raw(mu, r), 1.0); }
float eval_sheen(float3 wo, float3 wi, float r) {
    return sheen_raw(wo, wi, r) / max(1.0, sheen_albedo_raw(wo.z, r));
}

// ---------------------------------------------------------------- rough dielectric (glass)
// Walter et al. 2007 with VNDF sampling. wo must be in the upper hemisphere (caller flips for back faces
// and passes eta = n_inside / n_outside or its inverse).
float3 eval_glass(float3 wo, float3 wi, float rough, float eta, float3 tint) {
    const float a = opbr_alpha(rough);
    if (wi.z > 0.0) {
        const float3 h = normalize(wo + wi);
        const float f = fresnel_dielectric(dot(wo, h), eta);
        const float v = f * ggx_d(h, a) * ggx_g2(wo.z, wi.z, a) / (4.0 * wo.z * wi.z);
        return float3(v, v, v);
    }
    float3 h = normalize(wo + eta * wi);
    if (h.z < 0.0) h = -h;
    const float oh = dot(wo, h);
    const float ih = dot(wi, h);
    if (oh <= 0.0 || ih >= 0.0) return float3(0.0, 0.0, 0.0);
    const float f = fresnel_dielectric(oh, eta);
    const float denom = oh + eta * ih;
    // eta^2 * (Walter's radiance BTDF): energy-preserving form, see header.
    const float v = (1.0 - f) * ggx_d(h, a) * ggx_g2(wo.z, abs(wi.z), a) * abs(ih) * oh * eta * eta /
                    max(wo.z * abs(wi.z) * denom * denom, 1e-12);
    return tint * v;
}
float pdf_glass(float3 wo, float3 wi, float rough, float eta) {
    const float a = opbr_alpha(rough);
    if (wi.z > 0.0) {
        const float3 h = normalize(wo + wi);
        const float f = fresnel_dielectric(dot(wo, h), eta);
        return f * ggx_vndf_pdf(wo, h, a) / max(4.0 * dot(wo, h), 1e-6);
    }
    float3 h = normalize(wo + eta * wi);
    if (h.z < 0.0) h = -h;
    const float oh = dot(wo, h);
    const float ih = dot(wi, h);
    if (oh <= 0.0 || ih >= 0.0) return 0.0;
    const float f = fresnel_dielectric(oh, eta);
    const float denom = oh + eta * ih;
    return (1.0 - f) * ggx_vndf_pdf(wo, h, a) * eta * eta * abs(ih) / max(denom * denom, 1e-12);
}
// Returns (0, 0, 0) when the microfacet event is geometrically impossible (reflected direction below the
// surface or refracted direction above it): such samples carry no energy and must not be scored as the
// other event.
float3 sample_glass(float3 wo, float rough, float eta, float3 u) {
    const float3 h = ggx_sample_vndf(wo, opbr_alpha(rough), u.xy);
    const float oh = dot(wo, h);
    const float f = fresnel_dielectric(oh, eta);
    if (u.z < f) {
        const float3 r = reflect(-wo, h);
        return r.z > 0.0 ? r : float3(0.0, 0.0, 0.0);
    }
    const float3 t = refract(-wo, h, 1.0 / eta);
    return t.z < 0.0 ? t : float3(0.0, 0.0, 0.0);
}

// ---------------------------------------------------------------- layered OpenPBR surface
struct OpbrLobes {
    // albedo-scaling factors at wo
    float fuzz_w; float fuzz_e;
    float coat_w; float coat_e;
    float3 below;          // energy reaching the base through fuzz and coat (incl. coat tint)
    float3 f0_d;           // dielectric specular F0
    float3 es_o;           // dielectric specular albedo at wo
    float3 es_avg;
    float3 f0_m;           // metal F0
    float metal; float trans;
    float eta;             // glass eta for this side
    float glass_comp;      // 1 / albedo of the single-scattering glass lobe (multiple-scattering compensation)
    float spec_w;          // specular_weight (scales the whole dielectric specular lobe)
    bool flipped;          // wo was below the surface (glass back face)
};

float opbr_lum(float3 c) { return dot(c, float3(0.2126, 0.7152, 0.0722)); }

OpbrLobes opbr_setup(OpenPBRParams p, inout float3 wo) {
    OpbrLobes l;
    l.flipped = wo.z < 0.0;
    if (l.flipped) wo.z = -wo.z;
    const float mu = max(wo.z, 1e-4);
    l.fuzz_w = l.flipped ? 0.0 : saturate(p.fuzz_weight);
    l.coat_w = l.flipped ? 0.0 : saturate(p.coat_weight);
    l.fuzz_e = sheen_albedo(mu, p.fuzz_roughness);
    l.coat_e = spec_albedo(dielectric_f0(p.coat_ior).xxx, mu, p.coat_roughness).x;
    const float k_fuzz = 1.0 - l.fuzz_w * l.fuzz_e;
    const float k_coat = 1.0 - l.coat_w * l.coat_e;
    l.below = k_fuzz * k_coat * lerp(float3(1.0, 1.0, 1.0), p.coat_color, l.coat_w);
    l.spec_w = saturate(p.specular_weight);
    l.f0_d = saturate(dielectric_f0(p.specular_ior) * p.specular_color);
    l.es_o = l.spec_w * spec_albedo(l.f0_d, mu, p.specular_roughness);
    l.es_avg = l.spec_w * spec_albedo_avg(l.f0_d, p.specular_roughness);
    l.f0_m = saturate(p.base_weight * p.base_color);
    l.metal = l.flipped ? 0.0 : saturate(p.base_metalness);
    l.trans = l.flipped ? 1.0 : saturate(p.transmission_weight);
    l.eta = l.flipped ? 1.0 / max(p.specular_ior, 1.0001) : max(p.specular_ior, 1.0001);
    l.glass_comp = (l.trans > 0.0 && l.metal < 1.0)
        ? 1.0 / max(glass_albedo(mu, p.specular_roughness, max(p.specular_ior, 1.0001), l.flipped), 0.05)
        : 1.0;
    return l;
}

// f(wo, wi) for wo, wi in the local frame (wi may be below the surface for transmission).
float3 openpbr_eval(OpenPBRParams p, float3 wo_in, float3 wi_in) {
    float3 wo = wo_in;
    const OpbrLobes l = opbr_setup(p, wo);
    float3 wi = wi_in;
    if (l.flipped) wi.z = -wi.z;

    float3 f = float3(0.0, 0.0, 0.0);
    if (l.fuzz_w > 0.0) f += l.fuzz_w * p.fuzz_color * eval_sheen(wo, wi, p.fuzz_roughness);
    // The coat lies under the fuzz, so it only receives what the fuzz did not reflect.
    if (l.coat_w > 0.0) f += (1.0 - l.fuzz_w * l.fuzz_e) * l.coat_w * eval_spec(wo, wi, p.coat_roughness, dielectric_f0(p.coat_ior).xxx);

    float3 base = float3(0.0, 0.0, 0.0);
    if (l.metal > 0.0) base += l.metal * saturate(p.specular_weight) * eval_spec(wo, wi, p.specular_roughness, l.f0_m);
    const float diel = 1.0 - l.metal;
    if (diel > 0.0) {
        if (l.trans > 0.0) base += diel * l.trans * l.glass_comp * eval_glass(wo, wi, p.specular_roughness, l.eta, p.transmission_color);
        const float opaque = diel * (1.0 - l.trans);
        if (opaque > 0.0 && wi.z > 0.0) {
            base += opaque * l.spec_w * eval_spec(wo, wi, p.specular_roughness, l.f0_d);
            // Diffuse under the specular layer, reciprocal albedo scaling: white furnace exact.
            const float3 es_i = l.spec_w * spec_albedo(l.f0_d, wi.z, p.specular_roughness);
            base += opaque * (p.base_weight * p.base_color * kOpbrInvPi) * (1.0 - l.es_o) * (1.0 - es_i) /
                    max(1.0 - l.es_avg, float3(1e-4, 1e-4, 1e-4));
        }
    }
    return f + l.below * base;
}

// Lobe selection probabilities at wo (proportional to each lobe's directional albedo).
struct OpbrPick { float fuzz; float coat; float metal; float glass; float spec; float diffuse; };

OpbrPick opbr_pick(OpenPBRParams p, OpbrLobes l) {
    OpbrPick k;
    const float below = opbr_lum(l.below);
    k.fuzz = l.fuzz_w * l.fuzz_e * opbr_lum(p.fuzz_color);
    k.coat = (1.0 - l.fuzz_w * l.fuzz_e) * l.coat_w * l.coat_e;
    k.metal = below * l.metal * saturate(p.specular_weight) * max(opbr_lum(l.f0_m), 0.02);
    const float diel = below * (1.0 - l.metal);
    k.glass = diel * l.trans * max(opbr_lum(p.transmission_color), 0.02);
    const float opaque = diel * (1.0 - l.trans);
    k.spec = opaque * opbr_lum(l.es_o);
    k.diffuse = opaque * opbr_lum(p.base_weight * p.base_color * (1.0 - l.es_o));
    const float sum = k.fuzz + k.coat + k.metal + k.glass + k.spec + k.diffuse;
    if (sum <= 1e-8) {
        k.diffuse = 1.0; // black material: any valid direction, f = 0 anyway
        return k;
    }
    k.fuzz /= sum; k.coat /= sum; k.metal /= sum; k.glass /= sum; k.spec /= sum; k.diffuse /= sum;
    return k;
}

float openpbr_pdf(OpenPBRParams p, float3 wo_in, float3 wi_in) {
    float3 wo = wo_in;
    const OpbrLobes l = opbr_setup(p, wo);
    float3 wi = wi_in;
    if (l.flipped) wi.z = -wi.z;
    const OpbrPick k = opbr_pick(p, l);
    float pdf = 0.0;
    if (wi.z > 0.0) {
        pdf += (k.fuzz + k.diffuse) * pdf_cosine(wi);
        pdf += k.coat * pdf_spec(wo, wi, p.coat_roughness);
        pdf += (k.metal + k.spec) * pdf_spec(wo, wi, p.specular_roughness);
    }
    pdf += k.glass * pdf_glass(wo, wi, p.specular_roughness, l.eta);
    return pdf;
}

struct OpbrSample {
    float3 wi;      // local frame
    float3 weight;  // f * |cos| / pdf
    float pdf;
    bool valid;
    bool is_specular; // true for coat / metal / specular / glass lobes, false for diffuse / fuzz
};

// u: 4 uniform random numbers.
OpbrSample openpbr_sample(OpenPBRParams p, float3 wo_in, float4 u) {
    OpbrSample s;
    s.valid = false;
    s.is_specular = false;
    s.pdf = 0.0;
    s.weight = float3(0.0, 0.0, 0.0);
    float3 wo = wo_in;
    const OpbrLobes l = opbr_setup(p, wo);
    const OpbrPick k = opbr_pick(p, l);
    float x = u.w;
    float3 wi;
    if (x < k.fuzz + k.diffuse) {
        wi = sample_cosine(u.xy);
        s.is_specular = false;
    } else if ((x -= k.fuzz + k.diffuse) < k.coat) {
        wi = sample_spec(wo, p.coat_roughness, u.xyz);
        s.is_specular = true;
    } else if ((x -= k.coat) < k.metal + k.spec) {
        wi = sample_spec(wo, p.specular_roughness, u.xyz);
        s.is_specular = true;
    } else {
        wi = sample_glass(wo, p.specular_roughness, l.eta, u.xyz);
        s.is_specular = true;
        if (wi.z == 0.0) return s; // impossible microfacet event: zero contribution
    }
    if (l.flipped) wi.z = -wi.z;
    s.wi = wi;
    s.pdf = openpbr_pdf(p, wo_in, wi);
    if (!(s.pdf > 1e-8)) return s;
    s.weight = openpbr_eval(p, wo_in, wi) * abs(wi.z) / s.pdf;
    s.valid = all(s.weight == s.weight); // rejects NaN
    return s;
}
