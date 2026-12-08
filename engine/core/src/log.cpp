#include "nova/core/log.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <system_error>
#include <vector>

namespace nova::log {
namespace {

struct SinkEntry {
    SinkId id;
    Sink sink;
};

struct Registry {
    std::mutex mutex;     // guards `sinks` and the ids
    std::recursive_mutex dispatch; // serializes sink calls; recursive so a sink may itself log
    std::vector<SinkEntry> sinks;
    SinkId next_id = 1;
    SinkId console_id = 0;
};

void console_sink(const Record& r) {
    std::FILE* out = r.level >= Level::Warn ? stderr : stdout;
    std::fprintf(out, "[%-5.*s] [%.*s] %.*s\n", static_cast<int>(to_string(r.level).size()),
                 to_string(r.level).data(), static_cast<int>(r.channel.size()), r.channel.data(),
                 static_cast<int>(r.message.size()), r.message.data());
    if (r.level >= Level::Error) {
        std::fflush(out);
    }
}

Registry& registry() {
    static Registry* reg = [] {
        auto* r = new Registry(); // intentionally leaked: usable during static destruction
        r->console_id = r->next_id++;
        r->sinks.push_back({r->console_id, &console_sink});
        return r;
    }();
    return *reg;
}

#if defined(NDEBUG)
std::atomic<Level> g_level{Level::Info};
#else
std::atomic<Level> g_level{Level::Debug};
#endif

struct ChannelLevels {
    std::shared_mutex mutex;
    std::vector<std::pair<std::string, Level>> entries; // keys lowercased
};

ChannelLevels& channel_levels() {
    static auto* levels = new ChannelLevels(); // leaked for the same reason as the registry
    return *levels;
}

std::atomic<bool> g_has_channel_levels{false};

[[nodiscard]] char lower(char c) noexcept { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

[[nodiscard]] std::string lowered(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = lower(c);
    return out;
}

[[nodiscard]] bool iequals(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (usize i = 0; i < a.size(); ++i) {
        if (lower(a[i]) != lower(b[i])) return false;
    }
    return true;
}

[[nodiscard]] std::string_view trim(std::string_view s) noexcept {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
    return s;
}

// "2026-12-08 17:05:03.123Z"
[[nodiscard]] std::string utc_timestamp() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t secs = std::chrono::system_clock::to_time_t(now);
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000;
    std::tm tm{};
#if defined(_WIN32)
    gmtime_s(&tm, &secs);
#else
    gmtime_r(&secs, &tm);
#endif
    char buf[32];
    const usize n = std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &tm);
    return std::string(buf, n) + std::format(".{:03}Z", static_cast<int>(ms));
}

class RotatingFile {
public:
    RotatingFile(std::filesystem::path path, FileSinkOptions options) : path_(std::move(path)), opts_(options) {}

    [[nodiscard]] bool open(bool append) {
        std::error_code ec;
        if (path_.has_parent_path()) std::filesystem::create_directories(path_.parent_path(), ec);
        written_ = append ? std::filesystem::file_size(path_, ec) : 0;
        if (ec) written_ = 0;
        file_.open(path_, std::ios::binary | (append ? std::ios::app : std::ios::trunc));
        return file_.is_open();
    }

    void write(const Record& r) {
        std::string line = std::format("{} [{:<5}] [{}] {}\n", utc_timestamp(), to_string(r.level), r.channel,
                                       r.message);
        std::lock_guard lock(mutex_);
        if (written_ > 0 && written_ + line.size() > opts_.max_bytes) rotate();
        if (!file_.is_open()) return;
        file_.write(line.data(), static_cast<std::streamsize>(line.size()));
        written_ += line.size();
        if (opts_.flush_every_record || r.level >= Level::Error) file_.flush();
    }

private:
    [[nodiscard]] std::filesystem::path numbered(u32 n) const {
        std::filesystem::path p = path_;
        p += "." + std::to_string(n);
        return p;
    }

    void rotate() {
        file_.close();
        std::error_code ec;
        if (opts_.max_files > 0) {
            std::filesystem::remove(numbered(opts_.max_files), ec);
            for (u32 i = opts_.max_files; i > 1; --i) {
                if (std::filesystem::exists(numbered(i - 1), ec)) std::filesystem::rename(numbered(i - 1), numbered(i), ec);
            }
            std::filesystem::rename(path_, numbered(1), ec);
        }
        file_.open(path_, std::ios::binary | std::ios::trunc);
        written_ = 0;
    }

    std::mutex mutex_;
    std::filesystem::path path_;
    FileSinkOptions opts_;
    std::ofstream file_;
    u64 written_ = 0;
};

} // namespace

std::string_view to_string(Level level) noexcept {
    switch (level) {
    case Level::Trace: return "trace";
    case Level::Debug: return "debug";
    case Level::Info: return "info";
    case Level::Warn: return "warn";
    case Level::Error: return "error";
    case Level::Fatal: return "fatal";
    case Level::Off: return "off";
    }
    return "?";
}

Result<Level> parse_level(std::string_view name) {
    name = trim(name);
    for (Level l : {Level::Trace, Level::Debug, Level::Info, Level::Warn, Level::Error, Level::Fatal, Level::Off}) {
        if (iequals(name, to_string(l))) return l;
    }
    if (iequals(name, "warning")) return Level::Warn;
    return fail(Errc::Parse, "unknown log level", std::string(name));
}

