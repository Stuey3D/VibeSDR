// vibe_agc_experimental_impl.inc — ★★ b101 EXPERIMENTAL, OFF BY DEFAULT: the shim's half of vibe_agc_experimental.h.
//
// ★★★ INCLUDED INSIDE `struct LocalSdrShim::Impl` (local_sdr_shim.cpp, after avTick) so it can reach the modes' own state
//     without a line of theirs changing. Stuart's hard rule (12-03): the experiments stay SEPARATE from the known-good
//     VibeAGC and DAB code. The existing functions each gained ONE guarded call and nothing else:
//        aisTick / avTick              if (expAisGain|expVdl2Gain(t, cur)) return;   (ADS-B: removed 12-03 — see expAisGain)
//        overloadTick (DAB, tight IF)  if (p->expDabGain(target)) return;
//        overloadTick (VibeAGC)        if (p->expListenGain(target)) return;
//        applyAutoIf (DAB)             if (expDabIf()) return;
//     Every one of those returns false at once while the owner's switches are off (they are off by default), so the code
//     after it runs exactly as before. scripts/test-agc-experimental-guard.mjs holds the shim's diff to those lines.
//
// ★★ THE SWITCHES (config agcStyle / agcBurstListen / dabTightIf; Setup › the radio's hardware, EXPERIMENTAL; the EXP AGC
//    buttons on the ADS-B / VDL2 maps and the DAB panel, owner only). All LIVE: the next 2 s tick follows them.
//      expBurst_   agcStyle "burst": AIS and VDL2 on an RTL use BurstLoop instead of their own rule (not ADS-B, 12-03)
//      expListen_  + airband (118–137 MHz) and broadcast FM (87.5–108) listening use it instead of VibeAGC
//      expDabTight_ DAB's tuner IF filter at kDabTightIfHz instead of 2.048 MHz (RTL only)
//    Never DAB's gain, never ISM, never an SDRplay / Airspy / HF+ / HackRF / USRP / RX888 / Icom.
//
// ★ LOGGING for the A/B (scripts/ab-rtl-agc.sh): every step with its reason ("[AGC-EXP] …"), and once a minute per mode
//   one "[AGC-AB] key=value …" line in BOTH settings, so off and on can be tabulated side by side.

static inline std::atomic<bool> expBurst_{false};
static inline std::atomic<bool> expListen_{false};
static inline std::atomic<bool> expDabTight_{false};

/** 0 none · 1 ADS-B · 2 AIS · 3 VDL2 · 4 listening — which mode BurstLoop is steering now. Atomic: the modes' ticks run on
 *  the DSP thread, listening's on the hotplug thread (they never steer at once — listening stands down in a whole-radio mode —
 *  but each reads the other's flag). */
std::atomic<int> expActive_{0};
std::atomic<int> expIdx_{-1};           ///< the rung BurstLoop last set (a mode's index moved by anyone else = begin again)
const char* expListenMode_ = nullptr;   ///< airband / fm — a band change begins again
std::vector<int> expGains_;             ///< listening: the radio's list, read once per begin
vibeexpagc::BurstLoop expLoop_;

/** An RTL-SDR (USB or rtl_tcp with gain) — the only radio these experiments are for (AGENTS.md: one radio's control). */
bool expRtl() const {
    if (useSpy() || useSdrplay() || useAirspyHf() || useHackRf() || useAirspy() || useUsrp() || useRx888() || useIcom()) return false;
    return dev != nullptr || (useTcp() && tcpHasGain());
}
static const char* expModeName(int m) {
    return m == 1 ? "adsb" : m == 2 ? "ais" : m == 3 ? "vdl2" : m == 4 ? "listen" : "";
}

/** One whole-radio burst mode's tick — AIS and VDL2 share it. Called BEFORE the mode's "a listener set the gain" check, so
 *  the experiment's own writes can never trip it (Stuart 12-03, the Pi 500: "[ADS-B] gain 49.6 dB set by a listener —
 *  automatic gain paused" after the second burst:1 — the mode's check saw OUR gain as a person's). `idx`/`set` are the mode's
 *  own fields, `manual` its "a listener has it" flag. A listener's own gain (anything we did not write) and AUTO afterwards
 *  stay the mode's business: false, and its code runs exactly as before.
 *  ★★ Handing back: the mode's rule resumes at the rung it was on when the experiment took over (expBackIdx_), not its start. */
