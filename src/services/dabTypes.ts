// dabTypes.ts — what the server reports about a DAB multiplex, and the one gate every string
// from the air must pass through before it reaches a React tree.
//
// ★★★ THE TYPE IS A COPY OF THE WEB CLIENT'S ON PURPOSE (web/client/src/spectrum.ts, DabState).
//     Same server, same JSON, and Stuart's brief for the app DAB window is "a simple mirror of the
//     Webclient". Two readers of one message: when the server grows a field, BOTH files want it —
//     see AGENTS.md, "ONE RULE, TWO READERS". Keep them in step.
//
// ★★★ AND EVERY FIELD HERE IS MEASURED. Nothing in this interface is inferred from something else;
//     that is the standard the Advanced RDS panel set and the DAB panel keeps. A row we cannot
//     measure says so rather than showing a plausible number.

import { parseDabBlockQ, type DabBlockGrade } from '../utils/dabBlockView.ts';

export interface DabState {
  channel: string; centreHz: number; label: string; eid: number;
  locked: boolean; nullDepthDb: number; offsetHz: number; offsetPpm: number;
  carrierShift: number; prs: number;
  fibOk: number; fibTotal: number; fibRate: number; frames: number;
  sid: number; bitrate: number; protection: string;
  /** ★★ V12 OWN STATION (docs/v12/DAB-OWN-STATION.md): `own.on` = a pick is this listener's own (the server's rule: the
   *  benchmark's N >= the user limit, or the owner's switch); `playing` = every service playing on this radio and how many
   *  listen to each; `mine` = the service THIS listener hears. All from the server — absent on an older one. */
  own?: { on: boolean; n: number; limit: number };
  playing?: { sid: number; n: number }[];
  mine?: number;
  /** ★★★ What this server has HEARD on each Band III block — block name -> ensemble label,
   *  remembered across restarts by the server. The block pickers on the watches are built from it,
   *  and a picker without it is a column of bare numbers. Absent until the server has heard
   *  something; a MEMORY, not a reading, so the live `label` outranks it wherever they differ. */
  blocks?: Record<string, string>;
  /** ★★ V12 how well each block decodes here — the server's grade (utils/dabBlockView.ts parseDabBlockQ): working /
   *  marginal / not working, the MER and FIB rate it was judged on, and when (unix seconds). Absent on an older server. */
  blockQ?: Record<string, DabBlockGrade>;
  services: { sid: number; label: string; codec: string; subch: number; short?: string; pty?: number;
              slides?: boolean; kbps?: number; prot?: string; cuStart?: number; cuSize?: number;
              scids?: number; ecc?: number; dls?: string; dlsAge?: number; logoAir?: boolean; logoSlide?: boolean; ptyDyn?: boolean;
    /** FIG 0/6 + 0/21: the FM stations that are this programme and the other DAB services carrying it. */
    pi?: number[]; fm?: number[]; linkSids?: number[]; linkHard?: boolean; linkActive?: boolean; piImplicit?: boolean }[];
  /** The playing service's codec as DECODED (super frame / Layer II header), not as promised. */
  /** True while the server is still measuring the decoder's real output rate (the start-up glide). */
  aacSettling?: boolean;
  codecDetail?: string; audioRateHz?: number; coreRateHz?: number; sbr?: boolean; ps?: boolean; audioCh?: number;
  /** ★ Is the PLAYING service stereo, from its own audio headers (server vibe_dab_stereo.h): DAB+
   *  core stereo or parametric stereo; Layer II stereo / joint stereo (dual channel and mono are not).
   *  Absent while the service is still being acquired, and from servers before 2026-10-01. */
  stereo?: boolean;
  /** Layer II only: the frame header's mode (0 stereo, 1 joint, 2 dual channel, 3 mono). */
  mp2Mode?: number;
  ecc?: number; cif?: number; mci?: boolean; nsvc?: number;
  /** Transmitter Identification: which transmitters of the SFN the null symbol says we hear. */
  /*  ★ `c` (2026-11-04): 1 = resolved from a SHARED Sub Id (several sites on one comb) by the transmitter
   *    directory; 2 = one of several candidates on a shared Sub Id where no directory covers the ensemble.
   *    Absent = measured on its own. */
  /*  ★★ `o` (2026-11-15): the line's place in the server's list (the order codes were confirmed). `tiiHeld`: the listed
   *    codes NOT on the air now ("signal lost"), at their last reading, until the server expires them (5 min,
   *    vibe_dab_tii.h TiiTrack). Its presence means the server keeps the list: a panel draws it and remembers nothing. */
  tii?: { main: number; sub: number; db: number; site?: string; area?: string; km?: number; lat?: number; lon?: number; ambiguous?: boolean; c?: number; o?: number; erpKw?: number; htM?: number; htRef?: string }[];
  tiiHeld?: { main: number; sub: number; db: number; site?: string; area?: string; km?: number; lat?: number; lon?: number; ambiguous?: boolean; c?: number; o?: number; erpKw?: number; htM?: number; htRef?: string }[];
  /** Signal analysis: MER (dB), raw MSC bit error rate, PRS impulse response (128 x uint8 dB
   *  bins, 4 samples each, 255 = peak), constellation (192 int8 x,y pairs, ideal radius 60). */
  mer?: number; mscBer?: number; irPeak?: number; ir?: number[]; iq?: number[];
  /* ★ The diagnostics the server has sent all along and the client never typed. `rfCentreHz` is
   *  what the RADIO is on, beside `centreHz` which is what was asked for — the one pair that told
   *  the 2026-09-04 bring-up apart from a dead decoder (see vibe_dab_service.h). */
  rfCentreHz?: number; rfRateHz?: number;
  prsRef?: number; prsRatio?: number; erased?: number; reacquires?: number; syncJumps?: number;
  rsFixed?: number; rsLost?: number; sfOk?: number; sfTried?: number; sfFireBad?: number;
  /** DAB+ access units due / failed their CRC — the audio heard (servers from RC17). */
  auIn?: number; auBad?: number; scfConcealed?: number;
  /** ★ The decoder's PCM output counter (cumulative, DAB+ and MP2 alike) — the digital flow. */
  pcmPushed?: number;
  mp2In?: number; mp2Bad?: number; mp2Concealed?: number; mp2NoSync?: number;
  dls?: string; dlsCrcOk?: number; dlsCrcFail?: number;
  /** ★ DL Plus (TS 102 980): the station's own division of the label into artist, title and the
   *  rest — DAB's RT+, keyed by name. `dlpRunning` false means the ITEM has ended (an ad break,
   *  the news) under a label the station has not cleared. */
  dlp?: Record<string, string>; dlpRunning?: boolean;
  /** ★ Announcements (FIG 0/18 and 0/19). `announce` is what is ON AIR now and relevant to the
   *  tuned service (plus any alarm, which is relevant to everyone); `announceSupport` is what this
   *  service can carry at all. Reported only — switching the audio would hijack a shared VFO. */
  announce?: { cluster: number; types: string[]; subChId: number; on: string; alarm: boolean }[];
  announceSupport?: string[];
  /** ★ The multiplex's own schedule (TS 102 371 Programme Information). `epgPi` counts the PI
   *  objects seen — zero everywhere in the UK, which is why the row says so rather than hiding. */
  epgPi?: number;
  /** ★ 12-12 `img`: the programme's own picture — an http(s) URL or a carousel object name (/vibeserver/dabmot?name=). */
  epgNow?:  { name: string; desc: string; at: string; mins: number; lto: number; img?: string };
  /** ★★ 12-12 RadioVIS / internet programme info for the tuned service, relayed by a VibeServer (no socket of the app's
   *  own — Stuart 12-12: no native RadioVIS module). Only while there is something; absent on older servers. */
  prog?: { img?: string; text?: string; src?: string };
  epgNext?: { name: string; desc: string; at: string; mins: number; lto: number };
  /** ★ Categorised slideshow (TS 101 499 5.3.5): a browsable gallery rather than one picture
   *  replacing the last. `slideAlert` 1 is an emergency warning (table 4). */
  slideCats?: { id: number; title: string; slides: { n: string; i: number }[] }[];
  slideAlert?: number; slideClick?: string;
  /** The RDS equivalents the ensemble broadcasts: clock (FIG 0/10), local offset, other blocks (0/21). */
  mjd?: number; utc?: string; lto?: number; altHz?: number[];
  /** A regulator's licensed sites for this ensemble (nearest first when the receiver's position is known).
   *  `code` is the TII ("" when the source has none); `src` whose record it is — absent = Ofcom (older servers). */
  licensed?: { site: string; area: string; code: string; km: number; src?: string; erpKw?: number; htM?: number; htRef?: string }[];
  /** The newest slideshow image off the air for the playing service; fetch /vibeserver/dabslide?h= (or ?seq= from an older server) — see dabSlide.ts. */
  slide?: { seq: number; mime: string; bytes: number; name: string; h?: string };   // ★ h: dab=2 only — see dabSlide.ts
  motGroups?: number; motCrcFail?: number; motObjects?: number;
  spi?: { sid: number; packets: number; groups: number; crcFail: number; lost: number; dir: boolean; named: number; complete: number; logoSvcs: number };
  tiiDiag?: { comb: number; f4s: number; f45: number; frames: number; act?: number; n?: number };
  aacRateHz?: number; aacCh?: number; aacServerSide?: boolean;
  dropped?: number;
  /** Set (to the length snprintf wanted) when the server had to send a stub instead of the block. */
  truncated?: number;
  /** Client-side: the list is the last good one, held while the server reports none. */
  held?: boolean;
  /** ★ V12: the server opened on 12B with no scan list and no national multiplex for its country (vibe_dab_landing.h) —
   *  the box says "no scan yet" (dabUnscannedLine). Absent on an older server = false. */
  unscanned?: boolean;
}

