#pragma once
// ============================================================================
//  NOVA Audio Device v2
//  WASAPI low-latency (IAudioClient3) • MMCSS "Pro Audio" • device hot-swap
//  • auto-recovery • glitch telemetry • WinMM fallback • cross-platform null
// ============================================================================
#include "nova/audio/rt_core.hpp"
#include "nova/core/log.hpp"
#include "nova/core/types.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <functional>
#include <span>
#include <thread>
#include <vector>

#ifdef _WIN32
  #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
  #endif
  #ifndef NOMINMAX
  #define NOMINMAX
  #endif
  #include <windows.h>
  #include <mmsystem.h>
  #include <mmdeviceapi.h>
  #include <audioclient.h>
  #include <ksmedia.h>
  #if defined(__IAudioClient3_INTERFACE_DEFINED__)
    #define NOVA_HAS_AUDIOCLIENT3 1
  #endif
  #ifdef _MSC_VER
    #pragma comment(lib, "winmm.lib")
    #pragma comment(lib, "ole32.lib")
  #endif
#endif

namespace nova::audio {

struct AudioBlockInfo {
    u32 frames         = 0;
    u32 sample_rate    = 48000;
    u32 channels       = 2;
    f64 stream_seconds = 0.0;
    f64 host_seconds   = 0.0;
    u32 underruns      = 0;
};

struct AudioDeviceConfig {
    f32  latency_ms       = 8.0f;  // ~8ms low-latency game target
    bool exclusive        = false;
    bool low_latency      = true;  // IAudioClient3 (Win10/11)
    bool auto_convert     = true;
    u32  max_block_frames = 480;   // fixed mixer block size for parameter stability
};

struct AudioDeviceStats {
    u32  sample_rate = 0, channels = 0, buffer_frames = 0;
    f32  latency_ms = 0.0f, load_percent = 0.0f;
    u32  callbacks = 0, underruns = 0, restarts = 0;
    f32  render_ms = 0.0f, render_ms_peak = 0.0f;
    const char* backend = "none";
};

class AudioDevice {
public:
    using RenderCallback       = std::function<void(std::span<f32> interleaved, const AudioBlockInfo&)>;
    using LegacyRenderCallback = std::function<void(std::span<f32> interleaved, u32 sample_rate)>;

    AudioDevice() = default;
    ~AudioDevice() { shutdown(); }
    AudioDevice(const AudioDevice&) = delete;
    AudioDevice& operator=(const AudioDevice&) = delete;

    bool start(RenderCallback cb, const AudioDeviceConfig& cfg = {}) {
        if (running_.load(std::memory_order_acquire)) return true;
        if (!cb) return false;
        cb_ = std::move(cb);
        cfg_ = cfg;
#ifdef _WIN32
        stop_event_    = CreateEventW(nullptr, TRUE,  FALSE, nullptr);
        restart_event_ = CreateEventW(nullptr, TRUE,  FALSE, nullptr);
        if (!stop_event_ || !restart_event_) { close_events(); return false; }
#endif
        running_.store(true, std::memory_order_release);
        thread_ = std::thread([this] { thread_main_dispatch(); });
        return true;
    }

    // Backward-compatible overload for `(std::span<f32>, u32 sample_rate)` callbacks
    bool start(LegacyRenderCallback cb, const AudioDeviceConfig& cfg = {}) {
        if (!cb) return false;
        return start([fn = std::move(cb)](std::span<f32> buf, const AudioBlockInfo& info) {
            fn(buf, info.sample_rate);
        }, cfg);
    }

    void shutdown() noexcept {
        if (!running_.exchange(false, std::memory_order_acq_rel)) return;
#ifdef _WIN32
        if (stop_event_) SetEvent(stop_event_);
#endif
        if (thread_.joinable()) thread_.join();
#ifdef _WIN32
        close_events();
#endif
        ready_.store(false, std::memory_order_release);
    }

    void set_volume(f32 v) noexcept {
        volume_.store(std::clamp(rt::safe(v, 1.0f), 0.0f, 1.0f), std::memory_order_relaxed);
        volume_dirty_.store(true, std::memory_order_release);
    }
    [[nodiscard]] f32  volume()      const noexcept { return volume_.load(std::memory_order_relaxed); }
    [[nodiscard]] bool is_ready()    const noexcept { return ready_.load(std::memory_order_acquire); }
    [[nodiscard]] u32  sample_rate() const noexcept { return sr_.load(std::memory_order_relaxed); }
    [[nodiscard]] u32  channels()    const noexcept { return ch_.load(std::memory_order_relaxed); }