bool expModeGain(int mode, bool allowed, double t, int cur, bool manual, const std::vector<int>& gains, int& idx, int& set,
                 bool valid, double clip, const vibeexpagc::Params& prm, const char* tag) {
    const bool want = allowed && expBurst_.load(std::memory_order_relaxed) && expRtl() && !gains.empty() && idx >= 0;
    if (!want || manual || (cur >= 0 && cur != set && cur != expWrote_)) {
        if (expActive_ == mode) {
            expActive_ = 0; expIdx_ = -1;
            if (!want && !manual && (cur < 0 || cur == set || cur == expWrote_) && expBackIdx_ >= 0 && !gains.empty()) {
                idx = std::min(int(gains.size()) - 1, expBackIdx_); set = gains[size_t(idx)];
                LocalSdrShim::instance().setGain(set);   // ★ cur becomes `set`: the mode sees its own gain, not a listener's
            }
            LOGI("[AGC-EXP] %s: burst rule off — the mode's own gain rule is back (at %.1f dB)%s", tag, set / 10.0,
                 want ? " — a listener set the gain" : "");
        }
        expBackIdx_ = -1;
        return false;
    }
    const int n = int(gains.size());
    if (cur >= 0 && cur == expWrote_ && cur != set) {   // ★ our own write, the mode's field behind it: theirs follows ours
        for (int i = 0; i < n; i++) if (gains[size_t(i)] == cur) { idx = i; set = cur; }
    }
    if (expActive_ != mode || idx != expIdx_) {
        expBackIdx_ = idx;   // ★ where the mode's own rule had it — given back on hand-back
        idx = expLoop_.begin(prm, n, t);
        set = gains[size_t(idx)];
        expActive_ = mode; expIdx_ = idx; expWrote_ = set;
        LocalSdrShim::instance().setGain(set);
        LOGI("[AGC-EXP] %s: burst rule (experimental) starts at %.1f dB (the mode had %.1f) — down past %.1f %% near full scale "
             "over %.0f s (or %.1f %% in one second), back up after %.0f quiet s, never above %.1f dB", tag, set / 10.0,
             gains[size_t(expBackIdx_)] / 10.0, prm.clipMax * 100, prm.windowSec, prm.grossMax * 100, prm.quietSec,
             gains[size_t(expLoop_.ceil())] / 10.0);
        return true;
    }
    const vibeexpagc::BurstLoop::Step s = expLoop_.tick(t, valid, clip, idx);
    if (s.d != 0) {
        const int from = set;
        idx = std::max(0, std::min(n - 1, idx + s.d));
        set = gains[size_t(idx)];
        expIdx_ = idx; expWrote_ = set;
        expLoop_.stepped(t);
        LocalSdrShim::instance().setGain(set);
        LOGI("[AGC-EXP] %s: gain %s %.1f -> %.1f dB — %s", tag, s.d < 0 ? "down" : "up", from / 10.0, set / 10.0, s.why.c_str());
    } else if (cur < 0) LocalSdrShim::instance().setGain(set);   // ★ re-assert, as the modes' own rules do
    return true;
}
int expWrote_ = -999;     ///< the gain (tenths) the burst rule last wrote — a gain equal to it is ours, never a listener's
int expBackIdx_ = -1;     ///< the mode's own rung when the burst rule took over

/* ★★ ADS-B IS NOT IN THE BURST RULE (Stuart 12-03, the Pi 500 V4L): its own search settled at 37.2 dB ("front end overloads
 *  above 37.2", 7633 msg/min, 21 aircraft, 149 km); the burst rule sat at 49.6 with no clipping at all — the overload is the
 *  tuner's / the LNA's intermodulation, which no ADC clip share sees — and decoded 4844/min, 18 aircraft, 93 km. The mode's
 *  message-count search measures decodes; it stays. */

/** AIS (aisTick, before its listener-gain checks). Input: AIS's share of samples near full scale. */
bool expAisGain(double t, int cur) {
    if (!expBurst_.load(std::memory_order_relaxed) && expActive_ != 2) return false;   // ★ off: nothing read, nothing touched
    const vibeais::Health a = g_ais.health();
    const bool was = expActive_ == 2;
    const bool on = expModeGain(2, true, t, cur, aisManual_, aisGains_, aisGainIdx_, aisGainSet_, a.valid, a.clipFrac,
                                vibeexpagc::aisParams(), "AIS");
    if (was && !on) aisQuietSince_ = t;
    return on;
}

