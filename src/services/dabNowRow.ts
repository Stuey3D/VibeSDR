/**
 * dabNowRow.ts — the TUNED station's row in the DAB station list (Stuart, 12-12): what its expanded second line shows and
 * WHEN it opens and closes. ONE copy, shared by the web client (web/client/src/main.ts) and the app (DabPanel.tsx).
 *
 * The tuned row is always larger (bigger logo, bigger name, its RadioText). When PROGRAMME INFO exists it EXPANDS DOWN:
 * a programme image and a second scrolling line of text, under the logo and RadioText.
 *
 * ★★★ SOURCE ORDER — THE MULTIPLEX FIRST, because it works OFFLINE (the R36S, VibeServer portables, a phone in airplane
 *     mode); the internet is only an extra when the device is online:
 *       IMAGE: (a) the on-air SLIDESHOW (MOT SLS)  > (b) the in-band SPI programme's own picture > (c) RadioVIS (internet)
 *       TEXT:  (b) the in-band SPI schedule's "on now"                                          > (c) RadioVIS text
 *     The slideshow carries no text of its own beyond the RadioText the row already shows, so the two fields are chosen
 *     separately: 12B (BBC National) sends a schedule and no slides, Embrace on 7D sends slides and no schedule.
 *     A RadioVIS text that only repeats the RadioText is dropped (Global's VIS text IS its radiotext — the TEF box's rule).
 *
 * ★★ FLAP PROTECTION — data that comes and goes must never make the row open and shut over and over:
 *     • it OPENS only once the info has been there, steadily, for DAB_ROW_OPEN_STEADY_MS (a gap shorter than
 *       DAB_ROW_GAP_TOLERANCE_MS does not restart that count — reports arrive twice a second and one can miss);
 *     • it CLOSES only once the info has been absent for DAB_ROW_ABSENT_COLLAPSE_MS — never at the first gap;
 *     • a new image or text REPLACES the old in place while open (no collapse); a field that goes missing keeps its last
 *       value until the whole row would close;
 *     • a RETUNE resets it: the new station's row starts closed.
 *
 * Pure: no DOM, no React, no timers — `step(now, …)` is called with every report, and the tests drive the clock.
 */

/** Open once programme info has been present this long (ms). Long enough that a single stray report — a slide that is
 *  one frame of an advert, a VIS text sent once at subscribe and then cleared — never opens the row. */
export const DAB_ROW_OPEN_STEADY_MS = 3000;
/** A gap in the info shorter than this (ms) does not restart the steady count, before or after opening. Reports arrive
 *  every ~0.5 s; two or three missed in a row is noise, not absence. */
export const DAB_ROW_GAP_TOLERANCE_MS = 2500;
/** Close only after the info has been absent this long (ms). A schedule between programmes, a slideshow between slides, a
 *  RadioVIS reconnect — all shorter than this. Two minutes, as Stuart asked ("a good while, not at the first gap"). */
export const DAB_ROW_ABSENT_COLLAPSE_MS = 120000;

export type DabProgSource = 'slideshow' | 'guide' | 'radiovis';

/** What the expanded line shows. Either field may be empty, never both. */
export interface DabProgInfo {
  /** The image URL, ready for an <img>/<Image> (already built by the caller from the server's base). '' = none. */
  img: string;
  imgSrc?: DabProgSource;
  /** One line of programme text. '' = none. */
  text: string;
  textSrc?: DabProgSource;
}

/** The raw candidates, as the caller found them in the report. URLs already resolved; texts as sent (cleaned here). */
export interface DabProgCandidates {
  /** (a) The slideshow image URL for the TUNED service (d.slide → /vibeserver/dabslide?…), or ''. */
  slideUrl?: string;
  /** (b) The SPI schedule's programme on now (d.epgNow). */
  guide?: { name?: string; desc?: string; at?: string } | null;
  /** (b) That programme's own picture, resolved to a URL (d.epgNow.img), or ''. */
  guideImgUrl?: string;
  /** (c) RadioVIS / internet SPI, relayed by a VibeServer (d.prog). */
  vis?: { img?: string; text?: string } | null;
  /** The RadioText (DLS) the row already shows — a VIS text equal to it is not repeated. */
  dls?: string;
}

const norm = (t: string | undefined | null) => (t ?? '').replace(/\s+/g, ' ').trim().toLowerCase();
/** One line of text from the air or the internet: control characters out, spaces folded, bounded. Display-safe as TEXT
 *  only — an HTML writer must still escape it (main.ts does; React Native's <Text> needs nothing). */
export function dabProgClean(t: unknown, max = 300): string {
  if (typeof t !== 'string' || !t) return '';
  let s = '';
  for (const ch of t) {
    const c = ch.codePointAt(0) ?? 0;
    if (c < 0x20 || (c >= 0x7f && c <= 0x9f)) { s += ' '; continue; }
    if ((c >= 0x202a && c <= 0x202e) || (c >= 0x2066 && c <= 0x2069) || c === 0x200b || c === 0xfeff) continue;
    s += ch;
  }
  s = s.replace(/\s+/g, ' ').trim();
  return s.length > max ? s.slice(0, max - 1).trimEnd() + '…' : s;
}
/** An image URL fit to hand to an image element: our own server path, or http(s) with nothing that could break out of an
 *  attribute. Anything else is ''. (An HTML writer escapes it as well — belt and braces, as dabLogoTag's note asks.) */