    [[nodiscard]] AudioDeviceStats stats() const noexcept {
        AudioDeviceStats s;
        s.sample_rate    = sr_.load(std::memory_order_relaxed);
        s.channels       = ch_.load(std::memory_order_relaxed);
        s.buffer_frames  = buf_frames_.load(std::memory_order_relaxed);
        s.latency_ms     = latency_ms_.load(std::memory_order_relaxed);
        s.callbacks      = callbacks_.load(std::memory_order_relaxed);
        s.underruns      = underruns_.load(std::memory_order_relaxed);
        s.restarts       = restarts_.load(std::memory_order_relaxed);
        s.render_ms      = render_ms_.load(std::memory_order_relaxed);
        s.render_ms_peak = render_peak_.load(std::memory_order_relaxed);
        s.load_percent   = s.latency_ms > 0.0f ? (s.render_ms / s.latency_ms) * 100.0f : 0.0f;
        s.backend        = backend_.load(std::memory_order_relaxed);
        return s;
    }

private:
#ifdef _WIN32
    static f64 qpc() noexcept {
        static const f64 freq = [] { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return static_cast<f64>(f.QuadPart); }();
        LARGE_INTEGER t;
        QueryPerformanceCounter(&t);
        return static_cast<f64>(t.QuadPart) / freq;
    }

    // MMCSS "Pro Audio" real-time thread scheduling (avrt.dll)
    class Mmcss {
    public:
        Mmcss() noexcept {
            HMODULE m = LoadLibraryW(L"avrt.dll");
            if (!m) { SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL); return; }
            using FnSet    = HANDLE(WINAPI*)(LPCWSTR, LPDWORD);
            using FnRevert = BOOL(WINAPI*)(HANDLE);
            set_    = reinterpret_cast<FnSet>(GetProcAddress(m, "AvSetMmThreadCharacteristicsW"));
            revert_ = reinterpret_cast<FnRevert>(GetProcAddress(m, "AvRevertMmThreadCharacteristics"));
            DWORD idx = 0;
            if (set_) handle_ = set_(L"Pro Audio", &idx);
            if (!handle_) SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
            lib_ = m;
        }
        ~Mmcss() noexcept {
            if (handle_ && revert_) revert_(handle_);
            if (lib_) FreeLibrary(lib_);
        }
    private:
        HANDLE handle_ = nullptr;
        HMODULE lib_ = nullptr;
        HANDLE(WINAPI* set_)(LPCWSTR, LPDWORD) = nullptr;
        BOOL(WINAPI* revert_)(HANDLE) = nullptr;
    };

