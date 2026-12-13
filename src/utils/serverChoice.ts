/**
 * ★★★ beta96 "USE AS A SERVER" OFFERS THREE THINGS (Stuart, 2026-11-26) — the pure half, no React Native, so
 * scripts/test_server_choice.ts can prove it with plain node.
 *
 *   1. VIBESERVER SIMPLE — local network only. A name, the address on this network (.local), the capture width and the
 *      waterfall rate, then Start. "This is the thing we got praise for before for being simple and we need that back."
 *   2. VIBESERVER FULL — the full server screen (ServerModeScreen), every setting.
 *   3. RTL-TCP — the engine's raw-IQ door for SDR#, SDR++, SDR Console (local network only, every radio but an Icom).
 *
 * ★★ THE CHOICE IS REMEMBERED (CHOICE_KEY): opening "Use as a server" again goes straight to the last one, and every
 *    one of the three has a way back to the list.
 * ★★★ SIMPLE ↔ FULL KEEP EACH OTHER'S SETTINGS. They are one server with one settings store (VibeRemoteSetup.kt — the
 *     config the server is started and restored from). Simple writes only its own four (SIMPLE_KEYS) into that store and
 *     marks it `simple: true`; the Kotlin side then RUNS a view of it (simpleView: the radio's own front-end settings,
 *     Simple's four, defaults for everything else, and LAN_ONLY_OFF) while the store keeps every Full setting untouched
 *     for the day the owner goes back to Full. Full's Start writes its config whole, without the mark.
 *     ★ The same lists are in VibeServerBoot.kt — test_server_choice.ts reads that file and fails if they drift.
 */

import { gridCentre } from '../services/grid.ts';

export type ServerChoice = 'simple' | 'full' | 'rtltcp';

/** AsyncStorage: the last one used. Absent = never chosen → the list is shown. */
export const CHOICE_KEY = 'vs_serverchoice';
/** AsyncStorage: the address on this network, as typed ('' = made from the server name, as it always was). */
export const MDNS_KEY = 'vs_mdnsname';

export function parseChoice(v: unknown): ServerChoice | null {
  return v === 'simple' || v === 'full' || v === 'rtltcp' ? v : null;
}

/** The route each choice opens (App.tsx's stack names; Lite's own small router uses the same names). */
export function routeFor(c: ServerChoice): 'SimpleServer' | 'ServerMode' | 'RtlTcpServer' {
  return c === 'simple' ? 'SimpleServer' : c === 'full' ? 'ServerMode' : 'RtlTcpServer';
}

/**
 * What the list offers. ★ AGENTS.md: a choice that cannot work here is not drawn.
 *  • Lite: Simple and Full only — RTL-TCP was removed from Lite on purpose (Stuart, 2026-09-18: "rtl-tcp can be fully
 *    removed"), and Lite's native side has no RTL-TCP door.
 *  • An Icom: no RTL-TCP — it gives no raw IQ (the door refuses it; the Full screen says the same).
 *  • A build without the RTL-TCP door at all: no RTL-TCP.
 */
export function choicesFor(o: { lite: boolean; rtlTcpSupported: boolean; icom: boolean }): ServerChoice[] {
  const out: ServerChoice[] = ['simple', 'full'];
  if (!o.lite && o.rtlTcpSupported && !o.icom) out.push('rtltcp');
  return out;
}

/** The words on the list — one place, so the tour and About can quote them. */
export const CHOICE_WORDS: Record<ServerChoice, { title: string; tag: string; desc: string }> = {
  // ★★★ beta96 (Stuart 11-26) the three entry labels, EXACTLY these words — the "(…)" is part of the label, not a tag.
  simple: { title: 'VibeServer Simple (Local Network Only)', tag: '',
            desc: 'A name, a capture width, a waterfall rate, an optional PIN and an optional location, then Start. Everyone '
                + 'on your home network can listen and gets every control; anyone else is refused. No internet listing, no '
                + 'sharing, no feeds.' },
  full:   { title: 'VibeServer Full', tag: '',
            desc: 'Every setting, in two tabs (Server and Radio): PIN and admin password, public listing on vibesdr.net, '
                + 'shared and locked ranges, decoders, background decoding, the community map and feeds.' },
  rtltcp: { title: 'RTL-TCP (Compatibility)', tag: '',
            desc: 'For SDR#, SDR++ or SDR Console, with VibeAGC. Local network only, one listener, no PIN.' },
};
/** ★★ b101 (Stuart 12-01) where Full has "List this server publicly": a running Simple server says why it is not listed,
 *  and one key switches (it STOPS Simple, saves Full as the choice and opens Full's setup at its START — never auto-starts). */
export const SIMPLE_LIST_HEAD = 'List publicly on VibeSDR.net';
export const SIMPLE_LIST_TEXT =
  'Currently in VibeServer Simple mode, which is for local network use only. To list publicly, switch to VibeServer Full.';
