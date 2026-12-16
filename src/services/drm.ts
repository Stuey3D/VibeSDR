/* drm.ts — V12 DRM in the app (docs/v12/DRM.md): the box a listener reads while their mode is DRM. The server does all
 * the receiving (vibe_drm_listener.h) and reports {"type":"drm"} about once per 1.2 s super frame on the spectrum
 * socket; the app only DRAWS it (src/components/DrmPanel.tsx).
 *
 * ★★ ONE RULE, TWO READERS: the web client's DRM box (web/client/src/drm.ts drmRender) is the reference. This is the same
 *    box as data — what it says, in the same order, in the same words — and scripts/test_drm_app.ts runs both on the same
 *    reports and holds the text equal.
 * ★★ READABLE, NOT A DUMP: the station first (its label, its text, language/country/programme), then one plain line of
 *    what the signal is, the SNR as a number, six sync lights in the order a receiver gains them, and the codec — with the
 *    server's own sentence, prominently, when it cannot play it (silence with no reason reads as a broken receiver).
 */

export interface DrmState {
  type: 'drm';
  sync?: boolean; freq?: boolean; frame?: boolean; fac?: boolean; sdc?: boolean; msc?: boolean; locked?: boolean;
  robustness?: string; bwKhz?: number; mscQam?: number; sdcQam?: number; interleave?: string; codeRate?: number;
  snr?: number; mscMer?: number; offsetHz?: number; clockPpm?: number;
  serviceId?: string; label?: string; language?: string; lang3?: string; country?: string; programme?: string;
  text?: string; utc?: string;
  codec?: string; audioMode?: string; audioRate?: number; bitrate?: number; playable?: boolean; why?: string; decoder?: string;
  audioUnits?: number; audioBad?: number; facOk?: number; facBad?: number; dropped?: number;
  // ── ★★ V12 the Signal pane (2026-10-26): new, optional — an older server sends none of these (vibe_drm_report.h) ──
  so?: number; codeRateA?: number; sdcRate?: number; sdcMer?: number; delayMs?: number; dopplerHz?: number;
  sbr?: boolean; ps?: boolean; concealed?: number; underruns?: number; sdcOk?: number; sdcBad?: number; superFrames?: number;
  lockS?: number[]; reacq?: number; lostWhy?: string; lostAtS?: number; blankedPct?: number; iqGaps?: number;
  srch?: { pk: number; fl: number; m: string; n: number; rs: number; why?: string };   // ★★ b104 the search while dark
  /** ★★ V12 (2026-10-29): this listener's zoom can retune the radio — an RTL with the IF filter on Auto, not range-locked
   *  (local_sdr_shim.cpp drmZoomMovesRadio). The SERVER says so; absent from an older server = no note. */
  zoomMovesRadio?: boolean;
  /** ★★ V12 (Stuart 2026-12-03): the station sends parametric stereo out of spec and the server is correcting it —
   *  'recentre' (its PAN pinned at the end of the scale, applied the other way: stereo kept) or 'mono' (any other held
   *  imbalance, folded) — vibe_drm_audiodec.h DrmFaad. Present only while it is. Each listener chooses CORRECTED (the
   *  default) or RAW for their own audio: {"type":"drm_ps","raw":0|1}. */
  psFix?: 'recentre' | 'mono';
  /** ★★ 12-16 (Stuart: "do DRM stations send multiple services … do we have a switcher"): sent only when the signal carries
   *  more than one service (vibe_drm_report.h). `svc` = the short id playing; `services` each as far as it is known yet.
   *  The listener picks a programme with {"type":"drm_svc","i":n} — on a shared dial, the room's (gated like FreeDV's). */
  svc?: number;
  services?: DrmService[];
}
export interface DrmService { i: number; audio: boolean; label?: string; lang?: string; id?: string }

/** ★★ 12-16 THE PROGRAMME KEYS — the audio services, only when there are two or more (one programme: no keys, the box as
 *  before). The web's drmRender and the app's DrmPanel both draw these, word for word. */
export interface DrmProgramme { i: number; name: string; on: boolean; tip: string }
export function drmProgrammes(s: DrmState | null): DrmProgramme[] | undefined {
  if (!s || !s.locked || !Array.isArray(s.services)) return undefined;
  const a = s.services.filter((x) => x.audio);
  if (a.length < 2) return undefined;
  return a.map((x) => ({
    i: x.i, on: x.i === s.svc,
    name: x.label || `Programme ${x.i + 1}`,
    tip: [x.label || `Programme ${x.i + 1}`, x.lang, x.id ? `service ${x.id}` : ''].filter(Boolean).join(' · '),
  }));
}

/** ★★ The note under the audio line while the server corrects an out-of-spec PS station (psFix) — Stuart's words, the web's
 *  drmPsNoteHtml and the app's DrmPanel both from here; the RAW / CORRECTED keys follow it. "blended to mono" only while
 *  the fallback runs. */
