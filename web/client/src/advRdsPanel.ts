/**
 * advRdsPanel.ts — ADVANCED RDS's drawing: the fields, the constellation, the eye diagrams and the MPX meters.
 *
 * ★★★ b101 web trim (Stuart approved 12-04: what most visitors never open comes on first use). These functions were
 *     main.ts's, MOVED VERBATIM (renderRds … drawConstellation, with the state only they touch: lrSeen, devGateOpen, the
 *     eye's scratch canvases, mpHeld, PTY_EU). main.ts fetches this module the first time the panel opens (advRds()).
 *  ★ What they read of the page's state arrives through bindAdvRds — the page's own variables, read fresh at every
 *    draw (pull()), so the bodies below are exactly as they were. Nothing here writes the page's state.
 */
import type { SpectrumClient, RdsExt, SDRMode } from './spectrum';
import { lrDisplay } from '../../../src/services/lrMeter';
import { mpxPowerParts } from '../../../src/services/mpxPower';
import { psDisplay } from '../../../src/utils/psPlaceholder';
import { dabProgClean, dabProgHttps, dabProgUrl } from '../../../src/services/dabNowRow';   // ★★ 12-12 the RadioVIS row's checks

/** The page's state these draws read — main.ts advRdsHost, read at every draw. */
export interface AdvRdsState {
  rdsPi: number; rdsPsRaw: string; rdsText: string; rdsExt: RdsExt | null; rdsBer: number; rdsIso: string; rdsEcc: number;
  serverIso: string; rdsCall: string; grpRate: number; spec: SpectrumClient | null;
  /** ★★ 12-12 RadioVIS relayed by the server (absent on an older page host). */
  rdsProg?: { img: string; text: string } | null;
}
export interface AdvRdsHost {
  state(): AdvRdsState;
  syncDecIdentity(): void;
  piHex(pi: number): string;
  rdsShown(): string;
  clampTune(hz: number): number;
  setMode(m: SDRMode, send: boolean, keepPassband?: boolean): void;
  renderFreq(): void;
  lockRdsRowHeights(): void;
}
let H: AdvRdsHost | null = null;
let syncDecIdentity: () => void, piHex: (pi: number) => string, rdsShown: () => string, clampTune: (hz: number) => number,
    setMode: AdvRdsHost['setMode'], renderFreq: () => void, lockRdsRowHeights: () => void;
export function advRdsBound(): boolean { return !!H; }
export function bindAdvRds(h: AdvRdsHost): void {
  H = h;
  ({ syncDecIdentity, piHex, rdsShown, clampTune, setMode, renderFreq, lockRdsRowHeights } = h);
}
let rdsPi = -1, rdsPsRaw = '', rdsText = '', rdsExt: RdsExt | null = null, rdsBer = -1, rdsIso = '', rdsEcc = 0,
    serverIso = '', rdsCall = '', grpRate = 0, spec: SpectrumClient | null = null;
let rdsProg: { img: string; text: string } | null = null;
function pull() {
  ({ rdsPi, rdsPsRaw, rdsText, rdsExt, rdsBer, rdsIso, rdsEcc, serverIso, rdsCall, grpRate, spec } = H!.state());
  rdsProg = H!.state().rdsProg ?? null;
}
const $ = <T extends HTMLElement>(id: string) => document.getElementById(id) as T;

/**
 * ★★ 12-12 NOW · RADIODNS — the broadcaster's programme picture and text for this FM station (RadioVIS), relayed by the
 * server (Stuart 12-12: "FM: shown in the Advanced RDS section"; the TEF box already has it). From the INTERNET, and
 * labelled so; the row is always there (rows never come and go — the panel would jump), "—" when there is nothing or
 * when it only repeats the RadioText / RT+ (Global's VIS text IS its radiotext — the TEF box's rule). The picture: only
 * the tuned station's, swapped when its URL changes, no referrer, http → https for the hosts that serve both, hidden on
 * an error. Text by textContent, the URL by .src, both checked by the shared rules (src/services/dabNowRow.ts).
 */
let progUrl = '';
function progRow(dash: string) {
  const t = $('rxProg'), img = $<HTMLImageElement>('rxProgImg');
  if (!t || !img) return;
  const norm = (x: string | undefined | null) => (x ?? '').replace(/\s+/g, ' ').trim().toLowerCase();
  const rtp = [rdsExt?.rtpArtist, rdsExt?.rtpTitle].filter(Boolean).join(' — ');
  const text = dabProgClean(rdsProg?.text);
  const same = !!text && (norm(text) === norm(rdsText) || (!!rtp && norm(text) === norm(rtp)));
  t.textContent = text && !same ? text : dash;
  const u = dabProgHttps(dabProgUrl(rdsProg?.img));
  if (u !== progUrl) {
    progUrl = u;
    /* ★★ 12-12 A FRESH ELEMENT PER PICTURE, collapsed until it has loaded. Re-using one <img> left Safari holding the old
     *  picture's box — a picture-sized gap under the row after tuning to a station with no RadioVIS (Stuart 12-12: "looks
     *  good … until you tune to a station without it and then you have a huge gap"). The old element goes, the new one
     *  is display:none (inline, not only [hidden]) until its own load says it is the current picture. */
    /*  ★★ NO FLAP (Stuart 12-12: "if a station has radiovis reserve the space but if not then close the gap"): a NEW
     *  picture loads off to one side and takes the old one's place only once it has loaded — the space stays reserved
     *  through the change. No picture at all (a station without RadioVIS, a new station, Classic FM's text-only VIS)
     *  closes it at once. A picture that fails leaves whatever is showing (nothing → stays closed). */
    const collapse = (el: HTMLImageElement) => {
      const empty = el.cloneNode(false) as HTMLImageElement;
      empty.removeAttribute('src'); empty.hidden = true; empty.style.display = 'none';
      el.onload = el.onerror = null; el.replaceWith(empty);
    };
    if (!u) collapse(img);
    else {
      const fresh = img.cloneNode(false) as HTMLImageElement;
      fresh.removeAttribute('src');
      fresh.onload = () => {
        const live = $<HTMLImageElement>('rxProgImg');
        if (!live || progUrl !== u) return;   // tuned on while it loaded
        fresh.hidden = false; fresh.style.display = '';
        live.onload = live.onerror = null; live.replaceWith(fresh);
      };
      fresh.onerror = () => { /* keep what is showing */ };
      fresh.src = u;
    }
  }
}

/** ★ Set once an L/R reading has arrived — see lrDisplay (no flashing on a weak station). */
let lrSeen = false;

/** ★ Whether the deviation readout is currently answering — latched, with hysteresis, so a
 *  station sitting near the S/N threshold does not make it blink. See the note at its use. */
let devGateOpen = false;

/* ★ Scratch canvas for the composite eye, at GRID resolution — the smoothed upscale to the
 *  display happens in drawImage. Kept at module scope so it is allocated once, not per frame. */
/* ★★★ ONE SCRATCH CANVAS PER BAND. With one shared scratch, Safari handed the pilot box the
 *  STEREO band's image (an 8-lobe pattern in the pilot box, the boxes flashing each other's
 *  colours) — drawImage straight after putImageData on the same canvas is not synchronous
 *  there. Chromium never showed it. Stuart, 2026-09-14: "the pilot is flashing different
 *  colours". The server's grids were verified clean on the wire. */
const eyeTmp: Array<HTMLCanvasElement | null> = [null, null, null];
const eyeTmpCtx: Array<CanvasRenderingContext2D | null> = [null, null, null];

/** The last multipath figure we could stand behind, kept so a dip in confidence dims the reading
 *  instead of replacing it. Cleared on retune — it describes a station, not a receiver. */
let mpHeld = '';

/** RDS programme types, RDS (Europe) table — index 0..31. */
const PTY_EU = [
  'None', 'News', 'Current Affairs', 'Information', 'Sport', 'Education', 'Drama',
  'Culture', 'Science', 'Varied', 'Pop Music', 'Rock Music', 'Easy Listening',
  'Light Classical', 'Serious Classical', 'Other Music', 'Weather', 'Finance',
  "Children's", 'Social Affairs', 'Religion', 'Phone In', 'Travel', 'Leisure',
  'Jazz Music', 'Country Music', 'National Music', 'Oldies Music', 'Folk Music',
  'Documentary', 'Alarm Test', 'Alarm',
];

/** "+32°", "−32°", "0°" — a true minus sign, as the panel's other figures use. */
function fmtSignedDeg(d: number): string {
  const r = Math.round(d);
  return `${r > 0 ? '+' : r < 0 ? '\u2212' : ''}${Math.abs(r)}°`;
}