export const SIMPLE_TO_FULL_KEY = 'SWITCH TO VIBESERVER FULL';

/** The entry labels in list order — what the tour, About and the tests quote. */
export const ENTRY_LABELS = [CHOICE_WORDS.simple.title, CHOICE_WORDS.full.title, CHOICE_WORDS.rtltcp.title] as const;

/**
 * ★ The address on this network, made exactly as the server makes it (VibeServerOps.hostSlug): lower case, anything
 *   that is not a letter or a digit becomes one '-', no '-' at either end, at most 32 characters, "vibesdr" if nothing
 *   is left. It is a PREVIEW — two servers on one network cannot hold the same name, so the server may add "-2".
 */
export function mdnsLabel(s: string): string {
  const t = String(s || '').toLowerCase().replace(/[^a-z0-9]+/g, '-').replace(/^-+|-+$/g, '');
  return t ? t.slice(0, 32) : 'vibesdr';
}

/** The keys Simple writes into the one settings store — and nothing else. */
export const SIMPLE_KEYS = ['name', 'mdnsName', 'sampleRate', 'lockedRate', 'rateLock', 'maxFftRate', 'simple',
                            'simplePin', 'simpleRawIq', 'serverLocation'] as const;

/**
 * ★★ b101 SIMPLE'S OPTIONAL SERVER LOCATION (Stuart 12-01) — the OWNER's location, under the key Full uses
 *  (`serverLocation`, {mode, lat, lon, label, moving}), so the two screens show one place. A town or a locator, resolved
 *  as Full's box resolves it (vibeServer.ts resolveLocation), snapped to its 6-character square's centre (gridCentre —
 *  Full's privacy rule). Simple has no "moving" server: a place, or none. Empty = listeners give their own where a
 *  feature needs one (satellites: satPlace.ts). Simple is local network only, so this publishes nothing beyond the LAN.
 */
export const SIMPLE_LOCATION_LABEL = 'Server location (optional)';
export const SIMPLE_LOCATION_CAPTION =
  'Fills in this receiver\u2019s location for everyone who connects \u2014 used for satellite passes and for range '
  + 'estimates on the maps. Leave it empty and each listener is asked for their own location when they open those features.';
export type SimpleLocation = { lat: number; lon: number; label?: string };
export function simpleLocationValue(p: SimpleLocation | null): Record<string, unknown> {
  if (!p || !Number.isFinite(p.lat) || !Number.isFinite(p.lon)) return { mode: 'off', moving: false };
  const c = gridCentre(p.lat, p.lon);
  return { mode: 'manual', lat: c.lat, lon: c.lon, ...(p.label ? { label: String(p.label).slice(0, 80) } : {}), moving: false };
}

/**
 * ★★★ beta96 (Stuart 11-26) SIMPLE'S PIN — optional, digits only, up to 12 (the server PIN's own rule: ServerModeScreen,
 *     vibe_android_setup.h settingsPatch). Kept under its OWN key (simplePin) so a PIN set for Full's public server is
 *     never overwritten by Simple's, and the other way round; the Simple view runs it as the server's PIN.
 */
export function pinProblem(pin: string): string {
  const p = String(pin ?? '');
  if (!p) return '';
  if (!/^[0-9]+$/.test(p)) return 'A PIN is digits only.';
  if (p.length > 12) return 'A PIN is at most 12 digits.';
  return '';
}
/** What a PIN box keeps of what was typed (the same filter Full's box uses). */
export const pinTyped = (t: string) => String(t ?? '').replace(/[^0-9]/g, '').slice(0, 12);

/**
 * ★★★ beta96 SIMPLE'S RAW IQ OUT — Full's control (RAW IQ OUT: Off / Local only), with "Local & public" left out: a Simple
 *     server is local network only, so a public choice would be a dead control (AGENTS.md). Kept under its own key
 *     (simpleRawIq) for the same reason as the PIN. 0 = off, 1 = local network.
 */
export const SIMPLE_RAWIQ_CHOICES: ReadonlyArray<readonly [0 | 1, string]> = [[0, 'Off'], [1, 'Local only']];
/** Not for Lite (Full has no RAW IQ there either: Lite is a VibeServer only) nor an Icom (no IQ). */
export const simpleRawIqOffered = (o: { lite: boolean; icom: boolean }) => !o.lite && !o.icom;

/**
 * ★★★ WHAT A SIMPLE SERVER RUNS WITH BESIDES ITS FOUR: the RADIO's own settings — what the aerial and the hardware need,
 *     which are not "server" choices at all. Dropping them would leave a powered aerial without its bias-T, a converter
 *     uncorrected, an SDRplay card and an Icom's CI-V lost — a deaf server that looks broken. Kept from the store as the
 *     owner set them (in Full, or on the /setup page); a fresh install has none, and the radio's defaults apply.
 *  ★ adminPassword is kept too: a password the owner set still protects the controls. Simple never sets one.
 */
