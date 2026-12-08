#if defined(_WIN32)
namespace {
void write_nova_crash_report(const char* kind, unsigned long exc_code, void* exc_addr) noexcept {
    char mod_path[512] = "<unknown>";
    uintptr_t mod_rva = 0;
    HMODULE hmod = nullptr;
    if (exc_addr && GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                       static_cast<LPCSTR>(exc_addr), &hmod) && hmod) {
        GetModuleFileNameA(hmod, mod_path, sizeof(mod_path));
        mod_rva = reinterpret_cast<uintptr_t>(exc_addr) - reinterpret_cast<uintptr_t>(hmod);
    }
    void* frames[48]{};
    const USHORT n_frames = CaptureStackBackTrace(0, 48, frames, nullptr);
    char log_path[512]{};
    const DWORD n_env = GetEnvironmentVariableA("LOCALAPPDATA", log_path, 440);
    if (n_env > 0 && n_env < 440) {
        std::snprintf(log_path + n_env, sizeof(log_path) - n_env, "\\NOVA-LuminaRT\\nova_crash_last.log");
    } else {
        std::snprintf(log_path, sizeof(log_path), "nova_crash_last.log");
    }
    FILE* f = std::fopen(log_path, "wb");
    auto emit = [&](const char* line) {
        std::fputs(line, stderr);
        if (f) std::fputs(line, f);
    };
    char buf[768]{};
    std::snprintf(buf, sizeof(buf),
                  "\n[FATAL] [CRASH] %s | code=0x%08lX | addr=%p | module=%s +0x%llX\n",
                  kind, exc_code, exc_addr, mod_path, static_cast<unsigned long long>(mod_rva));
    emit(buf);
    for (USHORT i = 0; i < n_frames; ++i) {
        char fmod[256] = "?";
        uintptr_t frva = reinterpret_cast<uintptr_t>(frames[i]);
        HMODULE fh = nullptr;
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               static_cast<LPCSTR>(frames[i]), &fh) && fh) {
            GetModuleFileNameA(fh, fmod, sizeof(fmod));
            frva = reinterpret_cast<uintptr_t>(frames[i]) - reinterpret_cast<uintptr_t>(fh);
        }
        std::snprintf(buf, sizeof(buf), "  #%02u  %s +0x%llX\n",
                      static_cast<unsigned>(i), fmod, static_cast<unsigned long long>(frva));
        emit(buf);
    }
    std::fflush(stdout);
    std::fflush(stderr);
    if (f) std::fclose(f);
}

LONG WINAPI nova_unhandled_exception_filter(EXCEPTION_POINTERS* ep) noexcept {
    const unsigned long code = (ep && ep->ExceptionRecord) ? ep->ExceptionRecord->ExceptionCode : 0ul;
    void* addr = (ep && ep->ExceptionRecord) ? ep->ExceptionRecord->ExceptionAddress : nullptr;
    write_nova_crash_report("Unhandled SEH Exception", code, addr);
    return EXCEPTION_CONTINUE_SEARCH;
}

void nova_abort_signal_handler(int sig) noexcept {
    write_nova_crash_report("SIGABRT / Abort", static_cast<unsigned long>(sig), nullptr);
}

void install_nova_crash_handlers() noexcept {
    SetUnhandledExceptionFilter(nova_unhandled_exception_filter);
    std::signal(SIGABRT, nova_abort_signal_handler);
    std::set_terminate([]() noexcept {
        char msg[256] = "std::terminate";
        if (const auto ep = std::current_exception()) {
            try {
                std::rethrow_exception(ep);
            } catch (const std::exception& e) {
                std::snprintf(msg, sizeof(msg), "std::terminate (%s)", e.what());
            } catch (...) {
                std::snprintf(msg, sizeof(msg), "std::terminate (unknown C++ exception)");
            }
        }
        write_nova_crash_report(msg, 0xE06D7363ul, nullptr);
        std::_Exit(134);
    });
}
} // namespace
#endif