function renderRds() {
  const dash = '—';
  syncDecIdentity();
  // ★ HEX AND DECIMAL. Hex is how the standard defines PI, and how it decomposes into
  // country / coverage / reference — but plenty of databases, loggers and older receivers
  // quote it in DECIMAL, so DXers comparing catches see both forms. Showing both saves
  // anyone doing hex arithmetic to match a log entry (Stuart, 2026-07-27).
  $('rxPi').textContent  = rdsPi > 0 ? `${piHex(rdsPi)} · ${rdsPi}` : dash;
  // ★ The PS as it is ON AIR, not the stabilised display name — this is the instrument.
  // ★ …labelled when it is only the encoder's default ("* RDS * (No Station Name)", 12-03) — still exactly as received.
  $('rxPs').textContent  = psDisplay(rdsPsRaw) || rdsShown() || dash;
  $('rxRt').textContent  = rdsText || dash;
  // ★ RT+ — the tags point INTO RadioText, so they can only appear once group 3A has
  // announced which group carries them. That announcement is infrequent, which is why this
  // often fills in well after the RadioText itself.
  const rtpA = rdsExt?.rtpArtist ?? '', rtpT = rdsExt?.rtpTitle ?? '';
  $('rxRtp').textContent = (rtpA || rtpT)
    ? (rtpA && rtpT ? `${rtpA} — ${rtpT}` : (rtpT || rtpA))
    : dash;
  $('rxLps').textContent = rdsExt?.longPs?.trim() || dash;
  progRow(dash);
  $('rxPtyn').textContent = rdsExt?.ptyn?.trim() || dash;
  // RDS language codes (IEC 62106). Only the ones a European DXer will actually meet.
  const LANGS: Record<number, string> = {
    1:'Albanian',2:'Breton',3:'Catalan',4:'Croatian',5:'Welsh',6:'Czech',7:'Danish',
    8:'German',9:'English',10:'Spanish',11:'Esperanto',12:'Estonian',13:'Basque',
    14:'Faroese',15:'French',16:'Frisian',17:'Irish',18:'Gaelic',19:'Galician',
    20:'Icelandic',21:'Italian',22:'Lappish',23:'Latin',24:'Latvian',25:'Luxembourgish',
    26:'Lithuanian',27:'Hungarian',28:'Maltese',29:'Dutch',30:'Norwegian',31:'Occitan',
    32:'Polish',33:'Portuguese',34:'Romanian',35:'Romansh',36:'Serbian',37:'Slovak',
    38:'Slovene',39:'Finnish',40:'Swedish',41:'Turkish',42:'Flemish',43:'Walloon',
  };
  const lang = rdsExt?.lang ?? 0;
  $('rxLang').textContent = lang ? (LANGS[lang] ?? `code ${lang}`) : dash;
  const ph = rdsExt?.pinHour ?? -1;
  $('rxPin').textContent = ph >= 0
    ? `day ${rdsExt!.pinDay} ${String(ph).padStart(2,'0')}:${String(rdsExt!.pinMin).padStart(2,'0')}`
    : dash;
  // ★ ODA — which Open Data Applications the station runs. This is what tells you whether an
  // empty "Now playing" means the station sends no RT+, or that we failed to decode it.
  const ODA_NAMES: Record<string, string> = {
    '4BD7': 'RT+', '6552': 'eRT', 'CD46': 'TMC', 'CD47': 'TMC', '0093': 'DAB x-ref',
    '4BD8': 'RT+ (group B)', 'C563': 'ID Logic', '6365': 'RDS2 station logo',
  };
  const odas = rdsExt?.oda ?? [];
  $('rxOda').textContent = odas.length
    ? odas.map(o => `${ODA_NAMES[o.aid] ?? o.aid} in ${o.grp >> 1}${(o.grp & 1) ? 'B' : 'A'}`).join(', ')
    : dash;
  // ★ EON — the sister stations. TA on one of them is why a car radio switches over.
  const eons = rdsExt?.eon ?? [];
  $('rxEon').textContent = eons.length
    ? eons.map(e => {
        const ps = psDisplay(e.ps);   // ★ a sister station's placeholder PS labelled too (12-03)
        const f = e.af ? ` ${(e.af / 1000).toFixed(1)}` : '';
        return `${ps || e.pi}${f}${e.ta === 1 ? ' [TA]' : ''}`;
      }).join('  ')
    : dash;
  // ★ In RAW, read the UNCONFIRMED value and mark the label; otherwise the confirmed one.
  // A field is "confirmed" when the confirmed value has actually arrived (>= 0) — that is the
  // same test the panel already uses for "known", so red simply means "seen but not yet
  // trusted" and green means "this is what CONFIRMED mode would show".
  const pty = rdsExt?.pty ?? -1;
  $('rxPty').textContent = pty >= 0 ? `${PTY_EU[pty] ?? '?'} (${pty})` : dash;
  // TP/TA/MS are one-bit flags; show the ones that are SET rather than a row of noes.
  const tpV = rdsExt?.tp ?? -1;
  const taV = rdsExt?.ta ?? -1;
  const msV = rdsExt?.ms ?? -1;
  const f: string[] = [];
  if (tpV === 1) f.push('TP');
  if (taV === 1) f.push('TA');
  if (msV === 1) f.push('Music'); else if (msV === 0) f.push('Speech');
  $('rxFlags').textContent = f.length ? f.join(' · ') : dash;
  // All three share block B, so they confirm together — one label for the row is honest.
  $('rxBer').textContent = rdsBer >= 0 ? `${rdsBer}%` : dash;
  // ★ Say what the level is RELATIVE TO. On its own "-10 dB" invites the reading that the
  // signal is weak, when it is the normal injection ratio for a healthy station.
  // ★ Deviations in kHz, each said against its own spec band so the number explains itself
  // — "6.8 kHz" means nothing without knowing 6.0–7.5 is nominal (Stuart: "make it clear").
  // ★★ MPX S/N, and WHAT IT DID. A number on its own invites "is 22 good?"; showing the corner
  //    the receiver chose because of it answers the question the listener actually has, which is
  //    "why does this sound the way it does". Only mentioned when it is actually acting — on a
  //    clean signal the treatment is bypassed entirely and saying "15.0 kHz" would imply a filter
  //    is in circuit when none is.
  const snrEl = $('rxMpxSnr');
  const snr = rdsExt?.mpxSnr ?? 0;
  /* ★★★ 12-09 THE FM 'NR' KEY (wspBtn) IS GONE — G took its job. Reading it here threw on null and took the whole
   *     panel down from this row on (Stuart: "advanced RDS broken URGENT", Pi, b103 + sidenr9): pilot, RDS dev, MPX,
   *     multipath, the scopes, all dashes. Without the key there is no switch to have bypassed: say what is ACTING. */
  const wspKey = document.getElementById('wspBtn');
  const wspOff = !!wspKey && !wspKey.classList.contains('on');
  if (rdsExt && rdsExt.snrOk === false) {
    // ★★ NO PILOT, NO FIGURE. Printing 70 dB — on a meter whose leakage floor caps it near 34 —
    //    beside 580.9% multipath was the panel reporting arithmetic as measurement.
    snrEl.textContent = 'no pilot to measure';
    snrEl.style.color = '';
  } else if (rdsExt && snr > 0.5) {
    const lmr = rdsExt.hiCutLmr ?? 15000, aud = rdsExt.hiCutAud ?? 15000;
    const acting = lmr < 14000 || aud < 14000;
    // ★★ "BYPASSED" IS NOT "CLEAN". With the switch off nothing is acting either, but for a
    //    completely different reason — and printing "clean · no treatment" over a hissy signal
    //    because the LISTENER turned the treatment off would be the panel telling a flat lie
    //    (Stuart, 2026-08-14: "you could put a bypass label in to show it being bypassed").
    const how = wspOff ? 'bypassed'
              : !acting ? (wspKey ? 'clean · no treatment' : '')
              : aud < 14000 ? `blend ${(lmr / 1000).toFixed(1)}k · cut ${(aud / 1000).toFixed(1)}k`
              : `blend ${(lmr / 1000).toFixed(1)}k`;
    snrEl.textContent = how ? `${snr.toFixed(0)} dB · ${how}` : `${snr.toFixed(0)} dB`;
    // ★ Green only when nothing is being done. Amber is not a warning here — it means the
    //   receiver is working for its living, which on a difficult signal is the good outcome.
    snrEl.style.color = wspOff || !how ? '' : acting ? '#ffd479' : '#7dff9a';
  } else { snrEl.textContent = dash; snrEl.style.color = ''; }

  // ★★★ MULTIPATH — and it is deliberately NOT described as bad news at low levels. Every real
  //     signal has some, and a DXer needs to know whether what they are hearing is a reflection
  //     (which an aerial rotation may fix) or noise (which it will not).
  const mpEl = $('rxMultipath');
  const mp = rdsExt?.multipath ?? 0;
  // ★★★ ORDERED SO THAT A TRUSTED READING ALWAYS PRINTS SOMETHING. The dash was a FOURTH state
  //     nobody meant to design: valid, trusted, but numerically ~0 after the noise correction, so
  //     it fell past every branch to the fallback. On a 27 dB station that made the field flicker
  //     between a figure and "—" (Stuart, 2026-08-14, second report of flashing — the first was a
  //     validity threshold, this one is a different cause with the same symptom).
  // ★★ "NONE DETECTED" IS A RESULT. Zero multipath on a signal we can measure is exactly the good
  //    news a DXer wants, and printing a dash for it says "no data" — the opposite meaning.
  if (rdsExt && rdsExt.snrOk === false) {
    mpEl.textContent = 'no pilot to measure';
    mpEl.style.color = '';
  } else if (rdsExt && rdsExt.multipathOk) {
    const pct = mp * 100;
    const label = pct < 0.5 ? 'none detected'
                : mp < 0.03 ? 'clean' : mp < 0.10 ? 'slight' : mp < 0.20 ? 'moderate' : 'severe';
    /* ★★ AND WHETHER IMS IS ACTING ON IT. Multipath is the fault IMS answers, so its action
     *    belongs beside the measurement that triggered it — the same measurement-and-action
     *    pairing IF NARROW and CEQ already use. Silent when IMS is not the reason for the blend,
     *    which is most of the time: CEQ takes strong signals, and below ~14 dB the noise curve
     *    has already blended further than IMS would ask for. */
    /* ★★★ AND WHY IT IS NOT, WHENEVER IT IS NOT — INCLUDING "nothing to suppress". I first left
     *      that case silent as clutter, reasoning that the percentage beside it already says so.
     *      That was wrong twice over: CEQ prints "standing by · nothing to correct" in the very
     *      same panel for the very same situation, so the silence read as a BROKEN readout rather
     *      than a calm one — Stuart went looking for it twice ("not seeing the IMS status", "still
     *      no IMS standby status"). A reader cannot tell "this control has nothing to say" from
     *      "this control is not reporting"; only the control can, and it must say which.
     *  ★ Silent only when the listener has switched IMS OFF, where the button already says it. */
    const base = pct < 0.5 ? label : `${pct.toFixed(1)}% · ${label}`;
    mpEl.textContent = base;
    mpEl.style.color = mp < 0.03 ? '#7dff9a' : mp < 0.10 ? '' : mp < 0.20 ? '#ffd479' : '#ff9a9a';
    mpHeld = mpEl.textContent;
  } else if (rdsExt && mpHeld) {
    // ★ Confidence dipped — dim the last good figure rather than replacing it. The eye is drawn to
    //   change, so a panel that swaps text is harder to read than one that fades.
    mpEl.textContent = `${mpHeld} · held`;
    mpEl.style.color = 'rgba(255,255,255,0.35)';
  } else if (rdsExt) {
    mpEl.textContent = 'too noisy to judge';
    mpEl.style.color = '';
  } else { mpEl.textContent = dash; mpEl.style.color = ''; }

  /* ★★★ APPENDED AFTER THE WHOLE CHAIN, NOT INSIDE ONE BRANCH — and that placement was the bug.
   *      The note lived in the "multipath reading is VALID" arm, so on the one station where the
   *      question is most pressing — 46.1% severe, tagged `held` because the meter cannot judge at
   *      6 dB — the row took the `held` arm instead and IMS said nothing at all. Stuart looked for
   *      it three times and then reasonably suspected the deploy: "still not seeing any of the IMS
   *      status ... which makes me think stale packages are being pushed". The package was right;
   *      the branch was wrong. (Verified by decoding the served bundle before changing anything —
   *      see memory/hermes_bundle_grep_utf16 for why guessing at that costs an hour.)
   *  ★ A control's status must not depend on whether SOME OTHER reading happened to be valid.
   *  ★ mpHeld deliberately does NOT carry this: it stores the last good MULTIPATH figure, and
   *    freezing a stale IMS verdict into it would outlive the state it describes. */
  {
    const imsHz = Number(rdsExt?.imsBlend ?? 0);
    const imsWhy = Number(rdsExt?.imsWhy ?? 1);
    const imsNote = imsHz > 0 ? `IMS blending L−R to ${(imsHz / 1000).toFixed(1)}k`
                  : imsWhy === 2 ? 'IMS standing by · CEQ has it'
                  : imsWhy === 3 ? 'IMS standing by · nothing to suppress'
                  : imsWhy === 4 ? 'IMS standing by · NR already blending further'
                  : imsWhy === 5 ? 'IMS standing by · multipath not measurable at this S/N'
                  : '';
    if (rdsExt && imsNote) mpEl.textContent = `${mpEl.textContent} · ${imsNote}`;
  }

  // ★★ THE BLANKER'S RATE, a DIAGNOSTIC before it is a control: it answers "is that crackle me or
  //    the station?", which an owner otherwise has no way to settle.
  const nbEl = $('rxNb');
  const nbR = (rdsExt?.nbRate ?? 0) * 100;
  if (rdsExt) {
    nbEl.textContent = nbR < 0.005 ? 'nothing to blank'
                     : `${nbR.toFixed(nbR < 1 ? 2 : 1)}% blanked`;
    // ★ Amber only once it is removing enough to matter — a trickle is normal and colouring it
    //   would cry wolf.
    nbEl.style.color = nbR > 0.5 ? '#ffd479' : nbR < 0.005 ? '#7dff9a' : '';
  } else { nbEl.textContent = dash; nbEl.style.color = ''; }

  // ★★ CEQ, SHOWN AS BEFORE -> AFTER, because "engaged" says nothing about whether it HELPED, and
  //    a blind equaliser quietly making things worse is the failure mode that matters.
  const ceqEl = $('rxCeq');
  if (rdsExt && rdsExt.ceqOn) {
    const before = (rdsExt.multipath ?? 0) * 100, after = (rdsExt.ceqAfter ?? 0) * 100;
    const gained = before > 0.5 && after < before * 0.8;
    ceqEl.textContent = `${before.toFixed(1)}% → ${after.toFixed(1)}%` + (gained ? '' : ' · little change');
    ceqEl.style.color = gained ? '#7dff9a' : '';
  } else if (rdsExt) {
    // ★★ AND WHY IT IS NOT RUNNING. "Standing by" alone left the owner unable to tell whether it
    //    had declined or failed — especially on a station being FOUGHT OVER, which reads as severe
    //    multipath while sitting well under the S/N the equaliser needs. Co-channel is not
    //    multipath: a reflection is your own signal arriving twice and can be inverted; a second
    //    TRANSMITTER cannot be, by anyone.
    const why = rdsExt.ceqWhy ?? 3;
    ceqEl.textContent = why === 1 ? 'off'
                      : why === 2 ? 'signal too weak to equalise'
                      : 'standing by · nothing to correct';
    /* ★★ GREEN WHEN THERE IS NOTHING TO CORRECT — that is the healthy answer, the same verdict
     *    MULTIPATH gives in green on the row above ("clean"), and BLANKER gives for "nothing to
     *    blank". Stuart, 2026-10-16: CEQ and IF NARROW "should be green ... as both of them are
     *    reporting everything being within normal parameters". "off" is the listener's choice and
     *    "too weak" is a limit, not a fault — both stay uncoloured. */
    ceqEl.style.color = why === 1 || why === 2 ? '' : '#7dff9a';
  } else { ceqEl.textContent = dash; ceqEl.style.color = ''; }

  // ★★ THE IF-NARROWING BENEFIT, read against the CURRENT state — the shadow always evaluates THE
  //    OTHER OPTION, so the sign flips the moment the filter engages and a bare number is
  //    genuinely ambiguous.
  const ifEl = $('rxIfGain');
  const ifG = rdsExt?.ifGain ?? 0;
  const ifC = rdsExt?.ifCand ?? 0;
  const ifBw = rdsExt?.ifBw ?? 0;
  /* ★★★ AN APPLIED WIDTH IS REPORTED WHATEVER ASKED FOR IT. This row used to be gated ENTIRELY on
   *      `ifC` — IMS's shadow candidate — so with IMS switched off it fell to a dash even while
   *      the filter was genuinely narrowed, which since auto bandwidth exists is a lie about the
   *      receiver. Stuart: "if i toggle off the IMS the auto bw readout ... is not showing any
   *      narrowing." Two requesters share this filter (see RxPipeline::setAutoBandwidth); the row
   *      reports the RESULT, so it cannot belong to either one of them.
   *  ★★ The "wide would gain/cost" half is IMS's measurement and is still only shown when IMS has
   *     actually measured it. Without it the width is stated plainly rather than dressed up with a
   *     benefit figure nobody computed. */
  const ifShadow = ifC > 0 && (rdsExt?.mpxSnr ?? 0) > 0.5;
  if (rdsExt && ifBw > 0) {
    /* ★★★ THE WORD WAS HARDCODED. This printed "Nk narrow" for EVERY width, so a filter sitting
     *  at the ordinary FM width announced itself as narrowed and a genuinely wide one said the
     *  same. Stuart, 2026-09-26, looking at Saber's box: "its 194 now so I would consider that
     *  Wide as 192K is the usual FM width."
     *  ★★ A broadcast FM channel is 200 kHz spaced and the signal occupies roughly 180-200 kHz, so
     *  around 192k IS the ordinary case — it deserves no adjective at all. An adjective is a claim,
     *  and a claim about every value is a claim about none.
     *  ★ Only the genuinely unusual gets a word: below 160k the filter is cutting into the
     *  multiplex (stereo and RDS live out to 57 kHz, i.e. ±60 kHz of the carrier), above 220k it is
     *  admitting the neighbour. Between them, state the number and stop talking. */
    const ifK = Math.round(ifBw / 1000);
    const ifWord = ifK <= 160 ? ' narrow' : ifK >= 220 ? ' wide' : '';
    ifEl.textContent = `${ifK}k${ifWord}` + (ifShadow
      ? ` · wide would ${ifG > 1.5 ? `gain ${ifG.toFixed(1)} dB` : `cost ${Math.abs(ifG).toFixed(1)} dB`}`
      : '');
    ifEl.style.color = '#7dff9a';
  } else if (rdsExt && ifShadow) {
    const kHz = Math.round(ifC / 1000);
    const verdict = ifG > 1.5 ? 'would help' : ifG < -1.5 ? 'would cost' : 'no real gain';
    ifEl.textContent = `wide · ${kHz}k ${verdict} (${ifG >= 0 ? '+' : ''}${ifG.toFixed(1)} dB)`;
    /* ★★ GREEN IN EVERY VERDICT HERE. This arm is the filter sitting WIDE with the shadow judging
     *    the 110k cut: "would cost" and "no real gain" both mean wide is the right choice — normal
     *    parameters, not a quiet warning (Stuart, 2026-10-16) — and "would help" is the adjacent-
     *    channel arm's own evidence, which engages from here or deliberately declines to trade a
     *    live RDS decode for under 3 dB. None of the three is a fault on this receiver. */
    ifEl.style.color = '#7dff9a';
  } else { ifEl.textContent = dash; ifEl.style.color = ''; }

  const pdev = rdsExt?.pilotDev ?? 0;
  const rdev = rdsExt?.rdsDev ?? 0;
  const pEl = $('rxPilotDev'), rEl = $('rxRdsDev');
  if (pdev > 0.2) {
    const ok = pdev >= 6.0 && pdev <= 7.5;
    /* ★★ AND WHETHER THE PLL IS ACTUALLY LOCKED, which the deviation alone does not say: 5.2 kHz
     *    reads "low" against the 6.0-7.5 spec while the loop is locked and stereo is playing. The
     *    only other "lock" in this panel belongs to the RDS constellation, so without this the
     *    reader has one word covering two independent failures. */
    const plk = rdsExt?.pilotLock;
    const lockTxt = plk === undefined ? '' : plk ? ' · locked' : ' · NOT locked';
    pEl.textContent = `${pdev.toFixed(1)} kHz · ${ok ? 'nominal' : pdev < 6 ? 'low' : 'high'}${lockTxt}`;
    pEl.style.color = plk === false ? '#ffd479' : ok ? '#7dff9a' : '#ffd479';
  } else { pEl.textContent = dash; pEl.style.color = ''; }
  /* ★★★ AND STAND DOWN WHEN THERE IS NOTHING TO MEASURE — THIS ROW WAS THE ONLY ONE THAT DID NOT.
   *  Stuart, 2026-09-26, Heart 96.6 forced to 110k (±55 kHz, i.e. the passband edge BELOW the
   *  57 kHz subcarrier): every other field on the panel correctly declined — ERRORS "—",
   *  MULTIPATH "not measurable at this S/N", CEQ "signal too weak to equalise", RDS↔PILOT
   *  "unstable — not measurable", the deviation meter "buried in noise — level not measurable",
   *  the constellation "RDS no lock". RDS DEV alone printed
   *      avg 3.3 · peak 11.3 · raw 4.7 kHz · nominal
   *  at 5 dB MPX S/N. **11.3 kHz is TWICE the spec ceiling** (7.5 % of 75 = 5.6 kHz) and it was
   *  labelled "nominal", because the verdict reads `rdev` while the impossible-value check was
   *  watching a different number than the one that had gone impossible.
   *  ★★ THE SERVER'S OWN GATE CANNOT CATCH THIS. `agg_.groupTotal > 0` is sticky PER PI — it exists
   *     so a FADE keeps its last honest value instead of flapping to a dash — so once a station
   *     has ever produced groups the row keeps publishing through a total loss of lock. That is
   *     right for a fade and wrong for a receiver that can no longer hear the subcarrier at all.
   *  ★ SO REUSE devGateOpen, the panel's existing latched MPX S/N gate (10 dB in, 8 out), rather
   *    than inventing a threshold. Those numbers are already paid for: a hard 20 called
   *    TGCFabian's own FelineFM "buried in noise" while it decoded at 12.4 groups/s. One rule, one
   *    place — the alternative is a sixth outing for the one-threshold flap. */
  /* ✗✗✗ BLOCK SYNC IS NOT THE SAME AS USABLE BLOCKS. This was gated on S/N alone, so a station
   *     with 100 % BLOCK ERRORS printed "avg 7.2 · peak 13.6 · raw 10.2 kHz" — measured from pure
   *     noise in the ±2.4 kHz band — while every neighbouring field on the same screen said "not
   *     measurable" (Stuart, 2026-09-27, 107.400). The frame before it showed a dash only because
   *     errors were "—" (no sync at all): at 100 % you HAVE sync and zero good blocks, and the row
   *     happily measured the hiss.
   *  ★★ The "over spec — suspect" ceiling did fire, and that is the LAST line of defence, not the
   *     right one — it catches an impossible number after the fact instead of declining to state
   *     one. Same fault shape as the rotation detector: a confident output from unusable input.
   *  ★ 50 % is not a tuned constant, it is the point past which the majority of blocks are wrong;
   *    nothing derived from the subcarrier deserves a figure there. */
  const rdsBerBad = rdsBer >= 50;
  const rdsMeasurable = (devGateOpen || (rdsExt?.mpxSnr ?? 0) <= 0) && !rdsBerBad;
  if (rdev > 0.2 && !rdsMeasurable) {
    /* ★ Say it in the panel's own idiom, and in the SAME words the deviation meter uses two rows
     *  down — two readouts in one box must not describe the same condition differently. */
    /* ★ NAME THE REASON. "at this S/N" in front of a 34 dB S/N reading reads as a broken panel;
     *  the error rate is a different complaint and the user can see both numbers. */
    rEl.textContent = rdsBerBad ? 'not measurable at this error rate'
                                : 'not measurable at this S/N';
    rEl.style.color = '#ffd479';
  } else if (rdev > 0.2) {
    // ★★ THE SCALE HAS A CEILING, SO THE LABELS MUST TOO. 7.5% of 75 kHz = 5.6 kHz is the spec
    // maximum, and the old wording ran open-ended: anything above 4 kHz was called "generous",
    // so a reading of 12.9 kHz — physically impossible — was presented as a station doing well
    // (Stuart, 2026-07-27). A number past the ceiling is evidence of a MEASUREMENT problem, not
    // of a strong subcarrier, and must never be dressed up as good news.
    // ★ The server now returns -1 with no block sync, which was the cause in that case; this is
    // the second line of defence, for anything else that could put the estimate out of range.
    /* ★★★ THE VERDICT IS JUDGED ON THE MEASURED PEAK WHEN WE HAVE ONE. `rdev` scales a mean
     *  envelope by a fixed 1.520 crest factor; Hans's Pira table implies 1.770 on real
     *  broadcasts, so it reads ~16 % low — which is the "~1.3 dB low against a Pira" the engine
     *  had already noticed and wrongly filed as a signal-path loss. Judging "weak" on a figure
     *  that is systematically 16 % under the truth mislabels stations near the boundaries.
     *  ★★ BOTH ARE SHOWN. The averaged figure is the one validated against Hans's analyser and it
     *  is NOT changed or hidden (Stuart, 2026-09-26: "we must however also preserve our PIRA
     *  tested numbers") — peak first, average beside it, exactly as the deviation meter reads. */
    /* ★★★ THE VERDICT STAYS ON THE PIRA-TESTED FIGURE. The measured peak is shown beside it but
     *  is NOT yet trusted to judge: the percentile it uses is a free parameter, and on 104.2 it
     *  put peak/avg at 1.431 where Hans's table implies the correction should be 1.164 — about
     *  23 % over. Swapping a fitted constant (1.520) for a fitted percentile is the same mistake
     *  in a new place, and the Pira session's own rule was "MEASURE the constant, don't fit it".
     *  ★★ So: `rdev` decides the words, exactly as it always has, and nothing validated against
     *  Hans's analyser changes (Stuart: "we must however also preserve our PIRA tested numbers").
     *  The peak rides alongside as information until a known MPX input settles the statistic. */
    const rpk = rdsExt?.rdsDevPeak ?? 0;
    const impossible = rdev > 5.8, strong = rdev >= 4.0, low = rdev < 1.5;
    /* ★★ "TYPICAL" READ AS A SECOND AVERAGE. Stuart, 2026-09-26: "difference between average and
     *  typical? I read both of those as an average." Beside a figure labelled `avg` it does —
     *  and it was already the odd one out: the PILOT row above says "nominal" and the MPX
     *  deviation row says "nominal", so RDS alone spoke a different dialect for the same idea.
     *  ★ Both numbers are labelled now, in the same words and the same order the deviation row
     *    uses, so nothing has to be inferred from position. */
    const pkTxt = rpk > 0.2 ? ` · peak ${rpk.toFixed(1)}` : '';
    /* ★★★ THE CALIBRATION CONTROL, AND WHY IT IS ONLY SOMETIMES DRAWN. `rdsDevRaw` is `avg` with
     *  the guard-band noise subtraction skipped — identical maths otherwise, identical smoother.
     *  When the guard is off the server sends the same number twice, and a row reading
     *  "avg 2.1 · raw 2.1" is noise in the panel, so it appears only where the subtraction is
     *  actually doing something (>2 %). ★★ What to do with it: if `raw` lands on MpxTool and `avg`
     *  reads ~16 % under, the guard band is eating signal and the 1.520 crest factor is innocent.
     *  If raw and avg sit low TOGETHER, the constant is the suspect — and that case needs a known
     *  MPX input, not a fit against Hans's six stations. ✗ Not a user-facing deviation. */
    const rraw = rdsExt?.rdsDevRaw ?? 0;
    const rawTxt = rraw > 0.2 && Math.abs(rraw - rdev) > rdev * 0.02 ? ` · raw ${rraw.toFixed(1)}` : '';
    rEl.textContent = `avg ${rdev.toFixed(1)}${pkTxt}${rawTxt} kHz · ${impossible ? 'over spec — suspect' : low ? 'weak' : strong ? 'generous' : 'nominal'}`;
    rEl.style.color = impossible ? '#ff8a7d' : low ? '#ffd479' : '#7dff9a';
  } else if (rdev >= 0) {
    // ★★ ALWAYS VISIBLE, EVEN AT ZERO. A dash cannot be told from a broken readout, and this one
    //    WAS broken — the server misspelled the field, so it had never populated at all. Someone
    //    measuring against a Pira needs to see the number is live and reading nothing, not an
    //    absence that might mean either (Stuart, 2026-08-11, for Hans).
    //    ★ -1 is the server's honest "no block sync, cannot measure", and stays a dash: that is a
    //      real absence rather than a real zero.
    rEl.textContent = `${rdev.toFixed(1)} kHz · no subcarrier`;
    rEl.style.color = '#ffd479';
  } else { rEl.textContent = dash; rEl.style.color = ''; }
  // ★★★ RDS-to-pilot phase. Correct is near 0 or near 90 (quadrature encoding); the middle
  // ground is a transmitter fault, so say which it is rather than leaving a bare number to
  // be interpreted — the whole reason this field exists is that reading it takes equipment
  // most people do not have (HansVanEijsden, FMDX.org, 2026-07-26).
  const rdsPhase = rdsExt?.phase ?? -1;
  const coh = rdsExt?.phaseCoh ?? 0;
  const phEl = $('rxPhase');
  // ★★★ THE SIZER IS SET FROM CODE, NOT FROM THE MARKUP. index.html held the reserve string by
  // hand — "rotating — encoder not locked to pilot" — and when the DRIFT RATE was added to the
  // live message it grew to "rotating 2°/s — …", one line longer than the box reserved for it.
  // #rxPhase is absolutely positioned, so the overflow landed ON TOP OF RadioText (Stuart's
  // screenshot, 2026-07-28). The old comment said "keep the sizer in step" — a rule a human has
  // to remember is a rule that breaks, so the string now lives in ONE place and the sizer is
  // corrected at render time. Widest digits, because 00 is wider than 2 in most faces.
  const PHASE_RESERVE = 'rotating 00°/s — encoder not locked to pilot';
  const szEl = phEl.parentElement?.querySelector('.sizer') as HTMLElement | null;
  if (szEl && szEl.textContent !== PHASE_RESERVE) szEl.textContent = PHASE_RESERVE;
  // ★★ NEVER STATE A PHASE WE CANNOT STAND BEHIND. The estimate averages unit vectors at
  // twice the symbol angle; if our 57 kHz reference drifts at all, those vectors cancel and
  // the average collapses while STILL producing a plausible angle. Observed on air as
  // Classic FM cycling red/amber/green rapidly, and Heart reading 45 then 27 degrees.
  // ★ A confident wrong number here is worse than none: this field would be telling
  // broadcasters their transmitters are faulty (Stuart, 2026-07-26).
  if (rdsPhase < 0 || coh < 0.35) {
    // ★★ A ROTATING CONSTELLATION IS A DIAGNOSIS, NOT A FAILURE. Low coherence with a LOW
    // block error rate is a distinctive combination: the symbols are being decoded perfectly
    // (differential detection does not care about a steady rotation), but the phase is
    // sweeping — which means the station's encoder is not locked to its pilot at all. It
    // draws as a clean RING rather than two lobes, and calling that "noisy" is exactly wrong.
    // ★ Confirmed on Classic FM by two INDEPENDENT receivers, an RTL-SDR and an SDRplay
    // RSP1B, which agreed (2026-07-26). That is a finding a DXer would buy an analyser for.
    const rotating = rdsPhase >= 0 && coh < 0.35 && rdsBer >= 0 && rdsBer < 20;
    phEl.textContent = rdsPhase < 0 ? dash
                     : rotating     ? 'rotating — encoder not locked to pilot'
                                    : 'unstable — not measurable';
    phEl.style.color = rotating ? '#ffd479' : 'var(--text-dim)';
  } else {
    const d0 = Math.min(rdsPhase, 180 - rdsPhase);   // distance from 0/180
    const d90 = Math.abs(rdsPhase - 90);             // distance from quadrature
    const near = Math.min(d0, d90);
    // ★ Only claim a FAULT when the estimate is genuinely solid — asserting a transmitter
    // defect is serious, so the bar for saying it is higher than for the other states.
    // ★ WIDER BANDS, because the measurement is steadier than the labels were. Heart read
    // 27/25/24 degrees across two receivers and two antennas — three degrees of spread — yet
    // flipped between "off nominal" and "FAULT" because the boundary sat at 25. A verdict
    // that changes on a one-degree drift makes a stable measurement look unstable, which is
    // the opposite of what a diagnostic should do (Stuart, 2026-07-26).
    // ★ FAULT is now reserved for genuinely far out (>40 degrees from BOTH nominals) and
    // still requires a solid estimate — calling a broadcaster's transmitter defective
    // deserves the higher bar.
    // ★★ SLOW ROTATION LOOKS PERFECTLY STEADY. Coherence collapses only when the phase turns
    // FAST relative to the averaging window — Classic FM does, draws a circle, and is caught by
    // the branch above. A station whose encoder is only slightly off its pilot keeps coherence
    // high (67%) while the angle walks the whole range, so it slipped through and displayed a
    // number that swept 0->90 and back (Stuart, on Harborough FM, 2026-07-27).
    // ★ The rate is the honest test, and it does not depend on coherence at all. Our 57 kHz
    // reference IS the station's own pilot tripled, so a locked encoder sits still however weak
    // the signal — a steady march means the subcarrier genuinely is not 3x the pilot.
    // ★ 2 deg/s: comfortably above the wander of a noisy estimate, and it takes 45 s to cross
    // the range at that rate, so nothing that drifts this steadily is doing it by accident.
    // ★ NO EARLY RETURN — this runs inside renderRds(), and everything below (the PI
    // decomposition and the rest of the panel) still has to happen.
    const drift = rdsExt?.phaseDrift ?? 0;
    if (drift >= 2) {
      phEl.textContent = `rotating ${drift.toFixed(0)}°/s — encoder not locked to pilot`;
      phEl.style.color = '#ffd479';
    } else {
      const verdict = near <= 12 ? (d0 <= d90 ? 'in phase' : 'quadrature')
                    : near <= 40 ? 'off nominal'
                    : coh > 0.7  ? 'FAULT'
                    : 'off nominal';
      // ★ Signed when the server sends it (2026-10-10): + = RDS leads 3 × pilot. The verdict stays on the distance.
      const shown = rdsExt?.phaseSigned !== undefined ? fmtSignedDeg(rdsExt.phaseSigned) : `${rdsPhase.toFixed(0)}°`;
      phEl.textContent = `${shown} · ${verdict} · ${(coh * 100).toFixed(0)}% steady`;
      phEl.style.color = near <= 12 ? '#7dff9a' : near <= 40 ? '#ffd479' : '#ff8a7d';
    }
  }

  // ── PI decomposition — free, it is arithmetic on a number we already have ──────
  // Country code (top nibble), coverage area, and the programme reference number, as the
  // FM-DX Webserver breaks it out. Coverage is the interesting one to a DXer: it says
  // whether a catch is a local filler or a national network.
  const COV = ['Local', 'International', 'National', 'Supra-regional',
               'Regional 1', 'Regional 2', 'Regional 3', 'Regional 4',
               'Regional 5', 'Regional 6', 'Regional 7', 'Regional 8',
               'Regional 9', 'Regional 10', 'Regional 11', 'Regional 12'];
  $('rxPiDetail').textContent = rdsPi > 0
    ? `${COV[(rdsPi >> 8) & 0xF]} · ref ${rdsPi & 0xFF} · cc ${(rdsPi >> 12) & 0xF}`
    : dash;
  // ★ SAY WHY IT IS BLANK. The flag logic refuses to guess a country: it uses the ECC
  // (group 1A) when present, otherwise it validates the PI's country nibble against the
  // RECEIVER's own country — so a server that does not know where it is resolves to
  // nothing. Correct for the station bar, but in an expert panel an empty field reads as
  // broken rather than as "not established yet" (Stuart, 2026-07-26).
  // ECC is also infrequent — group 1A — so this often fills in later, like the clock.
  $('rxCountry').textContent = rdsIso
    ? `${rdsIso.toUpperCase()}${rdsEcc ? ` · ECC ${rdsEcc.toString(16).toUpperCase()}` : ' · from PI'}`
    : rdsEcc
      ? `ECC ${rdsEcc.toString(16).toUpperCase()} · unmatched`
      : (rdsExt?.gtot ?? 0) > 0 ? 'waiting for ECC (1A)' : dash;
  // ★ A FLAG FROM ANOTHER COUNTRY IS NOT A DECODER FAULT (RC30). The Ukrainian server showed Moroccan flags: those
  //   stations really send Morocco's ECC. Say so beside the country rather than leave it looking wrong.
  if (rdsIso && serverIso && rdsIso.toLowerCase() !== serverIso.toLowerCase())
    $('rxCountry').textContent += ` — not this receiver's country (${serverIso.toUpperCase()}): a long-distance catch, or a station sending the wrong code`;
  $('rxCall').textContent = rdsCall ? `${rdsCall} · from the PI (US)` : dash;

  // DI — four flags, assembled across the four name segments.
  // ★★ THE FIELD THIS WHOLE RAW/CONFIRMED SPLIT CAME FROM. Each flag is ONE BIT in one group,
  // so a single mis-corrected block used to set one permanently. In RAW you can now watch them
  // flicker: a genuine flag sits steady across hundreds of groups, corruption does not — which
  // is the only way to tell "this station really is compressed" from "one bad block said so".
  const di = rdsExt?.di ?? -1;
  if (di < 0) $('rxDi').textContent = dash;
  else {
    const d: string[] = [];
    if (di & 1) d.push('Stereo'); else d.push('Mono');
    if (di & 2) d.push('Artificial head');
    if (di & 4) d.push('Compressed');
    if (di & 8) d.push('Dynamic PTY');
    $('rxDi').textContent = d.join(' · ');
  }

  // ★ CT — transmitted once a minute, so RECEIVING one at all proves whole groups are
  // arriving intact, and its offset identifies the network's timezone.
  // ★ CT is transmitted ONCE A MINUTE (group 4A), against ~11 groups a second — about one
  // group in 660. So a dash means "not caught yet" far more often than "not transmitted",
  // and it needs BOTH blocks C and D intact with no repetition to fall back on. Saying
  // "waiting" instead of "—" is the honest reading, and it stops the user concluding the
  // station does not send it (Stuart: car stereos set their clocks from this, 2026-07-26).
  const ct = rdsExt?.ct ?? -1;
  const g4a = rdsExt?.grp?.[8] ?? 0;      // group 4A = index 4*2+0
  if (ct < 0) {
    $('rxCt').textContent = (rdsExt?.gtot ?? 0) > 0
      ? (g4a > 0 ? 'seen, damaged' : 'waiting… (1/min)')
      : dash;
  } else {
    const hh = String(Math.floor(ct / 60)).padStart(2, '0');
    const mm = String(ct % 60).padStart(2, '0');
    const off = rdsExt!.ctoff;
    const os = off === 0 ? 'UTC' : `UTC${off > 0 ? '+' : '−'}${Math.abs(off) / 2}`;
    $('rxCt').textContent = `${hh}:${mm} ${os}`;
  }

  // ★ Group-type histogram — identifies a transmitter's configuration, and shows whether a
  // weak signal is delivering a representative mix or only the easy groups.
  const grp = rdsExt?.grp ?? [];
  const tot = rdsExt?.gtot ?? 0;
  if (!tot) { $('rxGroups').textContent = dash; $('rxRate').textContent = dash; }
  else {
    const parts: string[] = [];
    for (let i = 0; i < grp.length; i++) {
      if (!grp[i]) continue;
      const name = `${i >> 1}${(i & 1) ? 'B' : 'A'}`;
      parts.push(`${name} ${Math.round((grp[i] / tot) * 100)}%`);
    }
    parts.sort((a, b) => parseInt(b.split(' ')[1]) - parseInt(a.split(' ')[1]));
    // ★ SAY WHAT THE PERCENTAGES ARE OF. There are two percentage figures on this panel —
    // this one and the block ERROR RATE — and a bare "0A 40%" gives no clue which kind it is.
    // Stating the denominator makes the row explain itself: 40% OF 504 GROUPS were type 0A
    // (Stuart, 2026-07-27).
    $('rxGroups').textContent = parts.length
      ? `of ${tot} groups: ${parts.join('  ')}`
      : dash;
    // ★ Rate from SUCCESSIVE DELTAS, not total-over-elapsed. gtot accumulates from when the
    // DECODER started; the panel opens later, so dividing one by the other reported 113/s
    // against a theoretical maximum of 11.4 (Stuart, 2026-07-26). ★ Two clocks with
    // different origins is not a rate.
    $('rxRate').textContent = grpRate > 0
      ? `${grpRate.toFixed(1)}/s of 11.4 · ${tot} total`
      : `${tot} total`;
  }

  // ── ALTERNATIVE FREQUENCIES ──────────────────────────────────────────────────
  // ★★ THESE TWO FIELDS WERE DEAD. The markup, the labels and the tooltips have been here
  // all along and NOTHING EVER WROTE TO THEM, so they showed a permanent dash — including
  // the tooltip's promise that you can tap one to tune (Stuart: "i did wonder why i didnt
  // see them populating", 2026-07-27). The data was on the wire the whole time.
  // ★ A field that is always empty is indistinguishable from a station that never sends the
  // thing. That is the real cost: it quietly libels the transmitter.
  const af = rdsExt?.af ?? [];
  const afSeen = rdsExt?.afseen ?? 0;
  // ★ CONFIRMED against GLIMPSED. AF lists arrive spread over many group 0As and are only
  // accepted after repetition, so a score below 100% means entries are arriving damaged —
  // which is a useful signal-quality reading in its own right, not bookkeeping.
  $('rxAfScore').textContent = afSeen > 0
    ? `${af.length}/${afSeen} · ${Math.round((af.length / afSeen) * 100)}%`
    : (rdsExt?.gtot ?? 0) > 0 ? 'none announced' : dash;

  const afEl = $('rxAf');
  // ★★★ THE LIST WITH A TICK EACH, as the FM-DX Webserver shows it (Stuart, 2026-08-15). A bare
  //     "3 of 7" says entries are arriving damaged but not WHICH frequencies — and on a noisy
  //     station the unconfirmed ones are usually PHANTOMS manufactured by block errors rather than
  //     real alternatives. H F M, a Market Harborough community station running 22-27% block
  //     errors, was listing seven AFs across the band; a DXer needs to see which of those to
  //     believe. Confirmed entries are ticked and full-strength, unconfirmed are dimmed.
  // ★ Every entry stays TUNEABLE, confirmed or not: an unconfirmed AF is exactly the one you want
  //   to go and check by ear.
  const afAll = rdsExt?.afAll ?? [];
  if (!af.length && !afAll.length) {
    afEl.textContent = (rdsExt?.gtot ?? 0) > 0 ? 'none announced' : dash;
  } else if (afAll.length) {
    const seenSet = new Map<number, boolean>();
    for (const [khz, ok] of afAll) seenSet.set(khz, (seenSet.get(khz) ? true : false) || !!ok);
    const list = [...seenSet.entries()].sort((a, b) => a[0] - b[0]);
    afEl.innerHTML = list.map(([khz, ok]) =>
      `<a href="#" class="afLink${ok ? '' : ' afUnconf'}" data-khz="${khz}" title="${
        ok ? 'Confirmed — seen enough times to be believed'
           : 'Seen but NOT confirmed. On a noisy signal this is often a phantom created by block errors.'
      }">${(khz / 1000).toFixed(1)}${ok ? ' \u2713' : ''}</a>`).join('  ');
  } else {
    // Ascending, and de-duplicated: the same AF is re-announced constantly.
    const list = [...new Set(af)].sort((a, b) => a - b);
    afEl.innerHTML = list
      .map(khz => `<a href="#" class="afLink" data-khz="${khz}">${(khz / 1000).toFixed(1)}</a>`)
      .join('  ');
  }
  {
    for (const a of Array.from(afEl.querySelectorAll<HTMLAnchorElement>('.afLink'))) {
      a.onclick = (e) => {
        e.preventDefault();
        const khz = Number(a.dataset.khz);
        if (!spec || !khz) return;
        // Same tune path as a bookmark, and WFM explicitly: every AF is a broadcast FM
        // frequency by definition, so inheriting the current mode would be wrong.
        spec.tune(clampTune(khz * 1000), 'wfm' as SDRMode, { recenter: true, retarget: true });
        setMode('wfm' as SDRMode, false);
        renderFreq();
      };
    }
  }
  lockRdsRowHeights();
}

