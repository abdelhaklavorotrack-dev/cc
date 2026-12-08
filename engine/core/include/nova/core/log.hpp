#pragma once

#include "nova/core/result.hpp"
#include "nova/core/types.hpp"

#include <filesystem>
#include <format>
#include <functional>
#include <source_location>
#include <string_view>

namespace nova::log {

enum class Level : u8 { Trace, Debug, Info, Warn, Error, Fatal, Off };

[[nodiscard]] std::string_view to_string(Level level) noexcept;
// Accepts the names printed by to_string (and "warning"), case-insensitive.
[[nodiscard]] Result<Level> parse_level(std::string_view name);

struct Record {
    Level level;
    std::string_view channel;
    std::string_view message;
    std::source_location location;
};

// Sinks may be invoked from any thread but never concurrently: the logger serializes dispatch.
using Sink = std::function<void(const Record&)>;
using SinkId = u32;

SinkId add_sink(Sink sink);
void remove_sink(SinkId id);
// Adds/removes the default stderr sink, which is installed at startup.
void set_console_enabled(bool enabled);

struct FileSinkOptions {
    u64 max_bytes = 8ull * 1024 * 1024; // rotate when the current file would grow past this
    u32 max_files = 3;                  // rotated copies kept: <path>.1 (newest) .. <path>.<max_files>
    bool append = false;                // false: start the file fresh on open
    bool flush_every_record = false;    // true for crash diagnostics; Error and above always flush
};

// Writes "<UTC time> [level] [channel] message" lines to `path`. Io error when the file cannot be opened.
[[nodiscard]] Result<SinkId> add_file_sink(const std::filesystem::path& path, const FileSinkOptions& options = {});

// Global threshold, used by every channel without its own level.
void set_level(Level level) noexcept;
[[nodiscard]] Level level() noexcept;

// Per-channel thresholds override the global level in both directions. Channel names are compared
// case-insensitively, so "Lua" and "lua" share one setting.
void set_channel_level(std::string_view channel, Level level);
void clear_channel_level(std::string_view channel);
void clear_channel_levels();
// Effective threshold for `channel`: its own level if set, else the global one.
[[nodiscard]] Level channel_level(std::string_view channel);

namespace detail {
[[nodiscard]] bool has_channel_levels() noexcept;
}

[[nodiscard]] inline bool enabled(Level l) noexcept { return l >= level() && l != Level::Off; }
[[nodiscard]] inline bool enabled(Level l, std::string_view channel) {
    if (l == Level::Off) return false;
    return detail::has_channel_levels() ? l >= channel_level(channel) : l >= level();
}

// Applies a level spec: "<level>" for the global threshold and "<channel>=<level>" per channel, separated by
// ',' or ';', e.g. "warn,physics=trace,Renderer=debug". Valid parts are applied even when another part is
// invalid; the first invalid part is reported as a Parse error.
[[nodiscard]] Result<void> apply_spec(std::string_view spec);

// Reads NOVA_LOG (a spec for apply_spec) and NOVA_LOG_FILE (path for a rotating file sink). Problems are
// logged as warnings, never fatal. Call once at startup, after installing app-specific sinks.
void init_from_env();

void write(Level level, std::string_view channel, std::string_view message,
           std::source_location location = std::source_location::current());

template <typename... Args>
void writef(Level level, std::string_view channel, std::source_location location,
            std::format_string<Args...> fmt, Args&&... args) {
    if (!enabled(level, channel)) {
        return;
    }
    write(level, channel, std::format(fmt, std::forward<Args>(args)...), location);
}

} // namespace nova::log

#define NOVA_LOG(level, channel, ...)                                                                        \
    ::nova::log::writef((level), (channel), std::source_location::current(), __VA_ARGS__)
#define NOVA_TRACE(channel, ...) NOVA_LOG(::nova::log::Level::Trace, channel, __VA_ARGS__)
#define NOVA_DEBUG(channel, ...) NOVA_LOG(::nova::log::Level::Debug, channel, __VA_ARGS__)
#define NOVA_INFO(channel, ...) NOVA_LOG(::nova::log::Level::Info, channel, __VA_ARGS__)
#define NOVA_WARN(channel, ...) NOVA_LOG(::nova::log::Level::Warn, channel, __VA_ARGS__)
#define NOVA_ERROR(channel, ...) NOVA_LOG(::nova::log::Level::Error, channel, __VA_ARGS__)
#define NOVA_FATAL(channel, ...) NOVA_LOG(::nova::log::Level::Fatal, channel, __VA_ARGS__)
