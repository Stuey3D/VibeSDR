/**
 * amateurExplain.ts — EXPLAIN for EVERY AMATEUR MESSAGING MODE (beta98, Stuart 2026-11-28 on his XCover's band skimmer:
 * "explain/raw should apply to all amateur messaging modes including ft8 etc"). ONE module, read by the web page
 * (web/client/src/main.ts — the spots list, the band skimmer, the CW / RTTY / PSK boxes) and the app
 * (src/components/DecoderPanel.tsx). The EXPLAIN ↔ RAW key and its stored choice are the CW box's (vibe.cwPlain /
 * vibe_cw_plain) — one key, one setting, now for every amateur text: RAW is the message exactly as decoded.
 *
 *  - FT8 / FT4 / FT2 / FST4 / Q65 / MSK144 (the WSJT-X 77-bit message set): CQ and its modifiers (DX, TEST, a
 *    continent, a 3-figure reply frequency, POTA …), a reply with a locator, a signal report, R + report, RRR, RR73, 73,
 *    R + locator, ARRL Field Day, RTTY Roundup, the EU VHF contest exchange, the DXpedition (Fox) double message,
 *    nonstandard and hashed callsigns (<...>, <PJ4/K1ABC>), /P /M /MM /AM /R suffixes, telemetry, free text.
 *  - WSPR / FST4W beacons: the callsign, locator and power (dBm and watts), the hashed and compound forms, and the
 *    pico-balloon telemetry that rides in the callsign field.
 *  - JS8: heartbeats, @ALLCALL CQs, every directed command (SNR?, HEARING?, GRID, relay >, ACK …), the groups, compound
 *    frames, free text.
 *  - CW / RTTY / PSK / JTTY free text: cwVocab's plainEnglish (codes and Q-codes in plain words; callsigns, names and
 *    numbers as sent) — and a GARBLED line is left exactly as sent rather than half-translated (never guess).
 *
 * ★★ Sources: the message formats are the published protocol (Franke, Somerville & Taylor, "The FT4 and FT8
 *    Communication Protocols", QEX July/August 2020; the WSJT-X User Guide's message tables; the WSPR / JS8Call protocol
 *    descriptions), the contest exchanges the ARRL / CQ rules, the Q-codes ITU-R M.1172 (via cwVocab). Written here in
 *    our own words from those documents — no GPL code was copied (memory feedback_gpl_inspiration_never_copy).
 * ★ Pure, data-driven, no network: every table is below. UK English. Display only — nothing here is stored or sent.
 */
import { plainEnglish, looksLikeCallsign, cwTerm, CW_QSO_WORDS, type PlainOpts } from './cwVocab';
import { countryForCallsign } from '../services/callsignCountry';

// ── which modes ──────────────────────────────────────────────────────────────────────────────────────────────────────

export type ExplainFamily = 'ftx' | 'beacon' | 'js8' | 'text';

/** ★ The 77-bit WSJT-X message family (one grammar). */
export const FTX_MODES: readonly string[] = ['FT8', 'FT4', 'FT2', 'FST4', 'Q65', 'MSK144', 'JT65', 'JT9'];
/** ★ Beacon (WSPR-format) modes: callsign, locator, power. */
export const BEACON_MODES: readonly string[] = ['WSPR', 'FST4W'];
/** ★ Keyboard-to-keyboard text: the CW vocabulary applies. */
export const TEXT_MODES: readonly string[] = ['CW', 'RTTY', 'PSK', 'PSKW', 'QPSK', 'JTTY', 'MFSK', 'OLIVIA', 'CONTESTIA', 'THOR', 'HELL', 'MT63', 'DOMINOEX'];

/** The family a spot's mode belongs to ("PSK31" → text, "Q65-60A" → ftx), or null for a mode this does not read. */
export function explainFamily(mode: string): ExplainFamily | null {
  const m = String(mode || '').toUpperCase().trim();
  if (!m) return null;
  if (BEACON_MODES.includes(m)) return 'beacon';
  if (m === 'JS8' || m.startsWith('JS8')) return 'js8';
  if (FTX_MODES.includes(m) || FTX_MODES.some((f) => m.startsWith(f + '-') || (f !== 'FST4' && m.startsWith(f)))) return 'ftx';
  if (m.startsWith('FST4')) return 'ftx';
  if (TEXT_MODES.includes(m) || /^Q?PSK\d*/.test(m) || TEXT_MODES.some((t) => m.startsWith(t))) return 'text';
  return null;
}
/** True for every amateur mode EXPLAIN reads. */
export function isExplainMode(mode: string): boolean { return explainFamily(mode) !== null; }

// ── the tables ───────────────────────────────────────────────────────────────────────────────────────────────────────

