// vibe_dab_agc_impl.inc — ★★★ b101 THE RTL DAB AGC (Stuart 12-03 22:12: "I'm happy with this AGC: make it the new DAB standard
// and make it apply to Multiplex scan and DX Log too"). The shim's half of vibe_dab_agc.h: a tight IF filter around the
// multiplex, each block entered at its own settled gain (held until the lock), a hot converter trimmed at once, and once the
// service decodes the gain climbed into the headroom the filter frees — judged on MER / BER. Proven live on the Pi 500's V4L
// (local31–35): 10D 8.7→19.7 dB, MER 11.9→13.5, BER 3.1→1.7 %, audio errors 12–18/min → 0; 10C / 11A as good or better.
//
// ★★★ WHERE IT APPLIES — CAPABILITY, NOT A CHOICE: an RTL-SDR whose tuner can narrow its IF filter (an R820T / R828D: the
//     Blog V3 / V4 / V4L; USB or rtl_tcp), and while librtlsdr has not refused a bandwidth write. Everything else — an E4000,
//     an FC0012 / FC0013 / FC2580, an RSP, an Airspy, a HackRF, an RX888, a USRP — runs the previous DAB path unchanged:
//     every hook below returns false at once (dabStdCapable). Which path a radio uses is logged at DAB start.
// ★★ INCLUDED INSIDE `struct LocalSdrShim::Impl` (local_sdr_shim.cpp, after avTick). The existing DAB code gained guarded calls:
//        overloadTick (VibeAGC)       if (p->dabStdGain(target)) return;
//        applyAutoIf (DAB)            if (dabStdIf()) return;
//        DAB entry (the block seed)   DAB's own seed from its memory is skipped where this one seeds the block
//        dabBandScanRun               the scan waits for this seed instead of its noise-gain seed; DX sweep waits on a weak climb
//     scripts/test-dab-agc-guard.mjs holds them to that.
// ★ LOGS: "[DAB-AGC] <block>: …" for every step with its reason; "[DAB-AGC] minute …" and "[DAB-AGC] lock …" for comparison.

std::vector<int> dabStdGains_;             ///< the radio's gain list, read when first needed

/** An RTL-SDR (USB or rtl_tcp with gain). */
bool dabStdRtl() const {
    if (useSpy() || useSdrplay() || useAirspyHf() || useHackRf() || useAirspy() || useUsrp() || useRx888() || useIcom()) return false;
    return dev != nullptr || (useTcp() && tcpHasGain());
}
/** The tuner, by name, for the path log ("R820T", "E4000", …). rtl_tcp's header numbers: 1 E4000 … 5 R820T, 6 R828D. */
const char* dabStdTunerName() const {
    int ty = -1;
    if (dev) ty = int(rtlsdr_get_tuner_type(dev));
    else if (useTcp()) ty = tcpTunerType;
    switch (ty) { case 1: return "E4000"; case 2: return "FC0012"; case 3: return "FC0013"; case 4: return "FC2580";
                  case 5: return "R820T"; case 6: return "R828D"; default: return "unknown tuner"; }
}
/** ★★★ CAN THIS RADIO NARROW ITS IF FILTER? An R820T / R828D (librtlsdr's 5 / 6, rtl_tcp's the same numbers), and librtlsdr
 *  has not refused a bandwidth write (g_rtlTunerBwFailed). Nothing else ever runs the code below. */
bool dabStdCapable() const {
    if (!dabStdRtl() || g_rtlTunerBwFailed.load(std::memory_order_relaxed)) return false;
    // ★ 12-12 TEST (Stuart, Pi 500: "revert back to the old gain system a minute"): VIBE_DAB_OLD_AGC=1 in a radio's
    //   environment makes DAB run the previous path (VibeAGC's DAB acquisition, dab-gains.txt) on this R820T/R828D too
    { static const bool old = [] { const char* e = std::getenv("VIBE_DAB_OLD_AGC"); return e && *e == '1'; }();
      if (old) return false; }
    int ty = -1;
    if (dev) ty = int(rtlsdr_get_tuner_type(dev));
    else if (useTcp()) ty = tcpTunerType;
    return ty == 5 || ty == 6;
}