export function dabProgUrl(u: unknown): string {
  if (typeof u !== 'string' || !u || u.length > 1000) return '';
  if (/[\s"'<>`\\\u0000-\u001f\u007f]/.test(u)) return '';
  if (/^https?:\/\//i.test(u) || u.startsWith('/')) return u;
  return '';
}

/** Hosts measured (2026-12-08) to serve the same image over https — the BBC's RadioVIS CDN and Global's slideshow host
 *  (the TEF box's list, lazy/tefRadioVis.ts). 12-12: BBC's DAB VIS sends `SHOW http://cdn.radiovis.api.bbci.co.uk/…`, which an
 *  https page blocks as mixed content and iOS refuses outright (ATS), so those are asked for over https. */
const HTTPS_OK = /(^|\.)(bbci\.co\.uk|bbc\.co\.uk|musicradio\.com)$/i;
export function dabProgHttps(u: string): string {
  const m = /^http:\/\/([^/:?#]+)(.*)$/i.exec(u);
  return m && HTTPS_OK.test(m[1]) ? 'https://' + m[1] + m[2] : u;
}

/** ★ Choose the image and the text, each by the source order above. Null when there is nothing to show. */
export function dabChooseProg(c: DabProgCandidates): DabProgInfo | null {
  let img = '', imgSrc: DabProgSource | undefined;
  const slide = dabProgUrl(c.slideUrl), gImg = dabProgHttps(dabProgUrl(c.guideImgUrl)), vImg = dabProgHttps(dabProgUrl(c.vis?.img));
  if (slide) { img = slide; imgSrc = 'slideshow'; }
  else if (gImg) { img = gImg; imgSrc = 'guide'; }
  else if (vImg) { img = vImg; imgSrc = 'radiovis'; }

  let text = '', textSrc: DabProgSource | undefined;
  const gName = dabProgClean(c.guide?.name, 120), gDesc = dabProgClean(c.guide?.desc, 240);
  if (gName) {
    const at = dabProgClean(c.guide?.at, 8);
    text = `${at ? at + ' · ' : ''}${gName}${gDesc && norm(gDesc) !== norm(gName) ? ' — ' + gDesc : ''}`;
    textSrc = 'guide';
  } else {
    const v = dabProgClean(c.vis?.text);
    if (v && norm(v) !== norm(c.dls)) { text = v; textSrc = 'radiovis'; }
  }
  if (!img && !text) return null;
  return { img, imgSrc, text, textSrc };
}

/** The row's state for one frame. */
export interface DabRowView {
  /** Expanded (the second line is drawn). */
  open: boolean;
  /** What the second line shows while open; null while closed. */
  shown: DabProgInfo | null;
}

/**
 * ★★ The flap-protected state of the tuned row. One instance per list (the list has one tuned row).
 *   step(now, stationKey, info) with every report → what to draw.
 * stationKey identifies the tuned station (e.g. `${eid}|${sid}`); a change of key is a retune and resets everything.
 */
export class DabRowFlap {
  private key = '';
  private open = false;
  private firstSeen = -1;     // start of the current run of presence (-1 = none)
  private lastSeen = -Infinity;   // the last report that had info
  private img = ''; private imgSrc: DabProgSource | undefined; private imgSeen = 0;
  private text = ''; private textSrc: DabProgSource | undefined; private textSeen = 0;

  constructor(private readonly openMs = DAB_ROW_OPEN_STEADY_MS,
              private readonly gapMs = DAB_ROW_GAP_TOLERANCE_MS,
              private readonly closeMs = DAB_ROW_ABSENT_COLLAPSE_MS) {}

  /** Forget everything (leaving DAB, a new multiplex). */
  reset(key = ''): void {
    this.key = key; this.open = false; this.firstSeen = -1; this.lastSeen = -Infinity;
    this.img = ''; this.imgSrc = undefined; this.imgSeen = 0;
    this.text = ''; this.textSrc = undefined; this.textSeen = 0;
  }

  step(now: number, key: string, info: DabProgInfo | null): DabRowView {
    if (key !== this.key) this.reset(key);
    const has = !!info && (!!info.img || !!info.text);
    if (has) {
      // a gap longer than the tolerance ends the run of presence; the steady count starts again
      if (this.firstSeen < 0 || now - this.lastSeen > this.gapMs) this.firstSeen = now;
      this.lastSeen = now;
      if (info!.img) { this.img = info!.img; this.imgSrc = info!.imgSrc; this.imgSeen = now; }
      if (info!.text) { this.text = info!.text; this.textSrc = info!.textSrc; this.textSeen = now; }
      if (!this.open && now - this.firstSeen >= this.openMs) this.open = true;
    }
    if (this.open && now - this.lastSeen >= this.closeMs) {
      this.open = false; this.firstSeen = -1;
      this.img = ''; this.text = ''; this.imgSrc = this.textSrc = undefined;
    }
    // ★ a field absent for the whole close window goes on its own (the other keeps the row open)
    if (this.img && now - this.imgSeen >= this.closeMs) { this.img = ''; this.imgSrc = undefined; }
    if (this.text && now - this.textSeen >= this.closeMs) { this.text = ''; this.textSrc = undefined; }
    if (!this.open) return { open: false, shown: null };
    return { open: true, shown: { img: this.img, imgSrc: this.imgSrc, text: this.text, textSrc: this.textSrc } };
  }
}

/** The small label in front of the second line, saying where it came from — internet data is labelled as such
 *  (the 12-08 rule: "internet art fills in only when none, labelled as from the internet"). */
export function dabProgSourceLabel(s: DabProgSource | undefined): string {
  return s === 'guide' ? 'ON NOW' : s === 'radiovis' ? 'RADIODNS' : s === 'slideshow' ? 'SLIDESHOW' : '';
}
