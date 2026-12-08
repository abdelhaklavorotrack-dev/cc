#!/usr/bin/env python3
"""Regenerates the directional-albedo polynomial fits used by engine/renderer/shaders/bsdf/openpbr.slang.

The exact Monte-Carlo tables live in openpbr_tables.slang (too large to index in shaders: local-memory stack).
This fits them with small tensor polynomials and writes Slang functions:
  fits_albedo.slang : opbr_fit_e1_scha, opbr_fit_sheen, opbr_fit_avg
  fits_glass.slang  : opbr_fit_glass_enter, opbr_fit_glass_exit
Paste them into openpbr.slang, then run nova_openpbr_bsdf_tests (white furnace) to verify.
Usage: python3 fit_albedo_tables.py [path/to/openpbr_tables.slang] [out_dir]
"""
import sys, os
TABLES = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), "../../engine/renderer/shaders/bsdf/openpbr_tables.slang")
OUT = sys.argv[2] if len(sys.argv) > 2 else "."

# ---- albedo / sheen / averages
import numpy as np, re
src=open(TABLES).read()
def tab(name):
    m=re.search(r'static const float %s\[(\d+)\] = \{([^}]*)\}'%name,src)
    return np.array([float(x) for x in m.group(2).replace('\n',' ').split(',') if x.strip()])
T={n:tab(n).reshape(32,32) for n in ['kE1','kSchA','kSheenE']}
mu=np.maximum(np.arange(32)/31,1e-3)[:,None]*np.ones((1,32)); r=np.ones((32,1))*(np.arange(32)/31)[None,:]
DX,DY=6,8
X=2*np.sqrt(mu)-1; Y=2*r-1; W=(0.25+mu).ravel()
B=np.stack([X.ravel()**i*Y.ravel()**j for i in range(DX+1) for j in range(DY+1)],1)
def fit(Z):
    c,*_=np.linalg.lstsq(B*W[:,None],Z.ravel()*W,rcond=None); return c.reshape(DX+1,DY+1)
cE=fit(T['kE1']); cA=fit(T['kSchA']); cS=fit(T['kSheenE'])
def f(v): return f"{v:.8g}"
def poly2(name, c1, c2, comment):
    L=[f"// {comment}", f"float2 {name}(float mu, float rough) {{",
       "    const float x = 2.0 * sqrt(saturate(mu)) - 1.0;", "    const float y = 2.0 * saturate(rough) - 1.0;"]
    def row(i):
        ex=f"float2({f(c1[i,DY])}, {f(c2[i,DY])})"
        for j in range(DY-1,-1,-1): ex=f"({ex}) * y + float2({f(c1[i,j])}, {f(c2[i,j])})"
        return ex
    L.append(f"    float2 acc = {row(DX)};")
    for i in range(DX-1,-1,-1): L.append(f"    acc = acc * x + ({row(i)});")
    L+=["    return acc;","}"]; return "\n".join(L)
def poly1(name,c,comment):
    L=[f"// {comment}", f"float {name}(float mu, float rough) {{",
       "    const float x = 2.0 * sqrt(saturate(mu)) - 1.0;", "    const float y = 2.0 * saturate(rough) - 1.0;"]
    def row(i):
        ex=f(c[i,DY])
        for j in range(DY-1,-1,-1): ex=f"({ex}) * y + {f(c[i,j])}"
        return ex
    L.append(f"    float acc = {row(DX)};")
    for i in range(DX-1,-1,-1): L.append(f"    acc = acc * x + ({row(i)});")
    L+=["    return acc;","}"]; return "\n".join(L)
# 1-D averages vs rough (E1avg, SchAavg) consistent with the 2-D fits: integrate the fits with 16-pt GL
gx,gw=np.polynomial.legendre.leggauss(16); mq=0.5*(gx+1); wq=0.5*gw
rr=np.linspace(0,1,64)
def ev(c,m,rv):
    x=2*np.sqrt(m)-1; y=2*rv-1
    return sum(c[i,j]*x**i*y**j for i in range(DX+1) for j in range(DY+1))
