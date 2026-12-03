// vibe_agc_experimental_impl.inc — ★★ b101 EXPERIMENTAL, OFF BY DEFAULT: the shim's half of vibe_agc_experimental.h — DAB on an
// RTL with a tight IF filter and the gain climbed into the headroom it frees (config dabTightIf; the DAB panel's EXP AGC).
//
// ★★★ INCLUDED INSIDE `struct LocalSdrShim::Impl` (local_sdr_shim.cpp, after avTick) so it reaches the shim's state without a
//     line of DAB's or VibeAGC's own code changing. Stuart's hard rule (12-03): the experiment stays SEPARATE from the
//     known-good code. The existing functions each gained ONE guarded call and nothing else:
//        overloadTick (VibeAGC)   if (p->expDabGain(target)) return;
//        applyAutoIf (DAB)        if (expDabIf()) return;
//     Both return false at once while the switch is off (the default), so the code after them runs exactly as before.
//     scripts/test-agc-experimental-guard.mjs holds the shim's diff to those lines.
// ★★ RETIRED 12-03: the burst-tolerant AGC for AIS / VDL2 / ADS-B / airband / FM — see vibe_agc_experimental.h.
// ★ LOGGING for the A/B (scripts/ab-rtl-agc.sh --what dabTightIf): every climb step with MER / BER before and after
//   ("[AGC-EXP] dab …"), once a minute "[AGC-AB] mode=dab …" in BOTH settings, and "[AGC-AB] mode=dab-lock …" per multiplex entry.

static inline std::atomic<bool> expDabTight_{false};
std::vector<int> expGains_;             ///< the radio's gain list, read when the climb first needs it

/** An RTL-SDR (USB or rtl_tcp with gain) — the only radio this experiment is for (AGENTS.md: one radio's control). */
bool expRtl() const {
    if (useSpy() || useSdrplay() || useAirspyHf() || useHackRf() || useAirspy() || useUsrp() || useRx888() || useIcom()) return false;
    return dev != nullptr || (useTcp() && tcpHasGain());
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
                        + ",\"agcExp\":\"dab\""
                        + ",\"digitalAgc\":" + (g_rtlDigitalAgc.load(std::memory_order_relaxed) ? "1" : "0")
                        + ",\"adcPeak\":" + std::to_string((int)llround(g_adcPeakDbfs.load(std::memory_order_relaxed))) + "}";
    for (auto& pr : allSpecPeers()) {
        sendHwInfo(pr.sock);
        if (pr.sock && pr.sock->isOpen()) sendText(pr.sock, m);
    }
}

/* ★★ b101 DAB: the tight filter's freed headroom, used (vibeexpagc::DabClimb). From overloadTick (VibeAGC), after its own early returns: false
 *  at once unless dabTightIf is on. Until the block has been locked a few seconds it returns false and VibeAGC's DAB logic
 *  runs exactly as before (acquiring, its per-block memory); then the climb owns the gain for this block. A block change, the
 *  switch going off, or 5 s with no FIC hands the radio straight back to VibeAGC. Its own per-block memory: expDabBest_. */
vibeexpagc::DabClimb expDab_;
int expDabGainBlk_ = -2, expDabFrom_ = -1;
std::atomic<int> expDabNow_{-1};   ///< tenths of a dB while the climb owns the gain, else -1 (the readout's "EXP gain")
bool expDabOwn_ = false;
double expDabLostSince_ = -1;
std::map<int, int> expDabBest_;    ///< block → the gain (tenths) the climb SETTLED on there (vibeexpagc::SettledGain)
vibeexpagc::SettledGain expDabSettle_;
bool expDabBestLoaded_ = false;
/* ★★ KEPT ACROSS A RESTART, apart from DAB's own memory: "<block> <gain tenths>" lines in dab-exp-gains.txt beside DAB's
 *  dab-gains.txt (g_dabGainFile's folder). Written only when a settled gain changes; read once, the first time it is wanted. */
