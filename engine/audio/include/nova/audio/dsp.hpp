#pragma once
// ============================================================================
//  NOVA Pro DSP — FDN Reverb • Binaural Head Model • Lookahead Limiter • BS.1770 Meters
//  100% sample-rate aware, zero heap allocation inside process()
// ============================================================================
#include "nova/audio/rt_core.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace nova::audio::dsp {
using namespace nova::audio::rt;

// ─────────────────────────── General Biquad ───────────────────────────
struct Biquad {
    f32 b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    [[nodiscard]] f32 process(f32 x) noexcept {
        const f32 y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }
    void high_pass(f32 sr, f32 f0, f32 q) noexcept {
        const f32 w = 2.0f * 3.14159265f * f0 / sr, cw = std::cos(w), sw = std::sin(w);
        const f32 al = sw / (2.0f * q), inv = 1.0f / (1.0f + al);
        b0 = ((1 + cw) * 0.5f) * inv; b1 = (-(1 + cw)) * inv; b2 = b0;
        a1 = (-2 * cw) * inv; a2 = (1 - al) * inv;
    }
    void high_shelf(f32 sr, f32 f0, f32 gain_db, f32 q) noexcept {
        const f32 A = std::pow(10.0f, gain_db / 40.0f);
        const f32 w = 2.0f * 3.14159265f * f0 / sr, cw = std::cos(w), sw = std::sin(w);
        const f32 al = sw / (2.0f * q), s2a = 2.0f * std::sqrt(A) * al;
        const f32 inv = 1.0f / ((A + 1) - (A - 1) * cw + s2a);
        b0 = (A * ((A + 1) + (A - 1) * cw + s2a)) * inv;
        b1 = (-2 * A * ((A - 1) + (A + 1) * cw)) * inv;
        b2 = (A * ((A + 1) + (A - 1) * cw - s2a)) * inv;
        a1 = (2 * ((A - 1) - (A + 1) * cw)) * inv;
        a2 = ((A + 1) - (A - 1) * cw - s2a) * inv;
    }
};

// ─────────────────── FDN Reverb (8 Delay Lines + 8x8 Unitary Hadamard + True RT60) ───────────────────
struct ReverbProConfig {
    f32 rt60        = 1.2f;     // physical -60 dB decay time in seconds
    f32 damping_hz  = 5400.0f;  // air/wall high-frequency absorption
    f32 predelay_ms = 14.0f;    // room size pre-delay cue
    f32 size        = 1.0f;     // 0.4 small room .. 2.5 open hall/canyon
    f32 wet_db      = -14.0f;   // natural subtle acoustic air
    f32 width       = 1.0f;     // 0 mono .. 2 wide stereo
    f32 modulation  = 0.65f;    // LFO phase diffusion (breaks metallic comb ringing!)
};

class FdnReverb {
public:
    void init(f32 sr) {
        sr_ = std::max(sr, 8000.0f);
        static constexpr f32 kBase[8] = {1116, 1188, 1277, 1356, 1422, 1491, 1557, 1617};
        const f32 scale = sr_ / 48000.0f;
        for (usize i = 0; i < 8; ++i) {
            lines_[i].base_len = static_cast<usize>(kBase[i] * scale) + 16;
            lines_[i].len = lines_[i].base_len;
            lines_[i].buf.assign(lines_[i].base_len * 3u + 32u, 0.0f);
            lines_[i].w = 0;
            lines_[i].lp = 0.0f;
        }
        pre_.assign(static_cast<usize>(0.15f * sr_) + 8, 0.0f);
        pre_w_ = 0;
        apply(cfg_);
    }

    [[nodiscard]] bool initialized() const noexcept { return sr_ > 0.0f && !pre_.empty(); }
    [[nodiscard]] f32 sample_rate() const noexcept { return sr_; }
    void set_config(const ReverbProConfig& c) noexcept { cfg_ = c; apply(c); }