/** Pixels per unit, chosen so the mean lobe distance lands at a comfortable fraction of the
 *  box. Falls back to a sane constant when there is nothing to measure. */
function constellationScale(xy: number[], box: number): number {
  let n = 0, sum = 0;
  for (let i = 0; i + 1 < xy.length; i += 2) {
    const r = Math.hypot(xy[i], xy[i + 1]);
    if (r < 1) continue;
    n++; sum += r;
  }
  if (!n) return (box / 2) / 110;
  const mean = sum / n;
  return (box * 0.30) / Math.max(1, mean);
}

/** Rotation that lays the two BPSK lobes on the horizontal. BPSK has 180-degree ambiguity,
 *  so angles are DOUBLED (folding both lobes onto one), magnitude-weighted so the strong
 *  symbols that define the lobes dominate, averaged, then halved. */
function constellationAngle(xy: number[]): number {
  let sx = 0, sy = 0;
  for (let i = 0; i + 1 < xy.length; i += 2) {
    const x = xy[i], y = xy[i + 1];
    const r2 = x * x + y * y;
    if (r2 < 1) continue;
    const a2 = 2 * Math.atan2(y, x);
    sx += r2 * Math.cos(a2);
    sy += r2 * Math.sin(a2);
  }
  return (sx || sy) ? -0.5 * Math.atan2(sy, sx) : 0;
}

