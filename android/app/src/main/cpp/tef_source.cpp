// tef_source.cpp — see tef_source.h.
#include "tef_source.h"
#include "icom_transport.h"
#include "tef_onboard.h"
#include <algorithm>
#include "vibe_thread.h"
#include <chrono>
#include <cstdio>
#include <cstring>
#include <unistd.h>

#define TLOG(...) do { std::fprintf(stderr, "[VibeTef] "); std::fprintf(stderr, __VA_ARGS__); std::fprintf(stderr, "\n"); } while (0)

namespace tef {

static double monoSecs() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

TefSource::TefSource() = default;
TefSource::~TefSource() { close(); }

bool TefSource::open(const TefConfig& c, std::string& err) {
    cfg_ = c;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        state_ = TefState{};
        state_.deemphUs = c.deemphUs;
        if (c.startKhz > 0) { state_.khz = c.startKhz; state_.fm = khzIsFm(c.startKhz); }
    }
    // ★ The audio is the sound card's, not the serial link's: it runs (and is checked) on its own.
    if (cfg_.audio != "none") {
        tefonboard::prepareCapture(cfg_.audio, cfg_.input, cfg_.mixer);   // ★★ the owner's input + levels, every start
        std::string e;
        audio_ = icom::makeAudio(cfg_.audio, "", e);
        if (!audio_) { err = "the TEF's audio: " + e; return false; }
    }
    startAudio();
    run_.store(true);
    th_ = std::thread([this] { loop(); });
    return true;
}

void TefSource::startAudio() {
    if (!audio_) return;
    std::string e;
    if (!audio_->start([this](const int16_t* pcm, int frames, int ch, int rate) { if (onPcm_) onPcm_(pcm, frames, ch, rate); }, e)) {
        // ★★★ 103-2 logged only when the reason CHANGES — a card that stays away is retried quietly (an SD card's writes)
        if (e != audioErr_) TLOG("audio did not start: %s (retrying quietly, up to every 60 s)", e.c_str());
        audioErr_ = e;
    } else {
        audioErr_.clear();
        TLOG("audio: %s", audio_->describe().c_str());
    }
}

void TefSource::close() {
    if (!run_.exchange(false) && !th_.joinable()) {
        { std::lock_guard<std::mutex> lk(amtx_); if (audio_) audio_->stop(); }
        if (cfg_.closeFd >= 0) { ::close(cfg_.closeFd); cfg_.closeFd = -1; }   // ★ open() never got as far as the thread
        return;
    }
    if (th_.joinable()) th_.join();
    {
        std::lock_guard<std::mutex> lk(wmtx_);
        if (tr_) { tr_->write((const uint8_t*)"X\n", 2); tr_->drain(200); tr_->close(); tr_.reset(); }
    }
    { std::lock_guard<std::mutex> lk(amtx_); if (audio_) audio_->stop(); }
    // ★★ Android's borrowed descriptor ("serialfd:") — the transport above never closes it (it reconnects on it)
    if (cfg_.closeFd >= 0) { ::close(cfg_.closeFd); cfg_.closeFd = -1; }
}

TefState TefSource::state() const { std::lock_guard<std::mutex> lk(mtx_); return state_; }
std::string TefSource::linkProblem() const { std::lock_guard<std::mutex> lk(mtx_); return problem_; }
std::string TefSource::audioDescription() const { std::lock_guard<std::mutex> lk(amtx_); return audio_ ? audio_->describe() : std::string("none"); }

