import { otherServersOf, type OtherServer } from '../utils/otherServers';
import { APP_PROTO } from '../constants/version';
import { cleanText } from '../utils/safeText';
import { cleanLines } from '../utils/cleanLines';
import { safeUrl, HTTP_SCHEMES } from '../utils/safeUrl';
/**
 * A multi-radio VibeServer (V3), from the app's side.
 *
 * ★★★ A V3 SERVER IS A FRONT DOOR THAT OWNS NO RADIO. Every radio lives behind `/r/<id>/…`, so a
 *     client that asks the door for `/ws/user-spectrum` is asking for a radio the door does not
 *     have. It answers 503 — which, as a WebSocket handshake, reaches the app as a bare 1006 with
 *     nothing in it, indistinguishable from "server down" (measured on the demo, 2026-08-10).
 *
 * ★★★ BUT CONNECTING IS NOT THE FEATURE. Pointing the base URL at `/r/<id>` makes it work and is
 *     a useful diagnostic; the actual gaps are that the app cannot CHOOSE a radio and has no way
 *     into the admin or setup pages at all. This module supplies the first half: what is behind
 *     the door, described well enough to choose from WITHOUT opening anything.
 *
 * ★★ `id`, never `serial`. Serials are deliberately kept out of URLs — a serial identifies the
 *    hardware and turns up in logs, referrers and shared links. The door still accepts a serial so
 *    old links keep working, which is exactly why the app must not start minting new ones.
 */

/** One radio behind the door. Field names are the server's own — see GET /vibeserver/radios. */
export interface VibeRadio {
  id: string;
  label: string;
  driver: string;
  /** Configured listener cap: 1 is a single-user radio, more is a shared one. */
  users: number;
  /** A locked-range profile — listeners tune inside a captured window but cannot move the radio. */
  locked: boolean;
  /** The owner has restricted which frequencies may be tuned. */
  restricted: boolean;
  /** ★★ 12-12 the radio's hardware serial, for THIS DEVICE's memory of where the listener left it (listenerPlace.ts —
   *  hashed there, never put in a URL). Absent on an older server and on radios that have none. */
  serial?: string;
  /** ★★★ THIS RADIO HAS A PIN OF ITS OWN — `pinLocked`, and NOT the `locked` above.
   *
   *  A machine may put ONE receiver behind a PIN while the rest stay open: a club lends a member
   *  the radio they are licensed for without closing the whole site. The server accepts EITHER
   *  the machine's master PIN (which opens everything) or this radio's own (which opens only it),
   *  and works out for itself which was typed — so the listener types ONE code and never has to
   *  know which kind they hold.
   *
   *  ★★★ DIFFERENT FACT, DIFFERENT NAME. `locked` next door means the owner has pinned the tuning
   *      CENTRE — a fixed window every listener tunes inside — and it has meant that since long
   *      before PINs were per-radio. Reusing it would have made access silently follow a tuning
   *      mode; two keys of one name in a JSON object is not an error, the second simply wins.
   *  ★ Absent on an older server, which must read as "open to anyone", so `=== true`. */
  pinLocked?: boolean;
  /** ★★★ ANOTHER PROGRAM ON THAT SERVER HAS THIS RADIO — said only when the server KNOWS (it proved
   *  it from the USB bus). The picker shows it greyed, "IN USE BY ANOTHER APP", and not selectable.
   *  Absent = unknown, never "free" (Stuart, 2026-10-04). */
  inUseElsewhere?: boolean;
  /** ★★ AN ICOM THAT IS SWITCHED OFF and nothing would switch it on ("Power on the radio over CI-V" unticked) — greyed,
   *  "SWITCHED OFF", not selectable (2026-11-05). With power-on ticked the door never says this: joining wakes it. */
  switchedOff?: boolean;
  /** Where it is pointed right now, so the picker can say what a radio is FOR. */
  centreHz?: number;
  spanHz?: number;
  mode?: string;
  /** Tuning ranges the owner permits, [loHz, hiHz] pairs. */
  coverage?: [number, number][];
  allowed?: [number, number][];
  /** ★ Those same permitted ranges NAMED, where they match the server's band plan — "FM
   *  broadcast", "AM (medium wave) broadcast". The server names them because the plan is region
   *  aware; a client that recited the hardware's reach instead described a receiver nobody can
   *  use as advertised. Absent when nothing matched, or on an older server. */
  allowedNames?: string[];
  /** The radio this machine nominates for the spectrogram and band conditions. */
  primary?: boolean;
  /** ★★ WHAT IS ACTUALLY CONNECTED TO IT — "YouLoop 10 kHz – 300 MHz". A receiver publishes what
   *  the TUNER can reach and never what the AERIAL can, and the gap between those two is the
   *  difference between a promising card and a disappointing listen. The browser has shown this
   *  since 2026-08-19; the app never asked for it. */
  antenna?: string;
  /** Which line drawing goes beside it — a key, so an app that does not know this one draws its
   *  default rather than nothing. */
  antennaIcon?: string;
  /** ★★ LIVE OCCUPANCY, where the publisher could ask for it. `users` above is the configured CAP;
   *  this is who is on the radio RIGHT NOW. Optional because it is genuinely unknowable on some
   *  publishers, and absent must read as "unknown", never as zero — saying FREE about a full
   *  receiver sends somebody to a radio that will refuse them. */
  listeners?: number;
  /** ★ The lowest client protocol with controls for this radio (BRIEF-v11 §7). Above APP_PROTO the
   *  picker greys it out as "Unsupported SDR — update VibeSDR". Absent (older server) = 0. */
  minProto?: number;
}