export const DRM_PS_NOTE = 'Station broadcasting stereo out of spec — re-centred. Listen to unmodified audio';
export const DRM_PS_NOTE_MONO = 'Station broadcasting stereo out of spec — blended to mono. Listen to unmodified audio';
export function drmPsNote(s: DrmState | null): string | undefined {
  if (!s || !s.playable) return undefined;
  return s.psFix === 'recentre' ? DRM_PS_NOTE : s.psFix === 'mono' ? DRM_PS_NOTE_MONO : undefined;
}

/** ★★ The one case where a zoom can still knock DRM off its lock — the web's DRM_ZOOM_NOTE, word for word (the test holds
 *  them equal). Shown only on the server's word (`zoomMovesRadio`), never guessed from the radio type. */
export const DRM_ZOOM_NOTE = 'Zooming here can retune the radio (IF filter on Auto) — DRM resyncs for a few seconds after a big zoom.';

/** The report off the wire, checked field by field (the server's, but every client checks what it shows). null = not one. */
export function drmSanitise(m: any): DrmState | null {
  if (!m || typeof m !== 'object') return null;
  const b = (v: unknown) => (v === true ? true : undefined);
  const n = (v: unknown) => (typeof v === 'number' && Number.isFinite(v) ? v : undefined);
  const s = (v: unknown, cap: number) => (typeof v === 'string' && v ? v.replace(/[\u0000-\u001f\u007f]/g, ' ').slice(0, cap) : undefined);
  const out: DrmState = {
    type: 'drm',
    sync: b(m.sync), freq: b(m.freq), frame: b(m.frame), fac: b(m.fac), sdc: b(m.sdc), msc: b(m.msc), locked: b(m.locked),
    robustness: s(m.robustness, 4), bwKhz: n(m.bwKhz), mscQam: n(m.mscQam), sdcQam: n(m.sdcQam), interleave: s(m.interleave, 12),
    codeRate: n(m.codeRate), snr: n(m.snr), mscMer: n(m.mscMer), offsetHz: n(m.offsetHz), clockPpm: n(m.clockPpm),
    serviceId: s(m.serviceId, 8), label: s(m.label, 64), language: s(m.language, 40), lang3: s(m.lang3, 3),
    country: s(m.country, 2), programme: s(m.programme, 40), text: s(m.text, 400), utc: s(m.utc, 24),
    codec: s(m.codec, 24), audioMode: s(m.audioMode, 24), audioRate: n(m.audioRate), bitrate: n(m.bitrate),
    playable: b(m.playable), why: s(m.why, 300), decoder: s(m.decoder, 24),
    audioUnits: n(m.audioUnits), audioBad: n(m.audioBad), facOk: n(m.facOk), facBad: n(m.facBad), dropped: n(m.dropped),
    so: n(m.so), codeRateA: n(m.codeRateA), sdcRate: n(m.sdcRate), sdcMer: n(m.sdcMer), delayMs: n(m.delayMs), dopplerHz: n(m.dopplerHz),
    sbr: typeof m.sbr === 'boolean' ? m.sbr : undefined, ps: typeof m.ps === 'boolean' ? m.ps : undefined,
    concealed: n(m.concealed), underruns: n(m.underruns), sdcOk: n(m.sdcOk), sdcBad: n(m.sdcBad), superFrames: n(m.superFrames),
    lockS: Array.isArray(m.lockS) && m.lockS.length === 6 && m.lockS.every((x: unknown) => typeof x === 'number' && Number.isFinite(x))
      ? (m.lockS as number[]).slice() : undefined,
    srch: m.srch && typeof m.srch === 'object' && [m.srch.pk, m.srch.fl, m.srch.n, m.srch.rs].every((x: unknown) => typeof x === 'number' && Number.isFinite(x))
      ? { pk: m.srch.pk, fl: m.srch.fl, m: s(m.srch.m, 1) ?? '-', n: m.srch.n, rs: m.srch.rs, why: s(m.srch.why, 8) } : undefined,
    reacq: n(m.reacq), lostWhy: s(m.lostWhy, 12), lostAtS: n(m.lostAtS), blankedPct: n(m.blankedPct), iqGaps: n(m.iqGaps),
    zoomMovesRadio: b(m.zoomMovesRadio), psFix: m.psFix === 'recentre' || m.psFix === 'mono' ? m.psFix : undefined,
    svc: typeof m.svc === 'number' && Number.isInteger(m.svc) && m.svc >= 0 && m.svc < 4 ? m.svc : undefined,
    services: Array.isArray(m.services)
      ? (m.services as any[]).slice(0, 4).filter((x) => x && typeof x === 'object' && Number.isInteger(x.i) && x.i >= 0 && x.i < 4)
          .map((x): DrmService => {
            const o: DrmService = { i: x.i, audio: x.audio === true };
            const l = s(x.label, 64); if (l) o.label = l;
            const g = s(x.lang, 40); if (g) o.lang = g;
            const d = s(x.id, 8); if (d) o.id = d;
            return o;
          })
      : undefined,
  };
  for (const k of Object.keys(out) as Array<keyof DrmState>) if (out[k] === undefined) delete out[k];
  return out;
}

