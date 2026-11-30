// vibe_cw_run.h — one CW run inside a decoder host (vibe_decoder_host.h): a LISTENER's CW decoder on their audio, or a
// SKIMMER on a complex IQ segment. Both are the same engine (decoders/cw_skimmer.h); this is what turns it into what the
// clients are sent — the text of one signal, the list of signals, and spots.
//
// ★★ What a listener sees (Stuart's "readable" rule): the PRIMARY signal's text in the decoder box, as RTTY's is; and a
//    list of every signal the engine is decoding — frequency, callsign when one has been spotted, speed, SNR, quality,
//    last heard and its recent text — the skimmer view. On a listener's audio the list is their passband (one carrier on
//    CW, a few on a wide USB filter); on a skimmer it is the whole segment.
//
// Wire (all on the decoder socket, beside RTTY's frames — see web/client/src/decoders.ts):
//   0x01 | u64 BE ts | u32 BE len | UTF-8     the primary signal's text (listener only), as RTTY's text frame
//   0x03 | u8 state                           0 nothing heard · 1 carriers, none decoding yet · 3 decoding
//   {"type":"cw_signals","data":{...}}        the list, at most once a second and only when it changed
//   {"type":"cw_spot","data":{...}}           a callsign heard identifying itself (twice) — as FT8's digital_spot
//
// ★ Everything sent is built HERE from what the engine decoded, and decoded text comes off the air: it is whitelisted to
//   printable ASCII before it goes anywhere near JSON (the RDS lesson: "sandbox everything").
#pragma once
#include "decoders/cw_skimmer.h"
#include "vibe_callsign_country.h"
#include "vibe_skim_text_msgs.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace vibe {

class CwRun {
public:
    using cf32 = std::complex<float>;
    struct Out {
        std::function<void(const std::string&)> text;       ///< the primary signal's text (0x01)
        std::function<void(uint8_t)> state;                 ///< 0x03
        std::function<void(const std::string&)> json;       ///< a JSON text frame
        /** ★★ V12 11-30 a SKIMMER's signal's text as a message (vibe_skim_text_msgs.h): call, RF Hz, SNR dB, text */
        std::function<void(const std::string&, double, float, const std::string&)> message;
        /** A spot, with its RF frequency — for the gallery's summary (DecoderTap::spot). */
        std::function<void(const cw::Spot&, double rfHz)> spot;
        /** ★★★ b100 THE SKY PLOT (vibe_skyplot.h Feeder): once a second while the skimmer is AIMED on a satellite lock (a
         *  beacon pick) — the strongest signal in the window: its SNR (NaN = nothing heard) and the characters read off it
         *  this second. Null = not fed. */
        std::function<void(double snrDb, unsigned chars)> sky;
    };
    /** `skimmer`: IQ in (feedIq), else 48 kHz listener audio (feedAudio). `widthHz`: the skimmer's segment (clamped to
     *  what the IQ carries). `rfOfAudio`: a listener's audio Hz → RF Hz (their dial and mode); null = audio only. */
    CwRun(bool skimmer, double widthHz, std::function<double(double)> rfOfAudio, Out out)
        : skim_(skimmer), width_(widthHz), rfOf_(std::move(rfOfAudio)), out_(std::move(out)) {
        if (!skim_) {
            cw::Skimmer::Config c;
            c.rate = 12000; c.complexIn = false; c.loHz = 150; c.hiHz = 3600; c.maxSignals = 24;
            build(c);
        }
    }
    bool skimmer() const { return skim_; }