export interface VibeFrontDoor {
  /** The machine's name, shown above the list. */
  name: string;
  radios: VibeRadio[];
  /** ★★★ THE OWNER'S STANDING MESSAGE — donation link, house rules, "5 fps idle is normal". NOT
   *  the transient notice: this one does not expire and is not dismissed, because it is what the
   *  operator wants every visitor to read. It has been on the browser's landing page since
   *  2026-08-19 and the app showed nothing at all. */
  landingMessage?: string;
  landingLinkUrl?: string;
  landingLinkLabel?: string;
  /** ★★★ "Other servers I host" (utils/otherServers.ts) — links, never radios of this server. */
  otherServers?: OtherServer[];
  /** ★★ V12 beta98 the owner's "Show maps and gallery on the landing screen…" resolved by the server (vibe_landing_viewers.h):
   *  false = no AIR & SEA MAP / GALLERY on the chooser; absent = an older server (the offers alone, as before). */
  landingMaps?: boolean;
  landingGallery?: boolean;
}

const num = (v: any, d = 0) => (typeof v === 'number' && isFinite(v) ? v : d);

/**
 * Ask a server what is behind it.
 *
 * Returns null when this is NOT a front door — an ordinary single-radio VibeServer, a Kiwi, an
 * OpenWebRX, anything. ★★ Callers must treat null as "connect as you always have": a V2 server, a
 * Simple-mode Mac or phone, and every third-party backend all answer that way, and they are the
 * overwhelming majority.
 */
