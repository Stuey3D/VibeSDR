// fm_g_nr.h — ★★★ G, THE BROADCAST-FM STEREO NR, for the apps (Stuart 12-12: "the NR in the app has a more compressed,
// underwater sound at the same settings as the web client").
//
// The web has run G on every two-ear FM frame since 12-09 (web/wasm/voicenr_wasm.cpp vnr_side): SideNR (side_nr.h) cleans
// the SIDE (L−R), VoiceNR cleans the MID (L+R) alone, capped at NR50 under Adaptive and gated on the station's SNR — so the
// centre stays musical while the stereo hiss goes. The apps on the same frames ran VoiceNR LINKED (one gain per bin on both
// ears) at G's level — the engine Stuart rejected for FM stereo on 12-09 ("the Bikini bottom sound and more noise"). The
// badges matched (the LEVEL had been copied in b5ba21e2f / 43e0eff6e); the ALGORITHM never was. Measured on Stuart's 12-12
// pair (TEF 102.8 Diverse FM, NR75 Adaptive, both badges NR58–59): the app's MID floor 3–5 dB deeper in every band from
// 150 Hz to 18 kHz while its SIDE was 4–6 dB noisier than the web's — linked NR's signature against G's.
//
// ★★★ THIS IS vnr_side, LINE FOR LINE — ONE RULE, TWO READERS (web/wasm/voicenr_wasm.cpp + this). Change both or neither;
//     vibedsp/test/test_fm_g_nr.cpp compiles the web's own .cpp beside this and demands bit-identical output.
//     The per-frame settings vnr_set gives VoiceNR first (the slider's strength, Adaptive, the frame's AGC gain / carrier /
//     raw SNR, the broadcast hint) are part of the rule too: G overrides Adaptive and the strength for its centre, and
//     the next frame re-states them — exactly as the page's Worker does once per decoded frame.
#pragma once
#include "voice_clean.h"
#include "side_nr.h"
#include <algorithm>
#include <cmath>
#include <vector>

namespace vibedsp {

class FmGNr {
public:
    explicit FmGNr(int sampleRate = 48000) : nr_(sampleRate), side_((double)sampleRate) {}

    /** Start afresh (a new station, NR switched on): both engines, both levels, the delay line. */
    void reset() {
        nr_.reset(); side_.reset();
        centreLv_ = 0.0f; sideLv_ = 0.0f; strength_ = -1.0f;
        std::fill(dl_.begin(), dl_.end(), 0.0f); dp_ = 0;
    }

    /** vnr_set's half: this frame's values (NaN = unknown for the carrier and the SNR). `snrDb` is the frame's figure as
     *  received (VoiceNR's own channel SNR); G's curve takes its own figure in process(). */
    void set(float strength, bool autoOn, float gainDb, float carrierDb, float snrDb, bool broadcast) {
        if (strength != strength_) { nr_.setStrength(strength); strength_ = strength; }
        nr_.setAuto(autoOn);
        nr_.setInputGainDb(gainDb);
        nr_.setCarrierDb(carrierDb);
        nr_.setChannelSnrDb(snrDb);
        nr_.setBroadcastHint(broadcast);
    }

    /** vnr_side's half: in place on two ears (n each). `gSnrDb` = G's figure — a TEF's / FM-DX's SNR as is, an SDR's
     *  clamp(3.1 + 1.6·snr, 0, 60). Returns the level in use as a STRENGTH (×1.25 = the slider's scale), the badge's NRnn.
     *  The sample rate the web runs at is 48 kHz; the glide's dt follows the same constant (as vnr_side). */
    float process(float* L, float* R, int n, float strength, bool autoOn, float gSnrDb) {
        if (!L || !R || n <= 0) return -1.0f;
        if (2 * n > cap_) cap_ = 2 * n;   // vnr_buffer's capacity: grows, never shrinks
        float snrDb = gSnrDb;
        const float user = std::max(0.0f, std::min(1.0f, strength / 1.25f));
        const float rawSnr = snrDb;
        snrDb -= kGNudgeDb;
        snrDb -= kSlideDbPer25 * (user - 0.75f) / 0.25f;
        float af = VoiceNR::autoFactor(snrDb);
        af *= std::max(0.0f, std::min(1.0f, (kGZeroDb - rawSnr) / (kGZeroDb - kGFadeDb)));
        const float target = autoOn ? user * af : user;
        const float dt = (float)n / 48000.0f;
        const float a = target > sideLv_ ? 1.0f - std::exp(-dt / 0.25f) : 1.0f - std::exp(-dt / 4.0f);
        sideLv_ = std::min(user, sideLv_ + a * (target - sideLv_));
        if (std::fabs(target - sideLv_) < 0.005f) sideLv_ = target;
        if ((int)mid_.size() < n) mid_.resize(n);
        float* M = mid_.data();
        for (int i = 0; i < n; i++) M[i] = 0.5f * (L[i] + R[i]);
        nr_.setAuto(false);
        {
            const float want = std::min(sideLv_, kCentreAutoMax * std::max(0.0f, std::min(1.0f, (kCentreOffDb - snrDb) / (kCentreOffDb - kCentreFullDb))));
            const float ac = want > centreLv_ ? 1.0f - std::exp(-dt / 0.25f) : 1.0f - std::exp(-dt / 4.0f);
            centreLv_ += ac * (want - centreLv_);
        }
        nr_.setStrength((autoOn ? centreLv_ : sideLv_) * 1.25f);
        strength_ = NAN;   // the centre's strength was set past set()'s cache: the next frame re-states the slider
        nr_.process(M, n);
        side_.setLevel(sideLv_);
        side_.process(L, R, n);
        {
            const int dM = side_.latency() - nr_.latency();
            const int d = dM >= 0 ? dM : -dM;
            if ((int)dl_.size() != d + cap_) { dl_.assign((size_t)(d + cap_), 0.0f); dp_ = 0; }
            const size_t D = dl_.size();
            for (int i = 0; i < n; i++) {
                const float s = 0.5f * (L[i] - R[i]);
                const float x = dM >= 0 ? M[i] : s;
                dl_[(dp_ + d) % D] = x; const float y = dl_[dp_ % D]; dp_++;
                const float mid = dM >= 0 ? y : M[i], sd = dM >= 0 ? s : y;
                L[i] = mid + sd; R[i] = mid - sd;
            }
        }
        return sideLv_ * 1.25f;
    }

private:
    static constexpr float kGNudgeDb = 5.5f, kCentreAutoMax = 0.5f, kCentreOffDb = 18.0f, kCentreFullDb = 8.0f,
                           kSlideDbPer25 = 4.0f, kGFadeDb = 34.0f, kGZeroDb = 38.0f;
    VoiceNR nr_;
    SideNR side_;
    float centreLv_ = 0.0f, sideLv_ = 0.0f, strength_ = -1.0f;
    std::vector<float> mid_, dl_;
    size_t dp_ = 0;
    int cap_ = 0;
};

} // namespace vibedsp
