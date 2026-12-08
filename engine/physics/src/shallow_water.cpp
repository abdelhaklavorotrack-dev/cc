#include "nova/physics/shallow_water.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

// Implementation notes
//  * The public state (h_, hu_, hv_) is f32. The integrator keeps an f64 shadow of it (padded by two
//    ghost layers) inside scratch_, so conservation and the lake-at-rest balance hold to f64
//    round-off instead of f32 round-off. The shadow is re-seeded from the public arrays whenever
//    they differ from what was last published (reset, recenter, external edits).
//  * All per-step work arrays also live in scratch_ (sized once, no per-step allocation).
//  * Boundary accounting: every volume change that is not a cell-to-cell flux (edge fluxes, sponge
//    relaxation, round-off clamping) is added to stats_.boundary_inflow.

namespace nova::physics {
namespace {

constexpr i64 kGhost = 2;
constexpr f64 kBreakDelta2 = 1.44;     // Kennedy 2000: nu = B * delta^2 * h * dEta/dt, delta = 1.2
constexpr f64 kViscCfl = 0.2;          // nu * dt / dx^2 cap
constexpr f64 kMinBreakDepth = 0.01;   // m, no breaking in shallower water (wet/dry flicker)
constexpr f64 kSpongeStrength = 3.0;   // sponge rate = strength * ramp^2 * sqrt(g h) / sponge length
constexpr f64 kSqrt2 = 1.4142135623730951;

// ---- f64 views over the f32 scratch storage ---------------------------------------------------
struct Ref {
    f32* p;
    operator f64() const noexcept {
        f64 v;
        std::memcpy(&v, p, sizeof(f64));
        return v;
    }
    Ref(f32* q) noexcept : p(q) {}
    Ref(const Ref&) noexcept = default;
    Ref& operator=(f64 v) noexcept {
        std::memcpy(p, &v, sizeof(f64));
        return *this;
    }
    Ref& operator=(const Ref& o) noexcept { return *this = static_cast<f64>(o); }
    Ref& operator+=(f64 v) noexcept { return *this = static_cast<f64>(*this) + v; }
    Ref& operator-=(f64 v) noexcept { return *this = static_cast<f64>(*this) - v; }
    Ref& operator*=(f64 v) noexcept { return *this = static_cast<f64>(*this) * v; }
};

struct Arr {
    f32* p = nullptr;
    Ref operator[](usize i) const noexcept { return Ref(p + 2 * i); }
};

struct Work {
    usize nx = 0, nz = 0, sx = 0, np = 0, nc = 0, nfx = 0, nfz = 0;
    f32 *pub_h = nullptr, *pub_mx = nullptr, *pub_mz = nullptr, *foam_tmp = nullptr;
    Arr H, MX, MZ, BB, U, V, H1, MX1, MZ1, L0h, L0x, L0z, Th, Tx, Tz, NU, theta;
    Arr Fx[5], Fz[5]; // mass, normal momentum, tangential momentum, left correction, right correction
    Arr RA[8], RB[8]; // reconstruction rows for the z sweep
};

struct Ctx {
    const ShallowWaterConfig& cfg;
    f64 g, dx, dry, eps4, sea;
    i64 nx, nz, sx;
    Work w;
};

inline f64 minmod(f64 a, f64 b) noexcept {
    if (a * b <= 0.0) return 0.0;
    return std::abs(a) < std::abs(b) ? a : b;
}

// Carves the work arrays out of s; returns true when the storage was (re)created.
bool carve(std::vector<f32>& s, usize nx, usize nz, Work& w) {
    w.nx = nx;
    w.nz = nz;
    w.sx = nx + 2 * kGhost;
    w.np = w.sx * (nz + 2 * kGhost);
    w.nc = nx * nz;
    w.nfx = (nx + 1) * nz;
    w.nfz = nx * (nz + 1);
    const usize rowlen = nx + 4;
    const usize f64_count = 9 * w.np + 8 * w.nc + 5 * w.nfx + 5 * w.nfz + 16 * rowlen;
    const usize total = 4 * w.nc + 2 * f64_count;
    bool fresh = false;
    if (s.size() != total) {
        s.assign(total, 0.0f);
        fresh = true;
    }
    f32* q = s.data();
    w.pub_h = q;
    w.pub_mx = q + w.nc;
    w.pub_mz = q + 2 * w.nc;
    w.foam_tmp = q + 3 * w.nc;
    q += 4 * w.nc;
    auto take = [&](usize n) {
        Arr a{q};
        q += 2 * n;
        return a;
    };
    w.H = take(w.np); w.MX = take(w.np); w.MZ = take(w.np); w.BB = take(w.np);
    w.U = take(w.np); w.V = take(w.np);
    w.H1 = take(w.np); w.MX1 = take(w.np); w.MZ1 = take(w.np);
    w.L0h = take(w.nc); w.L0x = take(w.nc); w.L0z = take(w.nc);
    w.Th = take(w.nc); w.Tx = take(w.nc); w.Tz = take(w.nc);
    w.NU = take(w.nc); w.theta = take(w.nc);
    for (auto& a : w.Fx) a = take(w.nfx);
    for (auto& a : w.Fz) a = take(w.nfz);
    for (auto& a : w.RA) a = take(rowlen);
    for (auto& a : w.RB) a = take(rowlen);
    if (fresh) {
        const f32 nan = std::numeric_limits<f32>::quiet_NaN();
        std::fill(w.pub_h, w.pub_h + 3 * w.nc, nan); // forces a seed from the public arrays
    }
    return fresh;
}

inline usize pidx(const Ctx& c, i64 i, i64 k) noexcept { return static_cast<usize>((k + kGhost) * c.sx + i + kGhost); }

// Effective bed B = b + p, ghost layers included (copy for open edges, mirror for walls).
void fill_bed_ghosts(const Ctx& c) {
    const Arr BB = c.w.BB;
    auto ghost = [&](ShallowWaterBoundary t, usize dst, usize edge, usize mirror) {
        BB[dst] = (t == ShallowWaterBoundary::Wall) ? static_cast<f64>(BB[mirror]) : static_cast<f64>(BB[edge]);
    };
    for (i64 k = 0; k < c.nz; ++k)
        for (i64 j = 1; j <= kGhost; ++j) {
            ghost(c.cfg.west, pidx(c, -j, k), pidx(c, 0, k), pidx(c, std::min(j - 1, c.nx - 1), k));
            ghost(c.cfg.east, pidx(c, c.nx - 1 + j, k), pidx(c, c.nx - 1, k), pidx(c, std::max(c.nx - j, i64{0}), k));
        }
    for (i64 i = -kGhost; i < c.nx + kGhost; ++i)
        for (i64 j = 1; j <= kGhost; ++j) {
            ghost(c.cfg.south, pidx(c, i, -j), pidx(c, i, 0), pidx(c, i, std::min(j - 1, c.nz - 1)));
            ghost(c.cfg.north, pidx(c, i, c.nz - 1 + j), pidx(c, i, c.nz - 1), pidx(c, i, std::max(c.nz - j, i64{0})));
        }
}

// Inflow ghosts: surface elevation from config.inflow, velocity from the linear shallow-water
// progressive-wave relation u = eta' sqrt(g / h0) directed into the domain (eta' = eta - sea_level).
void fill_ghosts(const Ctx& c, Arr H, Arr MX, Arr MZ, f64 t) {
    auto ghost = [&](ShallowWaterBoundary type, bool xdir, f64 into, usize dst, usize edge, usize mirror, f64 wx, f64 wz) {
        switch (type) {
        case ShallowWaterBoundary::Wall:
            H[dst] = H[mirror];
            if (xdir) {
                MX[dst] = -static_cast<f64>(MX[mirror]);
                MZ[dst] = MZ[mirror];
            } else {
                MX[dst] = MX[mirror];
                MZ[dst] = -static_cast<f64>(MZ[mirror]);
            }
            break;
        case ShallowWaterBoundary::Absorbing:
            H[dst] = H[edge];
            MX[dst] = MX[edge];
            MZ[dst] = MZ[edge];
            break;
        case ShallowWaterBoundary::Inflow: {
            const f64 eta = c.cfg.inflow ? static_cast<f64>(c.cfg.inflow(static_cast<f32>(wx), static_cast<f32>(wz), t)) : c.sea;
            const f64 B = c.w.BB[dst];
            const f64 hg = std::max(0.0, eta - B);
            const f64 h0 = std::max(0.0, c.sea - B);
            f64 un = (h0 >= c.dry && hg >= c.dry) ? (eta - c.sea) * std::sqrt(c.g / h0) : 0.0;
            un *= into;
            H[dst] = hg;
            MX[dst] = xdir ? hg * un : 0.0;
            MZ[dst] = xdir ? 0.0 : hg * un;
            break;
        }
        }
    };
    const f64 ox = c.cfg.origin.x, oz = c.cfg.origin.y;
    for (i64 k = 0; k < c.nz; ++k) {
        const f64 wz = oz + (static_cast<f64>(k) + 0.5) * c.dx;
        for (i64 j = 1; j <= kGhost; ++j) {
            ghost(c.cfg.west, true, 1.0, pidx(c, -j, k), pidx(c, 0, k), pidx(c, std::min(j - 1, c.nx - 1), k),
                  ox + (0.5 - static_cast<f64>(j)) * c.dx, wz);
            ghost(c.cfg.east, true, -1.0, pidx(c, c.nx - 1 + j, k), pidx(c, c.nx - 1, k),
                  pidx(c, std::max(c.nx - j, i64{0}), k), ox + (static_cast<f64>(c.nx - 1 + j) + 0.5) * c.dx, wz);
        }
    }
    for (i64 i = -kGhost; i < c.nx + kGhost; ++i) {
        const f64 wx = ox + (static_cast<f64>(i) + 0.5) * c.dx;
        for (i64 j = 1; j <= kGhost; ++j) {
            ghost(c.cfg.south, false, 1.0, pidx(c, i, -j), pidx(c, i, 0), pidx(c, i, std::min(j - 1, c.nz - 1)), wx,
                  oz + (0.5 - static_cast<f64>(j)) * c.dx);
            ghost(c.cfg.north, false, -1.0, pidx(c, i, c.nz - 1 + j), pidx(c, i, c.nz - 1),
                  pidx(c, i, std::max(c.nz - j, i64{0})), wx, oz + (static_cast<f64>(c.nz - 1 + j) + 0.5) * c.dx);
        }
    }
}

// Desingularised velocities (Kurganov & Petrova 2007); returns max(|u| + sqrt(g h)) over real wet cells.
f64 compute_velocity(const Ctx& c, Arr H, Arr MX, Arr MZ) {
    f64 smax = 0.0;
    for (i64 kk = 0; kk < c.nz + 2 * kGhost; ++kk) {
        const bool rowreal = kk >= kGhost && kk < c.nz + kGhost;
        for (i64 ii = 0; ii < c.nx + 2 * kGhost; ++ii) {
            const usize idx = static_cast<usize>(kk * c.sx + ii);
            const f64 h = H[idx];
            if (h < c.dry) {
                c.w.U[idx] = 0.0;
                c.w.V[idx] = 0.0;
                continue;
            }
            const f64 h2 = h * h, h4 = h2 * h2;
            const f64 f = kSqrt2 * h / std::sqrt(h4 + std::max(h4, c.eps4));
            const f64 u = static_cast<f64>(MX[idx]) * f, v = static_cast<f64>(MZ[idx]) * f;
            c.w.U[idx] = u;
            c.w.V[idx] = v;
            if (rowreal && ii >= kGhost && ii < c.nx + kGhost)
                smax = std::max(smax, std::sqrt(u * u + v * v) + std::sqrt(c.g * h));
        }
    }
    return smax;
}

struct Rec {
    f64 wl, wh, Bl, Bh, nl, nh, tl, th; // lo/hi face values of w = h + B, B, normal and tangential velocity
};

// MUSCL-minmod reconstruction of (w, B, u) inside one cell. Falls back to first order in (nearly)
// dry cells and wherever a face depth would become negative; this keeps the scheme well balanced.
inline Rec reconstruct(const Ctx& c, Arr H, Arr Un, Arr Ut, usize cm, usize cc, usize cp) {
    const Arr BB = c.w.BB;
    const f64 hc = H[cc], Bc = BB[cc], wc = hc + Bc, nc_ = Un[cc], tc = Ut[cc];
    Rec r{wc, wc, Bc, Bc, nc_, nc_, tc, tc};
    if (hc < 10.0 * c.dry) return r;
    const f64 Bm = BB[cm], Bp = BB[cp];
    const f64 sw = minmod(wc - (static_cast<f64>(H[cm]) + Bm), (static_cast<f64>(H[cp]) + Bp) - wc);
    const f64 sB = minmod(Bc - Bm, Bp - Bc);
    const f64 dh = 0.5 * (sw - sB);
    if (hc - dh < 0.0 || hc + dh < 0.0) return r;
    const f64 sn = minmod(nc_ - static_cast<f64>(Un[cm]), static_cast<f64>(Un[cp]) - nc_);
    const f64 st = minmod(tc - static_cast<f64>(Ut[cm]), static_cast<f64>(Ut[cp]) - tc);
    r.wl = wc - 0.5 * sw; r.wh = wc + 0.5 * sw;
    r.Bl = Bc - 0.5 * sB; r.Bh = Bc + 0.5 * sB;
    r.nl = nc_ - 0.5 * sn; r.nh = nc_ + 0.5 * sn;
    r.tl = tc - 0.5 * st; r.th = tc + 0.5 * st;
    return r;
}

struct FaceFlux {
    f64 m, n, t, cl, cr;
};

// HLL flux on hydrostatically reconstructed states (Audusse 2004). cl / cr are the one-sided
// pressure corrections g/2 (h^2 - h*^2) that make the left / right cell balance exactly.
inline FaceFlux riemann(const Ctx& c, const Rec& L, const Rec& R) {
    const f64 g = c.g;
    const f64 Bs = std::max(L.Bh, R.Bl);
    const f64 hLu = L.wh - L.Bh, hRu = R.wl - R.Bl;
    const f64 hL = std::max(0.0, L.wh - Bs), hR = std::max(0.0, R.wl - Bs);
    FaceFlux f{0.0, 0.0, 0.0, 0.5 * g * (hLu * hLu - hL * hL), 0.5 * g * (hRu * hRu - hR * hR)};
    constexpr f64 tiny = 1e-12;
    const bool wetL = hL > tiny, wetR = hR > tiny;
    if (!wetL && !wetR) return f;
    const f64 uL = wetL ? L.nh : 0.0, uR = wetR ? R.nl : 0.0;
    const f64 vL = wetL ? L.th : 0.0, vR = wetR ? R.tl : 0.0;
    const f64 cL = std::sqrt(g * hL), cR = std::sqrt(g * hR);
    f64 sL, sR;
    if (!wetL) {
        sL = uR - 2.0 * cR;
        sR = uR + cR;
    } else if (!wetR) {
        sL = uL - cL;
        sR = uL + 2.0 * cL;
    } else {
        const f64 us = 0.5 * (uL + uR) + cL - cR;
        const f64 cs = 0.5 * (cL + cR) + 0.25 * (uL - uR);
        sL = std::min(uL - cL, us - cs);
        sR = std::max(uR + cR, us + cs);
    }
    const f64 qL = hL * uL, qR = hR * uR;
    const f64 FLm = qL, FLn = qL * uL + 0.5 * g * hL * hL, FLt = qL * vL;
    const f64 FRm = qR, FRn = qR * uR + 0.5 * g * hR * hR, FRt = qR * vR;
    if (sL >= 0.0) {
        f.m = FLm; f.n = FLn; f.t = FLt;
    } else if (sR <= 0.0) {
        f.m = FRm; f.n = FRn; f.t = FRt;
    } else {
        const f64 inv = 1.0 / (sR - sL), k = sL * sR;
        f.m = (sR * FLm - sL * FRm + k * (hR - hL)) * inv;
        f.n = (sR * FLn - sL * FRn + k * (qR - qL)) * inv;
        f.t = (sR * FLt - sL * FRt + k * (hR * vR - hL * vL)) * inv;
    }
    return f;
}

void store_face(const Arr* F, usize idx, const FaceFlux& f) {
    F[0][idx] = f.m; F[1][idx] = f.n; F[2][idx] = f.t; F[3][idx] = f.cl; F[4][idx] = f.cr;
}

// Spatial operator L(U): Oh, Ox, Oz receive the cell tendencies. Outgoing mass fluxes are limited
// per donor cell so h cannot go negative (positivity), identically for both neighbours (conservation).
// tally += wt * dt * (volume entering through the domain edges).
void tendency(const Ctx& c, Arr H, Arr Oh, Arr Ox, Arr Oz, f64 dt, f64 wt, f64& tally) {
    const Work& w = c.w;
    const i64 nx = c.nx, nz = c.nz;
    const f64 inv_dx = 1.0 / c.dx, g = c.g;
    const bool wallW = c.cfg.west == ShallowWaterBoundary::Wall, wallE = c.cfg.east == ShallowWaterBoundary::Wall;
    const bool wallS = c.cfg.south == ShallowWaterBoundary::Wall, wallN = c.cfg.north == ShallowWaterBoundary::Wall;

    // x sweep
    for (i64 k = 0; k < nz; ++k) {
        Rec prev{};
        for (i64 i = -1; i <= nx; ++i) {
            const usize cc = pidx(c, i, k);
            const Rec r = reconstruct(c, H, w.U, w.V, cc - 1, cc, cc + 1);
            if (i >= 0 && i < nx) {
                const f64 hl = r.wl - r.Bl, hh = r.wh - r.Bh;
                Ox[static_cast<usize>(k * nx + i)] = -g * 0.5 * (hl + hh) * (r.Bh - r.Bl) * inv_dx;
            }
            if (i >= 0) {
                FaceFlux f = riemann(c, prev, r);
                if ((i == 0 && wallW) || (i == nx && wallE)) f.m = f.t = 0.0;
                store_face(w.Fx, static_cast<usize>(k * (nx + 1) + i), f);
            }
            prev = r;
        }
    }
    // z sweep (row buffers hold the reconstruction of the previous / current cell row)
    const Arr* prow = w.RA;
    const Arr* crow = w.RB;
    for (i64 k = -1; k <= nz; ++k) {
        for (i64 i = 0; i < nx; ++i) {
            const usize cc = pidx(c, i, k);
            const Rec r = reconstruct(c, H, w.V, w.U, cc - static_cast<usize>(c.sx), cc, cc + static_cast<usize>(c.sx));
            const usize bi = static_cast<usize>(i);
            crow[0][bi] = r.wl; crow[1][bi] = r.wh; crow[2][bi] = r.Bl; crow[3][bi] = r.Bh;
            crow[4][bi] = r.nl; crow[5][bi] = r.nh; crow[6][bi] = r.tl; crow[7][bi] = r.th;
            if (k >= 0 && k < nz) {
                const f64 hl = r.wl - r.Bl, hh = r.wh - r.Bh;
                Oz[static_cast<usize>(k * nx + i)] = -g * 0.5 * (hl + hh) * (r.Bh - r.Bl) * inv_dx;
            }
        }
        if (k >= 0) {
            for (i64 i = 0; i < nx; ++i) {
                const usize bi = static_cast<usize>(i);
                const Rec a{prow[0][bi], prow[1][bi], prow[2][bi], prow[3][bi], prow[4][bi], prow[5][bi], prow[6][bi], prow[7][bi]};
                const Rec b{crow[0][bi], crow[1][bi], crow[2][bi], crow[3][bi], crow[4][bi], crow[5][bi], crow[6][bi], crow[7][bi]};
                FaceFlux f = riemann(c, a, b);
                if ((k == 0 && wallS) || (k == nz && wallN)) f.m = f.t = 0.0;
                store_face(w.Fz, static_cast<usize>(k * nx + i), f);
            }
        }
        std::swap(prow, crow);
    }

    // positivity: per-donor limiter factor
    const Arr th = w.theta;
    for (i64 k = 0; k < nz; ++k)
        for (i64 i = 0; i < nx; ++i) {
            const usize fl = static_cast<usize>(k * (nx + 1) + i), fz = static_cast<usize>(k * nx + i);
            const f64 out = std::max(0.0, -static_cast<f64>(w.Fx[0][fl])) + std::max(0.0, static_cast<f64>(w.Fx[0][fl + 1])) +
                            std::max(0.0, -static_cast<f64>(w.Fz[0][fz])) + std::max(0.0, static_cast<f64>(w.Fz[0][fz + static_cast<usize>(nx)]));
            const f64 hc = std::max(0.0, static_cast<f64>(H[pidx(c, i, k)]));
            th[fz] = out > 0.0 ? std::min(1.0, hc * c.dx / (dt * out)) : 1.0;
        }
    for (i64 k = 0; k < nz; ++k)
        for (i64 i = 0; i <= nx; ++i) {
            const usize f = static_cast<usize>(k * (nx + 1) + i);
            const f64 m = w.Fx[0][f];
            const f64 tL = i >= 1 ? static_cast<f64>(th[static_cast<usize>(k * nx + i - 1)]) : 1.0;
            const f64 tR = i < nx ? static_cast<f64>(th[static_cast<usize>(k * nx + i)]) : 1.0;
            const f64 s = m > 0.0 ? tL : (m < 0.0 ? tR : 1.0);
            w.Fx[0][f] = m * s; w.Fx[1][f] *= s; w.Fx[2][f] *= s;
            if (i == 0) tally += wt * dt * c.dx * m * s;
            if (i == nx) tally -= wt * dt * c.dx * m * s;
        }
    for (i64 k = 0; k <= nz; ++k)
        for (i64 i = 0; i < nx; ++i) {
            const usize f = static_cast<usize>(k * nx + i);
            const f64 m = w.Fz[0][f];
            const f64 tL = k >= 1 ? static_cast<f64>(th[f - static_cast<usize>(nx)]) : 1.0;
            const f64 tR = k < nz ? static_cast<f64>(th[f]) : 1.0;
            const f64 s = m > 0.0 ? tL : (m < 0.0 ? tR : 1.0);
            w.Fz[0][f] = m * s; w.Fz[1][f] *= s; w.Fz[2][f] *= s;
            if (k == 0) tally += wt * dt * c.dx * m * s;
            if (k == nz) tally -= wt * dt * c.dx * m * s;
        }

    for (i64 k = 0; k < nz; ++k)
        for (i64 i = 0; i < nx; ++i) {
            const usize cl = static_cast<usize>(k * nx + i);
            const usize fl = static_cast<usize>(k * (nx + 1) + i), fr = fl + 1;
            const usize zl = cl, zh = cl + static_cast<usize>(nx);
            Oh[cl] = -((static_cast<f64>(w.Fx[0][fr]) - static_cast<f64>(w.Fx[0][fl])) +
                       (static_cast<f64>(w.Fz[0][zh]) - static_cast<f64>(w.Fz[0][zl]))) * inv_dx;
            Ox[cl] += -((static_cast<f64>(w.Fx[1][fr]) + static_cast<f64>(w.Fx[3][fr])) - (static_cast<f64>(w.Fx[1][fl]) + static_cast<f64>(w.Fx[4][fl])) +
                        (static_cast<f64>(w.Fz[2][zh]) - static_cast<f64>(w.Fz[2][zl]))) * inv_dx;
            Oz[cl] += -((static_cast<f64>(w.Fz[1][zh]) + static_cast<f64>(w.Fz[3][zh])) - (static_cast<f64>(w.Fz[1][zl]) + static_cast<f64>(w.Fz[4][zl])) +
                        (static_cast<f64>(w.Fx[2][fr]) - static_cast<f64>(w.Fx[2][fl]))) * inv_dx;
        }
}

// Bilinear sample of a row-major f32 field at cell-centre index coordinates (clamped).
inline f32 bilerp(const std::vector<f32>& a, u32 nx, u32 nz, f32 fx, f32 fz) noexcept {
    fx = std::clamp(fx, 0.0f, static_cast<f32>(nx - 1));
    fz = std::clamp(fz, 0.0f, static_cast<f32>(nz - 1));
    const u32 i0 = std::min(static_cast<u32>(fx), nx - 1), k0 = std::min(static_cast<u32>(fz), nz - 1);
    const u32 i1 = std::min(i0 + 1, nx - 1), k1 = std::min(k0 + 1, nz - 1);
    const f32 tx = fx - static_cast<f32>(i0), tz = fz - static_cast<f32>(k0);
    const f32 a0 = a[k0 * nx + i0] * (1 - tx) + a[k0 * nx + i1] * tx;
    const f32 a1 = a[k1 * nx + i0] * (1 - tx) + a[k1 * nx + i1] * tx;
    return a0 * (1 - tz) + a1 * tz;
}

} // namespace

// ---- construction / setup ---------------------------------------------------------------------
ShallowWaterSim::ShallowWaterSim(const ShallowWaterConfig& config) : config_(config) {
    config_.nx = std::max(config_.nx, 2u);
    config_.nz = std::max(config_.nz, 2u);
    config_.max_substeps = std::max(config_.max_substeps, 1u);
    const usize n = static_cast<usize>(config_.nx) * config_.nz;
    for (auto* v : {&h_, &hu_, &hv_, &b_, &p_, &foam_, &breaking_, &eta_prev_, &deta_dt_}) v->assign(n, 0.0f);
    is_breaking_.assign(n, 0);
    reset_to_rest();
}

void ShallowWaterSim::set_bathymetry(BathymetryFn fn) {
    bathymetry_fn_ = std::move(fn);
    const f32 dx = config_.cell_size;
    for (u32 k = 0; k < config_.nz; ++k)
        for (u32 i = 0; i < config_.nx; ++i) {
            const f32 x = config_.origin.x + (static_cast<f32>(i) + 0.5f) * dx;
            const f32 z = config_.origin.y + (static_cast<f32>(k) + 0.5f) * dx;
            b_[k * config_.nx + i] = bathymetry_fn_ ? bathymetry_fn_(x, z) : 0.0f;
        }
}

void ShallowWaterSim::reset_to_rest() {
    const usize n = h_.size();
    for (usize c = 0; c < n; ++c) {
        h_[c] = std::max(0.0f, config_.sea_level - b_[c] - p_[c]);
        hu_[c] = hv_[c] = foam_[c] = breaking_[c] = deta_dt_[c] = 0.0f;
        is_breaking_[c] = 0;
        eta_prev_[c] = h_[c] + b_[c];
    }
    stats_ = ShallowWaterStats{};
}

void ShallowWaterSim::clear_pressure() noexcept { std::fill(p_.begin(), p_.end(), 0.0f); }

void ShallowWaterSim::add_pressure(u32 i, u32 k, f32 head_m) noexcept {
    if (i < config_.nx && k < config_.nz) p_[k * config_.nx + i] += head_m;
}

void ShallowWaterSim::add_foam(u32 i, u32 k, f32 amount) noexcept {
    if (i < config_.nx && k < config_.nz) foam_[k * config_.nx + i] = std::max(0.0f, foam_[k * config_.nx + i] + amount);
}

void ShallowWaterSim::add_volume_momentum(u32 i, u32 k, f32 d_depth, f32 d_hu, f32 d_hv) noexcept {
    if (i >= config_.nx || k >= config_.nz) return;
    const usize idx = static_cast<usize>(k) * config_.nx + i;
    h_[idx] = std::max(0.0f, h_[idx] + d_depth);
    hu_[idx] += d_hu;
    hv_[idx] += d_hv;
}

// ---- time stepping ----------------------------------------------------------------------------
void ShallowWaterSim::step(f32 dt_in) {
    if (!(dt_in > 0.0f)) return;
    const i64 nx = config_.nx, nz = config_.nz;
    Ctx c{config_, config_.gravity, config_.cell_size, config_.dry_threshold, 0.0, config_.sea_level, nx, nz, nx + 2 * kGhost, {}};
    c.eps4 = std::pow(c.dry, 4.0);
    carve(scratch_, static_cast<usize>(nx), static_cast<usize>(nz), c.w);
    const Work& w = c.w;
    const f64 g = c.g, dx = c.dx, dx2 = dx * dx, dry = c.dry;
    const usize ncell = static_cast<usize>(nx * nz);

    // seed / resync the f64 shadow, bed and pressure
    for (i64 k = 0; k < nz; ++k)
        for (i64 i = 0; i < nx; ++i) {
            const usize r = static_cast<usize>(k * nx + i), p = pidx(c, i, k);
            if (h_[r] != w.pub_h[r]) w.H[p] = h_[r];
            if (hu_[r] != w.pub_mx[r]) w.MX[p] = hu_[r];
            if (hv_[r] != w.pub_mz[r]) w.MZ[p] = hv_[r];
            w.BB[p] = static_cast<f64>(b_[r]) + static_cast<f64>(p_[r]);
        }
    fill_bed_ghosts(c);

    // breaking state from the previous step's surface rate (hysteresis), eddy viscosity coefficients
    bool any_visc = false;
    for (usize r = 0; r < ncell; ++r) {
        const i64 i = static_cast<i64>(r) % nx, k = static_cast<i64>(r) / nx;
        const f64 h = w.H[pidx(c, i, k)];
        f64 nu = 0.0, level = 0.0;
        if (h >= kMinBreakDepth) {
            const f64 rate = deta_dt_[r], ratio = rate / std::sqrt(g * h);
            if (!is_breaking_[r] && ratio > config_.breaking_onset) is_breaking_[r] = 1;
            else if (is_breaking_[r] && ratio < config_.breaking_stop) is_breaking_[r] = 0;
            if (is_breaking_[r]) {
                const f64 span = std::max(1e-6, static_cast<f64>(config_.breaking_onset - config_.breaking_stop));
                level = std::clamp((ratio - config_.breaking_stop) / span, 0.0, 1.0);
                nu = kBreakDelta2 * h * std::max(0.0, rate) * level;
            }
        } else {
            is_breaking_[r] = 0;
        }
        breaking_[r] = static_cast<f32>(level);
        w.NU[r] = nu;
        any_visc = any_visc || nu > 0.0;
    }

    f64 remaining = dt_in, elapsed = 0.0, smax_all = 0.0;
    u32 substeps = 0;
    f64 tally = 0.0;
    while (remaining > 0.0) {
        const f64 t0 = time_ + elapsed;
        fill_ghosts(c, w.H, w.MX, w.MZ, t0);
        const f64 smax = compute_velocity(c, w.H, w.MX, w.MZ);
        smax_all = std::max(smax_all, smax);
        const f64 dt_cfl = config_.cfl * dx / std::max(smax, 1e-9);
        f64 n = std::ceil(remaining / dt_cfl);
        const f64 left = static_cast<f64>(config_.max_substeps - substeps);
        n = std::clamp(n, 1.0, std::max(1.0, left));
        const f64 dt = remaining / n;
        ++substeps;

        // SSP-RK2: U1 = U + dt L(U); U+ = U/2 + (U1 + dt L(U1))/2
        tendency(c, w.H, w.L0h, w.L0x, w.L0z, dt, 0.5, tally);
        for (i64 k = 0; k < nz; ++k)
            for (i64 i = 0; i < nx; ++i) {
                const usize p = pidx(c, i, k), r = static_cast<usize>(k * nx + i);
                w.H1[p] = static_cast<f64>(w.H[p]) + dt * static_cast<f64>(w.L0h[r]);
                w.MX1[p] = static_cast<f64>(w.MX[p]) + dt * static_cast<f64>(w.L0x[r]);
                w.MZ1[p] = static_cast<f64>(w.MZ[p]) + dt * static_cast<f64>(w.L0z[r]);
                if (w.H1[p] < dry) { w.MX1[p] = 0.0; w.MZ1[p] = 0.0; }
            }
        fill_ghosts(c, w.H1, w.MX1, w.MZ1, t0 + dt);
        compute_velocity(c, w.H1, w.MX1, w.MZ1);
        tendency(c, w.H1, w.Th, w.Tx, w.Tz, dt, 0.5, tally);
        for (i64 k = 0; k < nz; ++k)
            for (i64 i = 0; i < nx; ++i) {
                const usize p = pidx(c, i, k), r = static_cast<usize>(k * nx + i);
                f64 hn = 0.5 * static_cast<f64>(w.H[p]) + 0.5 * (static_cast<f64>(w.H1[p]) + dt * static_cast<f64>(w.Th[r]));
                f64 mx = 0.5 * static_cast<f64>(w.MX[p]) + 0.5 * (static_cast<f64>(w.MX1[p]) + dt * static_cast<f64>(w.Tx[r]));
                f64 mz = 0.5 * static_cast<f64>(w.MZ[p]) + 0.5 * (static_cast<f64>(w.MZ1[p]) + dt * static_cast<f64>(w.Tz[r]));
                if (hn < 0.0) { tally -= hn * dx2; hn = 0.0; } // round-off only; keeps the books exact
                if (hn < dry) { mx = 0.0; mz = 0.0; }
                w.H[p] = hn; w.MX[p] = mx; w.MZ[p] = mz;
            }

        // Manning friction, semi-implicit
        if (config_.manning > 0.0f) {
            const f64 n2g = static_cast<f64>(config_.manning) * config_.manning * g;
            for (i64 k = 0; k < nz; ++k)
                for (i64 i = 0; i < nx; ++i) {
                    const usize p = pidx(c, i, k);
                    const f64 h = w.H[p];
                    if (h < dry) continue;
                    const f64 mx = w.MX[p], mz = w.MZ[p];
                    const f64 spd = std::sqrt(mx * mx + mz * mz) / h;
                    const f64 fac = 1.0 / (1.0 + dt * n2g * spd / (h * std::cbrt(h)));
                    w.MX[p] = mx * fac;
                    w.MZ[p] = mz * fac;
                }
        }

        // Kennedy breaking: eddy viscosity diffusing velocity (momentum conserving face form)
        if (any_visc) {
            compute_velocity(c, w.H, w.MX, w.MZ);
            const f64 cap = kViscCfl * dx2 / dt;
            auto nuh = [&](usize p, usize r) { return std::min(static_cast<f64>(w.NU[r]), cap) * static_cast<f64>(w.H[p]); };
            auto face = [&](usize pa, usize ra, usize pb, usize rb) {
                if (static_cast<f64>(w.H[pa]) < dry || static_cast<f64>(w.H[pb]) < dry) return;
                const f64 coef = 0.5 * (nuh(pa, ra) + nuh(pb, rb));
                if (coef <= 0.0) return;
                const f64 fu = dt * coef * (static_cast<f64>(w.U[pb]) - static_cast<f64>(w.U[pa])) / dx2;
                const f64 fv = dt * coef * (static_cast<f64>(w.V[pb]) - static_cast<f64>(w.V[pa])) / dx2;
                w.MX[pa] += fu; w.MX[pb] -= fu;
                w.MZ[pa] += fv; w.MZ[pb] -= fv;
            };
            for (i64 k = 0; k < nz; ++k)
                for (i64 i = 0; i < nx; ++i) {
                    const usize p = pidx(c, i, k), r = static_cast<usize>(k * nx + i);
                    if (i + 1 < nx) face(p, r, p + 1, r + 1);
                    if (k + 1 < nz) face(p, r, p + static_cast<usize>(c.sx), r + static_cast<usize>(nx));
                }
        }
        // foam injection
        for (usize r = 0; r < ncell; ++r)
            if (breaking_[r] > 0.0f) foam_[r] += static_cast<f32>(config_.foam_injection * breaking_[r] * dt);

        // sponge layers on absorbing edges: relax towards still water, volume change is boundary inflow
        const i64 ns = config_.sponge_cells;
        const bool aw = config_.west == ShallowWaterBoundary::Absorbing, ae = config_.east == ShallowWaterBoundary::Absorbing;
        const bool as = config_.south == ShallowWaterBoundary::Absorbing, an = config_.north == ShallowWaterBoundary::Absorbing;
        if (ns > 0 && (aw || ae || as || an)) {
            auto relax = [&](i64 i, i64 k) {
                f64 d = 1e30;
                if (aw) d = std::min(d, static_cast<f64>(i));
                if (ae) d = std::min(d, static_cast<f64>(nx - 1 - i));
                if (as) d = std::min(d, static_cast<f64>(k));
                if (an) d = std::min(d, static_cast<f64>(nz - 1 - k));
                if (d >= static_cast<f64>(ns)) return;
                f64 ramp = (static_cast<f64>(ns) - d) / static_cast<f64>(ns);
                ramp *= ramp;
                const usize p = pidx(c, i, k);
                const f64 hrest = std::max(0.0, c.sea - static_cast<f64>(w.BB[p]));
                const f64 sigma = kSpongeStrength * ramp * std::sqrt(g * std::max(hrest, 0.05)) / (static_cast<f64>(ns) * dx);
                const f64 a = 1.0 - std::exp(-sigma * dt);
                const f64 h = w.H[p];
                const f64 hn = h + a * (hrest - h);
                tally += (hn - h) * dx2;
                w.H[p] = hn;
                w.MX[p] *= 1.0 - a;
                w.MZ[p] *= 1.0 - a;
            };
            for (i64 k = 0; k < nz; ++k) {
                const bool band = (as && k < ns) || (an && nz - 1 - k < ns);
                if (band) {
                    for (i64 i = 0; i < nx; ++i) relax(i, k);
                } else {
                    if (aw) for (i64 i = 0; i < std::min(ns, nx); ++i) relax(i, k);
                    if (ae) for (i64 i = std::max(nx - ns, aw ? ns : i64{0}); i < nx; ++i) relax(i, k);
                }
            }
        }

        elapsed += dt;
        remaining = (n <= 1.0) ? 0.0 : remaining - dt;
    }

    // publish, surface rate, foam advection / decay
    const f64 invdt = 1.0 / static_cast<f64>(dt_in);
    u32 wet = 0, brk = 0;
    f64 carry = 0.0;
    for (i64 k = 0; k < nz; ++k)
        for (i64 i = 0; i < nx; ++i) {
            const usize r = static_cast<usize>(k * nx + i), p = pidx(c, i, k);
            // error-diffusion rounding of h: the published f32 sum tracks the f64 volume to one ulp
            const f64 hs = w.H[p];
            f32 hn = 0.0f;
            if (hs > 0.0) {
                const f64 v = hs + carry;
                hn = std::max(0.0f, static_cast<f32>(v));
                carry = v - static_cast<f64>(hn);
            }
            const f32 mx = static_cast<f32>(static_cast<f64>(w.MX[p])),
                      mz = static_cast<f32>(static_cast<f64>(w.MZ[p]));
            h_[r] = w.pub_h[r] = hn;
            hu_[r] = w.pub_mx[r] = mx;
            hv_[r] = w.pub_mz[r] = mz;
            const f32 eta = hn + b_[r];
            deta_dt_[r] = static_cast<f32>((static_cast<f64>(eta) - static_cast<f64>(eta_prev_[r])) * invdt);
            eta_prev_[r] = eta;
            if (hn >= dry) {
                ++wet;
                if (is_breaking_[r]) ++brk;
            }
        }
    {
        bool any_foam = false;
        for (usize r = 0; r < ncell; ++r) {
            w.foam_tmp[r] = foam_[r];
            any_foam = any_foam || foam_[r] > 0.0f;
        }
        if (any_foam) {
            const f32 decay = std::exp(-config_.foam_decay * dt_in);
            const f32 inv = static_cast<f32>(dt_in / dx);
            for (i64 k = 0; k < nz; ++k)
                for (i64 i = 0; i < nx; ++i) {
                    const usize r = static_cast<usize>(k * nx + i);
                    f32 u = 0.0f, v = 0.0f;
                    if (h_[r] >= config_.dry_threshold) {
                        u = hu_[r] / h_[r];
                        v = hv_[r] / h_[r];
                    }
                    const f32 fx = static_cast<f32>(i) - u * inv, fz = static_cast<f32>(k) - v * inv;
                    const f32 cx = std::clamp(fx, 0.0f, static_cast<f32>(nx - 1)), cz = std::clamp(fz, 0.0f, static_cast<f32>(nz - 1));
                    const i64 i0 = std::min<i64>(static_cast<i64>(cx), nx - 1), k0 = std::min<i64>(static_cast<i64>(cz), nz - 1);
                    const i64 i1 = std::min<i64>(i0 + 1, nx - 1), k1 = std::min<i64>(k0 + 1, nz - 1);
                    const f32 tx = cx - static_cast<f32>(i0), tz = cz - static_cast<f32>(k0);
                    const f32* a = w.foam_tmp;
                    const f32 a0 = a[k0 * nx + i0] * (1 - tx) + a[k0 * nx + i1] * tx;
                    const f32 a1 = a[k1 * nx + i0] * (1 - tx) + a[k1 * nx + i1] * tx;
                    foam_[r] = (a0 * (1 - tz) + a1 * tz) * decay;
                }
        }
    }

    stats_.substeps = substeps;
    stats_.max_wave_speed = static_cast<f32>(smax_all);
    stats_.breaking_cells = wet > 0 ? static_cast<f32>(brk) / static_cast<f32>(wet) : 0.0f;
    stats_.boundary_inflow += tally;
    time_ += dt_in;
}

// ---- recentering ------------------------------------------------------------------------------
void ShallowWaterSim::recenter(f32 x, f32 z) {
    const i64 nx = config_.nx, nz = config_.nz;
    const f32 dx = config_.cell_size;
    const i64 ci = static_cast<i64>(std::floor((x - config_.origin.x) / dx));
    const i64 ck = static_cast<i64>(std::floor((z - config_.origin.y) / dx));
    const i64 sx = ci - nx / 2, sz = ck - nz / 2;
    if (sx == 0 && sz == 0) return;

    const usize n = h_.size();
    std::vector<f32>* fields[] = {&h_, &hu_, &hv_, &b_, &p_, &foam_, &breaking_, &eta_prev_, &deta_dt_};
    std::vector<f32> old[9];
    for (int f = 0; f < 9; ++f) old[f] = *fields[f];
    const std::vector<u8> old_brk = is_breaking_;

    f64 removed = 0.0, added = 0.0;
    for (usize r = 0; r < n; ++r) {
        const i64 i = static_cast<i64>(r) % nx, k = static_cast<i64>(r) / nx;
        const i64 ni = i - sx, nk = k - sz;
        if (ni < 0 || ni >= nx || nk < 0 || nk >= nz) removed += old[0][r];
    }
    const math::Vec2 new_origin{config_.origin.x + static_cast<f32>(sx) * dx, config_.origin.y + static_cast<f32>(sz) * dx};
    for (i64 k = 0; k < nz; ++k)
        for (i64 i = 0; i < nx; ++i) {
            const usize r = static_cast<usize>(k * nx + i);
            const i64 oi = i + sx, ok = k + sz;
            if (oi >= 0 && oi < nx && ok >= 0 && ok < nz) {
                const usize o = static_cast<usize>(ok * nx + oi);
                for (int f = 0; f < 9; ++f) (*fields[f])[r] = old[f][o];
                is_breaking_[r] = old_brk[o];
            } else {
                const f32 wx = new_origin.x + (static_cast<f32>(i) + 0.5f) * dx;
                const f32 wz = new_origin.y + (static_cast<f32>(k) + 0.5f) * dx;
                const f32 bed = bathymetry_fn_ ? bathymetry_fn_(wx, wz) : 0.0f;
                const f32 hh = std::max(0.0f, config_.sea_level - bed);
                b_[r] = bed;
                p_[r] = 0.0f;
                h_[r] = hh;
                hu_[r] = hv_[r] = foam_[r] = breaking_[r] = deta_dt_[r] = 0.0f;
                eta_prev_[r] = hh + bed;
                is_breaking_[r] = 0;
                added += hh;
            }
        }
    config_.origin = new_origin;
    recentered_volume_ += (added - removed) * static_cast<f64>(dx) * static_cast<f64>(dx);
}

// ---- queries ----------------------------------------------------------------------------------
namespace {
struct Cell {
    f32 fx, fz;
};
inline Cell to_cell(const ShallowWaterConfig& c, f32 x, f32 z) noexcept {
    return {(x - c.origin.x) / c.cell_size - 0.5f, (z - c.origin.y) / c.cell_size - 0.5f};
}
} // namespace

bool ShallowWaterSim::contains(f32 x, f32 z) const noexcept {
    const f32 w = static_cast<f32>(config_.nx) * config_.cell_size, d = static_cast<f32>(config_.nz) * config_.cell_size;
    return x >= config_.origin.x && z >= config_.origin.y && x < config_.origin.x + w && z < config_.origin.y + d;
}

f32 ShallowWaterSim::water_depth_at(f32 x, f32 z) const noexcept {
    const Cell q = to_cell(config_, x, z);
    return bilerp(h_, config_.nx, config_.nz, q.fx, q.fz);
}

f32 ShallowWaterSim::surface_at(f32 x, f32 z) const noexcept {
    const Cell q = to_cell(config_, x, z);
    return bilerp(h_, config_.nx, config_.nz, q.fx, q.fz) + bilerp(b_, config_.nx, config_.nz, q.fx, q.fz);
}

f32 ShallowWaterSim::pressure_surface_at(f32 x, f32 z) const noexcept {
    const Cell q = to_cell(config_, x, z);
    return surface_at(x, z) + bilerp(p_, config_.nx, config_.nz, q.fx, q.fz);
}

math::Vec2 ShallowWaterSim::velocity_at(f32 x, f32 z) const noexcept {
    const Cell q = to_cell(config_, x, z);
    const f32 h = bilerp(h_, config_.nx, config_.nz, q.fx, q.fz);
    if (h < config_.dry_threshold) return {0.0f, 0.0f};
    return {bilerp(hu_, config_.nx, config_.nz, q.fx, q.fz) / h, bilerp(hv_, config_.nx, config_.nz, q.fx, q.fz) / h};
}

f32 ShallowWaterSim::vertical_velocity_at(f32 x, f32 z) const noexcept {
    const Cell q = to_cell(config_, x, z);
    return bilerp(deta_dt_, config_.nx, config_.nz, q.fx, q.fz);
}

f32 ShallowWaterSim::foam_at(f32 x, f32 z) const noexcept {
    const Cell q = to_cell(config_, x, z);
    return bilerp(foam_, config_.nx, config_.nz, q.fx, q.fz);
}

f32 ShallowWaterSim::breaking_at(f32 x, f32 z) const noexcept {
    const Cell q = to_cell(config_, x, z);
    return bilerp(breaking_, config_.nx, config_.nz, q.fx, q.fz);
}

f64 ShallowWaterSim::total_volume() const noexcept {
    f64 s = 0.0;
    for (const f32 h : h_) s += h;
    return s * static_cast<f64>(config_.cell_size) * config_.cell_size;
}

f64 ShallowWaterSim::total_energy() const noexcept {
    const f64 g = config_.gravity;
    f64 s = 0.0;
    for (usize r = 0; r < h_.size(); ++r) {
        const f64 h = h_[r];
        if (h < config_.dry_threshold) continue;
        const f64 ke = 0.5 * (static_cast<f64>(hu_[r]) * hu_[r] + static_cast<f64>(hv_[r]) * hv_[r]) / h;
        s += ke + g * h * (static_cast<f64>(b_[r]) + 0.5 * h);
    }
    return s * static_cast<f64>(config_.cell_size) * config_.cell_size;
}

} // namespace nova::physics