std::string expDabBestFile() const {
    std::string f;
    { std::lock_guard<std::mutex> lk(g_dabGainMemMtx); f = g_dabGainFile; }
    if (f.empty()) return f;
    const size_t slash = f.find_last_of('/');
    return (slash == std::string::npos ? std::string(".") : f.substr(0, slash)) + "/dab-exp-gains.txt";
}
void expDabBestLoad() {
    if (expDabBestLoaded_) return;
    expDabBestLoaded_ = true;
    const std::string f = expDabBestFile();
    if (f.empty()) return;
    if (FILE* fp = std::fopen(f.c_str(), "r")) {
        char name[16]; int g = 0;
        while (std::fscanf(fp, "%15s %d", name, &g) == 2)
            for (size_t i = 0; i < vibedab::kBandIIICount; ++i) if (std::strcmp(vibedab::kBandIII[i].name, name) == 0) expDabBest_[int(i)] = g;
        std::fclose(fp);
        if (!expDabBest_.empty()) LOGI("[AGC-EXP] dab: %zu block gain(s) remembered from %s", expDabBest_.size(), f.c_str());
    }
}
void expDabBestSave() {
    const std::string f = expDabBestFile();
    if (f.empty()) return;
    const std::string tmp = f + ".tmp";
    if (FILE* fp = std::fopen(tmp.c_str(), "w")) {
        for (const auto& kv : expDabBest_) std::fprintf(fp, "%s %d\n", expBlockName(kv.first).c_str(), kv.second);
        std::fclose(fp);
        std::rename(tmp.c_str(), f.c_str());
    }
}
void expDabRelease(const char* why) {
    if (expDabOwn_) LOGI("[AGC-EXP] dab %s: climb releases the gain at %.1f dB — %s; VibeAGC's DAB logic resumes",
                         expBlockName(expDabGainBlk_).c_str(), lastGainTenthDb / 10.0, why);
    expDabOwn_ = false; expDabNow_ = -1; expDabFrom_ = -1; expDab_.reset(); expDabLostSince_ = -1; expDabSettle_.reset();
}
bool expDabGain(int target) {
    if (!expDabTight_.load(std::memory_order_relaxed) && !expDabOwn_) return false;
    const double t = nowSecs();
    const bool want = expDabTight_.load(std::memory_order_relaxed) && g_dabMode.load(std::memory_order_relaxed)
                      && !g_dabWide.load(std::memory_order_relaxed) && !g_satGainOn.load(std::memory_order_relaxed) && expRtl();
    const int blk = g_dabChannel.load();
    if (!want) { expDabRelease("the experiment or DAB is off"); expDabGainBlk_ = blk; return false; }
    if (expGains_.size() <= 1) expGains_ = LocalSdrShim::instance().getTunerGains();
    const int n = int(expGains_.size());
    if (n <= 1) return false;
    int tgtIdx = 0, cur = 0, best = 1 << 30;
    for (int i = 0; i < n; i++) if (expGains_[size_t(i)] <= target) tgtIdx = i;
    for (int i = 0; i < n; i++) { const int dd = std::abs(expGains_[size_t(i)] - lastGainTenthDb); if (dd < best) { best = dd; cur = i; } }
    /* ★★ A NEW BLOCK IS ENTERED AT ITS OWN GAIN, AT ONCE (Stuart 12-03 — vibeexpagc::DabClimb::hold): the gain this block
     *  SETTLED at under the experiment (dab-exp-gains.txt), else a safe low-middle start — never the last block's — written
     *  the moment it is tuned and held until the lock; the pre-lock trim still guards it if conditions changed. */
    if (blk != expDabGainBlk_) {
        expDabRelease("a new block");
        expDabGainBlk_ = blk;
        if (blk < 0) return false;
        expDabBestLoad();
        const auto it = expDabBest_.find(blk);
        int j = vibeexpagc::dabSafeStartIdx(n);
        if (it != expDabBest_.end()) { j = 0; for (int i = 0; i < n; i++) if (expGains_[size_t(i)] <= it->second) j = i; }
        j = std::max(0, std::min(tgtIdx, j));
        LOGI("[AGC-EXP] dab %s: tuned — starting at %.1f dB (%s), held until the lock", expBlockName(blk).c_str(), expGains_[size_t(j)] / 10.0,
             it != expDabBest_.end() ? "where it settled last time" : "no memory yet: a safe low-middle start");
        if (j != cur) expWriteGain(cur, j, tgtIdx, "experimental DAB: this block's own starting gain");
        expDab_.hold(t);
        if (it != expDabBest_.end()) expDabSettle_.setStored(it->second);
        return true;
    }
    const auto q = g_dab.quality();
    if (expDabOwn_ && q.fibRate <= 0.0f) {
        if (expDabLostSince_ < 0) expDabLostSince_ = t;
        if (t - expDabLostSince_ > 5.0) { expDabRelease("no FIC for 5 s"); return false; }
    } else expDabLostSince_ = -1;
    vibeexpagc::DabClimb::In in;
    in.t = t; in.locked = q.locked; in.fib = q.fibRate; in.mer = q.merDb; in.ber = q.mscBer;
    in.peakDbfs = g_adcPeakDbfs.load(std::memory_order_relaxed); in.clipPct = g_adcClipPct.load(std::memory_order_relaxed);
    in.idx = cur; in.ceil = tgtIdx;
    in.berValid = q.audioIn > q.audioBad;   // ★ the service's audio has locked since the block was entered: the MSC BER is real
    const bool was = expDab_.engaged();
    const vibeexpagc::DabClimb::Out o = expDab_.tick(in);
    const std::string name = expBlockName(blk);
    if (!was && expDab_.engaged()) {
        expDabOwn_ = true; expDabFrom_ = lastGainTenthDb;
        LOGI("[AGC-EXP] dab %s: locked at %.1f dB (MER %.1f dB, BER %.2f %%, peak %.1f dBFS) — the climb takes the gain", name.c_str(),
             lastGainTenthDb / 10.0, q.merDb, q.mscBer * 100, in.peakDbfs);
    }
    // ★★ before the lock: the pre-lock trim (a hot converter stepped down at once, then held) — logged as "pre-lock hot"
    if (!expDabOwn_) {
        if (!o.log.empty()) LOGI("[AGC-EXP] dab %s: %.1f dB %s", name.c_str(), expGains_[size_t(cur)] / 10.0, o.log.c_str());
        if (o.idx >= 0) {
            const int j = std::max(0, std::min(tgtIdx, o.idx));
            if (j != cur) {
                LOGI("[AGC-EXP] dab %s: pre-lock gain %.1f -> %.1f dB", name.c_str(), expGains_[size_t(cur)] / 10.0, expGains_[size_t(j)] / 10.0);
                expWriteGain(cur, j, tgtIdx, "experimental DAB: pre-lock hot — " + o.log);
            }
            return true;
        }
        return expDab_.preHeld();   // ★ held: VibeAGC's acquisition would climb back into it; not held: VibeAGC's, as before
    }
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
    // ★★ remembered only once SETTLED: held 10 s, not cooling or on trial, peak under −8 dBFS, nothing on the rail
    {
        const auto ph = expDab_.phase();
        const bool steady = !expDab_.cooling() && (ph == vibeexpagc::DabClimb::Phase::Base || ph == vibeexpagc::DabClimb::Phase::Done);
        const int g = expDabSettle_.feed(t, expGains_[size_t(cur)], in.peakDbfs, in.clipPct, steady);
        if (g >= 0) {
            expDabBest_[blk] = g;
            expDabBestSave();
            LOGI("[AGC-EXP] dab %s: %.1f dB remembered for this block (settled 10 s, peak %.1f dBFS)", name.c_str(), g / 10.0, in.peakDbfs);
        }
    }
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

// ══ the DAB header's readout (EXP AGC's neighbour) and the once-a-minute A/B lines ══
double expTickAt_ = 0, expMinAt_ = 0, expDabFastAt_ = 0;
double expMinMer_ = 0; double expMinFib_ = 0; int expMinDabN_ = 0; uint32_t expMinAuIn0_ = 0, expMinAuBad0_ = 0; int expMinBlk_ = -1;
// DAB time to lock, per multiplex entry
int expDabBlk_ = -2; double expDabEnterAt_ = 0, expLockFic_ = -1, expLockAudio_ = -1; bool expLockLogged_ = false;

static std::string expBlockName(int b) {
    return b >= 0 && size_t(b) < vibedab::kBandIIICount ? std::string(vibedab::kBandIII[b].name) : std::string("?");
}
/** hwinfo's `agcExp` (RTL only — absent elsewhere, so no client draws EXP AGC on a radio it does nothing for). */
std::string expHwinfoJson() {
    if (!expRtl()) return std::string();
    return std::string(",\"agcExp\":{\"dabTightIf\":") + (expDabTight_.load() ? "1" : "0") + "}";
}

/** {"type":"agcexp","dabTightIf":0|1} — the owner's EXP AGC in the DAB header (adminGate'd by the caller). Live, and
 *  persisted (the key Setup writes), so a restart keeps it and Setup shows it. Anything else (the retired burst keys) is ignored. */
void expControl(const std::string& msg) {
    double v = 0;
    if (!jsonNum(msg, "dabTightIf", v)) return;
    expDabTight_.store(v != 0);
    applyAutoIf();
    LOGI("[AGC-EXP] owner: %s", msg.c_str());
    vsPersist(std::string("{\"dabTightIf\":") + (v != 0 ? "true" : "false") + "}");
    expTickAt_ = 0;   // ★ the readout goes out on the next tick, not in 2 s
    for (auto& pr : allSpecPeers()) sendHwInfo(pr.sock);
}

/** From the hotplug loop every 100 ms (cheap: nothing unless DAB runs on an RTL): the multiplex's lock times, the 2 s
 *  readout, the minute line — in BOTH settings, so off and on can be compared. Reads only: no gain, no filter. */
void expTick() {
    if (!expRtl() || !g_dabMode.load(std::memory_order_relaxed)) { expDabBlk_ = -2; expMinBlk_ = -1; return; }
    const double t = nowSecs();
    /* ★★ THE 0.5 s STEPS NEED A 0.5 s CALL: after the lock VibeAGC's tick (and so expDabGain from it) comes every 2 s. While the
     *  experiment already HOLDS the gain (VibeAGC's preconditions held when it took it) and a step may be due — the pre-lock
     *  trim, or a hot converter after the lock — it is also called from here, on this same hotplug thread. Nothing else. */
    if (expDabTight_.load(std::memory_order_relaxed) && (expDab_.preHeld() || expDab_.cooling() || g_dabChannel.load() != expDabGainBlk_
                                                         || (expDabOwn_ && g_adcPeakDbfs.load(std::memory_order_relaxed) > vibeexpagc::DabClimb::kPreHotDbfs))
        && t - expDabFastAt_ >= vibeexpagc::DabClimb::kPreStepS) {
        expDabFastAt_ = t;
        const int target = g_gainTarget.load(std::memory_order_relaxed);
        if (target >= 0 && g_vibeAgcRtlOn.load(std::memory_order_relaxed)) expDabGain(target);
    }
    const auto q = g_dab.quality();
    const int blk = g_dabChannel.load();
    // ── seconds from entering a multiplex to FIC sync and to the first good audio (100 ms resolution)
    if (blk != expDabBlk_) { expDabBlk_ = blk; expDabEnterAt_ = t; expLockFic_ = expLockAudio_ = -1; expLockLogged_ = false; }
    if (expLockFic_ < 0 && q.fibRate > 0.0f) expLockFic_ = t - expDabEnterAt_;
    if (expLockAudio_ < 0 && q.audioIn > q.audioBad) expLockAudio_ = t - expDabEnterAt_;
    if (!expLockLogged_ && (expLockAudio_ >= 0 || t - expDabEnterAt_ > 60.0)) {
        expLockLogged_ = true;
        LOGI("%s mode=dab-lock block=%s tightif=%d lockfic=%.1f lockaudio=%.1f gain=%.1f if=%.3f",
             vibeexpagc::kAbTag, expBlockName(blk).c_str(), expDabTight_.load() ? 1 : 0,
             expLockFic_, expLockAudio_, lastGainTenthDb / 10.0, g_tunerBwHz.load() / 1e6);
    }
    if (t - expTickAt_ < 2.0) return;
    expTickAt_ = t;
    if (blk != expMinBlk_) { expMinBlk_ = blk; expMinMer_ = 0; expMinFib_ = 0; expMinDabN_ = 0; expMinAuIn0_ = q.audioIn; expMinAuBad0_ = q.audioBad; expMinAt_ = t; }
    if (q.locked) { expMinMer_ += q.merDb; expMinFib_ += q.fibRate; ++expMinDabN_; }
    {
        char b[480];
        std::snprintf(b, sizeof b, "{\"type\":\"agcexp\",\"dabTightIf\":%d,\"mode\":\"dab\",\"gain\":%.1f,"
                      "\"dab\":{\"block\":\"%s\",\"locked\":%d,\"mer\":%.1f,\"fibOk\":%.3f,\"auDue\":%u,\"auBad\":%u,"
                      "\"lockFic\":%.1f,\"lockAudio\":%.1f,\"since\":%.1f,\"ifHz\":%d,\"ber\":%.4f,\"expGain0\":%.1f,\"expGain\":%.1f}}",
                      expDabTight_.load() ? 1 : 0, lastGainTenthDb / 10.0,
                      expBlockName(blk).c_str(), q.locked ? 1 : 0, q.merDb, q.fibRate, q.audioIn, q.audioBad, expLockFic_, expLockAudio_,
                      t - expDabEnterAt_, g_tunerBwHz.load(), q.mscBer, expDabFrom_ / 10.0, expDabNow_.load() / 10.0);
        const std::string j = b;
        for (auto& pr : allSpecPeers()) if (pr.sock && pr.sock->isOpen()) sendText(pr.sock, j);
    }
    if (t - expMinAt_ < 60.0) return;
    LOGI("%s mode=dab block=%s tightif=%d gain=%.1f if=%.3f mer=%.1f fibok=%.3f audue=%u aubad=%u lockfic=%.1f lockaudio=%.1f expclimb=%d",
         vibeexpagc::kAbTag, expBlockName(expMinBlk_).c_str(), expDabTight_.load() ? 1 : 0, lastGainTenthDb / 10.0, g_tunerBwHz.load() / 1e6,
         expMinDabN_ ? expMinMer_ / expMinDabN_ : -1.0, expMinDabN_ ? expMinFib_ / expMinDabN_ : -1.0,
         q.audioIn - expMinAuIn0_, q.audioBad - expMinAuBad0_, expLockFic_, expLockAudio_, expDabNow_.load() >= 0 ? 1 : 0);
    expMinAuIn0_ = q.audioIn; expMinAuBad0_ = q.audioBad; expMinMer_ = 0; expMinFib_ = 0; expMinDabN_ = 0;
    expMinAt_ = t;
}
