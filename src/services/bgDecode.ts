/**
 * ★★★ V12 BACKGROUND DECODING — the model behind the Android server screen's editor (components/BackgroundDecodingSetup).
 *
 * The SAME setting the Linux/Mac Setup page edits (vibe_setup_page.h bgLoad / bgCollect / bgRender) and the engine reads
 * (vibe_bgdecode_config.h parse): ONE JSON string per radio, RadioConfig::bgDecode —
 *   {"on":true,"waitMin":5,"keepInRange":false?,"profiles":[{"centre":500000,"from":"00:00","to":"00:00",
 *     "vfos":[{"hz":517500,"mode":"usb","dec":"navtex"}]} | {"ism":"433",…} | {"ais":true,…}]}
 * ★ The DECODERS are not listed here: they come from the engine on this phone (VibeLocalSDR.backgroundCaps →
 *   LocalSdrShim::backgroundCapsJson, from vibe::bg::decoders()), so a decoder added to the engine reaches this screen
 *   by construction (feedback: no hardcoded settings against a server). What lives here is the PAGE's arithmetic — the
 *   window, the NDB segment, the Band reach, the DSC watch — mirrored from the Setup page so both draw the same lines.
 */

/** ★ `own` (V12 beta90, never stored): a skimmer row the owner has set to "Own centre…" — the kHz box beside the picker. */
import { parseSkimBands as parseSkimBandsU, skimAllPoints, skimPointAt, skimPointLabel, type SkimBand, type SkimBands, type SkimPoint } from '../utils/skimBands.ts';
export type BgVfo = { hz: number; mode: string; dec: string; own?: boolean;
  /** ★ V12 2026-11-22: a "WEFAX stations" row's ticked frequencies (centre Hz) — stored as "fax"; only that row has it. */
  fax?: number[] };
export type BgProfile = { centre: number; from: string; to: string; vfos: BgVfo[]; ism?: string; ais?: boolean };
/** ★★ V12 beta90 UNATTENDED SATELLITE PASSES — its own switch, carried in the same JSON as "satPasses" (vibe::bg::SatPasses). */
export type BgSatPasses = { on: boolean; minEl: number; birds: { norad: number; label: string }[];
  /** ★★★ beta94 the two groups (vibe::bg::SatPasses): every Meteor-M pass · ORBCOMM sky-plot monitoring · which wins where
   *  one capture cannot hold both (absent in the JSON = false / Meteor first). */
  meteor: boolean; orbcomm: boolean; first: 'meteor' | 'orbcomm';
  /** ★★★ beta97 THE SATELLITE DIGITAL-MODE SKIMMER (vibe_bgdecode_config.h SatPasses::skim / skimMode / skimIq): a ticked
   *  linear transponder's passes taken unattended and their FT8 / FT4 skimmed; the skimmer's speed (listeners too); keep the
   *  corrected IQ. Absent = off / 'auto'. */
  skim: boolean; skimMode: 'auto' | 'live' | 'catchup'; skimIq: boolean };
/** ★★★ beta94 one capture holds a Meteor pass and the ORBCOMM band (backgroundCapsJson "satBoth"; null = an older engine). */
export type BgSatBoth = { needHz: number; minRate: number; narrow: string[] };
export type BgModel = { on: boolean; waitMin: number; keepInRange: boolean; profiles: BgProfile[]; sat: BgSatPasses;
  /** ★★★ b101-bg-in-range a LOCKED range's answer (vibe_bgdecode_config.h lockedWait): true = wait until listeners leave and
   *  use their slots; false = run alongside them (what every locked radio did before). keepInRange is the unlocked radio's. */
  lockedWait?: boolean;
  /** ★★★ b101 the web Setup page's Decode everything in range / decode by family (vibe_bgdecode_config.h everything, families, skip, famRate, lockedWait,
   *  famCentre) — not edited in the app, CARRIED: a save from the app must not switch off what the owner chose there. */
  keep?: Record<string, unknown> };
/** One downlink an unattended pass can keep (backgroundCapsJson "satPasses" — the engine's passKeepable list). */
export type BgSatDownlink = { norad: number; label: string; name: string; what: string };
export const BG_SAT_MIN_EL = [10, 20, 30, 45];

/** One decoder as the engine lists it (backgroundCapsJson "decoders"). */
export type BgDecoderDef = { id: string; label: string; modes: string[]; tone: number; band?: boolean; ndb?: boolean;
  /** ★ V12 2026-11-22: the WEFAX stations decoder — its row ticks caps.wefaxStations. */
  fax?: boolean;
  /** ★ V12 beta90: a skimmer's kind and window width (Hz) — its row picks a BAND from caps.skimBands. */
  skim?: BgSkimKind; width?: number };