/** ★ A PLAIN-ENGLISH VERDICT from the constellation, because the plot assumes you already
 *  know how to read it. Measures how tightly the points cluster around the two lobes
 *  against how far they scatter — error vector magnitude, in effect. The lobes lie on the
 *  horizontal after de-rotation, so |x| is the wanted signal and y is pure error. */
function constellationVerdict(xy: number[]): { text: string; cls: string } {
  // ★★ DE-ROTATE FIRST. The verdict was computed on the RAW points while only the DRAWING
  // was de-rotated, so the maths saw the diagonal lobes and counted the entire carrier
  // phase offset as error — a visibly clean constellation reported "299% EVM" (Stuart,
  // 2026-07-26). ★ Two consumers of one transform is exactly where this kind of bug lives:
  // share the transform, do not repeat it.
  const rot = constellationAngle(xy);
  const cr = Math.cos(rot), sr = Math.sin(rot);
  let n = 0, sumAbsX = 0, sumY2 = 0, sumXErr2 = 0;
  const rx: number[] = [], ry: number[] = [];
  for (let i = 0; i + 1 < xy.length; i += 2) {
    const r2 = xy[i] * xy[i] + xy[i + 1] * xy[i + 1];
    if (r2 < 1) continue;
    const x = xy[i] * cr - xy[i + 1] * sr;
    const y = xy[i] * sr + xy[i + 1] * cr;
    rx.push(x); ry.push(y);
    n++; sumAbsX += Math.abs(x); sumY2 += y * y;
  }
  if (n < 8) return { text: 'RDS no lock', cls: 'bad' };
  const meanAbsX = sumAbsX / n;
  for (let i = 0; i < rx.length; i++) {
    const dx = Math.abs(rx[i]) - meanAbsX;
    sumXErr2 += dx * dx;
  }
  // Error energy is the scatter off the two ideal points; signal energy is the lobe offset.
  const err = Math.sqrt((sumY2 + sumXErr2) / n);
  if (meanAbsX < 1) return { text: 'RDS no lock', cls: 'bad' };
  const evm = (err / meanAbsX) * 100;
  // ★ EVM assumes two lobes after de-rotation. A ROTATING constellation defeats that — the
  // points are ordered, not scattered — so it reports a huge figure for a signal that is
  // decoding flawlessly. Say what it actually is instead of libelling it as noise.
  if (rdsExt && (rdsExt.phaseCoh ?? 0) < 0.35 && rdsBer >= 0 && rdsBer < 20)
    return { text: 'rotating — unlocked encoder', cls: 'ok' };
  // ★ "SCATTER", not "EVM". Error Vector Magnitude is the correct term and what an engineer
  // expects — but it means nothing to someone new to this, and the whole panel is written to
  // explain itself rather than assume. The proper name lives in the tooltip, so a DXer
  // comparing against other equipment can still find it (Stuart, 2026-07-27).
  if (evm < 45)  return { text: `clean · ${evm.toFixed(0)}% scatter`, cls: 'good' };
  if (evm < 80)  return { text: `usable · ${evm.toFixed(0)}% scatter`, cls: 'ok' };
  return { text: `noisy · ${evm.toFixed(0)}% scatter`, cls: 'bad' };
}