/* ★★ 12-12 THE GAIN'S STAGE FOR THE SIGNAL LINE (Stuart: "a Gain Level Settling message" — the stutter while a block's gain
 *  settles read as a fault). Sent to every listener on change only: {"type":"dabgain","stage":"settling"|"set"|"saved"|"",
 *  "db":x}. "saved" = the block opened at its remembered gain and has not had to move; "set" = the climb has finished. */
std::string dabGainStage_ = "-";
int dabGainStageDb_ = -9999;
double dabGainMoveT_ = -1e9;
bool dabGainEnteredSaved_ = false;
void dabGainStageSend(const char* st, int tenth) {
    if (dabGainStage_ == st && dabGainStageDb_ == tenth) return;
    dabGainStage_ = st; dabGainStageDb_ = tenth;
    char b[120];
    const int len = std::snprintf(b, sizeof b, "{\"type\":\"dabgain\",\"stage\":\"%s\",\"db\":%.1f}", st, tenth / 10.0);
    std::vector<std::shared_ptr<net::Socket>> socks;
    { std::lock_guard<std::mutex> lk(clientMtx); socks = allSpecClientsLocked(); }
    for (auto& sk : socks) if (sk && sk->isOpen()) sendWs(sk, 0x1, (const uint8_t*)b, size_t(len));
}
void dabGainStageTick(double t) {
    if (dabStdBlk_.load() < 0 || !g_dabMode.load(std::memory_order_relaxed)) { dabGainStageSend("", 0); return; }
    const bool done = dabStdOwn_ && dabStd_.phase() == vibedabagc::DabClimb::Phase::Done && !dabStd_.cooling();
    // ★ 12-12 (Stuart: "the gain has been stuck so its set"): no move for 15 s is a set gain, whatever the climb's phase
    const char* st = t - dabGainMoveT_ < 3.0 ? "settling" : dabGainEnteredSaved_ ? "saved" : (done || t - dabGainMoveT_ >= 15.0) ? "set" : "settling";
    dabGainStageSend(st, lastGainTenthDb);
}

/** Write rung `idx` of dabStdGains_ (from `cur`) the way the satellite hold does — the VibeAGC state it resumes from, the AGC
 *  record, queueHwGain and the `ovl` announce — so the slider, the chip and the record show every move. */
void dabStdWriteGain(int cur, int idx, int tgtIdx, const std::string& why) {
    const double t = nowSecs();
    dabGainMoveT_ = t; dabGainEnteredSaved_ = false;   // ★ 12-12 the signal line: the gain is moving
    const int from = dabStdGains_[size_t(cur)], applied = dabStdGains_[size_t(idx)];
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
                        + ",\"digitalAgc\":" + (g_rtlDigitalAgc.load(std::memory_order_relaxed) ? "1" : "0")
                        + ",\"adcPeak\":" + std::to_string((int)llround(g_adcPeakDbfs.load(std::memory_order_relaxed))) + "}";
    for (auto& pr : allSpecPeers()) {
        sendHwInfo(pr.sock);
        if (pr.sock && pr.sock->isOpen()) sendText(pr.sock, m);
    }
}

vibedabagc::DabClimb dabStd_;
std::atomic<int> dabStdBlk_{-2};       ///< the block the AGC last seeded (the band scan waits for it to equal the block it tuned)
int dabStdFrom_ = -1;
std::atomic<int> dabStdNow_{-1};       ///< tenths of a dB while the climb holds the gain, else -1 (the SIGNAL row's "gain a→b")
std::atomic<bool> dabStdBusy_{false};  ///< the climb is measuring or trying a step (the DX sweep waits on it for a weak block)
bool dabStdOwn_ = false;
double dabStdLostSince_ = -1;
std::map<int, int> dabStdBest_;        ///< block → the gain (tenths) it SETTLED at (vibedabagc::SettledGain)
vibedabagc::SettledGain dabStdSettle_;
bool dabStdBestLoaded_ = false;
/* ★★ KEPT ACROSS A RESTART, apart from DAB's own memory: "<block> <gain tenths>" lines in dab-agc-gains.txt beside DAB's
 *  dab-gains.txt. The experiment's dab-exp-gains.txt (local31–35) is read once into it when the new file does not exist yet. */