export type BgSkimKind = 'cw' | 'rtty' | 'psk';
/** ★ V12 beta90: one band's segment for a skimmer's mode, with its windows (the server's skimBands — vibe_skim_bands.h). */
export type BgSkimBand = SkimBand;
export type BgSkimBands = SkimBands;
/** One Band the engine's Band digital spots can sit on (the hwinfo `spotBands` shape). */
export type BgSpotBand = { id: string; name: string; hz: number; lo: number; hi: number; bandLo: number; bandHi: number; modes?: string[] };
export type BgCaps = {
  decoders: BgDecoderDef[];
  ismBands: string[];
  /** ★★★ b96-bgsplit the server's region's own ISM bands, most used first (empty = an older engine), and the region's name. */
  ismOwn: string[];
  ismRegion: string;
  spotBands: BgSpotBand[];
  /** ★ V12 beta90: the skimmers' bands (null = an older engine: a skimmer row keeps its typed centre). */
  skimBands: BgSkimBands | null;
  maxVfos: number;
  maxProfiles: number;
  decoderSlotsDefault: number;
  /** ★ V12 beta90: the downlinks an unattended pass can keep (empty = an older engine: the section is not drawn). */
  satPasses: BgSatDownlink[];
  /** ★★★ beta96 the LINEAR TRANSPONDERS a Single mode: SATELLITES radio may follow (the engine's passHybrid list; empty = an
   *  older engine). Drawn only where the radio's single mode is "sat" (docs/v12/SAT-SINGLE.md). */
  satXpdr: BgSatDownlink[];
  /** ★★★ beta94: Meteor + ORBCOMM together at or above this rate (null = an older engine: no groups drawn). */
  satBoth: BgSatBoth | null;
  /** ★ V12 2026-11-22: the WEFAX stations the engine offers (vibe_wefax_stations.h — only what the radio tunes). */
  wefaxStations: BgWefaxStation[];
};
/** One WEFAX station as the engine lists it (backgroundCapsJson / GET /vibeserver/hardware "wefaxStations"). */
export type BgWefaxStation = { id: string; call: string; name: string; country: string; freqs: number[] };
/** ★ At most this many ticks on one WEFAX stations row (the engine's kMaxFaxFreqs — it refuses more, in words). */
export const BG_FAX_MAX = 8;

/** ★★ beta98 the line under an HFDL row (the Setup page's BG_HFDL_NOTE says the same). */
export const BG_HFDL_NOTE = "The dial is the published HFDL frequency, in USB (the carrier is 1440 Hz above it). Every message goes to this radio\u2019s aircraft table \u2014 the HFDL map, the message log and the community map \u2014 never to the gallery. One frequency a VFO: add a VFO for each ground-station frequency you want watched.";
/** ★★ beta98 the decoders an LSB row cannot run but a USB one can (WEFAX, FT8/FT4, the skimmers) — the editor lists them
 *  greyed with "USB only" (the Setup page's bgUsbOnly). SSTV runs on LSB (Stuart 11-28: 7171 kHz LSB). */
export function bgUsbOnly(decoders: BgDecoderDef[], mode: string): BgDecoderDef[] {
  return mode !== 'lsb' ? [] : decoders.filter((d) => d.modes.includes('usb') && !d.modes.includes('lsb'));
}
/** The editor's demodulators — only those some background decoder works on (the Setup page's BG_DEMODS). */
export const BG_DEMODS: Record<string, string> = { usb: 'USB', lsb: 'LSB', nfm: 'NFM' };
/** ★ Words for the ISM band ids the ENGINE lists (vibe_ism_bands.h) — the Setup page's labels. An id the engine adds
 *  that has no words here is still offered, under its own id. */