export const RADIO_KEYS = [
  'ppm', 'ppb', 'biasT', 'directSampling', 'autoDirectSampling', 'directSamplingBelowHz',
  'converterOffsetHz', 'converterInputLoHz', 'converterInputHiHz',
  'rtlAgc', 'tunerBwAuto', 'restGain', 'agcLock', 'gainLimits', 'gainLocks', 'gainSplits', 'gainCurves', 'ifBwLimits',
  'rspVibeAgc', 'nbWide',
  'rfNotch', 'dabNotch', 'rspAmNotch', 'rspHdr', 'rspExtRef', 'rspDabDecim', 'rfAgc', 'autoNotch', 'userNotch',
  'dabAgcOverride', 'dabAgcTarget', 'agcSet', 'agcSetLock',
  'icomBaud', 'icomCiv', 'icomScopeSpeed', 'icomTuneLock', 'icomPowerOn', 'icomAutoOff', 'icomOffDelayMin',
  'antennaSwitch', 'antennaMap', 'antennaLocked', 'antennaNames', 'antennaPorts', 'radioLabel', 'keepRadioAlive',
  'adminPassword', 'autoRestore', 'advertise',
] as const;

/**
 * ★★★ LOCAL NETWORK ONLY — what a Simple server never does, set to a definite OFF so no stored Full setting can ride
 *     along: no community map, no PSK Reporter / WSPRnet, no DMR ID lookups, no ADS-B feed to flight trackers, no
 *     background decoding, no idle DX scanner. The public listing (the tunnel) is the fourth part of the rule and is
 *     not a config key: VibeServerOps / VibeServerRestore skip VibeTunnel.restoreIfWanted for a Simple server, and the
 *     /setup page refuses to list one.
 */
export const LAN_ONLY_OFF: Record<string, string | boolean> = {
  communityMap: false, pskrOn: false, wsprnetOn: false, dmrIdLookup: false,
  pskrStatsOn: false,   // ★ 12-10 PSK Reporter's own 24 h totals (231294baf) — Kotlin's LAN_ONLY_OFF_FALSE had it, this table did not
  adsbFeed: '', aircraftFeeds: '', bgDecode: '', dxScan: '',   // ★★ beta96 + the feed sources
  // ★★★ beta96 (Stuart 11-26) …and the engine REFUSES a client that is not on the home network (private IPv4, link-local,
  //     ULA, the box's own IPv6 prefixes) — the RTL-TCP door's rule, LocalSdrShim acceptLoop. Not only "nothing invites
  //     the internet in": a port an owner forwards by hand still answers nobody outside.
  lanOnly: true,
};

/** What Simple sends to Start: its four, and the mark. The server merges them into the store (simpleMerge). */
export function simpleStartConfig(o: { name: string; mdnsName: string; rate: number; topRate: number; fps: number;
                                       pin?: string; rawIq?: number; location?: SimpleLocation | null }) {
  const name = String(o.name || '').trim() || 'VibeSDR';
  const rate = Math.max(0, Math.round(o.rate || 0));
  return {
    simple: true,
    // ★ only when the screen has them (Simple's own); a start that does not (remote setup's) leaves the stored ones alone
    ...(o.pin !== undefined ? { simplePin: pinTyped(o.pin) } : {}),
    ...(o.rawIq !== undefined ? { simpleRawIq: o.rawIq === 1 ? 1 : 0 } : {}),
    ...(o.location !== undefined ? { serverLocation: simpleLocationValue(o.location) } : {}),   // ★★ b101
    name,
    mdnsName: String(o.mdnsName || '').trim(),
    // ★ 0 = listeners choose their span: start at the radio's top rate (its own list), never pin.
    sampleRate: rate || Math.max(0, Math.round(o.topRate || 0)) || 2_400_000,
    lockedRate: rate,
    rateLock: rate > 0,
    maxFftRate: Math.max(0, Math.round(o.fps || 0)),
  };
}

/** The store after a Simple Start: everything kept, Simple's own keys replaced. (VibeServerOps.simpleMerge's twin.) */
export function simpleMerge(stored: Record<string, unknown>, incoming: Record<string, unknown>): Record<string, unknown> {
  const out: Record<string, unknown> = { ...(stored || {}) };
  for (const k of SIMPLE_KEYS) if (k in incoming) out[k] = incoming[k];
  out.simple = true;
  return out;
}

