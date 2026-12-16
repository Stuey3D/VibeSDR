// ── Mobile control card ──────────────────────────────────────────────────────
// An HTML port of the phone app's control layout (src/components/ControlsBar.tsx), used at
// every width — the web client's only control surface. CSS handles the arrangement (pads flank
// the pill when wide, flow under it when narrow); this module only wires behaviour.
//
// ★★ WHAT CAME FROM WHERE. The CONTROL SET and their ORDER come from ControlsBar.tsx as
// it is today — not from screenshots/ and not from the PocketUberSDR skin, both of which
// are older than the app and show a different set. What DID carry over from the skin is
// the FEEL of the drums: weighted, draggable, and they coast. That is Stuart's own design
// (PocketUberSDR, MIT) and the thing users recognise; the skin itself was UberSDR-only, so
// none of its UberSDR-specific controls (chat, share, VTS) are ported.
//
// ★ The drums are the protected part of the design — see the app's README: "Two large
// weighted drums with real inertia. Spin them, flick them, let them coast. It feels like
// tuning a radio, because that's what it's modelled on."

import { sizeIsland, syncReads } from './deckStatus';   // ★★ b101 one island size (the shared-tuner banner's)
import { SIGID_HOME } from '../../../src/services/dialChat';
import { pushBack } from './gamepad';
import { peakTickOn, sigBarAdcOvlCss, sigBarCss, sScaleNorm, SIG_BAR_ZONES_DB, zonesWithEdge } from '../../../src/constants/sigBar';
import { lazyModule } from './lazy/lazyModule';
/** ★★ b100 main.ts split: the CW TERMS GUIDE (and the dictionary it searches, src/utils/cwVocab) comes when it is opened. */
const cwGuideMod = lazyModule(() => import('./cwGuide'), 'the CW terms guide');
import { dabLabelWithGain } from '../../../src/utils/dabGainStage';   // ★★ 12-16 the label while the gain settles — one rule with the app
import { QRZ_HOME, QRZ_SIGN_IN_NOTE } from '../../../src/utils/cwFormat';
import { DAB_SEARCHING, type DabQuality } from '../../../src/utils/dabQuality';
import { DRM_SEARCHING, drmBoxReading, type DrmQuality } from '../../../src/utils/drmQuality';
import { setModeLabel } from './modeIconDom';   // ★ V12 mode icons
import { modeIconSvg } from '../../../src/utils/modeIcons';
import type { SatDopBadge } from '../../../src/services/satellites';
import { modeLegend, isAmSync, AM_SYNC_NAME } from '../../../src/services/amSync';
import { FREEDV_LABEL, FREEDV_NAME } from '../../../src/services/freedv';
import { M17_NAME } from '../../../src/services/m17';
import { DVSIG_LABEL, DVSIG_NAME } from '../../../src/services/dvsig';

/** A demodulator's key legend: amSync.ts's (SAM-U, ECSS-L, AM-ST … everything else upper-cased), with FreeDV written as
 *  its own name ("FreeDV", not "FREEDV"). The page's one legend — the picker, the card's chip and Now Playing use it. */
/** ★★ A TEF6686 (tefUi.ts): its two modes are its two bands, written as the receiver writes them — FM and AM, not WFM. */
let fmLegend = false;
export function setFmLegend(on: boolean) { fmLegend = on; }
export function modeLegendWeb(mode: string): string {
  if (fmLegend && mode === 'wfm') return 'FM';
  return mode === 'freedv' ? FREEDV_LABEL : mode === 'dvsig' ? DVSIG_LABEL : modeLegend(mode);
}

/** The reading box's own tooltip (DRM swaps in the decoder's explanation while it is on — paintDab). */
const SNR_TITLE = 'Signal reading: SNR / S-meter / dBFS';

/** ★★ V12 beta25 — the DC spike, explained for listeners (the app's ModeSelector carries the same words). */
export const DC_SPIKE_EXPLAINED =
  'Your radio converts the frequency it is tuned to down to zero hertz (DC). Small imperfections in the radio \u2014 its ' +
  'own oscillator leaking through and tiny offsets in its electronics \u2014 leave a steady level there, which shows as a ' +
  'spike at that exact frequency whatever is on air. It is not a real signal. VibeServer tunes the radio 15 kHz away from ' +
  'what you are listening to, and in free tuning it moves the radio\u2019s centre out of the way if you tune onto the spike.';