export const BG_ISM_WORDS: Record<string, string> = {
  '315': '315 MHz (US / Japan: tyre sensors, key fobs, remotes)',
  '433': '433.92 MHz (weather stations, sensors, doorbells, tyre sensors)',
  '439': '439.9 MHz — UK LoRa APRS and MeshCom (439.9125)',
  '479': '479 MHz — China LoRa (CN470, Meshtastic CN)',
  '865': '865 MHz — India LoRaWAN (IN865), Meshtastic India / NZ_865',
  '867': '867 MHz — EU LoRaWAN 867.1–867.9, Meshtastic Kazakhstan / Nepal',
  '868': '868 MHz SRD — sensors and meters (EU: LaCrosse, Bresser, Fine Offset; water, heat and gas meters)',
  '904': '904.6 MHz — US LoRaWAN (FSB2, The Things Network), Meshtastic Brazil',
  '907': '907 MHz — Meshtastic US (LongFast 906.875)',
  '910': '910 MHz — MeshCore US / Canada (910.525)',
  '913': '913 MHz — Meshtastic US MediumFast (913.125)',
  '915': '915 MHz (US: LaCrosse, Ambient, Fine Offset; MeshCore AU, LoRaWAN AU915)',
  '917': '917.4 MHz — AU/NZ LoRaWAN (AU915 FSB2), MeshCore NZ, AS923-3/-4',
  '920': '920 MHz — Meshtastic ANZ (LongFast 919.875), MeshCore Vietnam / Thailand',
  '922': '921.7 MHz — AS923-2 and Korea LoRaWAN, MeshCore Thailand',
  '923': '923 MHz — MeshCore Brazil / Australia (923.125), AS923, Meshtastic JP / KR / TW',
  '925': '925 MHz — US / AU LoRaWAN downlinks',
  '927': '927 MHz — MeshCore Southern California (927.875)',
};
export const BG_WAIT_CHOICES = [1, 2, 5, 10, 15, 30, 60];
export const BG_NDB_LO = 190000, BG_NDB_HI = 535000, BG_NDB_MIN = 100000, BG_NDB_LEGACY_CENTRE = 362750;
export const DSC_HF = [2187500, 4207500, 6312000, 8414500, 12577000, 16804500];
export const DSC_VHF = 156525000;

export const emptyBgModel = (): BgModel => ({ on: false, waitMin: 5, keepInRange: true, profiles: [], sat: { on: false, minEl: 20, birds: [], meteor: false, orbcomm: false, first: 'meteor', skim: false, skimMode: 'auto', skimIq: false } });
export const bgNewProfile = (): BgProfile => ({ centre: 0, from: '00:00', to: '00:00', vfos: [{ hz: 0, mode: 'usb', dec: 'navtex' }] });

/** ★★★ beta94 a Meteor LRPT downlink — the Meteor group, not a tick of its own. */
export const bgSatIsMeteor = (b: { label: string }): boolean => b.label === 'LRPT';
/** ★★★ beta94 does one capture of this radio hold a Meteor pass AND the ORBCOMM band (the engine's satBoth)? Then both run
 *  together and the priority is not drawn; else the priority decides. null = not known (an older engine). */
export function bgSatBothFits(both: BgSatBoth | null, driver: string, rate: number): boolean | null {
  if (!both) return null;
  if (both.narrow.includes(driver)) return false;
  return rate >= both.minRate;
}
/** Read a stored bgDecode string — the Setup page's bgLoad. An unreadable one is off with no profiles. */
export function parseBg(json: string | null | undefined): BgModel {
  const m = emptyBgModel();
  try {
    const j = json ? JSON.parse(json) : null;
    if (j && typeof j === 'object') {
      m.on = !!j.on;
      m.waitMin = j.waitMin > 0 ? +j.waitMin : 5;
      m.keepInRange = j.keepInRange !== false;
      m.lockedWait = j.lockedWait === true;   // ★★★ b101-bg-in-range
      // ★★★ b101 carried; b101-bg-in-range: famRate too (the web Setup page's Decode everything in range)
      for (const k of ['everything', 'families', 'skip', 'famCentre', 'famRate', 'master']) if (j[k] !== undefined) (m.keep ??= {})[k] = j[k];
      const sp = j.satPasses && typeof j.satPasses === 'object' ? j.satPasses : null;
      if (sp) {
        const birds: { norad: number; label: string }[] = Array.isArray(sp.birds)
          ? sp.birds.filter((b: any) => b && +b.norad > 0 && typeof b.label === 'string').map((b: any) => ({ norad: +b.norad, label: String(b.label) })) : [];
        // ★★★ beta94 a Meteor bird ticked before the groups existed IS the Meteor group now (the Setup page's bgLoad)
        m.sat = { on: !!sp.on, minEl: sp.minEl >= 0 ? +sp.minEl : 20, birds: birds.filter((b) => !bgSatIsMeteor(b)),
                  meteor: sp.meteor === true || birds.some(bgSatIsMeteor), orbcomm: sp.orbcomm === true, first: sp.first === 'orbcomm' ? 'orbcomm' : 'meteor',
                  skim: sp.skim === true, skimMode: sp.skimMode === 'live' || sp.skimMode === 'catchup' ? sp.skimMode : 'auto', skimIq: sp.skimIq === true };
      }
      m.profiles = Array.isArray(j.profiles) ? j.profiles.map((p: any): BgProfile => {
        const q: BgProfile = {
          centre: +p.centre || 0, from: p.from || '00:00', to: p.to || '00:00',
          vfos: (Array.isArray(p.vfos) ? p.vfos : []).map((v: any) => {
            const o: BgVfo = { hz: +v.hz || 0, mode: BG_DEMODS[v.mode] ? v.mode : 'usb', dec: v.dec || 'navtex' };
            if (Array.isArray(v.fax)) o.fax = v.fax.map(Number).filter((x: number) => x > 0);   // ★ a WEFAX stations row's ticks
            return o; }),
        };
        if (typeof p.ism === 'string' && p.ism) { q.ism = p.ism; q.centre = 0; q.vfos = []; }
        else if (p.ais === true) { q.ais = true; q.centre = 0; q.vfos = []; }
        // ★ an older whole-radio NDB profile is the VFO profile it now is (the engine converts it the same way)
        else if (p.ndb === true) { q.centre = BG_NDB_LEGACY_CENTRE; q.vfos = [{ hz: 0, mode: 'usb', dec: 'ndb-skim' }]; }
        return q;
      }) : [];
    }
  } catch { /* off, no profiles — the next save writes a good one */ }
  return m;
}

