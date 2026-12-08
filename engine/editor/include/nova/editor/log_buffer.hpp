#pragma once

// NOVA Studio 1.0 — Thread-Safe Live Engine Output Log Ring Buffer
// - Attaches as a zero-overhead sink to nova::log::add_sink()
// - Bounded circular storage (default 512 entries) so memory stays flat forever
// - Exposes instant error/warning counters for the Studio Status Bar & Output Log tab

#include "nova/core/log.hpp"
#include "nova/core/types.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <deque>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace nova::editor {

struct LogEntry {
    log::Level level = log::Level::Info;
    std::string timestamp;
    std::string channel;
    std::string message;
};

class EditorLogBuffer {
public:
    explicit EditorLogBuffer(usize max_entries = 512) : max_entries_(std::max<usize>(16, max_entries)) {}
    ~EditorLogBuffer() { detach(); }
    EditorLogBuffer(const EditorLogBuffer&) = delete;
    EditorLogBuffer& operator=(const EditorLogBuffer&) = delete;

    void attach() {
        std::lock_guard lock(mtx_);
        if (sink_id_ != 0) return;
        sink_id_ = log::add_sink([this](const log::Record& r) { this->push(r); });
    }

    void detach() {
        log::SinkId id = 0;
        {
            std::lock_guard lock(mtx_);
            id = sink_id_;
            sink_id_ = 0;
        }
        if (id != 0) log::remove_sink(id);
    }

    void push(const log::Record& r) {
        char tbuf[16]{};
        const auto now = std::chrono::system_clock::now();
        const std::time_t tt = std::chrono::system_clock::to_time_t(now);
        std::tm tm_local{};
#ifdef _WIN32
        localtime_s(&tm_local, &tt);
#else
        localtime_r(&tt, &tm_local);
#endif
        std::snprintf(tbuf, sizeof(tbuf), "%02d:%02d:%02d", tm_local.tm_hour, tm_local.tm_min, tm_local.tm_sec);

        std::lock_guard lock(mtx_);
        if (entries_.size() >= max_entries_) {
            const auto dropped = entries_.front().level;
            entries_.pop_front();
            if (dropped == log::Level::Warn && warn_count_ > 0) --warn_count_;
            if (dropped >= log::Level::Error && error_count_ > 0) --error_count_;
        }
        entries_.push_back({r.level, tbuf, std::string(r.channel), std::string(r.message)});
        if (r.level == log::Level::Warn) ++warn_count_;
        else if (r.level >= log::Level::Error) ++error_count_;
        ++generation_;
    }

    void clear() {
        std::lock_guard lock(mtx_);
        entries_.clear();
        warn_count_ = 0;
        error_count_ = 0;
        ++generation_;
    }

    [[nodiscard]] u32 warn_count() const {
        std::lock_guard lock(mtx_);
        return warn_count_;
    }
    [[nodiscard]] u32 error_count() const {
        std::lock_guard lock(mtx_);
        return error_count_;
    }
    [[nodiscard]] usize size() const {
        std::lock_guard lock(mtx_);
        return entries_.size();
    }
    [[nodiscard]] u64 generation() const {
        std::lock_guard lock(mtx_);
        return generation_;
    }

    // Copies matching entries into `out` for zero-lock UI rendering.
    void copy_filtered(std::vector<LogEntry>& out, int level_filter, std::string_view query) const {
        // level_filter: 0 = All, 1 = Info+, 2 = Warn+, 3 = Error+
        std::string q;
        q.reserve(query.size());
        for (unsigned char c : query) q.push_back(static_cast<char>(std::tolower(c)));

        std::lock_guard lock(mtx_);
        out.clear();
        out.reserve(entries_.size());
        for (const auto& e : entries_) {
            if (level_filter == 1 && e.level < log::Level::Info) continue;
            if (level_filter == 2 && e.level != log::Level::Warn) continue;
            if (level_filter == 3 && e.level < log::Level::Error) continue;
            if (!q.empty()) {
                auto contains_ci = [&](const std::string& s) {
                    std::string lo;
                    lo.reserve(s.size());
                    for (unsigned char c : s) lo.push_back(static_cast<char>(std::tolower(c)));
                    return lo.find(q) != std::string::npos;
                };
                if (!contains_ci(e.message) && !contains_ci(e.channel)) continue;
            }
            out.push_back(e);
        }
    }

private:
    usize max_entries_ = 512;
    mutable std::mutex mtx_;
    log::SinkId sink_id_ = 0;
    std::deque<LogEntry> entries_;
    u32 warn_count_ = 0;
    u32 error_count_ = 0;
    u64 generation_ = 0;
};

} // namespace nova::editor
