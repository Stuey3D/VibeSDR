/* ★★★ beta96 b96-setupux THE SERVER SCREEN IN SECTIONS (Stuart 11-26) — the rules, pure, so scripts/test_setup_sections.ts
 *  proves them without a phone.
 *
 *  "Made for the Sony TV: scrolling the long screen with a remote took ages." Every block of ServerModeScreen is a section:
 *  a header (title + one line saying what it is set to now), closed by default, remembered per device (AsyncStorage
 *  SECTIONS_KEY), OPEN ALL / CLOSE ALL at the top. A section holding something the owner MUST set shows its header RED
 *  with "!" and the reason, opens by itself, and clears live — and once the owner has fixed it, it stays open under their
 *  hands until they close it.
 *
 *  ★★ STUART'S ORDER, the same as the Setup page's (vibe_setup_page.h; scripts/test-setup-order.mjs), in beta98's GROUPS
 *    (SERVER_GROUPS / RADIO_GROUPS below):
 *    server (b100): THIS SERVER name, admin password + PIN, web client, protocol, battery · PERFORMANCE benchmark, decoders at
 *            once, CPU priority, frame rate, audio · NETWORKING · SHARING & MAPS location, maps and gallery, … · FOR LISTENERS … landing message;
 *    radio (b100):  BASICS name, operating mode, listeners, antenna · HARDWARE & DISPLAY rate + zoom detail + gain + notches,
 *            gain limits, impulse noise blanker, FM defaults, where listeners may tune · DECODERS & BACKGROUND modes, raw IQ,
 *            background decoding · LISTENER OPTIONS where new listeners land, time limit + VFO A/B · POWER.
 *  ★ A key not in the list is drawn AFTER the listed ones, in the order it was given — so a section another branch adds
 *    (b96-serverchoice's device password) is never lost, only placed; adding its key here puts it where it belongs. */

export type SectionGroup = 'server' | 'radio';

/** ★★★ b96-serverchoice HOOK: 'devicePassword' is the slot for the device-only "Change admin password / PIN" section —
 *  ServerModeScreen renders `serverChoiceSections.devicePassword` there when that branch provides it. */
/* ══ ★★★ beta98 b98-setup-groups THE SECTIONS IN GROUPS (Stuart 11-28, the Pi 500's Setup page: "needs options grouping such as
 *  reverse proxy, mDNS, advertise on vibesdr — these go under networking"). A group is a heading with its sections beneath;
 *  each section keeps its own header, line and open/closed memory. The SAME names in the SAME order as the web Setup page's
 *  `.setGrp` headings (vibe_setup_page.h; scripts/test-setup-order.mjs compares the two lists). A group with no section drawn
 *  here draws no heading — the app has a Security group the page does not (its admin password is set at first setup), the
 *  page's SSH / Wi-Fi / radio order are its own. The ORDER lists below are these groups, flattened. */