/** ISO 3166 alpha-2 → a regional-indicator flag ("ro" → 🇷🇴). */
export function drmFlag(cc?: string): string {
  if (!cc || !/^[a-z]{2}$/i.test(cc)) return '';
  const u = cc.toUpperCase();
  return String.fromCodePoint(0x1f1e6 + u.charCodeAt(0) - 65, 0x1f1e6 + u.charCodeAt(1) - 65);
}

/** The lights, in the order a receiver gains them — the web's LIGHTS. */
export const DRM_LIGHTS: ReadonlyArray<[keyof DrmState, string, string]> = [
  ['sync', 'Time', 'Symbol timing and robustness mode found (guard-interval correlation)'],
  ['freq', 'Freq', 'Carrier frequency found (the three reference tones)'],
  ['frame', 'Frame', 'Transmission frame found (the time and gain references)'],
  ['fac', 'FAC', 'Fast Access Channel decoded (CRC good) — the signal\'s parameters'],
  ['sdc', 'SDC', 'Service Description Channel decoded (CRC good) — label, codec, multiplex'],
  ['msc', 'MSC', 'Main Service Channel decoded — the programme itself'],
];

export type SnrQ = 'good' | 'fair' | 'poor';
export interface DrmView {
  /** Nothing locked yet: the lights (when timing is found) and this line only. */
  wait?: string;
  lights: Array<{ name: string; on: boolean; tip: string }> | null;
  label?: string; sid?: string; meta?: string; text?: string;
  sig?: { snr: string; q: SnrQ; line: string };
  codec?: { playable: boolean; line: string; via: string };
  why?: string;
  small?: string;
  /** ★ DRM_ZOOM_NOTE, when the server says a zoom can retune the radio — last, under everything (the web's .drmNote). */
  note?: string;
  /** ★★ drmPsNote while the server corrects an out-of-spec PS station (psFix) and the audio plays — under the audio line. */
  psNote?: string;
  /** ★★ 12-16 the programme keys (drmProgrammes) — under the station's meta line, two or more audio services only. */
  programmes?: DrmProgramme[];
}

/** ★ The box for `s` — the web's drmRender, as data, word for word. */
export function drmView(s: DrmState | null): DrmView {
  if (!s) return { wait: 'Searching for a DRM signal…', lights: null };
  const lights = DRM_LIGHTS.map(([k, name, tip]) => ({ name, on: !!s[k], tip }));
  const note = s.zoomMovesRadio === true ? { note: DRM_ZOOM_NOTE } : {};
  if (!s.sync) return { lights, wait: 'Searching for a DRM signal on this frequency…', ...note };
  const v: DrmView = { lights, ...note };
  v.label = s.label || (s.locked ? 'DRM station' : 'Locking…');
  if (s.serviceId) v.sid = s.serviceId;
  const meta = [s.programme, s.language || (s.lang3 ? s.lang3.toUpperCase() : ''), s.country ? `${drmFlag(s.country)} ${s.country.toUpperCase()}` : '']
    .filter(Boolean).map((x) => String(x)).join(' · ');
  if (meta) v.meta = meta;
  if (s.text) v.text = s.text;
  { const p = drmProgrammes(s); if (p) v.programmes = p; }
  if (s.locked) {
    const sig = [`Robustness ${s.robustness || '?'}`, s.bwKhz ? `${s.bwKhz} kHz` : '', s.mscQam ? `${s.mscQam}-QAM` : '',
                 s.codeRate ? `rate ${s.codeRate.toFixed(2)}` : '', s.interleave ? `${s.interleave} interleave` : '']
      .filter(Boolean).join(' · ');
    const snr = typeof s.snr === 'number' ? s.snr : NaN;
    const q: SnrQ = snr >= 15 ? 'good' : snr >= 9 ? 'fair' : 'poor';
    v.sig = { snr: `SNR ${isFinite(snr) ? snr.toFixed(1) : '—'} dB`, q, line: sig };
    if (s.codec) {
      const rate = s.audioRate ? `${(s.audioRate / 1000).toString()} kHz` : '';
      const br = s.bitrate ? `${(s.bitrate / 1000).toFixed(1)} kbit/s` : '';
      v.codec = { playable: !!s.playable, line: [s.codec, s.audioMode || '', rate, br].filter(Boolean).join(' · '),
                  via: s.decoder ? `via ${s.decoder}` : '' };
    }
    { const n = drmPsNote(s); if (n) v.psNote = n; }
    if (!s.playable && s.why) v.why = s.why;
    const small = [typeof s.offsetHz === 'number' ? `offset ${s.offsetHz >= 0 ? '+' : ''}${s.offsetHz.toFixed(1)} Hz` : '',
                   s.utc ? `station clock ${s.utc} UTC` : '',
                   typeof s.facOk === 'number' ? `FAC ${s.facOk}/${(s.facOk || 0) + (s.facBad || 0)}` : ''].filter(Boolean).join(' · ');
    if (small) v.small = small;
  } else {
    v.wait = 'A DRM signal is here — reading its parameters…';
  }
  return v;
}