    // Hot-swap endpoint notification client (USB / Bluetooth / default audio device switch)
    class DeviceNotify final : public IMMNotificationClient {
    public:
        explicit DeviceNotify(HANDLE ev) : ev_(ev) {}
        ULONG STDMETHODCALLTYPE AddRef()  override { return 2; }
        ULONG STDMETHODCALLTYPE Release() override { return 1; }
        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override {
            if (riid == __uuidof(IUnknown) || riid == __uuidof(IMMNotificationClient)) { *out = this; return S_OK; }
            *out = nullptr; return E_NOINTERFACE;
        }
        HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override { bump(); return S_OK; }
        HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override { return S_OK; }
        HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override { bump(); return S_OK; }
        HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override { return S_OK; }
        HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow f, ERole r, LPCWSTR) override {
            if (f == eRender && (r == eConsole || r == eMultimedia)) bump();
            return S_OK;
        }
    private:
        void bump() noexcept { if (ev_) SetEvent(ev_); }
        HANDLE ev_ = nullptr;
    };

    void close_events() noexcept {
        if (stop_event_)    { CloseHandle(stop_event_);    stop_event_ = nullptr; }
        if (restart_event_) { CloseHandle(restart_event_); restart_event_ = nullptr; }
    }

    void thread_main() {
        rt::DenormalGuard denorm;
        timeBeginPeriod(1);
        Mmcss mmcss;
        const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        const bool com = SUCCEEDED(hr) || hr == RPC_E_CHANGED_MODE;

        u32 failures = 0;
        while (running_.load(std::memory_order_acquire)) {
            ResetEvent(restart_event_);
            const bool retry = run_wasapi();
            if (!running_.load(std::memory_order_acquire)) break;
            if (retry) { restarts_.fetch_add(1, std::memory_order_relaxed); failures = 0; continue; }
            if (++failures >= 2) { run_winmm(); break; }
            Sleep(150);
        }
        if (com) CoUninitialize();
        timeEndPeriod(1);
        ready_.store(false, std::memory_order_release);
    }

    void render_block(IAudioRenderClient* rc, UINT32 frames, const WAVEFORMATEX* fmt,
                      bool is_float, u32 map_l, u32 map_r, u32 hw_sr, u32 hw_ch) {
        BYTE* out = nullptr;
        if (FAILED(rc->GetBuffer(frames, &out)) || !out) return;

        if (scratch_.size() < static_cast<usize>(frames) * 2u) scratch_.resize(static_cast<usize>(frames) * 2u);
        std::span<f32> mix(scratch_.data(), static_cast<usize>(frames) * 2u);
        std::fill(mix.begin(), mix.end(), 0.0f);

        AudioBlockInfo info;
        info.frames         = frames;
        info.sample_rate    = hw_sr;
        info.channels       = hw_ch;
        info.stream_seconds = static_cast<f64>(frames_played_) / static_cast<f64>(hw_sr);
        info.host_seconds   = qpc();
        info.underruns      = underruns_.load(std::memory_order_relaxed);

        const f64 t0 = qpc();
        if (cb_) cb_(mix, info);
        const f32 ms = static_cast<f32>((qpc() - t0) * 1000.0);
        render_ms_.store(ms, std::memory_order_relaxed);
        f32 prev = render_peak_.load(std::memory_order_relaxed);
        while (ms > prev && !render_peak_.compare_exchange_weak(prev, ms)) {}

        const usize n = static_cast<usize>(frames);
        if (is_float) {
            auto* dst = reinterpret_cast<f32*>(out);
            if (hw_ch == 2u && map_l == 0u && map_r == 1u) {
                std::memcpy(dst, mix.data(), n * 2u * sizeof(f32));
            } else {
                std::memset(dst, 0, n * hw_ch * sizeof(f32));
                for (usize f = 0; f < n; ++f) {
                    dst[f * hw_ch + map_l] = mix[f * 2u];
                    if (map_r != map_l) dst[f * hw_ch + map_r] = mix[f * 2u + 1u];
                }
            }
            rc->ReleaseBuffer(frames, 0);
        } else {
            const bool p32 = fmt->wBitsPerSample == 32;
            std::memset(out, 0, n * hw_ch * (p32 ? 4u : 2u));
            for (usize f = 0; f < n; ++f) {
                const f32 l = std::clamp(mix[f * 2u],      -1.0f, 1.0f);
                const f32 r = std::clamp(mix[f * 2u + 1u], -1.0f, 1.0f);
                if (p32) {
                    auto* d = reinterpret_cast<i32*>(out);
                    d[f * hw_ch + map_l] = static_cast<i32>(l * 2147483000.0f);
                    if (map_r != map_l) d[f * hw_ch + map_r] = static_cast<i32>(r * 2147483000.0f);
                } else {
                    auto* d = reinterpret_cast<i16*>(out);
                    d[f * hw_ch + map_l] = static_cast<i16>(l * 32767.0f);
                    if (map_r != map_l) d[f * hw_ch + map_r] = static_cast<i16>(r * 32767.0f);
                }
            }
            rc->ReleaseBuffer(frames, 0);
        }
        frames_played_ += frames;
        callbacks_.fetch_add(1, std::memory_order_relaxed);
    }

    bool run_wasapi() {
        IMMDeviceEnumerator* en = nullptr; IMMDevice* dev = nullptr;
        IAudioClient* ac = nullptr; IAudioRenderClient* rc = nullptr;
        ISimpleAudioVolume* vol = nullptr; WAVEFORMATEX* fmt = nullptr;
        HANDLE ev = nullptr; bool registered = false;
        DeviceNotify notify{restart_event_};

        auto cleanup = [&] {
            if (ac) ac->Stop();
            if (registered && en) en->UnregisterEndpointNotificationCallback(&notify);
            if (vol) vol->Release();
            if (rc) rc->Release();
            if (ac) ac->Release();
            if (dev) dev->Release();
            if (en) en->Release();
            if (fmt) CoTaskMemFree(fmt);
            if (ev) CloseHandle(ev);
        };

        if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                    __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&en)))) { cleanup(); return false; }
        if (FAILED(en->GetDefaultAudioEndpoint(eRender, eConsole, &dev))) { cleanup(); return false; }
        en->RegisterEndpointNotificationCallback(&notify); registered = true;
        if (FAILED(dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&ac)))) { cleanup(); return false; }
        if (FAILED(ac->GetMixFormat(&fmt)) || !fmt) { cleanup(); return false; }

        const u32 hw_sr = fmt->nSamplesPerSec;
        const u32 hw_ch = fmt->nChannels;
        bool is_float = (fmt->wFormatTag == WAVE_FORMAT_IEEE_FLOAT);
        u32 map_l = 0, map_r = hw_ch > 1 ? 1 : 0;
        if (fmt->wFormatTag == WAVE_FORMAT_EXTENSIBLE && fmt->cbSize >= 22) {
            const auto* ext = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(fmt);
            if (IsEqualGUID(ext->SubFormat, KSDATAFORMAT_SUBTYPE_IEEE_FLOAT)) is_float = true;
            const DWORD m = ext->dwChannelMask;
            if (m) {
                u32 li = 0, ri = 0, bit = 0;
                bool fl = false, fr = false;
                for (u32 b = 0; b < 18u; ++b) {
                    if (!(m & (1u << b))) continue;
                    if ((1u << b) == SPEAKER_FRONT_LEFT)  { li = bit; fl = true; }
                    if ((1u << b) == SPEAKER_FRONT_RIGHT) { ri = bit; fr = true; }
                    ++bit;
                }
                if (fl) map_l = li;
                if (fr) map_r = ri;
            }
        }
        if (!is_float && fmt->wBitsPerSample != 16 && fmt->wBitsPerSample != 32) { cleanup(); return false; }

        ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!ev) { cleanup(); return false; }

        REFERENCE_TIME def_p = 0, min_p = 0;
        ac->GetDevicePeriod(&def_p, &min_p);
        HRESULT hr = E_FAIL;
        bool used_ac3 = false;