export type MobileDeps = {
  /** ★★ The RECEIVER's clock: its UTC offset (minutes) and zone abbreviation, null until the server says
   *  (an older build) — then the deck shows the browser's time as before. */
  serverClock?: () => { offsetMin: number; abbr: string } | null;
  /** Tune by a signed number of STEPS (not Hz) — the caller owns step size and clamping. */
  nudgeSteps: (steps: number) => void;
  /** ★ Tap = one step, hold = main.ts's accelerating sweep, paced on the receiver's own answer to
   *  each tune (attachHoldSweep). Owned there so the pacing has ONE implementation. */
  holdSweep: (el: HTMLElement, tap: () => void) => void;
  /** spec.zoomBy — a MAGNIFICATION factor, not a span multiplier: >1 zooms IN (narrower
   *  span, more detail), <1 zooms OUT. Reading it the other way round is what once got the
   *  − and + buttons swapped. */
  zoomBy: (factor: number) => void;
  /** Current dial frequency in Hz, or null before the first tune. */
  freqHz: () => number | null;
  /** ★★ THE UNIT THE USER CHOSE in the frequency panel, and the readout it produces. The card
   *  used to decide for itself (kHz below 10 MHz, MHz above), so picking kHz in the entry popup
   *  changed the popup and nothing else. The rule: "the unit chosen in the entry popup also drives
   *  the readout, so the two always agree — a dial reading MHz while you type kHz is how people
   *  mis-tune by a factor of a thousand." */
  /** `chan`: the airband channel's small line (spacing / true frequency / name) — absent elsewhere. */
  freqText: () => { main: string; fine: string; unit: string; chan?: string; satDop?: SatDopBadge | null } | null;
  mode: () => string;
  /** Formatted step label for the step button, e.g. "1k". */
  stepLabel: () => string;
  /** Open the step ladder as a popup, anchored to the element the user tapped. */
  openStepMenu: (anchor: HTMLElement) => void;
  /** 0..1 level for the pill's gradient, plus the three readings the meter can show. */
  signal: () => { level: number; snr: number; dbfs: number; sUnit: string;
                  /** ★ 12-02 the peak-hold tick's position on the bar (0..1), as the app draws it. Absent = no tick. */
                  peak?: number;
                  /** ★★★ b101 the overload edge on the bar's calibrated S scale (sig.ovlDbfs + cal — sigBar.ts ovlEdgeDb).
                   *  Absent = the fixed S9+40 edge (an older server, an Icom). */
                  ovlEdgeDb?: number;
                  /** ★★★ b101 the converter overloaded (sig.adcOvl, held SIG_BAR_ADC_OVL_HOLD_MS): the bar goes overload red. */
                  adcOvl?: boolean;
                  sqlNorm: number; sqlClosed: boolean;
                  /** ★ A reading that overrides the SNR/S/dBFS cycle — an Icom's own S-meter ("S7", "S9+20", "TX"),
                   *  where SNR and dBFS would be figures off SPEC bins that are relative to the radio's REF. */
                  text?: string };
  openFreqEntry: () => void;
  /** The demodulators this client offers, and a setter. Drives the mode picker. */
  modes: () => string[];
  setMode: (m: string) => void;
  /** ★ Drawn under the modes in the picker in place of the bandwidth sliders, when present — an Icom's FIL1/2/3
   *  (the radio's filters ARE its bandwidth; continuous sliders would offer widths it does not have). */
  modeExtra?: () => HTMLElement | null;
  openMenu: () => void;
  openAudio: () => void;
  openDecoders: () => void;
  /** ★★ V12 beta25: true while FREE tuning shows the red "DC Spike" label on screen — the mode picker then offers a
   *  "WHAT IS THE DC SPIKE?" key with a short explanation for listeners. Absent / false = no key. */
  dcSpikeOnScreen?: () => boolean;
  /** ★★ V12 EXPORT FOR ANALYSIS (analysisExport.ts): the key beside SIGNAL ID WIKI — drawn only while ok(). */
  exportAnalysis?: { ok: () => boolean; start: () => void };
  /** ★ The one decoder left when the owner has blocked all the others (and the spots) — drawn
   *  here in place of DECODERS… so a single button does not hide behind a door. See main.ts. */
  soleDecoder: () => { id: string; label: string; on: boolean; press: () => void } | null;
  /** ★ False when the owner has switched off every decoder and the spot list — the DECODERS…
   *  entry is then left out rather than opening an empty panel. */
  anyDecoderLeft: () => boolean;
  /** ★★★ DAB, WHICH IS NOT AN SDRMode AND SO CANNOT COME THROUGH modes(). It replaces the whole
   *  chain rather than filtering a channel out of it, so it is offered here as its own entry —
   *  and ONLY where the server says the receiver can reach a multiplex.
   *  ★ It was once added to the retired desktop bar's mode row alone, where nobody could see it
   *    (Stuart, 2026-09-04: "cant see the dab button"). There is one picker now: this one. */
  dabCapable: () => boolean;
  dabOn: () => boolean;
  /** ★★★ The DAB reception verdict (src/utils/dabQuality.ts) — null before a multiplex's first report. */
  dabQuality?: () => DabQuality | null;
  /** ★ 12-12 the DAB gain's stage for the signal line ("Setting the gain…"), '' when there is nothing to say. */
  dabGainLine?: () => string;
  /** ★★★ V12 DRM's reception verdict (src/utils/drmQuality.ts): the same bar, in DRM — the decoder's verdict and its own
   *  SNR, never the passband's (which read 42 dB on a signal the decoder measured at 17–20). Absent on an older page. */
  drmOn?: () => boolean;
  drmQuality?: () => DrmQuality | null;
  toggleDab: () => void;
  /** ★★ ADS-B (V12) — a whole-radio mode like DAB, offered beside it. null = an older server (no entry);
   *  ok false = drawn DISABLED with the server's reason, never hidden (docs/v12/ADSB.md). */
  /** ★★★ beta96 AIR & SEA LIVE — one key for every air / sea whole-radio mode (null = none reachable: no key). */
  airSeaCap?: () => { ok: boolean; why: string } | null;
  airSeaOn?: () => boolean;
  toggleAirSea?: () => void;
  adsbCap: () => { ok: boolean; why: string } | null;
  adsbOn: () => boolean;
  toggleAdsb: () => void;
  /** ★ ISM (V12): null = not offered on this radio (no control at all); ok false = greyed with the reason. */
  ismCap: () => { ok: boolean; why: string } | null;
  ismOn: () => boolean;
  toggleIsm: () => void;
  /** ★ NDB (V12): null = this radio reaches no LF (no control at all); ok false = greyed with the reason. */
  ndbCap: () => { ok: boolean; why: string } | null;
  ndbOn: () => boolean;
  toggleNdb: () => void;
  /** ★ AIS (V12): null = not offered on this radio (it cannot reach 162 MHz); ok false = greyed with the reason. */
  aisCap: () => { ok: boolean; why: string } | null;
  aisOn: () => boolean;
  toggleAis: () => void;
  /** ★★★ beta96 MARITIME — AIS + DSC channel 70 from one wide capture: null = not offered on this radio (no key at all). */
  marCap?: () => { ok: boolean; why: string } | null;
  marOn?: () => boolean;
  toggleMar?: () => void;
  /** ★ V12 the aircraft datalink (ACARS / VDL2) — AIS's three states. */
  avCap?: () => { ok: boolean; why: string } | null;
  avOn?: () => boolean;
  toggleAv?: () => void;
  /** ★ V12 radiosondes (RS41) — the same three states. */
  sdCap?: () => { ok: boolean; why: string } | null;
  sdOn?: () => boolean;
  toggleSd?: () => void;
  /** ★ V12 the VOR / ILS map (docs/v12/VOR-MAP.md) — NDB's three states: null = this radio cannot tune 108–118 MHz. */
  vmCap?: () => { ok: boolean; why: string } | null;
  vmOn?: () => boolean;
  toggleVm?: () => void;
  /** ★ V12 satellites — not a whole-radio mode: opens the picker (passes, sky track, DOPPLER). Absent = no entry. */
  satCap?: () => { ok: boolean; why: string } | null;
  satOn?: () => boolean;
  /** ★★★ V12 SATELLITE: into the mode, or out of it (a toggle, like the other whole-radio modes). */
  openSat?: () => void;
  /** ★ On a shared-dial receiver only — see chat.ts. The button that opens it is hidden
   *  everywhere else, because on an ordinary receiver there is nobody to talk to. */
  openChat: () => void;
};

const $ = <T extends HTMLElement = HTMLElement>(id: string) => document.getElementById(id) as T;

/** Press-and-hold repeat for the zoom pad's − / +. (The tune pad uses deps.holdSweep.) */
function attachRepeat(btn: HTMLElement, fire: () => void) {
  let hold = 0, rep = 0;
  const stop = () => {
    if (hold) { clearTimeout(hold); hold = 0; }
    if (rep) { clearInterval(rep); rep = 0; }
  };
  btn.addEventListener('pointerdown', (e) => {
    e.preventDefault();
    // ★★★ CAPTURE THE POINTER. Without this the release is delivered to whatever the finger is
    //     over — and on iOS a long press raises the selection callout, which swallows it
    //     entirely: the repeat kept firing and the button stayed visually stuck down, because
    //     the press that started it never ended as far as this element was concerned. With
    //     capture, pointerup/pointercancel ALWAYS come back here, so the hold can always end.
    try { btn.setPointerCapture(e.pointerId); } catch { /* mouse on an old engine */ }
    fire();
    hold = window.setTimeout(() => { rep = window.setInterval(fire, 70); }, 380);
  });
  // ★ `lostpointercapture` matters as much as the rest: if the system takes the pointer away
  //   (a callout, a gesture, a phone call) that is the ONLY event we get, and without it the
  //   repeat runs on with nothing left to stop it.
  for (const ev of ['pointerup', 'pointercancel', 'pointerleave', 'lostpointercapture']) {
    btn.addEventListener(ev, stop);
  }
  window.addEventListener('pointerup', stop);
  // A last resort for the same class of failure: if the page is hidden or loses focus
  // mid-hold, nothing above necessarily fires.
  window.addEventListener('blur', stop);
  document.addEventListener('visibilitychange', () => { if (document.hidden) stop(); });
}