/** The box's text, in reading order — what VoiceOver says and what the test compares with the web's rendered text. */
export function drmViewText(v: DrmView): string[] {
  const out: string[] = [];
  if (v.label) out.push(v.label + (v.sid ? ` ${v.sid}` : ''));
  if (v.meta) out.push(v.meta);
  if (v.programmes) out.push(v.programmes.map((p) => p.name).join(''));
  if (v.text) out.push(v.text);
  if (v.lights) out.push(v.lights.map((l) => l.name).join(''));
  if (v.sig) out.push(`${v.sig.snr}${v.sig.line}`);
  if (v.codec) out.push(`Audio ${v.codec.line}${v.codec.via ? ` ${v.codec.via}` : ''}`);
  if (v.psNote) out.push(v.psNote);
  if (v.why) out.push(v.why);
  if (v.small) out.push(v.small);
  if (v.wait) out.push(v.wait);
  if (v.note) out.push(v.note);
  return out;
}

/** The SNR's colour by quality (the web's .drmSnr.good/.fair/.poor) and a light's when on. */
export const DRM_SNR_COLOURS: Record<SnrQ, string> = { good: '#5BE36B', fair: '#E8C547', poor: '#FF4B4B' };
export const DRM_LIGHT_OFF = '#FF4B4B';   // ★ the Audio light when the server cannot play the codec (the web's .drmLight.off)
export const DRM_LIGHT_ON = '#5BE36B';

/** ★ Does this server offer DRM — its vibeserver.json `modes` lists "drm" (an older server has no such mode: no key). */
export function drmOffered(modes: readonly string[] | undefined): boolean {
  return !!modes && modes.includes('drm');
}

// ── ★★★ V12 THE SIGNAL PANE (Stuart, 2026-10-26: "yes that is what we want") ─────────────────────────────────────────
// DAB+'s advanced pane for DRM: the same layout (amber label, white value, grouped under small headings), the same traffic
// lights where a value has a nominal range, and a plain-English tooltip on every row. The compact box above stays the
// default; this is its second view, reached by the SIGNAL key in the box's header (DrmPanel).
// ★★ ONE RULE, TWO READERS: this is the web client's drmSignalRows (web/client/src/drm.ts) — the same rows, words, tones
//    and tooltips — and scripts/test_drm_app.ts holds the two equal on the same reports.
// ★ A row an older server cannot fill is not drawn at all (no dead rows): the pane's new rows need its `reacq` counter.

export type DrmTone = 'ok' | 'warn' | 'bad';
export type DrmSigRow = { h: string } | { k: string; v: string; tone?: DrmTone; tip: string };

/** Each robustness mode's guard interval, ms (Tg at 24 kHz: 64, 128, 128, 176 samples — ES 201 980 table 82). */
const DRM_GUARD_MS: Record<string, number> = { A: 2.67, B: 5.33, C: 5.33, D: 7.33 };
const DRM_MODE_FOR: Record<string, string> = {
  A: 'ground wave and near sky wave', B: 'sky wave — the usual HF mode', C: 'sky wave, harder conditions', D: 'severe delay and Doppler',
};
/** ★ About this MER (dB) or better decodes cleanly at each QAM size with DRM's usual coding — measured, not theory: RRI's
 *  16-QAM played without a bad frame at an MSC MER of 7–9 dB (the decided-symbol MER reads low on a noisy signal). */
const DRM_MER_NEED: Record<number, number> = { 4: 4, 16: 8, 64: 14 };
const DRM_LOSS: Record<string, string> = { fac: 'the FAC failed 16 frames running', frame: 'frame sync lost', freq: 'the frequency was lost' };

const fmt1 = (x: number) => x.toFixed(1);
/** Errors, not passes ("it's easier to read 5 % errors rather than 95 % pass" — Stuart, for DAB). */
function errRow(k: string, bad: number | undefined, good: number | undefined, tip: string): DrmSigRow {
  const b = bad ?? 0, n = b + (good ?? 0);
  if (!n) return { k, v: '—', tip };
  const r = b / n;
  return { k, v: `${b} bad of ${n} (${(r * 100).toFixed(r && r < 0.1 ? 1 : 0)} %)`, tone: r < 0.02 ? 'ok' : r < 0.1 ? 'warn' : 'bad', tip };
}
function merRow(k: string, mer: number | undefined, qam: number | undefined, tip: string): DrmSigRow {
  if (typeof mer !== 'number' || !mer) return { k, v: '—', tip };
  const need = DRM_MER_NEED[qam ?? 16] ?? 12;
  return { k, v: `${fmt1(mer)} dB`, tone: mer >= need ? 'ok' : mer >= need - 3 ? 'warn' : 'bad', tip };
}

