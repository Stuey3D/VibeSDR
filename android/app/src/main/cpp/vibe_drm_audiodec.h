// vibe_drm_audiodec.h — DRM audio decoded ON THE SERVER (the DAB+ posture of vibe_dab_aacdec.h, applied to DRM).
// Access units and their AudioSpecificConfig come from decoders/drm/drm_audio.h.
//
// ★★★ PER PLATFORM (V12, 2026-10-29 — the Linux and Mac servers decode AAC with exactly two libraries):
//   • DRM's AAC (all server builds with FAAD2 — VIBE_HAVE_FAAD2): FAAD2's DRM build, in process.
//   • xHE-AAC on every server build with libxaac (VIBE_HAVE_LIBXAAC — the Linux packages and the Mac VibeServer):
//     libxaac IN PROCESS (vibe_xaac.h), one access unit at a time — every USAC tool (SBR, eSBR, the ACELP/TCX speech
//     core, MPEG Surround 2-1-2); docs/v12/LIBXAAC.md.
//   • Android: MediaCodec with the AudioSpecificConfig as csd-0 (audio/mp4a-latm, profile 42) — xHE-AAC from Android 10
//     on devices whose codec list has it. ★ Written to the NDK's documented API; not yet run on a device (docs/v12/DRM.md).
//   • The iOS / Mac Catalyst app (no FAAD2, no libxaac — the App Store archive links no decoder library): AudioToolbox,
//     which has decoded USAC since macOS 10.15 (kAudioFormatMPEGD_USAC). DRM's own AAC is not decodable there.
//   • A Linux dev build without libxaac: xHE-AAC is not decodable, and the listener is TOLD so, by name (canDecode()).
//   • DRM's AAC (ER AAC Scalable + HCR/VCB11, 960, reversed SBR — see drm_audio.h) needs FAAD2's DRM build; where that
//     is missing, the answer for an AAC station is the honest one.
#pragma once
#include "decoders/drm/drm_audio.h"
#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "vibe_xaac.h"   // ★★ libxaac (Apache-2.0) — xHE-AAC in process on server builds (VIBE_HAVE_LIBXAAC)
#if defined(VIBE_HAVE_FAAD2)
#include <neaacdec.h>   // ★★ FAAD2 (GPL-2.0-or-later), its DRM build — SERVER BUILDS ONLY (VIBE_DRM_FAAD2); never the App Store app
#endif
#if defined(__ANDROID__)
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaFormat.h>
#elif defined(__APPLE__) && !defined(VIBE_HAVE_LIBXAAC)
#include <AudioToolbox/AudioToolbox.h>
#endif