/** ★ The symbol trace — the "two lines" read. Symbol value against time: two clean bands
 *  with a clear gap means every bit is being decided with margin; a filled gap means bits
 *  are landing near the threshold and the block errors follow. */
function drawEye() {
  const c = $<HTMLCanvasElement>('rdsEye');
  const g = c.getContext('2d');
  if (!g) return;
  const W = c.width, H = c.height, mid = H / 2;
  g.fillStyle = '#000';
  g.fillRect(0, 0, W, H);
  // The decision threshold — the line a symbol must not stray across.
  g.strokeStyle = 'rgba(255,160,60,0.35)';
  g.beginPath(); g.moveTo(0, mid); g.lineTo(W, mid); g.stroke();
  const xy = rdsExt?.xy ?? [];
  if (!xy.length) return;
  const rot = constellationAngle(xy);
  const cr = Math.cos(rot), sr = Math.sin(rot);
  const n = xy.length / 2;
  const k = constellationScale(xy, H) * 0.9;   // same scale, a touch of headroom
  g.fillStyle = 'rgba(120,255,140,0.85)';
  for (let i = 0; i < n; i++) {
    const x = xy[i * 2] * cr - xy[i * 2 + 1] * sr;   // the wanted component
    const px = (i / (n - 1)) * (W - 2) + 1;
    const py = mid - x * k;
    g.fillRect(px, py, 1.5, 1.5);
  }
}

/** The eye grid's alphabet — MUST match kEyeAlphabet in local_sdr_shim.cpp exactly. An offset
 *  encoding was tried first and shipped a '"' and a '\\' inside a JSON string, which killed the
 *  whole rdsx message; an explicit alphabet makes "is the quote in it" answerable by looking. */
const EYE_ALPHABET = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+-';

/** ★★ THE COMPOSITE EYE — the MPX in TIME, the view the pira.cz oscillograms show.
 *
 *  ★★★ THE TRIGGER IS THE PILOT PLL, not an edge detector. A scope has to find something to
 *      trigger on and its trigger jitters; we already track the 19 kHz pilot coherently, so
 *      every sweep is aligned by construction and the picture is sharper than the instrument
 *      the idea came from. Two pilot cycles wide, so the 57 kHz RDS braids three times across
 *      each of them.
 *
 *  ★ WHAT IT ADDS over the spectrum and the constellation beside it: composite PEAK behaviour.
 *  Overmodulation and clipping flatten the tops here and are invisible in both of the others.
 *
 *  The grid arrives already accumulated with persistence, one printable character per cell.
 */
