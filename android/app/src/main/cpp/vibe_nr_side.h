// vibe_nr_side.h — CLIENT-SIDE NR ON A SHARED TUNER: the per-block values the server sends with the audio (b101, 2026-12-02).
//
// ★★★ WHY. On a shared dial (vsSharedDial: one demodulation, one Opus encode, fanned out) noise reduction used to be ONE
//     setting applied to the shared stream, so one listener's NR was everybody's. NR / NB / AN / squelch are PER-LISTENER
//     choices (Stuart 12-02), so the shared stream now goes out WITHOUT NR and each client runs VoiceNR on the audio it
//     decodes. Stuart listened to the A/B (~/Desktop/NR-listening/10_client_vs_server): "client side nr agc aware is fine".
//     ★★ AGC-AWARE IS THE CONDITION. VoiceNR moves its noise estimate with every AGC change (setInputGainDb) and fades AM
//        with the carrier (setCarrierDb); Adaptive follows the channel SNR (setChannelSnrDb). A client cannot know any of
//        them, and NR run blind left "a roar of noise between the passages" on Shannon VOLMET (Stuart 12-02). So the server
//        sends them WITH EACH AUDIO FRAME, and a client runs its NR ONLY while they are arriving (fresh within 1 s);
//        otherwise it asks the server to run this listener's NR (`nr` … "at":"server") — never blind NR.
//
// ★★ WIRE (an audio socket opened with `nrside=1`, on a server whose hwinfo says "clientNr":{"v":1}). Only such a socket is
//    ever sent format 6, so an older client never sees it:
//      [0]    wire channels (1|2)        [1] 6                  [2..5] sample rate, u32 LE (48000)
//      [6]    inner format (3 = Opus packet, 0 = int16 LE PCM)  [7] L = side-info length in bytes (≥ 8; skip what you do
//                                                                    not understand — later versions append)
//      [8 .. 8+L)  side info v1, little-endian:
//         +0 int16  AGC gain applied to this audio, dB × 100      (RxPipeline::audioGainDb → VoiceNR::setInputGainDb)
//         +2 int16  AM carrier level, dB × 100; −32768 = NaN       (RxPipeline::carrierDb  → VoiceNR::setCarrierDb)
//         +4 int16  channel SNR, dB × 100; −32768 = NaN            (sig.snr, sharedChanSnr_ → VoiceNR::setChannelSnrDb)
//                   ★★★ b102: the SNR ADAPTIVE NR DECIDES ON — RxPipeline::nrSnrDb: in the AM family (AM / SAM / DSB /
//                   Binaural AM) the dial's PROGRAMME SNR referred to the channel-SNR scale, every other mode sig.snr as
//                   before. Its only reader on every client is setChannelSnrDb, so no client change and no version bump.
//         +6 u8     flags: bit0 broadcast hint (AM family in an AM broadcast band → VoiceNR::setBroadcastHint)
//                          bit1 MONO content — NR / notch apply (the server only ever ran them on mono)
//                          bit2 the server ALREADY ran this listener's NR on this frame (its fallback) → do not NR again
//                          bit3 the server ALREADY ran this listener's auto notch on this frame → do not notch again
//                          bit4 the server ALREADY applied this listener's AGC New shelf (inside its FxStream) → not again
//         +7 u8     side-info version (2 since b101 12-04; 1 = the 8 bytes above only)
//      ★★ v2 (b101 12-04, AGC NEW — the hiss ease, vibedsp/hiss_ease.h), L = 12:
//         +8  int16 the treble shelf for this frame, dB × 100 (≤ 0; 0 = none — a clean signal, a decoder running, a mode
//                   without one, or the audio is a modem's: FreeDV / DRM / DV). Computed by the dial's pipeline for
//                   everyone on it; a client whose listener chose AGC New applies it (RBJ high shelf, S = 1) BEFORE its
//                   notch / NR, exactly where the server's own pipeline puts it.
//         +10 u16   the shelf's corner (f0), Hz
//      [8+L ..]   the inner payload: the Opus packet (or PCM), exactly what format 3 (or 0) would carry.
//    The values are those of the last DSP block that went into the frame (≤ 20 ms + the encoder's 6.5 ms look-ahead early);
//    the A/B harness measured that offset as inaudible (test-nr-side).
#pragma once
#include <cmath>
#include <cstdint>
#include <cstring>
#include <algorithm>