std::string dabStdBestFile(const char* name) const {
    std::string f, scan;
    { std::lock_guard<std::mutex> lk(g_dabGainMemMtx); f = g_dabGainFile; }
    { std::lock_guard<std::mutex> lk(g_dabBandMtx); scan = g_dabScanFile; }
    if (f.empty()) return f;
    const size_t slash = f.find_last_of('/');
    /* ★★ 12-12 PER RADIO, tagged like the band scan's own dab-scan-<serial>.txt: one shared dab-agc-gains.txt had every
     *  radio process rewriting it with its own map (last writer won), and after a restart each dongle opened every block
     *  at another dongle's gain (Stuart: "gain still isnt remembered per block"). */
    std::string n = name;
    const size_t ss = scan.find_last_of('/'), sp = scan.find("dab-scan", ss == std::string::npos ? 0 : ss);
    if (sp != std::string::npos) {
        std::string tag = scan.substr(sp + 8); const size_t td = tag.rfind('.'); if (td != std::string::npos) tag.resize(td);
        const size_t dot = n.rfind('.'); n = n.substr(0, dot) + tag + (dot == std::string::npos ? "" : n.substr(dot));
    }
    return (slash == std::string::npos ? std::string(".") : f.substr(0, slash)) + "/" + n;
}
bool dabStdBestRead(const std::string& f) {
    FILE* fp = f.empty() ? nullptr : std::fopen(f.c_str(), "r");
    if (!fp) return false;
    char name[16]; int g = 0;
    while (std::fscanf(fp, "%15s %d", name, &g) == 2)
        for (size_t i = 0; i < vibedab::kBandIIICount; ++i) if (std::strcmp(vibedab::kBandIII[i].name, name) == 0) dabStdBest_[int(i)] = g;
    std::fclose(fp);
    return true;
}
void dabStdBestLoad() {
    if (dabStdBestLoaded_) return;
    dabStdBestLoaded_ = true;
    const std::string f = dabStdBestFile("dab-agc-gains.txt");
    if (dabStdBestRead(f)) { if (!dabStdBest_.empty()) LOGI("[DAB-AGC] %zu block gain(s) remembered from %s", dabStdBest_.size(), f.c_str()); return; }
    const std::string old = dabStdBestFile("dab-exp-gains.txt");
    if (dabStdBestRead(old) && !dabStdBest_.empty()) {
        LOGI("[DAB-AGC] %zu block gain(s) taken over from the experiment's %s", dabStdBest_.size(), old.c_str());
        dabStdBestSave();
    }
}
void dabStdBestSave() {
    const std::string f = dabStdBestFile("dab-agc-gains.txt");
    if (f.empty()) return;
    const std::string tmp = f + ".tmp";
    if (FILE* fp = std::fopen(tmp.c_str(), "w")) {
        for (const auto& kv : dabStdBest_) std::fprintf(fp, "%s %d\n", dabStdBlockName(kv.first).c_str(), kv.second);
        std::fclose(fp);
        std::rename(tmp.c_str(), f.c_str());
    }
}
void dabStdRelease(const char* why) {
    if (dabStdOwn_) LOGI("[DAB-AGC] %s: the climb releases the gain at %.1f dB — %s; VibeAGC's DAB acquisition resumes",
                         dabStdBlockName(dabStdBlk_).c_str(), lastGainTenthDb / 10.0, why);
    dabStdOwn_ = false; dabStdNow_ = -1; dabStdFrom_ = -1; dabStd_.reset(); dabStdLostSince_ = -1; dabStdSettle_.reset();
    dabStdBusy_ = false;
}
/** Is the band scan (not the DX sweep) dwelling? Then no slow climb: the tight filter, the block's own gain and the trim only. */
bool dabStdScanDwell() const { return g_dabScanActive.load(std::memory_order_relaxed) && !dabDx_.on; }