/** VDL2 (avTick, before its listener-gain checks) — the VDL2 band, or ACARS + VDL2 together; ACARS alone keeps its rule. */
bool expVdl2Gain(double t, int cur) {
    if (!expBurst_.load(std::memory_order_relaxed) && expActive_ != 3) return false;   // ★ off: nothing read, nothing touched
    const bool vdl2 = avBand_ && std::strstr(avBand_->id, "vdl2") != nullptr;
    const vibeavi::Service::Health a = g_av.health();
    const bool was = expActive_ == 3;
    const bool on = expModeGain(3, vdl2, t, cur, avManual_, avGains_, avGainIdx_, avGainSet_, a.valid, a.clipFrac,
                                vibeexpagc::vdl2Params(), "VDL2");
    if (was && !on) avQuietSince_ = t;
    return on;
}

/** ★ Listening (overloadTick, VibeAGC, once its own early returns — manual gain, ADS-B/ISM, direct sampling — have run).
 *  Only with BOTH switches, on an RTL, tuned in airband or broadcast FM, and not in DAB, a satellite pass or a whole-radio
 *  mode. Writes the gain the way the satellite hold does (queueHwGain + the `ovl` announce), so the slider, the chip and
 *  the AGC record show every move; leaving hands VibeAGC the radio where it is (agcChannelForget). */
bool expListenGain(int target) {
    const double t = nowSecs();
    const vibeexpagc::Params* prm = nullptr;
    const bool want = expBurst_.load(std::memory_order_relaxed) && expListen_.load(std::memory_order_relaxed) && expRtl()
                      && !g_dabMode.load(std::memory_order_relaxed) && !g_satGainOn.load(std::memory_order_relaxed)
                      && !vsNoAudioMode() && (prm = vibeexpagc::listenParamsFor(audioFreq.load())) != nullptr;
    if (!want) {
        if (expActive_ == 4) {
            expActive_ = 0; expIdx_ = -1; expListenMode_ = nullptr;
            LOGI("[AGC-EXP] listening: burst rule off — VibeAGC resumes from %.1f dB", lastGainTenthDb / 10.0);
            agcChannelForget("experimental burst AGC released — VibeAGC resumes");
        }
        return false;
    }
    int tgtIdx = 0, cur = 0;
    if (expActive_ != 4 || expListenMode_ != prm->mode || expGains_.empty()) expGains_ = LocalSdrShim::instance().getTunerGains();
    const int n = int(expGains_.size());
    if (n <= 1) return false;
    for (int i = 0; i < n; i++) if (expGains_[size_t(i)] <= target) tgtIdx = i;
    {   // ★ where the radio is: the rung nearest the last gain written
        int best = 1 << 30;
        for (int i = 0; i < n; i++) { const int dd = std::abs(expGains_[size_t(i)] - lastGainTenthDb); if (dd < best) { best = dd; cur = i; } }
    }
    if (expActive_ != 4 || expListenMode_ != prm->mode) {
        expLoop_.begin(*prm, n, t, std::min(cur, tgtIdx), tgtIdx);
        expActive_ = 4; expListenMode_ = prm->mode; expIdx_ = std::min(cur, tgtIdx);
        // ★ nothing VibeAGC had on trial may be judged across this
        g_climbAt.store(0.0, std::memory_order_relaxed);
        g_dropAt.store(0.0, std::memory_order_relaxed);
        g_wantDown.store(false, std::memory_order_relaxed);
        g_agcFastCut.store(0, std::memory_order_relaxed);
        LOGI("[AGC-EXP] listening (%s): burst rule (experimental) holds %.1f dB — down past %.3f %% of samples on the rail "
             "over %.0f s (or %.2f %% in one second), back up after %.0f quiet s, never above %.1f dB", prm->mode,
             expGains_[size_t(cur)] / 10.0, prm->clipMax * 100, prm->windowSec, prm->grossMax * 100, prm->quietSec,
             expGains_[size_t(tgtIdx)] / 10.0);
        return true;
    }
    expLoop_.setCeil(tgtIdx);
    // ★ the share of ADC samples on the rail in the last second (measured while VibeAGC is on — the switch this needs)
    const double rail = g_adcClipPct.load(std::memory_order_relaxed) / 100.0;
    vibeexpagc::BurstLoop::Step s = expLoop_.tick(t, true, rail, cur);
    if (cur > tgtIdx) { s.d = tgtIdx - cur; s.why = "under the owner's gain ceiling"; }   // ★ the owner lowered it meanwhile
    if (s.d == 0) return true;
    const int idx = std::max(0, std::min(tgtIdx, cur + s.d));
    if (idx == cur) return true;
    expIdx_ = idx;
    expLoop_.stepped(t);
    const std::string why = std::string("experimental burst (") + prm->mode + "): " + s.why;
    LOGI("[AGC-EXP] listening (%s): gain %s %.1f -> %.1f dB — %s", prm->mode, idx < cur ? "down" : "up", expGains_[size_t(cur)] / 10.0,
         expGains_[size_t(idx)] / 10.0, s.why.c_str());
    expWriteGain(cur, idx, tgtIdx, why);
    return true;
}

