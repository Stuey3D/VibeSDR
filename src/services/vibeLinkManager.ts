/* ★★★ VibeServer's OWN copy of the connection meter / rate controller (2026-09-22) — see
 *  VibeServerWsClient.ts. Began identical to linkManager.ts, which is now UberSDR's. A change for
 *  one server type is made in its own file; a change for both is made twice, on purpose. */
// ADAPTIVE WATERFALL RATE — one controller, every backend.
//
// A DIRECT PORT of the wrist's `spike/WristSDR/WristSDR/LinkManager.swift`, which has been
// field-validated on Bluetooth against real servers. The constants below are MEASURED, not chosen,
// and every ★ note records something that was got wrong first. Port faithfully; do not "improve"
// the numbers without new measurements, and keep the two files in step.
//
// Ask the server for fewer waterfall frames when the link cannot carry them, and step back up when
// it recovers. The waterfall interpolates onto its own render clock, so a lower frame rate costs
// TIME RESOLUTION, not scroll smoothness — which is the whole reason this is a good trade. A
// stuttering link is visible and ugly; a slower one mostly is not.
//
// Every backend has the same shape (a rate lever and a 1s frame counter) and a different ladder, so
// the policy lives here once and each client supplies only its own rungs. Measured rates:
//
//   UberSDR    `set_rate` divisor 1/2/3  →  10 / 5 / 3.3 fps   (12.4 / 6.1 / 4.2 KB/s)
//   KiwiSDR    `wf_speed`  4/3/2         →  23 / 13 / 5  fps
//   VibeServer `fftRate`   20/10/5       →  20 / 10 / 5  fps
//   OpenWebRX  — no lever at all; fps/fft_fps/fft_size are ignored. No LinkManager.

import { capLadder } from '../assets/wfSpeedCap.ts';

/** What the user asked for. Not a boolean, because "slow on purpose" and "slow because the link is
 *  bad" are different states that must look different in the UI. */
export type LinkMode = 'full' | 'adaptive' | 'lowData';

/** TEMPORARY on-screen diagnostic — read it in the menu, under LINK.
 *  MEASURE, DON'T REASON: four wrong single-cause explanations in a row tonight
 *  is the signal to stop inferring and print what the controller is doing. */
export const linkDebug = { line: '—' };

export const LADDERS: Record<string, number[]> = {
  // ★★ V12 2026-10-30: no 3.3 rung — the incoming rate never goes below 5 (wfSpeedCap.ts DATA_FLOOR_FPS; Stuart: "We
  //    need a minimum of 5FPS incoming for the spectrum to feel smooth still"). set_rate ÷3 is never sent now.
  ubersdr:    [10, 5],
  vibeserver: [20, 10, 5],
  kiwi:       [23, 13, 5],
};

/** Degrade fast, recover slow — asymmetric on purpose. A wrong step DOWN costs a little time
 *  resolution nobody notices; a wrong step UP costs a visible stutter. */
const DEGRADE_AFTER = 3;    // seconds below starveRatio
const RECOVER_AFTER = 20;   // seconds above healthyRatio, AFTER a real failure
/** ★★ 12-20 A LINK THAT KEEPS FAILING AT THE HIGHER RATE IS ASKED LESS OFTEN (Stuart: "yes add the longer wait"). A link that
 *  carries 5 but never 10 was tried at 10 every ~30 s, a few seconds of stutter each time. Each try that fails within
 *  TRY_PROVEN seconds doubles the wait for the next: 20 → 40 → 80. One that lasts puts it back to 20. */
const RECOVER_MAX = 80;
const TRY_PROVEN = 60;

/**
 * ★ THE FIRST CLIMB IS NOT A RECOVERY, so it does not deserve the same caution.
 *
 * RECOVER_AFTER is 20s because stepping up after a genuine failure risks re-triggering it —
 * oscillation is worse than staying low. But at connect we have not failed; we are simply being
 * careful, and 20s of deliberately-throttled waterfall on a perfectly good link is a poor first
 * impression.
 *
 * ★★ BUT NOT TOO SHORT — IT MUST OUTLAST THE CONNECT BURST. Servers dump a backlog on connect and
 *    MEASURED it is large: the same Kiwi read 22 KB/s over a window starting at connect and
 *    4.5 KB/s once ~5s of settle was discarded. That burst is dangerous precisely because it looks
 *    GOOD — a short probe would climb on the strength of data the link was never really carrying,
 *    arriving at full rate just as the burst ends. 8s clears the measured spike with margin.
 */
