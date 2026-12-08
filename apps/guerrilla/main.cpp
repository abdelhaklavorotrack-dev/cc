// NOVA "Guerrilla" demo game: first-person walk through the mountain village at golden hour with
// an AK rifle, shooting steel popper targets. Built on WorldRenderer (shadows, contact AO, SSAO,
// colour bleed, bloom, FXAA) plus the PBR asset path for the hands and rifle.
//
//   nova_guerrilla [--quality ultra|high|medium|low] [--render-scale S] [--width W --height H] [--no-vsync]
//                  [--viewmodel file.glb | --procedural-viewmodel] [--validation]
//                  [--headless --frames N --screenshot out.ppm [--ads] [--fire] [--reload]]
//
// Controls: mouse look, WASD move, Shift sprint, Space jump, LMB fire (full auto), RMB aim down
// sights, R reload, Esc quit. Exit code 77 means no usable Vulkan device.

#include "nova/core/cpu_profiler.hpp"
#include "nova/core/asset_paths.hpp"
#include "nova/core/log.hpp"
#include "nova/core/time.hpp"
#include "nova/platform/window.hpp"
#include "nova/renderer/nextgen_renderer.hpp"
#include "nova/renderer/png_image.hpp"
#include "nova/renderer/ui_overlay.hpp"
#include "nova/renderer/web_ui.hpp"
#include "nova/renderer/world_renderer.hpp"
#include "nova/rhi/rhi.hpp"

#include "nova_craft.hpp"
#include "rig_viewmodel.hpp"
#include "splash_screen.hpp"
#include "video_recorder.hpp"
#include "viewmodel.hpp"
#include "village_scene.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <csignal>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <exception>
#include <filesystem>
#include <fstream>
#include <memory>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

using namespace nova;
using math::Mat4;
using math::Vec3;
using math::Vec4;
using renderer::MeshData;
using renderer::WorldDrawItem;

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
// Ask hybrid-graphics laptop drivers to run this process on the dedicated NVIDIA / AMD GPU.
extern "C" {
__declspec(dllexport) unsigned long NvOptimusEnablement = 1;
__declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;
}
#endif

#include "loop/app_helpers.inl"
#include "nova/core/crash_reporter.hpp"
#include "nova/core/pak_archive.hpp"