/** The string to store — the Setup page's bgCollect. Off with nothing set up stores nothing at all (''). */
export function collectBg(m: BgModel): string {
  const anything = m.profiles.some((p) => p.ism || p.ais || p.centre > 0 || p.vfos.some((v) => v.hz > 0 || v.dec === 'ndb-skim' || v.dec === 'wefax-stations'));
  const satAny = !!m.sat && (m.sat.on || m.sat.birds.length > 0 || m.sat.meteor || m.sat.orbcomm || m.sat.skim || m.sat.skimMode !== 'auto' || m.sat.skimIq);
  // ★★★ b101-bg-in-range a carried web choice (Decode everything in range) or a locked range's answer is something set up too
  const keepAny = !!m.keep && Object.keys(m.keep).length > 0;
  if (!m.on && !anything && !satAny && !keepAny && !m.lockedWait) return '';
  const out: any = { on: m.on, waitMin: m.waitMin, profiles: m.profiles.map((p) => {
    const q: any = { centre: p.centre, from: p.from, to: p.to, vfos: p.vfos.map((v) => (v.fax ? { hz: v.hz, mode: v.mode, dec: v.dec, fax: v.fax } : { hz: v.hz, mode: v.mode, dec: v.dec })) };
    if (p.ism) q.ism = p.ism;
    if (p.ais) q.ais = true;
    return q;
  }) };
  if (!m.keepInRange) out.keepInRange = false;   // ★ absent = on, as the engine reads it
  if (m.keep) Object.assign(out, m.keep);         // ★★★ b101 the web page's family choice, carried untouched
  if (m.lockedWait) out.lockedWait = true;        // ★★★ b101-bg-in-range absent = run alongside listeners
  if (satAny) {
    out.satPasses = { on: m.sat.on, minEl: m.sat.minEl, birds: m.sat.birds };   // ★ V12 beta90, the Setup page's order
    if (m.sat.meteor) out.satPasses.meteor = true;            // ★★★ beta94, absent unless set
    if (m.sat.orbcomm) out.satPasses.orbcomm = true;
    if (m.sat.first === 'orbcomm') out.satPasses.first = 'orbcomm';
    if (m.sat.skim) out.satPasses.skim = true;                // ★★★ beta97, absent unless set
    if (m.sat.skimMode === 'live' || m.sat.skimMode === 'catchup') out.satPasses.skimMode = m.sat.skimMode;
    if (m.sat.skimIq) out.satPasses.skimIq = true;
  }
  return JSON.stringify(out);
}