/** ★ The Signal pane for `s`, as rows — the web's drmSignalRender and the app's DrmPanel both draw exactly these. */
export function drmSignalRows(s: DrmState | null): DrmSigRow[] {
  const rows: DrmSigRow[] = [];
  const isNew = !!s && typeof s.reacq === 'number';
  rows.push({ h: 'LOCK' });
  rows.push({ k: 'Lock', v: !s || !s.sync ? 'searching' : s.locked ? 'locked' : 'reading the parameters',
              tone: !s || !s.sync ? 'bad' : s.locked ? 'ok' : 'warn',
              tip: 'Locked = two FACs in a row agree: a DRM signal is certainly here and its parameters are known.' });
  if (isNew && s) {
    const t = s.lockS ?? [];
    DRM_LIGHTS.forEach(([, name, tip], i) => {
      const v = t[i];
      rows.push({ k: `${name} after`, v: typeof v === 'number' && v >= 0 ? `${fmt1(v)} s` : '—', tone: typeof v === 'number' && v >= 0 ? 'ok' : undefined,
                  tip: `${tip}. Seconds of signal from the start of this lock (the last loss, or tuning in).` });
    });
    const n = s.reacq ?? 0;
    rows.push({ k: 'Re-acquisitions', v: `${n}${n && s.lostWhy ? ` · last: ${DRM_LOSS[s.lostWhy] ?? s.lostWhy}` : ''}`,
                tone: !n ? 'ok' : n < 3 ? 'warn' : 'bad',
                tip: 'Times the lock was lost and searched for again since you chose DRM — fades, interference or a break in the signal.' });
  }
  if (!s || !s.locked) {
    /* ★★ b104 THE SEARCH, SHOWN (Stuart 12-13: a strong station "dark for ages … then all the lights at once") — the
     *  timing search's last look, so a long wait says what it is doing: how close the match is to the bar, how often a
     *  pass was thrown away by a later test, and the pulse blanker (which cuts holes in the signal it is matching). */
    const q = s?.srch;
    if (q) {
      const pass = q.pk > 0.15 && q.pk - q.fl > 0.10 && q.pk > 3 * q.fl;
      rows.push({ h: 'SEARCH' });
      rows.push({ k: 'Best match', v: `${q.pk.toFixed(2)} (needs 0.15) · mode ${q.m}`, tone: pass ? 'ok' : q.pk > 0.10 ? 'warn' : 'bad',
                  tip: 'How strongly the signal repeats its own guard interval — the mark of DRM. 0.15 or more, standing well clear of the floor, and the search has found it.' });
      rows.push({ k: 'Floor', v: q.fl.toFixed(2), tip: 'The same measure away from the peak: noise and other stations. The match must stand at least 3 times above it.' });
      rows.push({ k: 'Looks', v: String(q.n), tip: 'Times the search has looked: one every 0.4 s, after the first 0.8 s of signal.' });
      rows.push({ k: 'Found, then lost', v: q.rs ? `${q.rs} · last at the ${q.why === 'freq' ? 'frequency' : q.why === 'frame' ? 'frame' : q.why === 'fac' ? 'FAC' : q.why ?? '?'} test` : '0',
                  tone: q.rs ? 'warn' : 'ok',
                  tip: 'Times the search found the signal but a later test (frequency, frame or FAC) threw it away before the lock.' });
    }
    if (s && typeof s.blankedPct === 'number')
      rows.push({ k: 'Pulse blanker', v: `${s.blankedPct.toFixed(s.blankedPct < 1 ? 2 : 1)} % blanked`, tone: s.blankedPct < 1 ? 'ok' : s.blankedPct < 5 ? 'warn' : 'bad',
                  tip: 'Short bursts the receiver zeroes as clicks before the search. More than a few percent cuts holes in what it is trying to match.' });
    if (s && typeof s.dropped === 'number') rows.push({ k: 'IQ dropped', v: String(s.dropped), tone: s.dropped ? 'warn' : 'ok',
      tip: 'Blocks of radio samples the DRM receiver had to skip because the server fell behind. Should be 0.' });
    return rows;
  }
  const qam = (x?: number) => (x ? `${x}-QAM` : '—');
  const mode = s.robustness || '?';
  const guard = DRM_GUARD_MS[mode];
  rows.push({ h: 'SIGNAL' });
  rows.push({ k: 'Robustness', v: `${mode}${DRM_MODE_FOR[mode] ? ` — ${DRM_MODE_FOR[mode]}` : ''}`,
              tip: 'The transmission mode: how long a guard interval each symbol carries and how dense the pilots are. A, B, C, D are ever more robust against echoes and fading, at the cost of capacity.' });
  rows.push({ k: 'Bandwidth', v: s.bwKhz ? `${s.bwKhz} kHz${typeof s.so === 'number' ? ` (occupancy ${s.so})` : ''}` : '—',
              tip: 'How wide the DRM signal is. DRM on short wave is normally 10 kHz (spectrum occupancy 3).' });
  if (guard) rows.push({ k: 'Guard interval', v: `${guard.toFixed(2)} ms`,
              tip: 'The part of each symbol that soaks up echoes. Echoes arriving within it cause no harm; the delay spread below is measured against it.' });
  rows.push({ k: 'Main channel', v: `${qam(s.mscQam)}${s.codeRate ? ` · rate ${s.codeRate.toFixed(2)}` : ''}${s.codeRateA ? ` (protected part ${s.codeRateA.toFixed(2)})` : ''}`,
              tip: 'The MSC, which carries the programme: its constellation and code rate. Bigger QAM and higher rate = more bits, but it needs a cleaner signal.' });
  rows.push({ k: 'Service channel', v: `${qam(s.sdcQam)}${s.sdcRate ? ` · rate ${s.sdcRate.toFixed(2)}` : ''}`,
              tip: 'The SDC, which carries the station name, codec and multiplex description, once per 1.2 s super frame.' });
  rows.push({ k: 'Interleaving', v: s.interleave === 'long' ? 'long (2 s)' : s.interleave === 'short' ? 'short (0.4 s)' : '—',
              tip: 'How far the programme\'s bits are spread in time. Long interleaving rides out longer fades, but takes 2 s more to start.' });
  rows.push({ h: 'QUALITY' });
  {
    const snr = s.snr;
    rows.push({ k: 'SNR', v: typeof snr === 'number' ? `${fmt1(snr)} dB` : '—', tone: typeof snr !== 'number' ? undefined : snr >= 15 ? 'ok' : snr >= 9 ? 'warn' : 'bad',
                tip: 'Signal-to-noise as the receiver sees it: the modulation error ratio (MER) of the FAC cells, after equalisation.' });
  }
  rows.push(merRow('MSC MER', s.mscMer, s.mscQam, 'Modulation error ratio of the programme\'s cells. With DRM\'s usual coding, about 8 dB decodes 16-QAM cleanly and 14 dB 64-QAM.'));
  if (isNew) rows.push(merRow('SDC MER', s.sdcMer, s.sdcQam, 'Modulation error ratio of the service channel\'s cells.'));
  rows.push({ k: 'Frequency offset', v: typeof s.offsetHz === 'number' ? `${s.offsetHz >= 0 ? '+' : ''}${fmt1(s.offsetHz)} Hz` : '—',
              tip: 'How far the signal sits from the dial. The receiver corrects up to ±1.5 kHz by itself.' });
  rows.push({ k: 'Sample clock', v: typeof s.clockPpm === 'number' ? `${s.clockPpm >= 0 ? '+' : ''}${fmt1(s.clockPpm)} ppm` : '—',
              tip: 'How fast the radio\'s clock runs against the transmitter\'s, in parts per million. The receiver follows it.' });
  if (isNew) {
    const d = s.delayMs;
    rows.push({ k: 'Delay spread', v: typeof d === 'number' && d >= 0 ? `${d.toFixed(2)} ms${guard ? ` of ${guard.toFixed(2)} ms guard` : ''}` : 'measuring…',
                tone: typeof d !== 'number' || d < 0 || !guard ? undefined : d < 0.5 * guard ? 'ok' : d < 0.9 * guard ? 'warn' : 'bad',
                tip: 'How far apart in time the signal\'s echoes (the paths through the ionosphere) arrive: the window holding 95 % of their energy. Within the guard interval they do no harm.' });
    const f = s.dopplerHz;
    rows.push({ k: 'Doppler spread', v: typeof f === 'number' && f >= 0 ? (f < 0.1 ? 'under 0.1 Hz' : `${f.toFixed(2)} Hz`) : 'measuring…',
                tone: typeof f !== 'number' || f < 0 ? undefined : f < 1 ? 'ok' : f < 2 ? 'warn' : 'bad',
                tip: 'How fast the signal fades: the spread of frequencies the moving ionosphere adds. Below 1 Hz is calm; at 2 Hz and above the channel changes faster than the receiver can follow.' });
    if (typeof s.blankedPct === 'number' && s.blankedPct > 0)
      rows.push({ k: 'Pulse blanker', v: `${s.blankedPct.toFixed(s.blankedPct < 1 ? 2 : 1)} % blanked`, tone: s.blankedPct < 1 ? 'ok' : s.blankedPct < 5 ? 'warn' : 'bad',
                  tip: 'Share of the samples zeroed in the last few seconds because a pulse (radar, sparks) stood far above the signal. A few per cent costs little; much more and the signal is drowned.' });
  }
  rows.push({ h: 'ERRORS' });
  rows.push(errRow('FAC', s.facBad, s.facOk, 'Fast Access Channel blocks (one per 400 ms frame) that failed their CRC.'));
  if (isNew) rows.push(errRow('SDC', s.sdcBad, s.sdcOk, 'Service Description Channel blocks (one per 1.2 s super frame) that failed their CRC.'));
  if (typeof s.audioUnits === 'number') rows.push(errRow('Audio frames', s.audioBad, s.audioUnits, 'Audio frames that arrived damaged (their CRC failed) and were not played.'));
  if (typeof s.concealed === 'number') rows.push({ k: 'Concealed', v: String(s.concealed), tone: s.concealed ? 'warn' : 'ok',
    tip: 'Frames the audio decoder could not decode and covered over, so there is no click or gap.' });
  if (isNew && typeof s.iqGaps === 'number') rows.push({ k: 'IQ gaps bridged', v: String(s.iqGaps), tone: 'warn',
    tip: 'Moments the server fell behind and lost a few milliseconds of radio samples before the DRM receiver; each was filled with silence so the lock held.' });
  if (isNew && typeof s.underruns === 'number') rows.push({ k: 'Audio gaps', v: String(s.underruns), tone: s.underruns ? 'warn' : 'ok',
    tip: 'Times the audio ran dry and the server sent silence while waiting for the next super frame.' });
  if (typeof s.dropped === 'number') rows.push({ k: 'IQ dropped', v: String(s.dropped), tone: s.dropped ? 'warn' : 'ok',
    tip: 'Blocks of radio samples the DRM receiver had to skip because the server fell behind. Should be 0.' });
  rows.push({ h: 'AUDIO' });
  rows.push({ k: 'Codec', v: s.codec || '—', tip: 'The audio coding: AAC (DRM\'s own, most stations), HE-AAC (with SBR) or xHE-AAC (the newer, more efficient one).' });
  if (typeof s.sbr === 'boolean') rows.push({ k: 'SBR', v: s.sbr ? 'on' : 'off', tip: 'Spectral band replication: the top of the audio rebuilt from a little side information, so a low bit rate still sounds bright.' });
  if (typeof s.ps === 'boolean') rows.push({ k: 'Parametric stereo', v: s.ps ? 'on' : 'off', tip: 'Stereo sent as mono plus a few bits describing the image — stereo at almost mono\'s bit rate.' });
  rows.push({ k: 'Audio mode', v: s.audioMode || '—', tip: 'Mono or stereo, as the station sends it.' });
  rows.push({ k: 'Sample rate', v: s.audioRate ? `${s.audioRate / 1000} kHz` : '—', tip: 'The codec\'s sampling rate. 12 kHz gives audio up to about 6 kHz (AAC without SBR).' });
  rows.push({ k: 'Bit rate', v: s.bitrate ? `${(s.bitrate / 1000).toFixed(1)} kbit/s` : '—', tip: 'The programme\'s share of the multiplex.' });
  if (s.codec) rows.push({ k: 'Decoder', v: s.playable ? (s.decoder || 'playing') : 'not playable on this server', tone: s.playable ? 'ok' : 'bad',
              tip: s.playable ? 'What decodes the audio on the server.' : (s.why || 'This server has no decoder for this codec.') });
  rows.push({ h: 'STATION' });
  rows.push({ k: 'Label', v: s.label || '—', tip: 'The station\'s name, from the SDC.' });
  rows.push({ k: 'Service id', v: s.serviceId || '—', tip: 'The service\'s 24-bit identifier, from the FAC.' });
  rows.push({ k: 'Programme type', v: s.programme || '—', tip: 'What the station says it is broadcasting.' });
  rows.push({ k: 'Language', v: s.language || (s.lang3 ? s.lang3.toUpperCase() : '—'), tip: 'The programme\'s language.' });
  rows.push({ k: 'Country', v: s.country ? `${drmFlag(s.country)} ${s.country.toUpperCase()}` : '—', tip: 'The station\'s country, from the SDC.' });
  rows.push({ k: 'Station clock', v: s.utc ? `${s.utc} UTC` : '—', tip: 'The time the transmitter sends with its signal.' });
  rows.push({ k: 'Text', v: s.text || '—', tip: 'The station\'s text message.' });
  return rows;
}