const FIRST_CLIMB_AFTER = 8;

const STARVE_RATIO  = 0.6;
const HEALTHY_RATIO = 0.85;

/**
 * ★ `framesPerSec` is an INTEGER COUNT in a 1s window, and that quantisation is brutal at low
 * rungs: at 5fps one late frame gives 4/5 = 0.80, which lands in the hold band and resets the
 * healthy counter. A single late frame per second therefore blocks recovery FOREVER — the ladder
 * holds a lower rung on a link that is actually fine (observed on-wrist, UberSDR, 2026-07-19).
 * Averaging over several seconds turns ±1 frame from ±20% into ±4%. Starvation still uses the
 * instantaneous value, so stepping DOWN stays fast.
 */
const RECOVERY_WINDOW = 5;
/** Seconds ignored after a rung is applied, while the server reaches the new rate. */
const WARMUP_TICKS = 3;

export class LinkManager {
  /** Expected fps at each rung, rung 1 (full rate) first. The LAST rung is the adaptive floor. */
  private ladder: number[];
  /** The deepest rung a USER may pin via Low Data. Rungs below it are ADAPTIVE-ONLY — UberSDR's
   *  3.3fps rung is jerky and reserved for a genuinely poor connection, never a user preference.
   *  Stuart: "low data rate minimum is 5fps as the interpolation can hide that." */
  private lowDataRung: number;
  private apply: (rung: number, fps: number) => void;
  private mode: LinkMode;
  /** ★ V12 a listener ceiling (userCapFps — set by the speed keys until 2026-10-30, which are display only now; unused, kept generic): the backend's own ladder and Low Data rung, before any ceiling —
   *  so a ceiling can be LIFTED again (the cap chosen off, or the owner raising maxFftRate), not only ever clamp down. */
  private readonly baseLadder: number[];
  private readonly baseLowDataRung: number;
  /** The owner's ceiling from hwinfo (0 = none yet). */
  private serverMax = 0;
  /** The listener's waterfall-speed ceiling, fps: MINIMUM 2, LOW 5, ECO 10, 0 = none (wfSpeedCap.capLadder). */
  private userCap = 0;

  /** The rate actually requested (1 = full). Includes a user-pinned Low Data floor. */
  rung = 1;
  /** How far the CONTROLLER has had to back off. Stays 1 in Low Data mode: a rate the user chose is
   *  a preference, not a symptom, and must never light the link indicator red. */
  adaptiveRung = 1;
  /** ★ STILL WORKING OUT WHAT THIS LINK CAN CARRY. True from connect until the rate is DECIDED —
   *  either by climbing (the link proved good) or by starving (it proved poor). The UI draws an
   *  indeterminate indicator meanwhile, because that is the truth: a settled bar count we have not
   *  earned would be a guess dressed as a measurement. Only meaningful in adaptive mode. */
  settling: boolean;

  private starvedSecs = 0;
  private healthySecs = 0;
  private recent: number[] = [];
  /** Has this session ever genuinely starved? Distinguishes "cautious start" from "recovering". */
  private everStarved = false;
  /** Seconds of health the next climb needs after a failure, and whether the current rung is such a climb, still unproven. */
  private recoverAfter = RECOVER_AFTER;
  private trying = false;
  /** Has this link EVER met the healthy bar? Until it has, a shortfall is more
   *  likely the server still reaching the rate we just asked for than a verdict
   *  on the link. */
  private everHealthy = false;
  /** Ticks since the current rung was applied — the warm-up window. */
  private sinceApply = 0;

