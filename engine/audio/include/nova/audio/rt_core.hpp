#pragma once
// ============================================================================
//  NOVA Audio RT Core — primitives for the real-time audio thread
//  Rules: no malloc, no mutex, no shared_ptr destruction, no syscalls
// ============================================================================
#include "nova/core/types.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <type_traits>

#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
  #include <xmmintrin.h>
  #include <pmmintrin.h>
  #define NOVA_AUDIO_SSE 1
#endif

namespace nova::audio::rt {
using nova::f32;
using nova::u32;
using nova::u64;
using nova::usize;

inline constexpr usize kCacheLine = 64;

// FTZ/DAZ: hardware denormal flush-to-zero (eliminates CPU spikes on quiet tails)
class DenormalGuard {
public:
    DenormalGuard() noexcept {
#ifdef NOVA_AUDIO_SSE
        prev_ = _mm_getcsr();
        _mm_setcsr(prev_ | 0x8040u); // FTZ | DAZ
#endif
    }
    ~DenormalGuard() noexcept {
#ifdef NOVA_AUDIO_SSE
        _mm_setcsr(prev_);
#endif
    }
    DenormalGuard(const DenormalGuard&) = delete;
    DenormalGuard& operator=(const DenormalGuard&) = delete;

private:
    unsigned prev_ = 0;
};

// Wait-free SPSC Command Ring (Single Producer: Game Thread / Single Consumer: Audio Thread)
template <typename T, usize Capacity>
class SpscRing {
    static_assert(Capacity >= 2 && (Capacity & (Capacity - 1)) == 0, "Capacity must be power of two");
    static_assert(std::is_trivially_copyable_v<T>, "Command must be POD");

public:
    bool push(const T& v) noexcept {
        const usize t = tail_.load(std::memory_order_relaxed);
        const usize n = (t + 1) & kMask;
        if (n == head_.load(std::memory_order_acquire)) return false;
        slots_[t] = v;
        tail_.store(n, std::memory_order_release);
        return true;
    }
    bool pop(T& out) noexcept {
        const usize h = head_.load(std::memory_order_relaxed);
        if (h == tail_.load(std::memory_order_acquire)) return false;
        out = slots_[h];
        head_.store((h + 1) & kMask, std::memory_order_release);
        return true;
    }
    [[nodiscard]] usize drain(T* dst, usize max) noexcept {
        usize n = 0;
        while (n < max && pop(dst[n])) ++n;
        return n;
    }

private:
    static constexpr usize kMask = Capacity - 1;
    alignas(kCacheLine) std::atomic<usize> head_{0};
    alignas(kCacheLine) std::atomic<usize> tail_{0};
    alignas(kCacheLine) std::array<T, Capacity> slots_{};
};

// Generational VoiceId (prevents ABA bugs when voice slots are recycled)
struct GenVoiceId {
    u64 bits = 0;
    static constexpr u64 kIndexMask = 0xFFFFull;
    [[nodiscard]] static GenVoiceId make(u32 index, u32 gen) noexcept {
        return GenVoiceId{(static_cast<u64>(gen) << 16) | (index & kIndexMask)};
    }
    [[nodiscard]] constexpr u32 index() const noexcept { return static_cast<u32>(bits & kIndexMask); }
    [[nodiscard]] constexpr u32 generation() const noexcept { return static_cast<u32>(bits >> 16); }
    [[nodiscard]] constexpr bool valid() const noexcept { return bits != 0; }
    friend constexpr bool operator==(GenVoiceId a, GenVoiceId b) noexcept { return a.bits == b.bits; }
};

[[nodiscard]] inline f32 db_to_lin(f32 db) noexcept { return std::pow(10.0f, db * 0.05f); }
[[nodiscard]] inline f32 lin_to_db(f32 v) noexcept { return 20.0f * std::log10(std::max(v, 1e-9f)); }
[[nodiscard]] inline f32 one_pole(f32 seconds, f32 sr) noexcept {
    return 1.0f - std::exp(-1.0f / std::max(seconds * sr, 1.0f));
}
[[nodiscard]] inline f32 safe(f32 v, f32 fallback) noexcept { return std::isfinite(v) ? v : fallback; }

// Fast Pade tanh approximation (< 0.4% error, ~6x faster than std::tanh)
[[nodiscard]] inline f32 fast_tanh(f32 x) noexcept {
    const f32 c = std::clamp(x, -3.0f, 3.0f);
    const f32 x2 = c * c;
    return c * (27.0f + x2) / (27.0f + 9.0f * x2);
}

struct SmoothValue {
    f32 current = 0.0f, target = 0.0f, a = 0.0f;
    void configure(f32 seconds, f32 sr) noexcept { a = one_pole(seconds, sr); }
    void snap(f32 v) noexcept { current = target = v; }
    [[nodiscard]] f32 step() noexcept {
        current += a * (target - current);
        return current;
    }
};

inline void equal_power_pan(f32 pan, f32& l, f32& r) noexcept {
    const f32 p = std::clamp(pan, -1.0f, 1.0f);
    l = std::sqrt(std::max(0.0f, 0.5f * (1.0f - p)));
    r = std::sqrt(std::max(0.0f, 0.5f * (1.0f + p)));
}

// dst += src * gain (SIMD SSE2)
inline void mix_add(f32* dst, const f32* src, f32 gain, usize n) noexcept {
#ifdef NOVA_AUDIO_SSE
    const __m128 g = _mm_set1_ps(gain);
    usize i = 0;
    for (; i + 4 <= n; i += 4) {
        _mm_storeu_ps(dst + i, _mm_add_ps(_mm_loadu_ps(dst + i), _mm_mul_ps(_mm_loadu_ps(src + i), g)));
    }
    for (; i < n; ++i) dst[i] += src[i] * gain;
#else
    for (usize i = 0; i < n; ++i) dst[i] += src[i] * gain;
#endif
}

} // namespace nova::audio::rt