export async function fetchFrontDoor(
  baseUrl: string, timeoutMs = 4000,
): Promise<VibeFrontDoor | null> {
  const base = baseUrl.replace(/\/+$/, '');
  const ctrl = new AbortController();
  const t = setTimeout(() => ctrl.abort(), timeoutMs);
  try {
    const r = await fetch(`${base}/vibeserver/radios?proto=${APP_PROTO}`, { signal: ctrl.signal, cache: 'no-store' });
    if (!r.ok) return null;
    const j: any = await r.json();
    // ★★ `frontDoor` is ABSENT on a radio and on every older server, so a missing key must read as
    //    "ordinary receiver" — which `!== true` gives for free. The endpoint itself is not enough
    //    to tell them apart: a single-radio V3 answers it too, describing only itself.
    if (j?.frontDoor !== true || !Array.isArray(j?.radios)) return null;
    const radios: VibeRadio[] = j.radios
      .filter((x: any) => x && typeof x.id === 'string' && x.id)
      .map((x: any) => ({
        id: String(x.id).slice(0, 64),
        // ★ Server text, cleaned on the way in (security, 2026-10-03) — see utils/safeText.
        label: cleanText(x.label) || cleanText(x.driver, 32) || 'Radio',
        driver: cleanText(x.driver, 32),
        users: num(x.users, 1),
        locked: x.locked === true,
        restricted: x.restricted === true,
        serial: typeof x.serial === 'string' && x.serial ? x.serial.slice(0, 64) : undefined,
        // ★ An older door says nothing here; `=== true` makes that "open", never "locked".
        pinLocked: x.pinLocked === true,
        inUseElsewhere: x.inUseElsewhere === true,
        switchedOff: x.switchedOff === true,
        centreHz: typeof x.centreHz === 'number' ? x.centreHz : undefined,
        spanHz: typeof x.spanHz === 'number' ? x.spanHz : undefined,
        mode: typeof x.mode === 'string' ? x.mode : undefined,
        coverage: Array.isArray(x.coverage) ? x.coverage : undefined,
        allowed: Array.isArray(x.allowed) ? x.allowed : undefined,
        allowedNames: Array.isArray(x.allowedNames)
          ? x.allowedNames.filter((n: any) => typeof n === 'string') : undefined,
        primary: x.primary === true,
        antenna: cleanText(x.antenna, 64) || undefined,
        antennaIcon: typeof x.antennaIcon === 'string' ? x.antennaIcon : undefined,
        minProto: typeof x.minProto === 'number' ? x.minProto : 0,
      }));
    if (!radios.length) return null;         // a door with nothing behind it is not a choice
    return {
      name: cleanText(j.name) || 'VibeServer',
      radios,
      landingMessage: cleanLines(j.landingMessage, 500) || undefined,
      // ★★ The link is OPENED (Linking.openURL): a plain http(s) address only, never tel:/sms:/another
      //    app's scheme a server chose for us (security, 2026-10-03).
      landingLinkUrl: safeUrl(j.landingLinkUrl, HTTP_SCHEMES) || undefined,
      landingLinkLabel: cleanText(j.landingLinkLabel, 80) || undefined,
      otherServers: otherServersOf(j.otherServers),
      ...(typeof j.landingMaps === 'boolean' ? { landingMaps: j.landingMaps } : {}),   // ★★ V12 beta98
      ...(typeof j.landingGallery === 'boolean' ? { landingGallery: j.landingGallery } : {}),
    };
  } catch {
    return null;                             // offline, or not a VibeServer — same answer either way
  } finally {
    clearTimeout(t);
  }
}

/** ★★ 12-12 WHO THIS ADDRESS IS, when there is no door card to say it (listenerPlace.ts): a radio's own /r/<id>
 *  answers /vibeserver/radios with `frontDoor:false` and itself in `radios` — its id and serial — and the machine's
 *  name. A plain single-radio server answers `radios: []` (name only). Null = no answer: the caller keeps its old key. */