  /**
   * ★★ START IN THE MIDDLE, EARN THE TOP. Connection setup is the most fragile moment there is —
   *    handshake, buffers filling, DSP spinning up, audio starting — and asking for the MAXIMUM
   *    frame rate exactly then is what tips a marginal link over.
   *
   *    So open on the middle rung and climb only once the link has proved it can carry it. The cost
   *    is nearly nothing: the waterfall interpolates regardless, so a lower rate still SCROLLS
   *    smoothly — what you briefly lose is time resolution, not fluidity. It also makes the
   *    indicator honest from the first second.
   *
   * ★★ THE USER'S CHOICE OUTRANKS THE CAUTIOUS START COMPLETELY. Auto Link Management off means
   *    off — opening throttled on a link the user told us not to manage is worse than the stutter
   *    it avoids. Low Data likewise opens on its pinned rung. Only 'adaptive' gets the mid start.
   */
  constructor(opts: {
    ladder: number[];
    lowDataRung: number;
    mode: LinkMode;
    startRung?: number;
    /** V12: the waterfall-speed ceiling in fps (MINIMUM 2 / LOW 5 / ECO 10; 0 or absent = none). */
    userCapFps?: number;
    apply: (rung: number, fps: number) => void;
  }) {
    this.baseLadder = opts.ladder.slice();
    this.baseLowDataRung = Math.min(Math.max(1, opts.lowDataRung), opts.ladder.length);
    this.userCap = opts.userCapFps && opts.userCapFps > 0 ? opts.userCapFps : 0;
    ({ ladder: this.ladder, lowDataRung: this.lowDataRung } = this.computeLadder());
    this.apply = opts.apply;
    this.mode = opts.mode;

    if (opts.mode === 'full') this.rung = 1;
    else if (opts.mode === 'lowData') this.rung = this.lowDataRung;
    else {
      // ★ NEVER OPEN ON THE BOTTOM RUNG: "we don't want everything looking garbage as that gives a
      //   bad first impression" — so the cautious start is at most one rung above the floor.
      const start = opts.startRung ?? 2;
      this.rung = Math.min(Math.max(1, start), Math.max(1, this.ladder.length - 1));
    }
    this.adaptiveRung = opts.mode === 'adaptive' ? this.rung : 1;
    this.settling = opts.mode === 'adaptive';
  }

  /** The fps this rung is expected to deliver — for seeding the waterfall's cadence. */
  get expectedFps(): number { return this.ladder[this.rung - 1] ?? 0; }

  /**
   * Call once a second with the observed frame rate. `settled` is false while a tune/zoom
   * re-subscription is in flight — frames legitimately pause there and it must not read as a bad
   * link. `live` is false when there is no working session to judge.
   */
  /** Change the user mode LIVE (Auto / Full / Low Data). Applies the pinned rung immediately so the
   *  rate change is felt at once rather than only on the next tick. Was never wired — toggling Low
   *  Data updated the client field but not the running controller, so it stayed at the adaptive rate
   *  (Stuart 2026-07-24: Low Data ignored, held 10fps). */
  setMode(mode: LinkMode): void {
    if (this.mode === mode) return;
    this.mode = mode;
    // FORCE the apply. The wire may already disagree with our rung: the adaptive start opens at
    // rung 2 WITHOUT applying (the server sits at its default divisor 1 = full rate), so toggling
    // Low Data while rung is still 2 would hit set()'s rung-unchanged guard and NEVER send the
    // divisor — the controller thinks it is at 5fps while the wire holds 10 (Stuart 2026-07-24,
    // "the FPS always climbs back to 10, like we aren't sending the divisor").
    if (mode === 'full')          this.set(1, false, true);
    else if (mode === 'lowData')  this.set(this.lowDataRung, false, true);
    else                          this.settling = true;   // adaptive: re-evaluate from here
  }

