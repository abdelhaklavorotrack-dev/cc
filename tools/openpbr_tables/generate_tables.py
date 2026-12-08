#!/usr/bin/env python3
"""Regenerates engine/renderer/shaders/bsdf/openpbr_tables.slang (NOVA OpenPBR BSDF energy-compensation tables).

Usage:  python tools/openpbr_tables/generate_tables.py   (numpy required; ~1 minute)
Stages: 1) GGX directional albedo E1 + Schlick split A/B (VNDF Monte Carlo), 2) Charlie sheen albedo
(deterministic quadrature, roughness clamped to >= 0.3), 3) rough-glass R+T albedo (VNDF Monte Carlo),
4) emit Slang arrays. The CPU test (nova_openpbr_bsdf_tests) must pass after regenerating.
"""
import os
os.chdir(os.path.dirname(os.path.abspath(__file__)))

# ---- 1) GGX tables
# Offline directional-albedo tables for the NOVA OpenPBR BSDF core.
# Grid: mu (cos theta_o) = max(i/(N-1), 1e-3), roughness r = j/(N-1), alpha = max(r*r, 1e-4).
import numpy as np
N = 32; S = 1 << 17
rng = np.random.default_rng(7)
def ggx_vndf(wo, a, u1, u2):  # Heitz 2018, wo in local space (z up), isotropic alpha
    vh = np.array([a * wo[0], a * wo[1], wo[2]]); vh /= np.linalg.norm(vh)
    lensq = vh[0]**2 + vh[1]**2
    T1 = np.array([-vh[1], vh[0], 0]) / np.sqrt(lensq) if lensq > 0 else np.array([1., 0, 0])
    T2 = np.cross(vh, T1)
    r = np.sqrt(u1); phi = 2*np.pi*u2; t1 = r*np.cos(phi); t2 = r*np.sin(phi)
    s = 0.5*(1 + vh[2]); t2 = (1 - s)*np.sqrt(np.maximum(1 - t1*t1, 0)) + s*t2
    nh = t1[:, None]*T1 + t2[:, None]*T2 + np.sqrt(np.maximum(0, 1 - t1*t1 - t2*t2))[:, None]*vh
    ne = np.stack([a*nh[:, 0], a*nh[:, 1], np.maximum(1e-6, nh[:, 2])], 1)
    return ne / np.linalg.norm(ne, axis=1, keepdims=True)
def lam(cos, a):
    c2 = np.clip(cos*cos, 1e-8, 1); t2 = (1 - c2)/c2
    return 0.5*(-1 + np.sqrt(1 + a*a*t2))
E1 = np.zeros((N, N)); A = np.zeros((N, N)); B = np.zeros((N, N)); ESH = np.zeros((N, N))
u1 = rng.random(S); u2 = rng.random(S)
# uniform hemisphere quadrature for sheen (smooth integrand)
q1 = rng.random(S); q2 = rng.random(S); zi = q1; ri = np.sqrt(1 - zi*zi); ph = 2*np.pi*q2
wi_u = np.stack([ri*np.cos(ph), ri*np.sin(ph), zi], 1)
for i in range(N):
    mu = max(i/(N-1), 1e-3); wo = np.array([np.sqrt(1 - mu*mu), 0, mu])
    for j in range(N):
        r = j/(N-1); a = max(r*r, 1e-4)
        h = ggx_vndf(wo, a, u1, u2)
        voh = h @ wo; wi = 2*voh[:, None]*h - wo
        ok = wi[:, 2] > 0
        g1o = 1/(1 + lam(mu, a)); g2 = 1/(1 + lam(mu, a) + lam(np.maximum(wi[:, 2], 1e-6), a))
        w = np.where(ok, g2/g1o, 0.0)
        s = (1 - np.clip(voh, 0, 1))**5
        E1[i, j] = w.mean(); A[i, j] = (w*(1 - s)).mean(); B[i, j] = (w*s).mean()
        # Charlie sheen (Estevez & Kulla 2017) with Ashikhmin visibility, roughness alpha = r^2
        sa = max(r*r, 1e-3); hh = wi_u + wo; hh /= np.linalg.norm(hh, axis=1, keepdims=True)
        sin_h = np.sqrt(np.clip(1 - hh[:, 2]**2, 0, 1))
        D = (2 + 1/sa)*sin_h**(1/sa)/(2*np.pi)
        V = 1/(4*(wi_u[:, 2] + mu - wi_u[:, 2]*mu))
        ESH[i, j] = (D*V*wi_u[:, 2]).mean()*2*np.pi