namespace vibe {

#if defined(__APPLE__) && !defined(VIBE_HAVE_LIBXAAC)
/** ★ AudioToolbox's USAC decoder, one access unit at a time; 48 kHz stereo float is asked for directly. */
class DrmAppleUsac {
public:
    ~DrmAppleUsac() { close(); }
    bool open(const vibedrm::UsacInfo& u, int rateHz, int channels) {
        close();
        AudioStreamBasicDescription in{}; in.mFormatID = kAudioFormatMPEGD_USAC; in.mSampleRate = rateHz;
        in.mChannelsPerFrame = UInt32(channels); in.mFramesPerPacket = UInt32(u.outputFrameLength);
        AudioStreamBasicDescription o{}; o.mFormatID = kAudioFormatLinearPCM; o.mSampleRate = 48000;
        o.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked; o.mChannelsPerFrame = 2;
        o.mBitsPerChannel = 32; o.mBytesPerFrame = 8; o.mFramesPerPacket = 1; o.mBytesPerPacket = 8;
        if (AudioConverterNew(&in, &o, &conv_) != noErr) { conv_ = nullptr; return false; }
        if (AudioConverterSetProperty(conv_, kAudioConverterDecompressionMagicCookie, UInt32(u.asc.size()), u.asc.data()) != noErr) {
            close(); return false;
        }
        frameLen_ = u.outputFrameLength; rate_ = rateHz;
        return true;
    }
    bool ok() const { return conv_ != nullptr; }
    void decode(const uint8_t* au, size_t n, std::vector<float>& out) {
        if (!conv_) return;
        pkt_.assign(au, au + n); fed_ = false;
        const UInt32 maxFrames = UInt32(std::max(4096, int(double(frameLen_) * 48000.0 / std::max(1, rate_)) + 64));
        std::vector<float> buf(size_t(maxFrames) * 2);
        AudioBufferList abl; abl.mNumberBuffers = 1;
        abl.mBuffers[0].mNumberChannels = 2; abl.mBuffers[0].mDataByteSize = UInt32(buf.size() * 4); abl.mBuffers[0].mData = buf.data();
        UInt32 frames = maxFrames;
        const OSStatus st = AudioConverterFillComplexBuffer(conv_, inputCb, this, &frames, &abl, nullptr);
        if ((st == noErr || st == kNoMoreData) && frames > 0) out.insert(out.end(), buf.begin(), buf.begin() + long(frames) * 2);
    }
    void close() { if (conv_) { AudioConverterDispose(conv_); conv_ = nullptr; } }
private:
    static constexpr OSStatus kNoMoreData = 'nomd';
    static OSStatus inputCb(AudioConverterRef, UInt32* nPk, AudioBufferList* io, AudioStreamPacketDescription** desc, void* user) {
        DrmAppleUsac* s = static_cast<DrmAppleUsac*>(user);
        if (s->fed_) { *nPk = 0; return kNoMoreData; }
        s->fed_ = true;
        io->mNumberBuffers = 1; io->mBuffers[0].mData = s->pkt_.data(); io->mBuffers[0].mDataByteSize = UInt32(s->pkt_.size());
        io->mBuffers[0].mNumberChannels = 0;
        s->desc_.mStartOffset = 0; s->desc_.mVariableFramesInPacket = 0; s->desc_.mDataByteSize = UInt32(s->pkt_.size());
        if (desc) *desc = &s->desc_;
        *nPk = 1;
        return noErr;
    }
    AudioConverterRef conv_ = nullptr;
    std::vector<uint8_t> pkt_; bool fed_ = false; AudioStreamPacketDescription desc_{};
    int frameLen_ = 2048, rate_ = 48000;
};
#endif

#if defined(__ANDROID__)
/** ★ MediaCodec, csd-0 = the AudioSpecificConfig; asked for nothing — Android hands back its own rate, which the caller
 *  resamples (the DAB+ Android path does the same). Mono output is widened to stereo here. */
class DrmMediaCodecUsac {
public:
    ~DrmMediaCodecUsac() { close(); }
    bool open(const vibedrm::UsacInfo& u, int rateHz, int channels) {
        close();
        AMediaFormat* f = AMediaFormat_new();
        AMediaFormat_setString(f, AMEDIAFORMAT_KEY_MIME, "audio/mp4a-latm");
        AMediaFormat_setInt32(f, AMEDIAFORMAT_KEY_SAMPLE_RATE, rateHz);
        AMediaFormat_setInt32(f, AMEDIAFORMAT_KEY_CHANNEL_COUNT, channels);
        AMediaFormat_setInt32(f, AMEDIAFORMAT_KEY_AAC_PROFILE, 42);
        AMediaFormat_setBuffer(f, "csd-0", u.asc.data(), u.asc.size());
        codec_ = AMediaCodec_createDecoderByType("audio/mp4a-latm");
        if (!codec_ || AMediaCodec_configure(codec_, f, nullptr, nullptr, 0) != AMEDIA_OK || AMediaCodec_start(codec_) != AMEDIA_OK) {
            AMediaFormat_delete(f); close(); return false;
        }
        AMediaFormat_delete(f);
        outRate_ = rateHz; outCh_ = channels;
        return true;
    }
    bool ok() const { return codec_ != nullptr; }
    int rateHz() const { return outRate_; }
    /** Interleaved STEREO at rateHz(). */
    void decode(const uint8_t* au, size_t n, std::vector<float>& out) {
        if (!codec_) return;
        const ssize_t ib = AMediaCodec_dequeueInputBuffer(codec_, 5000);
        if (ib >= 0) {
            size_t cap = 0; uint8_t* b = AMediaCodec_getInputBuffer(codec_, size_t(ib), &cap);
            const size_t m = b && cap >= n ? n : 0;
            if (m) std::memcpy(b, au, m);
            AMediaCodec_queueInputBuffer(codec_, size_t(ib), 0, m, pts_, 0); pts_ += 42666;
        }
        for (int g = 0; g < 8; ++g) {
            AMediaCodecBufferInfo info{};
            const ssize_t ob = AMediaCodec_dequeueOutputBuffer(codec_, &info, 0);
            if (ob == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
                AMediaFormat* of = AMediaCodec_getOutputFormat(codec_);
                int32_t r = 0, c = 0;
                if (AMediaFormat_getInt32(of, AMEDIAFORMAT_KEY_SAMPLE_RATE, &r)) outRate_ = r;
                if (AMediaFormat_getInt32(of, AMEDIAFORMAT_KEY_CHANNEL_COUNT, &c)) outCh_ = c;
                AMediaFormat_delete(of); continue;
            }
            if (ob < 0) break;
            size_t cap = 0; const uint8_t* b = AMediaCodec_getOutputBuffer(codec_, size_t(ob), &cap);
            const int16_t* s = reinterpret_cast<const int16_t*>(b + info.offset);
            const size_t ns = size_t(info.size) / 2;
            if (outCh_ == 1) for (size_t i = 0; i < ns; ++i) { const float v = s[i] / 32768.0f; out.push_back(v); out.push_back(v); }
            else for (size_t i = 0; i + 1 < ns; i += size_t(outCh_)) { out.push_back(s[i] / 32768.0f); out.push_back(s[i + 1] / 32768.0f); }
            AMediaCodec_releaseOutputBuffer(codec_, size_t(ob), false);
        }
    }
    void close() { if (codec_) { AMediaCodec_stop(codec_); AMediaCodec_delete(codec_); codec_ = nullptr; } }
private:
    AMediaCodec* codec_ = nullptr; int64_t pts_ = 0; int outRate_ = 48000, outCh_ = 2;
};
#endif

/** ★ An integer-ratio upsampler to 48 kHz stereo (DRM's AAC comes out at 12, 24 or 48 kHz): a windowed-sinc polyphase
 *  FIR, 24 taps per phase, cut-off just under the input's Nyquist. */
class DrmUpsampler48 {
public:
    bool setRate(int inHz) {
        if (inHz <= 0 || 48000 % inHz) return false;
        if (inHz == in_) return true;
        in_ = inHz; L_ = 48000 / inHz; constexpr int kTaps = 24;
        const int n = kTaps * L_;
        h_.assign(size_t(n), 0.0f);
        const double fc = 0.45 / L_;   // cycles per OUTPUT sample
        for (int i = 0; i < n; ++i) {
            const double t = i - (n - 1) / 2.0;
            const double x = 2.0 * M_PI * fc * t;
            const double sinc = std::abs(t) < 1e-9 ? 2.0 * fc : std::sin(x) / (M_PI * t);
            const double w = 0.42 - 0.5 * std::cos(2 * M_PI * i / (n - 1)) + 0.08 * std::cos(4 * M_PI * i / (n - 1));
            h_[size_t(i)] = float(sinc * w * L_);
        }
        hl_.assign(kTaps, 0.0f); hr_.assign(kTaps, 0.0f); pos_ = 0;
        return true;
    }
    /** Interleaved stereo in at the input rate → interleaved stereo out at 48 kHz, appended. */
    void process(const float* st, int frames, std::vector<float>& out) {
        const int T = int(hl_.size());
        for (int f = 0; f < frames; ++f) {
            hl_[size_t(pos_)] = st[2 * f]; hr_[size_t(pos_)] = st[2 * f + 1];
            pos_ = (pos_ + 1) % T;
            for (int ph = 0; ph < L_; ++ph) {
                float l = 0, r = 0;
                for (int k = 0; k < T; ++k) {
                    const int idx = (pos_ - 1 - k + 2 * T) % T;        // newest first
                    const float c = h_[size_t(k * L_ + ph)];
                    l += c * hl_[size_t(idx)]; r += c * hr_[size_t(idx)];
                }
                out.push_back(l); out.push_back(r);
            }
        }
    }
private:
    int in_ = 0, L_ = 1, pos_ = 0;
    std::vector<float> h_, hl_, hr_;
};

/** ★★★ A PARAMETRIC-STEREO STATION PINNED TO ONE SIDE (2026-12-03, Stuart: "SNR Saftica", 5955 kHz, HE-AAC v2 PS — "the
 *  stereo is all in one ear"). Measured on ~/VibeSDR-test-audio/drm-5955-ps (README there):
 *   • The station sends the OLD DRM parametric stereo (SBR extension id 0, ES 201 980 V2 cl. 5.7: SA + PAN), the tool
 *     ES 201 980 V4 says "shall not be used" — and every frame's PAN puts all 20 bands at index +7, the quantiser's
 *     end stop (frequency-delta frames carry 7 in band 0 and zero deltas after it). Decoded as the spec says
 *     (cl. 5.7.4.4: left gain 2·2^G/(1+2^G), right 2/(1+2^G)), that is 8 dB left in the low bands and up to 35 dB in
 *     the top ones: +10.3 dB L over R on the whole capture, exactly what Stuart recorded (+10.6 dB).
 *   • FAAD2 is not wrong: stock 2.11.3 and our patched build agree to 136.7 dB, and its PAN path follows the spec. The
 *     encoder almost certainly holds PAN as 0..14 with 7 = centre and sends that raw: applied 7 lower the same capture
 *     comes out at +0.1 dB, correlation 0.991 — centred, the ambience kept.
 *  ★★★ WHAT WE DO (Stuart 12-03: "re-centre", not mono), DrmFaad below:
 *   1. RE-CENTRE: a PAN pinned at ±7 for 2 s (DrmPsPinWatch, FAAD2 patch 0011 NeAACDecDrmPsPan) starts a SECOND FAAD2
 *      decoder told to apply PAN 7 the other way (NeAACDecSetDrmPsPanOffset); the output crossfades to it. The first
 *      decoder carries on untouched — it is the RAW audio a listener may choose.
 *   2. FALLBACK — any other out-of-spec balance (this guard): an L/R balance held past kEnterDb for 2 s is folded to
 *      (L+R)/2 ("blended to mono"). A PS image is the mono core spread by gains and the two PAN gains sum to 2, so
 *      (L+R)/2 is the core itself. It crossfades back once the balance is under kLeaveDb.
 *   3. NO LEVEL MAKEUP (Stuart 12-03: the RAW decode was already "far too loud and distorted"). Re-centring alone does go
 *      over full scale — the station's own core peaks at +4.2 dBFS on 5955 (597 samples of 16.3 M in 170 s; RAW peaks
 *      at +9.1 dBFS) — so a corrected frame is hard-clipped at full scale, exactly what the 16-bit conversion after it
 *      would do anyway; nothing is limited or boosted.
 *  A properly centred PS station and every MPEG-PS, stereo or mono service pass bit for bit. */
class DrmPsBalanceGuard {
public:
    static constexpr float kEnterDb = 6.0f, kLeaveDb = 3.0f;
    static constexpr float kTauS = 3.0f;     // energy smoothing
    static constexpr float kHoldS = 2.0f;    // the balance must sit past kEnterDb this long before folding
    static constexpr float kFadeS = 0.5f;    // crossfade into / out of the fold
    void reset() { eL_ = eR_ = 0; primed_ = 0; over_ = 0; w_ = 0; folding_ = false; }
    bool folding() const { return folding_; }
    /** Interleaved stereo, `frames` frames at `rateHz`, adjusted in place — or, with `wOut`, left as it is and the fold
     *  weight of every frame (0 = as decoded, 1 = (L+R)/2 on both sides) appended there instead. */
    void process(float* st, size_t frames, int rateHz, std::vector<float>* wOut = nullptr) {
        if (!frames || rateHz <= 0) return;
        double l = 0, r = 0;
        for (size_t i = 0; i < frames; ++i) { l += double(st[2 * i]) * st[2 * i]; r += double(st[2 * i + 1]) * st[2 * i + 1]; }
        const float dt = float(frames) / float(rateHz);
        l /= double(frames); r /= double(frames);
        if (l + r > 1e-8) {   // ★ silence and fades say nothing about the balance
            const double a = primed_ < kTauS ? 1.0 / (1.0 + primed_ / dt) : double(dt / kTauS);
            eL_ += a * (l - eL_); eR_ += a * (r - eR_); primed_ += dt;
            const float bal = float(std::fabs(10.0 * std::log10((eL_ + 1e-20) / (eR_ + 1e-20))));
            if (!folding_) { over_ = bal > kEnterDb ? over_ + dt : 0.0f; if (over_ >= kHoldS) folding_ = true; }
            else if (bal < kLeaveDb) { folding_ = false; over_ = 0; }
        }
        if (!folding_ && w_ <= 0.0f) { if (wOut) wOut->insert(wOut->end(), frames, 0.0f); return; }   // ★ the common case
        const float step = 1.0f / (kFadeS * float(rateHz));
        for (size_t i = 0; i < frames; ++i) {
            w_ = folding_ ? std::min(1.0f, w_ + step) : std::max(0.0f, w_ - step);
            if (wOut) wOut->push_back(w_); else applyFold(st + 2 * i, 1, &w_);
        }
    }
    /** The fold itself: frame i of interleaved stereo moves w[i] of the way to (L+R)/2. */
    static void applyFold(float* st, size_t frames, const float* w) {
        for (size_t i = 0; i < frames; ++i) {
            if (w[i] <= 0.0f) continue;
            const float L = st[2 * i], R = st[2 * i + 1], m = 0.5f * (L + R);
            st[2 * i] = L + w[i] * (m - L); st[2 * i + 1] = R + w[i] * (m - R);
        }
    }
private:
    double eL_ = 0, eR_ = 0; float primed_ = 0, over_ = 0, w_ = 0; bool folding_ = false;
};

/** ★★ THE RECOGNISABLE FAULT: DRM PS (id 0) whose PAN sits at an end of the scale — band 0 at ±7 and the 20 bands on
 *  average within 1.5 of it, the same side — frame after frame. Engages after kHoldS of it (the guard's window), releases
 *  after kHoldS without it (a different programme or station). offset() is what to add: −7 for a +7 pin. */
class DrmPsPinWatch {
public:
    static constexpr float kHoldS = 2.0f;
    void reset() { pinS_ = clearS_ = 0; side_ = 0; engaged_ = false; }
    /** One decoded frame (`dt` s): the result of NeAACDecDrmPsPan and its bands. */
    void frame(int state, const signed char pan[20], float dt) {
        int side = 0;
        if ((state & 3) == 3 && (pan[0] == 7 || pan[0] == -7)) {
            const int sg = pan[0] > 0 ? 1 : -1;
            int sum = 0; for (int b = 0; b < 20; ++b) sum += sg * pan[b];
            if (sum >= 20 * 55 / 10) side = sg;   // ★ mean ≥ 5.5 towards the same end
        }
        if (side != 0 && (side == side_ || !engaged_)) { side_ = side; pinS_ += dt; clearS_ = 0; if (pinS_ >= kHoldS) engaged_ = true; }
        else if (state != 0 || side != side_) { clearS_ += dt; pinS_ = 0; if (engaged_ && clearS_ >= kHoldS) { engaged_ = false; side_ = 0; } }
    }
    bool engaged() const { return engaged_; }
    signed char offset() const { return engaged_ ? static_cast<signed char>(-7 * side_) : static_cast<signed char>(0); }
    /** A pin is being timed or is engaged — the fallback guard stands aside meanwhile (it would fold for the same 2 s). */
    bool pinning() const { return engaged_ || (side_ != 0 && pinS_ > 0); }
private:
    float pinS_ = 0, clearS_ = 0; int side_ = 0; bool engaged_ = false;
};

#if defined(VIBE_HAVE_FAAD2)
/** ★★★ DRM's AAC THROUGH FAAD2's DRM MODE (Stuart's decision, 2026-10-26: build FAAD2 into the SERVER so every client
 *  hears DRM AAC as ordinary audio). Nothing else free decodes it — docs/v12/DRM-AUDIO-ROUTES.md has the evidence.
 *  ★ FAAD2's DRM mode takes each frame with the super frame's CRC-8 IN FRONT of it and checks it (side information);
 *    SBR and PS are told by the channel code, from the SDC — the frames never say.
 *  ★★ A FRAME THAT FAILS IS CONCEALED, NOT GLITCHED: the last good frame is played again fading to silence, and the next
 *     good one fades in — a dropout on a fading HF signal sounds like a fade, not a click or a burst of garbage.
 *  ★★★ Out-of-spec parametric stereo: see DrmPsBalanceGuard above. `out` is what the CORRECTED listeners hear; `raw`
 *     (decode's third argument) the first decoder's own audio, for those who chose RAW. Identical unless a correction
 *     runs. */
class DrmFaad {
public:
    enum Fix { kNone = 0, kRecentre = 1, kMono = 2 };
    ~DrmFaad() { close(); }
    bool open(const vibedrm::AudioInfo& a) {
        close();
        info_ = a;
        if (!main_.open(a)) { close(); return false; }
        ps_ = a.audioMode == 1; psGuard_.reset(); pin_.reset(); wRec_ = 0; recGood_ = 0;
        return true;
    }
    bool ok() const { return main_.h != nullptr; }
    void decode(const vibedrm::AccessUnit& au, std::vector<float>& out, std::vector<float>* rawOut = nullptr) {
        if (!main_.h) return;
        buf_.assign(1, au.crc);
        buf_.insert(buf_.end(), au.data.begin(), au.data.end());
        std::vector<float> st;
        const bool good = main_.run(buf_, au.data.empty(), st);
        if (good) ++good_; else ++bad_;
        if (st.empty() || main_.rate <= 0 || !main_.up.setRate(main_.rate)) return;
        const size_t at = out.size() / 2;
        main_.up.process(st.data(), int(st.size() / 2), out);
        const size_t made = out.size() / 2 - at;
        if (rawOut) rawOut->insert(rawOut->end(), out.begin() + long(at) * 2, out.end());
        if (!ps_) return;
        const float dt = float(st.size() / 2) / float(main_.rate);
        // ── 1. the recognisable fault: PAN pinned at ±7 → a second decoder with PAN offset ──
#if defined(VIBE_FAAD_DRM_PS_PAN)   // ★ FAAD2 patch 0011 — a library without it gets the mono fallback only
        if (good) { signed char pan[20] = {}; const int s = NeAACDecDrmPsPan(main_.h, pan); pin_.frame(s, pan, dt); }
        if (pin_.engaged() && !rec_.h) { if (rec_.open(info_)) { NeAACDecSetDrmPsPanOffset(rec_.h, pin_.offset()); recGood_ = 0; } }
#else
        (void)dt;
#endif
        std::vector<float> st2, rec48;
        if (rec_.h) {
            if (rec_.run(buf_, au.data.empty(), st2)) ++recGood_;
            if (!st2.empty() && rec_.rate > 0 && rec_.up.setRate(rec_.rate)) rec_.up.process(st2.data(), int(st2.size() / 2), rec48);
        }
        const bool recLive = rec_.h && pin_.engaged() && recGood_ >= 3 && rec48.size() == made * 2;
        // ── 2. the fallback: the energy guard, on whichever audio is going out ──
        //    (★ standing aside while a pin is timed or re-centring: then it judges the re-centred audio, once that plays)
        wf_.clear();
        if (!pin_.pinning()) psGuard_.process(st.data(), st.size() / 2, main_.rate, &wf_);
        else if (wRec_ > 0.0f && !st2.empty()) psGuard_.process(st2.data(), st2.size() / 2, rec_.rate, &wf_);
        // ── compose: raw → re-centred (crossfade), → folded ──
        wTot_.assign(made, 0.0f);
        const float step = 1.0f / (0.5f * 48000.0f);
        for (size_t i = 0; i < made; ++i) {
            wRec_ = recLive ? std::min(1.0f, wRec_ + step) : std::max(0.0f, wRec_ - step);
            if (wRec_ > 0.0f && rec48.size() == made * 2)
                for (int c = 0; c < 2; ++c) out[(at + i) * 2 + c] += wRec_ * (rec48[i * 2 + c] - out[(at + i) * 2 + c]);
            wTot_[i] = wRec_;
        }
        if (!rec_.h || !pin_.engaged()) { if (wRec_ <= 0.0f && rec_.h) rec_.close(); }
        if (!wf_.empty()) {
            const size_t L = std::max<size_t>(1, made / wf_.size());
            w48_.resize(made);
            for (size_t i = 0; i < made; ++i) { w48_[i] = wf_[std::min(wf_.size() - 1, i / L)]; wTot_[i] = std::max(wTot_[i], w48_[i]); }
            DrmPsBalanceGuard::applyFold(out.data() + at * 2, made, w48_.data());
        }
        // ★ the hard clip at full scale, on corrected frames only (idle frames stay bit for bit)
        for (size_t i = 0; i < made; ++i) if (wTot_[i] > 0.0f)
            for (int c = 0; c < 2; ++c) { float& v = out[(at + i) * 2 + c]; v = std::max(-1.0f, std::min(1.0f, v)); }
        fix_ = wRec_ > 0.0f || (pin_.engaged() && rec_.h) ? kRecentre : psGuard_.folding() ? kMono : kNone;
    }
    void close() { main_.close(); rec_.close(); fix_ = kNone; }
    int64_t good() const { return good_; }
    int64_t bad() const { return bad_; }
    /** What is being done to an out-of-spec PS station right now (kNone, kRecentre, kMono). */
    Fix psFix() const { return ps_ ? fix_ : kNone; }
    bool psCentred() const { return psFix() != kNone; }
    static std::string version() {
        char* id = nullptr; char* cp = nullptr;
        NeAACDecGetVersion(&id, &cp);
        return std::string("FAAD2 ") + (id ? id : "");
    }
private:
    /** One FAAD2 decoder with its concealment and its upsampler. */
    struct Chan {
        NeAACDecHandle h = nullptr;
        std::vector<float> last; float fadeGain = 1.0f; bool fadeIn = false;
        int rate = 0;
        DrmUpsampler48 up;
        bool open(const vibedrm::AudioInfo& a) {
            close();
            h = NeAACDecOpen();
            if (!h) return false;
            unsigned char ch = DRMCH_MONO;
            if (a.audioMode == 2) ch = a.sbr ? DRMCH_SBR_STEREO : DRMCH_STEREO;
            else if (a.audioMode == 1) ch = DRMCH_SBR_PS_STEREO;
            else ch = a.sbr ? DRMCH_SBR_MONO : DRMCH_MONO;
            if (NeAACDecInitDRM(&h, (unsigned long)a.sampleRateHz(), ch) < 0) { close(); return false; }
            NeAACDecConfigurationPtr c = NeAACDecGetCurrentConfiguration(h);
            c->outputFormat = FAAD_FMT_FLOAT;
            NeAACDecSetConfiguration(h, c);
            last.clear(); fadeIn = false; fadeGain = 1.0f; rate = 0; up = DrmUpsampler48();
            return true;
        }
        void close() { if (h) { NeAACDecClose(h); h = nullptr; } }
        /** Decode one frame into `st` (core-rate interleaved stereo); a failure conceals. True = decoded. */
        bool run(std::vector<unsigned char>& buf, bool empty, std::vector<float>& st) {
            NeAACDecFrameInfo fi{};
            void* pcm = empty ? nullptr : NeAACDecDecode(h, &fi, buf.data(), (unsigned long)buf.size());
            if (!pcm || fi.error || fi.samples == 0 || fi.channels == 0) {
                if (last.empty()) return false;
                st = last;   // conceal: the last good frame again, fading out
                const size_t n = st.size() / 2;
                for (size_t i = 0; i < n; ++i) { const float g = float(n - i) / float(n) * fadeGain; st[2 * i] *= g; st[2 * i + 1] *= g; }
                fadeGain = 0.0f; fadeIn = true;
                return false;
            }
            const float* f = static_cast<const float*>(pcm);
            const size_t frames = fi.samples / fi.channels;
            st.resize(frames * 2);
            for (size_t i = 0; i < frames; ++i) {
                st[2 * i] = f[i * fi.channels];
                st[2 * i + 1] = f[i * fi.channels + (fi.channels > 1 ? 1 : 0)];
            }
            last = st; fadeGain = 1.0f;
            if (fadeIn) {   // after a concealed frame: in again over ~10 ms
                const size_t n = std::min<size_t>(frames, size_t(fi.samplerate / 100));
                for (size_t i = 0; i < n; ++i) { const float g = float(i) / float(n); st[2 * i] *= g; st[2 * i + 1] *= g; }
                fadeIn = false;
            }
            rate = int(fi.samplerate);
            return true;
        }
    };
    Chan main_, rec_;
    vibedrm::AudioInfo info_;
    std::vector<unsigned char> buf_;
    int64_t good_ = 0, bad_ = 0;
    bool ps_ = false; Fix fix_ = kNone;
    DrmPsBalanceGuard psGuard_; DrmPsPinWatch pin_;
    float wRec_ = 0; int recGood_ = 0;
    std::vector<float> wf_, w48_, wTot_;
};
#endif

/** ★★ The one door the DRM listener uses: configure for a service, ask whether it can be played (and why not), feed
 *  access units, collect PCM (48 kHz stereo from FAAD2, libxaac and AudioToolbox; the codec's own rate on Android —
 *  rateHz()). */
class DrmAudioDecoder {
public:
    /** Is this service's audio decodable on this server? `why` is a sentence for the listener when it is not. */
    static bool canDecode(const vibedrm::AudioInfo& a, std::string& why, std::string& backend) {
        backend.clear();
        if (!a.present) { why = "Waiting for the station's audio description."; return false; }
        if (a.coding == 0) {
#if defined(VIBE_HAVE_FAAD2)
            if (a.sampleRateHz() > 0) { backend = DrmFaad::version(); return true; }
#endif
            why = std::string("This station uses DRM's ") + a.codecName() +
                  " (error-resilient AAC). No decoder on this server's system can play it, so the audio cannot be played; "
                  "the signal, the station name and its text are still received and decoded.";
            return false;
        }
        if (a.coding != 3) { why = "This station uses an audio codec DRM reserves for the future."; return false; }
#if defined(VIBE_HAVE_LIBXAAC)
        backend = XaacDecoder::version();   // ★ in process, every USAC tool (vibe_xaac.h)
        return true;
#elif defined(__ANDROID__)
        backend = "MediaCodec";
        return true;   // ★ tried on open(); a refusal there turns into the sentence below
#elif defined(__APPLE__)
        backend = "AudioToolbox";
        return true;   // ★ tried on open(); a refusal there turns into the sentence below
#else
        // ★ Only a Linux dev build without libxaac reaches this (the packages and the Mac app link libxaac).
        why = "This station uses xHE-AAC. This server was built without an xHE-AAC decoder, so the audio cannot be played; "
              "the signal is being received and decoded.";
        return false;
#endif
    }

