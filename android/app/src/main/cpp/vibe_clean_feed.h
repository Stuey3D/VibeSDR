// ★★ V12 EXPORT FOR ANALYSIS — THE CLEAN FEED (Stuart 12-11, memory export_for_analysis_feature).
//
// A listener presses EXPORT FOR ANALYSIS beside SIGNAL ID WIKI: for one minute the server sends THAT listener a second audio
// stream, the CLEAN one — the demodulator's audio before NR, the LMS auto notch, the whistle notch, ELECTRIC NOTCH, the hiss
// ease, the loudness leveller and the squelch (RxPipeline::Callbacks::clean) — so an AI assistant is handed the signal, not
// our treatment of it. The stream the listener hears is untouched.
//
// ★ ON THE WIRE: the per-VFO recording frame (format 5, watchSendRec) with tag 2:
//     [0] channels · [1] 5 · [2..5] 48000 LE · [6] 2 = the clean feed · [7] 3 = one Opus packet / 0 = int16 PCM · payload
//   Sent ONLY to a listener who asked ({"type":"cleanrec","on":true}) — an older client would play an unknown format as noise.
// ★ COST: one Opus encode, for that minute only, at the ordinary stream's bitrate for the channel count (never lossless — the
//   owner's bandwidth). No listener slot: the audio comes from the pipeline already running for this listener.
// ★ IT STOPS ON ITS OWN: kMaxSec after the start, whether or not the client is still there (the host sweeps expired feeds).
#ifndef VIBE_CLEAN_FEED_H
#define VIBE_CLEAN_FEED_H

#include <chrono>
#include <cmath>
#include <cstdint>
#include <vector>

#include "opus_audio_encoder.h"

namespace vibe {
namespace cleanfeed {

/** The client asks for 60 s; the server stops at 65 s whatever happens (a vanished client, a lost "off"). */
constexpr double kMaxSec = 65.0;
/** Format 5's tag byte: 0 = VFO A, 1 = VFO B (per-VFO recording), 2 = the clean feed. */
constexpr uint8_t kTag = 2;

using Clock = std::chrono::steady_clock;

class Feed {
public:
    /** `opus` false = int16 PCM frames (a server built without libopus). */
    void start(Clock::time_point now, bool opus, double maxSec = kMaxSec) {
        started_ = now;
        until_ = now + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(maxSec));
        opus_ = opus;
        frames_ = 0;
#ifdef VIBE_HAVE_OPUS
        enc_.reset();
#endif
    }
    bool expired(Clock::time_point now) const { return now >= until_; }
    double secondsSent() const { return (double)frames_ / 48000.0; }
    bool opus() const {
#ifdef VIBE_HAVE_OPUS
        return opus_;
#else
        return false;
#endif
    }

    /** One block of the clean audio (`frames` × `ch` floats, 48 kHz) → the WebSocket binary frames to send, appended to
     *  `out`. Opus buffers 20 ms frames, so a block may give none, one or several. `bitrate` = the ordinary stream's for
     *  this channel count. Not thread-safe: one audio thread per feed (the host holds its lock). */
    void frame(const float* x, int frames, int ch, int bitrate, std::vector<std::vector<uint8_t>>& out) {
        if (!x || frames <= 0 || (ch != 1 && ch != 2)) return;
        frames_ += (uint64_t)frames;
        pcm_.resize((size_t)frames * ch);
        for (size_t i = 0; i < pcm_.size(); ++i) {
            float v = x[i];
            if (!std::isfinite(v)) v = 0.0f;
            v = v > 1.0f ? 1.0f : (v < -1.0f ? -1.0f : v);
            pcm_[i] = (int16_t)std::lround(v * 32767.0f);
        }
#ifdef VIBE_HAVE_OPUS
        if (opus_) {
            packets_.clear();
            enc_.setBitrate(bitrate);
            enc_.encode(pcm_.data(), frames, ch, packets_);
            for (auto& p : packets_) {
                out.emplace_back();
                head(out.back(), ch, 3, p.size());
                out.back().insert(out.back().end(), p.begin(), p.end());
            }
            return;
        }
#else
        (void)bitrate;
#endif
        out.emplace_back();
        head(out.back(), ch, 0, pcm_.size() * 2);
        const uint8_t* b = (const uint8_t*)pcm_.data();
        out.back().insert(out.back().end(), b, b + pcm_.size() * 2);
    }

    static void head(std::vector<uint8_t>& f, int ch, uint8_t inner, size_t payload) {
        const uint32_t sr = 48000;
        f.reserve(8 + payload);
        f.push_back((uint8_t)ch); f.push_back(5);
        f.push_back((uint8_t)(sr & 0xff)); f.push_back((uint8_t)((sr >> 8) & 0xff));
        f.push_back((uint8_t)((sr >> 16) & 0xff)); f.push_back((uint8_t)((sr >> 24) & 0xff));
        f.push_back(kTag); f.push_back(inner);
    }

private:
    Clock::time_point started_{}, until_{};
    bool opus_ = false;
    uint64_t frames_ = 0;
    std::vector<int16_t> pcm_;
#ifdef VIBE_HAVE_OPUS
    OpusAudioEncoder enc_;
    std::vector<std::vector<uint8_t>> packets_;
#endif
};

}  // namespace cleanfeed
}  // namespace vibe

#endif  // VIBE_CLEAN_FEED_H