namespace {

constexpr int kExitNoGpu = 77;
constexpr int kExitGpuLost = 78; // the GPU stopped responding (Vulkan device lost); a recovery scene was saved

// ------------------------------------------------------------------ small helpers

struct Rng {
    u32 state;
    explicit Rng(u32 seed) : state(seed) {}
    f32 uniform() {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return static_cast<f32>(state & 0xFFFFFF) / static_cast<f32>(0x1000000);
    }
    f32 range(f32 a, f32 b) { return a + (b - a) * uniform(); }
};

f32 approach(f32 current, f32 target, f32 rate, f32 dt) {
    return current + (target - current) * (1.0f - std::exp(-rate * dt));
}
Vec3 approach(const Vec3& current, const Vec3& target, f32 rate, f32 dt) {
    return math::lerp(current, target, 1.0f - std::exp(-rate * dt));
}
f32 smooth01(f32 x) {
    x = std::clamp(x, 0.0f, 1.0f);
    return x * x * (3.0f - 2.0f * x);
}

// Columns = basis vectors, i.e. local-to-world for an object with that orientation.
Mat4 basis(const Vec3& x, const Vec3& y, const Vec3& z, const Vec3& origin) {
    Mat4 m = Mat4::identity();
    const Vec3 cols[4] = {x, y, z, origin};
    for (int c = 0; c < 4; ++c) {
        m.m[c][0] = cols[c].x;
        m.m[c][1] = cols[c].y;
        m.m[c][2] = cols[c].z;
    }
    return m;
}

Vec3 rotate_y(const Vec3& v, f32 angle) {
    const f32 c = std::cos(angle), s = std::sin(angle);
    return {c * v.x + s * v.z, v.y, -s * v.x + c * v.z}; // same sense as math::rotate({0,1,0}, angle)
}

// ------------------------------------------------------------------ collision and ray casts

struct Hit {
    f32 t = 1e9f;
    Vec3 normal{0, 1, 0};
    enum class Kind : u8 { None, Terrain, Wall, Target } kind = Kind::None;
    int target = -1;
};

// Slab test in the collider's local frame.
bool ray_obb(const Vec3& o, const Vec3& d, const village::Collider& c, f32& t_out, Vec3& n_out) {
    const Vec3 lo = rotate_y(o - c.center, -c.yaw);
    const Vec3 ld = rotate_y(d, -c.yaw);
    const f32 lo_a[3] = {lo.x, lo.y, lo.z}, ld_a[3] = {ld.x, ld.y, ld.z};
    const f32 h[3] = {c.half_extents.x, c.half_extents.y, c.half_extents.z};
    f32 t0 = 0.0f, t1 = 1e9f;
    int axis = -1;
    f32 sign = 1.0f;
    for (int i = 0; i < 3; ++i) {
        if (std::abs(ld_a[i]) < 1e-8f) {
            if (std::abs(lo_a[i]) > h[i]) {
                return false;
            }
            continue;
        }
        const f32 inv = 1.0f / ld_a[i];
        f32 ta = (-h[i] - lo_a[i]) * inv, tb = (h[i] - lo_a[i]) * inv;
        f32 s = -1.0f;
        if (ta > tb) {
            std::swap(ta, tb);
            s = 1.0f;
        }
        if (ta > t0) {
            t0 = ta;
            axis = i;
            sign = s;
        }
        t1 = std::min(t1, tb);
        if (t0 > t1) {
            return false;
        }
    }
    if (axis < 0) {
        return false; // ray starts inside
    }
    Vec3 ln{0, 0, 0};
    (axis == 0 ? ln.x : axis == 1 ? ln.y : ln.z) = sign;
    t_out = t0;
    n_out = rotate_y(ln, c.yaw);
    return true;
}

bool ray_terrain(const Vec3& o, const Vec3& d, f32 max_t, f32& t_out) {
    constexpr f32 kStep = 0.2f;
    f32 prev_t = 0.0f;
    for (f32 t = kStep; t <= max_t; t += kStep * (1.0f + t * 0.02f)) {
        const Vec3 p = o + d * t;
        if (p.y < village::terrain_height(p.x, p.z)) {
            f32 a = prev_t, b = t;
            for (int i = 0; i < 12; ++i) {
                const f32 m = 0.5f * (a + b);
                const Vec3 q = o + d * m;
                (q.y < village::terrain_height(q.x, q.z) ? b : a) = m;
            }
            t_out = b;
            return true;
        }
        prev_t = t;
    }
    return false;
}

Vec3 terrain_normal(f32 x, f32 z) {
    constexpr f32 e = 0.1f;
    return math::normalize(Vec3{village::terrain_height(x - e, z) - village::terrain_height(x + e, z), 2.0f * e,
                            village::terrain_height(x, z - e) - village::terrain_height(x, z + e)});
}

// ------------------------------------------------------------------ steel popper targets

struct Target {
    Vec3 base;        // ground point under the post
    f32 yaw = 0.0f;   // plate faces +Z rotated by yaw (towards the shooter)
    f32 angle = 0.0f; // knock-down rotation about the base hinge (0 = upright)
    f32 velocity = 0.0f;
    bool down = false;
};

constexpr f32 kPlateRadius = 0.28f;
constexpr f32 kPlateHeight = 1.15f; // plate centre above the hinge

Mat4 target_frame(const Target& t) {
    return math::translate(t.base) * math::rotate({0, 1, 0}, t.yaw) * math::rotate({1, 0, 0}, -t.angle);
}

bool ray_target(const Vec3& o, const Vec3& d, const Target& t, f32& t_out, Vec3& n_out) {
    if (t.down) {
        return false;
    }
    const Mat4 f = target_frame(t);
    const Vec3 c = math::transform_point(f, {0, kPlateHeight, 0});
    const Vec3 n = math::normalize(math::transform_normal(f, {0, 0, 1}));
    const f32 denom = math::dot(d, n);
    if (std::abs(denom) < 1e-5f) {
        return false;
    }
    const f32 tt = math::dot(c - o, n) / denom;
    const Vec3 p = o + d * tt;
    if (tt <= 0.0f || math::length(p - c) > kPlateRadius) {
        return false;
    }
    t_out = tt;
    n_out = denom < 0.0f ? n : -n;
    return true;
}

// ------------------------------------------------------------------ debris and sparks

struct Particle {
    Vec3 position;
    Vec3 velocity;
    Vec3 spin_axis{0, 1, 0};
    f32 spin = 0.0f;
    f32 size = 0.02f;
    f32 life = 0.0f;
    f32 max_life = 1.0f;
    bool spark = false;
};

// ------------------------------------------------------------------ command line

template <typename T>
void parse_number(const char* s, T& out) {
    std::from_chars(s, s + std::strlen(s), out);
}

bool write_ppm(const std::string& path, const std::vector<u8>& rgba, u32 w, u32 h) {
    if (path.size() >= 4 && path.substr(path.size() - 4) == ".png") {
        return image::save_png(path, rgba.data(), w, h);
    }
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) {
        return false;
    }
    std::fprintf(f, "P6\n%u %u\n255\n", w, h);
    for (usize i = 0; i < rgba.size(); i += 4) {
        std::fwrite(&rgba[i], 1, 3, f);
    }
    return std::fclose(f) == 0;
}