/** ★ What a CQ's modifier asks for (WSJT-X "CQ xxx": up to four letters, or three figures). Said after the caller. */
export const CQ_MODIFIERS: Record<string, string> = {
  DX: 'is calling for long-distance (DX) contacts',
  TEST: 'is calling for contest contacts (a contest is on)',
  CONTEST: 'is calling for contest contacts (a contest is on)',
  FD: 'is calling for ARRL Field Day contacts',
  FIELD: 'is calling from the field (portable)',
  RU: 'is calling for ARRL RTTY Roundup contest contacts',
  WW: 'is calling for CQ World Wide contest contacts',
  WPX: 'is calling for CQ WPX contest contacts',
  NA: 'is calling for stations in North America only',
  SA: 'is calling for stations in South America only',
  EU: 'is calling for stations in Europe only',
  AS: 'is calling for stations in Asia only',
  AF: 'is calling for stations in Africa only',
  OC: 'is calling for stations in Oceania only',
  AN: 'is calling for stations in Antarctica only',
  JA: 'is calling for stations in Japan only',
  VK: 'is calling for stations in Australia only',
  USA: 'is calling for stations in the United States only',
  POTA: 'is calling from a park (Parks on the Air)',
  SOTA: 'is calling from a summit (Summits on the Air)',
  IOTA: 'is calling for Islands on the Air contacts',
  WWFF: 'is calling from a nature reserve (World Wide Flora and Fauna)',
  QRP: 'is calling, running low power (QRP)',
  BOTA: 'is calling from a beach (Beaches on the Air)',
  LOTA: 'is calling from a lighthouse (Lighthouses on the Air)',
};
export const CQ_PLAIN = 'is calling anyone for a contact (CQ)';

/** ★ Callsign suffixes (after the last "/"). */
export const CALL_SUFFIX: Record<string, string> = {
  P: 'portable', M: 'mobile', MM: 'maritime mobile — on a ship at sea', AM: 'aeronautical mobile — in an aircraft',
  R: 'a rover station', QRP: 'running low power', A: 'at an alternative address', LH: 'at a lighthouse',
};

/** ★ ARRL Field Day classes (the letter after the transmitter count). */
export const FD_CLASS: Record<string, string> = {
  A: 'a club or group station, portable', B: 'one or two operators, portable', C: 'a mobile station',
  D: 'a home station on mains power', E: 'a home station on emergency power', F: 'an Emergency Operations Centre',
};

/** ★ ARRL and RAC sections (Field Day's location field; the published ARRL section list). */
export const ARRL_SECTIONS: Record<string, string> = {
  CT: 'Connecticut', EMA: 'Eastern Massachusetts', ME: 'Maine', NH: 'New Hampshire', RI: 'Rhode Island', VT: 'Vermont',
  WMA: 'Western Massachusetts', ENY: 'Eastern New York', NLI: 'New York City and Long Island', NNJ: 'Northern New Jersey',
  NNY: 'Northern New York', SNJ: 'Southern New Jersey', WNY: 'Western New York', DE: 'Delaware', EPA: 'Eastern Pennsylvania',
  MDC: 'Maryland and DC', WPA: 'Western Pennsylvania', AL: 'Alabama', GA: 'Georgia', KY: 'Kentucky', NC: 'North Carolina',
  NFL: 'Northern Florida', SC: 'South Carolina', SFL: 'Southern Florida', WCF: 'West Central Florida', TN: 'Tennessee',
  VA: 'Virginia', PR: 'Puerto Rico', VI: 'US Virgin Islands', AR: 'Arkansas', LA: 'Louisiana', MS: 'Mississippi',
  NM: 'New Mexico', NTX: 'North Texas', OK: 'Oklahoma', STX: 'South Texas', WTX: 'West Texas', EB: 'East Bay',
  LAX: 'Los Angeles', ORG: 'Orange', SB: 'Santa Barbara', SCV: 'Santa Clara Valley', SDG: 'San Diego', SF: 'San Francisco',
  SJV: 'San Joaquin Valley', SV: 'Sacramento Valley', PAC: 'Pacific', AZ: 'Arizona', EWA: 'Eastern Washington', ID: 'Idaho',
  MT: 'Montana', NV: 'Nevada', OR: 'Oregon', UT: 'Utah', WWA: 'Western Washington', WY: 'Wyoming', AK: 'Alaska',
  MI: 'Michigan', OH: 'Ohio', WV: 'West Virginia', IL: 'Illinois', IN: 'Indiana', WI: 'Wisconsin', CO: 'Colorado',
  IA: 'Iowa', KS: 'Kansas', MN: 'Minnesota', MO: 'Missouri', NE: 'Nebraska', ND: 'North Dakota', SD: 'South Dakota',
  AB: 'Alberta', BC: 'British Columbia', GH: 'Golden Horseshoe', MB: 'Manitoba', NB: 'New Brunswick',
  NL: 'Newfoundland and Labrador', NS: 'Nova Scotia', ONE: 'Ontario East', ONN: 'Ontario North', ONS: 'Ontario South',
  PE: 'Prince Edward Island', QC: 'Quebec', SK: 'Saskatchewan', TER: 'the Canadian territories', DX: 'outside the US and Canada',
};