function drawMpxEye() {
  /* ★★★ THREE BOXES, ONE PER COMPONENT — see the markup. Each band is decoded from its own grid,
   *   drawn alone into its own canvas at device resolution with smoothing off (the crisp look),
   *   and labelled with its name and its measured deviation. Nothing is composited, so nothing
   *   can hide anything: the pilot is always a full clean wave, the stereo a braid that fills
   *   its box when loud, the RDS a small eye that reads by texture. */
  const ew = rdsExt?.eyeW ?? 0, eh = rdsExt?.eyeH ?? 0;
  const vd = $('rdsEyeVerdict');
  const amp = rdsExt?.eyeAmp ?? [0, 0, 0];
  /* ★★★ COLOUR IS THE VERDICT NOW, not the identity — the boxes are separate and labelled, so
   *   the hue is free to say good / average / bad the way the panel's text does (Stuart,
   *   2026-09-14: "colour code them for good average bad like the text"). The SAME thresholds
   *   and the SAME three colours as the readouts, so the trace and its number cannot disagree:
   *   pilot green inside 6.0–7.5 kHz and locked, amber otherwise; RDS green 1.5–5.8, amber weak,
   *   red over spec or absent; stereo has no "bad" — mono is legitimate — so it is judged by the
   *   MPX S/N alone: green at 28 dB and above, amber below, red under the meter's own gate. */
  const GOOD = [125, 255, 154], WARN = [255, 212, 121], BAD = [255, 138, 125];
  const pdev = rdsExt?.pilotDev ?? 0, rdev = rdsExt?.rdsDev ?? 0, snr = rdsExt?.mpxSnr ?? 0;
  const plk = rdsExt?.pilotLock;
  const pilotCol  = (plk === false) ? WARN : (pdev >= 6.0 && pdev <= 7.5) ? GOOD : WARN;
  const rdsCol    = (rdev <= 0.2 || rdev > 5.8) ? BAD : rdev < 1.5 ? WARN : GOOD;
  const stereoCol = snr >= 28 ? GOOD : snr >= 10 ? WARN : BAD;
  const bands: Array<{ id: string; name: string; g: string; r: number; gr: number; b: number; khz: number }> = [
    /* ★ PILOT and RDS quote the panel's own coherent measurements (pilotDev, rdsDev), not the
     *  eye's band-filter estimate: the eye read the pilot at 4.4 kHz beside a PILOT DEV of 6.7
     *  (2026-09-14), and one panel must not carry two answers to one question. Only the stereo
     *  box has no other source, so it keeps the eye's figure. */
    { id: 'rdsEyeMpx',  name: 'PILOT',  g: rdsExt?.eyeP ?? '', r: pilotCol[0],  gr: pilotCol[1],  b: pilotCol[2],  khz: pdev },
    { id: 'rdsEyeMpxS', name: 'STEREO', g: rdsExt?.eyeS ?? '', r: stereoCol[0], gr: stereoCol[1], b: stereoCol[2], khz: amp[1] },
    { id: 'rdsEyeMpxR', name: 'RDS',    g: rdsExt?.eyeR ?? '', r: rdsCol[0],    gr: rdsCol[1],    b: rdsCol[2],    khz: rdev },
  ];
  const decodeEye = (src: string, want: number): Uint8Array | null => {
    if (!src) return null;
    const out = new Uint8Array(want);
    let o = 0;
    for (let i = 0; i < src.length && o < want; i++) {
      const c = src[i];
      if (c === '.') {
        const n = EYE_ALPHABET.indexOf(src[++i]) + 1;
        if (n <= 0) return null;                 // malformed: draw nothing rather than noise
        o += n;
      } else {
        const v = EYE_ALPHABET.indexOf(c);
        if (v < 0) return null;
        out[o++] = v;
      }
    }
    return o >= want ? out : null;
  };
  let haveAny = false;
  for (let bi = 0; bi < bands.length; bi++) {
    const bnd = bands[bi];
    let tmp = eyeTmp[bi];
    if (!tmp || tmp.width !== Math.max(1, ew) || tmp.height !== Math.max(1, eh)) {
      tmp = document.createElement('canvas');
      tmp.width = Math.max(1, ew); tmp.height = Math.max(1, eh);
      eyeTmp[bi] = tmp; eyeTmpCtx[bi] = tmp.getContext('2d');
    }
    const c = document.getElementById(bnd.id) as HTMLCanvasElement | null;
    const g = c?.getContext('2d');
    if (!c || !g) continue;
    // ★ Backing store at device resolution; CSS owns the layout size (see .rdsEyeBox).
    const wantW = Math.max(180, Math.min(768, Math.floor(c.clientWidth  * devicePixelRatio)));
    const wantH = Math.max(44,  Math.min(224, Math.floor(c.clientHeight * devicePixelRatio)));
    if (wantW > 0 && wantH > 0 && (c.width !== wantW || c.height !== wantH)) { c.width = wantW; c.height = wantH; }
    const W = c.width, H = c.height;
    const kScale = W / Math.max(1, c.clientWidth || 180);
    g.fillStyle = '#000';
    g.fillRect(0, 0, W, H);
    const cells = (ew > 0 && eh > 0) ? decodeEye(bnd.g, ew * eh) : null;
    // The zero line, and the boundary between the two pilot cycles — both exact.
    g.strokeStyle = 'rgba(255,160,60,0.30)';
    g.beginPath(); g.moveTo(0, H / 2); g.lineTo(W, H / 2); g.stroke();
    g.strokeStyle = 'rgba(255,160,60,0.18)';
    g.beginPath(); g.moveTo(W / 2, 0); g.lineTo(W / 2, H); g.stroke();
    const tg = eyeTmpCtx[bi];
    if (cells && tg && tmp) {
      haveAny = true;
      g.imageSmoothingEnabled = false;
      const img = tg.createImageData(ew, eh);
      const px = img.data;
      for (let i = 0; i < ew * eh; i++) {
        const v = cells[i];
        if (v <= 0) continue;
        // Gamma on the intensity: the faint outliers are the point of a persistence display.
        const a = Math.pow(Math.min(1, v / 48), 0.45);
        const o = i * 4;
        px[o] = bnd.r; px[o + 1] = bnd.gr; px[o + 2] = bnd.b;
        px[o + 3] = Math.min(255, Math.round(255 * (0.06 + 0.94 * a)));
      }
      tg.putImageData(img, 0, 0);
      g.drawImage(tmp, 0, 0, ew, eh, 0, 0, W, H);
    }
    // The label: the band's name in its colour, and what it measures.
    g.font = `${(7 * kScale).toFixed(1)}px ui-monospace, monospace`;
    g.textBaseline = 'top';
    g.fillStyle = `rgba(${bnd.r},${bnd.gr},${bnd.b},0.95)`;
    const txt = bnd.khz > 0.05 ? `${bnd.name}  ${bnd.khz.toFixed(bnd.khz < 10 ? 1 : 0)} kHz` : bnd.name;
    g.fillText(txt, 3 * kScale, 2 * kScale);
  }
  if (!haveAny) { if (vd) vd.textContent = '—'; return; }
  /* ★ THE KEY, IN THE PLOT — three words in their own colours, which is the whole legend. A
   *  separate key would cost a row of the panel and be read once; this is read every time. */
  /* ★★ THE DEVIATION MONITOR — a BAR, because that is what a deviation monitor is. PILOT DEV
   *  and RDS DEV measure their own components; this is the WHOLE composite, audio included,
   *  against the 75 kHz limit — the number a broadcast engineer actually watches, and the one
   *  the eye has been drawing as a flattened top while nothing reported it (TGCFabian's suggestion,
   *  2026-09-13, and Stuart: "is that visual like our new eye?" — it should be).
   * ★ Peak-HELD on the server with a slow decay, because the point of a deviation monitor is
   *   catching the excursion you were not looking at.
   * ★ And it refuses to answer when the S/N cannot support it, like everything else here. */
  {
    const dv = $('rdsMpxDev');
    const fill = document.getElementById('rdsMpxFill');
    const avgM = document.getElementById('rdsMpxAvg');
    const hold = document.getElementById('rdsMpxHold');
    const md = rdsExt?.mpxDev ?? 0;
    const snr = rdsExt?.mpxSnr ?? 0;
    /* ★★★ REFUSE ON UNKNOWN S/N, NOT JUST LOW S/N. The gate read !(snr > 0 && snr < 20), so a
     *   signal with NO S/N figure at all — "no pilot to measure" reports 0 — sailed straight
     *   through it. 105.4 MHz then printed "deviation 158 kHz peak · OVERMODULATED", which is
     *   not a possible FM broadcast figure: it was measuring noise (Stuart, 2026-09-13). The
     *   same mistake as the eye's, one condition further out — I gated on the value being LOW
     *   and forgot the value being ABSENT.
     * ★★ AND A SANITY CEILING. Nothing legitimate exceeds ~100 kHz here, so a figure above that
     *   is evidence the input is noise rather than a station, whatever the S/N says. */
    /* ★★ NO CLIFF AT 100. Treating "over 100" as unusable dropped the bar to EMPTY and then
     *  back to full as the value crossed it, so it flickered 0-to-max at the boundary rather
     *  than simply reading high (Stuart, 2026-09-13). A reading that is too high is information;
     *  an empty bar is not. It is clamped and labelled instead. */
    /* ★★★ GATED ON A GENUINE PILOT LOCK, NOT ON A SIGNAL-TO-NOISE THRESHOLD.
     *   Stuart: "is there any way of discarding the readings on the weaker stations? So only
     *   show it if a genuine pilot lock has been obtained?" — and that is a far better test.
     *   A locked pilot PROVES the composite is being recovered coherently; S/N is a continuous
     *   number that flaps around whatever threshold you choose, which is why this readout kept
     *   flickering in and out at its edge.
     * ★★ LOCK ALONE IS NOT ENOUGH. 97.2 MHz reported "pilot 4.5 kHz · low · LOCKED" at 7 dB MPX
     *   S/N, so the PLL can hold onto something poor. A pilot that is locked AND at a credible
     *   level — near the 6.75 kHz the standard specifies — is evidence the whole composite is
     *   intact, which is what this measurement depends on.
     * ★ The S/N floor stays as a backstop, but the pilot is now the primary condition. */
    /* ▶ PILOT GATE REMOVED — it was too aggressive. Requiring pilot >= 5 kHz rejected BBC R1 at
     *   4.1 kHz "low · locked", which is a perfectly genuine lock, and the readout vanished on
     *   stations worth measuring (Stuart, 2026-09-13). The idea is still right — a lock proves
     *   the composite is recovered — but the LEVEL threshold was the wrong way to qualify it.
     *   Left off entirely for now so the averaging can be judged on its own. */
    /* ★★★ HYSTERESIS, BECAUSE ONE THRESHOLD ON A WANDERING MEASUREMENT IS A FLAP.
     *   A hard gate at 20 dB made the readout appear and vanish on every station sitting near
     *   it — Horizon at 19 dB, NLive at 18, Flex at 24 dipping below — as the S/N wandered a
     *   point either way. Stuart: "sitting at what appears to be a normal deviation but then
     *   bouncing to not measurable" (2026-09-13).
     * ★★ THIS IS THE THIRD TIME THIS FAULT HAS BEEN BUILT IN THIS CODEBASE. CEQ flapped across
     *   a single 6 % multipath threshold and wrecked stereo and RDS; the RSP's RF AGC hunted
     *   because its window was narrower than one LNA step. Both are written up, and I made the
     *   same mistake again. ENTER at 24 dB, LEAVE at 18 — two thresholds that cannot meet.
     * ★ Latched per page rather than per frame, so it survives the gap between rdsx messages. */
    /* ★★ LOW THRESHOLDS, BECAUSE THE GATE NO LONGER CONTROLS VISIBILITY. Once the readout
     *  started DIMMING rather than vanishing, the gate stopped deciding whether you see a
     *  number and started deciding only how much to trust it — so there is little cost in
     *  letting a weak signal through with an "unreliable" tag, and a real cost in withholding a
     *  figure somebody could sanity-check for themselves (Stuart, 2026-09-14: "why have a gate
     *  on it at all? Maybe 10 dB").
     *  ★ Some floor is still needed: at 6 dB MPX S/N the reading was 88 kHz, which is noise. */
    const snrIn = 10, snrOut = 8;
    if (snr >= snrIn) devGateOpen = true;
    else if (snr > 0 && snr < snrOut) devGateOpen = false;
    /* ★★★ THE HOLD KEEPS THE READOUT ALIVE, NOT THE PEAK. This was `md > 0.1` alone, and with
     *  `md` now a TRUE PEAK that decays in ~0.9 s it goes to nothing between peaks — on sparse
     *  programme, or a pause, the whole row would blank while the 6 s hold beside it is still
     *  showing a perfectly good figure. A readout must not disappear (Stuart: "can't have a
     *  readout that disappears"), and this is a new way for it to do so that the slow meter could
     *  not produce. ★ Mirrored from AdvRdsPanel.tsx — same rule, two readers, and this pair has
     *  already drifted once. */
    const usable = (md > 0.1 || (rdsExt?.mpxHold ?? 0) > 0.1) && devGateOpen;
    const overRange = md > 100;
    if (dv) {
      /* ★★★ A READOUT MUST NOT DISAPPEAR. Stuart: "can't have a readout that disappears" — and
       *   he is right: a row that vanishes reads as a broken feature, and it takes the panel's
       *   layout with it. So the NUMBER IS ALWAYS SHOWN; what changes is how much weight it is
       *   given. Below the S/N gate it is dimmed and labelled "low S/N", which says "here is the
       *   figure, do not lean on it" rather than refusing to answer at all. */
      /* ★ The three cells are written separately now — see #rdsMpxGrid. Writing the whole row as
       *  one string is what made it reflow and shift the block under the reader. */
      const avgEl = document.getElementById('rdsMpxAvgV');
      const pkEl  = document.getElementById('rdsMpxPkV');
      const vdEl  = document.getElementById('rdsMpxVerdict');
      if (!usable) {
        /* ★ A READOUT MUST NOT DISAPPEAR, and it must not JUMP either: the cells keep their shape
         *  and show a dash, so the panel is the same size with no signal as with one. */
        if (avgEl) avgEl.textContent = '—';
        if (pkEl)  pkEl.textContent  = md > 0.1 ? `${md.toFixed(0)} kHz` : '—';
        if (vdEl)  vdEl.textContent  = md > 0.1 ? 'low S/N, unreliable' : 'no signal';
        dv.className = 'dim';
      }
      else {
        // 75 kHz is the legal peak. A little over is common on heavily processed stations; well
        // over is a fault worth seeing.
        /* ★★★ THE DIGITS QUOTE THE HOLD, AND THE AVERAGE SITS BESIDE IT. These two lines used to
         *  contradict each other — one said the text quotes the hold, the next said it quotes the
         *  smoothed level — which is a fair record of how long this was argued over. Both were
         *  trying to solve the same problem from one number, and it cannot be solved from one:
         *   · quote the hold alone and every brief excursion reads as the station's steady
         *     deviation;
         *   · quote the fast value alone and the digits are unreadable — Stuart, 2026-09-25:
         *     "if it is bouncing up and down like a yoyo then the number looks like a stopwatch,
         *     how do you read that?"
         *  ★★ With BOTH published (see mpxAvg) there is nothing left to trade: the hold answers
         *  "did it go over", the average answers "where does it normally sit", and neither has to
         *  pretend to be the other. That is what PIRA's analysers show and it is why the verdict
         *  below can safely be judged on the peak again. */
        const pk  = rdsExt?.mpxHold ?? md;
        const avg = rdsExt?.mpxAvg ?? 0;
        /* ★★★ A VERDICT MAY NOT RESOLVE FINER THAN THE MEASUREMENT. This was
         *  `pk > 75 ? 'over the limit' : 'nominal'`, a hard step exactly on the ±75 kHz legal
         *  limit — and Stuart's RTL-vs-RSP A/B on 2026-09-26 put the same transmitter, at the same
         *  instant, at peak 75 on one radio and 80 on the other. The NUMBERS agreed to 7 %; the
         *  WORDS said "nominal" and "over the limit". A listener comparing two receivers learns to
         *  trust neither.
         *  ★★ So the band between them says the same thing on both. The measured inter-radio spread
         *  is what sets its WIDTH — ✗ do not narrow it without a measurement showing two radios
         *  agree more closely than that.
         *  ✗✗✗ BUT IT WAS ON THE WRONG SIDE OF THE LIMIT, AND IT ATE THE ONLY GOOD VERDICT. The
         *      band ran 72–82, straddling 75 — so a station modulating to 74 or 75, which is
         *      EXACTLY what ±75 kHz asks of it, was told it was "close to the limit". Stuart,
         *      2026-09-27: "in the advanced RDS there is no longer a Nominal label … at around
         *      74-75KHz which is the spec it says close to the limit". Every healthy station sits
         *      just under 75 by design, so in practice "nominal" had stopped existing.
         *  ★★ The soft band belongs ABOVE 75, where the ambiguity actually matters: at 78 the reading
         *     could be a compliant 75 on another radio, so hedge. At 74 there is nothing to hedge
         *     about — it is in spec on any radio, and the panel should say so.
         *  ★ ±75 kHz IS THE SPEC, NOT A DANGER LINE. Reaching it is correct behaviour; a broadcaster
         *    who stayed at 60 to be safe would just be quieter than everyone else.
         *  ★ OVERMODULATED stays where it was: above 82 both radios agreed (92/94 on 96.1), so the
         *  strong word is still earned. Same shape as the constellation FAULT boundary below —
         *  a verdict that flips on noise is worse than a coarser one that does not. */
        const verdict = overRange ? 'implausible — not a real FM figure'
                      : pk > 82 ? 'OVERMODULATED'
                      : pk > 75 ? 'close to the limit' : 'nominal';
        /* ★ SAY WHAT WAS REMOVED. The server measures the noise in the reading's own band from a
         *  guard band at 80 kHz and takes it out in quadrature (see mpxDevNoise_ in vibedsp.h);
         *  on a weak station that can be a large correction, and a reader comparing against
         *  another analyser should know it happened. Only worth a word once it reaches 1 kHz. */
        const nz = rdsExt?.mpxNoise ?? 0;
        // ★ Negative = the server found a NEIGHBOUR in the guard band and removed nothing (see
        //   the guardOccupied note in pipeline.cpp). Say so rather than print a collapsed figure.
        const nzTxt = nz >= 1 ? ` · ${nz.toFixed(0)} kHz noise removed`
                    : nz <= -1 ? ' · neighbour in the guard band, noise not removed' : '';
        /* ★ NO "avg 0" AGAINST AN OLDER SERVER. mpxAvg is additive, so a server that predates it
         *  sends nothing and the clause is simply omitted — the readout then says exactly what it
         *  has always said rather than reporting a zero it never measured. */
        if (avgEl) avgEl.textContent = avg >= 1 ? `${avg.toFixed(0)} kHz` : '—';
        if (pkEl)  pkEl.textContent  = `${pk.toFixed(0)} kHz`;
        /* ★ nzTxt already begins with its own separator, so the verdict line reads
         *  "nominal · 1 kHz noise removed" and wraps as one phrase. */
        if (vdEl)  vdEl.textContent  = `${verdict}${nzTxt}`.replace(/^ · /, '');
        dv.className = (overRange || pk > 82) ? 'bad' : pk > 75 ? 'ok' : 'good';
      }
    }
    /* 0..100 kHz across the bar, so the 75 kHz limit sits three quarters along and
     * overmodulation still has somewhere to go.
     * ★★★ THREE QUANTITIES ON ONE BAR: FILL = PEAK, MARK = AVERAGE, TICK = HOLD.
     *
     * ★★★ THE COMMENT THAT USED TO SIT HERE WAS WRONG, AND THAT IS THE WHOLE STORY OF THE BUG.
     *   It said "THE BAR SHOWS THE PEAK HOLD, NOT THE PROGRAMME LEVEL" while the fill was in fact
     *   driven by the smoothed level; the same claim sat in vibedsp.h, where it described a
     *   fast-attack meter the DSP had stopped being. So every audit read the notes, concluded the
     *   meter was already a peak meter, and looked elsewhere — while an average was published as
     *   peak deviation. Two outside testers contradicting each other found it (2026-09-25).
     *   ★ If you change what these three elements draw, change these words in the same edit.
     *
     * ★★ THE OLD OBJECTION IS STILL LIVE AND IS ANSWERED, NOT IGNORED. Stuart, 2026-09-13: "it
     *   looks more like a VU meter responding to the audio more than the signal right now." He was
     *   right, and the answer then was to slow the bar down — which is what lost the peak. The
     *   answer NOW is that the bar keeps moving (a peak meter must) but the NUMBER no longer does:
     *   the digits quote the 6 s hold. Movement lives where it is information, not where it has to
     *   be read.
     *   ▶ If the fill still reads as a VU meter on air, swapping `pct` and `apct` below makes the
     *     fill the steady average and the mark the peak — one line, deliberately left easy. */
    /* ★★ MPX POWER (BS.412). Drawn whatever the deviation gate says: a 60 s mean power is not
     *  thrown by a noisy instant the way a peak is, and the server only sends it once 5 s are in.
     *  Until the minute is full it counts down — "+6.1 dB · settling 36 s" (src/services/mpxPower.ts).
     *  ★ Above 0 dB is over the BS.412 limit, a fact about the STATION, never a receiver fault — so
     *    no warning colour, just the words in the tooltip. */
    {
      const pwEl = document.getElementById('rdsMpxPowV');
      const ps = rdsExt?.mpxPowS ?? 0, pw = rdsExt?.mpxPow ?? 0;
      if (pwEl) {
        if (ps > 0 && Number.isFinite(pw)) {
          const parts = mpxPowerParts(pw, ps);   // ★ shared with the app — src/services/mpxPower.ts
          pwEl.textContent = parts.value;
          const stEl = document.getElementById('rdsMpxPowSettle');
          if (stEl) stEl.textContent = parts.settling;
          pwEl.title = pw > 0 ? `${pw.toFixed(1)} dB over the BS.412 limit of 0 dB` : 'within the BS.412 limit of 0 dB';
        } else {
          pwEl.textContent = '—'; pwEl.title = '';
          const stEl = document.getElementById('rdsMpxPowSettle');
          if (stEl) stEl.textContent = '';
        }
      }
    }
    /* ★ LEFT / RIGHT (2026-10-10) — src/services/lrMeter.ts, shared with the app. Hidden without a measurement. */
    {
      const box = document.getElementById('rdsLR');
      // ★ Sticky once seen, so a weak station's gaps show an empty meter instead of the rows vanishing (lrDisplay).
      if (typeof rdsExt?.lDev === 'number' && rdsExt.lDev >= 0) lrSeen = true;
      const lr = lrDisplay(rdsExt?.lDev, rdsExt?.rDev, lrSeen);
      if (box) {
        box.hidden = !lr;
        if (lr) for (const k of ['l', 'r'] as const) {
          const fill = document.getElementById(k === 'l' ? 'rdsLFill' : 'rdsRFill');
          const val = document.getElementById(k === 'l' ? 'rdsLV' : 'rdsRV');
          if (fill) { fill.style.width = `${lr[k].pct}%`; fill.className = lr[k].tone === 'ok' || lr[k].tone === 'none' ? '' : lr[k].tone; }
          if (val && val.textContent !== lr[k].text) val.textContent = lr[k].text;
          if (val) val.className = `lrVal${lr[k].tone === 'none' ? '' : lr[k].tone === 'ok' ? ' good' : ' ' + lr[k].tone}`;   // ★ green like the deviation figures above
        }
      }
    }
    // ★ The bar is drawn either way — dimmed by the CSS when the reading is not trusted.
    const pct  = Math.max(0, Math.min(100, md));                       // the fast PEAK — the fill
    const apct = Math.max(0, Math.min(100, rdsExt?.mpxAvg ?? 0));      // the steady AVERAGE — the mark
    const hpct = Math.max(0, Math.min(100, rdsExt?.mpxHold ?? 0));     // the maximum it reached
    const bar  = document.getElementById('rdsMpxBar');
    if (bar) bar.classList.toggle('dim', !usable);
    if (fill) fill.style.width = `${pct}%`;
    /* ★ Hidden outright when the server sends no average (an older one) rather than parked at
     *  zero, where it would read as "this station averages nothing". */
    if (avgM) { avgM.style.left = `${apct}%`; avgM.style.opacity = (usable && apct > 0.5) ? '1' : '0'; }
    if (hold) { hold.style.left = `${hpct}%`; hold.style.opacity = usable ? '0.9' : '0'; }
  }

  /* ★★ SAY WHAT YOU ARE LOOKING AT, THEN THE SCALE — not the scale alone.
   *  The plot autoscales, so without a figure it would look identical at every level; but a bare
   *  "±14 kHz" tells you how far the axis goes and nothing about whether that is good, which is
   *  the question anyone actually has (Stuart, 2026-09-13). So: a plain-English reading of what
   *  is up there, then the scale, in the same style as the constellation's verdict below it.
   *  ★ DELIBERATELY NOT PRESENTED AS A CALIBRATED DEVIATION. The 15 kHz high-pass passes 38 kHz
   *    at about 93 % but the 19 kHz pilot at only about 48 %, so this figure UNDER-READS when the
   *    pilot dominates. PILOT DEV and RDS DEV beside it are the accurate numbers; this is the
   *    plot's scale, and the wording says so rather than implying a measurement.
   *  ★ A LOW READING IS NOT A FAULT. Mono speech, or a blend that has pulled the stereo in,
   *    legitimately reads low — so the words say which, and never "weak" or "bad". */
  if (vd) {
    const d = rdsExt?.eyeDev ?? 0;
    /* ★★★ NO PILOT LOCK, NO READING — AND SAY SO. The trigger IS the recovered pilot, so without
     *   a lock the sweeps are not aligned to anything and the picture is a noise field rather
     *   than a triggered trace. Worse, the autoscale then tracks NOISE peaks: 105.4 Capital
     *   (pilot 0.8 kHz, not locked, everything else on the panel reading "cannot measure")
     *   showed ±74 kHz, which the level wording below would have announced as "very strong,
     *   near full deviation" on a station barely present. Exactly backwards, and caught by
     *   Stuart pointing at the one signal where every other readout had already given up.
     * ★★ THE PLOT IS STILL WORTH DRAWING — "nothing coherent here" is a real answer, and the
     *   only one this panel can still give on a signal like that. It just must not be dressed
     *   up as a measurement. */
    /* ★★★ THREE STATES, NOT TWO — and the middle one is the whole point of the plot.
     *   "No lock" as a flat verdict is too absolute: on 105.4 Capital the pilot is PRESENT and
     *   repeatedly ALMOST locking, and the persistence makes that visible as a trace that forms
     *   and collapses. Stuart, watching it: "you can see the signal forming slightly before it
     *   drops again." No single number says that — PILOT DEV 0.8 kHz only says "low" — and for
     *   a DXer "nearly there, flickering" is a completely different situation from "nothing".
     *   The server already draws this distinction in its own log ("[pilot] present but NOT
     *   LOCKED"); the panel should too. */
    const locked = !!rdsExt?.pilotLock;
    const pilotSeen = (rdsExt?.pilotDev ?? 0) > 0.5;
    if (!locked && pilotSeen) {
      vd.textContent = 'pilot present but not locking — forms and collapses';
      vd.className = 'ok';
    } else if (!locked) {
      vd.textContent = 'no pilot — untriggered, so this is noise not a trace';
      vd.className = 'bad';
    } else if ((rdsExt?.mpxSnr ?? 0) > 0 && !devGateOpen) {
      /* ★★★ AT LOW S/N THE SCALE IS MEASURING NOISE, SO THE LEVEL WORDS ARE MEANINGLESS.
       *   97.2 MHz at 7 dB MPX S/N with no RDS lock read "very strong · near full deviation ·
       *   ±60 kHz", and 107.4 at 16 dB read "strong stereo · ±48 kHz" — both mush, both called
       *   STRONG, because the autoscale tracks whatever is biggest and at that S/N that is the
       *   noise. The pilot is LOCKED on both, so the lock gate above does not catch it: this is
       *   the same fault one condition further along (Stuart's band sweep, 2026-09-13).
       * ★★★ THE SAME LATCHED GATE AS THE DEVIATION METER ABOVE (10 dB in, 8 out) — NOT A HARD
       *   20. Two readouts in one box must not contradict each other, and a hard 20 here did
       *   exactly that: TGCFabian's own FelineFM on 87.0 decoded RDS at 12.4 groups/s with an 80 %
       *   AF score, a clean constellation at 14 % scatter and 71 kHz of deviation shown right
       *   underneath, while this line called it "buried in noise". Stuart: "clearly wrong as
       *   FelineFM is his own station and has the cleanest RDS constellation I've seen." A gate
       *   that refuses a signal whose RDS is being decoded perfectly is measuring the wrong
       *   thing. MPX S/N below 20 is common on a strong station — the 19 kHz-and-up region is
       *   quiet by design — so 20 was never the right floor; 10/8 is, and it is already proven
       *   on the meter. (Fourth outing for the one-threshold flap in this codebase.)
       * ★★ SAY WHAT THE PANEL ALREADY SAYS ELSEWHERE. "multipath not measurable at this S/N" and
       *   "signal too weak to equalise" are the house idiom for exactly this, and a readout that
       *   declines to answer is worth far more than one that answers confidently and wrongly. */
      vd.textContent = 'buried in noise — level not measurable';
      vd.className = 'bad';
    } else {
      let what: string;
      // ★ Kept short on purpose: the box reserves space for the LONGEST reading, so a verbose
      //   one costs blank space on every other station. "mono or blended" says the same thing.
      if (d < 3)       what = 'little above the audio — mono or blended';
      else if (d < 10) what = 'pilot dominates · little stereo';
      else if (d < 25) what = 'pilot, stereo and RDS';
      else if (d < 50) what = 'strong stereo';
      else             what = 'very strong · near full deviation';
      /* ★★ AND SAY IF IT IS NOISY, because the level wording alone reads far too healthy.
       *  106.0 GHR: pilot 6.2 kHz LOCKED, scale ±21 kHz — so "pilot, stereo and RDS" — while
       *  throwing 87 % block errors at 22 dB MPX S/N, with the trace only just forming out of
       *  the fuzz. Stuart: "you can see it trying to form." True and misleading together, which
       *  is the worst kind of readout. The sharp-against-fuzzy contrast IS the S/N, so the
       *  verdict should name it rather than leave the plot to be read by eye. */
      // ★ Below the gate is handled above — not a qualifier there, a refusal.
      const snr = rdsExt?.mpxSnr ?? 0;
      const noise = (snr > 0 && snr < 28) ? ' · noisy' : '';
      /* ★ EACH BAND ON ITS OWN SCALE NOW, so "scale ±N" would describe nothing on screen. The
       *  caption says what each component measures instead — the numbers the plot used to
       *  imply by height and now carries by brightness. */
      // Each box carries its own kHz label now, so the caption is the plain-English reading only.
      vd.textContent = d > 0.1 ? `${what}${noise}` : '—';
      vd.className = (snr > 0 && snr < 28) ? 'ok' : '';
    }
  }
}