namespace vibe {
namespace nrside {

constexpr uint8_t kFormat = 6;
constexpr uint8_t kVersion = 2;
constexpr int kSideLen = 12;
constexpr int kHeaderLen = 8 + kSideLen;   // the bytes in front of the inner payload
constexpr int16_t kNaN = INT16_MIN;
enum : uint8_t { kBroadcast = 1, kMono = 2, kServerNr = 4, kServerNotch = 8, kServerHiss = 16,
                 /* ★★★ b103 (TEF): kStereoOk — two ears a client that can may NR LINKED (VoiceNR::processLinked); kAutoAside —
                  * full quieting: Adaptive NR runs nothing (the server's own rule). Older clients ignore both: a mono-only
                  * client never claims stereo (`"stereo":1`), so the server still runs its NR. */
                 kStereoOk = 32, kAutoAside = 64,
                 /* ★★★ b103 kClientFx — plain audio (a TEF): a client that can runs the listener's ELECTRIC NOTCH too (its
                  * `mainsnotch` message says "at":"client"; the server then runs none) */
                 kClientFx = 128 };

struct Side {
    float gainDb = 0.0f;
    float carrierDb = NAN;
    float snrDb = NAN;
    uint8_t flags = 0;
    float hissDb = 0.0f;    ///< ★★ v2 the AGC New shelf (dB, ≤ 0)
    float hissHz = 0.0f;    ///< ★★ v2 its corner (Hz)
};

inline int16_t q(float v, bool nanOk) {
    if (!std::isfinite(v)) return nanOk ? kNaN : 0;
    const float x = std::round(v * 100.0f);
    return (int16_t)(x > 32767.0f ? 32767 : (x < -32767.0f ? -32767 : x));
}
inline float dq(int16_t v, bool nanOk) { return (nanOk && v == kNaN) ? NAN : v / 100.0f; }

/** The 8 side-info bytes. */
inline void pack(const Side& s, uint8_t out[kSideLen]) {
    const int16_t g = q(s.gainDb, false), c = q(s.carrierDb, true), r = q(s.snrDb, true);
    out[0] = (uint8_t)(g & 0xff); out[1] = (uint8_t)((uint16_t)g >> 8);
    out[2] = (uint8_t)(c & 0xff); out[3] = (uint8_t)((uint16_t)c >> 8);
    out[4] = (uint8_t)(r & 0xff); out[5] = (uint8_t)((uint16_t)r >> 8);
    out[6] = s.flags; out[7] = kVersion;
    const int16_t h = q(std::min(0.0f, s.hissDb), false);
    const uint16_t hz = (uint16_t)std::max(0.0f, std::min(65535.0f, std::round(s.hissHz)));
    out[8] = (uint8_t)(h & 0xff); out[9] = (uint8_t)((uint16_t)h >> 8);
    out[10] = (uint8_t)(hz & 0xff); out[11] = (uint8_t)(hz >> 8);
}
inline bool unpack(const uint8_t* p, int len, Side& s) {
    if (len < 8) return false;   // ★ v1's 8 bytes are enough; v2's shelf is read where it is there
    auto rd = [&](int o) { return (int16_t)(uint16_t)(p[o] | (p[o + 1] << 8)); };
    s.gainDb = dq(rd(0), false); s.carrierDb = dq(rd(2), true); s.snrDb = dq(rd(4), true); s.flags = p[6];
    s.hissDb = 0.0f; s.hissHz = 0.0f;
    if (len >= 12) { s.hissDb = std::min(0.0f, rd(8) / 100.0f); s.hissHz = (float)(uint16_t)(p[10] | (p[11] << 8)); }
    return true;
}
/** The 16-byte header of a format-6 frame around an inner frame's payload. */
inline void header(uint8_t wireCh, uint8_t innerFormat, uint32_t sr, const Side& s, uint8_t out[kHeaderLen]) {
    out[0] = wireCh; out[1] = kFormat;
    out[2] = (uint8_t)(sr & 0xff); out[3] = (uint8_t)((sr >> 8) & 0xff); out[4] = (uint8_t)((sr >> 16) & 0xff); out[5] = (uint8_t)((sr >> 24) & 0xff);
    out[6] = innerFormat; out[7] = (uint8_t)kSideLen;
    pack(s, out + 8);
}

/** ★★★ THE CLIENT'S RULE, in one place for the tests (web and app mirror it): run client NR on this frame only when the
 *  values are fresh (this frame carried them), the content is mono, and the server did not already run it. */
inline bool clientShouldRunNr(bool haveSide, const Side& s) {
    return haveSide && (s.flags & kMono) && !(s.flags & kServerNr);
}
constexpr int kStaleMs = 1000;   // audio arriving without values this long → ask for the server's NR

} // namespace nrside
} // namespace vibe