SinkId add_sink(Sink sink) {
    auto& reg = registry();
    std::scoped_lock lock(reg.mutex);
    const SinkId id = reg.next_id++;
    reg.sinks.push_back({id, std::move(sink)});
    return id;
}

void remove_sink(SinkId id) {
    auto& reg = registry();
    std::scoped_lock lock(reg.mutex);
    std::erase_if(reg.sinks, [id](const SinkEntry& e) { return e.id == id; });
    if (id == reg.console_id) {
        reg.console_id = 0;
    }
}

void set_console_enabled(bool enabled) {
    auto& reg = registry();
    std::scoped_lock lock(reg.mutex);
    const bool present = reg.console_id != 0;
    if (enabled && !present) {
        reg.console_id = reg.next_id++;
        reg.sinks.push_back({reg.console_id, &console_sink});
    } else if (!enabled && present) {
        const SinkId id = reg.console_id;
        std::erase_if(reg.sinks, [id](const SinkEntry& e) { return e.id == id; });
        reg.console_id = 0;
    }
}

Result<SinkId> add_file_sink(const std::filesystem::path& path, const FileSinkOptions& options) {
    auto file = std::make_shared<RotatingFile>(path, options);
    if (!file->open(options.append)) {
        return fail(Errc::Io, "cannot open log file", path.string());
    }
    return add_sink([file](const Record& r) { file->write(r); });
}

void set_level(Level level) noexcept { g_level.store(level, std::memory_order_relaxed); }
Level level() noexcept { return g_level.load(std::memory_order_relaxed); }

void set_channel_level(std::string_view channel, Level lvl) {
    auto& cl = channel_levels();
    std::unique_lock lock(cl.mutex);
    for (auto& [name, l] : cl.entries) {
        if (iequals(name, channel)) {
            l = lvl;
            return;
        }
    }
    cl.entries.emplace_back(lowered(channel), lvl);
    g_has_channel_levels.store(true, std::memory_order_release);
}

void clear_channel_level(std::string_view channel) {
    auto& cl = channel_levels();
    std::unique_lock lock(cl.mutex);
    std::erase_if(cl.entries, [&](const auto& e) { return iequals(e.first, channel); });
    g_has_channel_levels.store(!cl.entries.empty(), std::memory_order_release);
}

void clear_channel_levels() {
    auto& cl = channel_levels();
    std::unique_lock lock(cl.mutex);
    cl.entries.clear();
    g_has_channel_levels.store(false, std::memory_order_release);
}

Level channel_level(std::string_view channel) {
    if (g_has_channel_levels.load(std::memory_order_acquire)) {
        auto& cl = channel_levels();
        std::shared_lock lock(cl.mutex);
        for (const auto& [name, l] : cl.entries) {
            if (iequals(name, channel)) return l;
        }
    }
    return level();
}

bool detail::has_channel_levels() noexcept { return g_has_channel_levels.load(std::memory_order_acquire); }

Result<void> apply_spec(std::string_view spec) {
    Result<void> result{};
    while (!spec.empty()) {
        const usize cut = spec.find_first_of(",;");
        const std::string_view part = trim(spec.substr(0, cut));
        spec = cut == std::string_view::npos ? std::string_view{} : spec.substr(cut + 1);
        if (part.empty()) continue;

        const usize eq = part.find('=');
        const std::string_view channel = eq == std::string_view::npos ? std::string_view{} : trim(part.substr(0, eq));
        const auto lvl = parse_level(eq == std::string_view::npos ? part : part.substr(eq + 1));
        if (!lvl || (eq != std::string_view::npos && channel.empty())) {
            if (result) result = fail(Errc::Parse, "invalid NOVA_LOG entry", std::string(part));
            continue;
        }
        if (eq == std::string_view::npos) {
            set_level(*lvl);
        } else {
            set_channel_level(channel, *lvl);
        }
    }
    return result;
}

void init_from_env() {
    if (const char* spec = std::getenv("NOVA_LOG"); spec && *spec) {
        if (auto r = apply_spec(spec); !r) {
            NOVA_WARN("Core", "NOVA_LOG: {}", r.error().describe());
        }
    }
    if (const char* file = std::getenv("NOVA_LOG_FILE"); file && *file) {
        if (auto r = add_file_sink(file, FileSinkOptions{.append = true}); !r) {
            NOVA_WARN("Core", "NOVA_LOG_FILE: {}", r.error().describe());
        }
    }
}

void write(Level lvl, std::string_view channel, std::string_view message, std::source_location location) {
    if (!enabled(lvl, channel)) {
        return;
    }
    const Record record{lvl, channel, message, location};
    auto& reg = registry();
    std::vector<Sink> snapshot;
    {
        std::scoped_lock lock(reg.mutex);
        snapshot.reserve(reg.sinks.size());
        for (const auto& entry : reg.sinks) {
            snapshot.push_back(entry.sink);
        }
    }
    // Snapshot first so a sink can add/remove sinks; dispatch under its own lock so sinks never run at once.
    std::scoped_lock dispatch(reg.dispatch);
    for (const auto& sink : snapshot) {
        sink(record);
    }
}

} // namespace nova::log