/** Read the engine's answer (backgroundCapsJson). null = this build's engine has none (an older native side). */
export function parseBgCaps(json: string | null | undefined): BgCaps | null {
  try {
    const j = json ? JSON.parse(json) : null;
    if (!j || !Array.isArray(j.decoders) || !j.decoders.length) return null;
    return {
      decoders: j.decoders.filter((d: any) => d && typeof d.id === 'string').map((d: any) => ({
        id: d.id, label: String(d.label || d.id), modes: Array.isArray(d.modes) ? d.modes : ['usb'], tone: +d.tone || 0,
        band: !!d.band, ndb: !!d.ndb, ...(d.fax ? { fax: true } : {}),
        ...(d.skim === 'cw' || d.skim === 'rtty' || d.skim === 'psk' ? { skim: d.skim as BgSkimKind, width: +d.width || 0 } : {}) })),
      ismBands: Array.isArray(j.ismBands) ? j.ismBands.map(String) : [],
      ismOwn: Array.isArray(j.ismOwn) ? j.ismOwn.map(String) : [],
      ismRegion: typeof j.ismRegion === 'string' ? j.ismRegion : '',
      spotBands: Array.isArray(j.spotBands) ? j.spotBands : [],
      skimBands: parseSkimBands(j.skimBands),
      maxVfos: j.maxVfos > 0 ? j.maxVfos : 16,
      maxProfiles: j.maxProfiles > 0 ? j.maxProfiles : 4,
      decoderSlotsDefault: j.decoderSlotsDefault > 0 ? j.decoderSlotsDefault : 0,
      satPasses: Array.isArray(j.satPasses) ? j.satPasses.filter((d: any) => d && +d.norad > 0 && typeof d.label === 'string')
        .map((d: any) => ({ norad: +d.norad, label: String(d.label), name: String(d.name || d.norad), what: String(d.what || d.label) })) : [],
      satXpdr: Array.isArray(j.satXpdrPasses) ? j.satXpdrPasses.filter((d: any) => d && +d.norad > 0 && typeof d.label === 'string')
        .map((d: any) => ({ norad: +d.norad, label: String(d.label), name: String(d.name || d.norad), what: String(d.what || d.label) })) : [],
      satBoth: j.satBoth && +j.satBoth.minRate > 0
        ? { needHz: +j.satBoth.needHz || 0, minRate: +j.satBoth.minRate, narrow: Array.isArray(j.satBoth.narrow) ? j.satBoth.narrow.map(String) : [] } : null,
      wefaxStations: Array.isArray(j.wefaxStations) ? j.wefaxStations.filter((x: any) => x && typeof x.id === 'string' && Array.isArray(x.freqs))
        .map((x: any) => ({ id: x.id, call: String(x.call || ''), name: String(x.name || x.id), country: String(x.country || ''),
                            freqs: x.freqs.map(Number).filter((f: number) => f > 0) })).filter((x: BgWefaxStation) => x.freqs.length > 0) : [],
    };
  } catch { return null; }
}

/** The `skimBands` object of hwinfo / GET /vibeserver/hardware / backgroundCapsJson, or null (utils/skimBands — one reader). */
export const parseSkimBands = (j: any): BgSkimBands | null => parseSkimBandsU(j);

/* ★★ V12 beta90 — THE SKIMMERS BY BAND, SEVERAL WINDOWS EACH (Stuart 2026-11-21; the Setup page's bgSkim* — the same
 *  words). The windows are the ENGINE's (skimBands points: the segment's tiles at this width from the bottom, then the
 *  region's practice segments, labelled). A stored centre that IS a listed window loads as it;
 *  any other is the owner's own ("Own centre…"). */
export const bgSkimPoints = (bands: BgSkimBand[], width: number): SkimPoint[] => skimAllPoints(bands, width);
export const bgSkimPointAt = (bands: BgSkimBand[], width: number, hz: number): SkimPoint | null => skimPointAt(bands, width, hz);
export { skimPointLabel as bgSkimPointLabel };
/** Does a window of `width` at `hz` sit inside the capture (the engine's save: half-window + 3 kHz − half the width)? */
export function bgSkimFits(hz: number, width: number, centre: number, rate: number): boolean {
  if (!(centre > 0) || !(rate > 0)) return true;   // ★ no centre or rate yet: every band (the save checks)
  return Math.abs(hz - centre) <= bgHalfWindow(rate) + 3000 - width / 2;
}
/** The first window that fits this capture (a new skimmer row lands there), or null. */
export const bgSkimFirstFit = (bands: BgSkimBand[], width: number, centre: number, rate: number): SkimPoint | null =>
  skimAllPoints(bands, width).find((q) => bgSkimFits(q.hz, width, centre, rate)) ?? null;