/** What the engine runs for a Simple server. (VibeServerBoot.simpleView's twin.) Absent keys take the engine's defaults. */
export function simpleView(cfg: Record<string, unknown>): Record<string, unknown> {
  const out: Record<string, unknown> = {};
  for (const k of [...SIMPLE_KEYS, ...RADIO_KEYS]) if (k in cfg) out[k] = cfg[k];
  Object.assign(out, LAN_ONLY_OFF);
  // ★ One listener's radio, as Simple always was; Simple's own PIN (none unless typed), the web page on.
  out.maxUsers = 1; out.advanced = false; out.webServer = true;
  out.pin = pinProblem(String(cfg.simplePin ?? '')) ? '' : String(cfg.simplePin ?? '');
  // ★ RAW IQ OUT: Off or the local network — never public (LAN only); the stream ceiling is the radio's own span.
  out.rawIq = Number(cfg.simpleRawIq) === 1 ? 1 : 0; out.rawIqMax = out.rawIq ? 1 : 0; out.rawIqLanMaxHz = 0;
  return out;
}

/** Is this stored config a Simple server's? */
export const isSimpleConfig = (cfg: Record<string, unknown> | null | undefined) => !!cfg && cfg.simple === true;

// ── ★★★ beta96 the words and rules the screens share (pure, so test_server_choice.ts proves them) ────────────────────

/** The device's own password rule (DeviceCredentials) — the same as the shim's setup-code step: 8–128, typed twice. */
export function passwordProblem(a: string, b: string): string {
  if (!a) return 'Type the new admin password.';
  if (a !== b) return 'The two passwords are not the same.';
  if (a.length < 8) return 'At least 8 characters.';
  if (a.length > 128) return 'At most 128 characters.';
  if (/[\u0000-\u001f\u007f]/.test(a)) return 'No control characters.';
  return '';
}

/** "Change settings from another device: …" — the /setup address, by IP and by .local name. */
export function setupAddressLine(ip: string, port: number, mdnsHost: string): string {
  const a = ip && port ? `http://${ip}:${port}/setup` : '';
  const b = mdnsHost && port ? `${mdnsHost}.local:${port}/setup` : '';
  return 'Change settings from another device: ' + [a, b].filter(Boolean).join(' or ')
    + ' \u2014 sign in with your admin password.';
}

/** The status line (Stuart, 2026-11-26): the address only while remote access is ON; otherwise how to turn it on. */
export function remoteSettingsLine(o: { running: { ip: string; port: number } | null; mdnsHost: string;
                                        hasAdminPassword: boolean; remoteOn: boolean }): string {
  if (!o.running) return '';
  if (o.remoteOn && o.hasAdminPassword) return setupAddressLine(o.running.ip, o.running.port, o.mdnsHost);
  return 'Remote settings: off (turn on here to change settings from another device).';
}

/** RESET ALL SETTINGS: the app's storage keys that are the SERVER's — every 'vs_' key and three more — and none of the
 *  app's own listening things. The learned bookmarks go only with the owner's "also delete stored data" tick. */
export const RESET_EXTRA_KEYS = ['lsv_server_location', 'vsdr_rtltcp_server_name', 'vsdr_rtltcp_server_persist'];
export function serverKeysToWipe(all: readonly string[], wipeData: boolean): string[] {
  return all.filter((k) => (k.startsWith('vs_') && (wipeData || k !== 'vs_learned_bookmarks')) || RESET_EXTRA_KEYS.includes(k));
}

/** First open = never chosen a server type and no admin password: the SET UP HERE / REMOTE SETUP pair.
 *  ★★★ b101 `null` = the server's store could not be asked (its process did not answer). That is NOT "no password":
 *  Stuart's Sony showed the first-time setup over intact settings after a USB attach loop (2026-12-04). Unknown is
 *  never first open. */
export function isFirstOpen(choice: ServerChoice | null, hasAdminPassword: boolean | null): boolean {
  return !choice && hasAdminPassword === false;
}
/** REMOTE SETUP is offered only while there is no admin password (first-time only — the server refuses it too). */
export const remoteSetupOffered = (hasAdminPassword: boolean, supported: boolean) => !hasAdminPassword && supported;

/* ★★★ b101 THE ADMIN PASSWORD'S TWO COPIES (Stuart's Sony, 2026-12-04) — the screen's (vs_adminpw) and the server's store
 *  (VibeRemoteSetup, guarded by VibeConfigGuard.kt). An EMPTY screen copy means "not read, or lost" unless the owner
 *  emptied the field themselves (vs_adminpw_cleared = '1'). */
/** Should the screen ask the server's store for the password? Its own copy is empty and the owner did not clear it. */
export function adminPwToRecover(screenPw: string | null | undefined, clearedFlag: string | null | undefined): boolean {
  return !(screenPw ?? '').trim() && clearedFlag !== '1';
}
/** Is an empty field the owner's own "no password"? Only when they emptied it (the server then removes the stored one). */
export function adminPwEmptyIsOwners(adminPw: string, ownerCleared: boolean): boolean {
  return adminPw === '' && ownerCleared;
}
