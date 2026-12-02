// decoders/fsk_rx.h — the one FSK decoder the hosts, RTTY AUTO, the RTTY skimmer and the balloon bank construct:
// RTTY (ITA2 / ASCII, decoders/rtty_rx.h) or NAVTEX (SITOR-B / CCIR 476, decoders/navtex_rx.h), chosen by the
// encoding. A thin dispatcher: the receivers do the work. Written for VibeSDR (clean room, docs/v12/CLEAN-FSK.md).
#pragma once
#include "navtex_rx.h"
#include "rtty_rx.h"
#include <cmath>
#include <memory>
#include <string>

namespace vibe {

class FskDecoder {
public:
    /** framing: "5N1.5", "5N1", "7E1", "8N2" … (data bits, parity N/E/O/M/S, stop bits); anything unreadable is
     *  5N1.5. encoding: "ITA2", "ASCII" or "CCIR476" (NAVTEX; framing ignored). Non-finite numbers take defaults. */
    FskDecoder(int sampleRate, double centerFreq, double shiftHz, double baudRate, const std::string& framing,
               const std::string& encoding, bool inverted, const NavtexOptions* nav = nullptr) {
        const int fs = sampleRate > 0 ? sampleRate : 48000;
        if (encoding == "CCIR476") {
            nav_.reset(new NavtexRx(fs, std::isfinite(centerFreq) ? centerFreq : 500.0, std::isfinite(shiftHz) ? shiftHz : 170.0,
                                    std::isfinite(baudRate) && baudRate > 0 ? baudRate : 100.0, inverted, nav ? *nav : NavtexOptions()));
            nav_->onChar = [this](char32_t c) { if (onChar) onChar(c); };
            nav_->onState = [this](int s) { if (onState) onState(s); };
            return;
        }
        RttyConfig c;
        c.fs = fs;
        c.centre = std::isfinite(centerFreq) ? centerFreq : 1000.0;
        c.shift = std::isfinite(shiftHz) && shiftHz > 0 ? shiftHz : 170.0;
        c.baud = std::isfinite(baudRate) && baudRate > 0 ? baudRate : 45.45;
        int bits; char par; double stop;
        if (fsk::parseFraming(framing, bits, par, stop)) { c.bits = bits; c.parity = par; c.stop = stop; }
        c.ascii = encoding == "ASCII";
        if (c.ascii && c.bits < 7) c.bits = 7;
        if (!c.ascii) { c.bits = 5; c.parity = 'N'; }   // ITA2 is five units, no parity
        c.inverted = inverted;
        rtty_.reset(new RttyRx(c));
        rtty_->onChar = [this](char32_t ch) { if (onChar) onChar(ch); };
        rtty_->onState = [this](int s) { if (onState) onState(s); };
        rtty_->onData = [this](uint8_t v) { if (onData) onData(v); };
    }
    void process(const int16_t* s, int n) { if (nav_) nav_->process(s, n); else rtty_->process(s, n); }
    /** Analytic (complex) audio — the decoder tap; `scale` brings it to int16 units. */
    void processIq(const fsk::cf32* z, int n, float scale) { if (nav_) nav_->processIq(z, n, scale); else rtty_->processIq(z, n, scale); }

    std::function<void(char32_t)> onChar;
    std::function<void(int)>      onState;
    std::function<void(uint8_t)>  onData;

    NavtexRx* navtex() { return nav_.get(); }
    const NavtexRx* navtex() const { return nav_.get(); }
    RttyRx* rtty() { return rtty_.get(); }

    unsigned long resyncs() const { return nav_ ? nav_->resyncs() : rtty_->resyncs(); }
    unsigned long framingErrors() const { return nav_ ? 0 : rtty_->framingErrors(); }
    unsigned long goodFrames() const { return nav_ ? 0 : rtty_->goodFrames(); }
    double audioLevel() const { return nav_ ? nav_->audioLevel() : rtty_->audioLevel(); }
    double audioThreshold() const { return nav_ ? nav_->audioThreshold() : rtty_->audioThreshold(); }
    int stateNow() const { return nav_ ? nav_->stateNow() : std::max(0, rtty_->stateNow()); }
    void setUsos(bool on) { if (rtty_) rtty_->setUsos(on); }
    void setAfc(bool on) { if (rtty_) rtty_->setAfc(on); }
    void setRefine(bool on) { if (rtty_) rtty_->setRefine(on); }
    double afcOffsetHz() const { return nav_ ? nav_->afcOffsetHz() : rtty_->afcOffsetHz(); }
    double centreHz() const { return rtty_ ? rtty_->centreHz() : 0.0; }
    void retune(double c) { if (rtty_) rtty_->retune(c); }

private:
    std::unique_ptr<NavtexRx> nav_;
    std::unique_ptr<RttyRx> rtty_;
};

} // namespace vibe
