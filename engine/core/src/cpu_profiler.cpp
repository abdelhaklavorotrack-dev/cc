#include "nova/core/cpu_profiler.hpp"

#include "nova/core/log.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <format>
#include <thread>
#include <vector>

namespace nova::prof {

namespace {

using Clock = std::chrono::steady_clock;

struct Entry {
    Section s;
    f64 frame_ms = 0.0;   // accumulated this frame
    u32 frame_calls = 0;
    f64 window_max = 0.0; // max over the current window
};

struct State {
    std::thread::id main{};
    bool have_main = false;
    std::vector<Entry> entries; // first-seen order
    std::vector<usize> stack;   // open scopes (indices into entries)
    std::vector<Clock::time_point> stack_t0;
    Clock::time_point frame_t0{};
    bool frame_open = false;
    f64 frame_avg = 0.0;
    f64 frame_max = 0.0;
    f64 frame_window_max = 0.0;
    Clock::time_point window_t0{};
    Clock::time_point log_t0{};
    std::vector<Section> published;
};

State& st() {
    static State s;
    return s;
}

bool on_main() noexcept {
    State& s = st();
    return s.have_main && std::this_thread::get_id() == s.main;
}

constexpr f64 kSmooth = 0.05; // ~20-frame exponential average

} // namespace

bool log_enabled() noexcept {
    static const bool on = [] {
        const char* v = std::getenv("NOVA_CPU_PROFILE");
        return v && *v && std::strcmp(v, "0") != 0;
    }();
    return on;
}

void begin_frame() noexcept {
    State& s = st();
    if (!s.have_main) {
        s.main = std::this_thread::get_id();
        s.have_main = true;
        s.window_t0 = s.log_t0 = Clock::now();
    }
    if (!on_main()) return;
    const auto now = Clock::now();
    if (s.frame_open) {
        const f64 ms = std::chrono::duration<f64, std::milli>(now - s.frame_t0).count();
        s.frame_avg = s.frame_avg == 0.0 ? ms : s.frame_avg + (ms - s.frame_avg) * kSmooth;
        s.frame_window_max = std::max(s.frame_window_max, ms);
    }
    s.frame_t0 = now;
    s.frame_open = true;
    s.stack.clear();
    s.stack_t0.clear();
    for (Entry& e : s.entries) {
        e.frame_ms = 0.0;
        e.frame_calls = 0;
    }
}

void end_frame() noexcept {
    State& s = st();
    if (!on_main()) return;
    const auto now = Clock::now();
    const bool window_done = std::chrono::duration<f64>(now - s.window_t0).count() >= 1.0;
    for (Entry& e : s.entries) {
        e.s.last_ms = e.frame_ms;
        e.s.calls = e.frame_calls;
        e.s.avg_ms = e.s.avg_ms == 0.0 ? e.frame_ms : e.s.avg_ms + (e.frame_ms - e.s.avg_ms) * kSmooth;
        e.window_max = std::max(e.window_max, e.frame_ms);
        if (window_done) {
            e.s.max_ms = e.window_max;
            e.window_max = 0.0;
        }
    }
    if (window_done) {
        s.frame_max = s.frame_window_max;
        s.frame_window_max = 0.0;
        s.window_t0 = now;
    }
    s.published.clear();
    for (const Entry& e : s.entries) s.published.push_back(e.s);
    if (log_enabled() && std::chrono::duration<f64>(now - s.log_t0).count() >= 5.0) {
        s.log_t0 = now;
        NOVA_INFO("CPU-PROF", "{}", report());
    }
}

std::span<const Section> sections() noexcept { return st().published; }
f64 frame_avg_ms() noexcept { return st().frame_avg; }
f64 frame_max_ms() noexcept { return st().frame_max; }

void push(const char* name) noexcept {
    State& s = st();
    if (!on_main() || !s.frame_open) return;
    const u32 depth = static_cast<u32>(s.stack.size());
    usize idx = s.entries.size();
    for (usize i = 0; i < s.entries.size(); ++i) {
        // Same name at the same depth = same section (names are string literals; compare text to be safe).
        if (s.entries[i].s.depth == depth &&
            (s.entries[i].s.name == name || std::strcmp(s.entries[i].s.name, name) == 0)) {
            idx = i;
            break;
        }
    }
    if (idx == s.entries.size()) {
        Entry e;
        e.s.name = name;
        e.s.depth = depth;
        // Keep children right after their parent so the list reads as a tree.
        usize at = s.entries.size();
        if (!s.stack.empty()) {
            at = s.stack.back() + 1;
            while (at < s.entries.size() && s.entries[at].s.depth > s.entries[s.stack.back()].s.depth) ++at;
            for (usize& open : s.stack) {
                if (open >= at) ++open;
            }
        }
        s.entries.insert(s.entries.begin() + static_cast<std::ptrdiff_t>(at), e);
        idx = at;
    }
    s.stack.push_back(idx);
    s.stack_t0.push_back(Clock::now());
}

void pop() noexcept {
    State& s = st();
    if (!on_main() || s.stack.empty()) return;
    Entry& e = s.entries[s.stack.back()];
    e.frame_ms += std::chrono::duration<f64, std::milli>(Clock::now() - s.stack_t0.back()).count();
    ++e.frame_calls;
    s.stack.pop_back();
    s.stack_t0.pop_back();
}

std::string report() {
    const State& s = st();
    std::string out = std::format("frame {:.2f} ms avg ({:.1f} fps), worst {:.2f} ms", s.frame_avg,
                                  s.frame_avg > 0.0 ? 1000.0 / s.frame_avg : 0.0, s.frame_max);
    for (const Section& sec : s.published) {
        out += std::format("\n  {:{}}{:<28} {:7.3f} ms  (max {:7.3f})", "", sec.depth * 2u, sec.name, sec.avg_ms,
                           sec.max_ms);
    }
    return out;
}

} // namespace nova::prof
