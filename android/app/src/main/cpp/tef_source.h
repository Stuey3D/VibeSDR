// tef_source.h — a TEF6686 receiver (PE5PVB TEF6686_ESP32 firmware or a fork, e.g. "Megatron") as a VibeServer radio.
//
// ★★★ THE ICOM'S SHAPE, WITHOUT A SCOPE. Like an Icom it gives DEMODULATED AUDIO (its line-out into a sound card, read
//     by icom_audio's raw-ALSA capture) and a serial control link; there is ONE physical receiver, so ONE shared dial.
//     Unlike an Icom it has no scope: no waterfall at all — the page draws a tuning dial instead (hwinfo radio.tuner).
//  ★ Control is XDR over the ESP32's USB serial (tef_xdr.h). The transport is the Icom's tty (icom_transport.cpp),
//    which releases DTR and RTS as its first syscall and never raises them — without that the ESP32 resets or stays
//    silent.
//  ★ RDS arrives as whole groups (P + R lines); the shim feeds them, re-encoded, through its own RdsDecoder.
//  ★ The mode follows the band (FM 64–108 MHz, AM 144 kHz – 27 MHz). There is no airband over XDR.
#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include "icom_audio.h"
#include "tef_xdr.h"

namespace icom { class CivTransport; }

namespace tef {

struct TefConfig {
    std::string port = "/dev/ttyUSB0";   ///< the ESP32's serial device (CH340: /dev/ttyUSB*)
    std::string audio = "auto";          ///< icom::makeAudio spec: "alsa:hw:2,0", "tone", "none" …
    int baud = 115200;
    long startKhz = 0;                   ///< tune here once the link is up (0 = leave the receiver where it is)
    int deemphUs = 50;                   ///< 50 (Europe) | 75 (Americas) | 0 (off)
    int agc = -1;                        ///< RF AGC threshold A0..A3, the owner's; sent with the de-emphasis on every hello
    std::string input, mixer;            ///< the sound card's input selector item + saved levels, set before capture
    int closeFd = -1;                    ///< ★★ Android: the UsbManager descriptor behind "serialfd:<n>", closed by close()
};

struct TefState {
    bool linkUp = false;
    long khz = 0;              ///< the receiver's frequency
    bool fm = true;            ///< FM (M0) or AM (M1)
    double level = -99.0;      ///< signal, dBf (the S line's first field)
    bool stereo = false;       ///< the 19 kHz pilot is locked
    bool forcedMono = false;   ///< B1
    int wam = -1, usn = -1;    ///< multipath / ultrasonic noise % (AM: co-channel / noise)
    int bwKhz = -1;            ///< the IF bandwidth in use NOW, kHz (auto moves it)
    int bwSet = 0;             ///< the bandwidth CHOSEN, Hz: 0 = auto (FM), else an FM or AM filter
    bool eq = false, ims = false;
    int deemphUs = 50;
    int agc = 0;               ///< A0..A3
    int antenna = 0;
    uint16_t pi = 0;
    int piDoubt = -1;          ///< -1 = no PI since the last tune
    uint64_t groups = 0, groupsBad = 0;   ///< R lines since the last tune, and those with an uncorrectable block
};

class TefSource {
public:
    enum : unsigned { kFreq = 1, kMode = 2, kSignal = 4, kCtl = 8, kLink = 16, kPi = 32 };
    using StateFn = std::function<void(unsigned what)>;
    /** One RDS group: block A (the last P), B, C, D, and whether every block is believable. On the serial thread. */
    using GroupFn = std::function<void(uint16_t a, uint16_t b, uint16_t c, uint16_t d, unsigned badMask)>;   // bit 0 = A … 3 = D

    TefSource();
    ~TefSource();
    void setStateSink(StateFn f) { onState_ = std::move(f); }
    void setGroupSink(GroupFn f) { onGroup_ = std::move(f); }
    void setPcmSink(icom::PcmFn f) { onPcm_ = std::move(f); }

    /** Starts the serial thread and the audio. A receiver that is not answering yet is NOT a failure — the thread
     *  keeps trying every 3 s and linkProblem() says why. False only for a bad configuration (e.g. the audio spec). */
    bool open(const TefConfig& c, std::string& err);
    void close();

    TefState state() const;
    std::string linkProblem() const;
    std::string audioDescription() const;
    std::string audioProblem() const;
    const TefConfig& config() const { return cfg_; }

    // ── controls: each sends one XDR command; the receiver's echo updates state() ──
    bool tune(long khz, std::string& why);
    bool setFm(bool fm, std::string& why);                   ///< M0 / M1: that band's last frequency
    bool setBandwidth(int hz, std::string& why);             ///< 0 = auto (FM only)
    bool setEqIms(bool eq, bool ims, std::string& why);
    bool setDeemph(int us, std::string& why);
    bool setAgc(int idx, std::string& why);
    bool setMono(bool mono, std::string& why);
    bool setAntenna(int a, std::string& why);
    /** ★★ b103 (Stuart 12-07): change WHAT FEEDS the running audio path — a new sound input, live. The listeners' encoder
     *  never closes; it just hears the new card. Sets the card's input selector + levels first, as open() does. */
    bool switchAudio(const std::string& spec, const std::string& input, const std::string& mixer, std::string& why);
    /** ★★ 12-10 the owner's levels after the AUTO SETUP moved the capture volume (or the manual slider did): what the next
     *  switchAudio / restart puts back. The card itself is set by the caller (tef_onboard.h mixerSet). */
    void setMixer(const std::string& mixer) { std::lock_guard<std::mutex> lk(amtx_); cfg_.mixer = mixer; }
    std::string mixer() const { std::lock_guard<std::mutex> lk(amtx_); return cfg_.mixer; }

private:
    TefConfig cfg_;
    StateFn onState_;
    GroupFn onGroup_;
    icom::PcmFn onPcm_;
    mutable std::mutex mtx_;      // state_, problem_
    TefState state_;
    std::string problem_ = "connecting to the receiver";
    std::mutex wmtx_;             // the transport, for writes
    std::unique_ptr<icom::CivTransport> tr_;
    std::unique_ptr<icom::AudioCapture> audio_;
    mutable std::mutex amtx_;     // audio_ while switchAudio replaces it
    std::string audioErr_;
    std::atomic<bool> run_{false};
    std::thread th_;
    uint16_t lastPi_ = 0;
    int lastPiDoubt_ = 9;

    void loop();
    bool send(const std::string& cmd, std::string& why);
    void handle(const Line& L, unsigned& what);
    void notify(unsigned what) { if (what && onState_) onState_(what); }
    void setProblem(const std::string& p);
    void startAudio();
};

}  // namespace tef