export async function fetchRadioSelf(
  baseUrl: string, timeoutMs = 1500,
): Promise<{ serverName: string; radioId: string; serial: string } | null> {
  const base = baseUrl.replace(/\/+$/, '');
  const ctrl = new AbortController();
  const t = setTimeout(() => ctrl.abort(), timeoutMs);
  try {
    const r = await fetch(`${base}/vibeserver/radios?proto=${APP_PROTO}`, { signal: ctrl.signal, cache: 'no-store' });
    if (!r.ok) return null;
    const j: any = await r.json();
    const m = /\/r\/([^/]+)$/.exec(base);
    const want = m ? decodeURIComponent(m[1]) : '';
    const list: any[] = Array.isArray(j?.radios) ? j.radios.filter((x: any) => x && typeof x.id === 'string') : [];
    const me = (want ? list.find((x) => x.id === want) : null) ?? (list.length === 1 ? list[0] : null);
    return {
      serverName: cleanText(j?.name) || '',
      radioId: me ? String(me.id).slice(0, 64) : want,
      serial: me && typeof me.serial === 'string' ? me.serial.slice(0, 64) : '',
    };
  } catch {
    return null;
  } finally {
    clearTimeout(t);
  }
}

/**
 * The base URL for one radio behind a door.
 *
 * ★★ Everything the client builds — websockets, /connection, /vibeserver/hardware, bookmarks —
 *    hangs off the base URL, so putting the prefix HERE is what makes one change reach all of
 *    them. The server strips it once on arrival, deliberately, so that every route below keeps
 *    matching bare paths (see the note in local_sdr_shim.cpp: stripping at each of the dozens of
 *    routes would be a list to keep in step for ever, and the first one forgotten is a 404 that
 *    appears only on multi-radio machines).
 */
export function radioBaseUrl(baseUrl: string, id: string): string {
  const base = baseUrl.replace(/\/+$/, '');
  return id ? `${base}/r/${encodeURIComponent(id)}` : base;
}

/** ★★★ ONE DIAL EVERYBODY HEARS — an UNLOCKED radio with room for more than one listener.
 *
 *  The distinction the app has to make before it connects, because it decides whether arriving is
 *  allowed to move the radio: on a shared dial, restoring the frequency you were last on would
 *  drag everybody else's listening to your remembered station the moment you appeared, and
 *  nobody would have asked for it (Stuart, 2026-08-20).
 *  ★ Derived, not a new wire field: `locked` and `users` already say it, and a third way to
 *    describe one state is a thing to keep in step for ever.
 */
export function isSharedDial(r: VibeRadio | null | undefined): boolean {
  return !!r && !r.locked && (r.users ?? 1) > 1;
}

/** ★★ b103 A RADIO WITH NO SPECTRUM (Stuart 12-06: so newcomers don't think the server is broken) — a TEF6686 tuner: its
 *  own demodulated audio and RDS, never a waterfall. Keyed on the radio's `driver` ("tef"), which every list the app reads
 *  already carries (the front door's /vibeserver/radios and the directory's radios[] — vibeserver/main.cpp), the same
 *  word hwinfo uses (radio.driver, with noSpectrum). Every other driver has a spectrum. */
export const AUDIO_ONLY_TAG = 'Audio only · no spectrum';
export function isAudioOnlyRadio(r: { driver?: string } | null | undefined): boolean {
  return !!r && r.driver === 'tef';
}

/** A short human description of what a radio is for — driver, where it is pointed, how it shares. */
export function describeRadio(r: VibeRadio): string {
  const bits: string[] = [];
  if (isAudioOnlyRadio(r)) bits.push(AUDIO_ONLY_TAG);   // ★★ b103 first: it is what a newcomer most needs to know
  if (r.centreHz && r.centreHz > 0) {
    const mhz = r.centreHz / 1e6;
    bits.push(`${mhz >= 100 ? mhz.toFixed(1) : mhz.toFixed(3)} MHz${r.mode ? ' ' + r.mode.toUpperCase() : ''}`);
  }
  // ★★ SAY WHICH KIND OF SHARING. "Shared" was true of two completely different receivers — one
  //    dial everybody hears, or a fixed window in which everybody tunes independently — and those
  //    are the two things a listener most wants to know apart before choosing.
  if (isSharedDial(r))     bits.push(`shared VFO · up to ${r.users}`);
  else if (r.users > 1)    bits.push(`individual VFOs · up to ${r.users}`);
  else                     bits.push('one listener at a time');
  if (r.locked) bits.push('fixed window');
  // ★ Name the bands where the server named them; "limited range" says only that a wall exists.
  if (r.allowedNames && r.allowedNames.length) bits.push(r.allowedNames.join(', '));
  else if (r.restricted) bits.push('limited range');
  return bits.join(' · ');
}