/** ★ RTTY Roundup's location: a US state or Canadian province (everyone else sends a serial number). */
export const STATES_PROVINCES: Record<string, string> = {
  AL: 'Alabama', AK: 'Alaska', AZ: 'Arizona', AR: 'Arkansas', CA: 'California', CO: 'Colorado', CT: 'Connecticut',
  DE: 'Delaware', DC: 'District of Columbia', FL: 'Florida', GA: 'Georgia', HI: 'Hawaii', ID: 'Idaho', IL: 'Illinois',
  IN: 'Indiana', IA: 'Iowa', KS: 'Kansas', KY: 'Kentucky', LA: 'Louisiana', ME: 'Maine', MD: 'Maryland',
  MA: 'Massachusetts', MI: 'Michigan', MN: 'Minnesota', MS: 'Mississippi', MO: 'Missouri', MT: 'Montana', NE: 'Nebraska',
  NV: 'Nevada', NH: 'New Hampshire', NJ: 'New Jersey', NM: 'New Mexico', NY: 'New York', NC: 'North Carolina',
  ND: 'North Dakota', OH: 'Ohio', OK: 'Oklahoma', OR: 'Oregon', PA: 'Pennsylvania', RI: 'Rhode Island',
  SC: 'South Carolina', SD: 'South Dakota', TN: 'Tennessee', TX: 'Texas', UT: 'Utah', VT: 'Vermont', VA: 'Virginia',
  WA: 'Washington', WV: 'West Virginia', WI: 'Wisconsin', WY: 'Wyoming',
  AB: 'Alberta', BC: 'British Columbia', MB: 'Manitoba', NB: 'New Brunswick', NL: 'Newfoundland and Labrador',
  NS: 'Nova Scotia', NT: 'the Northwest Territories', NU: 'Nunavut', ON: 'Ontario', PE: 'Prince Edward Island',
  QC: 'Quebec', SK: 'Saskatchewan', YT: 'Yukon',
};

/** ★ JS8's CQ wordings (the protocol's eight) — said after the caller. */
export const JS8_CQ: Record<string, string> = {
  'CQ CQ CQ': CQ_PLAIN, 'CQ CQ': CQ_PLAIN, CQ: CQ_PLAIN,
  'CQ DX': CQ_MODIFIERS.DX, 'CQ QRP': CQ_MODIFIERS.QRP, 'CQ CONTEST': CQ_MODIFIERS.CONTEST,
  'CQ FIELD': CQ_MODIFIERS.FIELD, 'CQ FD': CQ_MODIFIERS.FD,
};

/** ★ JS8's directed commands (the protocol's 32), longest first when matched. `{f}` = sender, `{t}` = addressee,
 *  `{n}` = the number that follows (a report in dB where marked). */
export const JS8_COMMANDS: { cmd: string; say: string; db?: boolean }[] = [
  { cmd: 'HEARTBEAT SNR', say: '{f} answers {t}\'s heartbeat: heard here at {n}', db: true },
  { cmd: 'QUERY MSGS', say: '{f} asks {t} whether it has messages waiting' },
  { cmd: 'QUERY CALL', say: '{f} asks {t} whether it can hear a station' },
  { cmd: 'MSG TO:', say: '{f} asks {t} to store a message for another station' },
  { cmd: 'HW CPY?', say: '{f} asks {t} how it copies (how well it is received)' },
  { cmd: 'DIT DIT', say: '{f} sends {t} "dit dit" (a friendly hello or goodbye)' },
  { cmd: 'HEARING?', say: '{f} asks {t} which stations it can hear' },
  { cmd: 'HEARING', say: '{f} tells {t} the stations it can hear' },
  { cmd: 'STATUS?', say: '{f} asks {t} for its status' },
  { cmd: 'STATUS', say: '{f} sends {t} its status' },
  { cmd: 'GRID?', say: '{f} asks {t} for its locator' },
  { cmd: 'GRID', say: '{f} gives {t} its locator' },
  { cmd: 'INFO?', say: '{f} asks {t} for its station information' },
  { cmd: 'INFO', say: '{f} sends {t} its station information' },
  { cmd: 'SNR?', say: '{f} asks {t} how strong its signal is' },
  { cmd: 'SNR', say: '{f} tells {t}: your signal here is {n}', db: true },
  { cmd: 'QSL?', say: '{f} asks {t} to confirm (QSL?)' },
  { cmd: 'QSL', say: '{f} confirms to {t} (QSL)' },
  { cmd: 'AGN?', say: '{f} asks {t} to send that again' },
  { cmd: 'NACK', say: '{f} tells {t}: not received (NACK)' },
  { cmd: 'ACK', say: '{f} tells {t}: received (ACK)' },
  { cmd: 'MSG', say: '{f} sends {t} a message to store' },
  { cmd: 'QUERY', say: '{f} sends {t} a query' },
  { cmd: 'CMD', say: '{f} sends {t} a command' },
  { cmd: 'FB', say: '{f} tells {t}: fine business (excellent)' },
  { cmd: 'SK', say: '{f} tells {t}: end of contact (SK)' },
  { cmd: 'RR', say: '{f} tells {t}: roger, received' },
  { cmd: 'NO', say: '{f} tells {t}: no' },
  { cmd: 'YES', say: '{f} tells {t}: yes' },
  { cmd: '73', say: '{f} sends {t} best regards (73)' },
];