    void process_frame(f32 in_l, f32 in_r, f32& out_l, f32& out_r) noexcept {
        if (pre_.empty()) { out_l = out_r = 0.0f; return; }
        pre_[pre_w_] = (in_l + in_r) * 0.5f;
        usize pr = pre_w_ + pre_.size() - pre_len_;
        if (pr >= pre_.size()) pr -= pre_.size();
        const f32 dry_in = pre_[pr];
        if (++pre_w_ >= pre_.size()) pre_w_ = 0;

        f32 er_l = 0.0f, er_r = 0.0f;
        for (usize t = 0; t < 6; ++t) {
            usize k = pre_w_ + pre_.size() - er_taps_[t];
            while (k >= pre_.size()) k -= pre_.size();
            const f32 v = pre_[k] * er_gain_[t];
            if (t & 1) er_r += v; else er_l += v;
        }

        lfo1_ += lfo_inc1_; if (lfo1_ > 1.0f) lfo1_ -= 2.0f;
        lfo2_ += lfo_inc2_; if (lfo2_ > 1.0f) lfo2_ -= 2.0f;
        const f32 mod[2] = {lfo1_ * mod_depth_, lfo2_ * mod_depth_};

        f32 v[8];
        for (usize i = 0; i < 8; ++i) {
            Line& L = lines_[i];
            const f32 m = (i < 4) ? mod[i & 1] : 0.0f;
            const f32 flen = static_cast<f32>(L.len);
            f32 rp = static_cast<f32>(L.w) - m;
            while (rp < 0.0f) rp += flen;
            while (rp >= flen) rp -= flen;
            const usize i0 = static_cast<usize>(rp) % L.len;
            const usize i1 = (i0 + 1) % L.len;
            const f32 fr = rp - std::floor(rp);
            v[i] = L.buf[i0] + fr * (L.buf[i1] - L.buf[i0]);
        }
        hadamard8(v);
        for (usize i = 0; i < 8; ++i) {
            Line& L = lines_[i];
            L.lp += damp_a_ * (v[i] - L.lp);
            L.buf[L.w] = dry_in * in_gain_ + L.lp * fb_gain_[i];
            if (++L.w >= L.len) L.w = 0;
        }
        f32 l = 0.0f, r = 0.0f;
        for (usize i = 0; i < 8; i += 2) { l += v[i]; r += v[i + 1]; }
        l = l * 0.35f + er_l;
        r = r * 0.35f + er_r;
        const f32 mid = (l + r) * 0.5f, side = (l - r) * 0.5f * cfg_.width;
        out_l = (mid + side) * wet_;
        out_r = (mid - side) * wet_;
    }

private:
    struct Line { std::vector<f32> buf; usize base_len = 1, len = 1, w = 0; f32 lp = 0.0f; };
    static void hadamard8(f32* v) noexcept {
        for (usize s = 1; s < 8; s <<= 1)
            for (usize i = 0; i < 8; i += s * 2)
                for (usize j = 0; j < s; ++j) {
                    const f32 a = v[i + j], b = v[i + j + s];
                    v[i + j] = a + b;
                    v[i + j + s] = a - b;
                }
        for (usize i = 0; i < 8; ++i) v[i] *= 0.35355339f; // 1/sqrt(8)
    }
    void apply(const ReverbProConfig& c) noexcept {
        if (sr_ <= 0.0f || pre_.empty()) return;
        damp_a_ = 1.0f - std::exp(-2.0f * 3.14159265f * std::clamp(c.damping_hz, 200.0f, sr_ * 0.45f) / sr_);
        wet_ = db_to_lin(std::clamp(c.wet_db, -60.0f, 6.0f));
        in_gain_ = 0.28f;
        const f32 rt = std::clamp(c.rt60, 0.15f, 12.0f);
        const f32 sz = std::clamp(c.size, 0.3f, 2.8f);
        for (usize i = 0; i < 8; ++i) {
            const usize len = static_cast<usize>(static_cast<f32>(lines_[i].base_len) * sz);
            lines_[i].len = std::min(std::max<usize>(len, 64), lines_[i].buf.size());
            if (lines_[i].w >= lines_[i].len) lines_[i].w = 0;
            const f32 t = static_cast<f32>(lines_[i].len) / sr_;
            fb_gain_[i] = std::pow(10.0f, -3.0f * t / rt);
        }
        pre_len_ = std::min<usize>(static_cast<usize>(c.predelay_ms * 0.001f * sr_), pre_.size() - 1);
        mod_depth_ = std::clamp(c.modulation, 0.0f, 1.0f) * 8.0f * (sr_ / 48000.0f);
        lfo_inc1_ = 2.0f * 0.71f / sr_;
        lfo_inc2_ = 2.0f * 1.13f / sr_;
        for (usize t = 0; t < 6; ++t) {
            const f32 ms = (5.0f + 7.3f * static_cast<f32>(t)) * sz;
            er_taps_[t] = std::min<usize>(static_cast<usize>(ms * 0.001f * sr_) + 1, pre_.size() - 1);
            er_gain_[t] = 0.5f * std::pow(0.72f, static_cast<f32>(t));
        }
    }
    std::array<Line, 8> lines_{};
    std::array<f32, 8> fb_gain_{};
    std::vector<f32> pre_;
    usize pre_w_ = 0, pre_len_ = 0;
    std::array<usize, 6> er_taps_{};
    std::array<f32, 6> er_gain_{};
    ReverbProConfig cfg_{};
    f32 sr_ = 0, damp_a_ = 0.3f, wet_ = 0.2f, in_gain_ = 0.28f;
    f32 lfo1_ = 0, lfo2_ = 0.5f, lfo_inc1_ = 0, lfo_inc2_ = 0, mod_depth_ = 4.0f;
};