/* ★★★ THE AGC (vibedabagc::DabClimb), from overloadTick (VibeAGC) after its own early returns, and from dabStdTick at the
 *  0.5 s cadence while it holds the gain. false at once on a radio that cannot narrow its filter (the previous path runs). */
bool dabStdGain(int target) {
    if (!dabStdCapable() && !dabStdOwn_) return false;
    const double t = nowSecs();
    const bool want = dabStdCapable() && g_dabMode.load(std::memory_order_relaxed)
                      && !g_dabWide.load(std::memory_order_relaxed) && !g_satGainOn.load(std::memory_order_relaxed);
    const int blk = g_dabChannel.load();
    if (!want) { dabStdRelease("DAB is off or the radio cannot narrow its filter"); dabStdBlk_ = blk; if (dabGainStage_ != "") dabGainStageSend("", 0); return false; }
    struct StageOnExit { std::function<void()> f; ~StageOnExit() { f(); } } stageOnExit{ [this, t] { dabGainStageTick(t); } };   // ★ 12-12 every way out
    if (dabStdGains_.size() <= 1) dabStdGains_ = LocalSdrShim::instance().getTunerGains();
    const int n = int(dabStdGains_.size());
    if (n <= 1) return false;
    int tgtIdx = 0, cur = 0, best = 1 << 30;
    for (int i = 0; i < n; i++) if (dabStdGains_[size_t(i)] <= target) tgtIdx = i;
    for (int i = 0; i < n; i++) { const int dd = std::abs(dabStdGains_[size_t(i)] - lastGainTenthDb); if (dd < best) { best = dd; cur = i; } }
    /* ★★ A NEW BLOCK IS ENTERED AT ITS OWN GAIN, AT ONCE (vibedabagc::DabClimb::hold): the gain it SETTLED at here
     *  (dab-agc-gains.txt), else a safe low-middle start — never the last block's — written the moment it is tuned and held
     *  until the lock; the pre-lock trim guards it if conditions changed. The band scan waits for this (dabStdBlk_). */
    if (blk != dabStdBlk_) {
        dabStdRelease("a new block");
        if (blk < 0) { dabStdBlk_ = blk; return false; }
        dabStdBestLoad();
        const auto it = dabStdBest_.find(blk);
        int j = vibedabagc::dabSafeStartIdx(n);
        if (it != dabStdBest_.end()) { j = 0; for (int i = 0; i < n; i++) if (dabStdGains_[size_t(i)] <= it->second) j = i; }
        j = std::max(0, std::min(tgtIdx, j));
        LOGI("[DAB-AGC] %s: tuned — starting at %.1f dB (%s), held until the lock%s", dabStdBlockName(blk).c_str(),
             dabStdGains_[size_t(j)] / 10.0, it != dabStdBest_.end() ? "where it settled last time" : "no memory yet: a safe low-middle start",
             dabStdScanDwell() ? " (band scan: no climb in the dwell)" : "");
        if (j != cur) dabStdWriteGain(cur, j, tgtIdx, "DAB AGC: this block's own starting gain");
        dabGainMoveT_ = it != dabStdBest_.end() ? -1e9 : t; dabGainEnteredSaved_ = it != dabStdBest_.end();   // ★ 12-12 opened at its saved gain
        dabStd_.hold(t);
        if (it != dabStdBest_.end()) dabStdSettle_.setStored(it->second);
        dabStdBlk_ = blk;
        return true;
    }
    const auto q = g_dab.quality();
    if (dabStdOwn_ && q.fibRate <= 0.0f) {
        if (dabStdLostSince_ < 0) dabStdLostSince_ = t;
        if (t - dabStdLostSince_ > 5.0) { dabStdRelease("no FIC for 5 s"); return false; }
    } else dabStdLostSince_ = -1;
    vibedabagc::DabClimb::In in;
    in.t = t; in.locked = q.locked; in.fib = q.fibRate; in.mer = q.merDb; in.ber = q.mscBer;
    in.peakDbfs = g_adcPeakDbfs.load(std::memory_order_relaxed); in.clipPct = g_adcClipPct.load(std::memory_order_relaxed);
    in.idx = cur; in.ceil = tgtIdx;
    in.berValid = q.audioIn > q.audioBad;   // ★ the service's audio has locked since the block was entered: the MSC BER is real
    in.climbOk = vibedabagc::dabClimbAllowed(g_dabScanActive.load(std::memory_order_relaxed), dabDx_.on);
    const bool was = dabStd_.engaged();
    const vibedabagc::DabClimb::Out o = dabStd_.tick(in);
    const std::string name = dabStdBlockName(blk);
    if (!was && dabStd_.engaged()) {
        dabStdOwn_ = true; dabStdFrom_ = lastGainTenthDb;
        LOGI("[DAB-AGC] %s: locked at %.1f dB (MER %.1f dB, BER %.2f %%, peak %.1f dBFS) — the climb takes the gain", name.c_str(),
             lastGainTenthDb / 10.0, q.merDb, q.mscBer * 100, in.peakDbfs);
    }
    // ★★ before the lock: the block's own gain held, a hot converter trimmed at once ("pre-lock hot")
    if (!dabStdOwn_) {
        if (!o.log.empty()) LOGI("[DAB-AGC] %s: %.1f dB %s", name.c_str(), dabStdGains_[size_t(cur)] / 10.0, o.log.c_str());
        if (o.idx >= 0) {
            const int j = std::max(0, std::min(tgtIdx, o.idx));
            if (j != cur) {
                LOGI("[DAB-AGC] %s: pre-lock gain %.1f -> %.1f dB", name.c_str(), dabStdGains_[size_t(cur)] / 10.0, dabStdGains_[size_t(j)] / 10.0);
                dabStdWriteGain(cur, j, tgtIdx, "DAB AGC: pre-lock hot — " + o.log);
            }
            return true;
        }
        return dabStd_.preHeld();   // ★ held: VibeAGC's acquisition would climb back into it; not held: VibeAGC's, as before
    }
    if (!o.log.empty())
        LOGI("[DAB-AGC] %s: %.1f dB %s", name.c_str(), dabStdGains_[size_t(cur)] / 10.0, o.log.c_str());
    if (o.idx >= 0) {
        const int j = std::max(0, std::min(tgtIdx, o.idx));
        if (j != cur) {
            LOGI("[DAB-AGC] %s: gain %.1f -> %.1f dB", name.c_str(), dabStdGains_[size_t(cur)] / 10.0, dabStdGains_[size_t(j)] / 10.0);
            dabStdWriteGain(cur, j, tgtIdx, "DAB AGC climb: " + o.log);
            cur = j;
        }
    }
    dabStdNow_ = dabStdGains_[size_t(cur)];
    const auto ph = dabStd_.phase();
    dabStdBusy_ = ph == vibedabagc::DabClimb::Phase::Base || ph == vibedabagc::DabClimb::Phase::Trial;
    // ★★ remembered only once SETTLED: held 10 s, not cooling or on trial, peak under −8 dBFS, nothing on the rail
    {
        const bool steady = !dabStd_.cooling() && (ph == vibedabagc::DabClimb::Phase::Base || ph == vibedabagc::DabClimb::Phase::Done);
        const int g = dabStdSettle_.feed(t, dabStdGains_[size_t(cur)], in.peakDbfs, in.clipPct, steady, cur == 0);   // ★★ 12-12 evening: the lowest-rung remembering (df1734a77) REVERTED — it stored 0.0 dB for 7D/11A/11D/12B and every visit then started deaf (Stuart, Pi 500: "10D is a no go", 10C MER 11 not 20)
        if (g >= 0) {
            dabStdBest_[blk] = g;
            dabStdBestSave();
            LOGI("[DAB-AGC] %s: %.1f dB remembered for this block (settled 10 s, peak %.1f dBFS)", name.c_str(), g / 10.0, in.peakDbfs);
        }
    }
    return true;
}