/** ★ JS8 groups (the protocol's own @ names) — the ones that need words; any other is "the @X group". */
export const JS8_GROUPS: Record<string, string> = {
  '@ALLCALL': 'all stations', '@JS8NET': 'the JS8 net', '@CQ': 'anyone (CQ)', '@HB': 'anyone (heartbeat)',
  '@DX/NA': 'long-distance stations in North America', '@DX/SA': 'long-distance stations in South America',
  '@DX/EU': 'long-distance stations in Europe', '@DX/AS': 'long-distance stations in Asia',
  '@DX/AF': 'long-distance stations in Africa', '@DX/OC': 'long-distance stations in Oceania',
  '@DX/AN': 'long-distance stations in Antarctica',
  '@REGION/1': 'stations in IARU Region 1 (Europe, Africa, the Middle East)', '@REGION/2': 'stations in IARU Region 2 (the Americas)',
  '@REGION/3': 'stations in IARU Region 3 (Asia-Pacific)',
  '@APRSIS': 'the APRS internet gateway (APRS-IS)', '@RAGCHEW': 'stations wanting a chat', '@EMCOMM': 'emergency communications stations',
  '@ARES': 'ARES (the US amateur emergency service)', '@RAYNET': 'RAYNET (the UK amateur emergency network)',
  '@SKYWARN': 'SKYWARN weather spotters', '@QSOPARTY': 'QSO party stations', '@CONTEST': 'contest stations',
  '@FIELDDAY': 'Field Day stations', '@SOTA': 'Summits on the Air stations', '@IOTA': 'Islands on the Air stations',
  '@POTA': 'Parks on the Air stations', '@QRP': 'low-power (QRP) stations', '@QRO': 'high-power stations',
  '@NTS': 'the National Traffic System', '@MARS': 'MARS stations', '@AMRRON': 'AmRRON stations', '@RACES': 'RACES stations',
};

/** What a skimmer said the station was doing (the spot's `how`). */
export const HOW_SAY: Record<string, string> = {
  CQ: '{c} was calling anyone for a contact (CQ)',
  TEST: '{c} was calling in a contest (CQ TEST)',
  DE: '{c} identified itself ("DE {c}" = "this is {c}")',
  QSO: '{c} was in a contact (QSO) with another station',
};

// ── tokens ───────────────────────────────────────────────────────────────────────────────────────────────────────────

const GRID4 = /^[A-R]{2}[0-9]{2}$/;
const GRID6 = /^[A-R]{2}[0-9]{2}[A-X]{2}$/;
const REPORT = /^[+-][0-9]{1,2}$/;
const R_REPORT = /^R[+-][0-9]{1,2}$/;
const isGrid = (t: string) => t !== 'RR73' && (GRID4.test(t) || GRID6.test(t));
const isHashed = (t: string) => /^<[^<>]*>$/.test(t);

/** A callsign as the WSJT-X grammar carries it: a standard call, a compound (PJ4/K1ABC, G4ABC/P), or hashed (<...>). */
export function isCallToken(t: string): boolean {
  if (isHashed(t)) return true;
  if (!t || t.length > 13 || isGrid(t) || t === 'RR73' || t === 'RRR' || /^[0-9]+$/.test(t)) return false;
  if (!/^[A-Z0-9/]+$/.test(t) || !/[0-9]/.test(t) || !/[A-Z]/.test(t)) return false;
  const parts = t.split('/');
  if (parts.length > 3 || parts.some((p) => !p)) return false;
  let base = parts[0];
  for (const p of parts) if (p.length > base.length) base = p;
  // the base ends in a letter (DL9ET, YW18FIFA) — a locator or a number never does
  return /^[A-Z0-9]{1,4}[0-9][A-Z0-9]*[A-Z]$/.test(base) && base.length >= 3;
}

/** "-07" → "−7 dB", "+03" → "+3 dB". */
export function dbText(r: string): string {
  const n = parseInt(r, 10);
  if (!Number.isFinite(n)) return r;
  return n === 0 ? '0 dB' : n < 0 ? `−${-n} dB` : `+${n} dB`;
}

/** dBm → "5 W", "200 mW", "1 kW" (two significant figures, trailing zeros dropped). */
export function dbmToWatts(dbm: number): string {
  const w = Math.pow(10, (dbm - 30) / 10);
  const sig = (x: number) => String(Number(x.toPrecision(2)));
  if (w >= 1000) return `${sig(w / 1000)} kW`;
  if (w >= 1) return `${sig(w)} W`;
  if (w >= 0.001) return `${sig(w * 1000)} mW`;
  return `${sig(w * 1e6)} µW`;
}

/** A country name as prose ("the Netherlands", "Northern Ireland"). */
export function countryProse(c: string): string {
  let s = c.replace(/\s*\(ext\)$/, '').replace(/^N\.Ireland$/, 'Northern Ireland').replace(/^Fr\. /, 'French ')
    .replace(/^St\. /, 'St ');
  if (/^(Netherlands|Philippines|Isle of Man|Gambia|Czech Republic|Dominican Republic|United .*|.* Islands)$/.test(s)) s = 'the ' + s;
  return s;
}