/** ★ The MPX spectrum — the whole of what the FM demodulator produces, DC to 100 kHz.
 *  Labelled at the three landmarks, because a spectrum of a signal most listeners have never
 *  seen plotted is a puzzle otherwise: L+R audio at the bottom, the 19 kHz PILOT, the L-R
 *  stereo sidebands around 38 kHz, and RDS at 57 kHz. Everything the stereo and RDS decoders
 *  work from, in one picture. */
function drawMpx() {
  const c = $<HTMLCanvasElement>('rdsMpx');
  const g = c.getContext('2d');
  if (!g) return;
  const W = c.width, H = c.height;
  g.fillStyle = '#000';
  g.fillRect(0, 0, W, H);
  const mpx = rdsExt?.mpx ?? [];

  // Landmarks first, so the trace draws over them rather than under.
  const SPAN = 100000;
  const marks: Array<[number, string]> = [[19000, 'PILOT'], [38000, 'L−R'], [57000, 'RDS']];
  g.font = '7px ui-monospace, monospace';
  for (const [hz, label] of marks) {
    const x = (hz / SPAN) * W;
    g.strokeStyle = 'rgba(255,170,60,0.30)';
    g.beginPath(); g.moveTo(x, 10); g.lineTo(x, H); g.stroke();
    g.fillStyle = 'rgba(255,190,110,0.85)';
    g.fillText(label, Math.min(W - 26, x + 2), 8);
  }
  // L+R occupies DC..15 kHz — a band rather than a line, so shade it.
  g.fillStyle = 'rgba(255,170,60,0.07)';
  g.fillRect(0, 10, (15000 / SPAN) * W, H - 10);
  g.fillStyle = 'rgba(255,190,110,0.85)';
  g.fillText('L+R', 2, 8);

  if (!mpx.length) return;
  // Auto-range on what is present: injection levels vary and a fixed scale would either
  // clip a loud station or flatten a quiet one.
  let lo = 999, hi = -999;
  for (const v of mpx) { if (v < lo) lo = v; if (v > hi) hi = v; }
  if (hi - lo < 12) { hi = lo + 12; }
  g.strokeStyle = '#7dff9a';
  g.lineWidth = 1;
  g.beginPath();
  for (let i = 0; i < mpx.length; i++) {
    const x = (i / (mpx.length - 1)) * W;
    const y = H - ((mpx[i] - lo) / (hi - lo)) * (H - 12);
    if (i === 0) g.moveTo(x, y); else g.lineTo(x, y);
  }
  g.stroke();
}