    /** (Re)open for the framer's current configuration. */
    bool open(const vibedrm::AudioFramer& fr) {
        close();
        const vibedrm::AudioInfo& a = fr.info();
        if (!canDecode(a, why_, backend_)) return false;
#if defined(VIBE_HAVE_FAAD2)
        if (a.coding == 0) {
            if (!faad_.open(a)) { why_ = "FAAD2 refused this station's AAC configuration."; return false; }
            open_ = true; return true;
        }
#endif
        const vibedrm::UsacInfo& u = fr.usac();
        if (!u.ok) { why_ = "This station's xHE-AAC configuration could not be read (" + u.why + ")."; return false; }
        usac_ = u; rate_ = a.sampleRateHz(); ch_ = a.audioMode == 2 ? 2 : 1;
#if defined(VIBE_HAVE_LIBXAAC)
        if (!xaac_.open(u.asc)) { why_ = "This station's xHE-AAC configuration was refused by the decoder (" + XaacDecoder::version() + ")."; return false; }
#elif defined(__ANDROID__)
        if (!mc_.open(u, rate_, ch_)) { why_ = "This station uses xHE-AAC, which this Android device's decoders do not offer."; return false; }
#elif defined(__APPLE__)
        if (!at_.open(u, rate_, ch_)) { why_ = "This device refused the station's xHE-AAC configuration."; return false; }
#else
        return false;   // ★ unreachable: canDecode() said no
#endif
        open_ = true;
        return true;
    }
    bool isOpen() const { return open_; }
    const std::string& why() const { return why_; }
    const std::string& backend() const { return backend_; }
    int rateHz() const {
#if defined(__ANDROID__) && !defined(VIBE_HAVE_LIBXAAC)
        return mc_.rateHz();
#else
        return 48000;
#endif
    }
    /** One access unit in; whatever PCM is ready out (interleaved stereo) — CORRECTED where an out-of-spec PS station is
     *  being re-centred or folded (DrmFaad). With `raw`, the same frames as the decoder made them go there too (for the
     *  listeners who chose RAW); identical for every backend and stream but those. */
    void decode(const vibedrm::AccessUnit& au, std::vector<float>& pcm, std::vector<float>* raw = nullptr) {
        if (!open_) return;
#if defined(VIBE_HAVE_FAAD2)
        if (faad_.ok()) { faad_.decode(au, pcm, raw); return; }
#endif
        const size_t at = pcm.size();
        decodeOther(au, pcm);
        if (raw) raw->insert(raw->end(), pcm.begin() + long(at), pcm.end());
    }
    void decodeOther(const vibedrm::AccessUnit& au, std::vector<float>& pcm) {
        (void)au; (void)pcm;
#if defined(VIBE_HAVE_LIBXAAC)
        if (xaac_.ok()) { xaac_.decode(au.data.data(), au.data.size(), au.crcOk, pcm); return; }
#elif defined(__ANDROID__)
        mc_.decode(au.data.data(), au.data.size(), pcm);
#elif defined(__APPLE__)
        if (at_.ok()) { at_.decode(au.data.data(), au.data.size(), pcm); return; }
#endif
    }
    /** An out-of-spec PS station being corrected: 0 no, 1 re-centred, 2 blended to mono (DrmFaad::Fix) — FAAD2 only. */
    int psFix() const {
#if defined(VIBE_HAVE_FAAD2)
        return open_ && faad_.ok() ? int(faad_.psFix()) : 0;
#else
        return 0;
#endif
    }
    bool psCentred() const { return psFix() != 0; }
    void drain(std::vector<float>&) {}   // ★ every decoder here hands its PCM back in decode()
    /** Frames decoded / concealed (FAAD2 for DRM AAC, libxaac for xHE-AAC), for the report. */
    int64_t unitsGood() const {
        int64_t n = 0;
#if defined(VIBE_HAVE_FAAD2)
        n += faad_.good();
#endif
#if defined(VIBE_HAVE_LIBXAAC)
        n += xaac_.good();
#endif
        return n;
    }
    int64_t unitsConcealed() const {
        int64_t n = 0;
#if defined(VIBE_HAVE_FAAD2)
        n += faad_.bad();
#endif
#if defined(VIBE_HAVE_LIBXAAC)
        n += xaac_.bad();
#endif
        return n;
    }
    void close() {
        open_ = false;
#if defined(VIBE_HAVE_FAAD2)
        faad_.close();
#endif
#if defined(VIBE_HAVE_LIBXAAC)
        xaac_.close();
#elif defined(__ANDROID__)
        mc_.close();
#elif defined(__APPLE__)
        at_.close();
#endif
    }
private:
    bool open_ = false; std::string why_, backend_;
    vibedrm::UsacInfo usac_; int rate_ = 48000, ch_ = 1;
#if defined(VIBE_HAVE_FAAD2)
    DrmFaad faad_;
#endif
#if defined(VIBE_HAVE_LIBXAAC)
    XaacDecoder xaac_;
#elif defined(__ANDROID__)
    DrmMediaCodecUsac mc_;
#elif defined(__APPLE__)
    DrmAppleUsac at_;
#endif
};

}  // namespace vibe