export interface CallInfo {
  /** The call as it is said ("an unidentified station" for an unresolved hash). */
  name: string;
  /** Its country in prose ('' unknown). */
  country: string;
  /** What its prefix / suffix says ("portable", "operating from …"), '' none. */
  notes: string[];
}

/** Who a callsign is: its country (our prefix table), what a /P or a PJ4/ says, a hashed call said for what it is. */
export function describeCall(raw: string, countryOf: (c: string) => string = countryForCallsign): CallInfo {
  const t = raw.trim().toUpperCase();
  if (isHashed(t)) {
    const inner = t.slice(1, -1).trim();
    if (!inner || /^\.+$/.test(inner)) return { name: 'an unidentified station', country: '', notes: ['its callsign was sent as a short code this receiver has not yet heard in full'] };
    return describeCall(inner, countryOf);
  }
  const parts = t.split('/');
  const notes: string[] = [];
  let base = parts[0], prefix = '';
  if (parts.length >= 2) {
    // the longest part is the home call; a shorter part BEFORE it is where it is operating from; after it, a suffix
    let bi = 0;
    for (let i = 1; i < parts.length; i++) if (parts[i].length > parts[bi].length) bi = i;
    base = parts[bi];
    if (bi > 0) prefix = parts.slice(0, bi).join('/');
    for (const s of parts.slice(bi + 1)) {
      if (CALL_SUFFIX[s]) notes.push(CALL_SUFFIX[s]);
      else if (/^[0-9]$/.test(s)) notes.push(`in call area ${s}`);
      else if (s) notes.push(`operating as /${s}`);
    }
  }
  let country = '';
  if (prefix) {
    // ★ only a prefix the table really knows: "KH1" falling back to plain "K" (the United States) would misplace a
    //   DXpedition — a two-character "W4" / "K1" is the same country as its letter, anything longer must match itself
    const pc = countryOf(prefix) || countryOf(prefix + '1A');
    const loose = prefix.length > 2 && pc && pc === countryOf(prefix[0]);
    country = pc && !loose ? countryProse(pc) : '';
    notes.unshift(country ? `operating from ${country}` : `operating under the ${prefix} prefix`);
  } else {
    const c = countryOf(base);
    country = c ? countryProse(c) : '';
  }
  return { name: t, country, notes };
}

/** "LA1AAA in Norway (JO49)", "G4ABC/P (portable) in England", "an unidentified station (…)". */
export function whoText(call: string, grid?: string, countryOf?: (c: string) => string): string {
  const d = describeCall(call, countryOf);
  const abroad = d.notes.length > 0 && /^operating (from|under) /.test(d.notes[0]);
  if (d.country && !abroad) return d.name + (d.notes.length ? ` (${d.notes.join(', ')})` : '') + ` in ${d.country}` + (grid ? ` (${grid})` : '');
  const inner = [...d.notes, grid].filter(Boolean);
  return d.name + (inner.length ? ` (${inner.join(', ')})` : '');
}
/** The addressee: just the call (an unresolved hash said as such). */
function toText(call: string): string {
  const c = call.trim().toUpperCase();
  if (isHashed(c)) { const inner = c.slice(1, -1).trim(); return !inner || /^\.+$/.test(inner) ? 'an unidentified station' : inner; }
  return c;
}
const cap = (s: string) => (s ? s[0].toUpperCase() + s.slice(1) : s);
const end = (s: string) => (/[.!?]$/.test(s) ? s : s + '.');

// ── FT8 / FT4 / FT2 / FST4 / Q65 / MSK144 ───────────────────────────────────────────────────────────────────────────

