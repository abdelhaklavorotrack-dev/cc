#pragma once

// Lightweight CPU frame profiler (render item 5: multithreading).
//
// Main-thread scopes only: NOVA_CPU_SCOPE("name") measures the enclosing block every frame. Scopes may nest; each
// section keeps its depth for display. Values are inclusive (a parent includes its children) and smoothed over
// ~1 s. Scopes on other threads are ignored, so it is safe to leave them in code that may run on workers.
//
//   prof::begin_frame();  ... NOVA_CPU_SCOPE("ai") ...  prof::end_frame();
//   for (const prof::Section& s : prof::sections()) ...   // name, depth, avg_ms, max_ms
//
// NOVA_CPU_PROFILE=1 also writes a summary to the log every 5 s.

#include "nova/core/types.hpp"

#include <span>
#include <string>

namespace nova::prof {

struct Section {
    const char* name = "";
    u32 depth = 0;
    f64 avg_ms = 0.0;  // smoothed per-frame time
    f64 max_ms = 0.0;  // worst frame in the last ~1 s window
    f64 last_ms = 0.0; // this frame
    u32 calls = 0;     // calls in the last frame
};

void begin_frame() noexcept;
void end_frame() noexcept;
[[nodiscard]] std::span<const Section> sections() noexcept;
[[nodiscard]] f64 frame_avg_ms() noexcept;   // begin_frame -> next begin_frame, smoothed
[[nodiscard]] f64 frame_max_ms() noexcept;
[[nodiscard]] std::string report();          // multi-line text (log / clipboard)
[[nodiscard]] bool log_enabled() noexcept;   // NOVA_CPU_PROFILE set

// push/pop for code that cannot be wrapped in a block (sections spanning #include'd frame code). Unbalanced
// pushes are discarded at the next begin_frame.
void push(const char* name) noexcept;
void pop() noexcept;

class Scope {
public:
    explicit Scope(const char* name) noexcept { push(name); }
    ~Scope() { pop(); }
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;
};

} // namespace nova::prof

#define NOVA_PROF_CAT2(a, b) a##b
#define NOVA_PROF_CAT(a, b) NOVA_PROF_CAT2(a, b)
#define NOVA_CPU_SCOPE(name) ::nova::prof::Scope NOVA_PROF_CAT(nova_cpu_scope_, __LINE__){name}