struct Quality {
    f32 render_scale;
    u32 shadow_map;
    f32 ssao;
    f32 bounce;
};

std::optional<Quality> quality_preset(std::string_view name, bool software) {
    // Native 2K (2560x1440) at 1.0 render_scale with 4K shadows.
    if (name == "ultra") return Quality{software ? 1.0f : 1.0f, 4096, 0.85f, 0.5f};
    if (name == "high") return Quality{1.0f, 2048, 0.8f, 0.45f};
    if (name == "medium") return Quality{1.0f, 2048, 0.6f, 0.35f};
    if (name == "low") return Quality{0.75f, 1024, 0.35f, 0.2f};
    return std::nullopt;
}

struct SmartAdaptProfile {
    int tier = 4; // 4=Enthusiast RT, 3=Mid RT, 2=Discrete Raster, 1=Integrated/Low
    const char* label = "RTX Enthusiast";
    std::string quality_name = "ultra";
    bool enable_rt = true;
    renderer::Upscaler upscaler = renderer::Upscaler::Off;
    renderer::UpscaleQuality upscale_quality = renderer::UpscaleQuality::Native;
    renderer::AntiAliasing aa = renderer::AntiAliasing::TAA;
};

SmartAdaptProfile detect_smart_hardware_profile(const rhi::DeviceInfo& info) {
    SmartAdaptProfile p{};
    std::string name = info.device_name;
    for (char& c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));

    auto has = [&](std::string_view s) { return name.find(s) != std::string::npos; };

    const bool is_apple_silicon = has("apple m");
    const bool is_igpu = info.software || has("intel(r) uhd") || has("intel(r) hd") ||
                         has("iris") || has("radeon(tm) graphics") || has("vega") ||
                         has("gt 7") || has("gt 6") || has("gtx 6") || has("gtx 7") ||
                         has("llvmpipe") || has("swiftshader");
    const bool is_enthusiast_rt = info.ray_tracing && (
        has("4090") || has("4080") || has("4070") || has("5090") || has("5080") || has("5070") ||
        has("3090") || has("3080") || has("7900") || has("6900") || has("6950") || has("9070"));

    if (is_apple_silicon && !info.ray_tracing) {
        p.tier = 2;
        p.label = "Integrated GPU (High-FPS Raster)";
        p.quality_name = "high";
        p.enable_rt = false;
        p.upscaler = renderer::Upscaler::Off;
        p.aa = renderer::AntiAliasing::TAA;
    } else if (is_igpu && !info.ray_tracing) {
        p.tier = 1;
        p.label = info.software ? "Software Vulkan (Safe)" : "Integrated GPU (Eco 60+ FPS)";
        p.quality_name = "low";
        p.enable_rt = false;
        p.upscaler = renderer::Upscaler::Off;
        p.aa = renderer::AntiAliasing::FXAA;
    } else if (!info.ray_tracing) {
        p.tier = 2;
        p.label = "Discrete Raster GPU (Zero-RT High FPS)";
        p.quality_name = "medium";
        p.enable_rt = false;
        p.upscaler = renderer::Upscaler::Off;
        p.aa = renderer::AntiAliasing::TAA;
    } else if (is_enthusiast_rt) {
        p.tier = 4;
        p.label = "RTX Enthusiast (Ultra Native + RT)";
        p.quality_name = "ultra";
        p.enable_rt = true;
        p.upscaler = renderer::Upscaler::Off;
        p.aa = renderer::AntiAliasing::TAA;
    } else {
        p.tier = 3;
        p.label = "Mid-Range RT / Laptop RTX (High Native + RT)";
        p.quality_name = "high";
        p.enable_rt = true;
        p.upscaler = renderer::Upscaler::Off;
        p.aa = renderer::AntiAliasing::TAA;
    }
    return p;
}

} // namespace