// ── ★★★ V12 THE CONSTELLATION (2026-11-12, Stuart: "for DRM is it possible to see the constellation like we do for DAB") ──
// The equalised cells of the last super frame, from the server's {"type":"drm_iq"} (vibe_drm_report.h drmCellsJson), drawn
// at the top of the Signal pane as DAB's is in its own: the programme (MSC), the service channel (SDC) and the fast access
// channel (FAC) in three colours. Tight dots on the grid = a clean signal; a smear = noise, fading or echoes the receiver
// could not undo — the same picture the decoder sees.
// ★★ ASKED FOR, NEVER ASSUMED: the client sends {"type":"drm_scopes","on":1} while the pane is open (and 0 when it closes);
//    the server sends cells only then (and copies none otherwise). An OLDER server never sends drm_iq, so the pane simply
//    has no constellation — no empty box, no dead control (AGENTS.md: the app has no hard-coded settings versus a server).
// ★ ONE RULE, TWO READERS: the web's Signal pane (web/client/src/drm.ts drmDrawConstellation) imports these.

export interface DrmIq {
  /** An ideal unit-power point sits at this radius (the server's Constellation::kScale, 60). */
  scale: number;
  mscQam?: number; sdcQam?: number;
  /** x, y pairs, ±127. A channel the super frame did not decode is absent. */
  msc?: number[]; sdc?: number[]; fac?: number[];
}