bool TefSource::switchAudio(const std::string& spec, const std::string& input, const std::string& mixer, std::string& why) {
    std::lock_guard<std::mutex> lk(amtx_);
    if (audio_) { audio_->stop(); audio_.reset(); }
    cfg_.audio = spec.empty() ? std::string("auto") : spec;
    cfg_.input = input; cfg_.mixer = mixer;
    if (cfg_.audio == "none") { audioErr_.clear(); TLOG("audio switched off"); return true; }
    tefonboard::prepareCapture(cfg_.audio, cfg_.input, cfg_.mixer);
    std::string e;
    audio_ = icom::makeAudio(cfg_.audio, "", e);
    if (!audio_) { audioErr_ = why = e; TLOG("audio switch to %s failed: %s", cfg_.audio.c_str(), e.c_str()); return false; }
    if (!audio_->start([this](const int16_t* pcm, int frames, int ch, int rate) { if (onPcm_) onPcm_(pcm, frames, ch, rate); }, e)) {
        audioErr_ = why = e; TLOG("audio switch to %s did not start: %s", cfg_.audio.c_str(), e.c_str()); return false;
    }
    audioErr_.clear();
    TLOG("audio switched live to %s", audio_->describe().c_str());
    return true;
}
std::string TefSource::audioProblem() const {
    std::lock_guard<std::mutex> lk(amtx_);
    if (!audio_) return cfg_.audio == "none" ? "" : "no audio source";
    if (audio_->lost()) return "the audio device went away";
    return audioErr_.empty() ? audio_->problem() : audioErr_;
}
void TefSource::setProblem(const std::string& p) { std::lock_guard<std::mutex> lk(mtx_); problem_ = p; }

bool TefSource::send(const std::string& cmd, std::string& why) {
    if (cmd.empty()) { why = "this receiver has no such setting"; return false; }
    std::lock_guard<std::mutex> lk(wmtx_);
    if (!tr_ || !state().linkUp) { why = "the TEF receiver is not answering"; return false; }
    if (!tr_->write((const uint8_t*)cmd.data(), (int)cmd.size())) { why = "the TEF's serial port refused the write"; return false; }
    return true;
}

bool TefSource::tune(long khz, std::string& why) {
    if (!khzTunable(khz)) { why = "the TEF receives 144 kHz – 27 MHz (AM) and 64 – 108 MHz (FM)"; return false; }
    if (!send(cmdTune(khz), why)) return false;
    // ★ Optimistic: the echo confirms (and corrects) it within a few ms; the dial must not snap back meanwhile.
    { std::lock_guard<std::mutex> lk(mtx_); state_.khz = khz; state_.fm = khzIsFm(khz); state_.piDoubt = -1; state_.pi = 0;
      state_.groups = state_.groupsBad = 0; }
    lastPi_ = 0; lastPiDoubt_ = 9;
    // ★ The echo will carry the same frequency, so handle() sees no change: the change is announced HERE, or the RDS of
    //   the station just left would stay on the page (and in a scan's dwell) until the new one overwrote it.
    notify(kFreq | kPi);
    return true;
}
bool TefSource::setFm(bool fm, std::string& why) { return send(cmdMode(fm), why); }
bool TefSource::setBandwidth(int hz, std::string& why) {
    const bool fm = state().fm;
    if (!send(cmdBandwidth(fm, hz), why)) return false;
    { std::lock_guard<std::mutex> lk(mtx_); state_.bwSet = hz; }
    notify(kCtl);
    return true;
}
bool TefSource::setEqIms(bool eq, bool ims, std::string& why) { return send(cmdEqIms(eq, ims), why); }
bool TefSource::setDeemph(int us, std::string& why) {
    if (us != 50 && us != 75 && us != 0) { why = "de-emphasis is 50 µs, 75 µs or off"; return false; }
    return send(cmdDeemph(us), why);
}
bool TefSource::setAgc(int idx, std::string& why) {
    if (idx < 0 || idx > 3) { why = "AGC is 0–3"; return false; }
    if (!send(cmdAgc(idx), why)) return false;
    { std::lock_guard<std::mutex> lk(wmtx_); cfg_.agc = idx < 0 ? 0 : idx > 3 ? 3 : idx; }   // ★ what a reconnect re-sends
    return true;
}
bool TefSource::setMono(bool mono, std::string& why) { return send(cmdMono(mono), why); }
bool TefSource::setAntenna(int a, std::string& why) {
    if (a != 0 && a != 1) { why = "antenna input 1 or 2"; return false; }
    return send(cmdAntenna(a), why);
}