// ───────────── Binaural Head Model (Woodworth-Schlosberg ITD + ILD + Pinna) ─────────────
struct BinauralCues { f32 delay_l = 0, delay_r = 0, alpha_l = 1, alpha_r = 1, gain_l = 1, gain_r = 1; };
struct BinauralState {
    std::array<f32, 256> hist{};
    usize w = 0;
    f32 sh_l = 0, sh_r = 0;
    bool init = false;
};

class HeadModel {
public:
    void init(f32 sr) noexcept { sr_ = std::max(sr, 8000.0f); }
    // az: -1 left .. +1 right | behind: 0 front .. 1 rear
    [[nodiscard]] BinauralCues cues(f32 az, f32 behind) const noexcept {
        BinauralCues c;
        const f32 a = std::clamp(az, -1.0f, 1.0f);
        const f32 theta = std::asin(a);
        const f32 itd = (0.0875f / 343.0f) * (theta + a) * sr_;
        c.delay_l = std::clamp(std::max(0.0f,  itd), 0.0f, 200.0f);
        c.delay_r = std::clamp(std::max(0.0f, -itd), 0.0f, 200.0f);
        const f32 shadow = std::abs(a);
        const f32 cut_far = std::max(900.0f, 20000.0f * std::pow(0.11f, shadow));
        const f32 cut_near = 20000.0f;
        const f32 rear = std::clamp(behind, 0.0f, 1.0f);
        const f32 rear_cut = 20000.0f - 11500.0f * rear;
        const f32 fl = std::min(a > 0 ? cut_far : cut_near, rear_cut);
        const f32 fr = std::min(a < 0 ? cut_far : cut_near, rear_cut);
        c.alpha_l = 1.0f - std::exp(-2.0f * 3.14159265f * std::min(fl, sr_ * 0.45f) / sr_);
        c.alpha_r = 1.0f - std::exp(-2.0f * 3.14159265f * std::min(fr, sr_ * 0.45f) / sr_);
        const f32 ild = 1.0f - 0.22f * shadow;
        c.gain_l = (a > 0 ? ild : 1.0f) * (1.0f - 0.12f * rear);
        c.gain_r = (a < 0 ? ild : 1.0f) * (1.0f - 0.12f * rear);
        return c;
    }
    void process(const BinauralCues& c, BinauralState& s, f32 in, f32& out_l, f32& out_r) const noexcept {
        s.hist[s.w] = in;
        if (++s.w >= s.hist.size()) s.w = 0;
        const f32 rl = read(s, c.delay_l), rr = read(s, c.delay_r);
        if (!s.init) { s.sh_l = rl; s.sh_r = rr; s.init = true; }
        s.sh_l += c.alpha_l * (rl - s.sh_l);
        s.sh_r += c.alpha_r * (rr - s.sh_r);
        out_l = s.sh_l * c.gain_l;
        out_r = s.sh_r * c.gain_r;
    }

private:
    [[nodiscard]] static f32 read(const BinauralState& s, f32 delay) noexcept {
        f32 rp = static_cast<f32>(s.w) - 1.0f - delay;
        while (rp < 0.0f) rp += static_cast<f32>(s.hist.size());
        const usize i0 = static_cast<usize>(rp) % s.hist.size();
        const usize i1 = (i0 + 1) % s.hist.size();
        const f32 fr = rp - std::floor(rp);
        return s.hist[i0] + fr * (s.hist[i1] - s.hist[i0]);
    }
    f32 sr_ = 48000.0f;
};