// ★★ THE SAME THREE READINGS THE APP OFFERS — `signalMode: 'snr' | 'smeter' | 'dbfs'` in
//    ControlsBar.tsx, formatted by its meterText(). Three names for one measurement, and which
//    one is useful depends entirely on what you are doing: SNR for judging a decode, S-units
//    for a signal report, dBFS for setting gain. Cycling beats choosing for people in settings.
type MeterMode = 'snr' | 'smeter' | 'dbfs';
const METER_MODES: MeterMode[] = ['snr', 'smeter', 'dbfs'];
const METER_PREF = 'vibe.mMeterMode';

export function initMobileControls(deps: MobileDeps) {
  const card = document.getElementById('mcard');
  if (!card) return;

  // ★ Remembered: someone who wants S-units wants them every session, and re-cycling from
  //   SNR on every page load would be a small daily annoyance.
  let meterMode: MeterMode = 'snr';
  try {
    const saved = localStorage.getItem(METER_PREF) as MeterMode | null;
    if (saved && METER_MODES.includes(saved)) meterMode = saved;
  } catch { /* private mode — the default is fine */ }

  const meterText = (s: { snr: number; dbfs: number; sUnit: string }) => {
    if (meterMode === 'smeter') return s.sUnit.trim();
    if (meterMode === 'dbfs')   return `${Math.round(s.dbfs)} dBFS`;
    return isFinite(s.snr) ? `SNR ${Math.round(s.snr)} dB` : '—';
  };

  // ── Tune / zoom pads ───────────────────────────────────────────────────────
  // ★★★ BUTTONS, NOT A DRAGGABLE DRUM. On glass the drum's inertia is the whole point — it is
  //     what makes it feel like a weighted dial. On a TRACKPAD it was far too twitchy and the
  //     coast fought the user: every attempt to fine-tune ended with the momentum carrying the
  //     dial past the frequency they were settling on (Stuart, 2026-08-01). Overshooting on the
  //     last and most precise step of a task is worse than having no control at all.
  // ★ The drag implementation is not carried here as dead code — it is in git history if the
  //   card is ever driven by a real touchscreen, where `pointer: coarse` would be the honest
  //   test for turning it back on.
  // ★★ TUNING sweeps through deps.holdSweep (accelerating, and paced on the receiver's answer — a
  //    flat-rate repeat outruns a slow server). ZOOM keeps the plain repeat below, unchanged — the
  //    sweep fixes were made for, and measured on, tuning.
  deps.holdSweep($('mVfoDown'), () => deps.nudgeSteps(-1));
  deps.holdSweep($('mVfoUp'),   () => deps.nudgeSteps(1));
  // ★ IN magnifies, OUT widens. These were once the wrong way round: − zoomed in and + zoomed out.
  // ★★ ×√2 a press (Stuart, 2026-10-28: "big chunky steps … i am sure there were more levels") — an octave a press showed
  //    once a zoom stopped stretching the history; VibeServer serves any span, so half an octave is a real level.
  attachRepeat($('mZoomIn'),  () => deps.zoomBy(Math.SQRT2));
  attachRepeat($('mZoomOut'), () => deps.zoomBy(Math.SQRT1_2));

  // ── Buttons — the app's order: step, audio, menu, [decoders] ────────────────
  // ★ A POPUP, NOT A CYCLER (Stuart). Cycling makes you tap through every step to reach the
  //   one you want and gives no sight of the ladder — and on a phone that is several taps of
  //   a control that is already small. It opens the step ladder as a menu anchored to the button.
  $('mStep').onclick = () => deps.openStepMenu($('mStep'));
  $('mAudio').onclick = () => deps.openAudio();
  $('mMenu').onclick  = () => deps.openMenu();
  $('mChat').onclick  = () => deps.openChat();
  // ★★ TWO SEPARATE TARGETS, exactly as the app's pill has: the FREQUENCY opens frequency
  //    entry (onFreqTap) and the MODE opens the demodulator picker (onModeTap). Each is its
  //    own boxed button and the PILL ITSELF IS NOT CLICKABLE — an earlier version put the
  //    frequency handler on the whole pill, so tapping the mode bubbled up and produced a
  //    number pad, and the gradient behind them was an invisible third button.
  $('mFreqBox').onclick = () => deps.openFreqEntry();
  $('mMode').onclick    = () => openModePicker();
  // ★ The frequency box, the mode and the signal reading are spans that act as buttons, so they carry role="button"
  //   and tabindex="0" (index.html) — without those a game controller's highlight and the Tab key skipped straight
  //   past them (Stuart, 2026-10-18: "it skips past the frequency box the demodulator button"). Enter / Space press them.
  for (const id of ['mFreqBox', 'mMode', 'mSnr']) {
    $(id).addEventListener('keydown', (e: KeyboardEvent) => {
      if (e.key === 'Enter' || e.key === ' ') { e.preventDefault(); $(id).click(); }
    });
  }
  // ★★★ A MENU, NOT A CYCLER — the same ruling this file already applies to the STEP button, and
  //     for the same reason, now confirmed on this control too: "I have to click multiple times
  //     and it sometimes jumps past the digits I want, I want to view the SNR but keeps jumping
  //     past it" (Stuart, 2026-08-14). A three-state cycler has no way back: overshoot the one you
  //     want and the only route to it is all the way round again, and any click that double-fires
  //     or is missed leaves you somewhere you did not choose. It also shows nothing of the ladder,
  //     so there is no way to know what is coming next.
  // ★★ AND THE TARGET WAS A BARE <span>, which is very likely the "multiple times" half: a near
  //    miss landed on the pill behind it, which has no handler by design, so the click did nothing
  //    at all. A menu makes every press either open it or dismiss it — never silently nothing.
  const openMeterMenu = (anchor: HTMLElement) => {
    document.getElementById('mMeterMenu')?.remove();
    const r = anchor.getBoundingClientRect();
    const m = document.createElement('div');
    m.id = 'mMeterMenu';
    m.dataset.navscope = '';     // the pad's and keyboard's highlight moves within it (gamepad.ts)
    m.style.cssText = 'position:fixed;z-index:9998;background:#0d0d0d;border:1px solid #ffa000;'
      + 'border-radius:8px;padding:4px;display:flex;flex-direction:column;gap:2px;'
      + 'font:12px/1.4 var(--mono,monospace);box-shadow:0 6px 24px rgba(0,0,0,.6)';
    const label: Record<MeterMode, string> = {
      snr: 'SNR', smeter: 'S-meter', dbfs: 'dBFS',
    };
    for (const v of METER_MODES) {
      const b = document.createElement('button');
      b.textContent = label[v];
      // ★ The current one is marked, so the menu also ANSWERS "which am I looking at?" — the
      //   question a cycler forces you to work out from the reading itself.
      b.style.cssText = 'background:none;border:0;color:' + (v === meterMode ? '#ffe566' : '#ddd')
        + ';padding:7px 14px;text-align:left;cursor:pointer;border-radius:5px;font:inherit';
      b.onmouseenter = () => { b.style.background = 'rgba(255,160,0,.18)'; };
      b.onmouseleave = () => { b.style.background = 'none'; };
      b.onclick = () => {
        meterMode = v;
        try { localStorage.setItem(METER_PREF, meterMode); } catch { /* private mode */ }
        close();
        refresh();
        paintSignal();      // the reading itself is painted here, not by refresh()
      };
      m.appendChild(b);
    }
    document.body.appendChild(m);
    // Above when there is no room below — this pill lives at the bottom of the window.
    const mh = m.offsetHeight;
    const top = (r.top - mh - 6 > 0) ? r.top - mh - 6 : Math.min(r.bottom + 6, innerHeight - mh - 8);
    m.style.left = `${Math.max(8, Math.min(r.left, innerWidth - m.offsetWidth - 8))}px`;
    m.style.top = `${Math.max(8, top)}px`;
    const close = () => {
      m.remove();
      document.removeEventListener('mousedown', onDoc, true);
      unBack();
    };
    const onDoc = (e: MouseEvent) => { if (!m.contains(e.target as Node)) close(); };
    const unBack = pushBack(close);   // back (Escape, Backspace, a pad's back) closes it first
    setTimeout(() => {
      document.addEventListener('mousedown', onDoc, true);
    }, 0);
  };
  $('mSnr').onclick = () => openMeterMenu($('mSnr'));
  $('mSnr').title = SNR_TITLE;

  // ★★ THE VTS SITS IN THE SAME CORNER AS THIS CARD (#vts is bottom:14px), so without an
  //    offset the station strip draws straight over the controls. Publish the card's MEASURED
  //    height and let the stylesheet lift the VTS clear of it. A fixed number would be wrong
  //    at most widths: the height changes with the breakpoint, with whether the drums are
  //    stacked, and with the font-size clamp.
  const publishHeight = () => {
    document.documentElement.style.setProperty('--mcard-h', `${Math.round(card.offsetHeight)}px`);
    // ★ 12-12 and its WIDTH: the TEF screen's station strip is exactly the deck's width (body.tef #vts.rt).
    if (card.offsetWidth > 0) document.documentElement.style.setProperty('--mcard-w', `${Math.round(card.offsetWidth)}px`);
    // ★ The decoder box measures the card directly, so nudge it whenever the card resizes —
    //   otherwise it only re-places itself when the VTS appears, and a card that grew (a
    //   wider window, a longer status line) would be overlapped until something else moved.
    (window as unknown as { _vibeSetDecBoxOffset?: () => void })._vibeSetDecBoxOffset?.();
  };
  publishHeight();
  if (typeof ResizeObserver !== 'undefined') new ResizeObserver(publishHeight).observe(card);
  else window.addEventListener('resize', publishHeight);

  // ★ A popup rather than a row of buttons: seven demodulators across a phone would leave
  //   each one below a thumb's width, and the card has no room for a second row without
  //   eating the waterfall it exists to control.
  function openModePicker() {
    /* ★★★ b101 RE-OPENING MUST HAND THE BANDWIDTH ROW BACK FIRST (Stuart 12-03: "entered the demodulator menu again and
     *  the entire bw selection has crashed out"). The row is MOVED into the menu, not copied; removing an open menu
     *  without its close() took the row with it, and it was gone until a reload. Any menu that goes away returns it. */
    const prev = document.getElementById('mModeMenu');
    if (prev) {
      const home = document.getElementById('bwHome');
      const row = prev.querySelector('.bwRow');
      if (home && row) home.appendChild(row);
      prev.remove();
    }
    const menu = document.createElement('div');
    menu.id = 'mModeMenu';
    menu.dataset.navscope = '';  // the pad's and keyboard's highlight moves within it (gamepad.ts)
    const grid = document.createElement('div');
    grid.className = 'mModeGrid';
    const cur = deps.mode().toLowerCase();
    for (const m of deps.modes()) {
      const b = document.createElement('button');
      // ★★ b101 (Stuart 12-01: "any decoders or buttons without icons needs an icon") — the DIGITAL modes in the grid wear their
      //    glyph (DRM: broadcast; FreeDV / M17 / DV ID: digital voice); the demodulators stay words (ways to listen, not decoders)
      if (m === 'drm' || m === 'freedv' || m === 'm17' || m === 'dvsig') setModeLabel(b, m, modeLegendWeb(m));
      else b.textContent = modeLegendWeb(m);   // ★ V12: SAM-U, ECSS-L, AM-ST … (amSync.ts), FreeDV; everything else upper-cased as before
      if (isAmSync(m)) { b.title = AM_SYNC_NAME[m]; b.setAttribute('aria-label', AM_SYNC_NAME[m]); }
      else if (m === 'freedv') { b.title = FREEDV_NAME; b.setAttribute('aria-label', FREEDV_NAME); }
      else if (m === 'm17') { b.title = M17_NAME; b.setAttribute('aria-label', M17_NAME); }
      else if (m === 'dvsig') { b.title = DVSIG_NAME; b.setAttribute('aria-label', DVSIG_NAME); }
      b.className = 'mModeOpt' + (m.toLowerCase() === cur ? ' on' : '');
      b.onclick = () => { deps.setMode(m); close(); refresh(); };
      grid.appendChild(b);
    }
    menu.appendChild(grid);
    const extra = deps.modeExtra?.();
    if (extra) menu.appendChild(extra);
    // ★★★ THE BANDWIDTH ROW COMES WITH THE DEMODULATORS (Stuart): the mode and the width you
    //     listen at are one decision — pick USB and the first thing you reach for is how wide.
    // ★★ MOVED, NOT REBUILT. Two mirrored sliders with a SYNC toggle is real behaviour; a
    //    second copy would drift. The row is parked in #bwHome (hidden) and the NODE is moved in
    //    here, which keeps every listener bound to it; close() puts it back.
    const bw = document.querySelector('#bwHome .bwRow') as HTMLElement | null;
    const bwHome = bw?.parentElement ?? null;
    if (bw && bw.style.display !== 'none') {   // ★ hidden in DRM (main.ts syncBw) — no heading over nothing
      const sep = document.createElement('div');
      sep.className = 'mBwSep';
      sep.textContent = 'BANDWIDTH';
      menu.appendChild(sep);
      menu.appendChild(bw);
    }

    // ★★★ AND THE DECODERS COME WITH THEM, for the same reason the bandwidth row does: what you
    //     demodulate and what you decode out of it are one decision (USB then RTTY, CW then TIME),
    //     which is how the app's ModeSelector has always been laid out. Moving them here is also
    //     what freed the bar's second button for the chat (Stuart, 2026-08-20).
    // ★ A door, not a copy: the decoders panel is a screenful of settings, image views and spot
    //   lists. Rebuilding it inside a popup anchored to the pill would be a second implementation
    //   of a thing that already works.
    /* ★ Before DECODERS, because it is a demodulator choice and they are not. Labelled 'DAB'
     *  like every other entry here; the EXPERIMENTAL warning rides on the multiplex bar, where
     *  it is unmissable the moment you are actually in DAB and cannot squeeze any layout. */
    if (deps.dabCapable()) {
      const dabRow = document.createElement('button');
      dabRow.className = 'mModeOpt' + (deps.dabOn() ? ' on' : '');
      setModeLabel(dabRow, 'dab', 'DAB');
      dabRow.title = 'DAB — digital radio, Band III';
      dabRow.onclick = () => { deps.toggleDab(); close(); refresh(); };
      grid.appendChild(dabRow);
    }
    /* ★★★ beta96 AIR & SEA LIVE (Stuart 11-26) — ONE key for every air / sea whole-radio mode (ADS-B, the DATALINK, AIS,
     *  MARITIME, NDB, VOR MAP, SONDES): the radio goes to the last one used here (else ADS-B, else the first reachable), on the
     *  AIR & SEA map, whose TUNE keys switch between them. Absent where none is reachable (AGENTS.md); lit while one is on, and
     *  pressed lit leaves it, as every whole-radio key does. Older pages' deps (no airSeaCap) keep the separate keys' deps unused. */
    const asc = deps.airSeaCap?.();
    if (asc && deps.toggleAirSea) {
      const asRow = document.createElement('button');
      asRow.className = 'mModeOpt' + (deps.airSeaOn?.() ? ' on' : '');
      asRow.id = 'mModeAirSea';
      setModeLabel(asRow, 'adsb', 'AIR & SEA LIVE');
      asRow.title = 'AIR & SEA LIVE — the radio on aircraft or ships (ADS-B, the datalink, AIS, maritime, NDB, VOR, sondes), on one map: its TUNE keys switch between them';
      asRow.onclick = () => { deps.toggleAirSea!(); close(); refresh(); };
      grid.appendChild(asRow);
    }
    /* ★★ ISM beside ADS-B — the third whole-radio mode, the same three states. Absent where the radio reaches no ISM band
     *  (an HF+): a control that cannot work on this radio is not drawn (AGENTS.md). */
    const ic = deps.ismCap();
    if (ic && (ic.ok || deps.ismOn())) {   // ★ refused = not drawn (see ADS-B above)
      const ismRow = document.createElement('button');
      ismRow.className = 'mModeOpt' + (deps.ismOn() ? ' on' : '') + (ic.ok ? '' : ' dis');
      setModeLabel(ismRow, 'ism', 'ISM');
      ismRow.title = ic.ok ? 'ISM — weather stations, sensors, doorbells, tyres (the arrows step bands)' : `ISM is not available: ${ic.why}`;
      if (!ic.ok) ismRow.setAttribute('aria-disabled', 'true');
      ismRow.onclick = () => { deps.toggleIsm(); close(); refresh(); };
      grid.appendChild(ismRow);
    }
    /* ★★★ V12 SATELLITE beside SONDES (Stuart, 2026-11-20: "put it in the tunes the whole radio section too next to ism sondes
     *  etc") — a whole-radio mode: every satellite's passes, a pick tunes + decodes, AUTO DOPPLER. The same three states:
     *  absent where the server offers no `doppler` (the radio reaches no listed downlink), not drawn while it cannot run
     *  unless on (so it can be left). It replaced the SAT picker and the METEOR LRPT decoder key. */
    const stc = deps.satCap?.();
    if (stc && deps.openSat && (stc.ok || deps.satOn?.())) {
      const stRow = document.createElement('button');
      stRow.className = 'mModeOpt' + (deps.satOn?.() ? ' on' : '') + (stc.ok ? '' : ' dis');
      setModeLabel(stRow, 'sat', 'SATELLITE');
      stRow.title = stc.ok ? 'Satellites — pick one from the timetable: the radio tunes to it, follows its Doppler and decodes its pictures or packets' : `SATELLITE is not available: ${stc.why}`;
      if (!stc.ok) stRow.setAttribute('aria-disabled', 'true');
      stRow.onclick = () => { deps.openSat!(); close(); refresh(); };
      grid.appendChild(stRow);
    }

    const sole = deps.soleDecoder();
    if (sole || deps.anyDecoderLeft()) {
      const decRow = document.createElement('button');
      if (sole) {
        // ★ One survivor: it stands where the door stood, and toggles exactly as it would inside.
        decRow.className = 'mModeOpt' + (sole.on ? ' on' : '');
        setModeLabel(decRow, sole.id, sole.label);
        decRow.onclick = () => { sole.press(); close(); refresh(); };
      } else {
        decRow.className = 'mModeOpt';
        decRow.textContent = 'MORE…';   // ★★ b101 (Stuart 12-01) behind it: the decoders AND the maps, gallery and DX log — ★ no glyph in front (Stuart 12-02: the dots go AFTER it, the ellipsis)
        decRow.dataset.askok = '';   // ★★ a door, not a change: open while ask-locked (main.ts wireAskShield)
        decRow.onclick = () => { close(); deps.openDecoders(); };
      }
      grid.appendChild(decRow);
    }
    /* ★★★ THE VIEWS WHEN THERE IS NO DOOR (Stuart, 2026-11-27: "i have no way of getting to the gallery"). With one decoder
     *  left its own key stands where DECODERS… stood, and with none the door is left out — and the panel behind the door is
     *  also where GALLERY, the maps and the DX LOG live. So in those two cases the VIEWS come here as keys of their own: the
     *  panel's own keys pressed (#viewsRow — the same handlers, the same hidden-where-the-server-has-nothing rule). Keys
     *  rather than always drawing the door: a door that opens onto one greyed decoder reads as a way to decode, not to look. */
    const viewKeys = sole || !deps.anyDecoderLeft()
      ? (Array.from(document.querySelectorAll('#viewsRow > button')) as HTMLButtonElement[]).filter((b) => !b.hidden)
      : [];
    if (viewKeys.length) {
      const sep = document.createElement('div');
      sep.className = 'mBwSep';
      sep.textContent = 'VIEWS';
      menu.appendChild(sep);
      const vg = document.createElement('div');
      vg.className = 'mModeGrid';
      vg.id = 'mModeViews';
      vg.dataset.askok = '';   // ★★ read-only views: open while ask-locked
      for (const src of viewKeys) {
        const v = document.createElement('button');
        v.className = 'mModeOpt';
        v.innerHTML = src.innerHTML;   // ★★ b101 with its icon (the panel's own key, glyph and all)
        v.title = src.title;
        v.dataset.view = src.id;
        v.onclick = () => { close(); src.click(); };
        vg.appendChild(v);
      }
      menu.appendChild(vg);
    }

    // ★★ AN EXPLICIT WAY OUT. Dismiss-by-clicking-away is fine when the backdrop is inert; here
    //    the backdrop is the WATERFALL, and a click on it TUNES. So the only obvious way to leave
    //    this menu was also the way to lose the frequency you opened it to listen to (Stuart,
    //    2026-08-05: "I went into it to adjust the bandwidth and clicked the waterfall to exit
    //    which retuned me"). The button is the fix he asked for; `away` swallowing the click below
    //    is the other half, because people will keep clicking away out of habit.
    /* ★★ THE SIGNAL IDENTIFICATION WIKI (Stuart, 2026-10-09: "at the bottom of the demodulators a link to the main signal
     *  identification wiki page where a user can then search for the signal they want to identify"). A plain link to
     *  the real site in a new tab — nothing framed or changed. The app's ModeSelector carries the same one. */
    const wiki = document.createElement('a');
    wiki.className = 'mModeClose mModeWiki';
    wiki.href = SIGID_HOME;
    wiki.target = '_blank';
    wiki.rel = 'noopener noreferrer';
    wiki.textContent = 'SIGNAL ID WIKI ↗';
    wiki.dataset.askok = '';
    wiki.title = 'Not sure what a signal is? Search the Signal Identification Wiki';
    /* ★★ V12 EXPORT FOR ANALYSIS beside it (Stuart 12-11): a clean minute of this signal, a picture of the view and the
     *  settings, in one .zip to hand to an AI assistant. Only where the server can send the clean copy. */
    const ex = deps.exportAnalysis;
    if (ex && ex.ok()) {
      const wikiPair = document.createElement('div');
      wikiPair.className = 'mModePair';
      const exKey = document.createElement('button');
      exKey.className = 'mModeClose';
      exKey.id = 'mModeExport';
      exKey.textContent = 'EXPORT FOR ANALYSIS';
      exKey.dataset.askok = '';   // ★ records this listener's own copy — the radio is not touched
      exKey.title = 'Record 1 minute of unprocessed audio of this signal (before noise reduction and notches) with a picture of the view and the settings, in a .zip to share with a club, a forum, another app or an AI assistant';
      exKey.onclick = () => { close(); ex.start(); };
      wikiPair.append(wiki, exKey);
      menu.appendChild(wikiPair);
    } else menu.appendChild(wiki);
    /* ★★ V12 (2026-10-29) QRZ.COM ↗ — the callsign lookup, a plain link in a new tab as the wiki is (nothing fetched or
     *  stored); every spotted or decoded callsign in the lists opens its own page the same way (qrzLink.ts). Beside it
     *  CW TERMS GUIDE — the ham-CW vocabulary the PLAIN key reads from, searchable (cwGuide.ts). The app has the same pair. */
    const pair = document.createElement('div');
    pair.className = 'mModePair';
    pair.dataset.askok = '';   // ★ a link out and a guide — neither touches the radio
    const qrz = document.createElement('a');
    qrz.className = 'mModeClose mModeWiki';
    qrz.id = 'mModeQrz';
    qrz.href = QRZ_HOME;
    qrz.target = '_blank';
    qrz.rel = 'noopener noreferrer';
    qrz.textContent = 'QRZ.COM ↗';
    qrz.title = 'QRZ.com — look up a callsign';
    const guide = document.createElement('button');
    guide.className = 'mModeClose';
    guide.id = 'mModeCwTerms';
    guide.textContent = 'CW TERMS GUIDE';
    guide.title = 'Q-codes, abbreviations and prosigns used in Morse contacts, searchable';
    guide.onclick = () => { close(); cwGuideMod.when((g) => g.openCwGuide()); };
    pair.append(qrz, guide);
    menu.appendChild(pair);
    const qrzNote = document.createElement('div');
    qrzNote.className = 'mModeNote';
    qrzNote.textContent = QRZ_SIGN_IN_NOTE;
    menu.appendChild(qrzNote);
    // ★★ V12 beta25 — WHAT IS THE DC SPIKE? Only while the red label is on screen; the explanation opens in place under it.
    if (deps.dcSpikeOnScreen?.()) {
      const dcKey = document.createElement('button');
      dcKey.className = 'mModeClose';
      dcKey.textContent = 'WHAT IS THE DC SPIKE?';
      dcKey.dataset.askok = '';
      dcKey.title = 'What is the DC spike?';
      dcKey.setAttribute('aria-expanded', 'false');
      const dcText = document.createElement('div');
      dcText.className = 'mModeDcInfo';
      dcText.hidden = true;
      dcText.textContent = DC_SPIKE_EXPLAINED;
      dcKey.onclick = () => { dcText.hidden = !dcText.hidden; dcKey.setAttribute('aria-expanded', String(!dcText.hidden)); };
      menu.appendChild(dcKey);
      menu.appendChild(dcText);
    }

    const closeRow = document.createElement('button');
    closeRow.className = 'mModeClose';
    closeRow.textContent = 'CLOSE';
    closeRow.dataset.askok = '';
    closeRow.onclick = () => close();
    menu.appendChild(closeRow);

    document.body.appendChild(menu);
    // Anchored to the pill, and flipped above it when there is no room below — on a
    // phone the pill sits near the bottom, so "below" is almost never where it fits.
    const r = $('mPill').getBoundingClientRect();
    const h = menu.offsetHeight;   // ★ already capped to the screen by the CSS max-height — it scrolls inside
    const top = r.top - h - 8 > 0 ? r.top - h - 8 : Math.min(r.bottom + 8, innerHeight - h - 8);
    menu.style.left = `${Math.max(8, Math.min(r.left, innerWidth - menu.offsetWidth - 8))}px`;
    menu.style.top = `${Math.max(8, top)}px`;
    // ★ The selected demodulator in view when it opens on a short screen (the list may start scrolled).
    menu.querySelector<HTMLElement>('.mModeOpt.on')?.scrollIntoView({ block: 'nearest' });

    const close = () => {
      // ★ Put the bandwidth row back before the menu is destroyed, or it is removed with it
      //   and the control is gone until the page reloads.
      if (bw && bwHome) bwHome.appendChild(bw);
      menu.remove();
      document.removeEventListener('pointerdown', away, true);
      unBack();
    };
    // ★★★ THE DISMISS CLICK IS CONSUMED, NOT PASSED ON. This runs in the CAPTURE phase, so the
    //     same pointerdown that closed the menu went on to reach the waterfall and RETUNE — the
    //     dismiss gesture and the tune gesture being the same event. Standard popover behaviour is
    //     that the first click outside only dismisses; here it is not a nicety, because the action
    //     it was falling through to is destructive of the thing the user was working on.
    const away = (ev: Event) => {
      if (menu.contains(ev.target as Node)) return;
      ev.preventDefault();
      ev.stopPropagation();
      close();
    };
    const unBack = pushBack(close);   // back (Escape, Backspace, a pad's back) closes it first
    // Deferred, or the click that OPENED the menu immediately closes it again.
    setTimeout(() => {
      document.addEventListener('pointerdown', away, true);
    }, 0);
  }

  // ── Readout ────────────────────────────────────────────────────────────────
  // ★ The pill shows MHz or kHz on the same rule the app uses: below 10 MHz a kHz
  //   reading has more useful digits, above it MHz does. Switching unit is not cosmetic —
  //   it is what keeps the significant figures on screen at every band.
  // ★ WRITE ONLY ON CHANGE. This runs 4×/s over elements the user is trying to click, and
  //   replacing textContent destroys and rebuilds the text node under the pointer — churn
  //   that costs nothing to avoid and can only help a mid-click update.
  // ★★ NULL-SAFE ON PURPOSE. refresh() runs 4x/s and touches a dozen elements by id; when one
  //    was renamed out of the markup, put() threw and aborted the REST of the tick — the
  //    frequency, meter, squelch line and mute state all stopped updating, with a console
  //    error as the only clue. A missing element should cost that one readout, not all of them.
  const put = (el: HTMLElement | null, v: string) => {
    if (el && el.textContent !== v) el.textContent = v;
  };

  function refresh() {
    const ft = deps.freqText();
    const fEl = $('mFreq'), uEl = $('mUnit'), fineEl = $('mFreqFine');
    if (!ft) {
      put(fEl, '\u2014'); put(fineEl, '');
    } else {
      put(fEl, ft.main);
      // ★★ THE FINE DIGITS ARE DIMMED, NOT DROPPED. The step ladder goes down to 10 Hz, and MHz
      //    at three decimals resolves only to 1 kHz — so pressing a 500 Hz or 100 Hz step moved
      //    the radio and the display sat there unchanged, which reads as a control that does not
      //    work (Stuart). Showing them at full weight would bury the digits people actually scan
      //    for; a dimmed tail keeps `14.229` legible at a glance with `50` there when you look.
      put(fineEl, ft.fine);
      put(uEl, ft.unit);
    }
    // ★ The airband channel line (src/utils/airband.ts) — hidden, and so taking no room, elsewhere.
    const chEl = document.getElementById('mChan');
    // ★ Write-on-change (4 Hz poll; the value almost never moves).
    if (chEl) { const h = !ft?.chan; if (chEl.hidden !== h) chEl.hidden = h; put(chEl, ft?.chan ?? ''); }
    // ★★ V12 SATELLITE: a Doppler lock shows ONE small badge — the satellite glyph and ▲ / ▼ (Stuart 2026-11-21: the name,
    //    AOS and state live in the SATELLITE box; carrying them here squeezed the digits). Rebuilt only when it changes.
    const sdEl = document.getElementById('mSatDop');
    if (sdEl) {
      const b = ft?.satDop ?? null;
      // ★★ b101 (Stuart 12-01) LIVE: "A.DOPPLER ▲ +1.3 kHz" over the frequency the signal is really on — rebuilt only when
      //    a figure moves (to 100 Hz)
      const off = b?.offHz != null ? `${b.offHz >= 0 ? '+' : '\u2212'}${Math.abs(b.offHz / 1000).toFixed(1)} kHz` : '';
      const rf = b?.rfHz ? `${(b.rfHz / 1e6).toFixed(4)} MHz` : '';
      const key = b ? `${b.dir}${b.dim ? 'd' : ''}|${off}|${rf}` : '';
      if (sdEl.dataset.k !== key) {
        sdEl.dataset.k = key; sdEl.hidden = !b;
        sdEl.classList.toggle('dim', !!b?.dim);
        const arrow = !b || b.dir === 0 ? '' : b.dir > 0
          ? '<svg class="mSatArr" viewBox="0 0 10 10" aria-hidden="true"><path d="M5 1.5 9 8.5H1z" fill="currentColor"/></svg>'
          : '<svg class="mSatArr" viewBox="0 0 10 10" aria-hidden="true"><path d="M5 8.5 9 1.5H1z" fill="currentColor"/></svg>';
        // ★★ b101 (Stuart 12-01) armed is two lines too: "A.DOPPLER" over "ARMED", as the live one is over its frequency
        sdEl.innerHTML = b ? `<span class="sdTop">${modeIconSvg('satellite', 'mSatIco')}<span>A.DOPPLER</span>${arrow}<span>${off}</span></span>`
          + (b.dir === 0 ? '<span class="sdRf">ARMED</span>' : rf ? `<span class="sdRf">${rf}</span>` : '') : '';
      }
      const lbl = ft?.satDop?.label ?? '';
      if (sdEl.title !== lbl) { sdEl.title = lbl; sdEl.setAttribute('aria-label', lbl); }
    }
    put($('mMode'), modeLegendWeb(deps.mode()));
    put($('mStep'), deps.stepLabel());
    // ★ The stereo light, mute, LOCK/FREE and the recorder are NOT polled here: main.ts has ONE
    //   writer for each (syncStereoLight, setMuted, the lock button, initRecorder/updateRecTime)
    //   and it writes the card's own elements. They used to be mirrored from hidden desktop-bar
    //   controls that acted as state holders — two copies of one fact, read four times a second.
    // ★ Throughput, fps, rtt and the link bars live in the card's status row (#linkStats).

    paintSignal();
    sizeIsland();   // ★★ b101 one island size — cached; re-measured only when the window or the wording changes
    syncReads();    // ★★ b101 the readings' outline shows while any of them does
    syncBwRead();
  }

  /** ★★ b101 the passband readout over the SNR (main.ts syncBw writes it): shown while it has edges to say, and not in a
   *  whole-radio mode with no sidebands to speak of (Stuart 12-01: "DAB etc dont need this readout as no defined sidebands").
   *  SATELLITE keeps it — a downlink is NFM / USB / LSB, with real edges. */
  function syncBwRead() {
    const rd = document.getElementById('mBwRead');
    if (!rd) return;
    const whole = deps.dabOn() || deps.adsbOn() || deps.ismOn() || deps.aisOn() || !!deps.airSeaOn?.() || !!deps.marOn?.()
               || !!deps.avOn?.() || !!deps.sdOn?.();
    const hide = whole || !rd.dataset.t;
    if (rd.hidden !== hide) rd.hidden = hide;
  }

  /** ★★★ THE METER IS NOT PART OF THE 4 Hz POLL. Everything else in refresh() describes something
   *  a human changes — the frequency, the mode, whether we are recording — and 250 ms is plenty
   *  for those. The signal meter describes the BAND, which changes far faster than a thumb, and
   *  painting it four times a second is a visible lag no amount of work upstream can undo: the
   *  server was sending 20 readings a second and nineteen of them were being thrown away
   *  (Stuart, 2026-08-05, having noticed the squelch meter — drawn on the spectrum frame — was
   *  quicker than this one, which is what pointed straight at the draw rate rather than the data).
   *  ★ Called from the spectrum frame handler, so it paints exactly as often as there is
   *    something new to paint, and never more. */
  function paintSignal() {
    if (paintDab()) return;
    const sig = deps.signal();
    // Clamp: a level outside 0..1 would paint the gradient past the pill or invert it.
    paintBar(Math.max(0, Math.min(1, sig.level)), sig.peak, sig.ovlEdgeDb, !!sig.adcOvl);
    // ★ While the gate is shut the pill says SQL instead of a number — see the CSS.
    const snrEl = $('mSnr');
    if (snrEl.classList.contains('sql') !== sig.sqlClosed) snrEl.classList.toggle('sql', sig.sqlClosed);
    // ★★ 12-09 a radio with its own reading (TEF, Icom) shows it — but in SNR mode a TEF's Adaptive-NR estimate, when it has one
    put(snrEl, sig.sqlClosed ? 'SQL' : (meterMode === 'snr' && isFinite(sig.snr) ? meterText(sig) : (sig.text ?? meterText(sig))));
    const sql = $('mSqlLine');
    if (sig.sqlNorm >= 0) { if (sql.hidden) sql.hidden = false; const l = `${sig.sqlNorm * 100}%`; if (sql.style.left !== l) sql.style.left = l; }
    else if (!sql.hidden) sql.hidden = true;
  }

  /** ★★★ THE BAR'S COLOURS ARE FIXED TO ITS SCALE; THE LEVEL ONLY REVEALS THEM (Stuart, 2026-12-02: "red amber green
   *  red … the colours should blend but only at FIXED POINTS on the bar"). #mSig is the WHOLE track's gradient — zones
   *  by S-unit from src/constants/sigBar.ts, laid on this bar's own map (sScaleNorm = main.ts barNormOf) — and a
   *  clip-path hides what the level has not reached. It used to be the fill's WIDTH, which squeezed red → green into
   *  whatever the level gave: green on a whisper.
   *  ★ The peak tick (#mPeak) is the app's: shared hold + decay (peakStep, in main.ts's frame handler), 2 px centred on
   *    the peak, shown once it is more than 2 px in. Moved by transform only — the compositor's, no layout, no paint.
   *    #mPeak is the pill's full width, so translateX(p × 100 %) of ITSELF is p of the pill; its ::before is the 2 px. */
  /* ★★★ b101 THE OVERLOAD EDGE MOVES (sigBar.ts: the radio's raw dBFS edge + the reading's calibration, so it follows the
   *  gain) and the converter's own overload turns the whole revealed bar red. The gradient string is rebuilt only when
   *  the edge (0.5 dB steps) or the overload state actually changes — a style write, never per frame. */
  let sigGradSet = false, pillW = 0, lastClip = '', lastPeakT = '', lastGradKey = '';
  function paintBar(level: number, peak: number | undefined, edgeDb?: number, adcOvl = false) {
    const mSig = $('mSig');
    const gradKey = adcOvl ? 'adc' : String(edgeDb ?? '');
    if (gradKey !== lastGradKey) {
      lastGradKey = gradKey;
      mSig.style.background = adcOvl ? sigBarAdcOvlCss() : sigBarCss(sScaleNorm, zonesWithEdge(SIG_BAR_ZONES_DB, edgeDb));
    }
    if (!sigGradSet) {
      sigGradSet = true;
      // the pill's width for the tick's 2 px threshold — measured on resize only, never per frame
      const pill = $('mPill');
      pillW = pill.clientWidth;
      try { new ResizeObserver(e => { pillW = e[0]?.contentRect.width ?? pillW; }).observe(pill); } catch { /* old engine: keep the first width */ }
    }
    const clip = `inset(0px ${((1 - level) * 100).toFixed(2)}% 0px 0px)`;
    // ★ write on change, against our own last string (the browser normalises what style.clipPath reads back)
    if (clip !== lastClip) { lastClip = clip; mSig.style.clipPath = clip; }
    const pk = $('mPeak');
    const show = peak !== undefined && peakTickOn(peak, pillW || 1);
    if (pk.hidden === show) pk.hidden = !show;
    if (show) {
      const t = `translateX(calc(${(Math.min(1, Math.max(0, peak!)) * 100).toFixed(2)}% - 1px))`;
      if (t !== lastPeakT) { lastPeakT = t; pk.style.transform = t; }
    }
  }

  /** ★★★ THE DAB RECEPTION METER (Stuart, 2026-10-06). In DAB the gradient measures power in the passband —
   *  S9 for an hour on a multiplex that listed its stations and never played a sound. So in DAB the pill's
   *  gradient and squelch line go, the reading box says the verdict's one word, and a text bar under the
   *  frequency carries three bars and the sentence: "Multiplex weak · No or heavily broken audio · 14 % frames
   *  lost". Returns false outside DAB — and takes the bar down, so nothing of it survives the exit. */
  let dabShown = '';
  function paintDab(): boolean {
    const pill = $('mPill');
    const bar = $('mDabQ');
    // ★★ V12 and in DRM, DRM's verdict in the same bar (Stuart, 2026-11-12: "the same issue we had with the DAB MER")
    const drm = !deps.dabOn() && !!deps.drmOn?.();
    const q: DabQuality | null = deps.dabOn() ? (deps.dabQuality?.() ?? DAB_SEARCHING) : drm ? (deps.drmQuality?.() ?? DRM_SEARCHING) : null;
    if (pill.classList.contains('dab') !== !!q) pill.classList.toggle('dab', !!q);
    if (!q) {
      if (!bar.hidden) { bar.hidden = true; dabShown = ''; }
      const snrEl = $('mSnr'); if (snrEl.title !== SNR_TITLE) snrEl.title = SNR_TITLE;   // ★ DRM's tooltip leaves with DRM
      return false;
    }
    paintBar(0, 0);
    const sql = $('mSqlLine'); if (!sql.hidden) sql.hidden = true;
    const snrEl = $('mSnr');
    if (snrEl.classList.contains('sql')) snrEl.classList.remove('sql');
    // ★ MER in the box (DAB's SNR); the verdict is already in the bar beside it (Stuart, 2026-10-06).
    // ★★ In DRM the DECODER's SNR (the FAC's MER after the echoes and fading are undone), with its plain-words tooltip.
    put(snrEl, drm ? drmBoxReading(q) : q.merDb !== undefined ? `MER ${Math.round(q.merDb)} dB` : q.short);
    const tip = drm ? (q as DrmQuality).explain : SNR_TITLE;
    if (snrEl.title !== tip) snrEl.title = tip;
    // ★ Write on change: this runs on every spectrum frame, the verdict changes about once a second at most.
    // ★ 12-12 (Stuart): the gain's stage in the line's last slot — and that slot's " · " only when it has something to say
    // ★ 12-12 the gain stage BEFORE the detail — a long detail ("No audio reaching you · 98 % frames bad") pushed it off the line
    const gl = drm ? '' : deps.dabGainLine?.() ?? '';
    const lab = dabLabelWithGain(q.label, q.advice, gl);   // ★★ 12-16 "Setting the gain…", not "Multiplex weak" (src/utils/dabGainStage.ts)
    const det = [lab.gainInDetail ? gl : '', q.detail].filter(Boolean).join(' · ');
    const key = `${drm ? 'drm' : 'dab'}|${q.level}|${lab.label}|${lab.advice}|${det}`;
    if (key !== dabShown) {
      dabShown = key;
      bar.hidden = false;
      bar.dataset.level = String(q.level);
      bar.title = [lab.label, lab.advice, det].filter(Boolean).join(' · ') + (drm ? `\n\n${(q as DrmQuality).explain}` : '');
      put($('mDabQLbl'), lab.label);
      put($('mDabQAdv'), lab.advice);
      put($('mDabQDet'), det);
      { const box = $('mDabQDet').parentElement; if (box && box.hidden !== !det) box.hidden = !det; }
    }
    return true;
  }

  // ★ UTC first, then local — the order every band plan, schedule and logbook uses, so
  //   the reading a listener needs is the one they see first.
  /* ★★★ AND "LOCAL" IS THE RECEIVER'S, NOT YOURS — as the app shows it, and as this client's own pop-out
   *  already did. The deck kept formatting the BROWSER's time, so on Kiko's receiver in Brazil it read
   *  "18:41 UTC · 19:41" (Stuart's UK clock) while the app read "15:23 -03" (Stuart, 2026-10-02). The
   *  label is the zone abbreviation, or the signed offset, so it is plainly not your own clock. */
  function clock() {
    const d = new Date();
    const p = (n: number) => String(n).padStart(2, '0');
    const utc = `${p(d.getUTCHours())}:${p(d.getUTCMinutes())} UTC`;
    const srv = deps.serverClock?.() ?? null;
    let loc: string;
    if (srv && Number.isFinite(srv.offsetMin)) {
      // Shift UTC by the receiver's offset and read it back in UTC — no tz database needed.
      const at = new Date(d.getTime() + srv.offsetMin * 60_000);
      const off = srv.offsetMin, a = Math.abs(off);
      const label = srv.abbr || (off === 0 ? 'UTC'
        : `${off > 0 ? '+' : '-'}${p(Math.floor(a / 60))}${a % 60 ? ':' + p(a % 60) : ''}`);
      loc = `${p(at.getUTCHours())}:${p(at.getUTCMinutes())} ${label}`;
    } else {
      loc = `${p(d.getHours())}:${p(d.getMinutes())}`;
    }
    put($('mClock'), `${utc} · ${loc}`);
  }

  refresh();
  clock();
  // 4 Hz is enough for a frequency that changes as fast as a thumb can drag, and cheap
  // enough to leave running on a phone.
  setInterval(refresh, 250);
  setInterval(clock, 10_000);
  return { refresh, paintSignal };
}