void TefSource::handle(const Line& L, unsigned& what) {
    std::lock_guard<std::mutex> lk(mtx_);
    TefState& s = state_;
    switch (L.kind) {
    case Kind::Freq:
        if (L.value != s.khz) { s.khz = L.value; s.pi = 0; s.piDoubt = -1; s.groups = s.groupsBad = 0; what |= kFreq | kPi; }
        if (khzIsFm(L.value) != s.fm) { s.fm = khzIsFm(L.value); what |= kMode; }
        break;
    case Kind::Mode: {
        const bool fm = L.value == 0;
        if (fm != s.fm) { s.fm = fm; what |= kMode; }
        break;
    }
    case Kind::Signal: {
        s.level = L.level; s.wam = L.wam; s.usn = L.usn;
        if (L.bwKhz != s.bwKhz) { s.bwKhz = L.bwKhz; what |= kCtl; }
        const bool st = s.fm && L.stereo;
        if (st != s.stereo || L.forcedMono != s.forcedMono) { s.stereo = st; s.forcedMono = L.forcedMono; what |= kCtl; }
        what |= kSignal;
        break;
    }
    case Kind::Pi:
        if (L.pi != s.pi || L.piDoubt != s.piDoubt) what |= kPi;
        s.pi = L.pi; s.piDoubt = L.piDoubt;
        break;
    case Kind::Rds:
        s.groups++;
        if (L.errB >= 3 || L.errC >= 3 || L.errD >= 3) s.groupsBad++;
        break;
    case Kind::EqIms: if (L.eq != s.eq || L.ims != s.ims) { s.eq = L.eq; s.ims = L.ims; what |= kCtl; } break;
    case Kind::Bw: {
        // In AM the firmware never echoes W; on FM it does (doBW prints W<hz>, then the command echoes W<arg>).
        const int hz = (int)L.value;
        if (s.fm && hz != s.bwSet) { s.bwSet = hz; what |= kCtl; }
        break;
    }
    case Kind::Deemph: { const int us = L.value == 1 ? 75 : L.value == 2 ? 0 : 50; if (us != s.deemphUs) { s.deemphUs = us; what |= kCtl; } break; }
    case Kind::Agc: if (L.value != s.agc) { s.agc = (int)L.value; what |= kCtl; } break;
    case Kind::Mono: { const bool m = L.value == 1; if (m != s.forcedMono) { s.forcedMono = m; what |= kCtl; } break; }
    case Kind::Antenna: if (L.value != s.antenna) { s.antenna = (int)L.value; what |= kCtl; } break;
    default: break;
    }
}