/** ★ DAB's tuner IF filter (applyAutoIf, before the 2.048 MHz block; after the wide-rate one) — the tight one, where the radio
 *  can narrow it. false at once elsewhere (the 2.048 MHz block below runs as before). */
bool dabStdIf() {
    if (!dabStdCapable()) return false;
    if (!g_dabMode.load(std::memory_order_relaxed) || g_dabWide.load(std::memory_order_relaxed)) return false;
    static const int want = std::getenv("VIBE_DAB_TIGHT_IF_HZ") ? atoi(std::getenv("VIBE_DAB_TIGHT_IF_HZ")) : vibedabagc::kDabTightIfHz;
    if (g_tunerBwHz.load(std::memory_order_relaxed) != want) {
        noteHwMoved();
        LocalSdrShim::instance().setTunerBandwidth(want);
        LOGI("[DAB-AGC] tuner IF filter set to %.3f MHz (around the 1.536 MHz ensemble)", want / 1e6);
    }
    return true;
}

// ══ the SIGNAL pane's row, the path log at DAB start, and the once-a-minute lines ══
double dabStdTickAt_ = 0, dabStdMinAt_ = 0, dabStdFastAt_ = 0;
double dabStdMinMer_ = 0; double dabStdMinFib_ = 0; int dabStdMinN_ = 0; uint32_t dabStdMinAuIn0_ = 0, dabStdMinAuBad0_ = 0; int dabStdMinBlk_ = -1;
// DAB time to lock, per multiplex entry
int dabStdLockBlk_ = -2; double dabStdEnterAt_ = 0, dabStdLockFic_ = -1, dabStdLockAudio_ = -1; bool dabStdLockLogged_ = false;
bool dabStdPathLogged_ = false;