/** ★ The exchange after "TO FROM": everything a 77-bit message can carry there. */
function ftxExchange(to: string, from: string, ex: string[], cOf?: (c: string) => string): string | null {
  const T = toText(to), F = whoText(from, undefined, cOf);
  if (!ex.length) return `${F} calls ${T}.`;
  if (ex.length === 1) {
    const x = ex[0];
    if (isGrid(x)) return `${whoText(from, x, cOf)} answers ${T}.`;
    if (REPORT.test(x)) return `${F} gives ${T} a signal report of ${dbText(x)}.`;
    if (R_REPORT.test(x)) return `${F} tells ${T}: roger, report received — and ${T}'s signal here is ${dbText(x.slice(1))}.`;
    if (x === 'RRR') return `${F} tells ${T}: roger, everything received.`;
    if (x === 'RR73') return `${F} tells ${T}: roger, everything received, best regards (73) — the contact is complete.`;
    if (x === '73') return `${F} sends ${T} best regards (73) — the contact is over.`;
  }
  let i = 0, roger = false;
  if (ex[0] === 'R') { roger = true; i = 1; }
  const rest = ex.slice(i);
  const ack = roger ? ' and confirms theirs (roger)' : '';
  // R + locator (the EU VHF / standard "R grid" form)
  if (roger && rest.length === 1 && isGrid(rest[0])) return `${F} tells ${T}: roger — locator ${rest[0]}.`;
  // ARRL Field Day: "6A WI"
  if (rest.length === 2 && /^[0-9]{1,2}[A-F]$/.test(rest[0]) && ARRL_SECTIONS[rest[1]]) {
    const n = parseInt(rest[0], 10), k = rest[0].slice(-1);
    return `${F} gives ${T} the Field Day exchange${ack}: class ${rest[0]} (${n} transmitter${n === 1 ? '' : 's'}, ${FD_CLASS[k]}), section ${rest[1]} (${ARRL_SECTIONS[rest[1]]}).`;
  }
  // RTTY Roundup: "579 WI" / "559 0013"
  if (rest.length === 2 && /^5[2-9]9$/.test(rest[0]) && (STATES_PROVINCES[rest[1]] || /^[0-9]{1,4}$/.test(rest[1]))) {
    const where = STATES_PROVINCES[rest[1]] ? `${rest[1]} (${STATES_PROVINCES[rest[1]]})` : `serial number ${rest[1]}`;
    return `${F} gives ${T} the RTTY Roundup exchange${ack}: report ${rest[0]}, ${where}.`;
  }
  // EU VHF contest: "570007 JO22DB" = report 57, serial 0007, six-character locator
  if (rest.length === 2 && /^5[2-9][0-9]{4}$/.test(rest[0]) && GRID6.test(rest[1])) {
    return `${F} gives ${T} the VHF contest exchange${ack}: report ${rest[0].slice(0, 2)}, serial number ${rest[0].slice(2)}, locator ${rest[1]}.`;
  }
  return null;
}

function explainFtxCore(s: string, cOf?: (c: string) => string): string | null {
  const t = s.split(' ').filter(Boolean);
  if (!t.length) return null;
  // telemetry: up to 18 hex digits, one token
  if (t.length === 1 && /^[0-9A-F]{6,18}$/.test(t[0]) && /[0-9]/.test(t[0]) && !isCallToken(t[0])) {
    return `Telemetry: ${t[0].length} hexadecimal digits of data (not a contact message).`;
  }
  if (t[0] === 'CQ' || t[0] === 'QRZ' || t[0] === 'DE') {
    const rest = t.slice(1);
    let mod = '';
    if (t[0] === 'CQ' && rest.length >= 2 && !isCallToken(rest[0]) && (/^[0-9]{3}$/.test(rest[0]) || /^[A-Z]{1,4}$/.test(rest[0]))) mod = rest.shift()!;
    if (!rest.length || !isCallToken(rest[0])) return null;
    const call = rest[0];
    const grid = rest[1];
    if (rest.length > 2 || (grid !== undefined && !isGrid(grid))) return null;
    const who = whoText(call, grid, cOf);
    if (t[0] === 'QRZ') return `${cap(who)} asks who is calling (QRZ?).`;
    if (t[0] === 'DE') return `This is ${who}.`;
    const pred = !mod ? CQ_PLAIN
      : CQ_MODIFIERS[mod] ?? (/^[0-9]{3}$/.test(mod)
        ? `is calling, and will listen for replies on the frequency ending .${mod} MHz`
        : `is calling only for "${mod}" stations (a directed CQ)`);
    return `${cap(who)} ${pred}.`;
  }
  if (t.length >= 2 && isCallToken(t[0]) && isCallToken(t[1])) {
    const r = ftxExchange(t[0], t[1], t.slice(2), cOf);
    return r ? cap(r) : null;
  }
  return null;
}

/** ★ One FT8-family message in plain English, or null when it is not one this grammar reads. */
export function explainFtx(msg: string, countryOf?: (c: string) => string): string | null {
  let s = String(msg || '').toUpperCase().replace(/\s+/g, ' ').trim();
  s = s.replace(/ A[0-9]$/, '').replace(/ ?\?$/, '').trim();   // WSJT-X's a-priori / low-confidence marks
  if (!s) return null;
  if (s.includes(';')) {
    const [a, b] = s.split(';').map((x) => x.trim());
    if (a === 'TU') { const r = explainFtxCore(b, countryOf); return r ? `Thank you for the last contact. ${r}` : null; }
    const at = a.split(' '), bt = b.split(' ');
    // DXpedition (Fox): "K1ABC RR73; W9XYZ <KH1/KH7Z> -08"
    if (at.length === 2 && bt.length === 3 && isCallToken(at[0]) && at[1] === 'RR73' && isCallToken(bt[0]) && isCallToken(bt[1]) && REPORT.test(bt[2])) {
      return `${cap(whoText(bt[1], undefined, countryOf))}, a DXpedition working two stations at once, tells ${toText(at[0])}: roger, best regards (RR73) — contact complete; and gives ${toText(bt[0])} a signal report of ${dbText(bt[2])}.`;
    }
    return null;
  }
  return explainFtxCore(s, countryOf);
}

// ── WSPR / FST4W ─────────────────────────────────────────────────────────────────────────────────────────────────────

