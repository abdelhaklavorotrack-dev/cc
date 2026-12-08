#include "nova/renderer/ui_overlay.hpp"

#include "nova/core/log.hpp"
#include "nova/renderer/asset_exporter.hpp"
#include "ui_font_raster.hpp"
#include "ui_msdf_font.hpp"
#include "ui_sdf_icons.hpp"

#include "ui_spv.hpp"

#include <stb_easy_font.h>
#include <stb_image.h>
#define STB_TRUETYPE_IMPLEMENTATION
#include <stb_truetype.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <limits>
#include <span>
#include <string_view>
#include <vector>

namespace nova::renderer {

bool load_image_file(const std::string& path, ImageData& out) {
    int w = 0, h = 0, ch = 0;
    unsigned char* pixels = stbi_load(path.c_str(), &w, &h, &ch, 4);
    if (!pixels || w <= 0 || h <= 0) {
        if (pixels) stbi_image_free(pixels);
        return false;
    }
    out.width = static_cast<u32>(w);
    out.height = static_cast<u32>(h);
    out.rgba.assign(pixels, pixels + static_cast<usize>(w) * static_cast<usize>(h) * 4);
    stbi_image_free(pixels);
    return true;
}

UiOverlay::UiOverlay(rhi::Device& device) : device_(device) {
    vs_ = device_.create_shader({ui_spv, "uiVS", rhi::ShaderStage::Vertex});
    fs_ = device_.create_shader({ui_spv, "uiFS", rhi::ShaderStage::Fragment});
    if (!vs_.valid() || !fs_.valid()) {
        NOVA_ERROR("UI", "failed to create UI shaders");
        return;
    }

    rhi::GraphicsPipelineDesc desc;
    desc.vertex_shader = vs_;
    desc.fragment_shader = fs_;
    desc.vertex_stride = sizeof(UiVertex);
    desc.attributes = {
        {0, rhi::VertexFormat::Float2, static_cast<u32>(offsetof(UiVertex, x))},
        {1, rhi::VertexFormat::Float2, static_cast<u32>(offsetof(UiVertex, u))},
        {2, rhi::VertexFormat::Float4, static_cast<u32>(offsetof(UiVertex, r))},
    };
    desc.push_constant_size = 16;
    // Material sampler enables trilinear mip filtering (essential for razor-sharp 2x Retina UI downsampling!).
    desc.bindings = {{0, rhi::BindingType::SampledTexture, rhi::Filter::Material}};
    desc.cull = rhi::CullMode::None;
    desc.depth_test = false;
    desc.depth_write = false;
    desc.alpha_blend = true;
    desc.color_format = rhi::Format::BackBuffer;
    desc.depth_format = rhi::Format::Undefined;
    pipeline_ = device_.create_graphics_pipeline(desc);

    const u8 white[4] = {255, 255, 255, 255};
    white_tex_ = device_.create_texture({1, 1, rhi::Format::RGBA8_Unorm, false, true, white, false});

    bake_font();

    const u32 frames = std::max(1u, device_.frames_in_flight());
    constexpr usize initial_vertex_capacity = 65536;
    constexpr usize initial_index_capacity = 131072;
    vbufs_.resize(frames);
    ibufs_.resize(frames);
    vbuf_caps_.assign(frames, initial_vertex_capacity);
    ibuf_caps_.assign(frames, initial_index_capacity);
    slot_geo_hash_.assign(frames, 0ull);
    slot_vcount_.assign(frames, 0u);
    slot_icount_.assign(frames, 0u);
    for (u32 i = 0; i < frames; ++i) {
        vbufs_[i] = device_.create_buffer({initial_vertex_capacity * sizeof(UiVertex), rhi::BufferUsage::Vertex});
        ibufs_[i] = device_.create_buffer({initial_index_capacity * sizeof(u32), rhi::BufferUsage::Index});
    }

    const bool buffers_valid = !vbufs_.empty() && !ibufs_.empty() &&
                               std::all_of(vbufs_.begin(), vbufs_.end(), [](rhi::BufferHandle b) { return b.valid(); }) &&
                               std::all_of(ibufs_.begin(), ibufs_.end(), [](rhi::BufferHandle b) { return b.valid(); });
    valid_ = pipeline_.valid() && white_tex_.valid() && buffers_valid;
    if (valid_) {
        NOVA_INFO("UI", "NOVA UI Rendering v2 ready (TrueType font: {} | MSDF: {} | SDF Icons: {})",
                  has_ttf_ ? "Segoe UI" : "built-in",
                  has_msdf_ ? "ON" : "OFF",
                  sdf_icon_tex_.valid() ? "43x64px" : "fallback");
    }
}

UiOverlay::~UiOverlay() {
    for (auto b : vbufs_) device_.destroy(b);
    for (auto b : ibufs_) device_.destroy(b);
    for (auto& [k, f] : faces_) {
        (void)k;
        device_.destroy(f.tex);
    }
    device_.destroy(msdf_font_tex_);
    device_.destroy(arabic_font_tex_);
    device_.destroy(sdf_icon_tex_);
    device_.destroy(white_tex_);
    device_.destroy(pipeline_);
    device_.destroy(vs_);
    device_.destroy(fs_);
}

void UiOverlay::bake_font() {
    auto load_first_ttf = [](std::span<const char* const> paths) -> std::vector<u8> {
        for (const char* p : paths) {
            std::error_code ec;
            if (!std::filesystem::exists(p, ec)) continue;
            std::FILE* f = std::fopen(p, "rb");
            if (!f) continue;
            std::fseek(f, 0, SEEK_END);
            const long sz = std::ftell(f);
            std::fseek(f, 0, SEEK_SET);
            if (sz > 1024) {
                std::vector<u8> buf(static_cast<usize>(sz));
                if (std::fread(buf.data(), 1, buf.size(), f) == buf.size()) {
                    std::fclose(f);
                    return buf;
                }
            }
            std::fclose(f);
        }
        return {};
    };

    // Bundled UI typeface (Inter, SIL OFL 1.1): the same family modern DCC tools use. Clean, open shapes that stay
    // legible at 10-12 px. Looked up next to the working directory and a few parents (repo / build / dist runs).
    // Set NOVA_UI_FONT=system to go back to the OS font.
    auto load_bundled = [&](const char* file) -> std::vector<u8> {
        const char* env = std::getenv("NOVA_UI_FONT");
        if (env && std::string_view(env) == "system") return {};
        std::error_code ec;
        std::filesystem::path base = std::filesystem::current_path(ec);
        for (int up = 0; up < 5 && !base.empty(); ++up) {
            const std::filesystem::path cand = base / "assets" / "ui" / "fonts" / file;
            const std::string s = cand.string();
            const std::array<const char*, 1> one = {s.c_str()};
            std::vector<u8> d = load_first_ttf(one);
            if (!d.empty()) return d;
            if (!base.has_parent_path() || base.parent_path() == base) break;
            base = base.parent_path();
        }
        return {};
    };
    auto cap_ratio_of = [](const std::vector<u8>& ttf) -> f32 {
        if (ttf.empty()) return 0.70f;
        stbtt_fontinfo info{};
        if (!stbtt_InitFont(&info, ttf.data(), stbtt_GetFontOffsetForIndex(ttf.data(), 0))) return 0.70f;
        int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
        if (!stbtt_GetCodepointBox(&info, 'M', &x0, &y0, &x1, &y1) || y1 <= y0) return 0.70f;
        const f32 r = static_cast<f32>(y1 - y0) * stbtt_ScaleForMappingEmToPixels(&info, 1.0f);
        return (r > 0.2f && r < 1.5f) ? r : 0.70f;
    };
    std::vector<u8> inter_reg = load_bundled("Inter-Regular.ttf");
    const bool use_bundled = !inter_reg.empty();
    if (use_bundled) {
        use_gdi_ = false;
        ttf_regular_ = std::move(inter_reg);
        ttf_semibold_ = load_bundled("Inter-SemiBold.ttf");
        if (ttf_semibold_.empty()) ttf_semibold_ = ttf_regular_;
        cap_ratio_regular_ = cap_ratio_of(ttf_regular_);
        cap_ratio_semibold_ = cap_ratio_of(ttf_semibold_);
        NOVA_INFO("UI", "UI font: bundled Inter");
    }

    detail::RasterFace ref_reg{}, ref_semi{};
    if (use_bundled) {
        // already set up above
    } else if (detail::rasterize_face_gdi(100, false, ref_reg) && ref_reg.ok && ref_reg.cap_px > 0) {
        use_gdi_ = true;
        cap_ratio_regular_ = static_cast<f32>(ref_reg.cap_px) / 100.0f;
        if (detail::rasterize_face_gdi(100, true, ref_semi) && ref_semi.ok && ref_semi.cap_px > 0) {
            cap_ratio_semibold_ = static_cast<f32>(ref_semi.cap_px) / 100.0f;
        } else {
            cap_ratio_semibold_ = cap_ratio_regular_;
        }
    } else {
        use_gdi_ = false;
#ifdef _WIN32
        NOVA_ERROR("UI", "GDI rasterize_face_gdi failed for Segoe UI; falling back to stb_truetype");
#endif
        const std::array<const char*, 5> semi_paths = {
            "C:/Windows/Fonts/seguisb.ttf",
            "C:/Windows/Fonts/segoeui.ttf",
            "C:/Windows/Fonts/arialbd.ttf",
            "C:/Windows/Fonts/consolab.ttf",
            "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
        };
        const std::array<const char*, 4> body_paths = {
            "C:/Windows/Fonts/segoeui.ttf",
            "C:/Windows/Fonts/seguisb.ttf",
            "C:/Windows/Fonts/arial.ttf",
            "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        };
        ttf_semibold_ = load_first_ttf(semi_paths);
        ttf_regular_  = load_first_ttf(body_paths);
        if (ttf_regular_.empty()) ttf_regular_ = ttf_semibold_;

        auto measure_cap_ratio = [](const std::vector<u8>& ttf) -> f32 {
            if (ttf.empty()) return 0.70f;
            stbtt_fontinfo info{};
            if (!stbtt_InitFont(&info, ttf.data(), stbtt_GetFontOffsetForIndex(ttf.data(), 0))) return 0.70f;
            int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
            if (!stbtt_GetCodepointBox(&info, 'M', &x0, &y0, &x1, &y1) || y1 <= y0) return 0.70f;
            const f32 scale1 = stbtt_ScaleForMappingEmToPixels(&info, 1.0f);
            const f32 ratio = static_cast<f32>(y1 - y0) * scale1;
            return (ratio > 0.2f && ratio < 1.5f) ? ratio : 0.70f;
        };
        cap_ratio_regular_  = measure_cap_ratio(ttf_regular_);
        cap_ratio_semibold_ = measure_cap_ratio(ttf_semibold_.empty() ? ttf_regular_ : ttf_semibold_);
    }

    has_ttf_ = use_gdi_ || !ttf_regular_.empty();
    if (has_ttf_) {
        for (int px = 10; px <= 16; ++px) {
            (void)face_for(static_cast<f32>(px));
        }
        (void)face_for(20.0f);
    }

    // NOVA UI Rendering v2: Bake Analytic 43-icon SDF Atlas (512x384, 64px cells, mipmaps=false)
    {
        const detail::SdfIconAtlas icon_atlas = detail::bake_sdf_icon_atlas();
        if (icon_atlas.image.width > 0u && icon_atlas.image.height > 0u) {
            sdf_icon_tex_ = device_.create_texture({icon_atlas.image.width, icon_atlas.image.height,
                                                    rhi::Format::RGBA8_Unorm, false, true,
                                                    icon_atlas.image.rgba.data(), false});
            for (u32 i = 0; i < detail::SdfIconAtlas::kIconCount; ++i) {
                sdf_icon_uvs_[i] = {icon_atlas.uvs[i].u0, icon_atlas.uvs[i].v0,
                                    icon_atlas.uvs[i].u1, icon_atlas.uvs[i].v1};
            }
            if (std::getenv("NOVA_DUMP_FONT_ATLAS")) {
                ImageData vis = icon_atlas.image;
                for (usize p = 0; p < static_cast<usize>(vis.width) * vis.height; ++p) {
                    const u8 a = vis.rgba[p * 4u + 3u];
                    const u8 c = (a >= 128u) ? 255u : 0u;
                    vis.rgba[p * 4u + 0u] = c;
                    vis.rgba[p * 4u + 1u] = c;
                    vis.rgba[p * 4u + 2u] = c;
                    vis.rgba[p * 4u + 3u] = 255u;
                }
                (void)save_image_png(
                    "C:/Users/ipiou/.gemini/antigravity/brain/5977e963-f92e-4c0f-907b-0ef6d6ac9d93/scratch/sdf_icons.png",
                    vis);
            }
        }
    }

    // NOVA UI Rendering v2: Bake 3-Channel MSDF Display Font Atlas (512x512, mipmaps=false) for >20px headers/zoom
    {
        const std::array<const char*, 5> msdf_paths = {
            "C:/Windows/Fonts/seguisb.ttf",
            "C:/Windows/Fonts/segoeui.ttf",
            "C:/Windows/Fonts/arialbd.ttf",
            "C:/Windows/Fonts/consolab.ttf",
            "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
        };
        const std::vector<u8> msdf_ttf = !ttf_semibold_.empty() ? ttf_semibold_ : load_first_ttf(msdf_paths);
        if (!msdf_ttf.empty()) {
            const detail::MsdfFontAtlas ma = detail::bake_msdf_font_atlas(msdf_ttf);
            if (ma.ok) {
                msdf_font_tex_ = device_.create_texture({ma.image.width, ma.image.height,
                                                         rhi::Format::RGBA8_Unorm, false, true,
                                                         ma.image.rgba.data(), false});
                if (msdf_font_tex_.valid()) {
                    msdf_base_px_ = ma.base_px;
                    msdf_ascent_  = ma.ascent;
                    for (int i = 0; i < 96; ++i) {
                        const auto& mg = ma.glyphs[static_cast<usize>(i)];
                        msdf_glyphs_[i] = {mg.x0, mg.y0, mg.x1, mg.y1, mg.u0, mg.v0, mg.u1, mg.v1, mg.advance};
                    }
                    has_msdf_ = true;
                    if (std::getenv("NOVA_DUMP_FONT_ATLAS")) {
                        (void)save_image_png(
                            "C:/Users/ipiou/.gemini/antigravity/brain/5977e963-f92e-4c0f-907b-0ef6d6ac9d93/scratch/msdf_font.png",
                            ma.image);
                    }
                }
            }
        }
    }

    // Arabic Presentation Forms-B + Arabic Digits/Punctuation TrueType Atlas (512x512, crisp connected RTL rendering!)
    {
        const std::array<const char*, 5> ar_paths = {
            "C:/Windows/Fonts/segoeui.ttf",
            "C:/Windows/Fonts/tahoma.ttf",
            "C:/Windows/Fonts/arial.ttf",
            "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
            "/usr/share/fonts/truetype/noto/NotoSansArabic-Regular.ttf",
        };
        const std::vector<u8> ar_ttf = load_first_ttf(ar_paths);
        stbtt_fontinfo info{};
        if (!ar_ttf.empty() && stbtt_InitFont(&info, ar_ttf.data(), stbtt_GetFontOffsetForIndex(ar_ttf.data(), 0))) {
            std::vector<u32> cps;
            cps.reserve(220);
            for (u32 c = 0xFE80u; c <= 0xFEFCu; ++c) cps.push_back(c); // Presentation Forms-B
            for (u32 c = 0x0621u; c <= 0x064Au; ++c) cps.push_back(c); // Base Arabic fallback
            for (u32 c = 0x0660u; c <= 0x0669u; ++c) cps.push_back(c); // Arabic-Indic digits
            cps.push_back(0x060Cu); // Arabic comma
            cps.push_back(0x061Bu); // Arabic semicolon
            cps.push_back(0x061Fu); // Arabic question mark
            cps.push_back(0x0640u); // Tatweel

            constexpr u32 kAW = 512u, kAH = 512u;
            const f32 em_px = 32.0f;
            const f32 scale = stbtt_ScaleForPixelHeight(&info, em_px);
            int asc = 0, desc = 0, lgap = 0;
            stbtt_GetFontVMetrics(&info, &asc, &desc, &lgap);
            arabic_base_px_ = em_px * 0.72f;
            arabic_ascent_ = static_cast<f32>(asc) * scale;

            std::vector<u8> rgba(static_cast<usize>(kAW) * kAH * 4u, 0u);
            u32 pen_x = 2u, pen_y = 2u, row_h = 0u;
            arabic_glyphs_.clear();
            for (u32 cp : cps) {
                const int gi = stbtt_FindGlyphIndex(&info, static_cast<int>(cp));
                if (gi == 0) continue;
                int adv = 0, lsb = 0, x0 = 0, y0 = 0, x1 = 0, y1 = 0;
                stbtt_GetGlyphHMetrics(&info, gi, &adv, &lsb);
                stbtt_GetGlyphBitmapBox(&info, gi, scale, scale, &x0, &y0, &x1, &y1);
                const u32 gw = static_cast<u32>(std::max(0, x1 - x0));
                const u32 gh = static_cast<u32>(std::max(0, y1 - y0));
                Glyph g{};
                g.advance = static_cast<f32>(adv) * scale;
                if (gw > 0u && gh > 0u && gw + 4u < kAW) {
                    if (pen_x + gw + 2u >= kAW) {
                        pen_x = 2u;
                        pen_y += row_h + 2u;
                        row_h = 0u;
                    }
                    if (pen_y + gh + 2u < kAH) {
                        std::vector<u8> bm(static_cast<usize>(gw) * gh, 0u);
                        stbtt_MakeGlyphBitmap(&info, bm.data(), static_cast<int>(gw), static_cast<int>(gh),
                                              static_cast<int>(gw), scale, scale, gi);
                        for (u32 yy = 0u; yy < gh; ++yy) {
                            for (u32 xx = 0u; xx < gw; ++xx) {
                                const usize dst = (static_cast<usize>(pen_y + yy) * kAW + (pen_x + xx)) * 4u;
                                rgba[dst + 0u] = 255u;
                                rgba[dst + 1u] = 255u;
                                rgba[dst + 2u] = 255u;
                                rgba[dst + 3u] = bm[static_cast<usize>(yy) * gw + xx];
                            }
                        }
                        g.x0 = static_cast<f32>(x0);
                        g.y0 = static_cast<f32>(y0);
                        g.x1 = static_cast<f32>(x1);
                        g.y1 = static_cast<f32>(y1);
                        g.u0 = static_cast<f32>(pen_x) / static_cast<f32>(kAW);
                        g.v0 = static_cast<f32>(pen_y) / static_cast<f32>(kAH);
                        g.u1 = static_cast<f32>(pen_x + gw) / static_cast<f32>(kAW);
                        g.v1 = static_cast<f32>(pen_y + gh) / static_cast<f32>(kAH);
                        pen_x += gw + 2u;
                        row_h = std::max(row_h, gh);
                    }
                }
                arabic_glyphs_.emplace(cp, g);
            }
            if (!arabic_glyphs_.empty()) {
                arabic_font_tex_ = device_.create_texture({kAW, kAH, rhi::Format::RGBA8_Unorm,
                                                           false, true, rgba.data(), false});
                has_arabic_font_ = arabic_font_tex_.valid();
            }
        }
    }
}

const UiOverlay::FontFace* UiOverlay::face_for(f32 size_px) const {
    if (!has_ttf_) return nullptr;
    const bool semibold = size_px > 18.5f;
    const int key_px = std::clamp(static_cast<int>(std::lround(size_px)), 6, 96);
    const int key = key_px * 2 + (semibold ? 1 : 0);
    if (const auto it = faces_.find(key); it != faces_.end()) {
        return it->second.tex.valid() ? &it->second : nullptr;
    }
    FontFace face{};
    (void)bake_face(key_px, semibold, face);
    auto [ins, _] = faces_.emplace(key, std::move(face));
    return ins->second.tex.valid() ? &ins->second : nullptr;
}

bool UiOverlay::bake_face(int key_px, bool semibold, FontFace& out) const {
    const f32 cap_ratio = semibold ? cap_ratio_semibold_ : cap_ratio_regular_;
    const int em_px = std::max(5, static_cast<int>(std::lround((static_cast<f32>(key_px) / 1.24f) / std::max(cap_ratio, 0.2f))));

    detail::RasterFace rf{};
    if (use_gdi_) {
        if (!detail::rasterize_face_gdi(em_px, semibold, rf) || !rf.ok) {
            return false;
        }
    } else {
        const std::vector<u8>& ttf = (semibold && !ttf_semibold_.empty()) ? ttf_semibold_ : ttf_regular_;
        if (ttf.empty()) return false;
        stbtt_fontinfo info{};
        if (!stbtt_InitFont(&info, ttf.data(), stbtt_GetFontOffsetForIndex(ttf.data(), 0))) return false;
        const f32 scale = stbtt_ScaleForMappingEmToPixels(&info, static_cast<f32>(em_px));
        for (int idx = 0; idx < 96; ++idx) {
            const int ch = 32 + idx;
            int adv = 0, lsb = 0;
            stbtt_GetCodepointHMetrics(&info, ch, &adv, &lsb);
            detail::RasterGlyph& g = rf.glyphs[static_cast<usize>(idx)];
            g.advance = static_cast<int>(std::lround(static_cast<f32>(adv) * scale));
            int w = 0, h = 0, xoff = 0, yoff = 0;
            unsigned char* bmp = stbtt_GetCodepointBitmap(&info, 0.0f, scale, ch, &w, &h, &xoff, &yoff);
            if (bmp) {
                if (w > 0 && h > 0) {
                    g.x0 = xoff;
                    g.y0 = yoff;
                    g.w = w;
                    g.h = h;
                    g.alpha.assign(bmp, bmp + static_cast<usize>(w) * static_cast<usize>(h));
                    for (u8& a : g.alpha) {
                        const f32 c = static_cast<f32>(a) / 255.0f;
                        a = static_cast<u8>(std::lround(std::pow(c, 0.80f) * 255.0f));
                    }
                }
                stbtt_FreeBitmap(bmp, nullptr);
            }
        }
        rf.cap_px = rf.glyphs['M' - 32].h;
        rf.ok = (rf.cap_px > 0);
        if (!rf.ok) return false;
    }

    const int atlas_w = (em_px > 40) ? 1024 : 512;
    constexpr int kPad = 2;
    int cursor_x = kPad;
    int cursor_y = kPad;
    int row_h = 0;
    std::array<int, 96> gx{}, gy{};
    for (int i = 0; i < 96; ++i) {
        const auto& g = rf.glyphs[static_cast<usize>(i)];
        if (g.w <= 0 || g.h <= 0) continue;
        if (cursor_x + g.w + kPad > atlas_w) {
            cursor_x = kPad;
            cursor_y += row_h + kPad;
            row_h = 0;
        }
        gx[static_cast<usize>(i)] = cursor_x;
        gy[static_cast<usize>(i)] = cursor_y;
        cursor_x += g.w + kPad;
        row_h = std::max(row_h, g.h);
    }

    const int req_h = cursor_y + row_h + kPad;
    int atlas_h = 32;
    while (atlas_h < req_h) atlas_h *= 2;

    std::vector<u8> rgba(static_cast<usize>(atlas_w) * static_cast<usize>(atlas_h) * 4u, 255u);
    for (usize k = 3u; k < rgba.size(); k += 4u) {
        rgba[k] = 0u;
    }

    // sRGB-calibrated alpha gamma (1.38) compensates for linear-space blending of light text on dark chrome
    // so Segoe UI stays slender, crisp, and razor-sharp instead of optically fattened!
    constexpr f32 kTextAlphaGamma = 1.38f;
    for (int i = 0; i < 96; ++i) {
        const auto& g = rf.glyphs[static_cast<usize>(i)];
        if (g.w <= 0 || g.h <= 0 || g.alpha.empty()) continue;
        const int px = gx[static_cast<usize>(i)];
        const int py = gy[static_cast<usize>(i)];
        for (int row = 0; row < g.h; ++row) {
            for (int col = 0; col < g.w; ++col) {
                const u8 raw_a = g.alpha[static_cast<usize>(row) * static_cast<usize>(g.w) + static_cast<usize>(col)];
                const u8 out_a = (kTextAlphaGamma == 1.0f)
                                     ? raw_a
                                     : static_cast<u8>(std::clamp(
                                           std::pow(static_cast<f32>(raw_a) * (1.0f / 255.0f), kTextAlphaGamma) * 255.0f + 0.5f,
                                           0.0f, 255.0f));
                const usize dst = (static_cast<usize>(py + row) * static_cast<usize>(atlas_w) + static_cast<usize>(px + col)) * 4u;
                rgba[dst + 3u] = out_a;
            }
        }
    }

    if (key_px == 13 && !semibold && std::getenv("NOVA_DUMP_FONT_ATLAS")) {
        ImageData vis{};
        vis.width = static_cast<u32>(atlas_w);
        vis.height = static_cast<u32>(atlas_h);
        vis.rgba.resize(rgba.size(), 255u);
        for (usize p = 0; p < static_cast<usize>(atlas_w) * static_cast<usize>(atlas_h); ++p) {
            const u8 a = rgba[p * 4u + 3u];
            vis.rgba[p * 4u + 0u] = a;
            vis.rgba[p * 4u + 1u] = a;
            vis.rgba[p * 4u + 2u] = a;
            vis.rgba[p * 4u + 3u] = 255u;
        }
        (void)save_image_png(
            "C:/Users/ipiou/.gemini/antigravity/brain/5977e963-f92e-4c0f-907b-0ef6d6ac9d93/scratch/font_atlas_13.png",
            vis);
    }

    out.tex = device_.create_texture({static_cast<u32>(atlas_w), static_cast<u32>(atlas_h),
                                      rhi::Format::RGBA8_Unorm, false, true, rgba.data(), false});
    if (!out.tex.valid()) {
        return false;
    }

    const f32 inv_w = 1.0f / static_cast<f32>(atlas_w);
    const f32 inv_h = 1.0f / static_cast<f32>(atlas_h);
    for (int i = 0; i < 96; ++i) {
        const auto& g = rf.glyphs[static_cast<usize>(i)];
        const int px = gx[static_cast<usize>(i)];
        const int py = gy[static_cast<usize>(i)];
        out.glyphs[i] = {
            static_cast<f32>(g.x0),
            static_cast<f32>(g.y0),
            static_cast<f32>(g.x0 + g.w),
            static_cast<f32>(g.y0 + g.h),
            static_cast<f32>(px) * inv_w,
            static_cast<f32>(py) * inv_h,
            static_cast<f32>(px + g.w) * inv_w,
            static_cast<f32>(py + g.h) * inv_h,
            static_cast<f32>(g.advance),
        };
    }

    const f32 cap_px = (rf.cap_px > 0) ? static_cast<f32>(rf.cap_px)
                                       : (static_cast<f32>(key_px) / 1.24f);
    out.ascent = cap_px + (static_cast<f32>(key_px) - cap_px) * 0.46f;
    return true;
}

void UiOverlay::begin(u32 screen_width, u32 screen_height) {
    screen_w_ = std::max(1u, screen_width);
    screen_h_ = std::max(1u, screen_height);
    vertices_.clear();
    indices_.clear();
    batches_.clear();
    clip_stack_.clear();
    clip_stack_.push_back({0, 0, screen_w_, screen_h_});
}

void UiOverlay::push_clip(f32 x, f32 y, f32 w, f32 h) {
    const ClipRect parent = clip_stack_.empty() ? ClipRect{0, 0, screen_w_, screen_h_} : clip_stack_.back();
    const i32 nx0 = std::clamp(static_cast<i32>(std::floor(x)), parent.x, parent.x + static_cast<i32>(parent.w));
    const i32 ny0 = std::clamp(static_cast<i32>(std::floor(y)), parent.y, parent.y + static_cast<i32>(parent.h));
    const i32 nx1 = std::clamp(static_cast<i32>(std::ceil(x + std::max(0.0f, w))), parent.x, parent.x + static_cast<i32>(parent.w));
    const i32 ny1 = std::clamp(static_cast<i32>(std::ceil(y + std::max(0.0f, h))), parent.y, parent.y + static_cast<i32>(parent.h));
    clip_stack_.push_back({nx0, ny0, static_cast<u32>(std::max(0, nx1 - nx0)), static_cast<u32>(std::max(0, ny1 - ny0))});
}

void UiOverlay::pop_clip() {
    if (clip_stack_.size() > 1u) {
        clip_stack_.pop_back();
    }
}

void UiOverlay::ensure_batch(rhi::TextureHandle tex, BatchMode mode, f32 px_range) {
    if (!tex.valid()) {
        tex = white_tex_;
        mode = BatchMode::Standard;
        px_range = 0.0f;
    }
    const ClipRect cur_clip = clip_stack_.empty() ? ClipRect{0, 0, screen_w_, screen_h_} : clip_stack_.back();
    if (batches_.empty() || batches_.back().texture != tex || !(batches_.back().clip == cur_clip) ||
        batches_.back().mode != mode) {
        batches_.push_back({tex, cur_clip, static_cast<u32>(indices_.size()), 0, mode, px_range});
    }
}

void UiOverlay::push_quad(f32 x0, f32 y0, f32 x1, f32 y1, f32 u0, f32 v0, f32 u1, f32 v1, const math::Vec4& col) {
    const u32 base = static_cast<u32>(vertices_.size());
    vertices_.push_back({x0, y0, u0, v0, col.x, col.y, col.z, col.w});
    vertices_.push_back({x1, y0, u1, v0, col.x, col.y, col.z, col.w});
    vertices_.push_back({x1, y1, u1, v1, col.x, col.y, col.z, col.w});
    vertices_.push_back({x0, y1, u0, v1, col.x, col.y, col.z, col.w});
    indices_.insert(indices_.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
    batches_.back().index_count += 6;
}

void UiOverlay::rect(f32 x, f32 y, f32 w, f32 h, const math::Vec4& col) {
    if (w <= 0.0f || h <= 0.0f || col.w <= 0.001f) return;
    ensure_batch(white_tex_);
    // Invariant pixel snapping: snap origin and size separately so animated/scrolling rects never wobble by +-1px!
    const f32 x0 = std::floor(x + 0.5f);
    const f32 y0 = std::floor(y + 0.5f);
    const f32 sw = std::max(w >= 0.2f ? 1.0f : 0.0f, std::floor(w + 0.5f));
    const f32 sh = std::max(h >= 0.2f ? 1.0f : 0.0f, std::floor(h + 0.5f));
    push_quad(x0, y0, x0 + sw, y0 + sh, 0, 0, 1, 1, col);
}

void UiOverlay::rect_gradient(f32 x, f32 y, f32 w, f32 h, const math::Vec4& top_col, const math::Vec4& bot_col) {
    if (w <= 0.0f || h <= 0.0f || (top_col.w <= 0.001f && bot_col.w <= 0.001f)) return;
    ensure_batch(white_tex_);
    const f32 x0 = std::floor(x + 0.5f);
    const f32 y0 = std::floor(y + 0.5f);
    const f32 x1 = x0 + std::max(1.0f, std::floor(w + 0.5f));
    const f32 y1 = y0 + std::max(1.0f, std::floor(h + 0.5f));
    const u32 base = static_cast<u32>(vertices_.size());
    vertices_.push_back({x0, y0, 0, 0, top_col.x, top_col.y, top_col.z, top_col.w});
    vertices_.push_back({x1, y0, 1, 0, top_col.x, top_col.y, top_col.z, top_col.w});
    vertices_.push_back({x1, y1, 1, 1, bot_col.x, bot_col.y, bot_col.z, bot_col.w});
    vertices_.push_back({x0, y1, 0, 1, bot_col.x, bot_col.y, bot_col.z, bot_col.w});
    indices_.insert(indices_.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
    batches_.back().index_count += 6;
}

void UiOverlay::rect_gradient_h(f32 x, f32 y, f32 w, f32 h, const math::Vec4& left_col, const math::Vec4& right_col) {
    if (w <= 0.0f || h <= 0.0f || (left_col.w <= 0.001f && right_col.w <= 0.001f)) return;
    ensure_batch(white_tex_);
    const f32 x0 = std::floor(x + 0.5f);
    const f32 y0 = std::floor(y + 0.5f);
    const f32 x1 = x0 + std::max(1.0f, std::floor(w + 0.5f));
    const f32 y1 = y0 + std::max(1.0f, std::floor(h + 0.5f));
    const u32 base = static_cast<u32>(vertices_.size());
    vertices_.push_back({x0, y0, 0, 0, left_col.x, left_col.y, left_col.z, left_col.w});
    vertices_.push_back({x1, y0, 1, 0, right_col.x, right_col.y, right_col.z, right_col.w});
    vertices_.push_back({x1, y1, 1, 1, right_col.x, right_col.y, right_col.z, right_col.w});
    vertices_.push_back({x0, y1, 0, 1, left_col.x, left_col.y, left_col.z, left_col.w});
    indices_.insert(indices_.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
    batches_.back().index_count += 6;
}

void UiOverlay::rect_outline(f32 x, f32 y, f32 w, f32 h, f32 t, const math::Vec4& col) {
    const f32 x0 = std::floor(x + 0.5f);
    const f32 y0 = std::floor(y + 0.5f);
    const f32 sw = std::max(1.0f, std::floor(x + w + 0.5f) - x0);
    const f32 sh = std::max(1.0f, std::floor(y + h + 0.5f) - y0);
    const f32 st = std::max(1.0f, std::round(t));
    rect(x0, y0, sw, st, col);
    rect(x0, y0 + sh - st, sw, st, col);
    rect(x0, y0 + st, st, sh - 2.0f * st, col);
    rect(x0 + sw - st, y0 + st, st, sh - 2.0f * st, col);
}

namespace {

// Clockwise rounded-rect ring: top-right -> bottom-right -> bottom-left -> top-left corners.
// Every ring built with the same `segs` has the same vertex count, so rings can be stitched pairwise.
void build_round_ring(f32 rx, f32 ry, f32 rw, f32 rh, f32 rad, int segs, std::vector<math::Vec2>& pts) {
    pts.clear();
    rad = std::max(0.0f, rad);
    const f32 cx[4] = {rx + rw - rad, rx + rw - rad, rx + rad, rx + rad};
    const f32 cy[4] = {ry + rad, ry + rh - rad, ry + rh - rad, ry + rad};
    const f32 start_a[4] = {-math::kPi * 0.5f, 0.0f, math::kPi * 0.5f, math::kPi};
    for (int c = 0; c < 4; ++c) {
        for (int s = 0; s <= segs; ++s) {
            const f32 a = start_a[c] + (static_cast<f32>(s) / static_cast<f32>(segs)) * (math::kPi * 0.5f);
            pts.push_back({cx[c] + std::cos(a) * rad, cy[c] + std::sin(a) * rad});
        }
    }
}

[[nodiscard]] int corner_segments(f32 radius) noexcept {
    // ~1 segment per 1.6px of arc radius: smooth 10px panels, cheap 3px chips.
    return std::clamp(static_cast<int>(std::ceil(radius * 0.6f)), 3, 12);
}

constexpr f32 kAaFeather = 0.55f; // crisp sub-pixel AA on rounded corners without foggy halo on straight edges!

} // namespace

// Stitches two equally-sized rings into a closed strip; ring `a` gets colour ca, ring `b` gets cb.
// Used for borders (same colour) and anti-aliasing feathers / shadow falloff (alpha -> 0).
void UiOverlay::stitch_rings(const std::vector<math::Vec2>& a, const math::Vec4& ca,
                             const std::vector<math::Vec2>& b, const math::Vec4& cb) {
    const u32 n = static_cast<u32>(std::min(a.size(), b.size()));
    if (n < 3u) return;
    const u32 base = static_cast<u32>(vertices_.size());
    for (u32 i = 0; i < n; ++i) {
        vertices_.push_back({a[i].x, a[i].y, 0.5f, 0.5f, ca.x, ca.y, ca.z, ca.w});
        vertices_.push_back({b[i].x, b[i].y, 0.5f, 0.5f, cb.x, cb.y, cb.z, cb.w});
    }
    for (u32 i = 0; i < n; ++i) {
        const u32 next = (i + 1) % n;
        const u32 a0 = base + i * 2, b0 = a0 + 1;
        const u32 a1 = base + next * 2, b1 = a1 + 1;
        indices_.insert(indices_.end(), {a0, a1, b1, a0, b1, b0});
        batches_.back().index_count += 6;
    }
}

void UiOverlay::rect_rounded(f32 x, f32 y, f32 w, f32 h, f32 radius, const math::Vec4& fill,
                             const math::Vec4& border, f32 border_w) {
    if (w <= 0.0f || h <= 0.0f) return;
    const bool has_fill = fill.w > 0.001f;
    const bool has_border = border.w > 0.001f && border_w > 0.0f;
    if (!has_fill && !has_border) return;
    // Pixel-snap panel origin and size independently so animated/scrolling cards never wobble by +-1px!
    const f32 x0 = std::floor(x + 0.5f);
    const f32 y0 = std::floor(y + 0.5f);
    w = std::max(1.0f, std::floor(w + 0.5f));
    h = std::max(1.0f, std::floor(h + 0.5f));
    x = x0;
    y = y0;
    if (has_border) border_w = (border_w < 1.55f) ? 1.0f : std::round(border_w);
    const f32 r = std::clamp(radius, 0.0f, std::min(w, h) * 0.5f);
    if (r < 1.5f) {
        rect(x, y, w, h, fill);
        if (has_border) rect_outline(x, y, w, h, border_w, border);
        return;
    }
    const int segs = corner_segments(r);

    // Reused per-thread scratch rings: zero heap traffic after the first frame.
    thread_local std::vector<math::Vec2> outer, inner, feather;
    build_round_ring(x, y, w, h, r, segs, outer);
    build_round_ring(x - kAaFeather, y - kAaFeather, w + 2.0f * kAaFeather, h + 2.0f * kAaFeather,
                     r + kAaFeather, segs, feather);

    ensure_batch(white_tex_);
    if (has_fill) {
        const u32 center_v = static_cast<u32>(vertices_.size());
        vertices_.push_back({x + w * 0.5f, y + h * 0.5f, 0.5f, 0.5f, fill.x, fill.y, fill.z, fill.w});
        for (const auto& pt : outer) {
            vertices_.push_back({pt.x, pt.y, 0.5f, 0.5f, fill.x, fill.y, fill.z, fill.w});
        }
        const u32 n = static_cast<u32>(outer.size());
        for (u32 i = 0; i < n; ++i) {
            indices_.insert(indices_.end(), {center_v, center_v + 1 + i, center_v + 1 + ((i + 1) % n)});
            batches_.back().index_count += 3;
        }
        if (!has_border) {
            const math::Vec4 clear{fill.x, fill.y, fill.z, 0.0f};
            stitch_rings(outer, fill, feather, clear);
        }
    }
    if (has_border) {
        const f32 ri = std::max(0.5f, r - border_w);
        build_round_ring(x + border_w, y + border_w, std::max(1.0f, w - 2.0f * border_w),
                         std::max(1.0f, h - 2.0f * border_w), ri, segs, inner);
        stitch_rings(outer, border, inner, border);
        const math::Vec4 clear{border.x, border.y, border.z, 0.0f};
        stitch_rings(outer, border, feather, clear);
    }
}

void UiOverlay::rect_shadow(f32 x, f32 y, f32 w, f32 h, f32 radius, f32 blur, const math::Vec4& col) {
    if (w <= 0.0f || h <= 0.0f || col.w <= 0.001f) return;
    blur = std::max(1.0f, blur);
    const f32 half = blur * 0.5f;
    // Core shrinks by half the blur, falloff extends half the blur outside -> visually centred on the box.
    const f32 cw = std::max(1.0f, w - blur), ch = std::max(1.0f, h - blur);
    const f32 cr = std::clamp(radius - half, 0.0f, std::min(cw, ch) * 0.5f);
    const int segs = corner_segments(radius + half);
    thread_local std::vector<math::Vec2> core, edge;
    build_round_ring(x + half, y + half, cw, ch, cr, segs, core);
    build_round_ring(x - half, y - half, w + blur, h + blur, cr + blur, segs, edge);

    ensure_batch(white_tex_);
    const u32 center_v = static_cast<u32>(vertices_.size());
    vertices_.push_back({x + w * 0.5f, y + h * 0.5f, 0.5f, 0.5f, col.x, col.y, col.z, col.w});
    for (const auto& pt : core) vertices_.push_back({pt.x, pt.y, 0.5f, 0.5f, col.x, col.y, col.z, col.w});
    const u32 n = static_cast<u32>(core.size());
    for (u32 i = 0; i < n; ++i) {
        indices_.insert(indices_.end(), {center_v, center_v + 1 + i, center_v + 1 + ((i + 1) % n)});
        batches_.back().index_count += 3;
    }
    const math::Vec4 clear{col.x, col.y, col.z, 0.0f};
    stitch_rings(core, col, edge, clear);
}

void UiOverlay::textured_rect(f32 x, f32 y, f32 w, f32 h, rhi::TextureHandle tex, const math::Vec4& tint) {
    textured_rect_uv(x, y, w, h, tex, 0.0f, 0.0f, 1.0f, 1.0f, tint);
}

void UiOverlay::textured_rect_uv(f32 x, f32 y, f32 w, f32 h, rhi::TextureHandle tex,
                                 f32 u0, f32 v0, f32 u1, f32 v1, const math::Vec4& tint) {
    if (w <= 0.0f || h <= 0.0f || tint.w <= 0.001f) return;
    ensure_batch(tex.valid() ? tex : white_tex_);
    // Invariant pixel snapping: constant pixel width/height even while smoothly sliding -> ZERO +-1px swim!
    const f32 x0 = std::floor(x + 0.5f);
    const f32 y0 = std::floor(y + 0.5f);
    const f32 sw = std::max(1.0f, std::floor(w + 0.5f));
    const f32 sh = std::max(1.0f, std::floor(h + 0.5f));
    push_quad(x0, y0, x0 + sw, y0 + sh, u0, v0, u1, v1, tint);
}

void UiOverlay::line(f32 x0, f32 y0, f32 x1, f32 y1, f32 thickness, const math::Vec4& col) {
    const f32 dx = x1 - x0, dy = y1 - y0;
    const f32 len = std::hypot(dx, dy);
    if (len < 0.25f || col.w <= 0.001f) return;
    // Axis-aligned horizontal/vertical strokes: crisp 1px hairline up to 1.55px so 1440p borders never bloat to 2px!
    if (std::abs(dy) < 0.02f) {
        const f32 t = (thickness < 1.55f) ? 1.0f : std::round(thickness);
        const f32 lx = std::min(x0, x1);
        rect(lx, y0 - t * 0.5f, std::abs(dx), t, col);
        return;
    }
    if (std::abs(dx) < 0.02f) {
        const f32 t = (thickness < 1.55f) ? 1.0f : std::round(thickness);
        const f32 ly = std::min(y0, y1);
        rect(x0 - t * 0.5f, ly, t, std::abs(dy), col);
        return;
    }
    // Sleek analytic AA feather on diagonal vector strokes (gizmos, wireframes, icons) without optical fattening!
    const f32 eff_t = std::max(0.65f, thickness * 0.88f);
    const f32 half_core = std::max(0.16f, (eff_t - 0.52f) * 0.5f);
    const f32 half_aa   = half_core + 0.44f;
    const f32 ux = -dy / len;
    const f32 uy =  dx / len;
    const f32 cx = ux * half_core, cy = uy * half_core;
    const f32 ax = ux * half_aa,   ay = uy * half_aa;
    ensure_batch(white_tex_);
    const u32 b = static_cast<u32>(vertices_.size());
    // 0: +aa0, 1: +aa1, 2: +core0, 3: +core1, 4: -core0, 5: -core1, 6: -aa0, 7: -aa1
    vertices_.push_back({x0 + ax, y0 + ay, 0, 0, col.x, col.y, col.z, 0.0f});
    vertices_.push_back({x1 + ax, y1 + ay, 1, 0, col.x, col.y, col.z, 0.0f});
    vertices_.push_back({x0 + cx, y0 + cy, 0, 0, col.x, col.y, col.z, col.w});
    vertices_.push_back({x1 + cx, y1 + cy, 1, 0, col.x, col.y, col.z, col.w});
    vertices_.push_back({x0 - cx, y0 - cy, 0, 1, col.x, col.y, col.z, col.w});
    vertices_.push_back({x1 - cx, y1 - cy, 1, 1, col.x, col.y, col.z, col.w});
    vertices_.push_back({x0 - ax, y0 - ay, 0, 1, col.x, col.y, col.z, 0.0f});
    vertices_.push_back({x1 - ax, y1 - ay, 1, 1, col.x, col.y, col.z, 0.0f});
    indices_.insert(indices_.end(), {
        b + 0, b + 1, b + 3,  b + 0, b + 3, b + 2, // top AA skirt
        b + 2, b + 3, b + 5,  b + 2, b + 5, b + 4, // opaque core
        b + 4, b + 5, b + 7,  b + 4, b + 7, b + 6, // bottom AA skirt
    });
    batches_.back().index_count += 18;
}

void UiOverlay::circle_filled(f32 cx, f32 cy, f32 r, const math::Vec4& col, int segments) {
    if (r <= 0.25f || col.w <= 0.001f) return;
    // Small dots need fewer segments, big knobs more; caller's value is the minimum.
    segments = std::clamp(std::max(segments, static_cast<int>(std::ceil(r * 2.2f))), 8, 64);
    ensure_batch(white_tex_);
    const u32 center = static_cast<u32>(vertices_.size());
    vertices_.push_back({cx, cy, 0.5f, 0.5f, col.x, col.y, col.z, col.w});
    for (int i = 0; i < segments; ++i) {
        const f32 a = (static_cast<f32>(i) / static_cast<f32>(segments)) * 2.0f * math::kPi;
        vertices_.push_back({cx + std::cos(a) * r, cy + std::sin(a) * r, 0.5f, 0.5f, col.x, col.y, col.z, col.w});
    }
    for (int i = 0; i < segments; ++i) {
        indices_.insert(indices_.end(), {center, center + 1 + static_cast<u32>(i),
                                         center + 1 + static_cast<u32>((i + 1) % segments)});
        batches_.back().index_count += 3;
    }
    // 1px anti-aliased rim
    const u32 rim = static_cast<u32>(vertices_.size());
    const f32 r1 = r + kAaFeather;
    for (int i = 0; i < segments; ++i) {
        const f32 a = (static_cast<f32>(i) / static_cast<f32>(segments)) * 2.0f * math::kPi;
        const f32 ca = std::cos(a), sa = std::sin(a);
        vertices_.push_back({cx + ca * r, cy + sa * r, 0.5f, 0.5f, col.x, col.y, col.z, col.w});
        vertices_.push_back({cx + ca * r1, cy + sa * r1, 0.5f, 0.5f, col.x, col.y, col.z, 0.0f});
    }
    for (int i = 0; i < segments; ++i) {
        const u32 next = static_cast<u32>((i + 1) % segments);
        const u32 i0 = rim + static_cast<u32>(i) * 2, o0 = i0 + 1;
        const u32 i1 = rim + next * 2, o1 = i1 + 1;
        indices_.insert(indices_.end(), {i0, i1, o1, i0, o1, o0});
        batches_.back().index_count += 6;
    }
}

void UiOverlay::circle_outline(f32 cx, f32 cy, f32 r, f32 thickness, const math::Vec4& col, int segments) {
    if (r <= 0.5f || col.w <= 0.001f) return;
    segments = std::clamp(std::max(segments, static_cast<int>(std::ceil(r * 2.4f))), 12, 64);
    ensure_batch(white_tex_);
    // Match line()'s analytic 0.55px AA feather on BOTH inner and outer edges for consistent icon stroke quality.
    const f32 half_core = std::max(0.28f, (thickness - 0.35f) * 0.5f);
    const f32 r_in_core  = std::max(0.15f, r - half_core);
    const f32 r_out_core = r + half_core;
    const f32 r_in_aa    = std::max(0.0f, r_in_core - kAaFeather);
    const f32 r_out_aa   = r_out_core + kAaFeather;
    const u32 base = static_cast<u32>(vertices_.size());
    for (int i = 0; i < segments; ++i) {
        const f32 a = (static_cast<f32>(i) / static_cast<f32>(segments)) * 2.0f * math::kPi;
        const f32 ca = std::cos(a), sa = std::sin(a);
        // 0: outer AA (alpha 0), 1: outer core, 2: inner core, 3: inner AA (alpha 0)
        vertices_.push_back({cx + ca * r_out_aa,   cy + sa * r_out_aa,   0.5f, 0.5f, col.x, col.y, col.z, 0.0f});
        vertices_.push_back({cx + ca * r_out_core, cy + sa * r_out_core, 0.5f, 0.5f, col.x, col.y, col.z, col.w});
        vertices_.push_back({cx + ca * r_in_core,  cy + sa * r_in_core,  0.5f, 0.5f, col.x, col.y, col.z, col.w});
        vertices_.push_back({cx + ca * r_in_aa,    cy + sa * r_in_aa,    0.5f, 0.5f, col.x, col.y, col.z, 0.0f});
    }
    for (int i = 0; i < segments; ++i) {
        const u32 next = static_cast<u32>((i + 1) % segments);
        const u32 c0 = base + static_cast<u32>(i) * 4u;
        const u32 c1 = base + next * 4u;
        indices_.insert(indices_.end(), {
            c0 + 0, c1 + 0, c1 + 1,  c0 + 0, c1 + 1, c0 + 1, // outer AA skirt
            c0 + 1, c1 + 1, c1 + 2,  c0 + 1, c1 + 2, c0 + 2, // opaque ring core
            c0 + 2, c1 + 2, c1 + 3,  c0 + 2, c1 + 3, c0 + 3, // inner AA skirt
        });
        batches_.back().index_count += 18;
    }
}

void UiOverlay::triangle(f32 x0, f32 y0, f32 x1, f32 y1, f32 x2, f32 y2, const math::Vec4& col) {
    if (col.w <= 0.001f) return;
    ensure_batch(white_tex_);
    const u32 base = static_cast<u32>(vertices_.size());
    vertices_.push_back({x0, y0, 0, 0, col.x, col.y, col.z, col.w});
    vertices_.push_back({x1, y1, 1, 0, col.x, col.y, col.z, col.w});
    vertices_.push_back({x2, y2, 0.5f, 1, col.x, col.y, col.z, col.w});
    indices_.insert(indices_.end(), {base, base + 1, base + 2});
    batches_.back().index_count += 3;

    // Analytic 0.55px AA feather along all 3 triangle edges (for crisp Play / Arrow / Cursor icons!)
    const f32 area2 = (x1 - x0) * (y2 - y0) - (y1 - y0) * (x2 - x0);
    if (std::abs(area2) > 0.25f) {
        const f32 sign = (area2 > 0.0f) ? 1.0f : -1.0f;
        const f32 px[3] = {x0, x1, x2};
        const f32 py[3] = {y0, y1, y2};
        for (int e = 0; e < 3; ++e) {
            const int ne = (e + 1) % 3;
            const f32 edx = px[ne] - px[e];
            const f32 edy = py[ne] - py[e];
            const f32 elen = std::hypot(edx, edy);
            if (elen < 0.25f) continue;
            // Outward unit normal for edge e -> ne
            const f32 nx = (edy / elen) * sign * kAaFeather;
            const f32 ny = (-edx / elen) * sign * kAaFeather;
            const u32 eb = static_cast<u32>(vertices_.size());
            vertices_.push_back({px[e],       py[e],       0.5f, 0.5f, col.x, col.y, col.z, col.w});
            vertices_.push_back({px[ne],      py[ne],      0.5f, 0.5f, col.x, col.y, col.z, col.w});
            vertices_.push_back({px[ne] + nx, py[ne] + ny, 0.5f, 0.5f, col.x, col.y, col.z, 0.0f});
            vertices_.push_back({px[e]  + nx, py[e]  + ny, 0.5f, 0.5f, col.x, col.y, col.z, 0.0f});
            indices_.insert(indices_.end(), {eb, eb + 1, eb + 2, eb, eb + 2, eb + 3});
            batches_.back().index_count += 6;
        }
    }
}

namespace {

bool decode_utf8_next(std::string_view s, usize& i, u32& cp) noexcept {
    if (i >= s.size()) return false;
    const u8 b0 = static_cast<u8>(s[i++]);
    if (b0 < 0x80u) { cp = b0; return true; }
    if ((b0 & 0xE0u) == 0xC0u && i < s.size()) {
        const u8 b1 = static_cast<u8>(s[i++]);
        cp = ((static_cast<u32>(b0 & 0x1Fu) << 6u) | static_cast<u32>(b1 & 0x3Fu));
        return true;
    }
    if ((b0 & 0xF0u) == 0xE0u && i + 1 < s.size()) {
        const u8 b1 = static_cast<u8>(s[i++]);
        const u8 b2 = static_cast<u8>(s[i++]);
        cp = ((static_cast<u32>(b0 & 0x0Fu) << 12u) | (static_cast<u32>(b1 & 0x3Fu) << 6u) |
              static_cast<u32>(b2 & 0x3Fu));
        return true;
    }
    if ((b0 & 0xF8u) == 0xF0u && i + 2 < s.size()) {
        const u8 b1 = static_cast<u8>(s[i++]);
        const u8 b2 = static_cast<u8>(s[i++]);
        const u8 b3 = static_cast<u8>(s[i++]);
        cp = ((static_cast<u32>(b0 & 0x07u) << 18u) | (static_cast<u32>(b1 & 0x3Fu) << 12u) |
              (static_cast<u32>(b2 & 0x3Fu) << 6u) | static_cast<u32>(b3 & 0x3Fu));
        return true;
    }
    cp = '?';
    return true;
}

void encode_utf8_cp(u32 cp, std::string& out) {
    if (cp < 0x80u) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800u) {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6u)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp < 0x10000u) {
        out.push_back(static_cast<char>(0xE0u | (cp >> 12u)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6u) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else {
        out.push_back(static_cast<char>(0xF0u | (cp >> 18u)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12u) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6u) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
}

struct ArabicForms {
    u32 base;
    u32 iso, fin, ini, med; // ini==0 means right-joining only (does not connect to next letter)
};

constexpr ArabicForms kArabicForms[] = {
    {0x0621u, 0xFE80u, 0xFE80u, 0u,      0u     }, // ء
    {0x0622u, 0xFE81u, 0xFE82u, 0u,      0u     }, // آ
    {0x0623u, 0xFE83u, 0xFE84u, 0u,      0u     }, // أ
    {0x0624u, 0xFE85u, 0xFE86u, 0u,      0u     }, // ؤ
    {0x0625u, 0xFE87u, 0xFE88u, 0u,      0u     }, // إ
    {0x0626u, 0xFE89u, 0xFE8Au, 0xFE8Bu, 0xFE8Cu}, // ئ
    {0x0627u, 0xFE8Du, 0xFE8Eu, 0u,      0u     }, // ا
    {0x0628u, 0xFE8Fu, 0xFE90u, 0xFE91u, 0xFE92u}, // ب
    {0x0629u, 0xFE93u, 0xFE94u, 0u,      0u     }, // ة
    {0x062Au, 0xFE95u, 0xFE96u, 0xFE97u, 0xFE98u}, // ت
    {0x062Bu, 0xFE99u, 0xFE9Au, 0xFE9Bu, 0xFE9Cu}, // ث
    {0x062Cu, 0xFE9Du, 0xFE9Eu, 0xFE9Fu, 0xFEA0u}, // ج
    {0x062Du, 0xFEA1u, 0xFEA2u, 0xFEA3u, 0xFEA4u}, // ح
    {0x062Eu, 0xFEA5u, 0xFEA6u, 0xFEA7u, 0xFEA8u}, // خ
    {0x062Fu, 0xFEA9u, 0xFEAAu, 0u,      0u     }, // د
    {0x0630u, 0xFEABu, 0xFEACu, 0u,      0u     }, // ذ
    {0x0631u, 0xFEADu, 0xFEAEu, 0u,      0u     }, // ر
    {0x0632u, 0xFEAFu, 0xFEB0u, 0u,      0u     }, // ز
    {0x0633u, 0xFEB1u, 0xFEB2u, 0xFEB3u, 0xFEB4u}, // س
    {0x0634u, 0xFEB5u, 0xFEB6u, 0xFEB7u, 0xFEB8u}, // ش
    {0x0635u, 0xFEB9u, 0xFEBAu, 0xFEBBu, 0xFEBCu}, // ص
    {0x0636u, 0xFEBDu, 0xFEBEu, 0xFEBFu, 0xFEC0u}, // ض
    {0x0637u, 0xFEC1u, 0xFEC2u, 0xFEC3u, 0xFEC4u}, // ط
    {0x0638u, 0xFEC5u, 0xFEC6u, 0xFEC7u, 0xFEC8u}, // ظ
    {0x0639u, 0xFEC9u, 0xFECAu, 0xFECBu, 0xFECCu}, // ع
    {0x063Au, 0xFECDu, 0xFECEu, 0xFECFu, 0xFED0u}, // غ
    {0x0640u, 0x0640u, 0x0640u, 0x0640u, 0x0640u}, // ـ
    {0x0641u, 0xFED1u, 0xFED2u, 0xFED3u, 0xFED4u}, // ف
    {0x0642u, 0xFED5u, 0xFED6u, 0xFED7u, 0xFED8u}, // ق
    {0x0643u, 0xFED9u, 0xFEDAu, 0xFEDBu, 0xFEDCu}, // ك
    {0x0644u, 0xFEDDu, 0xFEDEu, 0xFEDFu, 0xFEE0u}, // ل
    {0x0645u, 0xFEE1u, 0xFEE2u, 0xFEE3u, 0xFEE4u}, // م
    {0x0646u, 0xFEE5u, 0xFEE6u, 0xFEE7u, 0xFEE8u}, // ن
    {0x0647u, 0xFEE9u, 0xFEEAu, 0xFEEBu, 0xFEECu}, // ه
    {0x0648u, 0xFEEDu, 0xFEEEu, 0u,      0u     }, // و
    {0x0649u, 0xFEEFu, 0xFEF0u, 0u,      0u     }, // ى
    {0x064Au, 0xFEF1u, 0xFEF2u, 0xFEF3u, 0xFEF4u}, // ي
};

const ArabicForms* find_arabic_form(u32 cp) noexcept {
    for (const auto& f : kArabicForms) {
        if (f.base == cp) return &f;
    }
    return nullptr;
}

bool is_arabic_diacritic(u32 cp) noexcept {
    return (cp >= 0x064Bu && cp <= 0x065Fu) || cp == 0x0670u;
}

bool is_ltr_token_char(u32 cp) noexcept {
    return (cp >= '0' && cp <= '9') || (cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z') ||
           cp == '+' || cp == '-' || cp == '.' || cp == '%' || cp == '_' || cp == '/';
}

} // namespace

bool UiOverlay::contains_arabic(std::string_view utf8) noexcept {
    usize i = 0;
    u32 cp = 0;
    while (decode_utf8_next(utf8, i, cp)) {
        if ((cp >= 0x0600u && cp <= 0x06FFu) || (cp >= 0xFE70u && cp <= 0xFEFFu)) return true;
    }
    return false;
}

std::vector<u32> UiOverlay::shape_arabic_rtl_codepoints(std::string_view utf8) {
    std::vector<u32> raw;
    raw.reserve(utf8.size());
    usize i = 0;
    u32 cp = 0;
    while (decode_utf8_next(utf8, i, cp)) {
        if (!is_arabic_diacritic(cp)) raw.push_back(cp);
    }

    // 1) Contextual joining + Lam-Alef ligatures
    std::vector<u32> shaped;
    shaped.reserve(raw.size());
    const usize n = raw.size();
    for (usize idx = 0; idx < n; ++idx) {
        const u32 c = raw[idx];
        const ArabicForms* cur = find_arabic_form(c);
        if (!cur) {
            // Mirror brackets in RTL context
            if (c == '(') shaped.push_back(')');
            else if (c == ')') shaped.push_back('(');
            else if (c == '[') shaped.push_back(']');
            else if (c == ']') shaped.push_back('[');
            else shaped.push_back(c);
            continue;
        }
        const ArabicForms* prev = (idx > 0) ? find_arabic_form(raw[idx - 1]) : nullptr;
        const bool join_prev = (prev != nullptr && prev->ini != 0u);

        // Lam-Alef ligature (ل + آ/أ/إ/ا)
        if (c == 0x0644u && idx + 1 < n) {
            const u32 nxt = raw[idx + 1];
            u32 lig = 0u;
            if (nxt == 0x0622u) lig = join_prev ? 0xFEF6u : 0xFEF5u;
            else if (nxt == 0x0623u) lig = join_prev ? 0xFEF8u : 0xFEF7u;
            else if (nxt == 0x0625u) lig = join_prev ? 0xFEFAu : 0xFEF9u;
            else if (nxt == 0x0627u) lig = join_prev ? 0xFEFCu : 0xFEFBu;
            if (lig != 0u) {
                shaped.push_back(lig);
                ++idx;
                continue;
            }
        }

        const ArabicForms* next = (idx + 1 < n) ? find_arabic_form(raw[idx + 1]) : nullptr;
        const bool join_next = (cur->ini != 0u && next != nullptr && next->fin != 0u);
        if (join_prev && join_next) shaped.push_back(cur->med);
        else if (join_prev) shaped.push_back(cur->fin);
        else if (join_next) shaped.push_back(cur->ini);
        else shaped.push_back(cur->iso);
    }

    // 2) Visual RTL reversal while keeping embedded LTR runs (numbers / English words like "+250 XP" or "AK-74M") readable!
    std::reverse(shaped.begin(), shaped.end());
    usize k = 0;
    while (k < shaped.size()) {
        if (is_ltr_token_char(shaped[k])) {
            usize end = k + 1;
            while (end < shaped.size() &&
                   (is_ltr_token_char(shaped[end]) ||
                    (shaped[end] == ' ' && end + 1 < shaped.size() && is_ltr_token_char(shaped[end + 1])))) {
                ++end;
            }
            std::reverse(shaped.begin() + static_cast<std::ptrdiff_t>(k),
                         shaped.begin() + static_cast<std::ptrdiff_t>(end));
            k = end;
        } else {
            ++k;
        }
    }
    return shaped;
}

std::string UiOverlay::shape_arabic_rtl_utf8(std::string_view utf8) {
    const auto cps = shape_arabic_rtl_codepoints(utf8);
    std::string out;
    out.reserve(utf8.size() * 2u);
    for (u32 cp : cps) encode_utf8_cp(cp, out);
    return out;
}

f32 UiOverlay::measure_text(std::string_view str, f32 size_px) const noexcept {
    if (has_arabic_font_ && contains_arabic(str)) {
        const auto cps = shape_arabic_rtl_codepoints(str);
        const f32 ar_sc = size_px / std::max(arabic_base_px_, 1.0f);
        const bool use_msdf = has_msdf_ && size_px > 20.5f;
        const f32 msdf_sc = size_px / std::max(msdf_base_px_, 1.0f);
        const FontFace* f = use_msdf ? nullptr : face_for(size_px);
        f32 w = 0.0f;
        for (u32 cp : cps) {
            if (cp >= 32u && cp < 128u) {
                const int idx = static_cast<int>(cp) - 32;
                if (use_msdf) w += msdf_glyphs_[idx].advance * msdf_sc;
                else if (f) w += f->glyphs[idx].advance;
                else w += size_px * 0.55f;
            } else if (auto it = arabic_glyphs_.find(cp); it != arabic_glyphs_.end()) {
                w += it->second.advance * ar_sc;
            }
        }
        return w;
    }
    if (has_msdf_ && size_px > 20.5f) {
        const f32 sc = size_px / msdf_base_px_;
        f32 w = 0.0f;
        for (char ch : str) {
            const int idx = static_cast<int>(static_cast<unsigned char>(ch)) - 32;
            if (idx >= 0 && idx < 96) w += msdf_glyphs_[idx].advance * sc;
        }
        return w;
    }
    const FontFace* f = face_for(size_px);
    if (!f) {
        return static_cast<f32>(str.size()) * size_px * 0.62f;
    }
    f32 w = 0.0f;
    for (char ch : str) {
        const int idx = static_cast<int>(static_cast<unsigned char>(ch)) - 32;
        if (idx >= 0 && idx < 96) {
            w += f->glyphs[idx].advance;
        }
    }
    return w;
}

void UiOverlay::text(f32 x, f32 y, std::string_view str, f32 size_px, const math::Vec4& col) {
    if (str.empty() || col.w <= 0.001f) return;
    // Full connected Arabic RTL + mixed BiDi rendering path (zero overhead on pure ASCII!)
    if (has_arabic_font_ && contains_arabic(str)) {
        const auto cps = shape_arabic_rtl_codepoints(str);
        const f32 ar_sc = size_px / std::max(arabic_base_px_, 1.0f);
        const bool use_msdf = has_msdf_ && size_px > 20.5f;
        const f32 msdf_sc = size_px / std::max(msdf_base_px_, 1.0f);
        const FontFace* f = use_msdf ? nullptr : face_for(size_px);
        const f32 baseline = std::floor(y + (use_msdf ? (msdf_ascent_ * msdf_sc)
                                                      : (f ? f->ascent : (arabic_ascent_ * ar_sc))) + 0.5f);
        f32 cx = std::floor(x + 0.5f);
        for (u32 cp : cps) {
            if (cp >= 32u && cp < 128u) {
                const int idx = static_cast<int>(cp) - 32;
                if (use_msdf) {
                    ensure_batch(msdf_font_tex_, BatchMode::Msdf, detail::MsdfFontAtlas::kPxRange);
                    const Glyph& g = msdf_glyphs_[idx];
                    if (g.x1 > g.x0 && g.y1 > g.y0) {
                        push_quad(cx + g.x0 * msdf_sc, baseline + g.y0 * msdf_sc,
                                  cx + g.x1 * msdf_sc, baseline + g.y1 * msdf_sc,
                                  g.u0, g.v0, g.u1, g.v1, col);
                    }
                    cx += g.advance * msdf_sc;
                } else if (f) {
                    ensure_batch(f->tex, BatchMode::Standard, 0.0f);
                    const Glyph& g = f->glyphs[idx];
                    if (g.x1 > g.x0 && g.y1 > g.y0) {
                        push_quad(cx + g.x0, baseline + g.y0, cx + g.x1, baseline + g.y1,
                                  g.u0, g.v0, g.u1, g.v1, col);
                    }
                    cx += g.advance;
                }
            } else if (auto it = arabic_glyphs_.find(cp); it != arabic_glyphs_.end()) {
                ensure_batch(arabic_font_tex_, BatchMode::Standard, 0.0f);
                const Glyph& g = it->second;
                if (g.x1 > g.x0 && g.y1 > g.y0) {
                    push_quad(cx + g.x0 * ar_sc, baseline + g.y0 * ar_sc,
                              cx + g.x1 * ar_sc, baseline + g.y1 * ar_sc,
                              g.u0, g.v0, g.u1, g.v1, col);
                }
                cx += g.advance * ar_sc;
            }
        }
        return;
    }
    // Display / Header / Zoomed sizes (> 20.5px): resolution-independent 3-channel MSDF!
    if (has_msdf_ && size_px > 20.5f) {
        ensure_batch(msdf_font_tex_, BatchMode::Msdf, detail::MsdfFontAtlas::kPxRange);
        const f32 sc = size_px / msdf_base_px_;
        f32 cx = std::floor(x + 0.5f);
        const f32 baseline = std::floor(y + msdf_ascent_ * sc + 0.5f);
        for (char ch : str) {
            const int idx = static_cast<int>(static_cast<unsigned char>(ch)) - 32;
            if (idx < 0 || idx >= 96) continue;
            const Glyph& g = msdf_glyphs_[idx];
            if (g.x1 > g.x0 && g.y1 > g.y0) {
                push_quad(cx + g.x0 * sc, baseline + g.y0 * sc,
                          cx + g.x1 * sc, baseline + g.y1 * sc,
                          g.u0, g.v0, g.u1, g.v1, col);
            }
            cx += g.advance * sc;
        }
        return;
    }
    // Body / UI Label sizes (<= 20.5px): native Windows GDI hinted 1:1 texel-to-pixel cache!
    if (const FontFace* f = face_for(size_px)) {
        ensure_batch(f->tex, BatchMode::Standard, 0.0f);
        f32 cx = std::floor(x + 0.5f);
        const f32 baseline = std::floor(y + f->ascent + 0.5f);
        for (char ch : str) {
            const int idx = static_cast<int>(static_cast<unsigned char>(ch)) - 32;
            if (idx < 0 || idx >= 96) continue;
            const Glyph& g = f->glyphs[idx];
            if (g.x1 > g.x0 && g.y1 > g.y0) {
                push_quad(cx + g.x0, baseline + g.y0, cx + g.x1, baseline + g.y1,
                          g.u0, g.v0, g.u1, g.v1, col);
            }
            cx += g.advance;
        }
        return;
    }

    // Fallback to stb_easy_font if no system TTF was found
    std::string tmp(str);
    static char buf[65536];
    const int nquads = stb_easy_font_print(0, 0, tmp.data(), nullptr, buf, sizeof(buf));
    const f32 sc = size_px / 11.0f;
    ensure_batch(white_tex_);
    const auto* v = reinterpret_cast<const f32*>(buf);
    for (int q = 0; q < nquads; ++q) {
        const f32 x0 = x + v[q * 16 + 0] * sc;
        const f32 y0 = y + v[q * 16 + 1] * sc;
        const f32 x1 = x + v[q * 16 + 8] * sc;
        const f32 y1 = y + v[q * 16 + 9] * sc;
        push_quad(x0, y0, x1, y1, 0, 0, 1, 1, col);
    }
}

void UiOverlay::render(rhi::CommandList& cmd) {
    if (!valid_ || indices_.empty() || batches_.empty()) return;

    const u32 slot = frame_idx_ % static_cast<u32>(vbufs_.size());
    ++frame_idx_;
    auto grow_buffer = [&](rhi::BufferHandle& buffer, usize& capacity, usize required, usize stride,
                           rhi::BufferUsage usage) {
        if (required <= capacity) return buffer.valid();
        const usize doubled = capacity > std::numeric_limits<usize>::max() / 2u
                                  ? required
                                  : capacity * 2u;
        const usize next_capacity = std::max(required, doubled);
        if (next_capacity > std::numeric_limits<usize>::max() / stride) return false;
        const rhi::BufferHandle replacement = device_.create_buffer({next_capacity * stride, usage});
        if (!replacement.valid()) return false;
        device_.destroy(buffer);
        buffer = replacement;
        capacity = next_capacity;
        slot_geo_hash_[slot] = 0ull;
        return true;
    };
    if (!grow_buffer(vbufs_[slot], vbuf_caps_[slot], vertices_.size(), sizeof(UiVertex), rhi::BufferUsage::Vertex) ||
        !grow_buffer(ibufs_[slot], ibuf_caps_[slot], indices_.size(), sizeof(u32), rhi::BufferUsage::Index)) {
        NOVA_ERROR("UI", "unable to grow UI geometry buffers; this frame's overlay was skipped");
        return;
    }

    const usize vcount = vertices_.size();
    const usize icount = indices_.size();
    // Fast FNV-1a geometry signature: skip redundant PCIe vertex/index staging uploads when UI frame is unchanged!
    u64 h = 14695981039346656037ull;
    auto mix_u64 = [&](u64 v) { h ^= v; h *= 1099511628211ull; };
    mix_u64(vcount);
    mix_u64(icount);
    const auto* vwords = reinterpret_cast<const u64*>(vertices_.data());
    const usize n_vwords = (vcount * sizeof(UiVertex)) / sizeof(u64);
    for (usize i = 0; i < n_vwords; ++i) mix_u64(vwords[i]);
    if (slot_geo_hash_[slot] != h || slot_vcount_[slot] != vcount || slot_icount_[slot] != icount) {
        device_.update_buffer(vbufs_[slot], vertices_.data(), vcount * sizeof(UiVertex));
        device_.update_buffer(ibufs_[slot], indices_.data(), icount * sizeof(u32));
        slot_geo_hash_[slot] = h;
        slot_vcount_[slot] = vcount;
        slot_icount_[slot] = icount;
    }

    rhi::RenderPassDesc pass;
    pass.back_buffer = true;
    pass.default_depth = false;
    pass.load_color = true; // preserve the rendered 2K 3D scene!
    cmd.begin_render_pass(pass);
    cmd.bind_pipeline(pipeline_);
    cmd.bind_vertex_buffer(vbufs_[slot]);
    cmd.bind_index_buffer(ibufs_[slot]);

    const f32 inv_w = 1.0f / static_cast<f32>(screen_w_);
    const f32 inv_h = 1.0f / static_cast<f32>(screen_h_);

    for (const Batch& b : batches_) {
        if (b.index_count == 0 || b.index_offset >= icount || b.clip.w == 0 || b.clip.h == 0) continue;
        const u32 count = static_cast<u32>(std::min<usize>(b.index_count, icount - b.index_offset));
        const f32 push[4] = {inv_w, inv_h, static_cast<f32>(b.mode), b.px_range};
        cmd.push_constants(push, sizeof(push));
        cmd.set_scissor(b.clip.x, b.clip.y, b.clip.w, b.clip.h);
        const rhi::ResourceBinding res{0, {}, b.texture};
        cmd.bind_resources({&res, 1});
        cmd.draw_indexed(count, b.index_offset);
    }
    cmd.set_scissor(0, 0, screen_w_, screen_h_);
    cmd.end_render_pass();
}

void UiOverlay::icon(UiIcon id, f32 cx, f32 cy, f32 size, const math::Vec4& col) {
    if (size <= 2.0f || col.w <= 0.001f) return;
    const u32 idx = static_cast<u32>(id);
    if (sdf_icon_tex_.valid() && idx < sdf_icon_uvs_.size()) {
        // Single-quad resolution-independent Analytic SDF Icon (uniform stroke weight, razor-sharp AA at any size!)
        ensure_batch(sdf_icon_tex_, BatchMode::Sdf, detail::SdfIconAtlas::kPxRange);
        const f32 half = std::floor(size * 0.56f + 0.5f);
        const f32 x0 = std::floor(cx + 0.5f) - half;
        const f32 y0 = std::floor(cy + 0.5f) - half;
        const UvBox& uv = sdf_icon_uvs_[idx];
        push_quad(x0, y0, x0 + half * 2.0f, y0 + half * 2.0f, uv.u0, uv.v0, uv.u1, uv.v1, col);
        return;
    }
    // Fallback only (the SDF atlas is the normal path and is auto-centred when baked).
    const f32 r = size * 0.44f;
    const f32 t = std::max(1.35f, size * 0.08064f);
    switch (id) {
    case UiIcon::Move: {
        line(cx - r, cy, cx + r, cy, t, col);
        line(cx, cy - r, cx, cy + r, t, col);
        const f32 a = r * 0.36f;
        triangle(cx, cy - r - a * 0.3f, cx - a, cy - r + a, cx + a, cy - r + a, col);
        triangle(cx, cy + r + a * 0.3f, cx - a, cy + r - a, cx + a, cy + r - a, col);
        triangle(cx - r - a * 0.3f, cy, cx - r + a, cy - a, cx - r + a, cy + a, col);
        triangle(cx + r + a * 0.3f, cy, cx + r - a, cy - a, cx + r - a, cy + a, col);
        break;
    }
    case UiIcon::Rotate: {
        circle_outline(cx, cy, r * 0.82f, t, col, 20);
        const f32 a = r * 0.42f;
        triangle(cx + r * 0.82f, cy - a * 0.8f, cx + r * 0.82f - a, cy + a * 0.2f, cx + r * 0.82f + a * 0.4f, cy + a * 0.5f, col);
        break;
    }
    case UiIcon::Scale: {
        rect_outline(cx - r * 0.8f, cy - r * 0.8f, r * 1.6f, r * 1.6f, t, col);
        rect(cx + r * 0.2f, cy - r * 0.8f, r * 0.6f, r * 0.6f, col);
        line(cx - r * 0.5f, cy + r * 0.5f, cx + r * 0.45f, cy - r * 0.45f, t, col);
        break;
    }
    case UiIcon::Camera: {
        rect_rounded(cx - r, cy - r * 0.62f, r * 1.45f, r * 1.24f, r * 0.22f, {0, 0, 0, 0}, col, t);
        circle_outline(cx - r * 0.28f, cy, r * 0.34f, t, col, 16);
        triangle(cx + r * 0.45f, cy, cx + r * 1.05f, cy - r * 0.45f, cx + r * 1.05f, cy + r * 0.45f, col);
        break;
    }
    case UiIcon::Sun: {
        circle_filled(cx, cy, r * 0.42f, col, 16);
        for (int i = 0; i < 8; ++i) {
            const f32 a = static_cast<f32>(i) * (math::kPi * 0.25f);
            line(cx + std::cos(a) * r * 0.62f, cy + std::sin(a) * r * 0.62f,
                 cx + std::cos(a) * r * 0.98f, cy + std::sin(a) * r * 0.98f, t, col);
        }
        break;
    }
    case UiIcon::Cube: {
        const f32 w = r * 0.88f, h = r * 0.48f;
        line(cx, cy - r, cx + w, cy - h, t, col);
        line(cx + w, cy - h, cx, cy, t, col);
        line(cx, cy, cx - w, cy - h, t, col);
        line(cx - w, cy - h, cx, cy - r, t, col);
        line(cx - w, cy - h, cx - w, cy + h, t, col);
        line(cx + w, cy - h, cx + w, cy + h, t, col);
        line(cx, cy, cx, cy + r, t, col);
        line(cx - w, cy + h, cx, cy + r, t, col);
        line(cx + w, cy + h, cx, cy + r, t, col);
        break;
    }
    case UiIcon::Render: {
        // Sparkle / Ray-tracing star + lens ring
        circle_outline(cx, cy, r * 0.85f, t, col, 20);
        triangle(cx, cy - r * 0.65f, cx - r * 0.18f, cy, cx + r * 0.18f, cy, col);
        triangle(cx, cy + r * 0.65f, cx - r * 0.18f, cy, cx + r * 0.18f, cy, col);
        triangle(cx - r * 0.65f, cy, cx, cy - r * 0.18f, cx, cy + r * 0.18f, col);
        triangle(cx + r * 0.65f, cy, cx, cy - r * 0.18f, cx, cy + r * 0.18f, col);
        break;
    }
    case UiIcon::Physics: {
        // Wave + bouncing sphere
        circle_filled(cx, cy - r * 0.35f, r * 0.32f, col, 14);
        line(cx - r * 0.9f, cy + r * 0.45f, cx - r * 0.3f, cy + r * 0.2f, t, col);
        line(cx - r * 0.3f, cy + r * 0.2f, cx + r * 0.3f, cy + r * 0.65f, t, col);
        line(cx + r * 0.3f, cy + r * 0.65f, cx + r * 0.9f, cy + r * 0.35f, t, col);
        break;
    }
    case UiIcon::Eye: {
        line(cx - r, cy, cx, cy - r * 0.55f, t, col);
        line(cx, cy - r * 0.55f, cx + r, cy, t, col);
        line(cx + r, cy, cx, cy + r * 0.55f, t, col);
        line(cx, cy + r * 0.55f, cx - r, cy, t, col);
        circle_filled(cx, cy, r * 0.28f, col, 12);
        break;
    }
    case UiIcon::EyeOff: {
        line(cx - r * 0.8f, cy - r * 0.8f, cx + r * 0.8f, cy + r * 0.8f, t, col);
        circle_outline(cx, cy, r * 0.36f, t, col, 12);
        break;
    }
    case UiIcon::Lock: {
        rect_rounded(cx - r * 0.65f, cy - r * 0.1f, r * 1.3f, r * 0.95f, r * 0.18f, col);
        circle_outline(cx, cy - r * 0.2f, r * 0.42f, t, col, 14);
        break;
    }
    case UiIcon::Play: {
        triangle(cx - r * 0.55f, cy - r * 0.72f, cx + r * 0.78f, cy, cx - r * 0.55f, cy + r * 0.72f, col);
        break;
    }
    case UiIcon::Close: {
        line(cx - r * 0.7f, cy - r * 0.7f, cx + r * 0.7f, cy + r * 0.7f, t, col);
        line(cx + r * 0.7f, cy - r * 0.7f, cx - r * 0.7f, cy + r * 0.7f, t, col);
        break;
    }
    case UiIcon::ChevronDown: {
        line(cx - r * 0.65f, cy - r * 0.25f, cx, cy + r * 0.42f, t, col);
        line(cx, cy + r * 0.42f, cx + r * 0.65f, cy - r * 0.25f, t, col);
        break;
    }
    case UiIcon::ChevronRight: {
        line(cx - r * 0.25f, cy - r * 0.65f, cx + r * 0.42f, cy, t, col);
        line(cx + r * 0.42f, cy, cx - r * 0.25f, cy + r * 0.65f, t, col);
        break;
    }
    case UiIcon::Grid: {
        rect_outline(cx - r * 0.85f, cy - r * 0.85f, r * 1.7f, r * 1.7f, t, col);
        line(cx, cy - r * 0.85f, cx, cy + r * 0.85f, t, col);
        line(cx - r * 0.85f, cy, cx + r * 0.85f, cy, t, col);
        break;
    }
    case UiIcon::Layers: {
        line(cx, cy - r * 0.75f, cx + r * 0.85f, cy - r * 0.2f, t, col);
        line(cx + r * 0.85f, cy - r * 0.2f, cx, cy + r * 0.3f, t, col);
        line(cx, cy + r * 0.3f, cx - r * 0.85f, cy - r * 0.2f, t, col);
        line(cx - r * 0.85f, cy - r * 0.2f, cx, cy - r * 0.75f, t, col);
        line(cx - r * 0.85f, cy + r * 0.28f, cx, cy + r * 0.78f, t, col);
        line(cx, cy + r * 0.78f, cx + r * 0.85f, cy + r * 0.28f, t, col);
        break;
    }
    case UiIcon::Plus: {
        line(cx - r * 0.75f, cy, cx + r * 0.75f, cy, t, col);
        line(cx, cy - r * 0.75f, cx, cy + r * 0.75f, t, col);
        break;
    }
    case UiIcon::Reset: {
        circle_outline(cx, cy, r * 0.72f, t, col, 16);
        triangle(cx - r * 0.72f, cy - r * 0.1f, cx - r * 0.72f - r * 0.35f, cy - r * 0.55f,
                 cx - r * 0.72f + r * 0.35f, cy - r * 0.55f, col);
        break;
    }
    case UiIcon::Focus: {
        circle_outline(cx, cy, r * 0.52f, t, col, 16);
        line(cx - r, cy, cx - r * 0.52f, cy, t, col);
        line(cx + r * 0.52f, cy, cx + r, cy, t, col);
        line(cx, cy - r, cx, cy - r * 0.52f, t, col);
        line(cx, cy + r * 0.52f, cx, cy + r, t, col);
        break;
    }
    case UiIcon::Folder: {
        const f32 w = r * 1.85f, h = r * 1.38f;
        const f32 x0 = cx - w * 0.5f, y0 = cy - h * 0.42f;
        rect_rounded(x0, y0 - h * 0.18f, w * 0.44f, h * 0.34f, r * 0.14f, {0, 0, 0, 0}, col, t);
        rect_rounded(x0, y0, w, h, r * 0.18f, {0, 0, 0, 0}, col, t);
        break;
    }
    case UiIcon::FolderPlus: {
        const f32 w = r * 1.85f, h = r * 1.38f;
        const f32 x0 = cx - w * 0.5f, y0 = cy - h * 0.42f;
        rect_rounded(x0, y0 - h * 0.16f, w * 0.42f, h * 0.30f, r * 0.12f, {0, 0, 0, 0}, col, t);
        rect_rounded(x0, y0, w, h, r * 0.16f, {0, 0, 0, 0}, col, t);
        line(cx - r * 0.32f, cy + h * 0.08f, cx + r * 0.32f, cy + h * 0.08f, t, col);
        line(cx, cy + h * 0.08f - r * 0.32f, cx, cy + h * 0.08f + r * 0.32f, t, col);
        break;
    }
    case UiIcon::Import: {
        line(cx, cy - r * 0.85f, cx, cy + r * 0.38f, t, col);
        line(cx - r * 0.44f, cy - r * 0.05f, cx, cy + r * 0.42f, t, col);
        line(cx + r * 0.44f, cy - r * 0.05f, cx, cy + r * 0.42f, t, col);
        line(cx - r * 0.82f, cy + r * 0.78f, cx + r * 0.82f, cy + r * 0.78f, t, col);
        line(cx - r * 0.82f, cy + r * 0.50f, cx - r * 0.82f, cy + r * 0.78f, t, col);
        line(cx + r * 0.82f, cy + r * 0.50f, cx + r * 0.82f, cy + r * 0.78f, t, col);
        break;
    }
    case UiIcon::Back: {
        line(cx + r * 0.75f, cy, cx - r * 0.65f, cy, t, col);
        line(cx - r * 0.15f, cy - r * 0.55f, cx - r * 0.70f, cy, t, col);
        line(cx - r * 0.15f, cy + r * 0.55f, cx - r * 0.70f, cy, t, col);
        break;
    }
    case UiIcon::Forward: {
        line(cx - r * 0.75f, cy, cx + r * 0.65f, cy, t, col);
        line(cx + r * 0.15f, cy - r * 0.55f, cx + r * 0.70f, cy, t, col);
        line(cx + r * 0.15f, cy + r * 0.55f, cx + r * 0.70f, cy, t, col);
        break;
    }
    case UiIcon::Search: {
        circle_outline(cx - r * 0.18f, cy - r * 0.18f, r * 0.56f, t, col, 18);
        line(cx + r * 0.24f, cy + r * 0.24f, cx + r * 0.85f, cy + r * 0.85f, t, col);
        break;
    }
    case UiIcon::GridView: {
        const f32 s = r * 0.68f, g = r * 0.16f;
        rect_rounded(cx - s - g, cy - s - g, s, s, r * 0.12f, {0, 0, 0, 0}, col, t);
        rect_rounded(cx + g,     cy - s - g, s, s, r * 0.12f, {0, 0, 0, 0}, col, t);
        rect_rounded(cx - s - g, cy + g,     s, s, r * 0.12f, {0, 0, 0, 0}, col, t);
        rect_rounded(cx + g,     cy + g,     s, s, r * 0.12f, {0, 0, 0, 0}, col, t);
        break;
    }
    case UiIcon::ListView: {
        for (int k = -1; k <= 1; ++k) {
            const f32 ly = cy + static_cast<f32>(k) * r * 0.56f;
            circle_filled(cx - r * 0.68f, ly, t * 0.75f, col, 8);
            line(cx - r * 0.30f, ly, cx + r * 0.82f, ly, t, col);
        }
        break;
    }
    case UiIcon::SelectCursor: {
        triangle(cx - r * 0.55f, cy - r * 0.78f, cx + r * 0.72f, cy - r * 0.05f, cx - r * 0.05f, cy + r * 0.18f, col);
        triangle(cx - r * 0.55f, cy - r * 0.78f, cx - r * 0.05f, cy + r * 0.18f, cx - r * 0.22f, cy + r * 0.82f, col);
        break;
    }
    case UiIcon::Build: {
        line(cx, cy + r * 0.25f, cx, cy - r * 0.82f, t, col);
        line(cx - r * 0.45f, cy - r * 0.38f, cx, cy - r * 0.85f, t, col);
        line(cx + r * 0.45f, cy - r * 0.38f, cx, cy - r * 0.85f, t, col);
        line(cx - r * 0.82f, cy + r * 0.25f, cx - r * 0.82f, cy + r * 0.82f, t, col);
        line(cx - r * 0.82f, cy + r * 0.82f, cx + r * 0.82f, cy + r * 0.82f, t, col);
        line(cx + r * 0.82f, cy + r * 0.25f, cx + r * 0.82f, cy + r * 0.82f, t, col);
        break;
    }
    case UiIcon::Material: {
        const f32 w = r * 0.88f, h = r * 0.48f;
        line(cx, cy - r, cx + w, cy - h, t, col);
        line(cx + w, cy - h, cx + w, cy + h, t, col);
        line(cx + w, cy + h, cx, cy + r, t, col);
        line(cx, cy + r, cx - w, cy + h, t, col);
        line(cx - w, cy + h, cx - w, cy - h, t, col);
        line(cx - w, cy - h, cx, cy - r, t, col);
        circle_outline(cx, cy, r * 0.38f, t, col, 16);
        break;
    }
    case UiIcon::Audio: {
        line(cx - r * 0.70f, cy - r * 0.25f, cx - r * 0.70f, cy + r * 0.25f, t, col);
        line(cx - r * 0.35f, cy - r * 0.65f, cx - r * 0.35f, cy + r * 0.65f, t, col);
        line(cx,             cy - r * 0.90f, cx,             cy + r * 0.90f, t, col);
        line(cx + r * 0.35f, cy - r * 0.52f, cx + r * 0.35f, cy + r * 0.52f, t, col);
        line(cx + r * 0.70f, cy - r * 0.28f, cx + r * 0.70f, cy + r * 0.28f, t, col);
        break;
    }
    case UiIcon::Script: {
        line(cx - r * 0.42f, cy - r * 0.48f, cx - r * 0.90f, cy, t, col);
        line(cx - r * 0.90f, cy, cx - r * 0.42f, cy + r * 0.48f, t, col);
        line(cx + r * 0.42f, cy - r * 0.48f, cx + r * 0.90f, cy, t, col);
        line(cx + r * 0.90f, cy, cx + r * 0.42f, cy + r * 0.48f, t, col);
        line(cx + r * 0.18f, cy - r * 0.75f, cx - r * 0.18f, cy + r * 0.75f, t, col);
        break;
    }
    case UiIcon::Scene: {
        rect_rounded(cx - r * 0.76f, cy - r * 0.84f, r * 1.52f, r * 1.68f, r * 0.20f, {0, 0, 0, 0}, col, t);
        line(cx - r * 0.40f, cy - r * 0.25f, cx + r * 0.40f, cy - r * 0.25f, t, col);
        line(cx - r * 0.40f, cy + r * 0.20f, cx + r * 0.18f, cy + r * 0.20f, t, col);
        break;
    }
    case UiIcon::Snap: {
        rect_rounded(cx - r * 0.82f, cy - r * 0.82f, r * 1.64f, r * 1.64f, r * 0.28f, {0, 0, 0, 0}, col, t);
        circle_outline(cx, cy, r * 0.34f, t, col, 14);
        break;
    }
    case UiIcon::Settings: {
        circle_outline(cx, cy, r * 0.34f, t, col, 14);
        circle_outline(cx, cy, r * 0.74f, t, col, 16);
        for (int i = 0; i < 8; ++i) {
            const f32 a = static_cast<f32>(i) * (math::kPi * 0.25f);
            line(cx + std::cos(a) * r * 0.72f, cy + std::sin(a) * r * 0.72f,
                 cx + std::cos(a) * r * 0.98f, cy + std::sin(a) * r * 0.98f, t, col);
        }
        break;
    }
    case UiIcon::Cloud: {
        circle_filled(cx - r * 0.38f, cy + r * 0.16f, r * 0.38f, col, 12);
        circle_filled(cx + r * 0.05f, cy - r * 0.10f, r * 0.48f, col, 14);
        circle_filled(cx + r * 0.46f, cy + r * 0.18f, r * 0.34f, col, 12);
        rect(cx - r * 0.42f, cy + r * 0.16f, r * 0.90f, r * 0.36f, col);
        break;
    }
    case UiIcon::Trash: {
        line(cx - r * 0.75f, cy - r * 0.52f, cx + r * 0.75f, cy - r * 0.52f, t, col);
        line(cx - r * 0.28f, cy - r * 0.80f, cx + r * 0.28f, cy - r * 0.80f, t, col);
        rect_rounded(cx - r * 0.56f, cy - r * 0.48f, r * 1.12f, r * 1.30f, r * 0.14f, {0, 0, 0, 0}, col, t);
        line(cx - r * 0.20f, cy - r * 0.18f, cx - r * 0.20f, cy + r * 0.52f, t, col);
        line(cx + r * 0.20f, cy - r * 0.18f, cx + r * 0.20f, cy + r * 0.52f, t, col);
        break;
    }
    case UiIcon::Rename: {
        line(cx - r * 0.65f, cy + r * 0.65f, cx + r * 0.45f, cy - r * 0.45f, t, col);
        line(cx + r * 0.20f, cy - r * 0.70f, cx + r * 0.70f, cy - r * 0.20f, t, col);
        line(cx - r * 0.75f, cy + r * 0.78f, cx + r * 0.75f, cy + r * 0.78f, t, col);
        break;
    }
    case UiIcon::Gamepad: {
        rect_rounded(cx - r * 0.86f, cy - r * 0.46f, r * 1.72f, r * 0.96f, r * 0.36f, {0, 0, 0, 0}, col, t);
        line(cx - r * 0.54f, cy, cx - r * 0.18f, cy, t, col);
        line(cx - r * 0.36f, cy - r * 0.18f, cx - r * 0.36f, cy + r * 0.18f, t, col);
        circle_filled(cx + r * 0.32f, cy - r * 0.10f, t * 0.65f, col, 8);
        circle_filled(cx + r * 0.52f, cy + r * 0.10f, t * 0.65f, col, 8);
        break;
    }
    case UiIcon::Expand: {
        const f32 e = r * 0.80f, a = r * 0.40f;
        line(cx - e, cy - e, cx - e + a, cy - e, t, col); line(cx - e, cy - e, cx - e, cy - e + a, t, col);
        line(cx + e, cy - e, cx + e - a, cy - e, t, col); line(cx + e, cy - e, cx + e, cy - e + a, t, col);
        line(cx - e, cy + e, cx - e + a, cy + e, t, col); line(cx - e, cy + e, cx - e, cy + e - a, t, col);
        line(cx + e, cy + e, cx + e - a, cy + e, t, col); line(cx + e, cy + e, cx + e, cy + e - a, t, col);
        break;
    }
    case UiIcon::Document:
    case UiIcon::Save: {
        rect_rounded(cx - r * 0.68f, cy - r * 0.85f, r * 1.36f, r * 1.70f, r * 0.16f, {0, 0, 0, 0}, col, t);
        line(cx - r * 0.36f, cy - r * 0.20f, cx + r * 0.36f, cy - r * 0.20f, t, col);
        line(cx - r * 0.36f, cy + r * 0.18f, cx + r * 0.36f, cy + r * 0.18f, t, col);
        line(cx - r * 0.36f, cy + r * 0.54f, cx + r * 0.12f, cy + r * 0.54f, t, col);
        break;
    }
    }
}

void UiOverlay::draw_folder(f32 x, f32 y, f32 w, f32 h, const math::Vec4& top_col, const math::Vec4& bot_col) {
    if (w <= 2.0f || h <= 2.0f) return;
    x = std::floor(x);
    y = std::floor(y);
    const f32 tab_w = w * 0.42f;
    const f32 tab_h = std::max(3.0f, h * 0.19f);
    const f32 rad = std::clamp(h * 0.12f, 2.0f, 7.0f);
    // Top folder tab (slightly brighter gold)
    rect_rounded(x, y, tab_w, tab_h + rad, std::max(2.0f, rad * 0.72f), top_col);
    // Main folder body with subtle top-to-bottom gold gradient + rounded base
    const f32 body_y = y + tab_h * 0.75f;
    const f32 body_h = h - tab_h * 0.75f;
    rect_rounded(x, body_y, w, body_h, rad, bot_col);
    rect_gradient(x + 1.0f, body_y + 1.0f, std::max(1.0f, w - 2.0f), std::max(1.0f, body_h - 2.0f),
                  ui_alpha(top_col, 0.88f), ui_alpha(bot_col, 0.95f));
    // Crisp top crease highlight
    rect(x + rad * 0.6f, body_y + 1.0f, std::max(1.0f, w - rad * 1.2f), 1.0f, {1.0f, 0.96f, 0.80f, 0.45f});
}

void UiOverlay::draw_nova_logo(f32 x, f32 y, f32 size) {
    // Exact NOVA Studio 'N' gradient vector mark (#3be0ff -> #2f5bff)
    const math::Vec4 cyan{0.2314f, 0.8784f, 1.0000f, 1.0f};
    const math::Vec4 mid {0.2078f, 0.6196f, 1.0000f, 1.0f};
    const math::Vec4 blue{0.1843f, 0.3569f, 1.0000f, 1.0f};
    const f32 s = size / 40.0f;
    auto pt = [&](f32 px, f32 py) { return math::Vec2{x + px * s, y + py * s}; };
    auto quad = [&](math::Vec2 a, math::Vec2 b, math::Vec2 c, math::Vec2 d,
                    const math::Vec4& ca, const math::Vec4& cb, const math::Vec4& cc, const math::Vec4& cd) {
        ensure_batch(white_tex_);
        const u32 base = static_cast<u32>(vertices_.size());
        vertices_.push_back({a.x, a.y, 0, 0, ca.x, ca.y, ca.z, ca.w});
        vertices_.push_back({b.x, b.y, 1, 0, cb.x, cb.y, cb.z, cb.w});
        vertices_.push_back({c.x, c.y, 1, 1, cc.x, cc.y, cc.z, cc.w});
        vertices_.push_back({d.x, d.y, 0, 1, cd.x, cd.y, cd.z, cd.w});
        indices_.insert(indices_.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
        batches_.back().index_count += 6;
    };
    // Left vertical pillar
    quad(pt(6, 8), pt(14, 5), pt(14, 33), pt(6, 33), cyan, cyan, mid, mid);
    // Diagonal slash
    quad(pt(8, 8), pt(15, 5), pt(33, 35), pt(25, 37), cyan, cyan, blue, blue);
    // Right vertical pillar
    quad(pt(27, 8), pt(34, 10), pt(34, 35), pt(27, 36), mid, mid, blue, blue);
}

} // namespace nova::renderer