export type SetupGroup = { id: string; title: string; keys: readonly string[] };
export const SERVER_GROUPS: readonly SetupGroup[] = [
  // ★★★ b100 (Stuart 11-30: "Server name and admin password always at the top"; "… Performance · Networking · sharing · and
  //    finally the landing screen message") — the Setup page's order. SECURITY joined THIS SERVER (the admin password at the
  //    top); the benchmark, the decoder limits, the CPU priority and the machine's frame rate are PERFORMANCE; the location
  //    opens SHARING & MAPS; the landing screen message is last.
  //    ★ b100 later: "Setup admin password, now do you want to show the client or restrict it to app only, then the performance
  //      including compressed audio etc" — the web client straight after the password, the audio in PERFORMANCE
  { id: 'this-server', title: 'This server',    keys: ['serverName', 'devicePassword', 'security', 'webClient', 'protocol', 'battery'] },
  { id: 'performance', title: 'Performance',    keys: ['bench', 'decoders', 'bgPriority', 'frameRate', 'audio'] },
  // ★★ b100 'connections' = the Setup page's CONNECTIONS card: the trusted proxies and the per-browser rule, one section
  { id: 'networking',  title: 'Networking',     keys: ['network', 'connections'] },
  // ★★★ b100 'mapsGallery' = the Setup page's MAPS AND GALLERY (gallery storage first, the air & sea map viewers, the landing
  //    screen); the community map its own section, straight above the aircraft feeds / ADS-B and PSK Reporter
  { id: 'sharing',     title: 'Sharing & maps', keys: ['location', 'mapsGallery', 'community', 'aircraftFeeds', 'adsbFeed', 'pskr'] },
  { id: 'listeners',   title: 'For listeners',  keys: ['eibi', 'landingMsg'] },
];
export const RADIO_GROUPS: readonly SetupGroup[] = [
  // ★★★ b100 (Stuart 11-30) ONE FLOW: "Hardware/SDR Display settings · Decoders/Background work · Listener settings … sample rate,
  //    frame rate, spectrum sharpness, gain, allowed/blocked bands, allowed/blocked modes, background decoding, I want my
  //    listeners to land on a map for instance, then they have 30 mins". 'hardware' carries the zoom detail now.
  { id: 'basics',      title: 'Basics',                keys: ['name', 'opMode', 'listeners', 'antenna'] },
  { id: 'hardware',    title: 'Hardware & display',    keys: ['hardware', 'gainLimits', 'nb', 'fmDefaults', 'whereTune'] },
  { id: 'modes',       title: 'Decoders & background', keys: ['modes', 'rawIq', 'background'] },
  { id: 'listeners',   title: 'Listener options',      keys: ['landing', 'timeLimit'] },
  { id: 'power',       title: 'Power',                 keys: ['power', 'idle', 'dropout'] },
];
/** A section no group names (another branch's new one): drawn last, under this heading, never lost. */
export const OTHER_GROUP: SetupGroup = { id: 'other', title: 'More', keys: [] };

export const SERVER_ORDER: readonly string[] = SERVER_GROUPS.flatMap((g) => g.keys);
export const RADIO_ORDER: readonly string[] = RADIO_GROUPS.flatMap((g) => g.keys);

/** The sections in their groups, Stuart's order inside each; empty groups left out; unknown keys in OTHER_GROUP, as given. */
export function groupSections<T extends { key: string }>(list: T[], groups: readonly SetupGroup[]): Array<{ group: SetupGroup; items: T[] }> {
  const order = groups.flatMap((g) => g.keys);
  const sorted = orderSections(list, order);
  const out = groups.map((g) => ({ group: g, items: sorted.filter((s) => g.keys.includes(s.key)) }));
  const rest = sorted.filter((s) => !order.includes(s.key));
  if (rest.length) out.push({ group: OTHER_GROUP, items: rest });
  return out.filter((x) => x.items.length > 0);
}

export const SECTIONS_KEY = 'vs_setup_sections';

/** Stuart's order; unknown keys after, as given (stable). */
export function orderSections<T extends { key: string }>(list: T[], order: readonly string[]): T[] {
  const at = (k: string) => { const i = order.indexOf(k); return i < 0 ? order.length : i; };
  return list.map((s, i) => ({ s, i })).sort((a, b) => (at(a.s.key) - at(b.s.key)) || (a.i - b.i)).map((x) => x.s);
}

/** The saved open/closed map — anything unreadable is "nothing saved" (every section closed). */
export function parseStored(json: string | null | undefined): Record<string, number> {
  if (!json) return {};
  try {
    const j = JSON.parse(json);
    if (!j || typeof j !== 'object' || Array.isArray(j)) return {};
    const out: Record<string, number> = {};
    for (const [k, v] of Object.entries(j)) if (v === 0 || v === 1) out[k] = v;
    return out;
  } catch { return {}; }
}

export type SectionMemo = {
  stored: Record<string, number>;      // the owner's choice per section, remembered (1 open, 0 closed, absent = closed)
  dismissed: Record<string, string>;   // a red section closed by hand: the reason it was red when they did
  stay: Record<string, boolean>;       // its "!" cleared while it was open: it stays open until they close it
};
export const EMPTY_MEMO: SectionMemo = { stored: {}, dismissed: {}, stay: {} };

/** Is this section open? Remembered open · kept open after its "!" cleared · red (unless closed by hand while red for
 *  this same reason). */
export function sectionOpen(m: SectionMemo, key: string, must: string): boolean {
  if (m.stored[key] === 1) return true;
  if (m.stay[key]) return true;
  return !!must && m.dismissed[key] !== must;
}