/** ★ A WSPR-format beacon message: "K1ABC FN42 37", "PJ4/K1ABC 37", "<PJ4/K1ABC> FK52UD 37". */
export function explainBeacon(msg: string, mode = 'WSPR', countryOf?: (c: string) => string): string | null {
  const t = String(msg || '').toUpperCase().replace(/\s+/g, ' ').trim().split(' ').filter(Boolean);
  if (t.length < 2 || t.length > 3) return null;
  const dbmTok = t[t.length - 1];
  if (!/^[0-9]{1,2}$/.test(dbmTok)) return null;
  const dbm = parseInt(dbmTok, 10);
  if (dbm > 60) return null;
  const call = t[0], grid = t.length === 3 ? t[1] : undefined;
  if (grid !== undefined && !isGrid(grid)) return null;
  const power = `${dbm} dBm (${dbmToWatts(dbm)})`;
  const m = String(mode || 'WSPR').toUpperCase().startsWith('FST4W') ? 'an FST4W' : 'a WSPR';
  // ★ Pico-balloon telemetry rides in the callsign field: a "call" starting 0, 1 or Q with a figure third is no
  //   allocated callsign (ITU: no prefix begins 0, 1 or Q) — say what it probably is, never decode beyond that.
  if (/^[01Q][A-Z0-9][0-9][A-Z0-9]{1,3}$/.test(call) && !/^1A/.test(call)) {   // ★ 1A0KM is a real station (SMOM)
    return `Probably pico-balloon telemetry: "${call}" is not an issued callsign format — a balloon tracker hides its data in the callsign, locator${grid ? ` (${grid})` : ''} and power (${dbm} dBm = ${dbmToWatts(dbm)}) fields.`;
  }
  if (!isCallToken(call)) return null;
  return `${cap(whoText(call, grid, countryOf))} is ${m} beacon (an automatic signal for testing propagation), transmitting ${power}.`;
}

// ── JS8 ──────────────────────────────────────────────────────────────────────────────────────────────────────────────

const JS8_CMDS_SORTED = [...JS8_COMMANDS].sort((a, b) => b.cmd.length - a.cmd.length);
function js8To(t: string): string {
  if (t.startsWith('@')) return JS8_GROUPS[t] ?? `the ${t} group`;
  return toText(t);
}
function js8Cmd(from: string, to: string, body: string): string | null {
  const b = body.trim();
  if (!b) return `${from} calls ${to}.`;
  for (const c of JS8_CMDS_SORTED) {
    if (b === c.cmd || b.startsWith(c.cmd + ' ')) {
      const n = b.slice(c.cmd.length).trim();
      if (c.db && !REPORT.test(n)) continue;
      const num = c.db ? dbText(n) : n;
      let s = c.say.replace('{f}', from).replace('{t}', to).replace('{n}', num);
      if (!c.say.includes('{n}') && n) s += ` — "${n}"`;
      return end(cap(s));
    }
  }
  return null;
}

/** ★ A JS8 frame as the server writes it ("G4ABC: @ALLCALL CQ CQ CQ IO92 (Normal)", "G4ABC: M0XYZ SNR -12"). */
export function explainJs8(msg: string, countryOf?: (c: string) => string): string | null {
  let s = String(msg || '').replace(/\s+/g, ' ').trim();
  let sub = '';
  const sm = /\s\((Normal|Fast|Turbo|Slow|Ultra)\)$/i.exec(s);
  if (sm) { sub = sm[1][0].toUpperCase() + sm[1].slice(1).toLowerCase(); s = s.slice(0, sm.index).trim(); }
  s = s.toUpperCase();
  const tail = sub ? ` (JS8 ${sub} speed)` : '';
  const say = (x: string | null) => (x ? end(x).replace(/\.$/, '') + tail + '.' : null);
  const m = /^([A-Z0-9/]+):\s*(.*)$/.exec(s);
  if (m) {
    const from = m[1], body = m[2].trim();
    if (!isCallToken(from)) return null;
    if (!body) return say(`${cap(whoText(from, undefined, countryOf))} identifies itself`);
    if (isGrid(body)) return say(`${cap(whoText(from, body, countryOf))} identifies itself with its locator`);
    const cq = /^@ALLCALL (CQ(?: [A-Z]+){0,2}?)(?: ([A-R]{2}[0-9]{2}(?:[A-X]{2})?))?$/.exec(body);
    if (cq && JS8_CQ[cq[1]]) return say(`${cap(whoText(from, cq[2], countryOf))} ${JS8_CQ[cq[1]]} — to all stations`);
    const hb = /^@HB HEARTBEAT(?: ([A-R]{2}[0-9]{2}(?:[A-X]{2})?))?$/.exec(body);
    if (hb) return say(`${cap(whoText(from, hb[1], countryOf))} sends a heartbeat — an automatic "I am on the air and listening"`);
    const d = /^(@?[A-Z0-9/]+)(>)?(?: (.*))?$/.exec(body);
    if (d && (d[1].startsWith('@') || isCallToken(d[1]))) {
      const to = js8To(d[1]);
      if (d[2]) return say(`${from} asks ${to} to relay (pass on) a message${d[3] ? `: "${d[3]}"` : ''}`);
      const r = js8Cmd(from, to, d[3] ?? '');
      if (r) return say(r);
    }
    return null;
  }
  // a compound frame with a command and no addressee ("G4ABC/P SNR -12")
  const c = /^([A-Z0-9/]+) (.+)$/.exec(s);
  if (c && isCallToken(c[1])) {
    for (const k of JS8_CMDS_SORTED) {
      if (c[2] === k.cmd || c[2].startsWith(k.cmd + ' ')) {
        const n = c[2].slice(k.cmd.length).trim();
        if (k.db && REPORT.test(n)) return say(`${cap(whoText(c[1], undefined, countryOf))} reports a signal heard at ${dbText(n)} (${k.cmd})`);
        return say(`${cap(whoText(c[1], undefined, countryOf))} sends "${c[2]}"`);
      }
    }
  }
  return null;
}