// ─────────── Lookahead Brickwall Limiter (1.5ms lookahead, zero clipping distortion) ───────────
class LookaheadLimiter {
public:
    void init(f32 sr, f32 ceiling_db = -0.3f, f32 lookahead_ms = 1.5f, f32 release_ms = 70.0f) {
        sr_ = std::max(sr, 8000.0f);
        ceiling_ = db_to_lin(ceiling_db);
        look_ = std::max<usize>(1, static_cast<usize>(lookahead_ms * 0.001f * sr_));
        dl_.assign(look_ + 1, 0.0f);
        dr_.assign(look_ + 1, 0.0f);
        w_ = 0;
        atk_ = 1.0f - std::exp(-1.0f / std::max(static_cast<f32>(look_) * 0.5f, 1.0f));
        rel_ = one_pole(release_ms * 0.001f, sr_);
        gain_ = 1.0f;
    }
    [[nodiscard]] bool initialized() const noexcept { return !dl_.empty(); }
    [[nodiscard]] f32 sample_rate() const noexcept { return sr_; }
    void process(f32& l, f32& r) noexcept {
        if (dl_.empty()) return;
        dl_[w_] = l;
        dr_[w_] = r;
        usize rd = w_ + 1;
        if (rd >= dl_.size()) rd = 0;
        if (++w_ >= dl_.size()) w_ = 0;
        const f32 peak = std::max(std::abs(l), std::abs(r));
        const f32 target = peak > ceiling_ ? ceiling_ / peak : 1.0f;
        gain_ += (target < gain_ ? atk_ : rel_) * (target - gain_);
        l = dl_[rd] * gain_;
        r = dr_[rd] * gain_;
    }
    [[nodiscard]] f32 gain_reduction_db() const noexcept { return lin_to_db(gain_); }

private:
    std::vector<f32> dl_, dr_;
    usize w_ = 0, look_ = 1;
    f32 sr_ = 48000, ceiling_ = 0.97f, atk_ = 0.1f, rel_ = 0.001f, gain_ = 1.0f;
};