/** A header pressed: flip it, remember the choice; closing a red one dismisses that reason only. */
export function toggleSection(m: SectionMemo, key: string, must: string): SectionMemo {
  const open = !sectionOpen(m, key, must);
  const stay = { ...m.stay }; delete stay[key];
  const dismissed = { ...m.dismissed };
  if (!open && must) dismissed[key] = must;
  return { stored: { ...m.stored, [key]: open ? 1 : 0 }, dismissed, stay };
}

/** OPEN ALL / CLOSE ALL over the sections shown. */
export function setAllSections(m: SectionMemo, items: { key: string; must: string }[], open: boolean): SectionMemo {
  const stored = { ...m.stored }, dismissed = { ...m.dismissed }, stay = { ...m.stay };
  for (const it of items) {
    stored[it.key] = open ? 1 : 0;
    delete stay[it.key];
    if (!open && it.must) dismissed[it.key] = it.must;
  }
  return { stored, dismissed, stay };
}

/** The "!" cleared while the section was open: keep it open (never snap shut under the owner's hands). */
export function mustCleared(m: SectionMemo, key: string): SectionMemo {
  return m.stay[key] ? m : { ...m, stay: { ...m.stay, [key]: true } };
}

/** What the header line says: the reason in red when there is one, else the summary. */
export function headerLine(summary: string, must: string): string {
  return must ? '! ' + must : summary;
}

// ── a few summaries the screen shares with the test ──

/** Operating mode, in the Setup page's words: "Unlocked" / "Locked 88–108 MHz" / "Single use · ADS-B". */
export function opModeSummary(use: 'single' | 'locked', single: string, singleName: string, centreHz: number, rateHz: number): string {
  if (single && single !== 'general') return 'Single use · ' + (singleName || single);
  if (use !== 'locked') return 'Unlocked';
  if (!(centreHz > 0) || !(rateHz > 0)) return 'Locked';
  const mhz = (hz: number) => { const v = hz / 1e6; return (v >= 100 ? v.toFixed(1) : v >= 10 ? v.toFixed(2) : v.toFixed(3)).replace(/\.?0+$/, ''); };
  return 'Locked ' + mhz(centreHz - rateHz / 2) + '–' + mhz(centreHz + rateHz / 2) + ' MHz';
}

/** ★★★ beta96 (Stuart 11-26) PSK Reporter is ADVICE (amber), never a blocker — and the uploader sends NOTHING until the name is
 *  valid (vibe_spot_report.h receiverNameOk: 3–20 of letters, digits, / -, with a letter — the Setup page's rule). */
export function pskrNameOk(n: string): boolean {
  const c = String(n || '').trim().replace(/[^A-Za-z0-9/-]/g, '').slice(0, 20);
  return c.length >= 3 && /[A-Za-z]/.test(c);
}
export function pskrAdvice(on: boolean, call: string): string {
  if (!on || pskrNameOk(call)) return '';
  return String(call || '').trim() ? 'PSK Reporter: that receiver name is not valid, so no spots are sent'
                                    : 'PSK Reporter: no callsign, so no spots are sent';
}

/** No location: satellites and maps need one (the satellite engine's own "this server has no location set"). */
export function locationMust(mode: string, hasPlace: boolean, moving: boolean): string {
  if (moving) return '';   // ★ on the move: the nearest town is the location
  if (mode === 'manual' && hasPlace) return '';
  return 'Location not set: satellites and maps need it';
}

/* ══ ★★★ beta96 (Stuart 11-26) THREE STATES, AND RED ONLY WHEN START IS REFUSED ════════════════════════════════════════════
 *  GREEN  set up / nothing needed.
 *  AMBER  something worth setting that does not stop the server (no location: satellites and maps; PSK Reporter with no
 *         callsign; remote settings off). Calm: a small mark and the reason in the one line — never opened by itself.
 *  RED !  a setting that PREVENTS the start (no admin password, a flight-tracker entry Start refuses, background profiles the
 *         engine refuses, a malformed Icom CI-V address). Shown red ONLY after the owner pressed START and it was refused:
 *         that tab is selected, the section opened and marked red with the reason, Start says what is missing. It stays red
 *         until it is fixed. Before a START a blocking section reads AMBER — browsing never shouts.
 *  ★ ONE RULE SET WITH THE WEB SETUP PAGE (vibe_setup_page.h SEC_RULES): the same rule names, blocking or advisory, and
 *    scripts/test_setup_sections.ts holds the two lists together. The app has no directory-address / Beast / modes-all-off
 *    refusals of its own (its Start never made them), and the page has no admin-password / Icom / background ones (the page
 *    is signed in with the password; the others are the phone's). */