#ifdef NOVA_HAS_AUDIOCLIENT3
        if (cfg_.low_latency && !cfg_.exclusive) {
            IAudioClient3* ac3 = nullptr;
            if (SUCCEEDED(ac->QueryInterface(__uuidof(IAudioClient3), reinterpret_cast<void**>(&ac3)))) {
                UINT32 dp = 0, fp = 0, minp = 0, maxp = 0;
                if (SUCCEEDED(ac3->GetSharedModeEnginePeriod(fmt, &dp, &fp, &minp, &maxp)) && minp > 0) {
                    const UINT32 safe_fp = std::max<UINT32>(fp, 1u);
                    const UINT32 want = static_cast<UINT32>(std::max(1.0f, cfg_.latency_ms * 0.001f * hw_sr));
                    UINT32 target = std::clamp(want, minp, std::max(dp, minp));
                    target = std::max(minp, (target / safe_fp) * safe_fp);
                    hr = ac3->InitializeSharedAudioStream(AUDCLNT_STREAMFLAGS_EVENTCALLBACK, target, fmt, nullptr);
                    if (SUCCEEDED(hr)) used_ac3 = true;
                }
                ac3->Release();
            }
        }
#endif
        if (!used_ac3) {
            const REFERENCE_TIME dur = cfg_.exclusive
                ? static_cast<REFERENCE_TIME>(cfg_.latency_ms * 10000.0)
                : std::max<REFERENCE_TIME>(static_cast<REFERENCE_TIME>(cfg_.latency_ms * 10000.0), min_p);
            DWORD flags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK;
            if (cfg_.auto_convert && !cfg_.exclusive)
                flags |= AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
            hr = ac->Initialize(cfg_.exclusive ? AUDCLNT_SHAREMODE_EXCLUSIVE : AUDCLNT_SHAREMODE_SHARED,
                                flags, dur, cfg_.exclusive ? dur : 0, fmt, nullptr);
            if (FAILED(hr) && cfg_.exclusive) {
                hr = ac->Initialize(AUDCLNT_SHAREMODE_SHARED,
                                    AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM,
                                    std::max<REFERENCE_TIME>(def_p * 2, 100000), 0, fmt, nullptr);
            }
        }
        if (FAILED(hr)) { cleanup(); return false; }
        if (FAILED(ac->SetEventHandle(ev))) { cleanup(); return false; }

        UINT32 buffer_frames = 0;
        if (FAILED(ac->GetBufferSize(&buffer_frames)) || buffer_frames == 0) { cleanup(); return false; }
        if (FAILED(ac->GetService(__uuidof(IAudioRenderClient), reinterpret_cast<void**>(&rc)))) { cleanup(); return false; }
        ac->GetService(__uuidof(ISimpleAudioVolume), reinterpret_cast<void**>(&vol));

        if (FAILED(ac->Start())) { cleanup(); return false; }

        sr_.store(hw_sr, std::memory_order_relaxed);
        ch_.store(hw_ch, std::memory_order_relaxed);
        buf_frames_.store(buffer_frames, std::memory_order_relaxed);
        latency_ms_.store(static_cast<f32>(buffer_frames) * 1000.0f / static_cast<f32>(hw_sr), std::memory_order_relaxed);
        backend_.store(used_ac3 ? "WASAPI/AC3" : (cfg_.exclusive ? "WASAPI/Exclusive" : "WASAPI"), std::memory_order_relaxed);
        ready_.store(true, std::memory_order_release);
        scratch_.assign(static_cast<usize>(cfg_.max_block_frames) * 2u, 0.0f);

        NOVA_INFO("Audio", "NOVA Audio v2 [{}] | {} Hz | {} ch | {} frames | {:.2f} ms",
                  backend_.load(std::memory_order_relaxed), hw_sr, hw_ch, buffer_frames,
                  latency_ms_.load(std::memory_order_relaxed));

        HANDLE waits[3] = {stop_event_, restart_event_, ev};
        bool first = true, retry = false;

        while (running_.load(std::memory_order_acquire)) {
            const DWORD w = WaitForMultipleObjects(3, waits, FALSE, 100);
            if (w == WAIT_OBJECT_0) break;
            if (w == WAIT_OBJECT_0 + 1) { retry = true; break; }
            if (w == WAIT_TIMEOUT) continue;

            if (volume_dirty_.exchange(false, std::memory_order_acquire) && vol)
                vol->SetMasterVolume(volume_.load(std::memory_order_relaxed), nullptr);

            UINT32 padding = 0;
            const HRESULT ph = ac->GetCurrentPadding(&padding);
            if (ph == AUDCLNT_E_DEVICE_INVALIDATED || ph == AUDCLNT_E_RESOURCES_INVALIDATED || FAILED(ph)) {
                retry = true;
                break;
            }
            if (padding == 0 && !first) underruns_.fetch_add(1, std::memory_order_relaxed);
            first = false;

            UINT32 avail = buffer_frames - padding;
            while (avail > 0 && running_.load(std::memory_order_acquire)) {
                const UINT32 n = std::min(avail, std::max(32u, cfg_.max_block_frames));
                render_block(rc, n, fmt, is_float, map_l, map_r, hw_sr, hw_ch);
                avail -= n;
            }
        }
        cleanup();
        return retry || !running_.load(std::memory_order_acquire);
    }

    void run_winmm() {
        constexpr usize kBufs = 6;
        constexpr u32 kFrames = 512;
        HANDLE ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!ev) return;
        WAVEFORMATEX wf{};
        wf.wFormatTag = WAVE_FORMAT_PCM; wf.nChannels = 2; wf.wBitsPerSample = 16; wf.nBlockAlign = 4;
        HWAVEOUT hwo = nullptr;
        auto try_open = [&](u32 rate) {
            wf.nSamplesPerSec = rate; wf.nAvgBytesPerSec = rate * 4;
            return waveOutOpen(&hwo, WAVE_MAPPER, &wf, reinterpret_cast<DWORD_PTR>(ev), 0, CALLBACK_EVENT) == MMSYSERR_NOERROR;
        };
        if (!try_open(48000) && !try_open(44100)) { CloseHandle(ev); return; }
        const u32 sr = wf.nSamplesPerSec;
        sr_.store(sr); ch_.store(2); buf_frames_.store(kFrames * static_cast<u32>(kBufs));
        latency_ms_.store(static_cast<f32>(kFrames * kBufs) * 1000.0f / static_cast<f32>(sr));
        backend_.store("WinMM", std::memory_order_relaxed);
        ready_.store(true, std::memory_order_release);

        std::vector<std::array<i16, kFrames * 2>> pcm(kBufs);
        std::array<WAVEHDR, kBufs> hdrs{};
        std::vector<f32> mix(kFrames * 2u);
        for (usize i = 0; i < kBufs; ++i) {
            pcm[i].fill(0);
            hdrs[i].lpData = reinterpret_cast<LPSTR>(pcm[i].data());
            hdrs[i].dwBufferLength = static_cast<DWORD>(kFrames * 2 * sizeof(i16));
            waveOutPrepareHeader(hwo, &hdrs[i], sizeof(WAVEHDR));
            waveOutWrite(hwo, &hdrs[i], sizeof(WAVEHDR));
        }
        usize next = 0;
        HANDLE waits[2] = {stop_event_, ev};
        while (running_.load(std::memory_order_acquire)) {
            bool pushed = false;
            while ((hdrs[next].dwFlags & WHDR_DONE) != 0) {
                std::fill(mix.begin(), mix.end(), 0.0f);
                AudioBlockInfo info;
                info.frames = kFrames; info.sample_rate = sr; info.channels = 2;
                info.stream_seconds = static_cast<f64>(frames_played_) / sr;
                info.host_seconds = qpc();
                if (cb_) cb_(std::span<f32>(mix.data(), mix.size()), info);
                for (usize s = 0; s < mix.size(); ++s)
                    pcm[next][s] = static_cast<i16>(std::clamp(mix[s], -1.0f, 1.0f) * 32767.0f);
                waveOutWrite(hwo, &hdrs[next], sizeof(WAVEHDR));
                next = (next + 1) % kBufs;
                frames_played_ += kFrames;
                pushed = true;
            }
            if (!pushed) WaitForMultipleObjects(2, waits, FALSE, 20);
        }
        waveOutReset(hwo);
        for (usize i = 0; i < kBufs; ++i) waveOutUnprepareHeader(hwo, &hdrs[i], sizeof(WAVEHDR));
        waveOutClose(hwo);
        CloseHandle(ev);
    }

    HANDLE stop_event_ = nullptr;
    HANDLE restart_event_ = nullptr;
    u64 frames_played_ = 0;
    std::vector<f32> scratch_;