/** Write rung `idx` of expGains_ (from `cur`) the way the satellite hold does — the VibeAGC state it resumes from, the AGC
 *  record, queueHwGain and the `ovl` announce — so the slider, the chip and the record show every experimental move. */
void expWriteGain(int cur, int idx, int tgtIdx, const std::string& why) {
    const double t = nowSecs();
    const int from = expGains_[size_t(cur)], applied = expGains_[size_t(idx)];
    {
        std::lock_guard<std::recursive_mutex> lk(modeMtx);
        if (radioReleased.load()) return;
        g_digGainTarget.store(1.0f, std::memory_order_relaxed);
        g_ovlSteps.store(tgtIdx - idx, std::memory_order_relaxed);
        g_ovlLastChangeAt.store(t, std::memory_order_relaxed);
        g_ovlLastDir.store(idx < cur ? -1 : 1, std::memory_order_relaxed);
        agcSettleAfterGain(t);
        lastGainTenthDb = applied;
        if (idx < cur) g_adcClipRun.store(0, std::memory_order_relaxed);
        else           g_adcCleanRun.store(0, std::memory_order_relaxed);
        g_adcPeakHoldReset.store(true, std::memory_order_relaxed);
    }
    g_agcRecord.gain(agcWallNow(), vibeagc::GainSrc::Other, from, applied, why.c_str());
    queueHwGain(applied);
    const std::string m = std::string("{\"type\":\"ovl\",\"steps\":") + std::to_string(tgtIdx - idx)
                        + ",\"dir\":" + (idx < cur ? "-1" : "1") + ",\"gain\":" + std::to_string(applied) + ",\"agc\":1"
                        + ",\"agcStyle\":\"burst\""
                        + ",\"digitalAgc\":" + (g_rtlDigitalAgc.load(std::memory_order_relaxed) ? "1" : "0")
                        + ",\"adcPeak\":" + std::to_string((int)llround(g_adcPeakDbfs.load(std::memory_order_relaxed))) + "}";
    for (auto& pr : allSpecPeers()) {
        sendHwInfo(pr.sock);
        if (pr.sock && pr.sock->isOpen()) sendText(pr.sock, m);
    }
}

/* ★★ b101 DAB: the tight filter's freed headroom, used (vibeexpagc::DabClimb). From overloadTick, beside expListenGain: false
 *  at once unless dabTightIf is on. Until the block has been locked a few seconds it returns false and VibeAGC's DAB logic
 *  runs exactly as before (acquiring, its per-block memory); then the climb owns the gain for this block. A block change, the
 *  switch going off, or 5 s with no FIC hands the radio straight back to VibeAGC. Its own per-block memory: expDabBest_. */
