#include "nova/core/assert.hpp"
#include "nova/core/asset_paths.hpp"
#include "nova/core/fs_atomic.hpp"
#include "nova/core/log.hpp"
#include "nova/core/pak_archive.hpp"
#include "nova/core/result.hpp"
#include "nova/core/time.hpp"

#include <doctest/doctest.h>

#include <atomic>
#include <filesystem>
#include <fstream>

#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace nova;

TEST_CASE("log: sinks receive formatted records at or above the level") {
    std::vector<std::string> got;
    const auto id = log::add_sink([&](const log::Record& r) {
        got.push_back(std::string(r.channel) + ":" + std::string(r.message));
    });
    const auto old = log::level();
    log::set_level(log::Level::Info);

    NOVA_DEBUG("Test", "hidden {}", 1);
    NOVA_INFO("Test", "value={} name={}", 42, "nova");
    NOVA_ERROR("Test", "boom");

    log::set_level(old);
    log::remove_sink(id);
    NOVA_INFO("Test", "after removal");

    REQUIRE(got.size() == 2);
    CHECK(got[0] == "Test:value=42 name=nova");
    CHECK(got[1] == "Test:boom");
}

TEST_CASE("log: Off disables everything") {
    int calls = 0;
    const auto id = log::add_sink([&](const log::Record&) { ++calls; });
    const auto old = log::level();
    log::set_level(log::Level::Off);
    NOVA_FATAL("Test", "nope");
    log::set_level(old);
    log::remove_sink(id);
    CHECK(calls == 0);
}

namespace {
// Restores global and per-channel levels when a test ends, even on a failed REQUIRE.
struct LogLevelGuard {
    log::Level old = log::level();
    ~LogLevelGuard() {
        log::set_level(old);
        log::clear_channel_levels();
    }
};
} // namespace

TEST_CASE("log: channel levels override the global level, case-insensitively") {
    LogLevelGuard guard;
    std::vector<std::string> got;
    const auto id = log::add_sink([&](const log::Record& r) { got.emplace_back(r.channel); });
    log::set_level(log::Level::Warn);
    log::set_channel_level("Physics", log::Level::Debug);
    log::set_channel_level("Renderer", log::Level::Error);

    NOVA_DEBUG("physics", "shown: channel lowered to debug");
    NOVA_WARN("Renderer", "hidden: channel raised to error");
    NOVA_WARN("SomethingNew", "shown: unknown channels follow the global level");
    NOVA_INFO("SomethingNew", "hidden");
    log::remove_sink(id);

    REQUIRE(got.size() == 2);
    CHECK(got[0] == "physics");
    CHECK(got[1] == "SomethingNew");
    CHECK(log::channel_level("PHYSICS") == log::Level::Debug);
    log::clear_channel_level("physics");
    CHECK(log::channel_level("Physics") == log::Level::Warn);
}

TEST_CASE("log: NOVA_LOG spec parsing applies valid parts and reports the first bad one") {
    LogLevelGuard guard;
    REQUIRE(log::apply_spec(" error ; physics = trace,Renderer=WARNING ").has_value());
    CHECK(log::level() == log::Level::Error);
    CHECK(log::channel_level("Physics") == log::Level::Trace);
    CHECK(log::channel_level("renderer") == log::Level::Warn);

    const auto bad = log::apply_spec("info,loud,audio=debug,=warn");
    REQUIRE_FALSE(bad.has_value());
    CHECK(bad.error().code == Errc::Parse);
    CHECK(bad.error().context == "loud");
    CHECK(log::level() == log::Level::Info);                    // applied before the bad part
    CHECK(log::channel_level("Audio") == log::Level::Debug);    // applied after it
    CHECK_FALSE(log::parse_level("verbose").has_value());
}