const SKIM_WORD: Record<BgSkimKind, string> = { cw: 'CW', rtty: 'RTTY', psk: 'PSK' };
const kHzText = (hz: number) => (hz / 1e3).toFixed(1).replace(/\.0$/, '');
/** The line under a skimmer row — the Setup page's bgSkimHint. */
export function bgSkimHint(d: BgDecoderDef, ok: boolean, icom: boolean, bands: BgSkimBand[], hz: number, own: boolean, centre: number, rate: number): { bad: boolean; text: string } {
  const what = SKIM_WORD[d.skim as BgSkimKind] || 'CW';
  const w = d.width || 0;
  if (!ok) return { bad: true, text: 'The ' + what + ' skimmer cannot run on this radio' + (icom ? ' — an Icom gives one audio channel, and a skimmer needs the radio’s IQ.'
    : ' — ' + what + ' is switched off on it (Modes and decoders).') + ' Choose another decoder or remove this VFO.' };
  if (!(hz > 0)) return { bad: false, text: 'Choose a band — or “Own centre…” to type the window’s centre.' };
  const q = own ? null : bgSkimPointAt(bands, w, hz);
  const b = q ? q.band : null;
  const span = kHzText(hz - w / 2) + '–' + kHzText(hz + w / 2) + ' kHz';
  if (!bgSkimFits(hz, w, centre, rate)) return { bad: true, text: (b ? b.name + ' ' + what + ' ' : '') + span + ' is outside this radio’s window at this RF centre — '
    + (b ? 'choose a window it holds' : 'type a centre nearer the RF centre') + ', or move the RF centre.' };
  const why = !q ? '.' : q.note ? ' (' + q.note + ', outside the band plan’s ' + what + ' segment).' : ' (part of the band’s ' + what + ' segment).';
  return { bad: false, text: (b ? b.name + ' ' + what + ' ' : 'Your own centre: ') + span + ' — every ' + what + ' signal in it, one summary card an hour' + why };
}
/** ★ A row's decoder changed to `to` (from `from`): a skimmer keeps its band at the new width (the same band's nearest
 *  window: 40 m 24 kHz 7036 → 96 kHz 7048), an owner's own centre stays theirs, anything else lands on the first window
 *  this capture holds; off a skimmer its centre is cleared. */
export function bgSkimDecoderChange(v: BgVfo, from: BgDecoderDef | undefined, to: BgDecoderDef | undefined, skim: BgSkimBands | null, centre: number, rate: number) {
  if (to?.skim && skim) {
    const bands = skim[to.skim];
    v.mode = 'usb';
    const same = from?.skim === to.skim;
    const oq = same && !v.own ? bgSkimPointAt(skim[to.skim], from!.width || 0, v.hz) : null;
    const nq = oq ? bgSkimPoints(bands, to.width || 0).filter((q) => q.band.id === oq.band.id)
      .sort((a, b) => Math.abs(a.hz - oq.hz) - Math.abs(b.hz - oq.hz))[0] : undefined;
    if (nq) v.hz = nq.hz;
    else if (!(same && v.own)) { v.own = false; const f = bgSkimFirstFit(bands, to.width || 0, centre, rate); v.hz = f ? f.hz : 0; }
  } else if (from?.skim && skim) { v.own = false; v.hz = 0; }
}

/** ★ A row whose DECODER sets the frequency — its frequency and demodulator are greyed out (Stuart, 2026-10-27). */
export const bgDecoderSetsFreq = (dec: string) => dec === 'spots-band' || dec === 'ndb-skim' || dec === 'wefax-stations';
/* ★★ V12 2026-11-22 — WEFAX STATIONS (the Setup page's bgFax* — the same rule and words). A ticked frequency (centre Hz) is
 *  inside the window when its USB dial, 1.9 kHz below, is. */
export const bgFaxIn = (hz: number, centre: number, rate: number) => !(centre > 0) || !(rate > 0) || Math.abs(hz - 1900 - centre) <= bgHalfWindow(rate);
export const bgFaxKhz = (hz: number) => { const k = hz / 1e3; return Math.abs(k * 10 - Math.round(k * 10)) < 1e-6 ? k.toFixed(1) : k.toFixed(2); };
/** The frequencies this window holds, in the engine's order, at most BG_FAX_MAX — a row's ticks when it becomes WEFAX stations. */
export function bgFaxDefault(stations: BgWefaxStation[], centre: number, rate: number): number[] {
  const out: number[] = [];
  for (const st of stations) for (const hz of st.freqs) if (out.length < BG_FAX_MAX && bgFaxIn(hz, centre, rate) && !out.includes(hz)) out.push(hz);
  return out;
}
/** The line under a WEFAX stations row. */
export function bgFaxHint(stations: BgWefaxStation[], fax: number[] | undefined, centre: number, rate: number): { bad: boolean; text: string } {
  if (!stations.length) return { bad: true, text: 'This radio reaches none of the WEFAX stations\u2019 frequencies \u2014 choose another decoder or remove this VFO.' };
  const f = fax || [];
  if (!f.length) return { bad: true, text: 'Tick the stations\u2019 frequencies to decode \u2014 those inside this radio\u2019s window run at once, in one decoder slot.' };
  const n = f.filter((hz) => bgFaxIn(hz, centre, rate)).length;
  if (!n) return { bad: true, text: 'None of the ticked frequencies is inside this radio\u2019s window at this RF centre \u2014 move the RF centre nearer them, or tick ones near it.' };
  return { bad: false, text: `Decodes ${n} of the ${f.length} ticked in one decoder slot${n < f.length ? ' (the rest are outside this window)' : ''}`
    + ' \u2014 each chart is its own gallery item, named by station and frequency. The dial is 1.9 kHz below each, on USB.' };
}
/** The half-window every background VFO must sit inside, kept clear of the capture's edge (vibe::bg::halfWindowHz). */
export const bgHalfWindow = (rate: number) => (rate > 0 ? rate / 2 - Math.min(50000, rate * 0.15) - 3000 : 0);