vibeexpagc::DabClimb expDab_;
int expDabGainBlk_ = -2, expDabFrom_ = -1;
std::atomic<int> expDabNow_{-1};   ///< tenths of a dB while the climb owns the gain, else -1 (the readout's "EXP gain")
bool expDabOwn_ = false;
double expDabLostSince_ = -1;
std::map<int, int> expDabBest_;    ///< block → the gain (tenths) the climb settled on there
void expDabRelease(const char* why) {
    if (expDabOwn_) LOGI("[AGC-EXP] dab %s: climb releases the gain at %.1f dB — %s; VibeAGC's DAB logic resumes",
                         expBlockName(expDabGainBlk_).c_str(), lastGainTenthDb / 10.0, why);
    expDabOwn_ = false; expDabNow_ = -1; expDabFrom_ = -1; expDab_.reset(); expDabLostSince_ = -1;
}
bool expDabGain(int target) {
    if (!expDabTight_.load(std::memory_order_relaxed) && !expDabOwn_) return false;
    const double t = nowSecs();
    const bool want = expDabTight_.load(std::memory_order_relaxed) && g_dabMode.load(std::memory_order_relaxed)
                      && !g_dabWide.load(std::memory_order_relaxed) && !g_satGainOn.load(std::memory_order_relaxed) && expRtl();
    const int blk = g_dabChannel.load();
    if (!want || blk != expDabGainBlk_) {
        expDabRelease(!want ? "the experiment or DAB is off" : "a new block");
        expDabGainBlk_ = blk;
        if (!want) return false;
    }
    if (expGains_.size() <= 1) expGains_ = LocalSdrShim::instance().getTunerGains();
    const int n = int(expGains_.size());
    if (n <= 1) return false;
    int tgtIdx = 0, cur = 0, best = 1 << 30;
    for (int i = 0; i < n; i++) if (expGains_[size_t(i)] <= target) tgtIdx = i;
    for (int i = 0; i < n; i++) { const int dd = std::abs(expGains_[size_t(i)] - lastGainTenthDb); if (dd < best) { best = dd; cur = i; } }
    const auto q = g_dab.quality();
    if (expDabOwn_ && q.fibRate <= 0.0f) {
        if (expDabLostSince_ < 0) expDabLostSince_ = t;
        if (t - expDabLostSince_ > 5.0) { expDabRelease("no FIC for 5 s"); return false; }
    } else expDabLostSince_ = -1;
    vibeexpagc::DabClimb::In in;
    in.t = t; in.locked = q.locked; in.fib = q.fibRate; in.mer = q.merDb; in.ber = q.mscBer;
    in.peakDbfs = g_adcPeakDbfs.load(std::memory_order_relaxed); in.clipPct = g_adcClipPct.load(std::memory_order_relaxed);
    in.idx = cur; in.ceil = tgtIdx;
    const bool was = expDab_.engaged();
    const vibeexpagc::DabClimb::Out o = expDab_.tick(in);
    const std::string name = expBlockName(blk);
    if (!was && expDab_.engaged()) {
        expDabOwn_ = true; expDabFrom_ = lastGainTenthDb;
        LOGI("[AGC-EXP] dab %s: locked at %.1f dB (MER %.1f dB, BER %.2f %%, peak %.1f dBFS) — the climb takes the gain", name.c_str(),
             lastGainTenthDb / 10.0, q.merDb, q.mscBer * 100, in.peakDbfs);
        const auto it = expDabBest_.find(blk);
        if (it != expDabBest_.end() && it->second > lastGainTenthDb) {
            int j = cur; for (int i = 0; i < n; i++) if (expGains_[size_t(i)] <= it->second && i <= tgtIdx) j = i;
            if (j > cur) {
                LOGI("[AGC-EXP] dab %s: to %.1f dB, where the climb settled here last time — judged again from there", name.c_str(), expGains_[size_t(j)] / 10.0);
                expWriteGain(cur, j, tgtIdx, "experimental DAB climb: this block's remembered gain");
                expDab_.rebase(t);
                cur = j;
            }
        }
    }
    if (!expDabOwn_) return false;
    if (!o.log.empty())
        LOGI("[AGC-EXP] dab %s: %.1f dB %s", name.c_str(), expGains_[size_t(cur)] / 10.0, o.log.c_str());
    if (o.idx >= 0) {
        const int j = std::max(0, std::min(tgtIdx, o.idx));
        if (j != cur) {
            LOGI("[AGC-EXP] dab %s: gain %.1f -> %.1f dB", name.c_str(), expGains_[size_t(cur)] / 10.0, expGains_[size_t(j)] / 10.0);
            expWriteGain(cur, j, tgtIdx, "experimental DAB climb: " + o.log);
            cur = j;
        }
    }
    expDabNow_ = expGains_[size_t(cur)];
    // ★ the rung a judged step settled on (Base = kept and measuring again; Done = stopped there) is this block's
    if (!o.log.empty() && (expDab_.phase() == vibeexpagc::DabClimb::Phase::Base || expDab_.phase() == vibeexpagc::DabClimb::Phase::Done))
        expDabBest_[blk] = expGains_[size_t(cur)];
    return true;
}

/** ★ DAB's tuner IF filter (applyAutoIf, before the standard DAB block; after the wide-rate one). Off = false at once. */
bool expDabIf() {
    if (!expDabTight_.load(std::memory_order_relaxed)) return false;
    if (!g_dabMode.load(std::memory_order_relaxed) || g_dabWide.load(std::memory_order_relaxed) || !expRtl()) return false;
    static const int want = std::getenv("VIBE_DAB_TIGHT_IF_HZ") ? atoi(std::getenv("VIBE_DAB_TIGHT_IF_HZ")) : vibeexpagc::kDabTightIfHz;
    if (g_tunerBwHz.load(std::memory_order_relaxed) != want) {
        noteHwMoved();
        LocalSdrShim::instance().setTunerBandwidth(want);
        LOGI("[AGC-EXP] DAB: tight IF filter (experimental) — tuner IF filter set to %.3f MHz (the standard is 2.048)", want / 1e6);
    }
    return true;
}