/** The budgets the server keeps (drm_receiver.h Constellation): anything longer is not a server's and is cut. */
const DRM_IQ_MAX = { msc: 256 * 2, sdc: 64 * 2, fac: 65 * 2 } as const;

/** A drm_iq off the wire, checked (lengths bounded and even, values integers clipped to ±127). null = not one. */
export function drmIqSanitise(m: any): DrmIq | null {
  if (!m || typeof m !== 'object' || m.type !== 'drm_iq') return null;
  const scale = typeof m.scale === 'number' && Number.isFinite(m.scale) && m.scale > 0 && m.scale < 128 ? m.scale : 60;
  const arr = (v: unknown, max: number): number[] | undefined => {
    if (!Array.isArray(v) || v.length < 2) return undefined;
    const n = Math.min(v.length, max) & ~1;
    const out: number[] = new Array(n);
    for (let i = 0; i < n; i++) { const x = Number(v[i]); out[i] = Number.isFinite(x) ? Math.max(-127, Math.min(127, Math.round(x))) : 0; }
    return out;
  };
  const qam = (v: unknown) => (v === 4 || v === 16 || v === 64 ? v : undefined);
  const out: DrmIq = { scale, mscQam: qam(m.mscQam), sdcQam: qam(m.sdcQam),
                       msc: arr(m.msc, DRM_IQ_MAX.msc), sdc: arr(m.sdc, DRM_IQ_MAX.sdc), fac: arr(m.fac, DRM_IQ_MAX.fac) };
  if (!out.msc && !out.sdc && !out.fac) return null;
  for (const k of Object.keys(out) as Array<keyof DrmIq>) if (out[k] === undefined) delete out[k];
  return out;
}