    /** ★ 48 kHz → 12 kHz by a box of four (CW audio is under 3 kHz, and the listener's own filter has already removed
     *  what would fold back — the same decimation FT8 takes). */
    void feedAudio(const float* x, int n) {
        if (skim_ || !sk_) return;
        buf_.clear(); buf_.reserve((size_t)n / 4 + 1);
        for (int i = 0; i < n; ++i) {
            acc_ += x[i];
            if (++dec_ >= 4) { buf_.push_back(acc_ * 0.25f); acc_ = 0; dec_ = 0; }
        }
        if (!buf_.empty()) sk_->feedReal(buf_.data(), (int)buf_.size());
        after();
    }
    /** A skimmer's IQ: `rate` Hz, centred on `centreRfHz`. A different rate rebuilds the engine (a radio rate change). */
    /** ★★ beta92 `aimRfHz` (> 0): a SATELLITE lock's corrected frequency (DecoderHost::setIqAim). The slice is cut on whole
     *  bins near it; the difference is mixed out here with a phase-continuous oscillator, so the segment is centred EXACTLY
     *  on the aim and moves with the Doppler — a beacon keeps one offset from the prediction all pass (no 146 Hz steps, no
     *  drift through the window). While aimed, a signal's RF is the aim + its offset (it rides with the pass), never pinned
     *  where it was first heard. An aim further than a quarter of the slice's rate from its centre is not used. */
    void feedIq(const cf32* x, int n, double rate, double centreRfHz, double aimRfHz = 0) {
        if (!skim_ || n <= 0 || !(rate > 0)) return;
        const bool aimed = aimRfHz > 0 && std::isfinite(aimRfHz) && std::fabs(aimRfHz - centreRfHz) < rate * 0.25;
        if (aimed) {
            const double d = aimRfHz - centreRfHz;
            if (mix_.size() < (size_t)n) mix_.resize((size_t)n);
            // ★ a phasor stepped by multiplication (cheap), its phase carried between blocks, renormalised every block
            const double w = -2.0 * 3.14159265358979323846 * d / rate;
            const std::complex<double> step(std::cos(w), std::sin(w));
            std::complex<double> ph = mixPh_;
            for (int i = 0; i < n; ++i) {
                mix_[(size_t)i] = cf32((float)(x[i].real() * ph.real() - x[i].imag() * ph.imag()),
                                       (float)(x[i].real() * ph.imag() + x[i].imag() * ph.real()));
                ph *= step;
            }
            mixPh_ = ph / std::abs(ph);
            x = mix_.data();
            centreRfHz = aimRfHz;
        }
        aimed_ = aimed;
        if (!sk_ || std::fabs(rate - rate_) > 0.5) {
            cw::Skimmer::Config c;
            c.rate = rate; c.complexIn = true;
            const double half = std::min(width_, rate * 0.94) / 2.0;   // ★ the slice's outer 3 % is its filter's roll-off
            c.loHz = -half; c.hiHz = half;
            c.maxSignals = std::max(32, std::min(240, (int)(2.0 * half / 300.0)));   // ★ a signal every 300 Hz at most
            rate_ = rate;
            cfg_ = c;
            build(c);
        } else if (centre_ != 0 && std::fabs(centreRfHz - centre_) > 0.5) {
        // ★★ THE SEGMENT MOVED (Stuart, 2026-11-11, R36S: "when I moved from 80-40m band some of the text from the 80m
        //    band CW contacts were then assigned to 40m frequencies"). The engine keeps signals by their OFFSET from the
        //    centre, and the RF was always centre_ + offset with TODAY's centre — so after a retune every signal heard
        //    before it was re-labelled at the new place. Now: a jump of half the segment or more (a band change, a
        //    different stretch of band) starts the engine afresh — empty list, sent at once; a smaller move (tap a row to
        //    tune to it) keeps the list, and each signal already known keeps the RF it was heard at (pinned_); only
        //    signals found after the move are placed against the new centre.
            if (std::fabs(centreRfHz - centre_) >= std::min(width_, rate * 0.94) / 2.0) { build(cfg_); lastListAt_ = 0; }
            else if (aimed) { pinned_.clear(); }   // ★ beta92 following a satellite: the signals ride with the window
            else {
                const auto now = sk_->signals(true);
                std::unordered_map<int, double> keep;   // ★ only signals still listed: the map cannot grow without end
                for (auto& sv : now) { const auto it = pinned_.find(sv.id); keep.emplace(sv.id, it != pinned_.end() ? it->second : centre_ + sv.offsetHz); }
                pinned_.swap(keep);
            }
        }
        centre_ = centreRfHz;
        sk_->feedIq(x, n);
        after();
    }
    /** Hz across the segment actually searched (the admin line). */
    double searchedHz() const { return sk_ ? sk_->binsSearched() * sk_->binHzActual() : 0.0; }
    int confirmed() const { return sk_ ? sk_->confirmed() : 0; }
    unsigned long spots() const { return spots_; }

private:
    void build(const cw::Skimmer::Config& c) {
        sk_.reset(new cw::Skimmer(c));
        sk_->onText = [this](int id, double off, const std::string& t) { onText(id, off, t); };
        sk_->onSpot = [this](const cw::Spot& s) { onSpot(s); };
        // ★★ b100 the busted rule judges by RF (decoders/cw_callbook.h): where this signal is — pinned if the segment moved
        sk_->rfOf = [this](int id, double off) { return rfOf(id, off); };
        primary_ = 0; primaryOff_ = 0; lastList_.clear();
        pinned_.clear();
    }
    double rf(double off) const {
        if (skim_) return centre_ + off;
        return rfOf_ ? rfOf_(off) : 0.0;
    }
    /** A listed signal's RF: the place it was heard if the segment has moved since (pinned_), else rf(). */
    double rfOf(int id, double off) const {
        const auto it = pinned_.find(id);
        return it != pinned_.end() ? it->second : rf(off);
    }
    static std::string clean(const std::string& in, size_t cap) {
        // ★ Printable ASCII only — the engine emits A–Z, 0–9, punctuation, spaces and <SK>-style prosigns.
        std::string o;
        for (char ch : in) {
            const unsigned char u = (unsigned char)ch;
            if (u >= 0x20 && u < 0x7f && u != '"' && u != '\\') o.push_back(ch);
        }
        if (o.size() > cap) o.erase(0, o.size() - cap);
        return o;
    }
    // ── the primary signal (a listener's decoder box) ──
    void onText(int id, double off, const std::string& t) {
        if (skim_) return;
        if (!primary_) { primary_ = id; primaryOff_ = off; }
        if (id != primary_) return;
        primaryOff_ = off;
        pend_ += t;
    }
    /** ★ Sticky: the box follows one signal; another takes it only when the first has gone, or is clearly (6 dB)
     *  stronger for two seconds — so two stations in a wide passband do not interleave mid-word. */
    void choosePrimary(const std::vector<cw::SignalView>& v) {
        const cw::SignalView* cur = nullptr; const cw::SignalView* best = nullptr;
        for (auto& s : v) {
            if (!s.active) continue;
            if (s.id == primary_) cur = &s;
            if (!best || s.snrDb > best->snrDb) best = &s;
        }
        const int64_t now = nowMs();
        if (!best) return;
        if (!cur) { switchTo(*best); return; }
        if (best->id != cur->id && best->snrDb > cur->snrDb + 6.0f) {
            if (!challenger_ || challenger_ != best->id) { challenger_ = best->id; challengeAt_ = now; }
            else if (now - challengeAt_ > 2000) switchTo(*best);
        } else challenger_ = 0;
    }
    void switchTo(const cw::SignalView& s) {
        if (primary_ == s.id) return;
        const bool had = primary_ != 0;
        primary_ = s.id; primaryOff_ = s.offsetHz; challenger_ = 0;
        // ★ A new signal starts on a new line, with the text it already decoded (it was decoding all along).
        pend_ += (had ? "\n" : "") + s.text;
    }
    void onSpot(const cw::Spot& s) {
        ++spots_;
        const double hz = rf(s.offsetHz);
        if (out_.spot) out_.spot(s, hz);
        char b[512];
        const std::string call = clean(s.call, 16), how = clean(s.how, 8), ctry = clean(callsign::country(s.call), 40);
        const int n = std::snprintf(b, sizeof b,
            "{\"type\":\"cw_spot\",\"data\":{\"callsign\":\"%s\",\"frequency\":%.0f,\"audio\":%.0f,\"wpm\":%.0f,\"wpmLo\":%d,\"wpmHi\":%d,\"snr\":%.0f,"
            "\"how\":\"%s\",\"country\":\"%s\",\"timestamp\":%lld}}",
            call.c_str(), hz, skim_ ? 0.0 : s.offsetHz, s.wpm, s.wpmLo, s.wpmHi, s.snrDb, how.c_str(), ctry.c_str(), (long long)s.utcMs);
        if (n > 0 && out_.json) out_.json(std::string(b, (size_t)std::min(n, (int)sizeof b - 1)));
    }
    static int64_t nowMs() {
        return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    }
    void after() {
        const int64_t now = nowMs();
        if (now - lastTick_ < 250) { flushText(); return; }
        lastTick_ = now;
        const auto v = sk_->signals(true);
        if (!skim_) choosePrimary(v);
        if (skim_ && out_.message) {   // ★★ V12 11-30 what each signal SENT, as messages (the AMATEUR map's MESSAGES)
            for (auto& sv : v) msgs_.see(sv.id, sv.active, sv.call, sv.text, rfOf(sv.id, sv.offsetHz), sv.snrDb, now, out_.message);
            msgs_.sweep(now, out_.message);
        }
        flushText();
        // ★ State: 3 while anything is decoding, 1 while carriers are being looked at, 0 otherwise.
        const int conf = sk_->confirmed();
        const uint8_t st = conf > 0 ? 3 : sk_->tracked() > 0 ? 1 : 0;
        if (st != state_) { state_ = st; if (out_.state) out_.state(st); }
        if (now - lastListAt_ >= 1000) { lastListAt_ = now; sendList(v); }
        if (skim_ && aimed_ && out_.sky && now - lastSkyAt_ >= 1000) {   // ★★★ b100
            lastSkyAt_ = now;
            const cw::SignalView* best = nullptr;
            for (auto& sv : v) if (sv.active && (!best || sv.snrDb > best->snrDb)) best = &sv;
            unsigned ch = 0;
            if (best) { if (best->id == skyId_ && best->chars >= skyChars_) ch = best->chars - skyChars_; skyId_ = best->id; skyChars_ = best->chars; }
            out_.sky(best ? double(best->snrDb) : NAN, ch);
        }
    }
    int64_t lastSkyAt_ = 0; int skyId_ = -1; unsigned skyChars_ = 0;   // ★★★ b100
    void flushText() {
        if (pend_.empty()) return;
        if (out_.text) out_.text(clean(pend_, 4096));
        pend_.clear();
    }
    void sendList(const std::vector<cw::SignalView>& v) {
        // ★ Active signals (strongest first), then the recently gone — at most 60 rows, each with its last 120 characters.
        std::string j = std::string("{\"type\":\"cw_signals\",\"data\":{\"skimmer\":") + (skim_ ? "true" : "false");
        char b[256];
        if (skim_) { std::snprintf(b, sizeof b, ",\"centre\":%.0f,\"width\":%.0f", centre_, searchedHz()); j += b; }
        // ★★ beta92 "aim": the segment is centred on a satellite lock's corrected frequency (each signal's hz − centre is
        //    its offset from the prediction — the SATELLITE box shows it)
        if (skim_ && aimed_) j += ",\"aim\":true";
        std::snprintf(b, sizeof b, ",\"primary\":%d,\"signals\":[", skim_ ? 0 : primary_); j += b;
        int n = 0;
        for (auto& s : v) {
            if (n >= 60) break;
            if (n) j += ',';
            ++n;
            // ★ wpmLo / wpmHi (V12, 2026-10-29): the speed as a range ("17–21 wpm"), equal when the fist is steady
            std::snprintf(b, sizeof b, "{\"id\":%d,\"hz\":%.0f,\"audio\":%.0f,\"wpm\":%.0f,\"wpmLo\":%d,\"wpmHi\":%d,\"snr\":%.0f,\"q\":\"%s\",\"active\":%s,\"last\":%lld,\"first\":%lld,",
                          s.id, rfOf(s.id, s.offsetHz), skim_ ? 0.0 : s.offsetHz, s.wpm, s.wpmLo, s.wpmHi, s.snrDb, cw::qualityWord(s.quality),
                          s.active ? "true" : "false", (long long)s.lastMs, (long long)s.firstMs);
            j += b;
            j += "\"call\":\"" + clean(s.call, 16) + "\",\"country\":\"" + clean(s.call.empty() ? std::string() : callsign::country(s.call), 40)
               + "\",\"text\":\"" + clean(s.text, 120) + "\"}";
        }
        j += "]}}";
        // ★ Only when something changed — an idle band sends nothing after its first empty list.
        if (j == lastList_) return;
        lastList_ = j;
        if (out_.json) out_.json(j);
    }

    bool skim_;
    double width_;
    std::function<double(double)> rfOf_;
    Out out_;
    std::unique_ptr<cw::Skimmer> sk_;
    std::vector<float> buf_;
    float acc_ = 0; int dec_ = 0;
    double rate_ = 0, centre_ = 0;
    cw::Skimmer::Config cfg_;
    std::unordered_map<int, double> pinned_;   // id → RF heard at, for signals found before a small move
    std::vector<cf32> mix_;                    // ★ beta92 the aimed block (feedIq's mix)
    std::complex<double> mixPh_{1.0, 0.0};
    bool aimed_ = false;
    int primary_ = 0, challenger_ = 0; double primaryOff_ = 0; int64_t challengeAt_ = 0;
    std::string pend_, lastList_;
    SkimTextMsgs msgs_;   // ★★ V12 11-30
    int64_t lastTick_ = 0, lastListAt_ = 0;
    uint8_t state_ = 255;
    unsigned long spots_ = 0;
};

} // namespace vibe