// ══ the readouts (EXP AGC's neighbours on the maps and the DAB header) and the once-a-minute A/B lines ══
struct ExpRate { std::deque<std::pair<double, uint64_t>> s; void push(double t, uint64_t n) { s.emplace_back(t, n); while (s.size() > 1 && t - s.front().first > 10.0) s.pop_front(); }
                 double perSec() const { if (s.size() < 2) return 0; const double dt = s.back().first - s.front().first; return dt > 0 ? double(s.back().second - s.front().second) / dt : 0; }
                 void clear() { s.clear(); } };
ExpRate expRate_;
int expRateMode_ = 0;
double expTickAt_ = 0, expMinAt_ = 0;
// the minute's accumulators
double expMinClip_ = 0; int expMinN_ = 0; uint64_t expMinMsgs0_ = 0; bool expMinMsgsSet_ = false; double expMinFarNm_ = -1;
int expMinMode_ = 0;
double expMinMer_ = 0; double expMinFib_ = 0; int expMinDabN_ = 0; uint32_t expMinAuIn0_ = 0, expMinAuBad0_ = 0; int expMinBlk_ = -1;
// DAB time to lock, per multiplex entry
int expDabBlk_ = -2; double expDabEnterAt_ = 0, expLockFic_ = -1, expLockAudio_ = -1; bool expLockLogged_ = false;
std::string expLastJson_;

static std::string expBlockName(int b) {
    return b >= 0 && size_t(b) < vibedab::kBandIIICount ? std::string(vibedab::kBandIII[b].name) : std::string("?");
}
/** The mode being judged now (whether or not the burst rule runs) — so the A/B lines come in BOTH settings. */
int expWhichMode() const {
    if (g_adsbMode.load(std::memory_order_relaxed)) return 1;
    if (g_aisMode.load(std::memory_order_relaxed)) return 2;
    if (g_avMode.load(std::memory_order_relaxed) && avBand_ && std::strstr(avBand_->id, "vdl2")) return 3;
    if (g_dabMode.load(std::memory_order_relaxed)) return 5;
    if (!vsNoAudioMode() && vibeexpagc::listenParamsFor(audioFreq.load())) return 4;
    return 0;
}
/** hwinfo's `agcExp` (RTL only — absent elsewhere, so no client draws EXP AGC on a radio it does nothing for). */
std::string expHwinfoJson() {
    if (!expRtl()) return std::string();
    return std::string(",\"agcExp\":{\"burst\":") + (expBurst_.load() ? "1" : "0") + ",\"listen\":" + (expListen_.load() ? "1" : "0")
         + ",\"dabTightIf\":" + (expDabTight_.load() ? "1" : "0") + ",\"active\":\"" + expModeName(expActive_) + "\"}";
}

/** {"type":"agcexp","burst"|"listen"|"dabTightIf":0|1} — the owner's EXP AGC buttons (adminGate'd by the caller). Live,
 *  and persisted (the same keys Setup writes), so a restart keeps it and Setup shows it. */
void expControl(const std::string& msg) {
    double v = 0; std::string patch;
    if (jsonNum(msg, "burst", v)) { expBurst_.store(v != 0); patch = std::string("{\"agcStyle\":\"") + (v != 0 ? "burst" : "peak") + "\"}"; }
    else if (jsonNum(msg, "listen", v)) { expListen_.store(v != 0); patch = std::string("{\"agcBurstListen\":") + (v != 0 ? "true" : "false") + "}"; }
    else if (jsonNum(msg, "dabTightIf", v)) { expDabTight_.store(v != 0); patch = std::string("{\"dabTightIf\":") + (v != 0 ? "true" : "false") + "}"; applyAutoIf(); }
    else return;
    LOGI("[AGC-EXP] owner: %s", msg.c_str());
    vsPersist(patch);
    expTickAt_ = 0;   // ★ the readout goes out on the next tick, not in 2 s
    for (auto& pr : allSpecPeers()) sendHwInfo(pr.sock);
}