  tick(fps: number, live: boolean, settled: boolean): void {
    // ★ The BACKEND's ladder, not the capped one: under LOW a VibeServer's ladder is the single rung [5] (MINIMUM [2]), and a
    //   pinned mode must still re-assert it every tick (the early return used to mean only "no lever at all").
    if (this.baseLadder.length <= 1) return;      // backend has no lever (OWRX)

    // Pinned modes RE-ASSERT every tick (force), not just on a rung change. The app has other code
    // paths that write the rate directly — idle-wake / markInteract call client.setRate(1) — and
    // those desync us: the wire goes to divisor 1 (10fps) while our rung still reads 2, so a plain
    // set() early-returns and never corrects it. Forcing the apply each second means nothing can
    // hold a pinned mode off its rate for more than ~1s (Stuart 2026-07-24: Low Data held 5fps for
    // ~30s then a wake knocked it back to 10 and it stuck).
    if (this.mode === 'full')    { this.set(1, false, true); return; }
    if (this.mode === 'lowData') { this.set(this.lowDataRung, false, true); return; }  // pinned by choice

    if (!live) return;
    if (!settled) { this.starvedSecs = 0; return; }

    const expected = this.ladder[this.rung - 1];
    const ratio = expected > 0 ? fps / expected : 1;
    linkDebug.line = `${this.mode} r${this.rung}/${this.ladder.length}`
      + ` [${this.ladder.join('/')}] want${expected} got${fps.toFixed(0)}`
      + ` ${(ratio * 100).toFixed(0)}%`;

    this.recent.push(fps);
    if (this.recent.length > RECOVERY_WINDOW) this.recent.splice(0, this.recent.length - RECOVERY_WINDOW);
    const avg = this.recent.length ? this.recent.reduce((a, b) => a + b, 0) / this.recent.length : fps;
    const avgRatio = expected > 0 ? avg / expected : 1;

    // ★ WARM-UP. A rate change does not take effect instantly — the server has to
    // ramp to it — so the first couple of seconds after applying a rung measure
    // the RAMP, not the link. Counting them made a cold start look like a failing
    // connection every single time.
    this.sinceApply++;
    if (this.trying && this.sinceApply >= TRY_PROVEN) { this.trying = false; this.recoverAfter = RECOVER_AFTER; }   // it lasted
    if (this.sinceApply <= WARMUP_TICKS) { this.starvedSecs = 0; return; }

    /* ★★★ A SERVER THAT CANNOT GO FASTER IS NOT A LINK THAT IS STARVING.
     *
     *  The Pi 2 is asked for 20 fps, is CPU-bound at about 7.8, and says so in its own log:
     *  "SPEC RATE: emitting 7.8 fps, asked 20.0 (39% of target)". This controller saw 39%, called
     *  it starvation and walked down the ladder — and the shortfall did not improve, because the
     *  bottleneck was never the network. The user lost the frames the server COULD have sent, and
     *  the bars went red on a link with nothing wrong with it (Stuart, 2026-09-24: "on my server
     *  with absolutely perfect stats… its a steady 8 it never tries for more").
     *
     *  ★★ THE TELL IS STEADINESS. A congested link delivers erratically — bursts, stalls, a
     *     spread of arrival rates. A server at its ceiling delivers the SAME number every second.
     *     So a shortfall that barely moves is a ceiling, and the honest response is to accept it:
     *     asking for less would not gain a single frame, and it would throw some away.
     *  ★ Measured over the recent window this controller already keeps. Spread rather than
     *    variance: it is the same arithmetic the meter's median uses, and it needs no tuning
     *    constant beyond "how close is close". */
    const steadyShortfall = (() => {
      if (this.recent.length < 5) return false;
      const lo = Math.min(...this.recent), hi = Math.max(...this.recent);
      const mid = (lo + hi) / 2;
      return mid > 0 && (hi - lo) / mid < 0.25;      // within ±12% of itself: a ceiling, not a link
    })();
    if (ratio < HEALTHY_RATIO && steadyShortfall) {
      /* ★ Hold, and stop counting it against the link. The rung stays where it is: the server is
       *  already giving everything it has, and a lower request cannot produce more.
       *  ★★★ BELOW HEALTHY, NOT ONLY BELOW STARVE — AND THE BARS ARE TOLD. This used to fire only
       *      under 60 %. The controller OPENS on the middle rung (10 fps) by design, and a 32-bit
       *      server's 7.8 fps ceiling is 78 % of that: above starve, below healthy, so it never
       *      climbed and never starved — it held rung 2 for the whole session, and the bars are
       *      drawn from the rung, so a punctual, perfectly healthy link showed 2 of 3 for ever
       *      (Stuart, 2026-09-28, Pi 2 and Sony TV; the 64-bit servers showed 3). A steady shortfall
       *      is the SERVER's ceiling, so the rung says nothing about the link: unless this link has
       *      genuinely starved, report no back-off. The rung itself stays put — asking a 32-bit box
       *      for more would only add FFT work for frames it cannot deliver. */
      this.starvedSecs = 0; this.healthySecs = 0;
      this.settling = false;                          // decided: this is the server's ceiling
      if (!this.everStarved) this.adaptiveRung = 1;
      linkDebug.line += ' — server ceiling, holding';
      return;
    }
    if (ratio < STARVE_RATIO) {
      this.starvedSecs++; this.healthySecs = 0;
      if (this.starvedSecs >= DEGRADE_AFTER && this.rung < this.ladder.length) {
        // ★★ ONLY A LINK THAT WAS ONCE HEALTHY CAN BE JUDGED POOR.
        //
        // everStarved latches forever and switches recovery from 8s per rung to
        // 20s of SUSTAINED health. One transient at connect — dongle spinning up,
        // the audio socket landing, the first rate applied — therefore condemned
        // the whole session: the controller walked to the floor and could not
        // climb back, because any small dip reset the 20s counter. Stuart found it
        // by accident: BACKGROUNDING the app fixed it, because that builds a fresh
        // controller. A reconnect "fixing" a link problem means the state is
        // stuck, not the link.
        if (this.everHealthy) this.everStarved = true;
        this.settling = false;     // decided: this link is poor
        if (this.trying) { this.trying = false; this.recoverAfter = Math.min(RECOVER_MAX, this.recoverAfter * 2); }   // a failed try
        this.set(this.rung + 1, true);
        this.starvedSecs = 0;
      }
    } else if (avgRatio >= HEALTHY_RATIO) {
      this.healthySecs++; this.starvedSecs = 0;
      this.everHealthy = true;
      const needed = this.everStarved ? this.recoverAfter : FIRST_CLIMB_AFTER;
      if (this.healthySecs >= needed) {
        this.settling = false;     // decided: we know what this link will carry
        if (this.rung > 1) { this.trying = this.everStarved; this.set(this.rung - 1, true); this.healthySecs = 0; }
      }
    } else {
      this.starvedSecs = 0; this.healthySecs = 0;   // in between — hold this rung
      /* ★★★ HOLDING IS A DECISION TOO, AND NOT SAYING SO LEFT THE METER SWEEPING FOR EVER.
       *     `settling` was cleared on only TWO of the three outcomes — judged poor, and judged
       *     healthy. A link whose ratio sits BETWEEN starve (0.60) and healthy (0.85) takes this
       *     branch every tick and took it with `settling` still true, so the bars animated
       *     1-2-3-3-2-1 for the whole session. Stuart, 2026-09-21: "connection meter is still
       *     fucked and can never settle" — which is the literal behaviour, not a figure of speech.
       *  ★★★ AND THE DEAD BAND IS WHERE ORDINARY LINKS LIVE. Measured from his own screenshots:
       *      the Mac showing 6 fps against rung 1's expected 10 is a ratio of exactly 0.60 — not
       *      BELOW starve, so not poor; nowhere near healthy. POWER SAVE deliberately slows the
       *      spectrum, so a power-saving client parks in this band and stays there.
       *  ★★ The sweep means "still working out what this link will carry" (see startSettleSweep).
       *     Past warm-up, a rate that is neither starving nor climbing IS the answer: this rung is
       *     what the link carries. The animation has to stop, or it says "asking" for ever.
       *  ★ Only here, after the warm-up return above — the ramp after a rate change must still be
       *    allowed to look unsettled. */
      this.settling = false;
    }
  }

