#pragma once

// NOVA Universal HDRI / EXR / PFM / DDS / 360-Panorama Loader
// Decodes ALL major HDR environment formats into linear GPU-ready RGBA16F (Half-Float)
// with zero external dependencies beyond bundled stb_image:
//   - OpenEXR (.exr): Scanline & Tiled, HALF/FLOAT/UINT, NONE / RLE / ZIPS / ZIP / PIZ / PXR24
//   - Radiance HDR (.hdr, .rgbe, .pic)
//   - Portable FloatMap (.pfm: PF RGB & Pf grayscale, little & big endian)
//   - DirectX Float HDR DDS (.dds: RGBA16F, RGBA32F, R11G11B10F, RGB9E5)
//   - 16-bit & 8-bit 360-deg Panoramas (.png, .jpg, .jpeg, .tga, .bmp, .psd)

#include "nova/core/types.hpp"
#include "nova/math/math.hpp"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace nova::renderer {

struct HdriInfo {
    u32 width = 0;
    u32 height = 0;
    std::string format_label;                   // e.g. "OpenEXR (PIZ)", "Radiance HDR", "PFM", "DDS RGBA16F"
    math::Vec3 dominant_dir{0.4f, 0.7f, -0.5f}; // Unit world direction toward brightest HDRI key/sun hotspot
    math::Vec3 dominant_color{1.0f, 0.96f, 0.90f};
    f32 peak_luminance = 1.0f;
    f32 avg_luminance = 0.5f;
    // Cosine-weighted mean luminance of the upper hemisphere with the sun / hot spots clamped out
    // (= the sky's diffuse irradiance / pi, in the file's own units). Used to calibrate arbitrary HDRI exposure.
    f32 sky_up_luminance = 0.5f;
};

struct HdriImage {
    u32 width = 0;
    u32 height = 0;
    std::vector<u16> rgba16f; // Tightly packed IEEE 754 half-float RGBA (4 x u16 = 8 bytes/pixel)
    HdriInfo info;
};

// Returns true for dedicated HDR / EXR environment extensions (.hdr, .exr, .pfm, .rgbe, .pic, .dds).
[[nodiscard]] bool is_hdri_extension(const std::filesystem::path& path) noexcept;

// Decodes ANY supported HDR/EXR/PFM/DDS/16-bit/8-bit panorama into linear RGBA16F capped to max_width (default 4096).
[[nodiscard]] bool load_hdri_image(const std::filesystem::path& path, HdriImage& out,
                                   std::string* out_error = nullptr, u32 max_width = 4096u);

} // namespace nova::renderer