avgE=np.array([sum(2*mq[k]*wq[k]*np.clip(ev(cE,mq[k],v),0,1) for k in range(16)) for v in rr])
avgA=np.array([sum(2*mq[k]*wq[k]*np.clip(ev(cA,mq[k],v),0,1) for k in range(16)) for v in rr])
D1=10
Y1=2*rr-1
B1=np.stack([Y1**j for j in range(D1+1)],1)
ce1,*_=np.linalg.lstsq(B1,avgE,rcond=None); ca1,*_=np.linalg.lstsq(B1,avgA,rcond=None)
print('avg fits err E %.5f A %.5f'%(np.abs(B1@ce1-avgE).max(),np.abs(B1@ca1-avgA).max()))
print('vs kE1Avg table: %.4f'%np.abs(np.interp(np.arange(32)/31,rr,avgE)-tab('kE1Avg')).max(), ' A: %.4f'%np.abs(np.interp(np.arange(32)/31,rr,avgA)-tab('kSchAAvg')).max())
L=["// Hemispherical averages 2 * int_0^1 E(mu) mu dmu of the fits above, as polynomials in (2 rough - 1):",
   "// x = E1 average, y = Schlick-A average (B average = x - y).", "float2 opbr_fit_avg(float rough) {",
   "    const float y = 2.0 * saturate(rough) - 1.0;"]
ex=f"float2({f(ce1[D1])}, {f(ca1[D1])})"
for j in range(D1-1,-1,-1): ex=f"({ex}) * y + float2({f(ce1[j])}, {f(ca1[j])})"
L.append(f"    return {ex};"); L.append("}")
out=[poly2('opbr_fit_e1_scha',cE,cA,'x = white (F = 1) GGX single-scattering albedo E1(mu, rough), y = Schlick split A (E = F0 A + (E1 - A)).'),
     poly1('opbr_fit_sheen',cS,'Charlie sheen (Ashikhmin visibility) directional albedo; caller clamps rough to >= 0.3.'),
     "\n".join(L)]
open(os.path.join(OUT,'fits_albedo.slang'),'w').write("\n\n".join(out).replace("+ -","- ")+"\n")

# ---- rough glass
import numpy as np, re
src=open(TABLES).read()
m=re.search(r'static const float kGlassE\[(\d+)\] = \{([^}]*)\}',src)
G=np.array([float(x) for x in m.group(2).replace('\n',' ').split(',') if x.strip()]).reshape(2,8,16,16)
ior=1+2*np.arange(8)/7; mu=np.maximum(np.arange(16)/15,1e-3); r=np.arange(16)/15
Z_,M_,R_=np.meshgrid(ior,mu,r,indexing='ij')
X=2*np.sqrt(M_)-1; Y=2*R_-1; Zv=Z_-2
DX,DY,DZ=5,7,4
out=[]
for side,name in [(0,'opbr_fit_glass_enter'),(1,'opbr_fit_glass_exit')]:
    terms=[(i,j,k) for i in range(DX+1) for j in range(DY+1) for k in range(DZ+1)]
    B=np.stack([X.ravel()**i*Y.ravel()**j*Zv.ravel()**k for i,j,k in terms],1)
    W=(0.25+M_).ravel()
    c,*_=np.linalg.lstsq(B*W[:,None],G[side].ravel()*W,rcond=None)
    c=c.reshape(DX+1,DY+1,DZ+1).astype(np.float32)
    # float32 Horner check
    x=X.astype(np.float32);y=Y.astype(np.float32);z=Zv.astype(np.float32)
    acc=np.zeros_like(x)
    for i in range(DX,-1,-1):
        row=np.zeros_like(x)
        for j in range(DY,-1,-1):
            cz=np.zeros_like(x)
            for k in range(DZ,-1,-1): cz=cz*z+c[i,j,k]
            row=row*y+cz
        acc=acc*x+row
    e=np.abs(acc-G[side]); print(name,'f32 max %.4f mu>=2/15 %.4f mean %.4f'%(e.max(),e[:,2:,:].max(),e.mean()))
    L=[f"float {name}(float x, float y, float z) {{"]
    def zpoly(i,j):
        ex=f"{c[i,j,DZ]:.8g}"
        for k in range(DZ-1,-1,-1): ex=f"({ex}) * z + {c[i,j,k]:.8g}"
        return ex
    def ypoly(i):
        ex=f"({zpoly(i,DY)})"
        for j in range(DY-1,-1,-1): ex=f"({ex}) * y + ({zpoly(i,j)})"
        return ex
    L.append(f"    float acc = {ypoly(DX)};")
    for i in range(DX-1,-1,-1): L.append(f"    acc = acc * x + {ypoly(i)};")
    L.append("    return acc;"); L.append("}")
    out.append("\n".join(L).replace("+ -","- "))
open(os.path.join(OUT,'fits_glass.slang'),'w').write("\n\n".join(out)+"\n")