// ── free text (CW / RTTY / PSK / JTTY, and the FT8 family's 13-character free text) ───────────────────────────────

const QSO_WORDS = new Set(CW_QSO_WORDS);
/** ★ A line the decoder garbled — mostly single letters and fragments nothing recognises. Left exactly as sent: a
 *  half-translated garble reads as a message it never was. */
export function isGarbled(line: string): boolean {
  const w = line.toUpperCase().split(/\s+/).filter(Boolean);
  if (w.length < 4) return false;
  let known = 0, singles = 0;
  for (const x of w) {
    const b = x.replace(/[?.,!]+$/, '');
    if (b.length === 1 && !/^[KR0-9=+(]$/.test(b)) singles++;
    if (cwTerm(b) || looksLikeCallsign(b) || /^[0-9]+$/.test(b) || QSO_WORDS.has(b) || (b.length >= 4 && /^[A-Z]+$/.test(b) && /[AEIOU]/.test(b))) known++;
  }
  return known / w.length < 0.35 || singles / w.length > 0.4;
}

/** ★ Free text read through cwVocab (codes in plain words; callsigns, names, numbers as sent); garbled lines as sent. */
export function explainFreeText(text: string, opts?: PlainOpts): string {
  // ★★ b101 RTTY (opts.teleprinter): codes only as whole words, lines only when they read as text (cwVocab plainEnglish)
  return String(text || '').split('\n').map((line) => (isGarbled(line) ? line : plainEnglish(line, opts))).join('\n');
}
/** ★★ b101 RTTY is read as a teleprinter's text (cwVocab plainEnglish's teleprinter rules). */
export function isTeleprinterMode(mode: string | undefined): boolean { return /^RTTY/i.test(String(mode || '').trim()); }

// ── the entry points ─────────────────────────────────────────────────────────────────────────────────────────────────

/** ★★ A decoded amateur message in plain English. '' when there is no message. Structured modes fall back to free text
 *  when a message is not one of the protocol's forms (FT8's free text: "TNX BOB 73 GL"). */
export function explainMessage(mode: string, msg: string, countryOf?: (c: string) => string): string {
  const m = String(msg || '').trim();
  if (!m) return '';
  const fam = explainFamily(mode) ?? 'ftx';   // ★ an unknown mode with a message (UberSDR's) — try the FT8 grammar first
  const tp = isTeleprinterMode(mode) ? { teleprinter: true } : undefined;
  if (fam === 'text') return explainFreeText(m, tp);
  const structured = fam === 'beacon' ? explainBeacon(m, mode, countryOf)
    : fam === 'js8' ? (explainJs8(m, countryOf) ?? (() => { const f = explainFreeText(m.replace(/\s\((Normal|Fast|Turbo|Slow|Ultra)\)$/i, '')); return `Free text: ${f}`; })())
    : explainFtx(m, countryOf);
  if (structured) return structured;
  if (fam === 'beacon') return '';
  const f = explainFreeText(m.toUpperCase(), tp);
  return f === m.toUpperCase() ? `Free text, as typed: ${m}` : `Free text: ${f}`;
}

/** ★ What a skimmer said the station was doing, for a spot with no message (PSK / JTTY / CW's `how`). '' when none. */
export function explainHow(how: string | undefined, call: string): string {
  const h = String(how || '').toUpperCase().trim();
  const s = HOW_SAY[h];
  if (!s || !call) return '';
  return cap(s.split('{c}').join(call.trim().toUpperCase())) + '.';
}

/** ★★ A spot row's EXPLAIN line: its message (or a skimmer's text), else what the skimmer said it was doing. */
export function explainSpot(sp: { mode: string; msg?: string; how?: string; callsign?: string; call?: string }, text?: string,
                            countryOf?: (c: string) => string): string {
  const t = (text ?? sp.msg ?? '').trim();
  if (t) return explainMessage(sp.mode, t, countryOf);
  return explainHow(sp.how, sp.callsign ?? sp.call ?? '');
}

/** ★ Whether to show the RAW line under an explanation ("keeping the original visible"): when they differ. */
export function showRawUnder(raw: string, explained: string): boolean {
  return !!raw.trim() && !!explained.trim() && raw.trim() !== explained.trim();
}