/** ★ Each channel's colour: the MSC in DAB's constellation yellow (the programme, the cloud a DXer reads first); the SDC
 *  cyan and the FAC magenta — both 4- or 16-QAM, drawn UNDER the MSC so its cloud stays readable. */
export const DRM_IQ_COLOURS = { msc: '#ffe566', sdc: '#5ad1ff', fac: '#ff7ad9' } as const;
/** Draw order: the robust channels first, the programme on top. */
export const DRM_IQ_ORDER = ['fac', 'sdc', 'msc'] as const;

/** The legend under the picture: "MSC 16-QAM · SDC 4-QAM · FAC 4-QAM" (only the channels present). */
export function drmIqLegend(q: DrmIq): Array<{ ch: 'msc' | 'sdc' | 'fac'; text: string; colour: string }> {
  const out: Array<{ ch: 'msc' | 'sdc' | 'fac'; text: string; colour: string }> = [];
  if (q.msc) out.push({ ch: 'msc', text: `MSC${q.mscQam ? ` ${q.mscQam}-QAM` : ''}`, colour: DRM_IQ_COLOURS.msc });
  if (q.sdc) out.push({ ch: 'sdc', text: `SDC${q.sdcQam ? ` ${q.sdcQam}-QAM` : ''}`, colour: DRM_IQ_COLOURS.sdc });
  if (q.fac) out.push({ ch: 'fac', text: 'FAC 4-QAM', colour: DRM_IQ_COLOURS.fac });
  return out;
}

/** The plain words for the picture (the web's title, the app's accessibility hint). */
export const DRM_IQ_TIP = 'The constellation: every dot is one received cell after the receiver has undone the echoes and fading — '
  + 'the programme (MSC) in yellow, the service channel (SDC) in blue, the fast access channel (FAC) in pink. Tight dots '
  + 'on a grid = a clean signal; a smear = noise, fading or echoes the receiver could not undo.';

/** ★ A picture older than this is not shown (a lost lock, a stalled server): DAB's scopes go with their report. */
export const DRM_IQ_STALE_MS = 6000;

/** The grid of ideal points of a `qam` constellation, in the message's units (for the faint markers behind the MSC). */
export function drmQamGrid(qam: number, scale: number): number[] {
  const lv = qam === 64 ? 3 : qam === 16 ? 2 : 1, m = (1 << lv) - 1;
  const a = scale / Math.sqrt(qam === 64 ? 42 : qam === 16 ? 10 : 2);
  const out: number[] = [];
  for (let i = 0; i <= m; i++) for (let q = 0; q <= m; q++) out.push((m - 2 * i) * a, (m - 2 * q) * a);
  return out;
}