/** The constellation. Two tight clusters = healthy; a diffuse cloud = buried in noise. */
function drawConstellation() {
  const c = $<HTMLCanvasElement>('rdsConst');
  const g = c.getContext('2d');
  if (!g) return;
  const W = c.width, H = c.height, cx = W / 2, cy = H / 2;
  g.clearRect(0, 0, W, H);
  g.fillStyle = '#000';
  g.fillRect(0, 0, W, H);
  // Axes, so the two lobes are read against a centre rather than floating.
  g.strokeStyle = 'rgba(120,200,120,0.22)';
  g.lineWidth = 1;
  g.beginPath();
  g.moveTo(cx, 0); g.lineTo(cx, H); g.moveTo(0, cy); g.lineTo(W, cy);
  g.stroke();
  const xy = rdsExt?.xy ?? [];
  const vEl = $('rdsVerdict');
  const v = constellationVerdict(xy);
  vEl.textContent = v.text;
  vEl.className = v.cls;
  vEl.title = 'How far the received symbols land from where they should — lower is tighter. '
            + 'Known technically as EVM (error vector magnitude).';
  if (!xy.length) return;
  // Points arrive as signed bytes scaled x100; the DSP already normalised by the running
  // RMS, so the SCALE is stable and only the SHAPE changes — which is the part that means
  // something.
  // ★★ DE-ROTATE ONTO THE HORIZONTAL, as every other receiver plots it. Our detector is
  // DIFFERENTIAL — it cancels carrier phase in the arithmetic rather than physically
  // de-rotating the signal — so the constellation arrives tilted by however far our
  // pilot-derived 57 kHz reference sits from the station's actual subcarrier. That tilt is
  // real information (it is the phase error the complex I/Q detection exists to tolerate),
  // but it makes the plot incomparable with SDR++ or a hardware receiver, where a Costas
  // loop has already rotated it flat.
  // BPSK has 180-degree ambiguity, so the angle is estimated by DOUBLING each point's angle
  // — which maps both lobes onto one — averaging, and halving. Magnitude-weighted, so the
  // strong symbols that define the lobes count for more than the noise near the origin.
  const rot = constellationAngle(xy);
  const cr = Math.cos(rot), sr = Math.sin(rot);
  // ★★ SCALE TO THE DATA, never to a constant. A constellation carries its meaning in SHAPE
  // — how tight the lobes are and how far they sit from the centre line — so absolute
  // magnitude is not information, and pinning the scale meant a strong station's points flew
  // clean out of the box and a weak one's huddled invisibly at the origin. Fitting the mean
  // lobe distance to a fixed fraction of the box makes the plot readable at every signal
  // level, which is the whole point of it (Stuart, 2026-07-26).
  const k = constellationScale(xy, W);
  for (let i = 0; i + 1 < xy.length; i += 2) {
    const age = i / xy.length;                    // oldest dimmest
    g.fillStyle = `rgba(120,255,140,${0.25 + 0.6 * age})`;
    const px = cx + (xy[i] * cr - xy[i + 1] * sr) * k;
    const py = cy - (xy[i] * sr + xy[i + 1] * cr) * k;
    // 1px dots at this density: 2px squares merge into blobs and hide the shape.
    g.fillRect(px, py, 1.5, 1.5);
  }
}

// ── what main.ts calls: each reads the page's state fresh, then draws exactly as before ──
const pulled = (f: () => void) => () => { if (!H) return; pull(); f(); };
const renderRdsE = pulled(renderRds), drawConstellationE = pulled(drawConstellation), drawEyeE = pulled(drawEye),
      drawMpxE = pulled(drawMpx), drawMpxEyeE = pulled(drawMpxEye);
export { renderRdsE as renderRds, drawConstellationE as drawConstellation, drawEyeE as drawEye, drawMpxE as drawMpx,
         drawMpxEyeE as drawMpxEye };