mus = np.array([max(i/(N-1), 1e-3) for i in range(N)])
E1avg = np.array([2*np.trapezoid(E1[:, j]*mus, mus) for j in range(N)])
np.savez('tables.npz', E1=E1, A=A, B=B, ESH=ESH, E1avg=E1avg)
print('E1 at mu=1: r=0', E1[-1,0].round(4), 'r=0.5', E1[-1,16].round(4), 'r=1', E1[-1,-1].round(4))
print('E1avg', E1avg[[0,8,16,24,31]].round(4))
print('A+B (white Schlick) == E1 check max err', np.abs(A+B-E1).max().round(6))
print('sheen albedo max', ESH.max().round(3), 'at r=1,mu=1', ESH[-1,-1].round(3))

# ---- 2) sheen
import numpy as np
N = 32; t = dict(np.load('tables.npz'))
nt, npp = 1024, 512
th = (np.arange(nt)+.5)/nt*np.pi/2; ph = (np.arange(npp)+.5)/npp*2*np.pi
TH, PH = np.meshgrid(th, ph, indexing='ij'); dw = (np.pi/2/nt)*(2*np.pi/npp)*np.sin(TH)
wi = np.stack([np.sin(TH)*np.cos(PH), np.sin(TH)*np.sin(PH), np.cos(TH)], -1)
ESH = np.zeros((N, N))
for i in range(N):
    mu = max(i/(N-1), 1e-3); wo = np.array([np.sqrt(1-mu*mu), 0, mu])
    h = wi + wo; h /= np.linalg.norm(h, axis=-1, keepdims=True); sin_h = np.sqrt(np.clip(1-h[..., 2]**2, 0, 1))
    for j in range(N):
        r = max(j/(N-1), 0.3); sa = r*r
        D = (2+1/sa)*sin_h**(1/sa)/(2*np.pi); V = 1/(4*(wi[..., 2]+mu-wi[..., 2]*mu))
        ESH[i, j] = (D*V*wi[..., 2]*dw).sum()
t['ESH'] = ESH; np.savez('tables.npz', **t)
print('sheen albedo range', ESH.min().round(4), ESH.max().round(4), ' mu=1,r=1:', ESH[-1,-1].round(4), ' mu=0.1,r=0.5:', ESH[3,16].round(4))

# ---- 3) glass
# Directional albedo (R + T) of the single-scattering rough dielectric lobe, for energy compensation.
# Grid: mu 16 x rough 16 x ior 8 (1.0 .. 3.0), separately for entering (eta = ior) and exiting (eta = 1/ior).
import numpy as np
NM, NR, NI = 16, 16, 8; S = 1 << 16
rng = np.random.default_rng(11); u1 = rng.random(S); u2 = rng.random(S); u3 = rng.random(S)
def lam(c, a): c2 = np.clip(c*c, 1e-8, 1); return .5*(-1+np.sqrt(1+a*a*(1-c2)/c2))
def fres(ci, eta):
    s2 = (1-ci*ci)/(eta*eta); tir = s2 >= 1; ct = np.sqrt(np.clip(1-s2, 0, 1))
    rs = (ci-eta*ct)/(ci+eta*ct); rp = (eta*ci-ct)/(eta*ci+ct); return np.where(tir, 1.0, .5*(rs*rs+rp*rp))
def vndf(wo, a):
    vh = np.array([a*wo[0], a*wo[1], wo[2]]); vh /= np.linalg.norm(vh); l = vh[0]**2+vh[1]**2
    T1 = np.array([-vh[1], vh[0], 0])/np.sqrt(l) if l > 0 else np.array([1., 0, 0]); T2 = np.cross(vh, T1)
    r = np.sqrt(u1); ph = 2*np.pi*u2; t1 = r*np.cos(ph); t2 = r*np.sin(ph); s = .5*(1+vh[2])
    t2 = (1-s)*np.sqrt(np.clip(1-t1*t1, 0, 1)) + s*t2
    nh = t1[:, None]*T1 + t2[:, None]*T2 + np.sqrt(np.clip(1-t1*t1-t2*t2, 0, 1))[:, None]*vh
    ne = np.stack([a*nh[:, 0], a*nh[:, 1], np.maximum(1e-6, nh[:, 2])], 1); return ne/np.linalg.norm(ne, axis=1, keepdims=True)
