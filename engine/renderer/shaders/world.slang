// ============================================================================
// NOVA-LuminaRT Master World Shader (Modular Slang Architecture)
// Each subsystem lives in shaders/modules/ for instant navigation & fast edits.
// ============================================================================

#include "modules/01_common_sky.slang"
// Analytic water waves shared with NextGenRenderer and the CPU (src/water.cpp).
#include "modules/water_waves.slang"
// OpenPBR surface BSDF (pure functions, shared by the path tracer, RT hit shading and later the raster pass).
#include "bsdf/openpbr.slang"
#ifdef NOVA_OCEAN_GPU
#include "modules/09_ocean_surface.slang"
#include "modules/10_coastal_surface.slang"
#endif
#include "modules/02_main_pbr.slang"
#include "modules/03_ssao_water_raster.slang"
#include "modules/04_post_imax_dof.slang"

#ifdef NOVA_RT
#include "modules/05_rt_core.slang"
#include "modules/06_rt_pathtrace.slang"
#include "modules/07_rt_denoise_aegis.slang"
#include "modules/08_rt_water_glass_composite.slang"
#endif // NOVA_RT