static std::string dabStdBlockName(int b) {
    return b >= 0 && size_t(b) < vibedab::kBandIIICount ? std::string(vibedab::kBandIII[b].name) : std::string("?");
}

/** From the hotplug loop every 100 ms (cheap: nothing unless DAB runs on an RTL): the 0.5 s calls while the AGC holds the
 *  gain, the multiplex's lock times, the 2 s SIGNAL readout, the minute line. */
void dabStdTick() {
    if (!dabStdRtl() || !g_dabMode.load(std::memory_order_relaxed)) { dabStdLockBlk_ = -2; dabStdMinBlk_ = -1; dabStdPathLogged_ = false; return; }
    const double t = nowSecs();
    const bool isStd = dabStdCapable();
    if (!dabStdPathLogged_) {
        dabStdPathLogged_ = true;
        LOGI("[DAB-AGC] DAB on an RTL-SDR (%s): %s", dabStdTunerName(),
             isStd ? "the DAB AGC — tight IF filter, each block's own gain, trim and climb"
                 : (g_rtlTunerBwFailed.load() ? "the previous DAB AGC (librtlsdr refused an IF bandwidth)"
                                              : "the previous DAB AGC (this tuner cannot narrow its IF filter)"));
    }
    /* ★★ THE 0.5 s STEPS NEED A 0.5 s CALL: after the lock VibeAGC's tick (and so dabStdGain from it) comes every 2 s. While the
     *  AGC already HOLDS the gain (VibeAGC's preconditions held when it took it) and a step may be due — a new block, the
     *  pre-lock trim, a hot converter after the lock — it is also called from here, on this same hotplug thread. */
    if (isStd && (g_dabChannel.load() != dabStdBlk_
                || ((dabStd_.preHeld() || dabStd_.cooling()
                     || (dabStdOwn_ && g_adcPeakDbfs.load(std::memory_order_relaxed) > vibedabagc::DabClimb::kPreHotDbfs))
                    && t - dabStdFastAt_ >= vibedabagc::DabClimb::kPreStepS))) {
        dabStdFastAt_ = t;
        const int target = g_gainTarget.load(std::memory_order_relaxed);
        if (target >= 0 && g_vibeAgcRtlOn.load(std::memory_order_relaxed)) dabStdGain(target);
    }
    const auto q = g_dab.quality();
    const int blk = g_dabChannel.load();
    // ── seconds from entering a multiplex to FIC sync and to the first good audio (100 ms resolution)
    if (blk != dabStdLockBlk_) { dabStdLockBlk_ = blk; dabStdEnterAt_ = t; dabStdLockFic_ = dabStdLockAudio_ = -1; dabStdLockLogged_ = false; }
    if (dabStdLockFic_ < 0 && q.fibRate > 0.0f) dabStdLockFic_ = t - dabStdEnterAt_;
    if (dabStdLockAudio_ < 0 && q.audioIn > q.audioBad) dabStdLockAudio_ = t - dabStdEnterAt_;
    if (!dabStdLockLogged_ && (dabStdLockAudio_ >= 0 || t - dabStdEnterAt_ > 60.0)) {
        dabStdLockLogged_ = true;
        LOGI("[DAB-AGC] lock block=%s path=%s lockfic=%.1f lockaudio=%.1f gain=%.1f if=%.3f",
             dabStdBlockName(blk).c_str(), isStd ? "agc" : "prev", dabStdLockFic_, dabStdLockAudio_, lastGainTenthDb / 10.0, g_tunerBwHz.load() / 1e6);
    }
    if (t - dabStdTickAt_ < 2.0) return;
    dabStdTickAt_ = t;
    if (blk != dabStdMinBlk_) { dabStdMinBlk_ = blk; dabStdMinMer_ = 0; dabStdMinFib_ = 0; dabStdMinN_ = 0; dabStdMinAuIn0_ = q.audioIn; dabStdMinAuBad0_ = q.audioBad; dabStdMinAt_ = t; }
    if (q.locked) { dabStdMinMer_ += q.merDb; dabStdMinFib_ += q.fibRate; ++dabStdMinN_; }
    if (isStd) {   // ★ the SIGNAL pane's "AGC" row — only where this AGC runs
        char b[320];
        std::snprintf(b, sizeof b, "{\"type\":\"dabagc\",\"gain\":%.1f,\"block\":\"%s\",\"lockFic\":%.1f,\"lockAudio\":%.1f,"
                      "\"gain0\":%.1f,\"gainNow\":%.1f}",
                      lastGainTenthDb / 10.0, dabStdBlockName(blk).c_str(), dabStdLockFic_, dabStdLockAudio_, dabStdFrom_ / 10.0, dabStdNow_.load() / 10.0);
        const std::string j = b;
        for (auto& pr : allSpecPeers()) if (pr.sock && pr.sock->isOpen()) sendText(pr.sock, j);
    }
    if (t - dabStdMinAt_ < 60.0) return;
    // ★ 12-12 a service change within the block restarts the audio counters: the minute's figures from zero, never a wrap (audue=4294967074)
    if (q.audioIn < dabStdMinAuIn0_ || q.audioBad < dabStdMinAuBad0_) { dabStdMinAuIn0_ = 0; dabStdMinAuBad0_ = 0; }
    LOGI("[DAB-AGC] minute block=%s path=%s gain=%.1f if=%.3f mer=%.1f fibok=%.3f audue=%u aubad=%u lockfic=%.1f lockaudio=%.1f climb=%d",
         dabStdBlockName(dabStdMinBlk_).c_str(), isStd ? "agc" : "prev", lastGainTenthDb / 10.0, g_tunerBwHz.load() / 1e6,
         dabStdMinN_ ? dabStdMinMer_ / dabStdMinN_ : -1.0, dabStdMinN_ ? dabStdMinFib_ / dabStdMinN_ : -1.0,
         q.audioIn - dabStdMinAuIn0_, q.audioBad - dabStdMinAuBad0_, dabStdLockFic_, dabStdLockAudio_, dabStdNow_.load() >= 0 ? 1 : 0);
    dabStdMinAuIn0_ = q.audioIn; dabStdMinAuBad0_ = q.audioBad; dabStdMinMer_ = 0; dabStdMinFib_ = 0; dabStdMinN_ = 0;
    dabStdMinAt_ = t;
}