/* ────────────────────────────────────────────────────────────────────────────
 * BUDDY'S TWO LINES
 *
 * ★★★ FORMATTED ON THE PHONE, NOT ON THE WRIST. Buddy mirrors the phone and keeps no server list
 *     of its own, so the phone sends finished TEXT and the watch draws it. Writing this logic a
 *     second time in Swift would be the project's most expensive recurring fault — one rule, two
 *     readers — and it would drift the moment either side learned a new field. It also keeps the
 *     arithmetic off arm64_32, where Swift's `Int` is 32-bit below watchOS 27 and a frequency in
 *     Hz is a genuine overflow risk.
 * ★★ describeRadio() above stays as it is: that is the PHONE's one-line form for a screen with
 *    room. These are the wrist's, where the budget is a ~128 px row.
 * ──────────────────────────────────────────────────────────────────────────── */

function hzParts(hz: number): [string, string] {
  if (!isFinite(hz) || hz <= 0) return ['?', ''];
  if (hz < 1e6) return [trim(hz / 1e3), 'kHz'];
  if (hz < 1e9) return [trim(hz / 1e6), 'MHz'];
  return [trim(hz / 1e9), 'GHz'];
}
const trim = (n: number) => String(Number(n.toFixed(n < 10 ? 2 : 1))).replace(/\.0+$/, '');

/** ★ A range says its unit ONCE where both ends share it — "2.8-10.8MHz", not
 *  "2.8MHz-10.8MHz". Stuart's own wording, and on a wrist row the repeat is pure waste. */
function shortRange(lo: number, hi: number): string {
  const [ln, lu] = hzParts(lo), [hn, hu] = hzParts(hi);
  return lu === hu ? `${ln}-${hn}${hu}` : `${ln}${lu}-${hn}${hu}`;
}

/**
 * Line one: WHO IS ON IT. "Free" / "In use" for a single-listener radio, "2/10 in use" where
 * several can share.
 *
 * ★★ A ONE-SLOT RADIO IS NOT DESCRIBED AS "0/1". Occupancy of a radio you either get or do not
 *    is a yes/no, and "1/1 in use" is a worse way of saying "In use" — Stuart's own wording, and
 *    it is the commonest case in the directory.
 * ★★★ UNKNOWN LIVE COUNT IS NOT ZERO. An older publisher sends the cap and no `listeners` at all
 *     (the Android one did until VibeTunnel.kt was brought up to the same contract); printing
 *     "0/10 in use" there would advertise a free radio on no evidence. Say the capacity, which we
 *     do know, and nothing we do not.
 */
export function radioOccupancy(r: VibeRadio): string {
  // ★★ Said first: however many may listen, nobody can while another program holds it.
  if (r.inUseElsewhere === true) return 'In use by another app';
  if (r.switchedOff === true) return 'Switched off';
  const cap  = Math.max(0, Number(r.users) || 0);
  const live = r.listeners == null ? null : Math.max(0, Number(r.listeners) || 0);
  if (cap <= 1) {
    if (live == null) return 'Single listener';
    return live >= 1 ? 'In use' : 'Free';
  }
  if (live == null) return `Up to ${cap}`;
  return live >= cap ? `${live}/${cap} full` : `${live}/${cap} in use`;
}

/** Names without their parenthetical asides — "AM (medium wave) broadcast" → "AM broadcast". */
const plainName = (s: string) => s.replace(/\s*\([^)]*\)\s*/g, ' ').replace(/\s+/g, ' ').trim();