  /** Re-assert the current rung — call after a reconnect, where the server starts at its default. */
  reassert(): void {
    // ★ Rung 1 is the server's default only when no ceiling of OURS lowered it — under LOW rung 1 is 5 fps (MINIMUM 2), and a
    //   reconnected server would otherwise sit at its own full rate with nothing to tell it otherwise.
    if (this.rung !== 1 || this.ladder[0] < this.baseLadder[0]) this.apply(this.rung, this.ladder[this.rung - 1]);
  }

  /** Apply the current rung UNCONDITIONALLY, including rung 1.
   *
   *  ★★ A controller must never measure against a rate it has not ASKED FOR.
   *  reassert() skips rung 1 on the assumption that the server is already at its
   *  default — fine after a reconnect, false after the ladder is REBUILT
   *  underneath a live connection (see UberSDRClient's hwinfo handler). There the
   *  server sits at whatever the previous controller requested while the new one
   *  expects its own rung, reads the difference as starvation, and steps DOWN —
   *  so it starts mid-ladder and can only ever go the wrong way. */
  forceApply(): void { this.apply(this.rung, this.ladder[this.rung - 1]); }

  /**
   * ★ THE OWNER'S CEILING IS NOT A FAILURE. A server may cap its frame rate (VibeServer's
   * `maxFftRate`). Without this the controller asks for 20, receives the permitted 10, reads
   * 10/20 = 0.5 as starvation and steps down forever chasing a limit it can never reach — landing
   * at the floor on a perfectly good link. Clamping the LADDER instead means the top rung simply
   * becomes what the owner allows, and the ratios are honest again.
   */
  applyServerCeiling(maxFps: number): void {
    if (!(maxFps > 0)) return;
    this.serverMax = maxFps;
    if (!this.rebuild()) return;
    this.rung = Math.min(this.rung, this.ladder.length);
    this.recent = [];
    this.apply(this.rung, this.ladder[this.rung - 1]);
  }