/**
 * ★★★ EVERY STRING OFF THE AIR GOES THROUGH HERE. THIS IS THE RDS FAULT, PRE-EMPTED.
 *
 * Stuart, 2026-09-07: "make sure we dont run into a glitch we had with RDS where broken packets
 * translated into text that broke the spectrum socket". A DAB label, a DLS segment, a DL Plus
 * tag, an EPG programme name and a slideshow category title are all attacker-adjacent in exactly
 * the same way RDS text was: they are bytes off the air, reassembled from packets that may be
 * corrupt, and a CRC that passes does not mean the CONTENT is sane. The server already bounds and
 * escapes them going into its JSON — this is the second reader, on the receiving side, because the
 * failure we are guarding against is precisely the one where a byte survived the first.
 *
 * Three things, all cheap:
 *   • C0/C1 CONTROL CHARACTERS OUT. DAB's own charsets use 0x0A/0x0B as segment breaks and 0x1F as
 *     a soft hyphen; the rest are noise, and a lone 0x00 or 0x1B in a React string is the shape of
 *     bug that took RDS down.
 *   • UNPAIRED SURROGATES OUT. A truncated UTF-8 sequence can decode to half a pair, which throws
 *     inside JSON.stringify — i.e. it breaks the NEXT message to leave this device, which is how
 *     the RDS fault reached the socket rather than staying on screen.
 *   • BOUNDED. 128 characters is longer than any legal DAB label or DLS line (16 / 128), so a
 *     length beyond it is corruption, not content, and it must not be allowed to grow a row.
 *
 *   • BIDI OVERRIDES AND ZERO-WIDTH PADDING OUT — the same set utils/safeText's cleanText removes
 *     (U+202A–202E, U+2066–2069, U+200B, U+2060, U+FEFF): a label can reverse the text drawn after it.
 * ★ NOT folded into cleanText (security pass, 2026-10-03), deliberately: cleanText collapses runs of
 *   spaces and does not drop LONE surrogates, and this must do the second and must not do the first
 *   (a DLS line's spacing is the broadcaster's). The removal set is kept identical to cleanText's.
 * ★ Returns '' rather than throwing: a bad label costs its own row, never the panel.
 */