TEST_CASE("log: file sink rotates and keeps max_files backups") {
    LogLevelGuard guard;
    log::set_level(log::Level::Info);
    std::error_code ec;
    const auto dir = std::filesystem::temp_directory_path(ec) / "nova_test_log_rotation";
    std::filesystem::remove_all(dir, ec);
    const auto path = dir / "run.log";

    auto sink = log::add_file_sink(path, log::FileSinkOptions{.max_bytes = 400, .max_files = 2});
    REQUIRE(sink.has_value());
    log::set_console_enabled(false);
    for (int i = 0; i < 60; ++i) NOVA_INFO("Rotate", "line {:03}", i);
    log::set_console_enabled(true);
    log::remove_sink(*sink); // closes the file

    auto read = [](const std::filesystem::path& p) {
        std::ifstream in(p, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    };
    std::filesystem::path p1 = path, p2 = path, p3 = path;
    p1 += ".1";
    p2 += ".2";
    p3 += ".3";
    CHECK(std::filesystem::exists(p1, ec));
    CHECK(std::filesystem::exists(p2, ec));
    CHECK_FALSE(std::filesystem::exists(p3, ec));
    CHECK(std::filesystem::file_size(path, ec) <= 400u);
    const std::string current = read(path);
    CHECK(current.find("line 059") != std::string::npos);
    CHECK(current.find("[info ] [Rotate]") != std::string::npos);
    CHECK(read(p1).find("line 059") == std::string::npos); // older lines rotated out of the current file
    std::filesystem::remove_all(dir, ec);
}

TEST_CASE("log: concurrent writers reach sinks one at a time and lose nothing") {
    LogLevelGuard guard;
    log::set_level(log::Level::Info);
    std::atomic<int> inside{0};
    std::atomic<int> max_inside{0};
    std::atomic<int> received{0};
    const auto id = log::add_sink([&](const log::Record& r) {
        if (r.channel != "Concurrent") return;
        const int now = inside.fetch_add(1) + 1;
        int prev = max_inside.load();
        while (now > prev && !max_inside.compare_exchange_weak(prev, now)) {
        }
        received.fetch_add(1);
        inside.fetch_sub(1);
    });
    log::set_console_enabled(false);
    std::vector<std::thread> threads;
    for (int t = 0; t < 8; ++t) {
        threads.emplace_back([t] {
            for (int i = 0; i < 200; ++i) NOVA_INFO("Concurrent", "t{} i{}", t, i);
        });
    }
    for (auto& th : threads) th.join();
    log::set_console_enabled(true);
    log::remove_sink(id);
    CHECK(received.load() == 8 * 200);
    CHECK(max_inside.load() == 1);
}

TEST_CASE("assert: NOVA_VERIFY routes failures to the installed handler") {
    CHECK_NOTHROW(NOVA_VERIFY(1 + 1 == 2, "math works"));
    CHECK_THROWS_AS(NOVA_VERIFY(1 + 1 == 3, "math is broken"), std::logic_error);
}

TEST_CASE("time: FrameStats computes avg, min, max and p99") {
    FrameStats stats(100);
    for (int i = 1; i <= 100; ++i) {
        stats.record(static_cast<double>(i)); // 1..100 ms
    }
    const auto s = stats.summarize();
    CHECK(s.frame_count == 100);
    CHECK(s.avg_ms == doctest::Approx(50.5));
    CHECK(s.min_ms == doctest::Approx(1.0));
    CHECK(s.max_ms == doctest::Approx(100.0));
    CHECK(s.p99_ms == doctest::Approx(99.0));
    CHECK(s.one_percent_low_fps == doctest::Approx(1000.0 / 99.0));
}

TEST_CASE("time: FrameStats keeps only the rolling window") {
    FrameStats stats(4);
    for (double v : {100.0, 100.0, 1.0, 2.0, 3.0, 4.0}) {
        stats.record(v);
    }
    const auto s = stats.summarize();
    CHECK(s.frame_count == 4);
    CHECK(s.max_ms == doctest::Approx(4.0));
    CHECK(s.avg_ms == doctest::Approx(2.5));

    stats.clear();
    CHECK(stats.summarize().frame_count == 0);
}

TEST_CASE("time: Stopwatch is monotonic") {
    Stopwatch sw;
    const double a = sw.elapsed_ms();
    const double b = sw.elapsed_ms();
    CHECK(a >= 0.0);
    CHECK(b >= a);
}

TEST_CASE("fs_atomic: Unicode / Arabic scene paths save and overwrite atomically with backup") {
    std::error_code ec;
    const auto dir = std::filesystem::temp_directory_path(ec) / std::filesystem::path(u8"nova_test_مشهد_حفظ");
    std::filesystem::remove_all(dir, ec);
    const auto file = dir / std::filesystem::path(u8"مشهد_تجربة.nscene");

    CHECK(core::write_file_atomic(file, "v1_payload", core::AtomicWriteOptions{.keep_backup = true}).has_value());
    CHECK(std::filesystem::exists(file, ec));

    CHECK(core::write_file_atomic(file, "v2_payload_updated", core::AtomicWriteOptions{.keep_backup = true}).has_value());

    std::filesystem::path bak = file;
    bak += L".bak";
    CHECK(std::filesystem::exists(bak, ec));

    std::ifstream in(file, std::ios::binary);
    std::string got((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    CHECK(got == "v2_payload_updated");

    std::filesystem::remove_all(dir, ec);
}

TEST_CASE("asset_paths: --assets-dir override is searched first and resolves relative assets") {
    std::error_code ec;
    const auto root = std::filesystem::temp_directory_path(ec) / "nova_test_asset_root";
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root / "textures", ec);
    { std::ofstream(root / "textures" / "probe.png") << "x"; }

    core::set_assets_dir_override(root);
    const auto roots = core::asset_root_candidates();
    REQUIRE(!roots.empty());
    CHECK(roots.front() == std::filesystem::weakly_canonical(root, ec));
    CHECK(core::asset_root() == roots.front());

    const auto found = core::resolve_asset("textures/probe.png");
    REQUIRE(found.has_value());
    CHECK(std::filesystem::equivalent(*found, root / "textures" / "probe.png", ec));
    CHECK_FALSE(core::resolve_asset("textures/does_not_exist_nova.png").has_value());

    core::set_assets_dir_override({});
    std::filesystem::remove_all(root, ec);
}

TEST_CASE("asset_paths: diagnostics_dir is a writable directory") {
    std::error_code ec;
    CHECK(std::filesystem::is_directory(core::diagnostics_dir(), ec));
}

namespace {
Result<int> parse_positive(int v) {
    if (v <= 0) return fail(Errc::InvalidArgument, "must be positive", "v=" + std::to_string(v));
    return v;
}

Result<void> check_both(int a, int b) {
    NOVA_TRY(parse_positive(a));
    NOVA_TRY(parse_positive(b));
    return {};
}
} // namespace

TEST_CASE("core: Result propagates error through NOVA_TRY") {
    CHECK(check_both(1, 2).has_value());
    const auto r = check_both(1, -3);
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().code == Errc::InvalidArgument);
    CHECK(r.error().context == "v=-3");
    CHECK(r.error().describe() == "must be positive (v=-3)");
}

TEST_CASE("core: pak mount of missing file yields Errc::NotFound with path in context") {
    std::error_code ec;
    const auto path = std::filesystem::temp_directory_path(ec) / "nova_test_definitely_missing.npak";
    std::filesystem::remove(path, ec);
    pak::PakArchive pak;
    const auto r = pak.mount(path);
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().code == Errc::NotFound);
    CHECK(r.error().context.find("nova_test_definitely_missing.npak") != std::string::npos);
    CHECK_FALSE(pak.is_mounted());
}

TEST_CASE("core: pak mount of a non-archive yields Errc::Parse") {
    std::error_code ec;
    const auto path = std::filesystem::temp_directory_path(ec) / "nova_test_not_a_pak.npak";
    { std::ofstream(path, std::ios::binary) << "this is not an npak archive, just text padding the header"; }
    pak::PakArchive pak;
    const auto r = pak.mount(path);
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().code == Errc::Parse);
    std::filesystem::remove(path, ec);
}

TEST_CASE("core: write_file_atomic with an empty path yields Errc::InvalidArgument") {
    const auto r = core::write_file_atomic(std::filesystem::path{}, "x");
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().code == Errc::InvalidArgument);
}

TEST_CASE("core: write_file_atomic into an unwritable location yields Errc::Io") {
    std::error_code ec;
    // A regular file used as a parent directory cannot hold the temp file on any platform.
    const auto blocker = std::filesystem::temp_directory_path(ec) / "nova_test_blocker_file";
    { std::ofstream(blocker) << "x"; }
    const auto r = core::write_file_atomic(blocker / "child.txt", "payload");
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().code == Errc::Io);
    CHECK(r.error().context.find("child.txt") != std::string::npos);
    std::filesystem::remove(blocker, ec);
}