void TefSource::loop() {
    vibeThreadName("vibe-tef-xdr");
    std::string buf;
    uint8_t rb[512];
    double lastRx = 0, lastHello = 0, lastOpenTry = -10, lastAudioTry = monoSecs();
    double audioBackoff = 5.0;   // ★★★ 103-2 the sound card's retry interval (see below)
    bool helloOk = false;
    while (run_.load()) {
        const double now = monoSecs();
        // ── the audio: a sound card that went away is restarted every 5 s ──
        // ★★★ 103-2 (Stuart 12-07: "we had issues like this in the past with other sdr's") — retried when it went away OR
        //     never started (a sound server holding it, plugged in late), backing off 5 → 10 → 20 → 40 → 60 s while it stays
        //     away, back to 5 s once it runs. A low-end server must never spend its life restarting a missing card.
        if (audio_ && (audio_->lost() || !audioErr_.empty()) && now - lastAudioTry > audioBackoff) {
            lastAudioTry = now; audio_->stop(); startAudio();
            audioBackoff = audioErr_.empty() ? 5.0 : std::min(60.0, audioBackoff * 2.0);
        }
        // ── open the serial port ──
        bool haveTr;
        { std::lock_guard<std::mutex> lk(wmtx_); haveTr = (bool)tr_; }
        if (!haveTr) {
            if (now - lastOpenTry < 3.0) { std::this_thread::sleep_for(std::chrono::milliseconds(100)); continue; }
            lastOpenTry = now;
            std::string err;
            auto t = icom::makeTransport(cfg_.port, cfg_.baud, true, err);
            if (t && !t->open(err)) t.reset();
            if (!t) { setProblem("the TEF's serial port: " + err); continue; }
            { std::lock_guard<std::mutex> lk(wmtx_); tr_ = std::move(t); }
            TLOG("serial %s open (DTR/RTS released) — saying hello", cfg_.port.c_str());
            setProblem("the TEF receiver is not answering on " + cfg_.port + "." + tefonboard::kTefOtherProgram);   // ★★★ 103-2
            helloOk = false; lastHello = 0; lastRx = now; buf.clear();
        }
        // ── hello until it answers OK ──
        if (!helloOk && now - lastHello > 2.0) {
            lastHello = now;
            std::lock_guard<std::mutex> lk(wmtx_);
            if (tr_) tr_->write((const uint8_t*)"x\n", 2);
        }
        int n;
        { std::lock_guard<std::mutex> lk(wmtx_); n = tr_ ? tr_->read(rb, sizeof rb, 0) : -1; }
        if (n == 0) {
            // ★ Wait outside the write lock, so a listener's tune never queues behind a read.
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        if (n < 0 || (helloOk && now - lastRx > 4.0)) {
            TLOG("%s", n < 0 ? "serial port gone — reopening" : "no signal lines for 4 s — reopening the link");
            { std::lock_guard<std::mutex> lk(wmtx_); if (tr_) { tr_->close(); tr_.reset(); } }
            { std::lock_guard<std::mutex> lk(mtx_); state_.linkUp = false; problem_ = "the TEF receiver stopped answering"; }
            notify(kLink);
            helloOk = false;
            continue;
        }
        if (n > 0) { lastRx = now; buf.append((const char*)rb, (size_t)n); }
        size_t nl;
        while ((nl = buf.find('\n')) != std::string::npos) {
            std::string line = buf.substr(0, nl);
            buf.erase(0, nl + 1);
            Line L;
            if (!parseLine(line, L)) continue;
            unsigned what = 0;
            if (L.kind == Kind::Ok && !helloOk) {
                helloOk = true;
                long want = 0;
                {
                    std::lock_guard<std::mutex> lk(mtx_);
                    state_.linkUp = true; problem_.clear();
                    want = state_.khz;   // ★ the start frequency, or where the dial was before the link dropped
                }
                TLOG("receiver answered OK on %s", cfg_.port.c_str());
                std::string why;
                // ★ fm-dx-webserver's start: squelch open; then the owner's de-emphasis and start frequency.
                { std::lock_guard<std::mutex> lk(wmtx_);
                  std::string init = cmdSquelchOpen() + cmdDeemph(cfg_.deemphUs);
                  if (cfg_.agc >= 0 && cfg_.agc <= 3) init += cmdAgc(cfg_.agc);   // ★ the owner's RF AGC, every (re)connect
                  if (tr_) tr_->write((const uint8_t*)init.data(), (int)init.size()); }
                // ★ "x" puts the firmware on FM at its last FM frequency: put the dial back where it was (AM too).
                if (want > 0) tune(want, why);
                what |= kLink;
            } else if (L.kind == Kind::Pi) {
                lastPi_ = L.pi; lastPiDoubt_ = L.piDoubt;
                handle(L, what);
            } else if (L.kind == Kind::Rds) {
                handle(L, what);
                if (onGroup_) onGroup_(lastPi_, L.b, L.c, L.d, groupBadMask(L, lastPiDoubt_, lastPi_ != 0));
            } else {
                handle(L, what);
            }
            notify(what);
        }
        if (buf.size() > 4096) buf.clear();   // ★ never a line that long: the port is not speaking XDR
    }
}

}  // namespace tef