export function dabSafeText(v: unknown, max = 128): string {
  if (typeof v !== 'string' || !v) return '';
  let out = '';
  for (const ch of v) {                       // by CODE POINT — a surrogate pair stays whole
    const c = ch.codePointAt(0) ?? 0;
    if (c >= 0xd800 && c <= 0xdfff) continue;  // lone surrogate (a pair never yields one here)
    if (c < 0x20 || (c >= 0x7f && c <= 0x9f)) { out += ' '; continue; }
    if ((c >= 0x202a && c <= 0x202e) || (c >= 0x2066 && c <= 0x2069)
        || c === 0x200b || c === 0x2060 || c === 0xfeff) continue;
    out += ch;
    if (out.length >= max) break;
  }
  return out.trim();
}

/**
 * ★★★ THE STEREO LIGHT IN DAB — the playing SERVICE's, never the FM pilot's (Stuart, 2026-10-01: "the
 * stereo icon from WFM also is stuck when in DAB mode even when on Mono stations"). On while the
 * service is stereo; OFF on mono and dual-channel services, and OFF while it is not known (acquiring,
 * no service yet) — a light that guesses is the bug this replaces.
 * ★ The server's own `stereo` when it sends one; before 2026-10-01 it did not, so the codec line it
 *   has always sent is read instead — it names the channel mode ("… Parametric Stereo", "… Joint
 *   Stereo", "… Dual Channel", "… Mono"), and only the stereo ones end in "Stereo".
 * ★★ ONE RULE, ONE COPY: the web client imports THIS function (web/client/src/main.ts
 *   syncStereoLight), so the app's light and the web's cannot disagree. scripts/test_dab_stereo.ts.
 */