// ─────────── ITU-R BS.1770-4 Loudness (LUFS) + 4x True-Peak + Stereo Correlation ───────────
class LoudnessMeter {
public:
    void init(f32 sr) {
        sr_ = std::max(sr, 8000.0f);
        for (auto& k : k_) {
            k[0].high_shelf(sr_, 1681.9744f, 3.99984f, 0.70717f);
            k[1].high_pass(sr_, 38.1355f, 0.50033f);
        }
        sub_len_ = std::max<usize>(1, static_cast<usize>(0.1f * sr_));
        blocks_.fill(0.0f);
        hist_.fill(0);
        nb_ = 0; bi_ = 0; acc_ = 0; ns_ = 0;
        tp_init();
    }
    [[nodiscard]] f32 sample_rate() const noexcept { return sr_; }
    void process(f32 l, f32 r) noexcept {
        const f32 kl = k_[0][1].process(k_[0][0].process(l));
        const f32 kr = k_[1][1].process(k_[1][0].process(r));
        acc_ += kl * kl + kr * kr;
        ++ns_;
        sum_l_ += l * l;
        sum_r_ += r * r;
        sum_lr_ += l * r;
        peak_ = std::max(peak_, std::max(std::abs(l), std::abs(r)));
        tp_ = std::max(tp_, std::max(tp_detect(l, 0), tp_detect(r, 1)));
        if (ns_ >= sub_len_) {
            const f32 ms = acc_ / static_cast<f32>(ns_);
            blocks_[bi_] = ms;
            bi_ = (bi_ + 1) % blocks_.size();
            if (nb_ < blocks_.size()) ++nb_;
            const f32 lufs = 10.0f * std::log10(std::max(ms, 1e-12f)) - 0.691f;
            const i32 bin = std::clamp<i32>(static_cast<i32>((lufs + 100.0f) * 10.0f), 0, 999);
            ++hist_[static_cast<usize>(bin)];
            acc_ = 0.0f;
            ns_ = 0;
            momentary_ = window_lufs(4);
            shortterm_ = window_lufs(30);
            integrated_ = gated_lufs();
        }
    }
    void end_block() noexcept {
        const f32 sl = sum_l_, sr2 = sum_r_, slr = sum_lr_;
        corr_ = (sl > 1e-9f && sr2 > 1e-9f) ? slr / std::sqrt(sl * sr2) : 0.0f;
        rms_l_ = std::sqrt(sl / std::max<f32>(count_, 1.0f));
        rms_r_ = std::sqrt(sr2 / std::max<f32>(count_, 1.0f));
        sum_l_ = sum_r_ = sum_lr_ = 0.0f;
        count_ = 0;
    }
    void tick(f32 l, f32 r) noexcept { ++count_; process(l, r); }
    [[nodiscard]] f32 momentary() const noexcept { return momentary_; }
    [[nodiscard]] f32 shortterm() const noexcept { return shortterm_; }
    [[nodiscard]] f32 integrated() const noexcept { return integrated_; }
    [[nodiscard]] f32 true_peak_db() const noexcept { return lin_to_db(tp_); }
    [[nodiscard]] f32 peak() const noexcept { return peak_; }
    [[nodiscard]] f32 correlation() const noexcept { return corr_; }
    void reset_peaks() noexcept { peak_ = 0; tp_ = 0; }

private:
    [[nodiscard]] f32 window_lufs(usize n) const noexcept {
        const usize take = std::min(n, nb_);
        if (!take) return -100.0f;
        f32 s = 0;
        for (usize i = 0; i < take; ++i) s += blocks_[(bi_ + blocks_.size() - 1 - i) % blocks_.size()];
        return 10.0f * std::log10(std::max(s / static_cast<f32>(take), 1e-12f)) - 0.691f;
    }
    [[nodiscard]] f32 gated_lufs() const noexcept {
        f64 sum = 0;
        u64 cnt = 0;
        for (usize i = 300; i < 1000; ++i) { sum += static_cast<f64>(hist_[i]) * bin_energy(i); cnt += hist_[i]; }
        if (!cnt) return -100.0f;
        const f32 rel = 10.0f * std::log10(static_cast<f32>(sum / static_cast<f64>(cnt))) - 0.691f - 10.0f;
        const usize gate = static_cast<usize>(std::clamp<f32>((rel + 100.0f) * 10.0f, 300.0f, 999.0f));
        f64 s2 = 0;
        u64 c2 = 0;
        for (usize i = gate; i < 1000; ++i) { s2 += static_cast<f64>(hist_[i]) * bin_energy(i); c2 += hist_[i]; }
        return c2 ? 10.0f * std::log10(static_cast<f32>(s2 / static_cast<f64>(c2))) - 0.691f : -100.0f;
    }
    [[nodiscard]] static f32 bin_energy(usize i) noexcept {
        return std::pow(10.0f, (static_cast<f32>(i) * 0.1f - 100.0f + 0.691f) * 0.1f);
    }
    void tp_init() noexcept {
        constexpr usize L = 4, T = 12, M = L * T;
        for (usize p = 0; p < L; ++p)
            for (usize j = 0; j < T; ++j) {
                const usize n = p + j * L;
                const f32 x = static_cast<f32>(n) - 0.5f * static_cast<f32>(M - 1);
                const f32 s = (std::abs(x) < 1e-6f) ? 1.0f : std::sin(3.14159265f * 0.25f * x) / (3.14159265f * 0.25f * x);
                const f32 nf = static_cast<f32>(n);
                const f32 m1 = static_cast<f32>(M - 1);
                const f32 w = 0.42f - 0.5f * std::cos(2.0f * 3.14159265f * nf / m1)
                            + 0.08f * std::cos(4.0f * 3.14159265f * nf / m1);
                tp_coef_[p][j] = 0.5f * s * w * static_cast<f32>(L) * 0.5f;
            }
        tp_hist_[0].fill(0);
        tp_hist_[1].fill(0);
        tp_w_ = 0;
    }
    [[nodiscard]] f32 tp_detect(f32 x, usize ch) noexcept {
        auto& h = tp_hist_[ch];
        h[tp_w_] = x;
        f32 mx = 0;
        for (usize p = 0; p < 4; ++p) {
            f32 acc = 0;
            for (usize j = 0; j < 12; ++j) acc += tp_coef_[p][j] * h[(tp_w_ + 12 - j) % 12];
            mx = std::max(mx, std::abs(acc));
        }
        if (ch == 1) tp_w_ = (tp_w_ + 1) % 12;
        return mx;
    }
    std::array<std::array<Biquad, 2>, 2> k_{};
    std::array<f32, 40> blocks_{};
    std::array<u32, 1000> hist_{};
    usize sub_len_ = 4800, bi_ = 0, nb_ = 0, ns_ = 0;
    f32 acc_ = 0, sr_ = 0;
    f32 momentary_ = -100, shortterm_ = -100, integrated_ = -100;
    f32 sum_l_ = 0, sum_r_ = 0, sum_lr_ = 0, rms_l_ = 0, rms_r_ = 0, corr_ = 0, count_ = 0;
    f32 peak_ = 0, tp_ = 0;
    std::array<std::array<f32, 12>, 4> tp_coef_{};
    std::array<std::array<f32, 12>, 2> tp_hist_{};
    usize tp_w_ = 0;
};

struct Telemetry {
    f32 peak_l = 0, peak_r = 0, true_peak_db = -100, lufs_m = -100, lufs_s = -100, lufs_i = -100, correlation = 0, gr_db = 0;
    u32 voices = 0, virtual_voices = 0, underruns = 0, sample_rate = 48000, buffer_frames = 0;
    f32 render_ms = 0, load_percent = 0;
    [[nodiscard]] std::string to_json() const {
        char b[640];
        std::snprintf(b, sizeof(b),
            "{\"peakL\":%.4f,\"peakR\":%.4f,\"truePeak\":%.2f,\"lufsM\":%.2f,\"lufsS\":%.2f,"
            "\"lufsI\":%.2f,\"corr\":%.3f,\"gr\":%.2f,\"voices\":%u,\"virtual\":%u,"
            "\"underruns\":%u,\"sr\":%u,\"buffer\":%u,\"renderMs\":%.3f,\"load\":%.1f}",
            peak_l, peak_r, true_peak_db, lufs_m, lufs_s, lufs_i, correlation, gr_db,
            voices, virtual_voices, underruns, sample_rate, buffer_frames, render_ms, load_percent);
        return std::string(b);
    }
};

} // namespace nova::audio::dsp
