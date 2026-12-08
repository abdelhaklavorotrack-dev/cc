#include "nova/physics/fracture.hpp"
#include "nova/physics/mass_properties.hpp"
#include <cmath>
#include <cstdio>
using namespace nova; using namespace nova::physics;
static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)
static bool near(double a, double b, double rel) { return std::abs(a - b) <= rel * std::max(1.0, std::abs(b)); }
// Minimal box mesh (independent of fracture.cpp)
static void box(math::Vec3 h, math::Vec3 c, std::vector<math::Vec3>& v, std::vector<u32>& i) {
  v.clear(); for (int k=0;k<8;++k) v.push_back({c.x+((k&1)?h.x:-h.x), c.y+((k&2)?h.y:-h.y), c.z+((k&4)?h.z:-h.z)});
  // faces (outward CCW)
  const u32 f[12][3]={{0,2,1},{1,2,3},{4,5,6},{5,7,6},{0,1,4},{1,5,4},{2,6,3},{3,6,7},{0,4,2},{2,4,6},{1,3,5},{3,7,5}};
  i.clear(); for (auto& t:f) { i.push_back(t[0]); i.push_back(t[1]); i.push_back(t[2]); }
}
int main() {
  std::vector<math::Vec3> v; std::vector<u32> idx;
  const math::Vec3 h{1.5f,0.5f,0.25f}, c{100.f,-40.f,7.f};
  box(h,c,v,idx);
  MassProperties m = compute_mass_properties(v,idx);
  const double V=8.0*1.5*0.5*0.25; CHECK(near(m.volume,V,1e-9));
  CHECK(std::abs(m.center_of_mass.x-c.x)<1e-4 && std::abs(m.center_of_mass.y-c.y)<1e-4 && std::abs(m.center_of_mass.z-c.z)<1e-4);
  const double a=3,b=1,d=0.5; // full dims
  CHECK(near(m.inertia[0],V*(b*b+d*d)/12,1e-6)); CHECK(near(m.inertia[4],V*(a*a+d*d)/12,1e-6)); CHECK(near(m.inertia[8],V*(a*a+b*b)/12,1e-6));
  CHECK(std::abs(m.inertia[1])<1e-6 && std::abs(m.inertia[2])<1e-6 && std::abs(m.inertia[5])<1e-6);
  // inside-out -> invalid
  std::vector<u32> rev=idx; for (size_t k=0;k<rev.size();k+=3) std::swap(rev[k+1],rev[k+2]);
  CHECK(!compute_mass_properties(v,rev).valid());
  // combine two halves == whole
  std::vector<math::Vec3> v1,v2; std::vector<u32> i1,i2;
  box({0.75f,0.5f,0.25f},{c.x-0.75f,c.y,c.z},v1,i1); box({0.75f,0.5f,0.25f},{c.x+0.75f,c.y,c.z},v2,i2);
  MassProperties parts[2]={compute_mass_properties(v1,i1),compute_mass_properties(v2,i2)};
  MassProperties comb=combine_mass_properties(parts);
  CHECK(near(comb.volume,m.volume,1e-9));
  for (int k=0;k<9;++k) CHECK(std::abs(comb.inertia[k]-m.inertia[k])<1e-6);
  // rotated box: principal moments invariant
  const math::Quat q = math::normalize(math::axis_angle({0.3f,1.f,0.2f},0.7f));
  const math::Mat4 R = math::to_mat4(q);
  std::vector<math::Vec3> vr; for (auto& p:v) vr.push_back(math::transform_point(R,p-c));
  MassProperties mr=compute_mass_properties(vr,idx);
  CHECK(near(mr.principal_moments.x,m.principal_moments.x,1e-4)); CHECK(near(mr.principal_moments.z,m.principal_moments.z,1e-4));
  CHECK(m.principal_moments.x<=m.principal_moments.y && m.principal_moments.y<=m.principal_moments.z);
  // principal rotation reconstructs tensor: R diag R^T == I
  { const math::Mat4 P = math::to_mat4(mr.principal_rotation); double I[3][3]={};
    const double dm[3]={mr.principal_moments.x,mr.principal_moments.y,mr.principal_moments.z};
    for(int r=0;r<3;++r)for(int cc=0;cc<3;++cc)for(int k=0;k<3;++k) I[r][cc]+=P.m[k][r]*dm[k]*P.m[k][cc];
    for(int r=0;r<3;++r)for(int cc=0;cc<3;++cc) CHECK(std::abs(I[r][cc]-mr.inertia[r*3+cc])<1e-5); }
  std::printf(failures?"mass_properties: %d failures\n":"mass_properties: all passed\n",failures);
  return failures?1:0;
}