/**
 * ★★ WHOSE RECORD A LICENSED SITE IS (2026-10-06). The server now lists other regulators' sites as
 * well as Ofcom's — BAKOM (Switzerland), ČTÚ (Czechia), RDI (Netherlands), or the owner's own TII
 * list — and says which in `src`. Only Ofcom's carry a TII code; the others send `code: ""`.
 * A server from before then sends no `src`, and everything it listed was Ofcom's.
 * ★ ONE COPY: the app's panel and the web client both build the line's tail here.
 *   scripts/test_dab_licensed.ts.
 */
export function dabLicensedTail(l: { code?: string; src?: string }): string {
  return (l.code ? ` · ${l.code}` : '') + ` · ${l.src || 'Ofcom record'}`;
}

/**
 * ★★ A SITE'S POWER AND HEIGHT (2026-11-25). Stuart, on 12B: Daventry at 12 mi was 24 dB and Geddington at 13 mi
 * 4 dB — the panel should show why. The server sends the regulator's own figures (vibe_dab_txdb.h DabTx):
 * `erpKw`, and `htM` with `htRef` saying what it is measured from — and the words here say it too, because the
 * three are not comparable: "agl" the aerial above the ground (Ofcom, an owner's list), "asl" the SITE above sea
 * level (ČTÚ), "eff" the effective height (RDI's own term). A field the source does not publish is not sent and
 * not shown; an `htRef` we do not know is not shown either (a height with no reference would be misread).
 * The rows scroll (marquee) rather than drop anything on a narrow window (Stuart: "nothing needs to drop").
 * ★ ONE COPY: the app's panel and the web client both build the words here. scripts/test_dab_licensed.ts.
 */
export function dabTxPowerText(kw: unknown): string {
  if (typeof kw !== 'number' || !Number.isFinite(kw) || kw <= 0 || kw >= 10000) return '';
  if (kw < 1) return `${Math.max(1, Math.round(kw * 1000))} W`;
  if (kw < 10) { const r = Math.round(kw * 10) / 10; return `${Number.isInteger(r) ? r.toFixed(0) : r.toFixed(1)} kW`; }
  return `${Math.round(kw)} kW`;
}
export function dabTxHeightText(htM: unknown, htRef: unknown): string {
  if (typeof htM !== 'number' || !Number.isFinite(htM) || htM <= 0 || htM >= 10000) return '';
  const m = Math.round(htM);
  switch (htRef) {
    case 'agl': return `aerial ${m} m above ground`;
    case 'asl': return `site ${m} m above sea level`;
    case 'eff': return `effective height ${m} m`;
    default:    return '';
  }
}
/** " · 9.5 kW · aerial 106 m above ground", or '' when the source publishes neither. */
export function dabTxSpecsTail(t: { erpKw?: unknown; htM?: unknown; htRef?: unknown }): string {
  return [dabTxPowerText(t.erpKw), dabTxHeightText(t.htM, t.htRef)].filter(Boolean).map(x => ` · ${x}`).join('');
}

export function dabServiceStereo(d: Pick<DabState, 'stereo' | 'codecDetail'> | null | undefined): boolean {
  if (!d) return false;
  if (typeof d.stereo === 'boolean') return d.stereo;
  return typeof d.codecDetail === 'string' && /\bStereo$/.test(d.codecDetail.trim());
}

/** The same gate for a number the UI will render or do arithmetic on. NaN and Infinity survive
 *  JSON.parse (as null, or as a string the server built by hand) and then poison every layout
 *  they touch — see the `"a" + + "b"` ⇒ NaN trap in the style notes. */