int main(int argc, char** argv) {
    nova::crash::install_crash_handler("crashes", "NOVA Studio 1.0");
    {
        std::error_code pak_ec;
        if (std::filesystem::exists("assets.npak", pak_ec)) {
            (void)nova::pak::global_pak().mount("assets.npak");
        }
    }
#if defined(NOVA_SILENT_BUILD)
    // Shipping build: absolutely no output. Remove the default stderr/stdout sink and gate every
    // NOVA_LOG call (including errors) at the source, before any subsystem can emit a line.
    nova::log::set_console_enabled(false);
    nova::log::set_level(nova::log::Level::Off);
#else
    // Crash diagnostics: every log line also goes to nova_last_run.log (flushed per line, so a device-lost /
    // freeze still leaves the last lines on disk). Overwritten on each run.
    {
        static std::FILE* g_log_file = std::fopen("nova_last_run.log", "w");
        if (g_log_file) {
            (void)nova::log::add_sink([](const nova::log::Record& r) {
                std::fprintf(g_log_file, "[%.*s] [%.*s] %.*s\n",
                             static_cast<int>(nova::log::to_string(r.level).size()), nova::log::to_string(r.level).data(),
                             static_cast<int>(r.channel.size()), r.channel.data(),
                             static_cast<int>(r.message.size()), r.message.data());
                std::fflush(g_log_file);
            });
        }
    }
#endif
#ifdef _WIN32
    // Portable Mode Anchor: if an `assets/` folder sits next to the .exe, lock working directory there
    // so the portable bundle runs cleanly from ANY drive, USB stick, or Desktop shortcut!
    {
        wchar_t exe_buf[4096]{};
        const DWORD len = GetModuleFileNameW(nullptr, exe_buf, 4096);
        if (len > 0 && len < 4096) {
            std::error_code ec;
            const std::filesystem::path exe_dir = std::filesystem::path(exe_buf).parent_path();
            if (std::filesystem::exists(exe_dir / "assets", ec)) {
                std::filesystem::current_path(exe_dir, ec);
            }
            // The archive was looked up in the launch folder above; a shortcut can start the exe elsewhere.
            if (!nova::pak::global_pak().is_mounted() && std::filesystem::exists(exe_dir / "assets.npak", ec)) {
                (void)nova::pak::global_pak().mount(exe_dir / "assets.npak");
            }
        }
    }
#elif defined(__APPLE__)
    // macOS Portable / .app Bundle Anchor: supports both NOVA-Studio.app/Contents/Resources/assets and ./assets
    {
        char exe_buf[4096]{};
        uint32_t sz = sizeof(exe_buf);
        if (_NSGetExecutablePath(exe_buf, &sz) == 0) {
            std::error_code ec;
            const std::filesystem::path exe_dir = std::filesystem::weakly_canonical(exe_buf, ec).parent_path();
            const std::filesystem::path bundle_res = exe_dir.parent_path() / "Resources";
            if (std::filesystem::exists(bundle_res / "assets", ec)) {
                std::filesystem::current_path(bundle_res, ec);
            } else if (std::filesystem::exists(exe_dir / "assets", ec)) {
                std::filesystem::current_path(exe_dir, ec);
            }
        }
    }
#endif
#if defined(_WIN32)
    install_nova_crash_handlers();
#endif
    platform::WindowDesc wdesc;
    wdesc.title = "NOVA Studio 1.0 (Portable Smart-Adapt)";
    wdesc.width = 2560;
    wdesc.height = 1440;
    wdesc.borderless_chrome = true;
    rhi::DeviceDesc ddesc;
    u64 max_frames = 0;
    std::string screenshot;
    std::string quality_name = "auto";
    bool quality_explicit = false;
    std::string viewmodel_path;
    std::string drop_model_path;
    bool procedural_viewmodel = false;
    f32 render_scale_override = 0.0f;
    bool script_ads = false;
    bool script_fire = false;
    bool script_reload = false;
    bool force_editor = false;
    bool force_play = false;
    std::string game_manifest_arg;
    std::string export_game_dir_arg;
    std::string scene_check_in_arg;  // --scene-check <in> <out>: load + finish imports + save, then exit
    std::string scene_check_out_arg;
    bool cli_width_set = false;
    bool cli_height_set = false;
    bool cli_novsync_set = false;
    bool start_new_scene = false;
    bool start_clay_scene = false;
    bool start_benchmark_scene = false;
    bool start_demo_scene = false;
    bool start_rose_scene = false;
    bool start_dark_empty = false;
    bool start_megalights = false;
    bool start_ocean = false;
    bool start_swe = false;
    bool start_pathtrace = false;
    bool start_pt_raw = false;
    bool start_nextgen_pt = false;
    std::string start_dlss;
    bool script_pan = false;
    bool start_hide_ui = false;
    bool start_web_menu = false;
    std::string custom_menu_html;
    bool force_village = false;
    bool no_rt = false;
    bool no_taa = false;
    u32 rt_view = 0;
    bool has_cam_override = false;
    Vec3 cam_pos_override{0.5f, 0.0f, 9.0f};
    f32 cam_yaw_deg = -90.0f;
    f32 cam_pitch_deg = 0.5f;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        const bool has_value = i + 1 < argc;
#if defined(NOVA_SHIPPING_GAME)
        // Shipping game runtime: players get display options only. --editor, --export-game, demo
        // scenes, --game <other manifest> and every debug flag are ignored, so a shipped game can
        // never be turned back into the Studio from the command line.
        if (arg != "--width" && arg != "--height" && arg != "--no-vsync" && arg != "--no-rt" &&
            arg != "--no-taa" && arg != "--dlss" && arg != "--quality" && arg != "--render-scale") {
            continue;
        }
#endif
        if (arg == "--assets-dir" && has_value) {
            core::set_assets_dir_override(argv[++i]);
        } else if (arg == "--headless") {
            wdesc.backend = platform::Backend::Headless;
        } else if (arg == "--frames" && has_value) {
            parse_number(argv[++i], max_frames);
        } else if (arg == "--width" && has_value) {
            parse_number(argv[++i], wdesc.width);
            cli_width_set = true;
        } else if (arg == "--height" && has_value) {
            parse_number(argv[++i], wdesc.height);
            cli_height_set = true;
        } else if (arg == "--no-vsync") {
            ddesc.vsync = false;
            cli_novsync_set = true;
        } else if (arg == "--validation") {
            ddesc.validation = true;
        } else if (arg == "--render-scale" && has_value) {
            parse_number(argv[++i], render_scale_override);
        } else if (arg == "--viewmodel" && has_value) {
            viewmodel_path = argv[++i];
        } else if (arg == "--drop-model" && has_value) {
            drop_model_path = argv[++i];
        } else if (arg == "--procedural-viewmodel") {
            procedural_viewmodel = true;
        } else if (arg == "--quality" && has_value) {
            quality_name = argv[++i];
            quality_explicit = true;
        } else if (arg == "--screenshot" && has_value) {
            screenshot = argv[++i];
        } else if (arg == "--ads") {
            script_ads = true;
        } else if (arg == "--reload") {
            script_reload = true;
        } else if (arg == "--fire") {
            script_fire = true;
        } else if (arg == "--editor") {
            force_editor = true;
        } else if (arg == "--play") {
            force_play = true;
        } else if (arg == "--game" && has_value) {
            game_manifest_arg = argv[++i];
        } else if (arg == "--export-game" && has_value) {
            export_game_dir_arg = argv[++i];
        } else if (arg == "--scene-check" && i + 2 < argc) {
            scene_check_in_arg = argv[++i];
            scene_check_out_arg = argv[++i];
        } else if (arg == "--new-scene") {
            start_new_scene = true;
        } else if (arg == "--clay-test") {
            start_clay_scene = true;
        } else if (arg == "--benchmark") {
            start_benchmark_scene = true;
        } else if (arg == "--demo" || arg == "--showcase") {
            start_demo_scene = true;
        } else if (arg == "--rose") {
            start_rose_scene = true;
        } else if (arg == "--dark-empty") {
            start_dark_empty = true;
        } else if (arg == "--megalights") {
            start_megalights = true;
        } else if (arg == "--ocean") {
            start_ocean = true;
        } else if (arg == "--swe") {
            start_swe = true;
        } else if (arg == "--pathtrace") {
            start_pathtrace = true;
        } else if (arg == "--pt-raw") {
            start_pathtrace = true;
            start_pt_raw = true;
        } else if (arg == "--nextgen-pt") {
            start_nextgen_pt = true;
        } else if (arg == "--pan") {
            script_pan = true;
        } else if (arg == "--hide-ui") {
            start_hide_ui = true;
        } else if (arg == "--menu") {
            start_web_menu = true;
        } else if (arg == "--menu-html" && has_value) {
            custom_menu_html = argv[++i];
            start_web_menu = true;
        } else if (arg == "--village") {
            force_village = true;
        } else if (arg == "--no-rt") {
            no_rt = true; // raster lighting path even on ray-tracing GPUs (A/B comparisons)
        } else if (arg == "--no-taa") {
            no_taa = true; // FXAA instead of temporal anti-aliasing (A/B comparisons)
        } else if (arg == "--dlss" && has_value) {
            start_dlss = argv[++i]; // off|dlaa|quality|balanced|performance|ultra
        } else if (arg == "--rt-view" && has_value) {
            parse_number(argv[++i], rt_view); // 1 shadow, 2 AO, 3 indirect light
        } else if (arg == "--cam" && i + 5 < argc) {
            parse_number(argv[++i], cam_pos_override.x);
            parse_number(argv[++i], cam_pos_override.y);
            parse_number(argv[++i], cam_pos_override.z);
            parse_number(argv[++i], cam_yaw_deg);
            parse_number(argv[++i], cam_pitch_deg);
            has_cam_override = true;
        }
    }
    const bool headless = wdesc.backend == platform::Backend::Headless;
    if (headless && max_frames == 0) {
        max_frames = 90;
    }


    #include "loop/app_init_webui.inl"

    for (u64 frame = 0; max_frames == 0 || frame < max_frames; ++frame) {
        prof::begin_frame(); // CPU frame profiler (Profiler window, NOVA_CPU_PROFILE=1 logs it)
        #include "loop/frame_input_play.inl"
        #include "loop/frame_render_dual.inl"
        prof::end_frame();
    }

    device->wait_idle();
    web_ui.shutdown(*device);
    studio.shutdown_gpu_resources(*device);
    int exit_code = 0;
    if (video_rec.is_recording()) {
        world.set_stream_recording(false, 0, 0, 60.0f, {});
        video_rec.stop();
    }
    if (!screenshot.empty()) {
        std::vector<u8> pixels;
        const rhi::Extent e = device->back_buffer_extent();
        if (headless && device->read_back(pixels) && write_ppm(screenshot, pixels, e.width, e.height)) {
            NOVA_INFO("Guerrilla", "wrote {}", screenshot);
        } else {
            NOVA_ERROR("Guerrilla", "failed to write screenshot {} (requires --headless)", screenshot);
            exit_code = 1;
        }
    }
    const auto c = cpu_stats.summarize();
    const auto g = gpu_stats.summarize();
    NOVA_INFO("Guerrilla", "exit: CPU avg {:.2f} ms p99 {:.2f} ms | GPU avg {:.2f} ms p99 {:.2f} ms | {} shots, {} hits",
              c.avg_ms, c.p99_ms, g.avg_ms, g.p99_ms, shots_fired, hits);
    if (!smooth_passes.empty()) {
        std::string line;
        for (const auto& sp : smooth_passes) {
            if (!line.empty()) line += " | ";
            line += std::format("{}:{:.2f}ms", sp.name, sp.ms);
        }
        NOVA_INFO("GPU-Prof", "per-pass avg: {}", line);
    }
    if (device->validation_error_count() > 0) {
        NOVA_ERROR("Guerrilla", "{} Vulkan validation errors", device->validation_error_count());
        exit_code = 1;
    }
    // If background RT PSO compilation is still trapped inside the GPU driver (e.g. 35s cold NVVM compile),
    // save all completed PSOs to disk and exit cleanly right away instead of hanging the closed window (AppHangB1)!
    if (world.rt_ignition_status().compiling) {
        device->cancel_pipeline_builds();
        device->flush_pipeline_cache();
        std::fflush(nullptr);
        std::_Exit(exit_code);
    }
    return exit_code;
}