export type SecTone = 'green' | 'amber' | 'red';
export const RULES = {
  /** the web page's (SEC_RULES there) */
  web: { block: ['dir', 'modes', 'flight-trackers', 'beast', 'pskr-invalid', 'radio-never-set-up'],
         advise: ['location', 'pskr-no-callsign', 'radio-not-detected'] },
  /** the app's — the rule names each SecDef's `block` / `advise` carries */
  app: { block: ['admin-password', 'flight-trackers', 'background-profile', 'icom-civ'],
         advise: ['location', 'pskr-no-callsign', 'remote-settings-off'] },
} as const;
/** A rule that exists on both sides must be the same kind on both (test_setup_sections.ts). */
export function rulesAgree(): string[] {
  const bad: string[] = [];
  const kind = (side: { block: readonly string[]; advise: readonly string[] }, r: string) =>
    side.block.includes(r) ? 'block' : side.advise.includes(r) ? 'advise' : '';
  for (const r of [...RULES.web.block, ...RULES.web.advise]) {
    const a = kind(RULES.app, r), w = kind(RULES.web, r);
    if (a && a !== w) bad.push(r);
  }
  return bad;
}

/** The section's state: red only once START was tried and refused for it (and still is); otherwise the blocking reason reads
 *  amber, like any advice; nothing to say = green. `line` is what the header says under the title. */
export function secState(o: { summary: string; block: string; advise: string; tried: boolean }): { tone: SecTone; line: string; must: string } {
  if (o.block && o.tried) return { tone: 'red', line: '! ' + o.block, must: o.block };
  if (o.block) return { tone: 'amber', line: o.block, must: '' };
  if (o.advise) return { tone: 'amber', line: o.advise, must: '' };
  return { tone: 'green', line: o.summary, must: '' };
}

/** START pressed: the first section that blocks it, in the order drawn — SERVER tab before RADIO — and every blocker (all of
 *  them are marked tried, so each shows red; the first one's tab is selected and it is opened). null = Start may go. */
export function startRefusal<T extends { key: string; group: SectionGroup; block: string; title: string }>(secs: T[]):
    { first: T; all: T[]; line: string } | null {
  const all = secs.filter((s) => !!s.block);
  if (!all.length) return null;
  const first = all.find((s) => s.group === 'server') ?? all[0];
  const more = all.length > 1 ? ` (and ${all.length - 1} more, marked red)` : '';
  return { first, all, line: `Not started — ${first.title}: ${first.block}${more}.` };
}

/** The tried set after a START: every current blocker added; anything no longer blocking forgotten (red until fixed). */
export function triedAfterStart(prev: Record<string, boolean>, blockers: string[]): Record<string, boolean> {
  const out: Record<string, boolean> = { ...prev };
  for (const k of blockers) out[k] = true;
  return out;
}
export function triedPrune(prev: Record<string, boolean>, blockingNow: (key: string) => boolean): Record<string, boolean> {
  let changed = false;
  const out: Record<string, boolean> = {};
  for (const k of Object.keys(prev)) { if (blockingNow(k)) out[k] = true; else changed = true; }
  return changed ? out : prev;
}

/** ★★★ beta96 FULL IS TABBED (Stuart 11-26: "works like the web Setup page") — SERVER | RADIO, the radio being this device's. */
export type FullTab = 'server' | 'radio';
export const FULL_TABS: ReadonlyArray<{ id: FullTab; label: string }> = [{ id: 'server', label: 'SERVER' }, { id: 'radio', label: 'RADIO' }];
/** The tab label for the radio: the radio's own name when known, as the web page's tab does. */
export const radioTabLabel = (model: string) => (model && model.trim() ? 'RADIO · ' + model.trim() : 'RADIO');
/** A START refused for these sections: forget "closed by hand while red" for them, so each opens again. */
export function reopenFor(m: SectionMemo, keys: string[]): SectionMemo {
  const dismissed = { ...m.dismissed };
  let changed = false;
  for (const k of keys) if (k in dismissed) { delete dismissed[k]; changed = true; }
  return changed ? { ...m, dismissed } : m;
}