export function dabSafeNum(v: unknown, fallback = 0): number {
  return typeof v === 'number' && Number.isFinite(v) ? v : fallback;
}

/**
 * Turn one `dab` message into a DabState the UI can render without checking anything again.
 *
 * ★★★ THE STRINGS ARE THE WHOLE POINT (see dabSafeText). Everything that came off the air —
 * ensemble label, service labels and short labels, DLS, every DL Plus tag VALUE, EPG programme
 * names and descriptions, slideshow category titles and filenames, TII site and area names — is
 * gated here, in one pass, at the door. The NUMBERS are passed through as the server sent them:
 * they are bounded by the parsers and the panel formats them, and rewriting a measurement would
 * break the "nothing inferred" rule this panel exists to keep.
 *
 * ★★ THE ARRAYS ARE BOUNDED TOO. `services`, `tii`, `announce`, `slideCats` and `licensed` are
 * built from repeated FIG records; a corrupt length field is exactly how a list becomes ten
 * thousand entries, and the cost of that lands on the render thread rather than the parser.
 * The caps are far above anything legal (a UK multiplex carries ~20 services, the biggest ~40).
 */
export function parseDabMessage(m: Record<string, unknown>): DabState {
  const o = { ...m } as unknown as DabState;
  const cap = <T,>(v: unknown, n: number): T[] => (Array.isArray(v) ? (v.slice(0, n) as T[]) : []);

  /* ★★ SANITISED LIKE EVERY OTHER LABEL ON THIS MESSAGE. These came off the air and out of a file
   *  on the server, and the same control characters that broke the spectrum socket break a list
   *  row. Bounded to 64 blocks and 40 characters — Band III has 41 and no legal ensemble label is
   *  longer than 16. */
  if (m.blocks && typeof m.blocks === 'object' && !Array.isArray(m.blocks)) {
    const out: Record<string, string> = {};
    for (const [k, v] of Object.entries(m.blocks as Record<string, unknown>).slice(0, 64)) {
      const name = dabSafeText(k, 8), label = dabSafeText(v, 40);
      if (name && label) out[name] = label;
    }
    o.blocks = out;
  }
  if (m.blockQ !== undefined) o.blockQ = parseDabBlockQ(m.blockQ);   // ★★ V12 the per-block grades, sanitised
  /* ★★ V12 OWN STATION: numbers only, bounded (64 services is the list's own cap). */
  if (m.own && typeof m.own === 'object') {
    const w = m.own as Record<string, unknown>;
    o.own = { on: w.on === true, n: Math.max(0, Math.min(64, Number(w.n) | 0)), limit: Math.max(0, Math.min(1000, Number(w.limit) | 0)) };
  } else delete o.own;
  o.playing = Array.isArray(m.playing)
    ? (m.playing as unknown[]).slice(0, 64).map(p => p as Record<string, unknown>)
        .filter(p => p && Number(p.sid) > 0).map(p => ({ sid: Number(p.sid) >>> 0, n: Math.max(0, Math.min(1000, Number(p.n) | 0)) }))
    : undefined;
  if (m.mine !== undefined) o.mine = Number(m.mine) >>> 0;
  o.channel  = dabSafeText(m.channel, 8);
  o.label    = dabSafeText(m.label, 32);
  o.protection = dabSafeText(m.protection, 16);
  if (m.codecDetail !== undefined) o.codecDetail = dabSafeText(m.codecDetail, 64);
  if (m.dls   !== undefined) o.dls   = dabSafeText(m.dls);
  if (m.utc   !== undefined) o.utc   = dabSafeText(m.utc, 32);
  if (m.slideClick !== undefined) o.slideClick = dabSafeText(m.slideClick, 256);

  if (Array.isArray(m.services)) {
    o.services = cap<DabState['services'][number]>(m.services, 64).map(s => ({
      ...s,
      label: dabSafeText(s.label, 32),
      short: s.short !== undefined ? dabSafeText(s.short, 16) : undefined,
      codec: dabSafeText(s.codec, 24),
      prot:  s.prot !== undefined ? dabSafeText(s.prot, 16) : undefined,
      dls:   s.dls  !== undefined ? dabSafeText(s.dls)      : undefined,
    }));
  } else o.services = [];

  if (m.dlp && typeof m.dlp === 'object') {
    const out: Record<string, string> = {};
    // ★ The KEY is gated as well as the value: DL Plus content types are a fixed vocabulary from
    //   TS 102 980 table 3, but the name in the message is a string we did not write.
    for (const [k, v] of Object.entries(m.dlp as Record<string, unknown>).slice(0, 16)) {
      const key = dabSafeText(k, 24);
      if (key) out[key] = dabSafeText(v);
    }
    o.dlp = out;
  }

  // ★ 24 = the server's list cap (kTiiListCap, vibe_dab_tii.h), live and held together.
  if (Array.isArray(m.tii)) {
    o.tii = cap<NonNullable<DabState['tii']>[number]>(m.tii, 24).map(t => ({
      ...t,
      htRef: t.htRef !== undefined ? dabSafeText(t.htRef, 4) : undefined,
      site: t.site !== undefined ? dabSafeText(t.site, 48) : undefined,
      area: t.area !== undefined ? dabSafeText(t.area, 48) : undefined,
    }));
  }
  if (Array.isArray(m.tiiHeld)) {
    o.tiiHeld = cap<NonNullable<DabState['tiiHeld']>[number]>(m.tiiHeld, 24).map(t => ({
      ...t,
      htRef: t.htRef !== undefined ? dabSafeText(t.htRef, 4) : undefined,
      site: t.site !== undefined ? dabSafeText(t.site, 48) : undefined,
      area: t.area !== undefined ? dabSafeText(t.area, 48) : undefined,
    }));
  }
  if (Array.isArray(m.licensed)) {
    o.licensed = cap<NonNullable<DabState['licensed']>[number]>(m.licensed, 16).map(l => ({
      ...l, site: dabSafeText(l.site, 48), area: dabSafeText(l.area, 48), code: dabSafeText(l.code, 16),
      src: l.src !== undefined ? dabSafeText(l.src, 24) : undefined,
      htRef: l.htRef !== undefined ? dabSafeText(l.htRef, 4) : undefined,
    }));
  }
  if (Array.isArray(m.announce)) {
    o.announce = cap<NonNullable<DabState['announce']>[number]>(m.announce, 16).map(a => ({
      ...a,
      types: cap<string>(a.types, 12).map(t => dabSafeText(t, 32)).filter(Boolean),
      on:    dabSafeText(a.on, 32),
    }));
  }
  if (Array.isArray(m.announceSupport)) {
    o.announceSupport = cap<string>(m.announceSupport, 12).map(t => dabSafeText(t, 32)).filter(Boolean);
  }
  if (Array.isArray(m.slideCats)) {
    o.slideCats = cap<NonNullable<DabState['slideCats']>[number]>(m.slideCats, 16).map(c => ({
      ...c,
      title: dabSafeText(c.title, 48),
      slides: cap<{ n: string; i: number }>(c.slides, 64).map(sl => ({ ...sl, n: dabSafeText(sl.n, 64) })),
    }));
  }
  for (const k of ['epgNow', 'epgNext'] as const) {
    const e = m[k] as DabState['epgNow'] | undefined;
    if (e) o[k] = { ...e, name: dabSafeText(e.name, 96), desc: dabSafeText(e.desc, 256), at: dabSafeText(e.at, 32),
                    img: typeof e.img === 'string' ? dabSafeText(e.img, 512) : undefined };
  }
  // ★★ 12-12 RadioVIS relayed by the server: text cleaned, the URL checked again where it is drawn (dabNowRow.dabProgUrl)
  if (m.prog && typeof m.prog === 'object') {
    const pg = m.prog as { img?: unknown; text?: unknown; src?: unknown };
    o.prog = { img: dabSafeText(pg.img, 1000), text: dabSafeText(pg.text, 300), src: dabSafeText(pg.src, 24) };
  }
  if (m.slide && typeof m.slide === 'object') {
    const sl = m.slide as NonNullable<DabState['slide']>;
    o.slide = { ...sl, mime: dabSafeText(sl.mime, 48), name: dabSafeText(sl.name, 96) };
  }
  if (Array.isArray(m.ir)) o.ir = cap<number>(m.ir, 128);
  if (Array.isArray(m.iq)) o.iq = cap<number>(m.iq, 512);
  if (Array.isArray(m.altHz)) o.altHz = cap<number>(m.altHz, 32);
  return o;
}