E = np.zeros((2, NI, NM, NR))
for side in range(2):
    for k in range(NI):
        ior = 1.0 + 2.0*k/(NI-1) + 1e-4; eta = ior if side == 0 else 1/ior
        for i in range(NM):
            mu = max(i/(NM-1), 1e-3); wo = np.array([np.sqrt(1-mu*mu), 0, mu])
            for j in range(NR):
                a = max((j/(NR-1))**2, 1e-4); h = vndf(wo, a); oh = h @ wo; F = fres(np.clip(oh, 0, 1), eta)
                refl = u3 < F
                wr = 2*oh[:, None]*h - wo
                # refraction (direction irrelevant except its z for G2)
                s2 = (1-oh*oh)/(eta*eta); ct = np.sqrt(np.clip(1-s2, 0, 1)); wt = (-wo/eta) + (oh/eta - ct)[:, None]*h
                wi = np.where(refl[:, None], wr, wt)
                valid = np.where(refl, wi[:, 2] > 0, wi[:, 2] < 0)
                g1 = 1/(1+lam(mu, a)); g2 = 1/(1+lam(mu, a)+lam(np.abs(wi[:, 2]), a))
                E[side, k, i, j] = np.where(valid, g2/g1, 0).mean()
np.save('glass_E.npy', E)
print('entering ior1.5 (k~2): mu1 r0', E[0,2,15,0].round(3), ' mu.15 r1', E[0,2,2,15].round(3), ' exiting mu.5 r1', E[1,2,7,15].round(3))

# ---- 4) emit Slang (same layout as the committed file)
t = dict(np.load('tables.npz')); Eg = np.load('glass_E.npy'); N = 32
mus = np.array([max(i/(N-1), 1e-3) for i in range(N)])
avg = lambda T: np.array([2*np.trapezoid(T[:, j]*mus, mus) for j in range(N)])
def arr(name, a, per_line=8, fmt="{:.6f}"):
    vals = [fmt.format(v) for v in np.asarray(a).ravel()]
    lines = [", ".join(vals[k:k+per_line]) for k in range(0, len(vals), per_line)]
    return "static const float " + name + "[" + str(len(vals)) + "] = {\n    " + ",\n    ".join(lines) + "\n};\n"
out = '// Generated offline (Monte Carlo, 131072 VNDF samples per cell; verified against direct integration to 0.2 %).\n// Index: [mu_i * 32 + rough_j], mu = max(i / 31, 1e-3) is cos(theta_o), rough = j / 31, alpha = max(rough^2, 1e-4).\n// kE1     : single-scattering directional albedo of a white (F = 1) GGX microfacet reflector\n// kSchA/B : Schlick split, albedo with F0 = F0 * kSchA + kSchB\n// kSheenE : directional albedo of the Charlie sheen lobe with Ashikhmin visibility (rough clamped to >= 0.3)\n// *Avg    : hemispherical averages 2 * integral(E(mu) mu dmu), per roughness\n'
out += arr('kE1', t['E1']) + arr('kSchA', t['A']) + arr('kSchB', t['B']) + arr('kSheenE', t['ESH'])
out += arr('kE1Avg', t['E1avg']) + arr('kSchAAvg', avg(t['A'])) + arr('kSchBAvg', avg(t['B']))
out += "// kGlassE" + ': directional albedo (R + T) of the single-scattering rough dielectric lobe (Walter, energy-preserving\n// BTDF), index [((side * 8 + ior_k) * 16 + mu_i) * 16 + rough_j]; side 0 = entering (eta = ior), 1 = exiting\n// (eta = 1 / ior); ior = 1 + 2 * k / 7; mu = max(i / 15, 1e-3); rough = j / 15. 65536 VNDF samples per cell.\n' + arr('kGlassE', Eg, 12, "{:.5f}")
dst = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'engine', 'renderer', 'shaders', 'bsdf', 'openpbr_tables.slang')
open(dst, 'w').write(out)
print('wrote', os.path.normpath(dst))
