// tef_dwell_audio.h — THE AUDIO DURING A TEF SCAN's DWELL: one facility for everything a scan wants to hear while it sits on
// a channel (12-10). The AUTO SETUP reads each station's audio PEAK here (tef_level.h); the DX Log's no-RDS checks read the
// programme itself (the programme-in-noise detector, the spillover comparison). Pure and passive: the shim arms it, its
// audio thread pushes every block in (under the shim's own lock), the scan reads back what arrived after a moment it names.
//
// ★ Nothing is kept unless armed — an idle radio pays one branch per block. Armed, it keeps block peaks always and the
//   programme (mono, at the card's rate) only when asked, capped at `maxSecs` (the oldest dropped first).
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <deque>
#include <vector>

namespace tefdwell {

struct Block { double t; float peakDbfs; };

inline float dbfs(int absPeak) { return absPeak > 0 ? (float)(20.0 * std::log10(absPeak / 32768.0)) : -140.0f; }

class Tap {
public:
    /** Start listening from now: everything before is forgotten. `keepPcm` = keep the programme too (mono). */
    void arm(double maxSecs, bool keepPcm) {
        armed_ = true; keepPcm_ = keepPcm; maxSecs_ = std::max(0.5, maxSecs);
        blocks_.clear(); pcm_.clear(); pcmT_.clear(); rate_ = 0;
    }
    void disarm() { armed_ = false; blocks_.clear(); pcm_.clear(); pcmT_.clear(); }
    bool armed() const { return armed_; }
    /** One block of the card's audio, arriving at `t` (monotonic s, the block's END). Interleaved int16, `ch` channels. */
    void push(double t, const int16_t* pcm, int frames, int ch, int rate) {
        if (!armed_ || frames <= 0 || ch <= 0) return;
        int pk = 0;
        for (int i = 0; i < frames * ch; ++i) { const int a = pcm[i] < 0 ? -(int)pcm[i] : (int)pcm[i]; if (a > pk) pk = a; }
        blocks_.push_back({ t, dbfs(pk) });
        while (!blocks_.empty() && t - blocks_.front().t > maxSecs_) blocks_.pop_front();
        if (!keepPcm_) return;
        if (rate_ != rate) { pcm_.clear(); pcmT_.clear(); rate_ = rate; }
        const double t0 = t - (double)frames / rate;
        for (int i = 0; i < frames; ++i) {
            float v = 0;
            for (int c = 0; c < ch; ++c) v += pcm[i * ch + c];
            pcm_.push_back(v / (32768.0f * ch));
        }
        pcmT_.push_back({ t0, frames });
        const size_t cap = (size_t)(maxSecs_ * rate_);
        while (pcm_.size() > cap && !pcmT_.empty()) {
            const size_t n = std::min<size_t>((size_t)pcmT_.front().second, pcm_.size());
            pcm_.erase(pcm_.begin(), pcm_.begin() + (long)n);
            pcmT_.pop_front();
        }
    }
    /** The loudest block that ENDED after `t0` (dBFS); −140 if none. */
    float peakSince(double t0) const {
        float pk = -140.0f;
        for (const auto& b : blocks_) if (b.t > t0) pk = std::max(pk, b.peakDbfs);
        return pk;
    }
    /** Seconds of audio that ended after `t0` (by the block clock). */
    double secsSince(double t0) const {
        if (blocks_.empty()) return 0;
        double first = -1;
        for (const auto& b : blocks_) if (b.t > t0) { first = b.t; break; }
        return first < 0 ? 0 : blocks_.back().t - std::max(t0, first - 0.02);
    }
    /** The programme (mono) that STARTED at or after `t0`; `rate` filled. Empty unless armed with keepPcm. */
    std::vector<float> pcmSince(double t0, int& rate) const {
        rate = rate_;
        std::vector<float> out;
        size_t at = 0;
        for (const auto& seg : pcmT_) {
            if (seg.first >= t0) out.insert(out.end(), pcm_.begin() + (long)at, pcm_.begin() + (long)(at + (size_t)seg.second));
            at += (size_t)seg.second;
        }
        return out;
    }
    /** ★ The programme of the blocks that STARTED in [t0, t1) — one stretch the scan listened to (the DX Log's hop:
     *  strong and candidate alternating on one clock). `start` = the first block's start time (the stretch's own clock). */
    std::vector<float> pcmBetween(double t0, double t1, int& rate, double& start) const {
        rate = rate_; start = -1;
        std::vector<float> out;
        size_t at = 0;
        for (const auto& seg : pcmT_) {
            if (seg.first >= t0 && seg.first < t1) {
                if (start < 0) start = seg.first;
                out.insert(out.end(), pcm_.begin() + (long)at, pcm_.begin() + (long)(at + (size_t)seg.second));
            }
            at += (size_t)seg.second;
        }
        return out;
    }
    const std::deque<Block>& blocks() const { return blocks_; }

private:
    bool armed_ = false, keepPcm_ = false;
    double maxSecs_ = 8.0;
    int rate_ = 0;
    std::deque<Block> blocks_;
    std::deque<float> pcm_;
    std::deque<std::pair<double, int>> pcmT_;   // each pushed block: its start time, its frames
};

}  // namespace tefdwell