  /** The ladder from the backend's own rungs: the owner's ceiling (rung INDEX kept for Low Data, as it always was),
   *  then a listener ceiling, if any (wfSpeedCap.capLadder — Low Data keeps its RATE, so 5 stays 5). */
  private computeLadder(cap = this.userCap): { ladder: number[]; lowDataRung: number } {
    let ladder = this.baseLadder.slice();
    if (this.serverMax > 0) {
      const clamped = ladder.map(f => Math.min(f, this.serverMax));
      // Rungs that collapse onto the same rate are no longer distinct steps; keep one of each.
      ladder = clamped.filter((f, i) => i === 0 || f < clamped[i - 1]);
    }
    return capLadder(ladder, Math.min(this.baseLowDataRung, ladder.length), cap);
  }

  /** Recompute the ladder; true when it (or the Low Data rung) actually changed. */
  private rebuild(): boolean {
    const next = this.computeLadder();
    if (next.lowDataRung === this.lowDataRung && next.ladder.length === this.ladder.length
        && next.ladder.every((f, i) => f === this.ladder[i])) return false;
    this.ladder = next.ladder;
    this.lowDataRung = next.lowDataRung;
    return true;
  }

  /** The current ladder, full rate first — for tests and the debug line. */
  get rungs(): readonly number[] { return this.ladder; }
  /** The server's OWN top rate as this controller knows it — the backend's top rung under the owner's ceiling, before
   *  the listener's cap. What NATIVE asks for; the base of the waterfall-speed buttons' live numbers. */
  get nativeFps(): number { return this.computeLadder(0).ladder[0] ?? 0; }

  /**
   * ★★★ V12 A LISTENER CEILING, LIVE (built for the speed keys 2026-10-28; since 2026-10-30 they are display only and nothing sets it — the DATA control is the link mode). A CEILING on this
   * controller, not a mode: Auto keeps managing the link underneath it, Full is capped to it, Low Data keeps its rate.
   * Applied at once in every mode — the point is that the SERVER sends fewer frames, so the request goes out now.
   * ★ LIFTING it in Auto re-opens like a fresh connect — on the middle rung, earning the top — rather than sitting
   *   at 5 for 8-20 s, or leaping straight to full rate on a link nobody has measured at that rate.
   */
  setUserCap(capFps: number): void {
    const cap = capFps > 0 ? capFps : 0;
    if (this.userCap === cap) return;
    const lifted = cap === 0 || (this.userCap > 0 && cap > this.userCap);
    const wasFps = this.ladder[this.rung - 1] ?? 0;
    this.userCap = cap;
    this.rebuild();
    if (this.mode === 'full')         this.set(1, false, true);
    else if (this.mode === 'lowData') this.set(this.lowDataRung, false, true);
    else if (!lifted) {
      // Keep any back-off the link has earned: the rung at or below the rate we were on (5 stays 5).
      const i = this.ladder.findIndex(f => f <= wasFps);
      const r = i >= 0 ? i + 1 : 1;
      this.set(r, r > 1, true);
    } else {
      this.settling = true;
      this.set(Math.max(1, this.ladder.length - 1), true, true);
    }
  }

  private set(r: number, adaptive: boolean, force = false): void {
    const clamped = Math.min(Math.max(1, r), this.ladder.length);
    this.adaptiveRung = adaptive ? clamped : 1;
    if (clamped === this.rung && !force) return;
    this.rung = clamped;
    this.starvedSecs = 0; this.healthySecs = 0; this.sinceApply = 0;
    this.recent = [];       // the old rung's counts say nothing about the new one
    this.apply(clamped, this.ladder[clamped - 1]);
  }
}