export function bgNdbSegment(centre: number, rate: number): { lo: number; hi: number; ok: boolean } | null {
  const half = bgHalfWindow(rate);
  if (!(centre > 0) || !(rate > 0)) return null;
  const lo = Math.max(BG_NDB_LO, centre - half), hi = Math.min(BG_NDB_HI, centre + half);
  return { lo, hi, ok: hi - lo >= BG_NDB_MIN };
}

/** The line under an NDB skimmer VFO — the Setup page's bgNdbHint. */
export function bgNdbHint(ndbOk: boolean, ndbBlocked: boolean, centre: number, rate: number, locked: boolean): { bad: boolean; text: string } {
  if (!ndbOk) return { bad: true, text: 'This radio cannot skim NDBs' + (ndbBlocked ? ' — NDB is switched off on it (Modes and decoders).' : ' (an RTL needs direct sampling).') + ' Choose another decoder or remove this VFO.' };
  const seg = bgNdbSegment(centre, rate);
  const what = ' The frequency and demodulator are set by the decoder. Every beacon heard goes to the gallery: the day’s heard log and map, the last 10 minutes and a card for every UTC hour.';
  if (!seg) return { bad: false, text: 'Every NDB beacon in as much of the 190–535 kHz band as the RF centre holds.' + what };
  if (!seg.ok) return { bad: true, text: 'At ' + (centre / 1e3).toFixed(1) + ' kHz and ' + Math.round(rate / 1e3) + ' kS/s this radio sees '
    + (seg.hi > seg.lo ? 'only ' + ((seg.hi - seg.lo) / 1e3).toFixed(0) + ' kHz' : 'none') + ' of the NDB band (190–535 kHz) — the skimmer needs at least 100 kHz. '
    + (locked ? 'On a locked radio the lock must cover the band.' : 'Move the RF centre nearer the band (e.g. 362.75 kHz).') };
  return { bad: false, text: 'Covers ' + (seg.lo / 1e3).toFixed(0) + '–' + (seg.hi / 1e3).toFixed(0) + ' kHz of the NDB band at this RF centre.' + what };
}

export const bgSpotBand = (bands: BgSpotBand[], hz: number) =>
  hz > 0 ? bands.find((b) => hz >= b.bandLo && hz <= b.bandHi) || null : null;
export function bgBandReach(b: BgSpotBand, centre: number, rate: number): boolean {
  if (!(centre > 0) || !(rate > 0)) return true;   // ★ no centre or rate yet: every band (the save checks)
  const half = bgHalfWindow(rate) + 3000;
  return Math.max(Math.abs(b.lo - centre), Math.abs(b.hi - centre)) <= half;
}
/** The line under a Band VFO — the Setup page's bgBandHint. */
export function bgBandHint(bandOk: boolean, bands: BgSpotBand[], hz: number, centre: number, rate: number): { bad: boolean; text: string } {
  if (!bandOk) return { bad: true, text: 'The band skimmer is switched off on this radio (Modes and decoders) — choose another decoder or switch it back on.' };
  if (!bands.length) return { bad: false, text: 'The server’s band list has not arrived — enter the band’s FT8 dial (7074 for 40 m, 14074 for 20 m). Every digital mode on it is decoded into one summary card an hour.' };
  const b = bgSpotBand(bands, hz);
  if (!b) return { bad: false, text: bands.some((x) => bgBandReach(x, centre, rate))
    ? 'Choose the band. Every digital mode on it is decoded into one summary card an hour; the decoder sets the frequency and demodulator.'
    : 'No band’s digital modes fit inside this radio’s window at this RF centre — move the RF centre onto a band (e.g. 1840 for 160 m).' };
  if (!bgBandReach(b, centre, rate)) return { bad: true, text: b.name + '’s digital modes (' + (b.lo / 1e6).toFixed(4) + '–' + (b.hi / 1e6).toFixed(4)
    + ' MHz) are outside this radio’s window at this RF centre — choose a band it holds, or move the RF centre.' };
  return { bad: false, text: b.name + ': ' + (b.modes || []).join(', ') + ' on ' + (b.lo / 1e6).toFixed(4) + '–' + (b.hi / 1e6).toFixed(4)
    + ' MHz — one summary card an hour; quiet modes cost nothing (the Band governor). The decoder sets the frequency and demodulator.' };
}