/**
 * ★★★ SEVERAL BAND NAMES, COMPRESSED THE WAY A PERSON WOULD SAY THEM.
 *  "AM (medium wave) broadcast" + "FM Broadcast Band" is 40 characters of wrist row and reads as
 *  "AM/FM Broadcast" out loud — Stuart's own compression, and the reason a generic "restrictions
 *  apply" was the wrong answer for the commonest restricted radio there is.
 * ★★ DERIVED, NOT HARDCODED: take each name's leading token (AM, FM, LW, VHF…) and, where every
 *    name shares a trailing word, say that word once. So it generalises to bands nobody has
 *    listed yet instead of pattern-matching the two we happen to own.
 * ★ Returns null when the names do not have that shape, so the caller falls back rather than
 *   printing something confidently wrong.
 */
function compressBands(names: string[]): string | null {
  const plain = names.map(plainName).filter(Boolean);
  if (plain.length < 2) return null;
  const heads = plain.map((n) => n.split(' ')[0]);
  // A band token is short and letter-only — "AM", "FM", "VHF". Anything else is a real phrase.
  if (!heads.every((h) => /^[A-Za-z]{2,4}$/.test(h))) return null;
  const common = plain.every((n) => /broadcast/i.test(n)) ? ' Broadcast' : '';
  return heads.join('/') + common;
}

/**
 * Line two: WHAT YOU MAY DO WITH IT — the tuning limits, in one short line.
 *
 * ★★★ "TOO MANY RESTRICTIONS TO LIST" IS A REAL ANSWER, and Stuart asked for it by name: a radio
 *     with several permitted windows cannot be described in a wrist-width line, and a line that
 *     is truncated mid-band is worse than one that admits there is more to see. So everything
 *     here is budgeted and degrades in TIERS — full names, then compressed names, then the
 *     generic admission — rather than being cut.
 * ★★ LOCKED WINS OVER EVERYTHING. A locked radio cannot be moved at all, which is the single most
 *    important thing to know before choosing it, and its window comes from centre ± span/2 — NOT
 *    from `allowed`, which on a locked radio still describes the hardware's whole reach. (Checked
 *    against the live RSP1B: centre 6.8 MHz, span 8 MHz, and Stuart independently wrote
 *    "Locked 2.8-10.8MHz" for that radio.)
 * ★ `shared` is a DIFFERENT AXIS from restriction — one dial everybody turns, versus where that
 *   dial may go — so it is a prefix, never a replacement. Written "Shared ·" rather than
 *   "Shared tuning" only to avoid "Shared tuning Tuning restrictions apply".
 */
export function radioLimits(r: VibeRadio, budget = 30): string {
  const shared = isSharedDial(r) ? 'Shared' : '';
  const join = (a: string, b: string) => (a && b ? `${a} \u00B7 ${b}` : a || b);
  const fits = (line: string) => line.length <= budget;

  if (r.locked) {
    if (r.centreHz && r.spanHz && r.spanHz > 0) {
      return join(shared, `Locked ${shortRange(r.centreHz - r.spanHz / 2, r.centreHz + r.spanHz / 2)}`);
    }
    return join(shared, 'Locked');
  }

  // The owner's own band names, where the server had words for them.
  if (r.allowedNames && r.allowedNames.length) {
    const full = r.allowedNames.map(plainName).filter(Boolean).join(' / ');
    if (full && fits(join(shared, full))) return join(shared, full);
    const squashed = compressBands(r.allowedNames);
    if (squashed && fits(join(shared, squashed))) return join(shared, squashed);
    return join(shared, 'Tuning restrictions apply');
  }

  if (r.restricted) {
    const a = r.allowed ?? [];
    if (a.length === 1) {
      const line = join(shared, shortRange(a[0][0], a[0][1]));
      if (fits(line)) return line;
    }
    return join(shared, 'Tuning restrictions apply');
  }

  return join(shared, 'Unrestricted');
}