/** From the hotplug loop every 100 ms (cheap unless something is on): DAB's lock times, the 2 s readout, the minute lines. */
void expTick() {
    if (!expRtl()) return;
    const double t = nowSecs();
    const int mode = expWhichMode();
    // ★ a whole-radio mode that ended while the burst rule had it: nothing is active now (its next entry begins afresh)
    { const int a = expActive_.load(); if (a >= 1 && a <= 3 && a != mode) { expActive_ = 0; expIdx_ = -1; } }
    // ── DAB: seconds from entering a multiplex to FIC sync and to the first good audio (100 ms resolution)
    if (mode == 5) {
        const auto q = g_dab.quality();
        const int blk = g_dabChannel.load();
        if (blk != expDabBlk_) { expDabBlk_ = blk; expDabEnterAt_ = t; expLockFic_ = expLockAudio_ = -1; expLockLogged_ = false; }
        if (expLockFic_ < 0 && q.fibRate > 0.0f) expLockFic_ = t - expDabEnterAt_;
        if (expLockAudio_ < 0 && q.audioIn > q.audioBad) expLockAudio_ = t - expDabEnterAt_;
        if (!expLockLogged_ && (expLockAudio_ >= 0 || t - expDabEnterAt_ > 60.0)) {
            expLockLogged_ = true;
            LOGI("%s mode=dab-lock block=%s tightif=%d style=%s lockfic=%.1f lockaudio=%.1f gain=%.1f if=%.3f",
                 vibeexpagc::kAbTag, expBlockName(blk).c_str(), expDabTight_.load() ? 1 : 0, expBurst_.load() ? "burst" : "peak",
                 expLockFic_, expLockAudio_, lastGainTenthDb / 10.0, g_tunerBwHz.load() / 1e6);
        }
    } else expDabBlk_ = -2;
    if (t - expTickAt_ < 2.0) return;
    expTickAt_ = t;
    if (mode == 0) { expRateMode_ = 0; expRate_.clear(); expMinMode_ = 0; return; }
    // ── what the mode is doing now
    double clip = -1, gain = lastGainTenthDb / 10.0; uint64_t msgs = 0; bool haveMsgs = false; double farNm = -1; int aircraft = -1;
    if (mode == 1) { const auto h = g_adsb.health(); clip = h.strongFrac; msgs = h.msgsTotal; haveMsgs = h.valid; farNm = h.farNm; aircraft = h.aircraft; if (adsbGainSet_ >= 0) gain = adsbGainSet_ / 10.0; }
    else if (mode == 2) { const auto h = g_ais.health(); clip = h.clipFrac; msgs = h.msgs; haveMsgs = h.valid; if (aisGainSet_ >= 0) gain = aisGainSet_ / 10.0; }
    else if (mode == 3) { const auto h = g_av.health(); clip = h.clipFrac; msgs = h.msgs; haveMsgs = h.valid; if (avGainSet_ >= 0) gain = avGainSet_ / 10.0; }
    else if (mode == 4) clip = g_adcClipPct.load() / 100.0;
    if (mode != expRateMode_) { expRate_.clear(); expRateMode_ = mode; }
    if (haveMsgs) expRate_.push(t, msgs);
    // ── the minute's accumulators (reset on a mode change: a minute is one mode's)
    if (mode != expMinMode_) { expMinMode_ = mode; expMinAt_ = t; expMinClip_ = 0; expMinN_ = 0; expMinMsgsSet_ = false; expMinFarNm_ = -1;
                               expMinMer_ = 0; expMinFib_ = 0; expMinDabN_ = 0; expMinBlk_ = -1; }
    if (clip >= 0) { expMinClip_ += clip; ++expMinN_; }
    if (haveMsgs && !expMinMsgsSet_) { expMinMsgs0_ = msgs; expMinMsgsSet_ = true; }
    if (farNm > expMinFarNm_) expMinFarNm_ = farNm;
    std::string dabJ;
    if (mode == 5) {
        const auto q = g_dab.quality();
        const int blk = g_dabChannel.load();
        if (blk != expMinBlk_) { expMinBlk_ = blk; expMinMer_ = 0; expMinFib_ = 0; expMinDabN_ = 0; expMinAuIn0_ = q.audioIn; expMinAuBad0_ = q.audioBad; expMinAt_ = t; }
        if (q.locked) { expMinMer_ += q.merDb; expMinFib_ += q.fibRate; ++expMinDabN_; }
        char b[420];
        std::snprintf(b, sizeof b, ",\"dab\":{\"block\":\"%s\",\"locked\":%d,\"mer\":%.1f,\"fibOk\":%.3f,\"auDue\":%u,\"auBad\":%u,"
                      "\"lockFic\":%.1f,\"lockAudio\":%.1f,\"since\":%.1f,\"ifHz\":%d,\"ber\":%.4f,\"expGain0\":%.1f,\"expGain\":%.1f}",
                      expBlockName(blk).c_str(), q.locked ? 1 : 0, q.merDb, q.fibRate, q.audioIn, q.audioBad, expLockFic_, expLockAudio_,
                      t - expDabEnterAt_, g_tunerBwHz.load(), q.mscBer, expDabFrom_ / 10.0, expDabNow_.load() / 10.0);
        dabJ = b;
    }
    // ── the readout, to every listener (small; only while one of these modes runs on an RTL)
    {
        char b[256];
        std::snprintf(b, sizeof b, "{\"type\":\"agcexp\",\"burst\":%d,\"listen\":%d,\"dabTightIf\":%d,\"active\":\"%s\",\"mode\":\"%s\","
                      "\"rate10\":%.2f,\"clip\":%.4f,\"gain\":%.1f",
                      expBurst_.load() ? 1 : 0, expListen_.load() ? 1 : 0, expDabTight_.load() ? 1 : 0, expModeName(expActive_),
                      mode == 5 ? "dab" : expModeName(mode), expRate_.perSec(), clip, gain);
        std::string j = std::string(b) + dabJ + "}";
        for (auto& pr : allSpecPeers()) if (pr.sock && pr.sock->isOpen()) sendText(pr.sock, j);
    }
    // ── the minute line
    if (t - expMinAt_ < 60.0) return;
    const double span = t - expMinAt_;
    const char* style = expBurst_.load() ? "burst" : "peak";
    const double clipAvg = expMinN_ ? expMinClip_ / expMinN_ : -1;
    if (mode == 1) {
        LOGI("%s mode=adsb style=%s gain=%.1f clip=%.4f msgs=%.0f aircraft=%d maxkm=%.0f active=%d", vibeexpagc::kAbTag, style, gain, clipAvg,
             expMinMsgsSet_ ? double(msgs - expMinMsgs0_) * 60.0 / span : -1.0, aircraft, expMinFarNm_ >= 0 ? expMinFarNm_ * 1.852 : -1.0,
             expActive_ == 1 ? 1 : 0);
    } else if (mode == 2) {
        // ★ distinct MMSIs heard in the last minute: the report's vessels with "seen" under 60 s
        const std::string r = g_ais.report();
        int ships = 0;
        for (size_t p0 = r.find("\"seen\":"); p0 != std::string::npos; p0 = r.find("\"seen\":", p0 + 7))
            if (std::atof(r.c_str() + p0 + 7) < 60.0) ++ships;
        LOGI("%s mode=ais style=%s gain=%.1f clip=%.4f msgs=%.0f mmsi=%d active=%d", vibeexpagc::kAbTag, style, gain, clipAvg,
             expMinMsgsSet_ ? double(msgs - expMinMsgs0_) * 60.0 / span : -1.0, ships, expActive_ == 2 ? 1 : 0);
    } else if (mode == 3) {
        LOGI("%s mode=vdl2 style=%s gain=%.1f clip=%.4f msgs=%.0f active=%d", vibeexpagc::kAbTag, style, gain, clipAvg,
             expMinMsgsSet_ ? double(msgs - expMinMsgs0_) * 60.0 / span : -1.0, expActive_ == 3 ? 1 : 0);
    } else if (mode == 4) {
        const vibeexpagc::Params* prm = vibeexpagc::listenParamsFor(audioFreq.load());
        LOGI("%s mode=listen band=%s style=%s listen=%d gain=%.1f rail=%.6f active=%d", vibeexpagc::kAbTag, prm ? prm->mode : "?", style,
             expListen_.load() ? 1 : 0, gain, clipAvg, expActive_ == 4 ? 1 : 0);
    } else if (mode == 5) {
        const auto q = g_dab.quality();
        LOGI("%s mode=dab block=%s tightif=%d style=%s gain=%.1f if=%.3f mer=%.1f fibok=%.3f audue=%u aubad=%u lockfic=%.1f lockaudio=%.1f expclimb=%d",
             vibeexpagc::kAbTag, expBlockName(expMinBlk_).c_str(), expDabTight_.load() ? 1 : 0, style, gain, g_tunerBwHz.load() / 1e6,
             expMinDabN_ ? expMinMer_ / expMinDabN_ : -1.0, expMinDabN_ ? expMinFib_ / expMinDabN_ : -1.0,
             q.audioIn - expMinAuIn0_, q.audioBad - expMinAuBad0_, expLockFic_, expLockAudio_, expDabNow_.load() >= 0 ? 1 : 0);
        expMinAuIn0_ = q.audioIn; expMinAuBad0_ = q.audioBad; expMinMer_ = 0; expMinFib_ = 0; expMinDabN_ = 0;
    }
    expMinAt_ = t; expMinClip_ = 0; expMinN_ = 0; expMinMsgsSet_ = false; expMinFarNm_ = -1;
}