#endif // _WIN32

    void thread_main_platform_fallback() {
        constexpr u32 kSR = 48000, kFrames = 480;
        std::vector<f32> buf(static_cast<usize>(kFrames) * 2u, 0.0f);
        sr_.store(kSR); ch_.store(2); buf_frames_.store(kFrames);
        latency_ms_.store(10.0f); backend_.store("Null");
        ready_.store(true, std::memory_order_release);
        const auto period = std::chrono::nanoseconds(static_cast<u64>(1e9 * kFrames / kSR));
        auto next = std::chrono::steady_clock::now();
        u64 played = 0;
        while (running_.load(std::memory_order_acquire)) {
            next += period;
            std::this_thread::sleep_until(next);
            AudioBlockInfo info;
            info.frames = kFrames; info.sample_rate = kSR; info.channels = 2;
            info.stream_seconds = static_cast<f64>(played) / kSR;
            if (cb_) cb_(std::span<f32>(buf.data(), buf.size()), info);
            played += kFrames;
        }
    }

    void thread_main_dispatch() {
#ifdef _WIN32
        thread_main();
#else
        thread_main_platform_fallback();
#endif
    }

    RenderCallback cb_;
    AudioDeviceConfig cfg_{};
    std::thread thread_;
    std::atomic<bool> running_{false}, ready_{false}, volume_dirty_{false};
    std::atomic<u32>  sr_{48000}, ch_{2}, buf_frames_{0};
    std::atomic<u32>  callbacks_{0}, underruns_{0}, restarts_{0};
    std::atomic<f32>  latency_ms_{0.0f}, render_ms_{0.0f}, render_peak_{0.0f}, volume_{1.0f};
    std::atomic<const char*> backend_{"none"};
};

} // namespace nova::audio

// Backward compatibility with existing Studio code
namespace guerrilla { using WinAudioOutput = nova::audio::AudioDevice; }