/** ★★ DSC WATCH — the Setup page's bgDscWatch: every GMDSS DSC frequency this window hears becomes a VFO at once. Mutates
 *  the profile and returns the sentence to show under it. */
export function bgDscWatch(p: BgProfile, rate: number, locked: boolean, lockFreq: number, cap: number, driver: string, maxFreq = 0): string {
  const half = bgHalfWindow(rate) > 0 ? bgHalfWindow(rate) : 0;
  const all = DSC_HF.concat([DSC_VHF]);   // ★★★ b101 every band: background decoding is the owner's (the listeners' switches never limit it)
  let centre = locked ? lockFreq : p.centre;
  if (!(centre > 0) && half > 0) {
    let best = 0, bestN = -1;
    for (const a of all) for (const b of all) {
      if (b < a || b - a > 2 * half) continue;
      const c = (a + b) / 2, n = all.filter((f) => Math.abs(f - c) <= half).length;
      if (n > bestN) { bestN = n; best = c; }
    }
    centre = Math.round(best / 1000) * 1000;
    if (!locked) p.centre = centre;
  }
  const inWin = (f: number) => half > 0 && centre > 0 && Math.abs(f - centre) <= half;
  const added: number[] = [], skipped: number[] = [];
  for (const f of all) {
    const hz = f === DSC_VHF ? f : f - 1700;
    if (p.vfos.some((v) => Math.abs(v.hz - hz) < 50 && (v.dec === 'dsc' || v.dec === 'dsc-vhf'))) continue;
    if (!inWin(f)) { skipped.push(f); continue; }
    if (p.vfos.length >= cap) { skipped.push(f); continue; }
    const blank = p.vfos.findIndex((v) => !(v.hz > 0));
    const v: BgVfo = f === DSC_VHF ? { hz, mode: 'nfm', dec: 'dsc-vhf' } : { hz, mode: 'usb', dec: 'dsc' };
    if (blank >= 0) p.vfos[blank] = v; else p.vfos.push(v);
    added.push(f);
  }
  const name = (f: number) => (f === DSC_VHF ? 'Ch 70' : (f / 1e3).toFixed(1));
  let msg = added.length ? 'Added DSC on ' + added.map(name).join(', ') + (added.some((f) => f !== DSC_VHF) ? ' kHz' : '') + '.' : '';
  const out = skipped.filter((f) => f !== DSC_VHF || (driver !== 'airspyhf' && !(maxFreq > 0 && maxFreq < DSC_VHF)));
  if (out.length) msg += (msg ? ' ' : '') + name(out[0]) + (out.length > 1 ? ' and ' + (out.length - 1) + ' more' : '')
    + (half > 0 ? ' fall outside this radio’s ±' + (half / 1e6).toFixed(2) + ' MHz window — give them a profile of their own (another time of day).' : ' need the radio’s sample rate to place.');
  if (!added.length && !out.length) msg = 'Every DSC frequency this window can hear is already here.';
  return msg;
}

/** "13:00" from "12:00" and an offset in minutes — the server's local time beside the UTC times (the phone IS the server). */
export function bgLocal(hhmm: string, offsetMin: number): string {
  const m = /^(\d{1,2}):(\d{2})$/.exec(hhmm || '');
  if (!m) return '';
  const t = (((+m[1] * 60 + +m[2] + offsetMin) % 1440) + 1440) % 1440;
  return String(Math.floor(t / 60)).padStart(2, '0') + ':' + String(t % 60).padStart(2, '0');
}
/** "HH:MM" as typed, or null when it is not a time of day. */
export function bgTime(t: string): string | null {
  const m = /^(\d{1,2}):?(\d{2})$/.exec((t || '').trim());
  if (!m || +m[1] > 23 || +m[2] > 59) return null;
  return String(+m[1]).padStart(2, '0') + ':' + m[2];
}

/* ★★ WHAT THIS RADIO MAY DO IN THE BACKGROUND — by its driver, the rules vibeserver/main.cpp's save applies (the screen is
 *  drawn while the server is stopped, so there is no running radio to ask). AGENTS.md: a profile kind this radio cannot
 *  run is not offered. */
export function bgReach(driver: string, autoDs: boolean, directSampling: number) {
  const ismOk = driver !== 'airspyhf' && driver !== 'icom';
  const aisOk = driver !== 'airspyhf' && driver !== 'icom';
  const rtlLike = !['airspyhf', 'sdrplay', 'icom', 'hackrf', 'airspy', 'usrp'].includes(driver);
  const ndbOk = driver === 'airspyhf' || driver === 'sdrplay' || (rtlLike && (autoDs || directSampling > 0));
  return { ismOk, aisOk, ndbOk };
}
