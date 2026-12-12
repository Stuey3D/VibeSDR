/**
 * admin.ts — the SERVER ADMIN page.
 *
 * Reached from the button at the bottom of the menu, which appears only once this session is
 * unlocked as admin. Talks to /vibeserver/admin/* and nothing else.
 *
 * ★★★ IT IS A CLIENT OF A DOCUMENTED API, exactly as the setup page is a client of the config
 * API. Every rule lives on the server; this file only draws. That is what lets the VibeSDR app
 * grow its own admin screen later with no server-side work — and it is what stops a second,
 * drifting copy of the rules appearing in JavaScript.
 *
 * ★★ POLLING STARTS WHEN THE PAGE OPENS AND STOPS WHEN IT CLOSES. A monitoring endpoint polled
 * once a second by every listener's browser is a load problem we would have inflicted on
 * ourselves, on the very machine the page exists to keep an eye on.
 */
import { fetchAuthChallenge, vibeAuthToken, readAuthUrl } from './auth';
import { rx888Recs, rx888ChartSvg, rx888Legend, type Rx888Rec } from './rx888Chart';
// ★ The client already knows how to turn an ISO code into a flag — it does it for RDS station
//   countries. Reuse it rather than growing a second copy that renders a different set.
import { isoToFlag } from '../../../src/services/rdsCountry';
import { httpBase, dataUrl } from './origin';
import { adminTicketQuery, inAdminMode, saveAdminTicket } from './adminticket';
import { loadMapGLScripts, mapglLoad, probeMapGL } from './mapgl';
import { loadVibemapSource } from './chunkCache';
import { loadLeafletInto } from './leafletAsset';
import { pushBack, padRehighlight } from './gamepad';
import { betaConfirmText, updateButton, updateOfferText, type UpdateState } from './updateOffer';
import { bgLines, satPassLines, behindLines, keepRunLines } from './adminBg';
import { parseDabScan, dabScanLine, parseFmScan, fmScanLine } from '../../../src/services/dabBandScan';
/* ★ Evaluate the shared renderer once into this page — same string the app injects and the
 *  directory loads as a file (web/mapkit/vibemap.js via gen-vibemap-source.mjs). A <script> with
 *  textContent runs synchronously on append, so VibeMap exists by the time attach() is called.
 *  ✗ Not from the internet: the admin page must work on a LAN server with no route out.
 *  ★★ The source is a separate file OF THIS SERVER's client (import(), split by build-web.mjs), so
 *     only an admin who opens the Leaflet map ever downloads it — never a listener. */
async function ensureVibeMap(): Promise<void> {
  if ((window as any).VibeMap) return;
  const { VIBEMAP_JS } = await loadVibemapSource();   // ★ shared, verified cache (chunkCache.ts)
  if ((window as any).VibeMap) return;
  const el = document.createElement('script');
  el.textContent = VIBEMAP_JS;
  document.head.appendChild(el);
}


let host = '';
/** Set by initAdmin so closeAdmin can stop the maintenance-log poll too. */
let stopFollowing: () => void = () => {};
/** ★ b101 this server is the Mac app, which updates itself (set from the admin status's `updates.app`). */
let lastMacApp = false;
/** ★★ RECEIVE BETA UPDATES — the last `updates` the server sent and the actions it offers, so the update button sends
 *  what its label says; and, while a beta-on/beta-off runs, the tick-box is left alone (the next status after the
 *  helper finishes says what the system now holds). */
let lastUpdates: UpdateState | null = null;
let lastOffered: string[] = [];
let betaBusy = false;
/** ★ b101: a maintenance job is running from one of the buttons above #actLog — they are held, and the pressed one
 *  says what it is doing, until it finishes (refresh() leaves the update button's label alone meanwhile). */
let actBusy = false;
/** Called once when the action being followed in #actLog finishes, whichever way. */
let onActionFinished: (() => void) | null = null;
let password = '';
let timer = 0;
let open = false;

const $ = (id: string) => document.getElementById(id)!;
const base = () => httpBase(host);

/** ★★★ THE MACHINE, NOT THIS RADIO. `host` carries the radio's own path prefix when the panel is
 *  opened from a receiver — the header reads "vibeserver.local:48000/r/DD52B980BE4946DA" — so
 *  building the fan-out on top of it produced /r/<serial>/r/<serial>/… , which 404s. Every merged
 *  list came back empty while the single-radio health cards carried on working, so the page said
 *  "Nobody is listening" directly beneath a LISTENERS card reading 1 (Stuart, 2026-08-08).
 *  ★ Strips one trailing /r/<serial>; on the front door there is none and this is a no-op. */
const machineBase = () => httpBase(host).replace(/\/r\/[^/]+\/?$/, '');

/** ★ A FRESH NONCE PER REQUEST. The nonce is single-use on the server, so caching one would
 *  work exactly once and then fail in a way that looks like a wrong password. */
async function q(): Promise<string> {
  // ★★★ A TICKET IS ADMIN PROOF TOO, and on this page it is often the ONLY proof there is. An
  //     owner who signed in at the landing page arrived here through a fresh page load, so the
  //     password they typed is long gone — it lived in a variable on a page that no longer exists.
  //     Every hardware control was correctly unlocked (the server had the ticket) while this panel
  //     insisted on a password nothing could supply, and the menu hides its password box once
  //     unlocked, so there was no way back in either (Stuart, 2026-08-08: "unlocked the radio
  //     controls but didnt unlock the admin controls ... no way of entering the password").
  const t = adminTicketQuery();
  if (t && !password) return t;
  const { nonce } = await fetchAuthChallenge(base());
  if (!nonce) throw new Error('this server did not offer a challenge');
  return `vs_admin_nonce=${encodeURIComponent(nonce)}&vs_admin_auth=${vibeAuthToken(password, nonce)}`;
}
async function get(path: string, extra = ''): Promise<any> {
  const r = await fetch(`${base()}/vibeserver/admin/${path}?${await q()}${extra ? '&' + extra : ''}`,
                        { cache: 'no-store' });
  if (!r.ok) throw new Error(`HTTP ${r.status}`);
  return r.json();
}
async function post(path: string, body: unknown): Promise<any> {
  const r = await fetch(`${base()}/vibeserver/admin/${path}?${await q()}`,
                        { method: 'POST', body: JSON.stringify(body) });
  const j = await r.json().catch(() => ({}));
  if (!r.ok) throw new Error(j.error || `HTTP ${r.status}`);
  return j;
}

/** ★ The newest "diagnostics: NN% — what" line in the maintenance log (vibeserver-diagnostics + the helper write them),
 *  or null when there is none yet. Exported for scripts/test-admin-diagnostics.mjs. */
export function diagProgress(log: string): { pct: number; what: string } | null {
  let best: { pct: number; what: string } | null = null;
  for (const m of log.matchAll(/^diagnostics: (\d{1,3})% [\u2014-] (.*)$/gm)) {
    best = { pct: Math.min(100, Number(m[1])), what: m[2].trim() };
  }
  if (best) best.what = best.what.charAt(0).toUpperCase() + best.what.slice(1);
  return best;
}

// ── Formatting ────────────────────────────────────────────────────────────────────────────────

/** ★★ TAKES ANYTHING, NOT JUST A STRING. Every value on this page arrives as JSON from the
 *  daemon, so a field the server omits is `undefined` and a count is a number — and `.replace` on
 *  either is a TypeError that takes the whole panel out, not just the row. Coercing first means
 *  "escape this" always means it. It escapes `"` as well as the angle brackets, so it is correct
 *  inside a double-quoted attribute as well as in text. */
const esc = (s: unknown) => String(s ?? '').replace(/[&<>"]/g, (c) =>
  ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' }[c]!));

/** ★ Durations read as durations, not as seconds. "4327" is a number nobody can picture;
 *  "1h 12m" is a fact about an evening. */
function dur(sec: number): string {
  if (!isFinite(sec) || sec < 0) return '—';
  const d = Math.floor(sec / 86400), h = Math.floor(sec / 3600) % 24;
  const m = Math.floor(sec / 60) % 60, s = Math.floor(sec) % 60;
  if (d) return `${d}d ${h}h`;
  if (h) return `${h}h ${String(m).padStart(2, '0')}m`;
  if (m) return `${m}m ${String(s).padStart(2, '0')}s`;
  return `${s}s`;
}
function when(epoch: number): string {
  if (!epoch) return '—';
  const d = new Date(epoch * 1000), today = new Date();
  const hhmm = d.toTimeString().slice(0, 5);
  // Today, the clock time is what an owner correlates against ("that was when I was out"). Any
  // other day carries its date.
  // ★★ TODAY = the same LOCAL CALENDAR DAY, not "the last 24 hours" (B10, Stuart's Pi 2 list): yesterday's
  //   16:48 showed bare under today's 00:51 and read as later than 16:35. And the date is LOCAL like the
  //   time — it was toISOString's UTC date, which could disagree with the local hh:mm around midnight.
  const sameDay = d.getFullYear() === today.getFullYear() && d.getMonth() === today.getMonth()
               && d.getDate() === today.getDate();
  if (sameDay) return hhmm;
  const mmdd = `${String(d.getMonth() + 1).padStart(2, '0')}-${String(d.getDate()).padStart(2, '0')}`;
  return `${mmdd} ${hhmm}`;
}
/** ★★ A flag, or NOTHING. An unknown country must render as absence — never as a globe, a
 *  question mark or a placeholder flag. The lookup is honest about not knowing (private
 *  addresses, unallocated space, a server that has not downloaded the data yet), and the UI must
 *  not paper over that with a symbol people will read as a real answer. */
const flag = (cc?: string) => (cc ? isoToFlag(cc) : '');
const withFlag = (cc: string | undefined, text: string) => {
  const f = flag(cc);
  // ★ The country's NAME in the tooltip, not its code — the code is exactly the thing the reader
  //   could not decipher, so repeating it explains nothing.
  return f ? `<span class="cc" title="${esc(ccName(cc))}">${f}</span> ${esc(text)}` : esc(text);
};

/** ★★★ A ROW THAT IS CLOUDFLARE'S, NOT A PERSON'S (Stuart, 2026-09-29: "we get those cloudflare
 *  addresses on all logs … so people dont think its a dodgy user lingering about").
 *  2a06:98c0::/29 is where every Cloudflare WORKER request comes from, and the Worker is our own
 *  directory: a page opened at <name>.vibeserver.vibesdr.net sends all its HTTP through it, and
 *  Cloudflare replaces the visitor's address with this one on the way (vibe_admin.h
 *  cloudflareWorkerAddr). So it is a real page — often the owner's own admin page — with its
 *  address hidden. The SERVER decides (`via` / `cfw`); the page only words it.
 *  ★ Never a flag: the geolocation is Cloudflare's, not the visitor's. */
const CF_DIRECTORY_TIP = 'A page opened through this server\u2019s VibeServer directory address '
  + '(\u2026.vibeserver.vibesdr.net). Its requests come through the directory on Cloudflare, which '
  + 'hides the visitor\u2019s own address \u2014 so this is somebody\u2019s open page (often your own '
  + 'admin page), not a stranger lingering. Their listening, if any, shows under their real address.';
const CF_NETWORK_TIP = 'Cloudflare\u2019s Workers network (2a06:98c0::/29) \u2014 an automated request '
  + 'relayed by a Cloudflare Worker, not a person\u2019s own connection.';
function cfLabel(via: string): string {
  return via === 'directory'
    ? `<span class="dim" title="${esc(CF_DIRECTORY_TIP)}">VibeServer directory visitor (via Cloudflare)</span>`
    : `<span class="dim" title="${esc(CF_NETWORK_TIP)}">Cloudflare network (address hidden)</span>`;
}

const mhz = (hz: number) => hz > 0 ? `${(hz / 1e6).toFixed(3)} MHz` : '—';

// ── Health cards ──────────────────────────────────────────────────────────────────────────────

/** @param status one of the server's own "ok"/"warning"/"critical"/"unknown" verdicts.
 *  ★★ THE SERVER DECIDES, NOT THIS PAGE. The thresholds are relative to core count and to the
 *  Pi's own throttling points; duplicating that arithmetic here is how two answers to one
 *  question appear, and the one on screen is the one nobody can debug. */
function card(k: string, v: string, sub: string, status = 'ok'): string {
  const cls = status === 'critical' ? 'crit' : status === 'warning' ? 'warn'
            : status === 'unknown' ? 'none' : '';
  // ★ The subtitle is clamped to two fixed lines so the card never changes height — see the CSS.
  //   Carry the full text as a title, because clamping must not be able to hide the half of a
  //   sentence that says what to DO about a fault.
  return `<div class="aCard ${cls}"><div class="k" title="${esc(k)}">${esc(k)}</div>`
       + `<div class="v" title="${esc(v)}">${esc(v)}</div>`
       + `<div class="s" title="${esc(sub)}">${esc(sub)}</div></div>`;
}

/** ★ b101 the last thermal object (sys.thermal) — the manual update buttons warn from it. */
let lastThermal: undefined | { level: string; warn?: string; rule?: { on: boolean; atC: number; shedding: boolean } };

function renderHealth(st: any, perRadio: Array<{ radio: string; data: any }> = [],
                      connections: any[] = []) {
  const sys = st.sys ?? {};
  const out: string[] = [];

  // ★★★ USAGE FIRST, LOAD SECOND. Stuart, 2026-08-06: "I prefer and understand the usage more
  //     than load" — and he is right that a percentage is the number people actually read. Load
  //     stays because it is the one that catches a machine thrashing on I/O, where usage looks
  //     calm; but it is demoted to the subtitle where it belongs, with the core count beside it
  //     because "2.4" is meaningless without knowing there are 4 cores.
  //     ★ The CARD'S STATUS still comes from the 15-minute load, not from usage — see
  //       loadStatus() in vibe_admin.h. Usage is instantaneous and spikes to 100% every time the
  //       FFT runs, so alarming on it would light this card up permanently.
  // ★★★ SAY WHOSE CPU IT IS. On Android an app cannot read /proc/stat at all, so the server falls
  //     back to its OWN usage from /proc/self/stat — the same figure the phone's status screen has
  //     always shown. That is why the page said "not available" beside an app screen reading 45%
  //     (Stuart, 2026-08-20). Reporting the fallback as if it were the machine would be worse than
  //     the blank it replaces: it is a percentage of ONE core and it counts only us.
  // ★★★ SHOW IT AGAINST WHAT THE MACHINE HAS, NOT AGAINST ONE CORE. A figure that reads "104%" —
  //     and peaks at 128% — looks like something is on fire, when on an eight-core phone it is
  //     about an eighth of the machine and everything is fine. The percentage was never wrong; the
  //     DENOMINATOR was invisible, and an unbounded number with no ceiling beside it is read as an
  //     overload (Stuart, 2026-08-22, ten listeners in and not a single stutter: "when I see it go
  //     to 104% etc it looks weird ... a total % reading would look easier to read").
  //  ★★ "104% / 800%" states the ceiling in the same breath as the reading, so being over 100 is
  //     plainly one core's worth rather than the end of the world.
  //  ★ Only where the core count is known. Without it there is no ceiling to state, and inventing
  //    one would be worse than the bare figure.
  const cpuOfMachine = sys.cpuIsProcess && sys.cores
    ? `${sys.cpuPct?.toFixed(0)}% / ${sys.cores * 100}%` : `${sys.cpuPct?.toFixed(0)}%`;
  /**
   * ★★★ COLOURED AGAINST THE MACHINE, NOT AGAINST ONE CORE. The figure is the WHOLE PROCESS from
   *     /proc/self/stat — every thread summed — so passing 100% means "more than one core busy",
   *     not "overloaded". The server is several threads whatever mode it is in: the USB reader,
   *     the DSP engine, a writer per connection, and the accept threads.
   *  ★★ AND MORE OF THEM ON A LOCKED CENTRE, where each listener gets its own chain on its own
   *     thread (startClientThread, gated on perClientDsp()). On a SHARED dial there is one engine
   *     fanned out, and the growth with listeners is the per-connection send rather than more DSP.
   *  ★★★ MEASURED 2026-08-22: ten listeners on a Moto g35 (shared VFO) held 100–128% with
   *      1.6 Mbit/s of uplink and not one stutter — about an eighth of an eight-core phone.
   *      Treating 100% as the danger line would light this card permanently on any server doing
   *      its job, which is how a warning stops being read.
   *  ★★ The line that matters is running out of MACHINE. Amber at two thirds — enough warning to
   *     act before listeners hear it — and red at 90%, where the next arrival is the one that
   *     starts dropping buffers.
   *  ★ Unknown core count keeps the old behaviour rather than guessing a ceiling.
   */
  const cpuStatus = (() => {
    if (!sys.cpuIsProcess || !sys.cores || typeof sys.cpuPct !== 'number') return 'ok';
    const frac = sys.cpuPct / (sys.cores * 100);
    return frac >= 0.9 ? 'critical' : frac >= 0.66 ? 'warning' : 'ok';
  })();
  /* ★ THE HOST'S BATTERY, where it has one (a phone, a laptop) — with the owner's floor and the
   *  low power state named, so "why did everybody get disconnected" has its answer here. */
  const bat = st.battery as { level: number; charging: boolean; paused: boolean; pauseAt: number; resumeAt: number } | undefined;
  if (bat && typeof bat.level === 'number')
    out.push(card('BATTERY', `${bat.level}%${bat.charging ? ' \u26A1' : ''}`,
                  bat.paused ? `LOW POWER STATE \u00b7 back above ${bat.resumeAt}%`
                  : bat.pauseAt > 0 ? `suspends at ${bat.pauseAt}% \u00b7 resumes above ${bat.resumeAt}%` : 'no suspend floor set',
                  bat.paused ? 'bad' : (bat.pauseAt > 0 && !bat.charging && bat.level <= bat.pauseAt + 10) ? 'warn' : 'ok'));
  out.push(typeof sys.cpuPct === 'number'
    ? card(sys.cpuIsProcess ? 'CPU · THIS SERVER' : 'CPU USAGE', cpuOfMachine,
           sys.cpuIsProcess
             ? `${sys.cores ? `${sys.cores} cores · 100% is one of them` : 'of one core'}`
               + ` — the machine's total is not readable here`
             : sys.loadStatus === 'unknown'
             ? `${sys.cores ?? '?'} cores`
             : `load ${(sys.load1 ?? 0).toFixed(2)} / ${(sys.load5 ?? 0).toFixed(2)} / `
               + `${(sys.load15 ?? 0).toFixed(2)} · ${sys.cores} cores`,
           sys.cpuIsProcess ? cpuStatus : sys.loadStatus)
    : sys.loadStatus === 'unknown'
    ? card('CPU USAGE', 'not available', `${sys.cores ?? '?'} cores`, 'unknown')
    // ★ cpuPct needs two samples, so the very first poll after a restart has none. Fall back to
    //   load rather than showing "0%", which would be a confident lie about a busy machine.
    : card('CPU LOAD', `${(sys.load1 ?? 0).toFixed(2)}`,
           `${(sys.load5 ?? 0).toFixed(2)} / ${(sys.load15 ?? 0).toFixed(2)} · ${sys.cores} cores`,
           sys.loadStatus));

  // ★ ABSENT, not zero. A Mac and a container have no thermal zone, and "0 °C" would be a lie
  //   an owner might act on.
  // ★★ And no tile at all where there is no sensor — every Android box (a TV, a phone) is one, and a tile
  //    permanently reading "not available" is a control with nothing behind it (AGENTS.md; Sony TV, 2026-09-19).
  // ★★★ b101 THE DEVICE'S OWN LIMITS, NEVER A FIXED °C (vibe_thermal.h). This said "throttles at 80°C" on EVERY machine —
  //     the Pi's figure — so an A64 with a 110 °C shutdown trip and a Mac-class chip that lives at 90 °C were judged by
  //     a Pi. Now: the limit the device publishes (its critical trip), or nothing. A Pi still names its firmware's soft
  //     limit where it has one (3A+/3B+). The colour is the server's (tempStatus): red only near the shutdown limit,
  //     amber only for the Pi's active throttle flag.
  const th = sys.thermal as undefined | { level: string; source: string; limitC?: number; zone?: string; warn?: string;
    detail?: string; sensor?: boolean; rule?: { on: boolean; atC: number; shedding: boolean } };
  lastThermal = th;
  if (sys.tempStatus !== 'unknown') {
    const lim = th?.limitC ? ` · shutdown limit ${th.limitC.toFixed(0)}°C` : '';
    const sub = th?.rule?.shedding
        ? `warm — decoder load reduced (your limit ${th.rule.atC}°C)`
      : th?.warn ? th.warn
      : th?.level === 'hot' ? `hot — the chip is managing it${lim}`
      : sys.softLimitC && sys.tempC >= sys.softLimitC
        ? `above ${sys.softLimitC}°C — clock eased to 1200 MHz to stay cool`
      : sys.softLimitC ? `normal — clock eases at ${sys.softLimitC}°C`
      : th?.limitC ? `normal${lim}`
      : 'normal — no limit published by this machine';
    // ★ b101 a Mac: the figure is the AVERAGE of its CPU core sensors (iStat Menus' headline) — say so, and the hottest.
    const cores = typeof sys.tempSensors === 'number' && typeof sys.tempMaxC === 'number'
      ? ` · average of ${sys.tempSensors} cores, hottest ${sys.tempMaxC.toFixed(0)}°C` : '';
    out.push(card('CPU TEMP', `${sys.tempC.toFixed(1)}°C`, sub + cores, sys.tempStatus));
  }
  /* ★★★ b101 THE OWNER WARNING — only when the device's OWN signal says trouble (near its shutdown trip, the Pi's active
   *  throttle flag, macOS / Android critical). A Mac without readable sensors has no temperature tile, so this card is how it is told. Where the
   *  machine has a sensor and the owner has not ticked the rule, it suggests it — it never acts on its own. */
  if (th?.warn) {
    const hint = th.sensor && !th.rule?.on
      ? ' If it becomes unstable, tick “Reduce Decoder Load when system gets warm” in Setup › CPU.' : '';
    out.push(card('HEAT', th.level === 'critical' ? 'NEEDS COOLING' : 'THROTTLING', th.warn + '.' + hint,
                  th.level === 'critical' ? 'critical' : 'warning'));
  }

  if (sys.memTotalKB) {
    const usedPct = 100 * (1 - (sys.memAvailKB ?? 0) / sys.memTotalKB);
    out.push(card('MEMORY', `${usedPct.toFixed(0)}%`,
      `${(sys.memAvailKB / 1048576).toFixed(1)} GB free of ${(sys.memTotalKB / 1048576).toFixed(1)} GB`,
      usedPct > 92 ? 'critical' : usedPct > 80 ? 'warning' : 'ok'));
  }

  // ★★★ POWER, AND IT EARNS A CARD OF ITS OWN. An under-volting Pi does not announce itself: USB
  //     devices drop out, radio streams die, SD cards corrupt — and every one of those looks like a
  //     different fault. It cost an evening here, with three SDRs against a 600 mA default budget
  //     producing 66 over-current events, and the only record was dmesg, which nobody reads on an
  //     appliance in a cupboard (Stuart, 2026-08-08: "maybe put the under voltage warning in the
  //     admin page too").
  // ★★ SHOWN WHEN IT HAS EVER HAPPENED, not only while it is happening. By the time anyone opens
  //    this page the voltage has usually recovered, and "all fine" would be true of this instant
  //    and false about the machine.
  // ★★★ COUNTED, NOT SAMPLED (2026-10-16). Reading the alarm at the instant of the poll turned this card RED
  //     on every 1-2 s sag of Stuart's Pi 500 — many an hour under bursty load, with clean audio and not one
  //     USB dropout. A red card that cries wolf is how the real fault gets ignored. The server now watches the
  //     alarm's edges (vibe_power.h) and decides the colour: brief dips are AMBER with a count; RED only for a
  //     dip held ≥ 10 s, dips so close together they are continuous, a USB over-current, or a USB device that
  //     actually dropped during a dip. Nothing here claims USB trouble unless the server SAW it.
  //  ★ Older servers send no `power`; the block below the next one is their card, unchanged.
  const pw = sys.power;
  if (pw && typeof pw.verdict === 'string') {
    const n = (x: number, one: string, many: string) => `${x} ${x === 1 ? one : many}`;
    const sec = (x: number) => `${Math.round(Number(x) || 0)} s`;
    const v = pw.verdict;
    const [val, sub] =
      v === 'usblost' ? ['USB DROPPED',
        `${n(pw.usbLostHour, 'USB device', 'USB devices')} dropped out during a supply dip this hour`
        + ' — the supply cannot keep up; fit a stronger one']
      : v === 'overcurrent' ? ['USB OVER-CURRENT',
        `${n(pw.overCurrentHour, 'over-current event', 'over-current events')} on a USB port this hour`
        + ' — the devices draw more than the port can give; use a powered hub']
      : v === 'sustained' ? ['UNDER-VOLTAGE',
        (pw.nowSec >= pw.sustainedSec ? `low for ${sec(pw.nowSec)} and counting`
                                      : `held low for ${sec(pw.longestSec)} this hour`)
        + ' — the supply cannot keep up; expect USB devices to drop out']
      : v === 'frequent' ? ['UNDER-VOLTAGE',
        `low for ${Math.round(100 * pw.recentSec / (pw.recentWindowSec || 300))}% of the last `
        + `${Math.round((pw.recentWindowSec || 300) / 60)} minutes — dips so close together they are one;`
        + ' expect USB devices to drop out']
      : v === 'brief' ? ['BRIEF DIPS',
        `${pw.dipsHour} in the last hour${pw.longestSec > 0 ? `, longest ${sec(pw.longestSec)}` : ''}`
        + `${pw.now ? ' · dipping now' : ''} · the supply sags under load; no USB device has dropped`
        + (sys.governor === 'performance' ? ' · the CPU is pinned to performance, which draws more' : '')]
      : v === 'dipped' ? ['DIPPED',
        'the supply has dipped since boot — suspect it before anything else'
        + (sys.governor === 'performance' ? ' · the CPU is pinned to performance, which draws more' : '')]
      : ['OK', 'supply voltage has stayed in range'];
    out.push(card('POWER', val, sub, pw.status || 'ok'));
  } else if (sys.underVoltage !== undefined) {
    const now = !!sys.underVoltage, ever = !!sys.underVoltageEver;
    out.push(card('POWER',
      now ? 'UNDER-VOLTAGE' : ever ? 'DIPPED' : 'OK',
      now  ? 'the supply cannot keep up — expect USB devices to drop out'
           : ever ? ('the supply has dipped since boot — suspect it before anything else'
                     // ★ Only raised when there is a problem to explain. `performance` is the
                     //   default for a good reason (ondemand costs ~25% of throughput, because the
                     //   DSP spreads over every core so each looks idle and the chip clocks down)
                     //   — but it also holds the clock high, and on a marginal supply that is a
                     //   lever the owner has. Saying so unprompted would just be noise.
                     + (sys.governor === 'performance'
                        ? ' · the CPU is pinned to performance, which draws more' : ''))
                  : 'supply voltage has stayed in range',
      now ? 'critical' : ever ? 'warning' : 'ok'));
  }

  // ★ The governor is already shown under UPTIME; the CLOCK is the number that says what the
  //   governor is actually DOING right now.
  // ★★★ ON A PI IT IS THE FIRMWARE'S FIGURE (cpuFirmware), because sysfs reports the clock the kernel
  //     ASKED for: the Pi 500 read 2400 here through a night the firmware spent flipping to 1000 on a
  //     sagging supply (2026-09-30). When it is held below its maximum the card says so, and why — the
  //     firmware's own flags (bit 0 under-voltage, bit 3 soft temperature limit), never a guess.
  if (st.sys?.cpuKHz > 0) {
    const s = st.sys;
    const mhz = Math.round(s.cpuKHz / 1000);
    const maxMhz = s.cpuFirmware && s.cpuMaxKHz > 0 ? Math.round(s.cpuMaxKHz / 1000) : 0;
    const capped = maxMhz > 0 && s.cpuKHz < s.cpuMaxKHz * 0.93;
    const thr = typeof s.throttled === 'number' ? s.throttled : 0;
    const why = (thr & 0x1) ? ' — under-voltage' : (thr & 0x8) ? ' — temperature limit' : '';
    // ★ b101 a Mac: every cluster's clock while running (IOReport), fastest first — the headline is the first.
    const cl = Array.isArray(s.cpuClusters) ? (s.cpuClusters as { name: string; mhz: number | null; maxMhz: number }[]) : [];
    const gov = cl.length
      ? cl.map((c) => `${c.name} ${c.mhz == null ? 'idle' : `${c.mhz}`} of ${c.maxMhz}`).join(' · ') + ' MHz'
      : s.governor ? `governor: ${s.governor}` : '';
    out.push(card('CPU CLOCK', `${mhz} MHz`,
      !maxMhz ? gov
        : capped ? `held below ${maxMhz} MHz by the firmware${why}`
        : `firmware clock, of ${maxMhz} MHz` + (gov ? ` · ${gov}` : ''),
      capped ? 'warning' : undefined));
  }
  // ★★★ ONE CARD PER RADIO, NOT ONE CARD FOR "THE" RADIO. Health above this line is about the
  //     MACHINE — one CPU, one supply, one clock — but listeners, uplink and the radio itself
  //     belong to a process each. Read from a single status they were not merely incomplete but
  //     WRONG: the front door showed one radio's name beside another's listener limit, because
  //     the numbers came from whichever process happened to answer (Stuart, 2026-08-08: "you have
  //     the RTL stats at the top but not the SDRPlay or Airspy").
  // ★ Falls back to the single status when there is only one radio, so a one-radio server's page
  //   is exactly what it always was.
  const radios = perRadio.length ? perRadio : [{ radio: '', data: st }];

  // ★★ THE MACHINE'S TOTAL, not the biggest radio's. Reading one status made this card show
  //    whichever radio answered — "0 / 30" on a server that can actually take 32, because the
  //    Airspy and the dongle contribute one slot each (Stuart, 2026-08-08). Capacity is a property
  //    of the whole machine, and it is the number an owner sizes their uplink against.
  {
    const tot = radios.reduce((a, r) => ({
      now:  a.now  + (Number(r.data?.listeners) || 0),
      max:  a.max  + (Number(r.data?.maxUsers)  || 0),
      wait: a.wait + (Number(r.data?.waiting)   || 0),
      kbps: a.kbps + (Number(r.data?.txKbps)    || 0),
    }), { now: 0, max: 0, wait: 0, kbps: 0 });
    out.push(card('LISTENERS', `${tot.now}${tot.max ? ` / ${tot.max}` : ''}`,
      tot.wait ? `${tot.wait} waiting` : 'nobody waiting'));
    out.push(card('UPLINK', `${tot.kbps.toFixed(0)} kbps`,
      `${st.uniqueHour ?? 0} addresses this hour`));
  }
  for (const r of radios) {
    const d = r.data ?? {};
    const radio = d.radio ?? {};
    const name = r.radio || (radio.present ? String(radio.driver).toUpperCase() : 'RADIO');
    out.push(card(name,
      radio.present ? `${d.listeners ?? 0}${d.maxUsers > 1 ? ` / ${d.maxUsers}` : ''} listening`
                    : 'MISSING',
      radio.present
        ? `${mhz(radio.centreHz)} · ${(radio.spanHz / 1e6).toFixed(1)} MHz span`
          + ` · ${(d.txKbps ?? 0).toFixed(0)} kbps`
          + (d.waiting ? ` · ${d.waiting} waiting` : '')
        // ★★ The server's own advice when it has some (radio.problem, 2026-10-05) — "unplugged or has
        //    failed" is no help to an owner whose radio is still plugged in and wedged.
        : (typeof radio.problem === 'string' && radio.problem ? radio.problem
                                                              : 'the receiver was unplugged or has failed'),
      radio.present ? 'ok' : 'critical'));
  }

  // ★★ THE FRONT END, because a gain problem is invisible on a waterfall — auto-contrast
  //    normalises it away, so the picture looks identical whether the radio is wide open or
  //    backed right off. This is the panel to look at when a decoder is misbehaving on a signal
  //    that "looks strong".
  //    ★ Not shown on radios that have no such controls (a plain dongle, an HF+): a card that
  //      says "—" for everything is worse than no card. Same rule as the gain sliders.
  // ★ Nested under `radio`, because that is whose front end it is. It is also where the server
  //   actually puts it — I first read it as `st.frontEnd` and the card silently never appeared,
  //   which is precisely the "drawn but inert" failure this project keeps re-learning. Caught
  //   only by cross-checking the API against what the receiver's own menu was showing.
  // ★★ b101 (Stuart 12-01, the Lenovo with an RSP1A and an RSP1B: "not sure what radio that front end measurement is for")
  //    ONE CARD PER RADIO, NAMED — each radio's own status carries its own front end. It was one unnamed card from whichever
  //    radio's page the panel was opened on, so the other RSP's front end was never shown at all.
  const feOf = (d: any) => d?.radio?.frontEnd;
  const feRadios = radios.filter((r) => feOf(r.data));
  for (const r of feRadios.length ? feRadios : (st.radio?.frontEnd ? [{ radio: '', data: st }] : [])) {
    const fe = feOf(r.data);
    const rd = r.data?.radio ?? {};
    const who = r.radio || (rd.present ? String(rd.driver).toUpperCase() : '');
    out.push(card(radios.length > 1 && who ? `FRONT END · ${who}` : 'FRONT END', `${(fe.sysGainDb ?? 0).toFixed(1)} dB`,
      `LNA ${fe.lna}/${fe.lnaStates ?? '?'} · IF GR ${fe.ifGrDb} dB · `
      + `AGC ${fe.ifAgc ? 'auto' : 'fixed'}`,
      // ★ Overload is the only genuinely bad state here. A LOW gain is not a fault — it is the
      //   AGC doing its job against a strong band, and colouring it red would send an owner
      //   chasing a problem that is not there. I made exactly that mistake reading a log.
      fe.overload ? 'critical' : 'ok'));
  }

  if (sys.uptimeSec) out.push(card('UPTIME', dur(sys.uptimeSec),
    sys.governor ? `governor: ${sys.governor}` : ''));

  // ★★★ THE MACHINE'S VISITORS, NOT ONE RADIO'S. `st` comes from whichever process answered the
  //     status call, and the connection log is PER RADIO — so this reported the visitors of a
  //     single receiver as if they were the server's. On the demo it said 18 when the true figure
  //     was 60 (Stuart, 2026-08-19: "I'm pretty sure we've had more than that").
  // ★★★ AND THE COUNTS CANNOT SIMPLY BE ADDED: 29 + 23 + 18 = 70, but only 60 distinct people were
  //     here, because ten of them tried more than one radio. You need the ADDRESSES, which is why
  //     this is derived from the merged log rather than from three numbers.
  // ★ Falls back to the single-process figure when the merged log is unavailable, so an older
  //   server or a failed fetch still shows something rather than a confident zero.
  const day = machineStats(connections);
  out.push(card('VISITORS', String(day.uniqueDay || (st.uniqueDay ?? 0)),
                day.uniqueDay ? `distinct addresses today · ${day.visits} visits` : 'distinct addresses today'));

  if (day.visits) {
    // ★★ MEDIAN, NOT MEAN. One person leaving a receiver on for two hours drags an average up past
    //    everything else on the page, and the number an owner wants is "what does a typical visit
    //    look like" — which a mean of a long-tailed distribution simply does not answer.
    out.push(card('TYPICAL VISIT', dur(day.medianSec),
                  `longest today ${dur(day.longestSec)}`));
  }
  if (day.topRadio) {
    out.push(card('BUSIEST RADIO', day.topRadio.label,
                  `${day.topRadio.n} of ${day.uniqueDay} visitors today`));
  }

  $('adminHealth').innerHTML = out.join('');
  renderBg(radios);
}

/** ★★ V12 beta 4: what background decoding is doing on each radio (adminBg.ts). The section is there only when some
 *  radio has it set up — an owner who never used it sees nothing new. A row per VFO, so the block keeps its height
 *  while the numbers change. */
function renderBg(radios: Array<{ radio: string; data: any }>) {
  const blocks: string[] = [];
  for (const r of radios) {
    const radio = r.data?.radio ?? {};
    const name = r.radio || (radio.present ? String(radio.driver).toUpperCase() : 'RADIO');
    // ★★★ beta94 the unattended satellite line beside background decoding (Meteor, ORBCOMM, both — and why)
    for (const l of [keepRunLines(r.data?.keepRun), bgLines(r.data?.bgDecode), satPassLines(r.data?.satPass), behindLines(r.data?.decodersBehind)]) {   // ★★★ beta96 the landing map first   // ★★ beta95 + the pill audit's line
      if (!l) continue;
      blocks.push(`<div class="aBg${l.warn ? ' warn' : ''}"><div class="h"><b>${esc(name)}</b> \u00b7 ${esc(l.head)}</div>`
        + l.rows.map((x) => `<div class="r">${esc(x)}</div>`).join('') + '</div>');
    }
  }
  $('secBg').hidden = !blocks.length;
  $('adminBg').innerHTML = blocks.join('');
}

/** Distinct addresses per country across the WHOLE machine, newest 24h, biggest first.
 *  ★ Falls back to the single-process list if the merged log is empty, so an older server or a
 *    failed fetch still shows something rather than an empty chart that reads as "nobody came". */
function countriesFrom(conns: any[], fallback: any[]): any[] {
  const dayAgo = Math.floor(Date.now() / 1000) - 24 * 3600;
  const byCc: Record<string, Set<string>> = {};
  for (const c of conns || []) {
    if ((Number(c.at) || 0) < dayAgo) continue;
    if (c.cfw) continue;                    // ★ Cloudflare's address is nobody's country — see cfLabel
    const cc = String(c.cc || '').trim();
    const ip = String(c.ip || '');
    if (!cc || !ip) continue;
    (byCc[cc] ||= new Set()).add(ip);
  }
  const out = Object.entries(byCc).map(([cc, set]) => ({ cc, n: set.size }))
                    .sort((a, b) => b.n - a.n);
  return out.length ? out : fallback;
}

/** ★★★ WHAT THE WHOLE MACHINE DID TODAY, from the merged per-radio connection logs.
 *
 *  ★★★ GROUPED BY SESSION, NOT BY RECORD. Every listener opens TWO sockets — spectrum and audio —
 *      and each is logged separately, so counting records would double the visit count and halve
 *      the typical length. The pair share a session id; a visit is their span.
 *  ★★ THE SAMPLE IS BOUNDED and the caller says so: each radio returns its last 300 connections,
 *     so on a very busy day this is "the last 300 per radio", not all of them. Stating that beats
 *     a number that quietly stops being true — the same rule the client mix already follows.
 */
function machineStats(conns: any[]): {
  uniqueDay: number; visits: number; medianSec: number; longestSec: number;
  topRadio: { label: string; n: number } | null;
} {
  const dayAgo = Math.floor(Date.now() / 1000) - 24 * 3600;
  // ★ Cloudflare's Worker address is not a visitor — see cfLabel.
  const today = (conns || []).filter((c) => (Number(c.at) || 0) >= dayAgo && !c.cfw);
  if (!today.length) return { uniqueDay: 0, visits: 0, medianSec: 0, longestSec: 0, topRadio: null };

  const ips = new Set<string>();
  const perRadioIps: Record<string, Set<string>> = {};
  const spans: Record<string, Array<[number, number]>> = {};
  for (const c of today) {
    const ip = String(c.ip || '');
    if (ip) ips.add(ip);
    const label = String(c.radio || '');
    if (label && ip) (perRadioIps[label] ||= new Set()).add(ip);
    // ★ Key on session where there is one; fall back to the address so a record from an older
    //   server (or one that never named a session) still counts as a visit rather than vanishing.
    const key = String(c.session || ip);
    if (!key) continue;
    const start = Number(c.at) || 0;
    const end = Number(c.end) || start;
    (spans[key] ||= []).push([start, end]);
  }
  // ★★★ MERGED INTERVALS, NOT FIRST-TO-LAST. A span from a session's first connect to its last
  //     close counts the GAPS as listening, and a session id lives in the tab: one visitor showed
  //     as 288 minutes when they were actually on for 47s, then 10m, then 30m, then came back FOUR
  //     HOURS LATER for 3 minutes (Stuart, 2026-08-19: "that super long session though I cannot
  //     see in the list" — he was right, it never happened).
  // ★★ AND NOT A SUM OF RECORD LENGTHS EITHER: every listener holds a spectrum AND an audio socket
  //    at the same time, so adding their durations counts the same minutes twice. Overlapping
  //    intervals are merged, which handles the pair and the gaps with one rule.
  const lengths = Object.values(spans).map((iv) => {
    iv.sort((a, b) => a[0] - b[0]);
    let total = 0, curStart = iv[0][0], curEnd = iv[0][1];
    for (let i = 1; i < iv.length; i++) {
      const [s2, e2] = iv[i];
      if (s2 <= curEnd) curEnd = Math.max(curEnd, e2);        // overlapping — extend
      else { total += Math.max(0, curEnd - curStart); curStart = s2; curEnd = e2; }
    }
    return total + Math.max(0, curEnd - curStart);
  }).sort((a, b) => a - b);
  let topRadio: { label: string; n: number } | null = null;
  for (const [label, set] of Object.entries(perRadioIps))
    if (!topRadio || set.size > topRadio.n) topRadio = { label, n: set.size };

  return {
    uniqueDay: ips.size,
    visits: lengths.length,
    medianSec: lengths.length ? lengths[Math.floor(lengths.length / 2)] : 0,
    longestSec: lengths.length ? lengths[lengths.length - 1] : 0,
    topRadio,
  };
}

// ── Graphs ────────────────────────────────────────────────────────────────────────────────────

/** ★ Inline SVG sparklines rather than a charting library. Three lines of history do not
 *  justify a dependency, and this page has to load on a phone over 4G from a field. */
function spark(rows: number[][], col: number, label: string, fmt: (n: number) => string,
               marks: Array<[number, number]> = []): string {
  const vals = rows.map((r) => r[col]).filter((n) => isFinite(n));
  if (vals.length < 2) return `<figure><figcaption><span>${esc(label)}</span><span>—</span></figcaption>`
                            + `<svg viewBox="0 0 100 30" preserveAspectRatio="none"></svg></figure>`;
  const max = Math.max(...vals, 0.0001), min = Math.min(...vals, 0);
  const span = max - min || 1;
  const pts = vals.map((v, i) =>
    `${(i / (vals.length - 1)) * 100},${30 - ((v - min) / span) * 28}`).join(' ');
  const last = vals[vals.length - 1];
  return `<figure><figcaption><span>${esc(label)}</span><span>${esc(fmt(last))}</span></figcaption>`
       + `<svg viewBox="0 0 100 30" preserveAspectRatio="none">`
       + marks.map(([a, b]) => `<rect x="${a.toFixed(2)}" y="0" width="${Math.max(0.5, b - a).toFixed(2)}"`
                              + ` height="30" fill="var(--red)" opacity="0.35"/>`).join('')
       + `<polyline points="${pts}" fill="none" stroke="var(--amber)" stroke-width="1"`
       + ` vector-effect="non-scaling-stroke"/></svg></figure>`;
}

/** ★ The server's supply dips ([seconds ago it began, seconds ago it ended]) as x-ranges on the graphs'
 *  0-100 axis. The axis is by ROW, not by time, so each dip is placed at the first row taken at or after it.
 *  "Ago" is measured from the newest row — the status and the history come from the same poll. */
function dipMarks(rows: number[][], dips: unknown): Array<[number, number]> {
  if (!Array.isArray(dips) || !dips.length || rows.length < 2) return [];
  const last = rows[rows.length - 1][0];
  const at = (t: number) => {
    let i = rows.findIndex((r) => r[0] >= t);
    if (i < 0) i = rows.length - 1;
    return (i / (rows.length - 1)) * 100;
  };
  return dips.filter((d) => Array.isArray(d) && last - d[1] >= rows[0][0])
             .map((d) => [at(last - d[0]), at(last - d[1])] as [number, number]);
}

function renderGraphs(h: any, dips?: unknown) {
  const rows: number[][] = h.rows ?? [];
  const marks = dipMarks(rows, dips);
  // fields: at, load1, tempC, listeners, kbps, mhz
  const parts = [
    spark(rows, 3, 'LISTENERS', (n) => String(Math.round(n))),
    spark(rows, 4, 'UPLINK kbps', (n) => n.toFixed(0)),
  ];
  // ★★ ONLY WHERE THE LOAD WAS MEASURED. Android refuses an app /proc/loadavg; the server records -1 there
  //    (older servers sent 0), and a flat "CPU LOAD 0.00" under a tile reading 75 % was a number never taken
  //    (Sony TV, 2026-09-19). Same rule as the temperature below: an empty box is worse than no box.
  // ★ Supply dips are shaded on the CLOCK graph, where a sag shows as the firmware's clock drop — or on
  //   the load graph where there is no clock column (an older server cannot send dips anyway).
  const hasClock = rows.some((r) => r.length > 5 && r[5] > 0);
  if (rows.some((r) => r[1] > 0))
    parts.unshift(spark(rows, 1, 'CPU LOAD', (n) => n.toFixed(2), hasClock ? [] : marks));
  // Only draw temperature where there is one — an empty box is worse than no box.
  if (rows.some((r) => r[2] > 0)) parts.splice(1, 0, spark(rows, 2, 'CPU TEMP °C', (n) => n.toFixed(1)));
  // ★★ THE CLOCK IS WHERE A SAGGING SUPPLY BECOMES VISIBLE. Temperature stays fine and load looks
  //    ordinary while the governor quietly runs the machine slower, so the dip only shows here.
  //    Drawn next to the load so the two can be read together.
  //    ★ Older servers send five columns; index 5 is simply absent and no box is drawn.
  if (hasClock)
    parts.splice(1, 0, spark(rows, 5, marks.length ? 'CPU CLOCK MHz · DIPS' : 'CPU CLOCK MHz',
                             (n) => n.toFixed(0), marks));
  $('adminGraphs').innerHTML = parts.join('');
}

// ── The RX888's gain history ──────────────────────────────────────────────────────────────────
//
// ★★ b101 (Stuart 12-03): "keep the readout but move the graph to the actual admin page above the map, as here it is
//    too small to be readable". The AGC STATUS line stays in the SDR HARDWARE panel; the charts are here, one block per
//    RX888 on this server, and nothing at all on a server without one (AGENTS.md: a control that only works on one radio
//    should not be there — a chart that is always empty is the same fault).
// ★★ PAGE-LOAD RULES: asked only while this page is open (refresh() is the only caller and stops on close), at most
//    once every 30 s per radio. The 24-hour chart moves an hour at a time, so it is redrawn only when a new hour lands or
//    5 minutes have passed — the hour chart and the day chart come in the one ~3 KB reply (FrontEndHistory), so there is
//    no second request to space out.
const RX_HIST_FLOOR_MS = 30_000, RX_DAY_REDRAW_MS = 5 * 60_000;
const rxHist = new Map<string, { at: number; busy: boolean; mins: Rx888Rec[]; hours: Rx888Rec[];
                                 dayAt: number; dayKey: string; daySvg: string; dayW: number; label: string; err: boolean }>();
let rxResizeWired = false;

function rxBlockWidth(): number {
  const el = document.getElementById('adminRx888');
  return Math.max(280, (el?.clientWidth || 640) - 22);   // the block's own padding + border
}

function drawRx888Blocks(serials: string[]) {
  const host = document.getElementById('adminRx888');
  if (!host) return;
  const W = rxBlockWidth(), nowMs = Date.now();
  host.innerHTML = serials.map((serial) => {
    const h = rxHist.get(serial);
    if (!h) return '';
    let body: string;
    if (!h.mins.length && !h.hours.length) {
      body = `<p class="dim">${h.err ? 'The radio did not answer for its history — trying again in 30 seconds.'
                                       : 'The first minute is still being gathered.'}</p>`;
    } else {
      const hourSvg = h.mins.length ? rx888ChartSvg(h.mins, 60, 3600, 'LAST HOUR · per minute', W) : '';
      const last = h.hours[h.hours.length - 1];
      const key = h.hours.length ? `${h.hours.length}:${last[0]}` : '';
      if (h.hours.length && (key !== h.dayKey || h.dayW !== W || nowMs - h.dayAt >= RX_DAY_REDRAW_MS || !h.daySvg)) {
        h.daySvg = rx888ChartSvg(h.hours, 3600, 86400, 'LAST 24 HOURS · per hour', W);
        h.dayKey = key; h.dayW = W; h.dayAt = nowMs;
      }
      body = rx888Legend() + hourSvg + (h.hours.length ? h.daySvg : '');
    }
    return `<div class="aRx" data-serial="${esc(serial)}"><div class="h">${esc(h.label)}</div>${body}</div>`;
  }).join('');
}

function renderRx888(radios: Array<{ radio: string; serial?: string; data: any }>) {
  const sec = document.getElementById('secRx888');
  const rx = radios.filter((r) => r.data?.radio?.present && r.data.radio.driver === 'rx888');
  if (sec) sec.hidden = rx.length === 0;
  const panel = document.getElementById('adminPanel');
  if (!rx.length) { if (panel) delete panel.dataset.scrollTo; return; }
  const serials = rx.map((r) => r.serial || '');
  const now = Date.now();
  for (const r of rx) {
    const serial = r.serial || '';
    let h = rxHist.get(serial);
    if (!h) { h = { at: 0, busy: false, mins: [], hours: [], dayAt: 0, dayKey: '', daySvg: '', dayW: 0, label: '', err: false }; rxHist.set(serial, h); }
    h.label = r.radio || 'RX888';
    if (h.busy || (h.at && now - h.at < RX_HIST_FLOOR_MS)) continue;
    h.at = now; h.busy = true;
    const url = serial ? `${machineBase()}/r/${encodeURIComponent(serial)}/vibeserver/rx888-history`
                       : `${base()}/vibeserver/rx888-history`;
    const hh = h;
    void fetch(readAuthUrl(url), { cache: 'no-store' })
      .then((resp) => (resp.ok ? resp.json() : null))
      .then((j) => { hh.err = !j; if (j) { hh.mins = rx888Recs(j.min); hh.hours = rx888Recs(j.hour); } })
      .catch(() => { hh.err = true; })
      .finally(() => { hh.busy = false; if (open) drawRx888Blocks(serials); });
  }
  drawRx888Blocks(serials);
  if (!rxResizeWired) {
    rxResizeWired = true;
    let t = 0;
    window.addEventListener('resize', () => {
      if (!open) return;
      window.clearTimeout(t);
      t = window.setTimeout(() => drawRx888Blocks([...document.querySelectorAll<HTMLElement>('#adminRx888 .aRx')]
        .map((b) => b.dataset.serial || '')), 200);
    });
  }
  // ★ Opened from the hardware panel's GAIN HISTORY link: land on the charts, once — after this refresh has drawn the
  //   rest of the page (the listener and history sections are unhidden later in the same pass; scrolling before that
  //   left the page too short to reach the charts and it stayed at the top).
  if (panel?.dataset.scrollTo === 'secRx888' && sec) {
    delete panel.dataset.scrollTo;
    window.setTimeout(() => { if (open && !sec.hidden) sec.scrollIntoView?.({ block: 'start' }); }, 0);
  }
}

// ── Where listeners come from ────────────────────────────────────────────────────────────────

/** ★★ A BAR PER COUNTRY, counted by DISTINCT ADDRESS over the last day (the server does the
 *  counting — see ConnLog::topCountriesJson for why connections would be the wrong unit).
 *  ★ Plain divs rather than a chart library: eight labelled bars do not justify a dependency,
 *    and this page may be opened over 4G from a field. */
/** ★★★ ROUGH CENTRE OF EACH COUNTRY, for dropping a flag on the map.
 *
 *  ★★ APPROXIMATE ON PURPOSE and that is not a compromise: the marker is a FLAG, sized by how many
 *     people came from there. Nobody reads a position off it, and a country the size of Russia has
 *     no single honest point anyway. Close enough to land in the right country is the whole
 *     requirement.
 *  ★ Unknown codes are simply not drawn — an unplaced flag would sit at 0,0 in the Atlantic and
 *    look like a real visitor from the middle of the ocean. Add a row when one shows up. */
/** ★★ THE NAME, because a flag and two letters are not recognisable to most people. "LV: 1" tells
 *  an owner nothing; "Latvia — 1 visitor" tells them everything (Stuart, 2026-08-19: "some of
 *  these country codes and flags are not easily recognisable").
 *  ★ Deliberately WIDER than CC_POS: this also names the flags in the listeners table and the
 *    landing-page rows, which see countries the map has no position for. A code with no name here
 *    falls back to the code itself, which is what the page showed before. */
const CC_NAME: Record<string, string> = {
  AE:'United Arab Emirates', AR:'Argentina', AT:'Austria', AU:'Australia', BD:'Bangladesh',
  BE:'Belgium', BG:'Bulgaria', BR:'Brazil', BY:'Belarus', CA:'Canada', CH:'Switzerland',
  CL:'Chile', CN:'China', CO:'Colombia', CR:'Costa Rica', CY:'Cyprus', CZ:'Czechia',
  DE:'Germany', DK:'Denmark', DO:'Dominican Republic', DZ:'Algeria', EC:'Ecuador',
  EE:'Estonia', EG:'Egypt', ES:'Spain', ET:'Ethiopia', FI:'Finland', FR:'France',
  GB:'United Kingdom', GE:'Georgia', GR:'Greece', GT:'Guatemala', HK:'Hong Kong',
  HR:'Croatia', HU:'Hungary', ID:'Indonesia', IE:'Ireland', IL:'Israel', IN:'India',
  IQ:'Iraq', IR:'Iran', IS:'Iceland', IT:'Italy', JP:'Japan', KE:'Kenya', KR:'South Korea',
  KZ:'Kazakhstan', LT:'Lithuania', LU:'Luxembourg', LV:'Latvia', MA:'Morocco', MD:'Moldova',
  MX:'Mexico', MY:'Malaysia', NG:'Nigeria', NL:'Netherlands', NO:'Norway', NZ:'New Zealand',
  PA:'Panama', PE:'Peru', PH:'Philippines', PK:'Pakistan', PL:'Poland', PT:'Portugal',
  PY:'Paraguay', QA:'Qatar', RO:'Romania', RS:'Serbia', RU:'Russia', SA:'Saudi Arabia',
  SE:'Sweden', SG:'Singapore', SI:'Slovenia', SK:'Slovakia', TH:'Thailand', TN:'Tunisia',
  TR:'Türkiye', TW:'Taiwan', UA:'Ukraine', US:'United States', UY:'Uruguay', VE:'Venezuela',
  VN:'Vietnam', ZA:'South Africa',
};
const ccName = (cc?: string) => CC_NAME[String(cc || '').toUpperCase()] || String(cc || '');

const CC_POS: Record<string, [number, number]> = {
  AE:[24,54], AR:[-34,-64], AT:[47.5,14], AU:[-25,134], BE:[50.8,4.5], BG:[42.7,25.5],
  BR:[-10,-52], CA:[58,-100], CH:[46.8,8.2], CL:[-33,-71], CN:[35,105], CO:[4,-73],
  CZ:[49.8,15.5], DE:[51,10], DK:[56,10], EE:[58.6,25], EG:[27,30], ES:[40,-4],
  ET:[9,39], FI:[64,26], FR:[46.5,2.5], GB:[54,-2.5], GR:[39,22], GT:[15.5,-90.3],
  HK:[22.3,114.2], HR:[45.2,15.5], HU:[47,19.5], ID:[-2,118], IE:[53.3,-8],
  IL:[31.5,34.8], IN:[22,79], IQ:[33,44], IS:[65,-18], IT:[42.8,12.6], JP:[36,138],
  KE:[0.2,37.9], KR:[36.5,127.8], LT:[55.2,23.9], LU:[49.8,6.1], LV:[56.9,24.6],
  MA:[32,-6], MX:[23,-102], MY:[4.2,102], NG:[9.1,8.7], NL:[52.2,5.5], NO:[62,10],
  NZ:[-41,174], PA:[8.5,-80], PE:[-10,-76], PH:[12.9,121.8], PK:[30,70], PL:[52,19.5],
  PT:[39.5,-8], RO:[45.9,25], RS:[44,21], RU:[57,60], SA:[24,45], SE:[62,15],
  SG:[1.35,103.8], SI:[46.1,14.8], SK:[48.7,19.7], TH:[15,101], TR:[39,35],
  TW:[23.7,121], UA:[49,32], US:[39.5,-98.5], UY:[-33,-56], VE:[7,-66], VN:[16,107],
  ZA:[-29,24.7],
};

let ccMap: any = null;               // the map (Leaflet, or the GPU map's Leaflet-shaped adapter)
let ccL: any = null;                 // ★ the L that made ccMap — the markers must come from the same one
let ccMarkers: any[] = [];
let ccMapPending: Promise<boolean> | null = null;
let leafletPending: Promise<boolean> | null = null;

/** ★★ LOADED ONLY WHEN AN OWNER OPENS ADMIN — from THIS server's /vs/ (leafletAsset.ts), never a CDN.
 *  ★★★ THE PAGE MUST NOT DEPEND ON IT. A map that cannot load must cost nothing but a map: this
 *      resolves FALSE on failure and the bar chart stays.
 *  ★ Leaflet used to come from unpkg.com with no integrity, running on this origin — where the admin
 *    ticket lives. It is compiled into the server now, with an SRI hash, and works with no internet. */
function loadLeaflet(): Promise<boolean> {
  if ((window as any).L) return Promise.resolve(true);
  if (leafletPending) return leafletPending;
  leafletPending = loadLeafletInto(document);
  return leafletPending;
}

/** The dark world map, with a flag per country sized by how many distinct addresses came from it. */
async function renderCountryMap(list: any[]): Promise<boolean> {
  const host = document.getElementById('adminCountryMap');
  if (!host || !list.length) return false;
  // ★ Made ONCE, however many 2-second refreshes arrive while the scripts are still loading.
  if (!ccMapPending) ccMapPending = makeCountryMap(host);
  if (!await ccMapPending) { ccMapPending = null; return false; }
  const L = ccL;
  drawCountryMarkers(L, list);
  return true;
}

/* ★★★ THE GPU MAP FIRST, SERVED BY THIS SERVER (Stuart, 2026-09-28: "the new maps serving for their
 *     admin pages"). MapLibre, the style, the fonts and the packs all come from /mapgl/ on this
 *     machine, so the map needs no internet at all — which the Leaflet path below never managed, as
 *     its own note says. The adapter answers the same L.map / L.marker / L.divIcon calls, so the
 *     markers below are drawn by one piece of code whichever map is underneath.
 *  ★ No WebGL 2, an older server without /mapgl/, or any failure: today's Leaflet map, unchanged. */
async function makeCountryMap(host: HTMLElement): Promise<boolean> {
  const kit = await probeMapGL();
  if (kit && await loadMapGLScripts(kit.base)) {
    host.hidden = false;
    host.style.height = '360px';
    const w = window as any;
    let vm: any = null;
    try {
      vm = w.VibeMapGL.createNow(host, {
        style: kit.style, load: mapglLoad, base: kit.base, rangeBase: kit.base, detail: kit.detail,
        profile: 'admin', center: [5, 25], zoom: 0,
      });
      if (vm) {
        ccL = w.VibeMapGLCompat.install(vm);
        ccMap = ccL.map(host, { scrollWheelZoom: false });
        ccL.control.zoom({ position: 'topleft' }).addTo();
        vm.ready.catch((e: unknown) => console.error('Admin GPU map: the style did not load', e));
        return true;
      }
    } catch (e) {
      console.error('Admin GPU map failed — using the Leaflet map', e);
      try { vm?.destroy(); } catch (e2) { console.error('Admin GPU map: tidy-up failed', e2); }
      ccMap = null; ccL = null;
    }
  }
  if (!await loadLeaflet()) return false;
  // ★ Before anything is drawn: if the renderer's file cannot be fetched (a link that dropped),
  //   answer "no map" and let the next refresh try again, rather than drawing an empty frame.
  try { await ensureVibeMap(); } catch (e) { console.error('Admin map: the renderer did not load', e); return false; }
  const L = (window as any).L;
  ccL = L;

  {
    host.hidden = false;
    host.style.height = '360px';
    ccMap = L.map(host, {
      worldCopyJump: true, zoomControl: true, attributionControl: true,
      // ★ Nobody navigates this map; it is a picture of where people are. Scroll-zoom would steal
      //   the page's scroll wheel on the way past it, which is the classic embedded-map annoyance.
      scrollWheelZoom: false,
    }).setView([25, 5], 1);
    /* ★★★ NO TILE PROVIDER AT ALL — AND THE HISTORY IS WHY. This map went CARTO → OSM → ours in
     *     a month, because a tile provider is a third party whose terms move under you:
     *       • CARTO began requiring a key and stamped unauthenticated tiles "API KEY REQUIRED"
     *         across the map — still HTTP 200, still a valid PNG, so NOTHING ERRORED (2026-08-26).
     *       • openstreetmap.org then BLOCKED us for hammering a free service from three clients
     *         at once (2026-09-26) — Stuart's PC showed the blocked-tile image while his Mac,
     *         serving cached tiles, still drew the map.
     *     Both failures were SILENT to code and visible only to a human looking at the picture.
     * ★★ So the map is ours now: vector data served by THIS server at /mapdata/v1/, rendered by
     *    the same web/mapkit/vibemap.js the directory and the app use. No key, no terms, no
     *    rate limit, and it works on a LAN with no route to the internet.
     * ★ The old dark CSS filter on the tile pane is gone with the tiles — the vector map is dark
     *   by design, and filtering it would fight its own palette. */
    /* ★★★ OUR OWN VECTOR BASEMAP — no tiles, no third party, works with no internet. We were
     *  BLOCKED by openstreetmap.org on 2026-09-26 for hammering a free service from three clients,
     *  and this was one of the three. The data comes from THIS server at /mapdata/v1/.
     *  ★★ The 'admin' PROFILE: borders and country NAMES, nothing else. This map answers ONE
     *     question — which countries are people connecting from — and a town, an airport or a road
     *     is noise behind the flag pins. Stuart, 2026-09-27: *"Admin map simply needs the boarders
     *     and country names"*.
     *  ★ The dark CSS filter that used to sit on the tile pane is gone with the tiles: the vector
     *    map is already dark by design, and filtering it would fight its own palette. */
    (window as any).VibeMap.attach(ccMap, { dataBase: dataUrl('/mapdata/v1/'), profile: 'admin' });
  }
  return true;
}

function drawCountryMarkers(L: any, list: any[]) {
  ccMarkers.forEach((m) => ccMap.removeLayer(m));
  ccMarkers = [];
  const max = Math.max(...list.map((c) => Number(c.n) || 0), 1);
  for (const c of list) {
    const pos = CC_POS[String(c.cc || '').toUpperCase()];
    if (!pos) continue;
    const n = Number(c.n) || 0;
    // ★★ SQUARE ROOT, NOT LINEAR. With 21 from the US and 1 from most others, a linear scale makes
    //    every other country a speck — the visitors are the interesting part and they are the small
    //    numbers. Area-proportional is also what the eye actually reads from a symbol.
    const size = 14 + Math.round(22 * Math.sqrt(n / max));
    const icon = L.divIcon({
      className: '',
      html: `<div style="display:flex;align-items:center;gap:4px;white-space:nowrap;`
          + `transform:translate(-50%,-50%);text-shadow:0 1px 3px #000">`
          + `<span style="font-size:${size}px;line-height:1">${flag(c.cc) || ''}</span>`
          + `<span style="font:600 12px/1 ui-monospace,monospace;color:#ffb833">${n}</span></div>`,
      iconSize: [0, 0],
    });
    // ★ The tooltip has room for the whole sentence, so say it: "Latvia — 1 visitor".
    ccMarkers.push(L.marker(pos, {
      icon, title: `${ccName(c.cc)} — ${n} visitor${n === 1 ? '' : 's'}`,
    }).addTo(ccMap));
  }
}

function renderCountries(list: any[]) {
  const wrap = $('adminCountries');
  const none = $('adminNoCountries');
  if (!list.length) {
    // ★★ SAY WHY IT IS EMPTY. On a fresh install the country data has not downloaded yet, and an
    //    empty chart with no explanation reads as "nobody has ever connected" — a different and
    //    much more alarming statement than "we do not know yet".
    wrap.innerHTML = '';
    none.hidden = false;
    return;
  }
  none.hidden = true;
  const max = Math.max(...list.map((c) => c.n), 1);
  wrap.innerHTML = list.map((c) => `
    <div class="ccRow" title="${esc(ccName(c.cc))}">
      <span class="ccFlag">${flag(c.cc)}</span>
      <span class="ccName">${esc(c.cc)}</span>
      <span class="ccBar"><i style="width:${(100 * c.n / max).toFixed(1)}%"></i></span>
      <span class="ccN">${Number(c.n) || 0}</span>
    </div>`).join('');
}


/**
 * What connected, in two words. The raw User-Agent is long and mostly boilerplate, and an owner
 * scanning a listener list wants "is this a person, and which of my apps" — not a version string.
 * ★ VibeSDR Jr MUST be tested first: its agent ("VibeSDR Jr/1.0 (watchOS)") contains "VibeSDR",
 *   so the obvious order silently counts every watch as a phone.
 * ★ An empty agent is normal, not suspicious: a browser cannot set one on a WebSocket.
 */
export function clientKind(agent: string | undefined): string {
  const a = (agent || '').trim();
  if (!a) return 'browser';
  if (/vibesdr\s*jr/i.test(a)) return 'VibeSDR Jr';
  if (/vibesdr/i.test(a)) return 'VibeSDR';
  if (/mozilla|safari|chrome|firefox|edg\//i.test(a)) return 'browser';
  // ★ OUR OWN PROBES, named so they are not mistaken for visitors. tools/vibeserver-probes send
  //   this; before they did, Node's bare `User-Agent: node` filed them under "other" and they
  //   quietly inflated the connection history on the public demo.
  if (/vibesdr-probe/i.test(a)) return 'probe';
  if (/bot|crawl|spider|curl|wget|python|scan|^node$|undici/i.test(a)) return 'bot';
  return 'other';
}

function clientLabel(agent: string | undefined): string {
  const k = clientKind(agent);
  const raw = (agent || '').slice(0, 90);
  // ★ The full agent stays available on hover — the short label is for scanning, not for hiding.
  return k === 'browser' && !raw
    ? '<span class="dim">browser</span>'
    : `<span title="${esc(raw)}">${esc(k)}</span>`;
}


// ── The whole machine, not one radio ─────────────────────────────────────────────────────────
//
// ★★★ AN OWNER ASKS ABOUT THE SERVER, NOT ABOUT A PROCESS. With a radio per process, opening the
//     admin page from the RTL showed only the RTL — "no point me being on the RTL and not seeing
//     what is going on with the airspy or SDRplay" (Stuart, 2026-08-08). Every radio's admin API
//     is reachable through the front door at /r/<serial>/…, and the admin TICKET is valid across
//     processes, so this needs no new server plumbing: ask each one and merge.
// ★★ One slow or dead radio must not blank the page. Each is fetched independently and a failure
//    contributes nothing rather than throwing the whole refresh away.
let radioList: Array<{ serial: string; label: string }> = [];

async function discoverRadios(): Promise<void> {
  try {
    const r = await fetch(`${machineBase()}/vibeserver/radios`, { cache: 'no-store' });
    if (!r.ok) return;
    const j = await r.json();
    radioList = (Array.isArray(j?.radios) ? j.radios : [])
      .map((x: any) => ({ serial: String(x.serial || ''), label: String(x.label || x.serial || '') }))
      .filter((x: { serial: string }) => x.serial);
  } catch { /* one radio, or an older server: fall back to just this process */ }
}

/** Ask every radio the same question at once, tagging each answer with the radio it came from.
 *  `extra(serial)` adds query parameters per radio ('' = the single-process case). */
async function fromEveryRadio(path: string, extra: (serial: string) => string = () => ''):
    Promise<Array<{ radio: string; serial: string; data: any }>> {
  if (!radioList.length) {
    try { return [{ radio: '', serial: '', data: await get(path, extra('')) }]; } catch { return []; }
  }
  const q = await qCached();
  const out = await Promise.all(radioList.map(async (r) => {
    try {
      const x = extra(r.serial);
      const resp = await fetch(`${machineBase()}/r/${encodeURIComponent(r.serial)}/vibeserver/admin/${path}?${q}${x ? '&' + x : ''}`,
                               { cache: 'no-store' });
      if (!resp.ok) return null;
      return { radio: r.label, serial: r.serial, data: await resp.json() };
    } catch { return null; }
  }));
  return out.filter(Boolean) as Array<{ radio: string; serial: string; data: any }>;
}

/* ★★★ THE TWO BIG ANSWERS ARE ASKED FOR AS CHANGES, NOT AS WHOLES (2026-10-01).
 *  Every 2 s this page pulled the whole connection log (~100 KB) and the whole hour of history
 *  (~100 KB) from the receiver — up the owner's uplink, through the same tunnel as every listener's
 *  audio, and built on a Pi 2 whose DSP was dropping buffers while the page was open. The
 *  connection log changes when somebody arrives or leaves, the history grows by a row per poll.
 *  ★ So: the log is fetched with the generation we already hold (`gen=`) and the server answers
 *    `unchanged` when it is the same; the history asks for the rows `after` the last one it has.
 *  ★★ BOTH DEGRADE TO THE OLD BEHAVIOUR. An older server ignores the parameters and sends the
 *     whole thing — no `gen`, no `after` in the reply — and the page then takes it whole, exactly
 *     as before. Nothing here assumes the server understood. */
const connCache = new Map<string, { gen: string; data: any }>();
let histRows: number[][] = [];
let histFields: string[] = [];
const HIST_MAX = 3600;     // ★ the server's own ring (History::kMax)

async function connectionsFromEveryRadio(): Promise<Array<{ radio: string; data: any }>> {
  const all = await fromEveryRadio('connections', (serial) => {
    const c = connCache.get(serial);
    return c ? `gen=${encodeURIComponent(c.gen)}` : '';
  });
  return all.map((r) => {
    const c = connCache.get(r.serial);
    if (r.data?.unchanged && c) return { radio: r.radio, data: c.data };
    if (r.data?.gen !== undefined) connCache.set(r.serial, { gen: String(r.data.gen), data: r.data });
    else connCache.delete(r.serial);       // ★ an older server: nothing to compare against next time
    return { radio: r.radio, data: r.data };
  });
}

async function historyTail(): Promise<any> {
  const last = histRows.length ? Number(histRows[histRows.length - 1][0]) || 0 : 0;
  // ★ Ask from the second BEFORE the last row we hold, and drop what we already have: two samples
  //   can share an epoch second, and asking strictly after it would lose the second of them.
  const h = await get('history', last > 1 ? `after=${last - 1}` : '');
  const rows: number[][] = Array.isArray(h?.rows) ? h.rows : [];
  if (Array.isArray(h?.fields)) histFields = h.fields;
  if (h?.after === undefined || !last) {
    histRows = rows;                       // ★ the whole ring (first poll, or an older server)
  } else {
    let have = 0;                          // rows we already hold from the second `last`
    for (let i = histRows.length - 1; i >= 0 && Number(histRows[i][0]) === last; i--) have++;
    for (const r of rows) {
      const at = Number(r[0]) || 0;
      if (at < last) continue;
      if (at === last && have > 0) { have--; continue; }
      histRows.push(r);
    }
    if (histRows.length > HIST_MAX) histRows = histRows.slice(histRows.length - HIST_MAX);
  }
  return { fields: histFields, rows: histRows };
}

/**
 * ★★★ THE FAN-OUT MUST CARRY A TICKET, NEVER A NONCE. q() fetches a nonce from THIS process and
 *     signs it; every other radio is a different process with its own nonce store and rejects it
 *     out of hand. So a panel opened from a radio with the menu password could talk to that radio
 *     and to nothing else — the merged view would be silently one radio wide.
 * ★ If there is no ticket yet (opened with a password rather than from the landing page), mint one
 *   here: the admin-ticket endpoint takes ordinary admin proof, and what it returns every process
 *   on the machine accepts. One credential, one poll.
 */
/* ── ★★★ V12 THE OWNER'S SCANS (admin page → WHAT THIS RECEIVER HAS LEARNED) ─────────────────────────────────────────
 *  Stuart, 2026-11-04: "in here is where there should be a button for FM scan and DAB scan so a server admin can trigger
 *  a scan on a server". Each radio answers for itself (GET /vibeserver/admin/bandscan): both scans' state and, in words,
 *  why each may not start. A button is drawn only where its radio can scan NOW (never greyed — AGENTS.md); the reason
 *  takes its place otherwise. The words are the clients' own (src/services/dabBandScan.ts). */
async function bandScanUrl(serial: string, extra: string): Promise<string> {
  const qs = serial ? await qCached() : await q();
  const root = serial ? `${machineBase()}/r/${encodeURIComponent(serial)}` : base();
  return `${root}/vibeserver/admin/bandscan?${qs}${extra ? '&' + extra : ''}`;
}
let scansBusy = false;
async function renderScans(): Promise<void> {
  const box = document.getElementById('admScans');
  if (!box || scansBusy) return;
  scansBusy = true;
  try {
    const all = await fromEveryRadio('bandscan');
    const rows = all.filter((r) => r.data && !r.data.none);
    const note = document.getElementById('admScansNote');
    if (note) note.hidden = rows.length === 0;
    const many = rows.length > 1;
    box.innerHTML = rows.map((r) => {
      const d = r.data;
      const dab = parseDabScan(d.dab), fm = parseFmScan(d.fm);
      const running = !!(dab?.running || fm?.running);
      const btn = (band: 'dab' | 'fm', act: 'start' | 'cancel', label: string) =>
        `<button class="btn" data-serial="${esc(r.serial)}" data-band="${band}" data-act="${act}">${label}</button>`;
      const parts: string[] = [];
      if (dab?.running && dab.by !== 'dxscan') parts.push(btn('dab', 'cancel', 'CANCEL DAB SCAN'));
      else if (fm?.running) parts.push(btn('fm', 'cancel', 'CANCEL FM SCAN'));
      else if (!running) {
        if (!d.dabWhyNot) parts.push(btn('dab', 'start', 'DAB SCAN'));
        if (!d.fmWhyNot) parts.push(btn('fm', 'start', 'FM SCAN'));
      }
      const lines: string[] = [];
      if (d.error) lines.push(String(d.error));
      if (dab && dab.by !== 'dxscan' && (dab.running || dab.finished)) lines.push(`DAB: ${dabScanLine(dab)}`);
      if (fm && (fm.running || fm.finished)) lines.push(fmScanLine(fm));
      if (!running && d.dabWhyNot) lines.push(`DAB scan not available: ${d.dabWhyNot}`);
      if (!running && d.fmWhyNot) lines.push(`FM scan not available: ${d.fmWhyNot}`);
      const pct = dab?.running ? (dab.total ? dab.done / dab.total : 0) : fm?.running ? (fm.total ? fm.done / fm.total : 0) : -1;
      return `<div class="admScanRow">${many ? `<b>${esc(r.radio)}</b> ` : ''}<div class="aActions">${parts.join('')}</div>`
        + (pct >= 0 ? `<div class="admScanBar"><i style="width:${Math.round(pct * 100)}%"></i></div>` : '')
        + lines.map((l) => `<p class="dim wrap">${esc(l)}</p>`).join('') + `</div>`;
    }).join('');
    box.querySelectorAll<HTMLButtonElement>('button[data-band]').forEach((b) => {
      b.onclick = async () => {
        const band = b.dataset.band!, act = b.dataset.act!;
        if (act === 'start' && !window.confirm(band === 'dab'
          ? 'Scan every DAB block on this radio now?\n\nAnybody listening is moved with the radio and locked out until it ends (about 2 minutes); the radio then goes back to where it was.'
          : 'Scan the FM band on this radio now?\n\nAnybody listening is moved with the radio and locked out until it ends (about a minute); the radio then goes back to where it was.')) return;
        b.disabled = true;
        try {
          await fetch(await bandScanUrl(b.dataset.serial || '', `band=${band}&act=${act}`), { method: 'POST', body: '{}' });
        } catch { /* the next refresh says what is true */ }
        scansBusy = false;
        void renderScans();
      };
    });
  } finally { scansBusy = false; }
}

/* ── ★★ V12 AUTO-PPM, per radio (admin page → WHAT THIS RECEIVER HAS LEARNED) ────────────────────────────────────────
 *  Each radio answers GET /vibeserver/admin/autoppm with its afc state (LocalSdrShim::afcJson); a row only where the radio
 *  can use it (available). The owner's line, RESET while something is learned or it is suspended, TURN OFF / ON, and the
 *  sentence that says what to do when tuning looks off. */
let afcBusy = false;
async function renderAfc(): Promise<void> {
  const box = document.getElementById('admAfc');
  if (!box || afcBusy) return;
  afcBusy = true;
  try {
    const all = await fromEveryRadio('autoppm');
    const rows = all.filter((r) => r.data && !r.data.none && r.data.available);
    const many = rows.length > 1;
    box.innerHTML = rows.map((r) => {
      const a = r.data;
      const btn = (act: string, label: string) => `<button class="btn" data-serial="${esc(r.serial)}" data-afc="${act}">${label}</button>`;
      const parts: string[] = [];
      if (a.on && (a.state === 'applied' || a.state === 'checking' || a.state === 'suspended')) parts.push(btn('reset=1', 'RESET AUTO PPM'));
      parts.push(btn(a.on ? 'on=0' : 'on=1', a.on ? 'TURN OFF AUTO PPM' : 'TURN ON AUTO PPM'));
      return `<div class="admScanRow">${many ? `<b>${esc(r.radio)}</b> ` : ''}<p class="wrap"${a.state === 'suspended' ? ' style="color:#ff6b6b"' : ''}>${esc(String(a.line || ''))}</p>`
        + `<div class="aActions">${parts.join('')}</div>`
        + `<p class="dim wrap">If tuning looks off on this radio, turn this off to return to your manual setting.</p></div>`;
    }).join('');
    box.querySelectorAll<HTMLButtonElement>('button[data-afc]').forEach((b) => {
      b.onclick = async () => {
        b.disabled = true;
        const serial = b.dataset.serial || '';
        try {
          const qs = serial ? await qCached() : await q();
          const root = serial ? `${machineBase()}/r/${encodeURIComponent(serial)}` : base();
          await fetch(`${root}/vibeserver/admin/autoppm?${qs}&${b.dataset.afc}`, { method: 'POST', body: '{}' });
        } catch { /* the next refresh says what is true */ }
        afcBusy = false;
        void renderAfc();
      };
    });
  } finally { afcBusy = false; }
}

/* ── ★★ V12 beta94 THE ADS-B RANGE OUTLINE, per radio (admin page → WHAT THIS RECEIVER HAS LEARNED) ────────────────────
 *  Stuart, 2026-11-25: "in the admin section with the aircraft settings an option to reset the adsb range ring". Each radio
 *  answers GET /vibeserver/admin/adsbrange (vibe_adsb_range.h json + available); a row only where it can run ADS-B. The
 *  window it is drawn over (7 / 30 / 90 days, all time) and RESET RANGE OUTLINE, confirmed first. */
const RANGE_MONTHS = ['Jan', 'Feb', 'Mar', 'Apr', 'May', 'Jun', 'Jul', 'Aug', 'Sep', 'Oct', 'Nov', 'Dec'];
export function adsbRangeLine(d: any, nowSec: number): string {
  const day = (t: number) => { const x = new Date(t * 1000); return `${x.getUTCDate()} ${RANGE_MONTHS[x.getUTCMonth()]}`; };
  const c = (o: any) => (o && Number(o.km) > 0 ? `${Math.round(Number(o.km) / 1.852)} NM at ${Math.round(Number(o.brg))}\u00b0, ${day(Number(o.at))}` : '');
  if (!d || !d.record) return 'Nothing heard yet \u2014 it builds as aircraft are heard in ADS-B.';
  const since = Number(d.since) || 0;
  const days = since > 0 ? Math.max(1, Math.ceil((nowSec - since) / 86400)) : 0;
  const parts = [days ? `Built over ${days} ${days === 1 ? 'day' : 'days'}` : 'Built'];
  const f = c(d.far);
  parts.push(f ? `furthest ${f}` : `nothing in the last ${d.window} days`);
  const r = c(d.record);
  if (r && r !== f) parts.push(`furthest ever ${r}`);
  return parts.join(' \u00b7 ');
}
let rangeBusy = false;
async function renderAdsbRange(): Promise<void> {
  const box = document.getElementById('admAdsbRange');
  if (!box || rangeBusy) return;
  if (box.contains(document.activeElement) && document.activeElement?.tagName === 'SELECT') return;   // ★ never redrawn under an open choice
  rangeBusy = true;
  try {
    const all = await fromEveryRadio('adsbrange');
    const rows = all.filter((r) => r.data && !r.data.none && r.data.available);
    const many = rows.length > 1;
    const nowSec = Date.now() / 1000;
    box.innerHTML = rows.map((r) => {
      const d = r.data;
      const w = Number(d.window);
      const opt = (v: number, l: string) => `<option value="${v}"${w === v ? ' selected' : ''}>${l}</option>`;
      return `<div class="admScanRow"><b>ADS-B RANGE OUTLINE${many ? ` \u2014 ${esc(r.radio)}` : ''}</b>`
        + `<p class="wrap">${esc(adsbRangeLine(d, nowSec))}</p>`
        + `<div class="aActions"><label class="dim">DRAWN OVER <select data-serial="${esc(r.serial)}" data-rangewin>`
        + opt(7, 'the last 7 days') + opt(30, 'the last 30 days') + opt(90, 'the last 90 days') + opt(0, 'all time') + `</select></label>`
        + `<button class="btn" data-serial="${esc(r.serial)}" data-radio="${esc(r.radio)}" data-rangereset>RESET RANGE OUTLINE</button></div>`
        + `<p class="dim wrap">The map's RANGE outline: the furthest aircraft this radio has heard on each bearing over that many days, `
        + `so one day's exceptional range fades out again. The furthest catch ever is kept until you reset it.</p></div>`;
    }).join('');
    const post = async (serial: string, extra: string) => {
      const qs = serial ? await qCached() : await q();
      const root = serial ? `${machineBase()}/r/${encodeURIComponent(serial)}` : base();
      await fetch(`${root}/vibeserver/admin/adsbrange?${qs}&${extra}`, { method: 'POST', body: '{}' });
    };
    box.querySelectorAll<HTMLButtonElement>('button[data-rangereset]').forEach((b) => {
      b.onclick = async () => {
        const who = b.dataset.radio ? b.dataset.radio : 'this radio';
        if (!window.confirm(`Clear the range outline for ${who}? It starts again from the next aircraft heard.`)) return;
        b.disabled = true;
        try { await post(b.dataset.serial || '', 'reset=1'); } catch { /* the next refresh says what is true */ }
        rangeBusy = false;
        void renderAdsbRange();
      };
    });
    box.querySelectorAll<HTMLSelectElement>('select[data-rangewin]').forEach((sel) => {
      sel.onchange = async () => {
        sel.disabled = true;
        try { await post(sel.dataset.serial || '', `window=${encodeURIComponent(sel.value)}`); } catch { /* as above */ }
        rangeBusy = false;
        void renderAdsbRange();
      };
    });
  } finally { rangeBusy = false; }
}

/* ── ★★ V12 beta96 AIRCRAFT FEEDS + SHARE ADS-B WITH FLIGHT TRACKERS, SERVER-LEVEL (GET /vibeserver/admin/adsbfeed, answered by
 *  the front door or a Simple server: vibe_beast.h statusJson + vibe_feeds.h "sources") ──
 *  Stuart 2026-11-26: feeds are not radios; the server is a middle man. Each source (connected / listening / down, msg/s,
 *  aircraft, the last error) and what the hub sends where. Read-only; the settings are on the Setup page's SERVER tab. */
const fmtBytes = (n: number) => (n >= 1e9 ? `${(n / 1e9).toFixed(1)} GB` : n >= 1e6 ? `${(n / 1e6).toFixed(1)} MB` : n >= 1e3 ? `${Math.round(n / 1e3)} kB` : `${n} B`);
export function adsbFeedLines(d: any): string[] {
  const out: string[] = [];
  // ★ a Beast feed radio (an older server): where its ADS-B comes from, first (connected, msg/s — or what is wrong, in words)
  if (d && d.input) out.push(String(d.input.line || ''));
  // ★★ beta96 the server-level feed sources, one line each: "PiAware (ADS-B): connected …"
  for (const src of (d && Array.isArray(d.sources) ? d.sources : [])) out.push(`${src.title} (${src.label}): ${src.line || src.state}`);
  if (!d || !d.on) return out;
  const s = d.serve || {};
  if (s.on) {
    const rd: any[] = Array.isArray(s.readers) ? s.readers : [];
    let l = s.listening ? `Beast on port ${s.port} (${s.open ? 'any address' : 'this network only'}): ${rd.length} ${rd.length === 1 ? 'reader' : 'readers'}`
                        : `Beast port ${s.port}: ${s.error || 'opening'}`;
    for (const r of rd) l += ` \u00b7 ${r.peer} ${Number(r.msgs).toLocaleString()} messages, ${fmtBytes(Number(r.bytes))}${Number(r.dropped) ? `, ${Number(r.dropped).toLocaleString()} dropped` : ''}`;
    if (Number(s.refused)) l += ` \u00b7 ${s.refused} refused (last ${s.lastRefused})`;
    out.push(l);
  }
  if (d.push) for (const f of (Array.isArray(d.feeds) ? d.feeds : [])) {
    if (!f.on) continue;
    let l = `${f.host}:${f.port}${f.uuid ? ' (station UUID)' : ''} \u2014 `;
    if (f.state === 'skipped') l += 'not sent \u2014 ADS-B comes into this server from there (the loop guard)';
    else if (f.state === 'connected') l += `connected, ${Number(f.msgs).toLocaleString()} messages, ${fmtBytes(Number(f.bytes))}`;
    else if (f.state === 'waiting') l += `retrying in ${f.retryIn} s${f.error ? ` (${f.error})` : ''}`;
    else if (f.state === 'connecting') l += 'connecting';
    else l += 'waits for ADS-B to run';
    if (Number(f.dropped)) l += ` \u00b7 ${Number(f.dropped).toLocaleString()} dropped (the link was too slow)`;
    out.push(l);
  }
  if (!d.adsb && !d.input && !(Array.isArray(d.sources) && d.sources.length)) out.push('ADS-B is not running on this server now, so nothing is being sent.');
  return out;
}
/** ★★ beta96 THE STANDALONE AIR & SEA MAP's viewers (vibe_airsea_viewers.h, in admin/adsbfeed's `mapViewers`): the lines for
 *  the admin page — viewers now against the owner's limit, the time limit, who. */
export function mapViewerLines(m: any): string[] {
  if (!m || typeof m !== 'object' || typeof m.now !== 'number') return [];
  const vs: any[] = Array.isArray(m.viewers) ? m.viewers : [];
  if (!m.now && !(Array.isArray(m.today) && m.today.length)) return [];
  const out = [`${m.now} ${m.now === 1 ? 'viewer' : 'viewers'} now${Number(m.max) ? ` of ${m.max} allowed` : ' (no limit)'}${Number(m.minutes) ? ` \u00b7 ${m.minutes} min each` : ''}`];
  for (const v of vs.slice(0, 50)) out.push(`${v.ip}${v.cc ? ` (${v.cc})` : ''} \u00b7 open ${dur(Number(v.forSecs) || 0)}`);
  return out;
}
/** ★★ beta96 today's visits to the standalone map, as connection-log rows — counted in VISITORS / TYPICAL VISIT (machineStats). */
let mapVisits: any[] = [];
let feedBusy = false;
async function renderAdsbFeed(): Promise<void> {
  const box = document.getElementById('admAdsbFeed');
  if (!box || feedBusy) return;
  feedBusy = true;
  try {
    // ★★ beta96 SERVER-level: the front door (or a Simple server) answers for the whole machine — one request
    let d: any = null;
    try { const r = await fetch(`${base()}/vibeserver/admin/adsbfeed?${await qCached()}`, { cache: 'no-store' }); if (r.ok) d = await r.json(); } catch { d = null; }
    const has = d && !d.none && (d.on || d.input || (Array.isArray(d.sources) && d.sources.length));
    const mv = mapViewerLines(d?.mapViewers);
    mapVisits = Array.isArray(d?.mapViewers?.today) ? d.mapViewers.today.slice(0, 2000).map((v: any) => ({
      ip: String(v.ip || ''), cc: String(v.cc || ''), at: Number(v.at) || 0, end: Number(v.end) || 0, session: `map:${v.ip}:${v.at}`, agent: 'AIR & SEA map', radio: 'AIR & SEA map' })) : [];
    box.innerHTML = (!has ? '' : `<div class="admScanRow"><b>AIRCRAFT FEEDS AND FLIGHT TRACKERS</b>`
      + adsbFeedLines(d).map((l) => `<p class="wrap">${esc(l)}</p>`).join('')
      + `<p class="dim wrap">Set up on the Setup page, SERVER tab. Only what aircraft broadcast is sent; HFDL, VDL2 and ACARS feeds are never sent to flight trackers; MLAT is not supported.</p></div>`)
      + (!mv.length ? '' : `<div class="admScanRow"><b>AIR &amp; SEA MAP (NO RADIO)</b>` + mv.map((l) => `<p class="wrap">${esc(l)}</p>`).join('')
      + `<p class="dim wrap">The landing page's map. Limits on the Setup page, SERVER tab, Maps and gallery.</p></div>`);
  } finally { feedBusy = false; }
}

async function qCached(): Promise<string> {
  const have = adminTicketQuery();
  if (have) return have;
  try {
    const r = await fetch(`${base()}/vibeserver/admin-ticket?${await q()}`, { cache: 'no-store' });
    if (r.ok) {
      const j = await r.json();
      saveAdminTicket(String(j.ticket || ''), Number(j.ttl) || 600);
      const t = adminTicketQuery();
      if (t) return t;
    }
  } catch { /* fall through — a single-radio server needs no ticket at all */ }
  return q();
}

// ── Listeners ─────────────────────────────────────────────────────────────────────────────────

function renderQueue(list: any[]) {
  const el = document.getElementById('adminQueue');
  if (!el) return;
  if (!list.length) { el.innerHTML = ''; el.hidden = true; return; }
  el.hidden = false;
  // ★ Ordered by position, because the order IS the promise the server makes to them.
  el.innerHTML = '<div class="qHead">WAITING</div>' + list
    .slice()
    .sort((a, b) => (a.pos || 0) - (b.pos || 0))
    .map((w) => `<div class="qRow"><b>${esc(String(w.pos ?? '?'))}</b> `
              + `${withFlag(w.cc, w.ip || '—')}`
              + `${w.radio ? ` <span class="dim">for ${esc(w.radio)}</span>` : ''}`
              + ` <span class="dim">waiting ${esc(dur(w.secs || 0))}</span></div>`).join('');
}

function renderVisitors(list: any[], busyIps: Set<string>) {
  const el = document.getElementById('adminVisitors');
  if (!el) return;
  // ★ Somebody LISTENING is not "sitting on the landing page" — their own tab may still be
  //   polling it. Showing them twice would inflate what the owner reads as demand.
  const idle = list.filter((v) => !busyIps.has(String(v.ip)));
  if (!idle.length) { el.innerHTML = ''; el.hidden = true; return; }
  el.hidden = false;
  el.innerHTML = '<div class="qHead">ON THE LANDING PAGE</div>' + idle
    // ★★ "CHOOSING A RADIO" IS ONLY TRUE FOR THE FIRST MINUTE OR SO. The page polls itself, so
    //    `secs` (time since last seen) is always a few seconds — a tab parked for hours looked
    //    exactly like somebody actively deciding. `forSecs` is how long they have been there, and
    //    past a couple of minutes the honest description is a page left open.
    // ★ Absent forSecs (an older server) keeps the original wording rather than guessing.
    .map((v) => {
      const on = Number(v.forSecs) || 0;
      const what = !v.forSecs ? 'choosing a radio'
                 : on > 180   ? `page left open for ${esc(dur(on))}`
                              : 'choosing a radio';
      // ★ A Cloudflare row is labelled for what it is — see cfLabel — and "page open", not
      //   "choosing a radio": it is usually a page left open on purpose, like the admin page.
      if (v.via) {
        return `<div class="qRow">${cfLabel(String(v.via))} `
             + `<span class="dim">· page open for ${esc(dur(on))} · seen ${esc(dur(v.secs || 0))} ago</span></div>`;
      }
      return `<div class="qRow">${withFlag(v.cc, v.ip || '—')} `
           + `<span class="dim">${what} · seen ${esc(dur(v.secs || 0))} ago</span></div>`;
    })
    .join('');
}

/** ★★ HOW LONG A DISCONNECT KEEPS SOMEBODY OUT — the owner's choice per kick (Stuart, 2026-11-01:
 *  "at least 30 mins if not 60 mins before being allowed back on … all the way up to 24 hours").
 *  The server clamps to 1–1440 min and keys it by session and browser, never by address. BLOCK IP
 *  is the permanent one. The last choice is remembered on this browser (localStorage). */
const KICK_MINUTES: [number, string][] = [
  [5, '5 min'], [10, '10 min'], [15, '15 min'], [30, '30 min'], [60, '1 h'], [120, '2 h'],
  [240, '4 h'], [480, '8 h'], [720, '12 h'], [1440, '24 h'],
];
const KICK_KEY = 'vsAdminKickMinutes';
function kickMinutes(): number {
  let v = 30;
  try { v = Number(localStorage.getItem(KICK_KEY)) || 30; } catch { /* private mode */ }
  return KICK_MINUTES.some(([m]) => m === v) ? v : 30;
}
function kickSelect(session: string): string {
  const cur = kickMinutes();
  return `<select class="btn kickFor" data-kickfor="${esc(session)}"
            title="How long DISCONNECT keeps this listener out before they may rejoin. BLOCK IP is permanent.">${
    KICK_MINUTES.map(([m, l]) => `<option value="${m}"${m === cur ? ' selected' : ''}>${l}</option>`).join('')
  }</select>`;
}

/** ★★ THE CONTROLLER'S HIGHLIGHT SURVIVES A REDRAW. The listener, waiting and landing-page tables are rebuilt on every
 *  poll, and the highlight is a class on an element that is about to be replaced: a redraw landing while it sat on a
 *  row's DISCONNECT / for-how-long / BLOCK IP left it on the detached copy, so it vanished until the next press (found
 *  by test-web-gamepad-admin once each row grew the for-how-long list, beta49). Found again by its place: the same
 *  control, counted in the redrawn container. Never a way to move the highlight (padRehighlight). */
const PAD_CONTROLS = 'button, input:not([type=hidden]), select, a[href]';
function keepPadHighlight(el: HTMLElement, draw: () => void) {
  const hi = el.querySelector<HTMLElement>('.gpFocus');
  const at = hi ? [...el.querySelectorAll<HTMLElement>(PAD_CONTROLS)].indexOf(hi) : -1;
  draw();
  if (at < 0 || !hi || hi.isConnected) return;
  const again = el.querySelectorAll<HTMLElement>(PAD_CONTROLS)[at];
  if (again) padRehighlight(again);
}

function renderSessions(s: any) {
  renderQueue(s.queue ?? []);
  renderVisitors(s.visitors ?? [],
                 new Set<string>((s.sessions ?? []).map((c: any) => String(c.ip))));
  const list: any[] = s.sessions ?? [];
  const tb = $('adminSessions').querySelector('tbody')!;
  $('adminNoSessions').hidden = list.length > 0;
  ($('adminSessions').parentElement as HTMLElement).hidden = list.length === 0;
  $('adminListenerCount').textContent = list.length ? `— ${list.length}` : '';
  // ★ Costs are a rate from two samples, so the FIRST poll after connecting has nothing to show.
  //   A dash is the honest answer there; a 0 would read as "this listener is free".
  const rate = (v: any, unit: string) =>
    typeof v === 'number' && v >= 0 ? `${esc(String(v))}<span class="dim">${unit}</span>`
                                    : '<span class="dim">—</span>';
  // ★ Never yank a dropdown the owner is using: this table is redrawn every poll, and redrawing
  //   it would close the "for how long" list in their hand. The next poll after they choose draws.
  if (tb.contains(document.activeElement) && document.activeElement?.tagName === 'SELECT') return;
  keepPadHighlight(tb, () => { tb.innerHTML = list.map((c) => `<tr>
    <td>${withFlag(c.cc, c.ip || '—')}</td>
    <td>${c.radio ? esc(c.radio) : '<span class="dim">—</span>'}</td>
    <td>${esc(mhz(c.vfoHz))}</td>
    ${/* ★★★ DAB IS THE MODE WHEN DAB IS RUNNING. This cell showed the DEMODULATOR, and in DAB
          that is still whatever it was before the multiplex was tuned — so a receiver decoding
          11A read "216.928 MHz WFM" (Stuart, 2026-09-08: "the connection logs dont recognise DAB
          they just show WF"). Not a wrong number: a true one that describes nothing.
          ★ The BLOCK is the tuning in DAB (there is no VFO inside a multiplex), so it is named
            here beside the mode rather than left to the frequency column to imply.
          ★ `dab` is absent on a server older than the field, which renders exactly as before. */''}
    <td>${c.dab ? `DAB <span class="dim">${esc(String(c.dab))}</span>`
                : esc(String(c.mode || '').toUpperCase())}${c.zoomed ? ' <span class="dim">zoom</span>' : ''}${
      // ★★ WHY THIS ROW IS CHEAP. A backgrounded listener closes the spectrum socket and keeps the
      //    audio, so they cost about a quarter of a full listener. Without saying so, the row reads
      //    as somebody on a bad link — a fault an owner would go hunting for, and there is none.
      // ★ ABSENT MEANS TRUE: a server older than this field sends no `spectrum`, and every one of
      //   its listeners must keep rendering exactly as before rather than all claiming audio only.
      c.spectrum === false
        ? ' <span class="dim" title="Listening with the waterfall stopped — the app is in the background or the tab is hidden. They still hold the slot; they just cost much less.">audio only</span>'
        : ''}</td>
    ${/* ★ RAW IQ OUT rides in the decoder column: it is what this listener is decoding WITH, in
          another app, and it costs a channel of DSP plus the stream — an owner watching costs
          wants to see it (Stuart, 2026-09-09: "we need to show if the user is using RAW IQ").
          `iq` is the stream's rate in Hz while a consumer is attached, 0 or absent otherwise. */''}
    <td>${c.decoder ? esc(String(c.decoder).split('+').map((d) => (d === 'ft8band' ? 'BAND SPOTS' : d.toUpperCase())).join('+')) : ''}${
      typeof c.iq === 'number' && c.iq > 0
        ? `${c.decoder ? ' · ' : ''}<span title="Raw IQ out: an rtl_tcp app is taking this listener's channel at ${esc(String(c.iq / 1000))} kHz.">RAW IQ <span class="dim">${esc(String(c.iq / 1000))}k</span></span>`
        : ''}${!c.decoder && !(typeof c.iq === 'number' && c.iq > 0) ? '<span class="dim">—</span>' : ''}</td>
    <td>${esc(c.secs ? dur(c.secs) : '—')}</td>
    <td title="Share of ONE core: 100% = a core fully busy keeping up with this listener's stream. Not a share of the whole machine — the HEALTH card above is that.">${rate(c.cpu, '% core')}</td>
    <td>${rate(c.kbps, 'k')}</td>
    <td>${c.dropped > 0 ? esc(String(c.dropped)) : '<span class="dim">0</span>'}</td>
    <td class="agent">${clientLabel(c.agent)}${c.admin
      // ★ Named, not coloured-only: an owner scanning this table for a session that should not be
      //   admin needs a word, and colour alone does not survive a screenshot in a bug report.
      ? ' <span class="adminTag" title="This session has unlocked the admin password — exempt from the session limit and able to change the radio">ADMIN</span>'
      : ''}</td>
    <td class="agent">${c.net ? esc(c.net) : '<span class="dim">unknown</span>'}</td>
    <td>
      <button class="btn" data-kick="${esc(c.session)}">DISCONNECT</button>${kickSelect(String(c.session ?? ''))}
      <button class="btn" data-ban="${esc(c.ip)}">BLOCK IP</button>
      ${c.net ? `<button class="btn" data-banasn="${esc(c.net.split(' ')[0])}"
                         data-netname="${esc(c.net)}">BLOCK NETWORK</button>` : ''}
    </td></tr>`).join(''); });
}

// ── Bans ──────────────────────────────────────────────────────────────────────────────────────

function renderBans(bans: any[]) {
  const tb = $('adminBans').querySelector('tbody')!;
  $('adminNoBans').hidden = bans.length > 0;
  ($('adminBans').parentElement as HTMLElement).hidden = bans.length === 0;
  tb.innerHTML = bans.map((b) => `<tr>
    <td>${esc(b.cidr)}${b.asn ? ' <span class="dim">whole network</span>' : ''}${b.valid === false
        ? ' <span class="dim">(not a valid address or AS number — never matches)</span>' : ''}</td>
    <td class="agent">${esc(b.reason || '—')}</td>
    <td>${esc(when(b.at))}</td>
    <td>${b.until ? esc(when(b.until)) : '<span class="dim">forever</span>'}</td>
    <td><button class="btn" data-unban="${esc(b.cidr)}">REMOVE</button></td>
  </tr>`).join('');
}


/**
 * ★★ WHICH CLIENTS PEOPLE ACTUALLY USE. Stuart, 2026-08-08: "be interesting to know how many
 *    people connect with VibeSDR and VibeSDR Jr". Counted over the connection history the page
 *    already has, and by DISTINCT ADDRESS rather than by connection — one person who reconnects
 *    forty times through a flaky link is one user of that client, and counting sessions would say
 *    they were forty.
 * ★ The sample size is stated, because this is "the last N connections on record", not all time,
 *   and a percentage with no denominator invites exactly the wrong conclusion.
 */
function renderClientMix(list: any[]) {
  const el = document.getElementById('adminClientMix');
  if (!el) return;
  if (!list.length) { el.textContent = ''; return; }
  const seen = new Map<string, Set<string>>();
  for (const c of list) {
    if (c.cfw) continue;                    // ★ not a client anybody chose — see cfLabel
    const k = clientKind(c.agent);
    if (!seen.has(k)) seen.set(k, new Set());
    seen.get(k)!.add(String(c.ip || '?'));
  }
  const rows = [...seen.entries()]
    .map(([k, ips]) => ({ k, n: ips.size }))
    .sort((a, b) => b.n - a.n);
  const people = rows.reduce((t, r) => t + r.n, 0);
  el.innerHTML = rows.map((r) =>
    `<span class="mixItem"><b>${esc(String(r.n))}</b> ${esc(r.k)}</span>`).join('')
    + `<span class="dim"> — distinct addresses across the last ${esc(String(list.length))} `
    + `connection${list.length === 1 ? '' : 's'} on record`
    + (people ? '' : '') + `</span>`;
}

// ── Connection history ────────────────────────────────────────────────────────────────────────

/** ★★ The `Ended` column is the reason this table is worth keeping. "127 connections yesterday"
 *  tells an owner nothing; "41 of them ended in `banned`, all from one range" tells them what to
 *  do next. */
/** ★★ A PAGE AT A TIME. The log keeps hundreds of rows — 406 on this Pi after an afternoon — and
 *  rendering them all put the maintenance buttons a very long scroll below the thing an owner came
 *  to look at (Stuart, 2026-08-08: "maybe make pages here so that we dont end up scrolling for
 *  ages"). The newest are what matter, so page 1 is the newest.
 *  ★ The page number survives a refresh: this panel repaints every two seconds, and a list that
 *    jumped back to page 1 under you would be unusable for reading anything but the top. */
let connPage = 0;
const CONNS_PER_PAGE = 100;

/** ★★★ ONE ROW PER VISIT, LISTING EVERY RADIO THEY TRIED.
 *
 *  A visitor who looks at two receivers is ONE person having a look round, not two connections —
 *  but each radio is its own process and logs its own row, so the table showed them twice. Now
 *  that a visit carries one session id across radios (see visitSessionId in main.ts), those rows
 *  can be folded back into the single event they describe.
 *
 *  Stuart, 2026-08-11: "if I go into the Airspy and then use the back button and then switch to
 *  the SDRPlay that should only count 1 session… also if they do use multiple radios then show
 *  both."
 *
 *  ★★ SPAN, NOT SUM. The duration shown is first-open to last-close, because that is how long the
 *     person was here; adding the per-radio durations would double-count the moment they overlap
 *     and would read as longer than the visit actually was.
 *  ★★ ROWS WITH NO SESSION ID ARE NEVER GROUPED. Those are refusals logged before a session
 *     existed, and two of them from one address are two events — that is what a scan looks like,
 *     and folding them together would hide exactly what the log is for.
 *  ★ Radios are listed in the order they were VISITED, deduped: "Airspy HF+ → SDRplay RSP1B"
 *    tells a story that a set of labels does not.
 */
/**
 * ★★★ A SESSION ID IS NOT A VISIT, AND A GAP IS WHAT SEPARATES THEM.
 *
 *     This merged every leg sharing a session id however far apart they were, and the visit's
 *     duration is the SPAN from first open to last close — so a browser tab left open, reconnecting
 *     for a minute every few minutes, became ONE visit whose clock ran across all the idle time
 *     between. Measured on the demo, 2026-08-12: 195.180.34.4 logged twelve legs of 20-61 seconds
 *     over an hour and forty; about NINE MINUTES on the radio, displayed as 1h39 and still rising
 *     while every leg read "closed". Stuart saw 2h15 on a server with a 30-MINUTE LIMIT, which
 *     makes the limit itself look broken — and it was working perfectly.
 *     ★ It also explains rows "disappearing and reappearing": each new leg rewrites the visit it
 *       is folded into, so a row moves and its times change under you.
 *
 * ★★ THE SPAN IS STILL RIGHT INSIDE A VISIT — do not be tempted to sum the legs. A visit is
 *    normally TWO CONCURRENT SOCKETS (spectrum and audio); summing them would double every
 *    duration, which is the bug this rule was written to avoid in the first place.
 *
 * ★ So: same session AND resuming within kVisitGapSec of the last leg ending. A reconnect across a
 *   network blip comes back in seconds; two minutes of nothing is someone who left and returned.
 *   The server's own idle grace is 300 s, so this is deliberately tighter — it describes a PERSON
 *   coming back, not a radio being released.
 */
const VISIT_GAP_SEC = 120;

function groupVisits(list: any[]): any[] {
  const bySession = new Map<string, any>();
  const out: any[] = [];
  for (const c of list) {
    const sess = String(c.session || '');
    if (!sess) { out.push({ ...c, radioLegs: c.radio ? [{ radio: c.radio, at: c.at || 0 }] : [] }); continue; }
    const had = bySession.get(sess);
    // ★★★ TESTED IN BOTH DIRECTIONS, BECAUSE THE LOG ARRIVES NEWEST FIRST. My first cut only asked
    //     "does this leg START long after the visit ENDED" — which is never true when the list runs
    //     backwards in time, so the rule silently did nothing and the 2h32 row survived the fix
    //     (Stuart: "nope, rebooted and reloaded"). ConnLog::json() says "Newest first, capped" and
    //     it means it. The min/max merge below is order-agnostic; the gap test has to be too.
    // ★ `!had.end` is a LIVE leg — never split from it: the visit is still happening.
    const gapped = had && (
         (!!had.end && (c.at || 0) - had.end > VISIT_GAP_SEC)     // arrives long after it ended
      || (!!c.end && (had.at || 0) - c.end > VISIT_GAP_SEC));     // ended long before it began
    if (!had || gapped) {
      const v = { ...c, radioLegs: c.radio ? [{ radio: c.radio, at: c.at || 0 }] : [] };
      bySession.set(sess, v);
      out.push(v);
      continue;
    }
    had.at = Math.min(had.at || 0, c.at || 0);
    // ★ A still-open leg (end 0) wins: the visit is LIVE, however many closed legs precede it.
    had.end = (!had.end || !c.end) ? 0 : Math.max(had.end, c.end);
    had.bytes = (had.bytes || 0) + (c.bytes || 0);
    // The most recent ending is the one worth showing — "banned" after two clean legs is the news.
    if (c.end && c.end >= (had.end || 0)) had.reason = c.reason;
    // ★★★ IN THE ORDER IT HAPPENED, NOT THE ORDER IT ARRIVED. The log is NEWEST FIRST, so pushing
    //     as we iterate built the chain BACKWARDS: a visit that went RSP1B → Airspy was shown as
    //     "Airspy HF+ → SDRplay RSP1B" (Stuart, 2026-08-13). The same newest-first trap as the gap
    //     test twenty lines above, in the next statement along — which is exactly why the fix
    //     there is written to be order-agnostic rather than to assume a direction.
    // ★ Each hop keeps its own timestamp and the chain is sorted at render, so it reads correctly
    //   whichever way the server hands us the legs.
    if (c.radio && !had.radioLegs.some((x: any) => x.radio === c.radio)) {
      had.radioLegs.push({ radio: c.radio, at: c.at || 0 });
    }
    if (!had.agent && c.agent) had.agent = c.agent;
    if (!had.cc && c.cc) had.cc = c.cc;
    mergeVerdict(had, c);
  }
  return out;
}

/** ★★★ ONE VISIT, ONE VERDICT — SUMMED ACROSS ITS LEGS. The visit was built as `{ ...c }` from
 *  whichever leg came first (the NEWEST, since the log runs newest first), so a two-radio visit or
 *  a reconnect showed only that one leg's Heard — and a leg with no figure blanked a visit whose
 *  other leg had one. Stops and heard ADD (they are places settled on, per leg); the best SNR is
 *  the best of any leg; audio adds; a parked frequency survives only if the whole visit was one
 *  stop. An absent figure contributes nothing, so "not measured" never overwrites a measurement. */
function mergeVerdict(had: any, c: any): void {
  const cs = Number(c.stops);
  if (Number.isFinite(cs) && cs >= 0) {
    const hs = Number(had.stops);
    const hadOne = Number.isFinite(hs) && hs >= 0;
    const parked = !hadOne && cs === 1 ? Number(c.parkedHz) || 0 : 0;
    had.stops = (hadOne ? hs : 0) + cs;
    had.heard = (hadOne ? Number(had.heard) || 0 : 0) + (Number(c.heard) || 0);
    const cb = Number(c.bestSnr), hb = Number(had.bestSnr);
    had.bestSnr = hadOne && Number.isFinite(hb) ? Math.max(hb, Number.isFinite(cb) ? cb : hb) : cb;
    had.parkedHz = had.stops === 1 ? (parked || Number(had.parkedHz) || 0) : 0;
  }
  const ca = Number(c.audio);
  if (Number.isFinite(ca) && ca >= 0) {
    const ha = Number(had.audio);
    had.audio = (Number.isFinite(ha) && ha >= 0 ? ha : 0) + ca;
  }
}

/** ★★ What the visit comes to, as one word the cell and the filter both read — so the filter can
 *  never disagree with what the row shows.
 *    'noaudio' — the server KNOWS it sent no sound (never played, muted throughout, a scanner).
 *                Heard nothing, whatever the signal was: a signal nobody could hear is not heard.
 *    'some' / 'none' — settled somewhere and the signal did / did not stand above the noise.
 *    'audio'   — sound went out but the signal was never measured (DAB, or a visit too brief
 *                to settle). Something was heard; how good it was is not known.
 *    ''        — genuinely unknown: an old row, or a legacy client with no session id. */
function heardVerdict(c: any): '' | 'noaudio' | 'some' | 'none' | 'audio' {
  const audio = Number(c.audio);
  const audioKnown = c.audio !== undefined && Number.isFinite(audio) && audio >= 0;
  if (audioKnown && audio === 0) return 'noaudio';
  const stops = Number(c.stops);
  if (Number.isFinite(stops) && stops >= 0 && c.stops !== undefined) {
    if (stops > 0) return (Number(c.heard) || 0) > 0 ? 'some' : 'none';
    return audioKnown ? 'audio' : 'none';
  }
  return audioKnown ? 'audio' : '';
}

/** ★★ The visit verdict as one glanceable cell.
 *  "0 of 6" reads immediately as somebody who tried six places and heard nothing — which is the
 *  row he wants to spot. The best SNR is the tooltip rather than a column: it distinguishes a
 *  strong find from a marginal one when you care, and would be noise if it were always on screen.
 *  ★ PARKED is called out by name, because one stop all visit is a different story from one stop
 *    because they left immediately — and the frequency is only recorded in that case. */
function heardCell(c: any): string {
  const v = heardVerdict(c);
  const kb = Math.round((Number(c.audio) || 0) / 1024);
  if (v === '') {
    return '<span class="dim" title="Not known for this visit — an older record, or a client that '
         + 'gave no session id to pair its sockets.">—</span>';
  }
  if (v === 'noaudio') {
    return '<span class="heardNone" title="The server sent this visit NO audio: it never opened '
         + 'a sound stream (never pressed play, muted the whole time, or not a listener at all). '
         + 'It may still have watched the waterfall.">no audio</span>';
  }
  if (v === 'audio') {
    return `<span class="heardSome" title="${esc(`${kb} KB of audio was sent. The signal was not `
         + `measured for this visit (DAB, or it never settled on one frequency for 10 s).`)}">audio</span>`;
  }
  const stops = Number(c.stops);
  const heard = Number(c.heard) || 0;
  const best  = Number(c.bestSnr);
  const tip = (Number.isFinite(best) && stops > 0 ? `Best signal ${best.toFixed(1)} dB above the noise. ` : '')
            + `${heard} of ${stops} place${stops === 1 ? '' : 's'} they settled on had a real signal.`
            + (Number(c.audio) > 0 ? ` ${kb} KB of audio was sent.` : '');
  if (stops === 1 && Number(c.parkedHz) > 0) {
    const mhz = (Number(c.parkedHz) / 1e6).toFixed(1);
    return `<span class="${heard ? 'heardSome' : 'heardNone'}" title="${esc(tip)}">`
         + `${heard ? 'parked' : 'silent'} ${esc(mhz)}</span>`;
  }
  return `<span class="${heard ? 'heardSome' : 'heardNone'}" title="${esc(tip)}">`
       + `${heard} of ${stops}</span>`;
}

/* ★★★ THE FILTER STATE, and it lives outside the render so a repaint does not clear what the owner
 *  typed. This panel repaints every two seconds; anything held in the render would be unusable. */
const connFilter = { text: '', cc: '', reason: '', heard: '' };

/** ★★ Does this visit match? Free text searches the CLIENT and the ADDRESS together, because an
 *  owner hunting a visitor does not want to think about which box to type in — "81.159." and
 *  "VibeSDR" are the same kind of question. Case-insensitive, substring, no regex: this is a search
 *  box on an admin page, not a query language. */
function connMatches(c: any): boolean {
  const t = connFilter.text.trim().toLowerCase();
  if (t) {
    const hay = String(c.agent || '') + ' ' + String(c.ip || '');
    if (!hay.toLowerCase().includes(t)) return false;
  }
  if (connFilter.cc     && String(c.cc || '')     !== connFilter.cc)     return false;
  if (connFilter.reason && String(c.reason || '') !== connFilter.reason) return false;
  if (connFilter.heard) {
    // ★ UNKNOWN is not "heard nothing". A visit we never watched must fall out of BOTH answers
    //   rather than be counted as a disappointed listener. Same verdict the cell draws.
    const v = heardVerdict(c);
    if (!v) return false;
    const heardIt = v === 'some' || v === 'audio';
    if (connFilter.heard === 'none' && heardIt) return false;
    if (connFilter.heard === 'some' && !heardIt) return false;
  }
  return true;
}

/** ★ Fill the country and ending selects from what this log ACTUALLY contains, not a fixed list —
 *  a receiver that has never seen a ban should not offer "banned" as a filter that always returns
 *  nothing. Rebuilt only when the set changes, or the select would reset under the owner's cursor
 *  on every two-second repaint. */
let connFilterOptsKey = '';
function populateConnFilterOptions(all: any[]) {
  const ccs = Array.from(new Set(all.map((c) => String(c.cc || '')).filter(Boolean))).sort();
  const rs  = Array.from(new Set(all.map((c) => String(c.reason || '')).filter(Boolean))).sort();
  const key = ccs.join(',') + '|' + rs.join(',');
  if (key === connFilterOptsKey) return;
  connFilterOptsKey = key;
  const fill = (id: string, vals: string[], allLabel: string, keep: string) => {
    const el = document.getElementById(id) as HTMLSelectElement | null;
    if (!el) return;
    el.innerHTML = `<option value="">${allLabel}</option>`
      + vals.map((v) => `<option value="${esc(v)}">${esc(v)}</option>`).join('');
    el.value = keep;                       // ★ keep the owner's choice across the rebuild
  };
  fill('connFilterCc', ccs, 'All countries', connFilter.cc);
  fill('connFilterReason', rs, 'Any ending', connFilter.reason);
}

/** Wire the filter controls once. ★ Called from the same place the panel is set up; guarded so a
 *  repaint cannot attach a second set of listeners. */
let connFilterWired = false;
function wireConnFilter(onChange: () => void) {
  if (connFilterWired) return;
  const t  = document.getElementById('connFilterText')   as HTMLInputElement | null;
  const cc = document.getElementById('connFilterCc')     as HTMLSelectElement | null;
  const rs = document.getElementById('connFilterReason') as HTMLSelectElement | null;
  const hd = document.getElementById('connFilterHeard')  as HTMLSelectElement | null;
  const cl = document.getElementById('connFilterClear');
  if (!t || !cc || !rs || !hd) return;
  connFilterWired = true;
  const upd = () => {
    connFilter.text   = t.value;
    connFilter.cc     = cc.value;
    connFilter.reason = rs.value;
    connFilter.heard  = hd.value;
    connPage = 0;                 // ★ a new filter is a new list; page 3 of it means nothing
    onChange();
  };
  t.addEventListener('input', upd);
  for (const el of [cc, rs, hd]) el.addEventListener('change', upd);
  cl?.addEventListener('click', () => {
    t.value = ''; cc.value = ''; rs.value = ''; hd.value = '';
    upd();
  });
}

function renderConns(raw: any[]) {
  const all = groupVisits(raw);
  renderClientMix(all);
  // ★ The mix chart is deliberately drawn from EVERYTHING, not the filtered set: it answers "what
  //   connects to this receiver", which a filter would turn into "what I just searched for".
  const list = all.filter(connMatches);
  populateConnFilterOptions(all);
  {
    const n = document.getElementById('connFilterCount');
    const filtering = !!(connFilter.text || connFilter.cc || connFilter.reason || connFilter.heard);
    if (n) n.textContent = filtering ? `${list.length} of ${all.length}` : '';
  }
  const bytesHuman = (n: number): string =>
    n >= 1024 * 1024 * 1024 ? (n / 1073741824).toFixed(1) + ' GB'
  : n >= 1024 * 1024        ? (n / 1048576).toFixed(1) + ' MB'
  : n >= 1024               ? Math.round(n / 1024) + ' KB'
  :                           n + ' B';
  const tb = $('adminConns').querySelector('tbody')!;
  $('adminNoConns').hidden = list.length > 0;
  ($('adminConns').parentElement as HTMLElement).hidden = list.length === 0;

  const pages = Math.max(1, Math.ceil(list.length / CONNS_PER_PAGE));
  if (connPage >= pages) connPage = pages - 1;      // the log shrank under us
  const from = connPage * CONNS_PER_PAGE;
  const shown = list.slice(from, from + CONNS_PER_PAGE);
  const pager = document.getElementById('adminConnsPager');
  if (pager) {
    pager.hidden = pages < 2;
    if (pages > 1) {
      pager.innerHTML =
        `<button class="btn" data-conn="prev"${connPage === 0 ? ' disabled' : ''}>◀ newer</button>`
        + `<span class="dim"> ${from + 1}–${Math.min(from + CONNS_PER_PAGE, list.length)} `
        + `of ${list.length} </span>`
        + `<button class="btn" data-conn="next"${connPage >= pages - 1 ? ' disabled' : ''}>older ▶</button>`;
      Array.from(pager.querySelectorAll('button')).forEach((b) => {
        (b as HTMLButtonElement).onclick = () => {
          connPage += b.getAttribute('data-conn') === 'next' ? 1 : -1;
          connPage = Math.max(0, Math.min(pages - 1, connPage));
          // ★ RE-RENDER FROM THE RAW LIST, not the grouped one. Grouping is not idempotent —
          //   a second pass would reset each visit's `radios` to the single `radio` it was built
          //   from, so paging through the log would quietly lose the second receiver.
          renderConns(raw);
        };
      });
    }
  }

  tb.innerHTML = shown.map((c) => {
    const live = !c.end;
    return `<tr>
      <td>${esc(when(c.at))}</td>
      <!-- ★★ THE NETWORK, which the LIVE table has always shown and this one never did — because
           it was never RECORDED. The country was, as a SNAPSHOT taken when the connection opened,
           so a row kept whatever GeoIP said at that moment even after the database knew better:
           a work laptop stayed logged in the US while the live table had it right (Stuart,
           2026-08-14). Both are derived at RENDER time now, from the stored address, exactly as
           the live table derives them. One derivation, two tables.
           ★ Dimmed and on its own line: it is context for the address above it, not a column
             anyone scans. A blank means the ASN database has no entry for that range — which is
             itself worth seeing, since it usually means a VPN or corporate egress. -->
      <td>${c.cfw ? cfLabel('') : withFlag(c.cc, c.ip || '—')}${c.admin ? ' <span class="adminTag" title="This session used the admin password">ADMIN</span>' : ''}${
        c.net ? `<div class="dim cNet" title="Network this address belongs to. A corporate VPN or cloud egress will show its provider rather than a consumer ISP — and that is usually why a country looks wrong.">${esc(String(c.net).slice(0, 40))}</div>` : ''}</td>
      <!-- ★ WHICH RECEIVER THEY CHOSE. The fan-out already tagged every record with the radio it
           came from; it was meaningless while each radio answered with the whole machine's history
           (see the per-radio log path in main.cpp) and is worth showing now that it is true.
           ★ Stuart wanted it to see which radio is the most popular — so it is a plain label, not
             an id: a column of hex would answer nothing at a glance. -->
      <td class="cRadio">${esc(
        (c.radioLegs && c.radioLegs.length
          ? [...c.radioLegs].sort((a: any, b: any) => (a.at || 0) - (b.at || 0))
              .map((x: any) => x.radio).join(' \u2192 ')
          : c.radio) || '—')}</td>
      <td>${live ? '<span class="dim">now</span>' : esc(dur(c.end - c.at))}</td>
      <!-- ★ ZERO IS THE INTERESTING VALUE, so it is not dimmed away like an absent one: a session
           that delivered nothing is the only row here that means something went wrong. -->
      <td class="cData">${c.bytes ? esc(bytesHuman(c.bytes)) : '<span class="zeroData" title="Nothing was delivered to this connection — it opened and carried no data at all.">0</span>'}</td>
      <td class="cDrops">${c.drops ? esc(String(c.drops)) : '<span class="dim">—</span>'}</td>
      <td class="why-${esc(c.reason || '')}">${live ? '<span class="dim">connected</span>'
                                                    : esc(c.reason || '—')}</td>
      <!-- ★★★ WHAT THEY FOUND. Stuart, 2026-09-21: "if a user has come for a couple of mins and
           heard nothing but static and then left that I really want to know about, likewise if
           they tuned about and heard a few stations then i know someone is gunuinely interested
           and found stuff to listen to." Duration and Data cannot tell those apart.
           ★ An ABSENT verdict is a dash, never "0 of 0" — a visit nobody watched is not a visit
             that found nothing, and the difference is the whole point of the column. -->
      <td class="cHeard">${heardCell(c)}</td>
      <td class="agent">${esc((c.agent || '').slice(0, 60) || '—')}</td>
      <td><button class="btn" data-ban="${esc(c.ip)}">BLOCK</button></td>
    </tr>`;
  }).join('');
}

// ── The refresh cycle ─────────────────────────────────────────────────────────────────────────

let failures = 0;
let lastRenew = 0;

/**
 * Keep the admin lease alive for as long as the tab holds one — REGARDLESS OF THIS PANEL.
 *
 * ★★★ RENEWAL USED TO LIVE INSIDE refresh(), WHICH RETURNS IMMEDIATELY WHEN THE PANEL IS CLOSED.
 *     So the ticket lapsed after ten minutes of ordinary listening, and the owner met the exact
 *     symptom Stuart reported: the menu says UNLOCKED — correctly, because the SOCKET unlock is
 *     still valid — while the admin button demands a password, and there is no box to type it in
 *     because being "unlocked" hid it. Only a page refresh recovered it.
 * ★★★ TWO CREDENTIALS, TWO LIFETIMES, AND THE UI ASSUMED ONE IMPLIED THE OTHER. The socket unlock
 *     lasts until the idle re-lock; the PAGE ticket lasts ten minutes. They are proved against
 *     different processes and they expire independently — see adminticket.ts.
 * ★★ A ticket renews ITSELF (the route gates on adminOkFor(), which accepts one as proof), so this
 *    needs no password and no second challenge. Four minutes against a ten-minute lease: two
 *    misses still leave a margin.
 */
export function startAdminTicketRenewal(): void {
  setInterval(() => {
    const q = adminTicketQuery();
    if (!q || Date.now() - lastRenew < 4 * 60 * 1000) return;
    lastRenew = Date.now();
    // ★ base(), not a reconstructed URL: this module already knows where the admin routes live
    //   (initAdmin sets the host), and a second derivation is a second thing to drift.
    void fetch(`${base()}/vibeserver/admin-ticket?${q}`, { cache: 'no-store' })
      .then((r) => (r.ok ? r.json() : null))
      .then((j) => { if (j?.ticket) saveAdminTicket(String(j.ticket), Number(j.ttl) || 600); })
      .catch(() => { /* a blip must not end the session */ });
  }, 30_000);
}

async function refresh() {
  if (!open) return;
  try {
    if (!radioList.length) await discoverRadios();
    const [st, hist, sesAll, connsAll] = await Promise.all([
      get('status'), historyTail(), fromEveryRadio('sessions'), connectionsFromEveryRadio(),
    ]);
    // ★ The machine's health comes from whichever process we asked (they all read the same /proc);
    //   the per-RADIO numbers have to come from each radio.
    // ★★ With ONE process there is nobody else to ask: fromEveryRadio would send this same process
    //    the same question a second time — twice the work on the receiver, and two history samples
    //    per poll instead of one.
    const statAll = radioList.length ? await fromEveryRadio('status') : [{ radio: '', serial: '', data: st }];
    // Merge, tagging every row with the radio it belongs to.
    const ses = {
      sessions: sesAll.flatMap((r) => (r.data?.sessions ?? []).map((x: any) => ({ ...x, radio: r.radio }))),
      queue:    sesAll.flatMap((r) => (r.data?.queue ?? []).map((x: any) => ({ ...x, radio: r.radio }))),
      // ★ Visitors are a property of the MACHINE (they are on the front door's landing page), not
      //   of a radio — so dedupe by address rather than showing the same person once per radio.
      visitors: Object.values(sesAll.flatMap((r) => r.data?.visitors ?? [])
        .reduce((acc: any, v: any) => { const k = String(v.ip);
          if (!acc[k] || v.secs < acc[k].secs) acc[k] = v; return acc; }, {})),
    };
    const conns = {
      connections: connsAll
        .flatMap((r) => (r.data?.connections ?? []).map((x: any) => ({ ...x, radio: r.radio })))
        .sort((a: any, b: any) => (b.at || 0) - (a.at || 0)),
    };
    // ★★ beta96 the standalone AIR & SEA map's visits count as visitors too (they take no radio, so no radio logs them)
    const statConns = mapVisits.length ? [...conns.connections, ...mapVisits] : conns.connections;
    failures = 0;
    renderHealth(st, statAll, statConns);
    renderGraphs(hist, st.sys?.power?.dips);
    renderRx888(statAll);
    // ★★★ SIMPLE vs FULL. The gated panels are about MANAGING STRANGERS — who is connected,
    //     blocking them, where they came from. On a household receiver they are noise, and
    //     plug-and-play is the thing people already like about VibeServer (Stuart, 2026-08-07:
    //     "Simple mode — recommended for local sharing only").
    //     ★★ HIDDEN, NOT SWITCHED OFF. The server keeps logging and keeps enforcing bans either
    //        way, so turning Full on later arrives with history already there instead of starting
    //        from nothing. That is a display decision; not collecting would be a different
    //        product — and would make the switch feel broken.
    //     ★ HEALTH AND MAINTENANCE STAY IN BOTH. "Your Pi is at 82 °C" matters whether one person
    //       is listening or thirty, and updating from a browser beats SSH more for a simple user,
    //       not less. Session limits and the queue also stay: they exist today, and taking away
    //       something people already have is far worse than never adding it.
    // ★★★ WHO IS ON MY RECEIVER IS NOT A "MANAGING STRANGERS" QUESTION — IT IS THE FIRST QUESTION.
    //     The three IP panels used to be gated on public sharing, on the reasoning that a
    //     household receiver has nobody to police. That reasoning came from a Simple mode that
    //     meant ONE listener at a time; it now means a receiver that can be shared, including the
    //     FM-DX arrangement where several people are on one dial — and then "who is connected"
    //     matters to an owner whether or not the internet can reach them (Stuart, 2026-08-20:
    //     "we have changed the definition of simple mode now so the IP panels are needed here
    //     too").
    //  ★★ THE MAP STAYS GATED. It answers "where in the world do my visitors come from", which is
    //     a public-receiver question; on a LAN it is one pin on your own house. That is the line:
    //     panels that say WHO IS HERE are for everybody, the one that says WHERE THEY CAME FROM is
    //     for a receiver strangers can reach.
    const full = st.publicSharing === true;
    for (const id of ['secListeners', 'secBlocking', 'secHistory']) {
      const el = document.getElementById(id);
      if (el) el.hidden = false;
    }
    { const el = document.getElementById('secCountries'); if (el) el.hidden = !full; }
    // ★★★ ONLY DRAW WHAT THIS PLATFORM CAN ACTUALLY DO. The server advertises its maintenance
    //     actions; anything not listed is not shown. On macOS a reboot stops at the FileVault
    //     login and needs someone physically present, and on Android the USB radio is not
    //     re-detected until it is replugged — so on those platforms these buttons would not just
    //     be inert, they would STRAND the receiver (Stuart, 2026-08-07).
    //     ★ Per-BUTTON, not just per-section, so a platform can offer "restart" without "reboot".
    {
      // ★ The learned/cached data belongs to the RADIO, not to the platform's maintenance tools,
      //   so it is shown wherever the admin page is — every server has an RDS list and a logo
      //   cache, whatever it can or cannot do about its own packages.
      { const ls = document.getElementById('secLearned'); if (ls) ls.hidden = false; }
      void renderScans();   // ★★ V12: the owner's DAB / FM scans, per radio
      void renderAfc();     // ★★ V12: auto-PPM, per radio
      void renderAdsbRange();   // ★★ V12 beta94: the ADS-B range outline, per radio
      void renderAdsbFeed();    // ★★ V12 beta96: sharing ADS-B with flight trackers, per radio
      const offered = String(st.maintenance ?? '').split(',').filter(Boolean);
      const sec = document.getElementById('secMaintenance');
      // ★ High Detail Maps live here too, and a server can offer them with no package actions at
      //   all (an Android phone) — so the section shows for either.
      const md = st.mapglDetail && typeof st.mapglDetail === 'object' ? st.mapglDetail : null;
      const ad = st.adsbData && typeof st.adsbData === 'object' ? st.adsbData : null;
      if (sec) sec.hidden = offered.length === 0 && !md && !ad;
      renderMapglDetail(md);
      renderAdsbData(ad);
      for (const [id, act] of [['actUpdateCheck', 'update-check'], ['actUpdate', 'update'],
                               ['actUpdateAll', 'update-all'],
                               ['actRestart', 'restart'], ['actReboot', 'reboot'],
                               ['actDiag', 'diagnostics'], ['actDiagNote', 'diagnostics']] as const) {
        const el = document.getElementById(id);
        if (el) el.hidden = !offered.includes(act);
      }
      // ★ The scheduler is only meaningful where an update action exists to schedule.
      const sched = document.getElementById('updSchedRow');
      const schedAll = document.getElementById('updSchedAllRow');
      const snote = document.getElementById('updNote');
      // ★★ b101 a Mac updates ITSELF on request (MacUpdate.swift) — nothing fires a schedule there, so no schedule rows.
      const macApp = !!st.updates && typeof st.updates === 'object' && (st.updates as UpdateState).app === 'mac';
      lastMacApp = macApp;
      const canUpdate = !macApp && (offered.includes('update') || offered.includes('update-all'));
      if (sched) sched.hidden = macApp || !offered.includes('update');
      if (schedAll) schedAll.hidden = !offered.includes('update-all');
      if (snote) snote.hidden = !canUpdate;
      // ★★★ RECEIVE BETA UPDATES. The tick is the server's answer every refresh (does the beta apt source exist?),
      //     never this page's memory of a click — except while its own beta-on/beta-off is still running.
      const u = st.updates && typeof st.updates === 'object' ? st.updates as UpdateState : null;
      lastUpdates = u; lastOffered = offered;
      const canBeta = !!u && offered.includes('beta-on') && offered.includes('beta-off');
      const row = document.getElementById('betaRow');
      const box = document.getElementById('betaOptIn') as HTMLInputElement | null;
      if (row) row.hidden = !canBeta;
      if (box && canBeta && !betaBusy) { box.checked = !!u!.beta; box.disabled = false; }
      const line = document.getElementById('updOffer');
      const t = offered.includes('update') ? updateOfferText(u) : '';
      if (line) { line.textContent = t; line.hidden = !t; }
      const ub = document.getElementById('actUpdate');
      // ★ b101: not while it says UPDATING… — the poll must not relabel a button mid-job
      if (ub && !actBusy) ub.textContent = updateButton(offered.includes('update-stable') ? u : null).label;
    }

    // ★ The note explained a short page. The page is no longer short — only the visitor MAP is
    //   gated now — so it would be describing panels that are on screen.
    const note = document.getElementById('adminSimpleNote');
    if (note) note.hidden = true;

    // ★ Only render what is on screen. Not an optimisation for its own sake — rendering into a
    //   hidden panel is how a stale table survives a mode change and reappears wrong.
    // ★★ RENDER WHAT IS ON SCREEN. Listeners, bans and history are drawn in BOTH modes now; only
    //    the country map is still gated, so only it sits inside the `full` block below.
    renderSessions(ses);
    renderBans(st.bans ?? []);
    /* ★ Wire the filter to re-render from the SAME rows rather than refetch: the owner typing in a
     *  search box should not cost the Pi a request per keystroke, and the next two-second poll
     *  repaints with fresh data anyway. Guarded internally, so calling it each poll is free. */
    const connRows = conns.connections ?? [];
    wireConnFilter(() => renderConns(connRows));
    renderConns(connRows);
    if (full) {
      // ★★★ MACHINE-WIDE, not one radio's. `st.countries` is computed inside whichever process
      //     answered the status call, from ITS OWN connection log — so a listener on another radio
      //     is simply absent. Stuart, 2026-08-19: "brazil is on there but not shown", with a
      //     Brazilian listening on the RSP1B at that moment. Same root cause as the visitor count.
      // ★★ THE MAP IS THE PICTURE; THE BARS ARE THE GUARANTEE. renderCountries() draws first and
      //    always, so a server with no route out (a Pi on a LAN, which is most of them) still gets
      //    the chart it has always had. The map replaces it only once Leaflet has actually loaded.
      const ccList = countriesFrom(conns.connections ?? [], st.countries ?? []);
      renderCountries(ccList);
      renderCountryMap(ccList).then((ok) => {
        const bars = document.getElementById('adminCountries');
        if (ok && bars) bars.hidden = true;
      });
    }
    // ★ Always, in both modes: the header names which server you are looking at, and an early
    //   return past it would leave it stale — which on an admin page is the one thing that must
    //   never be wrong.
    // ★ Show what is SET, not what was last sent — the same rule as the CPU governor and the
    //   front end. A control that displays the user's last click rather than the server's state
    //   will eventually disagree with it, silently.
    {
      const show = (daySel: string, hourSel: string, hour: any, day: any) => {
        const d = document.getElementById(daySel) as HTMLSelectElement | null;
        const h = document.getElementById(hourSel) as HTMLSelectElement | null;
        if (!d || !h) return;
        // ★ Never yank a dropdown the user is currently using.
        if (document.activeElement === d || document.activeElement === h) return;
        if (typeof hour !== 'number') return;
        d.value = hour < 0 ? '-2' : String(day);
        if (hour >= 0) h.value = String(hour);
      };
      show('updSrvDay', 'updSrvHour', st.updateSrvHour, st.updateSrvDay);
      show('updAllDay', 'updAllHour', st.updateAllHour, st.updateAllDay);
    }
    // ★★ DECODERS — what is in use right now, against the limit, from the server (B6). A server
    //    too old to send `decoders` hides the row rather than showing a control that does nothing.
    {
      const d = st.decoders;
      const row = document.getElementById('admDecRow');
      const note = document.getElementById('admDecNote');
      const inp = document.getElementById('admDecMax') as HTMLInputElement | null;
      if (row) row.hidden = !d;
      if (note) note.hidden = !d;
      if (d && note) {
        const running = Array.isArray(d.running) ? d.running : [];
        // ★ V12: Band spots named as such (spotsScope "band"), Single as the FT8 it always was.
        const what = running.map((r: any) => [r.decoder, r.spots ? (r.spotsScope === 'band' ? 'Band skimmer' : 'FT8') : ''].filter(Boolean).join(' + ')).filter(Boolean);
        note.textContent = `${d.inUse ?? 0} of ${d.max} in use on this machine`
          + (what.length ? ` (${what.join(', ')})` : '')
          + ` — ${d.set > 0 ? 'your limit' : `automatic for this hardware (${d.default})`}. `
          + 'On a locked range each listener decodes their own frequency; on a shared dial one decoder '
          + 'serves everybody and counts once. The next one past the limit is refused, and the listener is told why.';
      }
      // ★ Never yank a field the owner is typing in.
      if (d && inp && document.activeElement !== inp) inp.value = d.set > 0 ? String(d.set) : '';
    }
    $('adminHost').textContent = host;
  } catch (e) {
    // ★ SAY SO IN PLACE rather than silently freezing. A monitoring page that stops updating
    //   without a word is indistinguishable from a machine that has stopped having problems —
    //   which is the single most dangerous thing this screen could imply.
    if (++failures >= 2) {
      $('adminHost').textContent = `${host} — not responding (${(e as Error).message})`;
    }
  }
}

// ── High Detail Maps (the GPU map's optional close-in pack) ──────────────────────────────────
//
// ★★ WHAT THE SERVER SAYS, EVERY REFRESH. The status carries mapglDetail =
//    {installed, bytes, downloading, written, total, error, available}; this row only ever draws
//    that — never what this page last asked for — so a download started from another browser, or
//    finished while this one was closed, reads correctly. The panel's 2-second refresh IS the poll.
// ★ Stuart's wording, one sentence and one button: what is true, and the one thing to do about it.
type MapglAction = 'mapgl-detail-install' | 'mapgl-detail-remove' | '';
let mapglAction: MapglAction = '';
let mapglBytes = 0;
let mapglShown = '';
const MAPGL_DETAIL_MB = 239;     // ★ DETAIL_BYTES 250319197 ≈ 239 MiB (v4, rivers as water, 2026-11-20) — the same asset the app downloads

function renderMapglDetail(md: any) {
  const row = document.getElementById('mapglDetailRow');
  const text = document.getElementById('mapglDetailText');
  const btn = document.getElementById('mapglDetailBtn') as HTMLButtonElement | null;
  const bar = document.getElementById('mapglDetailBar');
  if (!row || !text || !btn || !bar) return;
  if (!md) { row.hidden = true; bar.hidden = true; mapglAction = ''; mapglShown = ''; return; }
  const mb = (n: number) => Math.max(1, Math.round((Number(n) || 0) / 1048576));
  let sentence = '', label = '', action: MapglAction = '', pct = -1;
  if (md.downloading) {
    const total = Number(md.total) || 0, written = Number(md.written) || 0;
    pct = total > 0 ? Math.min(100, Math.floor((100 * written) / total)) : 0;
    sentence = total > 0
      ? `Downloading High Detail Maps — ${pct}% (${mb(written)} of ${mb(total)} MB).`
      : 'Downloading High Detail Maps — starting…';
  } else if (md.installed) {
    mapglBytes = Number(md.bytes) || 0;
    sentence = `High Detail Maps installed, space used ${mb(mapglBytes)} MB —`;
    label = 'REMOVE'; action = 'mapgl-detail-remove';
  } else if (md.available === false) {
    // ★★ NO BUTTON. This server has no way to fetch the file, and a button that can only fail is
    //    worse than a sentence that says why (AGENTS.md).
    sentence = 'High Detail Maps not installed. This server cannot download them itself, so they '
             + 'cannot be installed from here — the maps work without them, with less detail close in.';
  } else if (md.error) {
    sentence = `High Detail Maps download failed: ${String(md.error)}`;
    label = 'RETRY'; action = 'mapgl-detail-install';
  } else {
    sentence = `High Detail Maps not installed. They need about ${MAPGL_DETAIL_MB} MB on this server `
             + 'and are a one-time download —';
    label = 'DOWNLOAD NOW'; action = 'mapgl-detail-install';
  }
  row.hidden = false;
  bar.hidden = pct < 0;
  if (pct >= 0) (bar.firstElementChild as HTMLElement).style.width = pct + '%';
  mapglAction = action;
  // ★ Only touch the DOM when the words change: re-rendering a button every 2 s under the pointer
  //   eats the click that lands mid-swap.
  const key = sentence + '|' + label;
  if (key === mapglShown) return;
  mapglShown = key;
  text.textContent = sentence;
  btn.textContent = label;
  btn.hidden = !label;
  btn.disabled = false;
}

async function mapglDetailClick(msg: (id: string, text: string) => void) {
  const action = mapglAction;
  if (!action) return;
  if (action === 'mapgl-detail-remove' && !window.confirm(
    `Remove High Detail Maps from this server?\n\nThis frees about ${Math.max(1, Math.round(mapglBytes / 1048576))} MB. `
    + 'The maps keep working with less detail close in, and you can download them again at any time.')) return;
  const btn = document.getElementById('mapglDetailBtn') as HTMLButtonElement | null;
  if (btn) btn.disabled = true;
  try {
    await post('action', { action });
    // ★ A download reports itself in the row (the progress), so nothing here would stay true.
    msg('mapglMsg', action === 'mapgl-detail-remove' ? 'High Detail Maps removed.' : '');
  } catch (e) {
    console.error(`High Detail Maps: ${action} failed`, e);
    // ★ The server's own sentence ("the High Detail Maps are already downloading"), as a sentence.
    const m = String((e as Error).message || 'the server refused');
    msg('mapglMsg', m.charAt(0).toUpperCase() + m.slice(1) + (/[.!?]$/.test(m) ? '' : '.'));
    if (btn) btn.disabled = false;
  }
  // ★ Show the server's answer now rather than at the next 2-second tick.
  try { mapglShown = ''; renderMapglDetail((await get('status')).mapglDetail ?? null); }
  catch (e) { console.error('High Detail Maps: status after the action could not be read', e); }
}

// ── ★★ V12 ADS-B aircraft data + the owner's logos (beside the map pack, the same pattern) ─────────────────
//
// ★★ WHAT THE SERVER SAYS, EVERY REFRESH — st.adsbData (vibe_adsb_data_update.h statusJson): the tables' dates and
//    sources, the weekly update's switch and its last result, the installed logo / silhouette counts, the credits.
let adsbShown = '';
const fmtDay = (unix: number) => unix > 0 ? new Date(unix * 1000).toLocaleDateString('en-GB', { day: 'numeric', month: 'short', year: 'numeric' }) : '';
function renderAdsbData(d: any) {
  const ids = ['adsbDataRow', 'adsbDataUpdRow', 'adsbImgRow', 'adsbImgCountRow', 'adsbDataNote'];
  if (!d) { for (const id of ids) { const el = document.getElementById(id); if (el) el.hidden = true; } adsbShown = ''; return; }
  for (const id of ids) { const el = document.getElementById(id); if (el) el.hidden = false; }
  const n = (v: unknown) => (Number(v) || 0).toLocaleString('en-GB');
  let sentence: string;
  if (d.micFile || d.vrsFile) {
    const parts = [];
    if (d.micFile) parts.push(`${n(d.aircraft)} aircraft (Mictronics, ${fmtDay(d.micBuilt)})`);
    if (d.vrsFile) parts.push(`${n(d.routes)} routes and ${n(d.airports)} airports (VRS, ${fmtDay(d.vrsBuilt)})`);
    sentence = `Aircraft data: ${parts.join('; ')}.`;
  } else {
    sentence = 'Aircraft data: the starter only (countries, military blocks, airlines and types) — registrations and '
             + 'routes arrive with the first download.';
  }
  const stat = [d.micStatus ? `Mictronics: ${d.micStatus}` : '', d.vrsStatus ? `VRS: ${d.vrsStatus}` : ''].filter(Boolean).join(' · ');
  if (d.busy) sentence += ' Checking for updates now…';
  else if (Number(d.checked) > 0) sentence += ` Last checked ${fmtDay(d.checked)}${stat ? ` (${stat})` : ''}.`;
  if (d.updates && Number(d.next) > 0 && !d.busy) sentence += ` Next check ${fmtDay(d.next)}.`;
  if (d.available === false) sentence += ' This server cannot download updates itself.';
  const counts = `Your operator logos: ${n(d.logos)} · silhouettes: ${n(d.silhouettes)}.`;
  const key = sentence + '|' + counts + '|' + d.updates + '|' + d.available + '|' + d.busy;
  if (key === adsbShown) return;
  adsbShown = key;
  const t = document.getElementById('adsbDataText'); if (t) t.textContent = sentence;
  const chk = document.getElementById('adsbDataCheck') as HTMLButtonElement | null;
  // ★ no button that can only fail (AGENTS.md): a server with no downloader gets none
  // ★ b101: the button says it is working while the server checks (Mac Ha 12-03: a button that only greys reads as dead)
  if (chk) { chk.hidden = d.available === false; chk.disabled = !!d.busy; chk.textContent = d.busy ? 'CHECKING\u2026' : 'CHECK NOW'; }
  const upd = document.getElementById('adsbDataUpd') as HTMLInputElement | null;
  if (upd) { upd.checked = !!d.updates; upd.disabled = d.available === false; }
  const c = document.getElementById('adsbImgCount'); if (c) c.textContent = counts;
  const lr = document.getElementById('adsbLogoRm'); if (lr) lr.hidden = !(Number(d.logos) > 0);
  const sr = document.getElementById('adsbSilRm'); if (sr) sr.hidden = !(Number(d.silhouettes) > 0);
  const note = document.getElementById('adsbDataNote');
  if (note) note.textContent = 'Contains information from the Mictronics aircraft database, which is made available under the '
    + 'ODC Attribution License; routes, airports, airlines and types from Virtual Radar Server standing data (CC0). '
    + 'Logos and silhouettes are your own: a VRS-style zip (OperatorFlags/ and Silhouettes/ folders; files named by '
    + 'operator code, registration, operator-type or ICAO address; .png .bmp .svg .gif .jpg). Nothing of ours is shipped.';
}

async function adsbDataAction(action: string, done: string, msg: (id: string, text: string) => void) {
  try { await post('action', { action }); msg('adsbMsg', done); }
  catch (e) {
    console.error(`aircraft data: ${action} failed`, e);
    const m = String((e as Error).message || 'the server refused');
    msg('adsbMsg', m.charAt(0).toUpperCase() + m.slice(1) + (/[.!?]$/.test(m) ? '' : '.'));
  }
  try { adsbShown = ''; renderAdsbData((await get('status')).adsbData ?? null); }
  catch (e) { console.error('aircraft data: status after the action could not be read', e); }
}

/** ★★ The zip upload: the FILE as the body (up to 64 MB), admin-proved like every other call. The server unpacks it
 *  safely (vibe_adsb_images_install.h) and answers with "Installed N logos and M silhouettes (K skipped: …)". */
async function adsbImgUpload(msg: (id: string, text: string) => void) {
  const f = (document.getElementById('adsbImgFile') as HTMLInputElement | null)?.files?.[0];
  if (!f) { msg('adsbMsg', 'Choose a .zip of logos or silhouettes first.'); return; }
  if (f.size > 64 * 1048576) { msg('adsbMsg', 'That zip is larger than 64 MB — split it, or remove what is not images.'); return; }
  const kind = (document.getElementById('adsbImgKind') as HTMLSelectElement | null)?.value || 'auto';
  const go = document.getElementById('adsbImgGo') as HTMLButtonElement | null;
  if (go) go.disabled = true;
  msg('adsbMsg', `Uploading ${f.name} (${Math.max(1, Math.round(f.size / 1048576))} MB)…`);
  try {
    const r = await fetch(`${base()}/vibeserver/admin/adsb-images?${await q()}&kind=${encodeURIComponent(kind)}`, { method: 'POST', body: f });
    const j = await r.json().catch(() => ({}));
    msg('adsbMsg', String(j.message || j.error || `HTTP ${r.status}`));
  } catch (e) {
    console.error('aircraft data: logo zip upload failed', e);
    msg('adsbMsg', 'The upload did not reach the server.');
  }
  if (go) go.disabled = false;
  try { adsbShown = ''; renderAdsbData((await get('status')).adsbData ?? null); }
  catch (e) { console.error('aircraft data: status after the upload could not be read', e); }
}

// ── Open / close ──────────────────────────────────────────────────────────────────────────────

/** What is showing right now, in the owner's own words — read from the server, never assumed. */
async function refreshNotice() {
  const el = document.getElementById('noticeNow');
  if (!el) return;
  let j: any = null;
  try { j = await get('notice'); } catch { el.textContent = ''; return; }
  const text = String(j?.text ?? '');
  const left = Number(j?.secondsLeft ?? 0);
  if (!text) { el.textContent = 'Nothing showing.'; return; }
  // ★ -1 is "no end date", and it must NOT read as though it were about to expire.
  el.textContent = left < 0
    ? `Showing until you clear it: “${text}”`
    : `Showing for another ${Math.max(1, Math.round(left / 60))} min: “${text}”`;
  const box = document.getElementById('noticeText') as HTMLInputElement | null;
  if (box && !box.value) box.value = text;
}

export function openAdmin(currentHost: string, adminPassword: string) {
  host = currentHost;
  password = adminPassword;
  open = true;
  unBack?.(); unBack = pushBack(() => closeAdmin());   // back (Escape, Backspace, a pad's back) closes it
  $('adminPanel').dataset.navscope = '';               // and the highlight moves within it (gamepad.ts)
  failures = 0;
  // ★ Fresh wholes on every open — the host may be a different receiver this time.
  connCache.clear(); histRows = []; histFields = []; rxHist.clear();
  $('adminPanel').hidden = false;
  // ★ What is showing RIGHT NOW, asked of the server — not what this page last sent.
  void refreshNotice();
  $('adminHost').textContent = host;
  void refresh();
  window.clearInterval(timer);
  // ★ 2 s, not 1. This page's whole job is to avoid loading the machine it is watching, and
  //   nothing here changes meaningfully faster than that — the load average itself is a
  //   one-minute mean.
  timer = window.setInterval(refresh, 2000);
}

let unBack: (() => void) | null = null;

export function closeAdmin() {
  open = false;
  unBack?.(); unBack = null;
  stopFollowing();
  window.clearInterval(timer);
  timer = 0;
  $('adminPanel').hidden = true;
}

export function isAdminOpen() { return open; }

/** Wire the buttons once. The tables are re-rendered constantly, so their buttons are handled by
 *  DELEGATION — per-row listeners would leak on every refresh. */
let wired = false;

/** Wire the panel once, from whichever entry point gets there first.
 *  ★★★ IT USED TO BE CALLED ONLY FROM startApp(), which runs only after connecting to a RADIO. So
 *      on the landing page — where an owner opens this precisely BECAUSE they do not want to take
 *      a radio — nothing was wired: every maintenance button was inert and the update-schedule
 *      selects were empty boxes, because the options are built in here too (Stuart, 2026-08-08:
 *      "these buttons at the bottom also dont work on this combined screen").
 *  ★ Guarded rather than moved: both entry points are legitimate, and wiring twice would give
 *    every button two handlers — one press, two reboots. */
export function initAdmin(getHost: () => string, getPassword: () => string) {
  if (wired) return;
  wired = true;
  $('btnServerAdmin')?.addEventListener('click', () => {
    const pw = getPassword();
    // ★ A ticket is enough on its own — see q(). Only refuse when there is NEITHER.
    if (!pw && !inAdminMode()) {
      alert('Enter the admin password first: MENU, SERVER, PASSWORD.');
      return;
    }
    document.getElementById('menu')?.classList.remove('show');
    openAdmin(getHost(), pw);
  });
  $('adminPanelClose')?.addEventListener('click', closeAdmin);
  // ★ Back (Escape, Backspace, a pad's back) closes it, like every other panel here — registered in openAdmin.

  const msg = (id: string, text: string) => { const el = document.getElementById(id); if (el) el.textContent = text; };

  // ── Blocking ────────────────────────────────────────────────────────────────────────────
  $('banAdd')?.addEventListener('click', async () => {
    const cidr = ($('banCidr') as HTMLInputElement).value.trim();
    const reason = ($('banReason') as HTMLInputElement).value.trim();
    const minutes = Number(($('banFor') as HTMLSelectElement).value) || 0;
    if (!cidr) { msg('banMsg', 'Enter an address or a range.'); return; }
    try {
      const r = await post('ban', { cidr, reason, minutes });
      // ★ REPORT THE KICK. A ban that leaves the banned listener connected is not a ban, and
      //   saying "blocked, and disconnected 1 listener" is what proves it took effect.
      msg('banMsg', r.kicked > 0
        ? `Blocked ${cidr} and disconnected ${r.kicked} listener${r.kicked === 1 ? '' : 's'}.`
        : `Blocked ${cidr}. Nobody was connected from it.`);
      ($('banCidr') as HTMLInputElement).value = '';
      ($('banReason') as HTMLInputElement).value = '';
      void refresh();
    } catch (e) {
      // ★★★ A 401 MEANS THE SESSION HAS GONE, NOT THAT IT SHOULD BE RETRIED. Re-polling an expired
      //     ticket every two seconds was scored server-side as a wrong password each time, and the
      //     brute-force backoff then refused the OWNER's correct password in the menu — the page
      //     locked its own operator out of the machine it is for (Stuart, 2026-08-08). Stop, say
      //     so, and let them sign in again.
      if (/HTTP 401/.test((e as Error).message)) {
        window.clearInterval(timer); timer = 0;
        $('adminHost').textContent = `${host} — admin session expired, sign in again`;
        return;
      }

      msg('banMsg', (e as Error).message);
    }
  });

  // ★ The DISCONNECT duration: remembered at once, so every row's list and the next kick agree.
  document.getElementById('adminPanelBody')?.addEventListener('change', (ev) => {
    const t = ev.target as HTMLElement;
    if (!(t instanceof HTMLSelectElement) || !t.classList.contains('kickFor')) return;
    try { localStorage.setItem(KICK_KEY, t.value); } catch { /* private mode */ }
    document.querySelectorAll<HTMLSelectElement>('select.kickFor').forEach((sel) => { sel.value = t.value; });
    t.blur();
  });

  // Delegated row actions, for both tables.
  document.getElementById('adminPanelBody')?.addEventListener('click', async (ev) => {
    const t = (ev.target as HTMLElement).closest('button');
    if (!t) return;
    const kick   = t.getAttribute('data-kick');
    const ban    = t.getAttribute('data-ban');
    const unban  = t.getAttribute('data-unban');
    const banAsn = t.getAttribute('data-banasn');
    try {
      if (kick) {
        const minutes = kickMinutes();
        const r = await post('kick', { session: kick, minutes });
        const mins = Number(r.minutes) || minutes;
        msg('kickMsg', r.kicked > 0
          ? `Disconnected — they can rejoin in ${mins >= 60 ? `${mins / 60} h` : `${mins} min`}.`
          : 'That listener had already gone.');
        void refresh();
      }
      else if (unban) { await post('unban', { cidr: unban }); msg('banMsg', `Removed ${unban}.`); void refresh(); }
      else if (banAsn) {
        // ★★★ THE BIGGEST BUTTON ON THIS PAGE, so it names what it will actually do. Blocking a
        //     network can block a whole ISP and everyone behind it — for a residential provider
        //     that is a town. The confirmation states the network by NAME, not just its number,
        //     because "AS5089" means nothing and "AS5089 Virgin Media" means everything.
        const name = t.getAttribute('data-netname') || banAsn;
        if (!confirm(`Block the entire network ${name}?\n\n`
                   + `This blocks EVERY address belonging to that network, not just this one. `
                   + `If it is a home internet provider, that may be a great many innocent `
                   + `listeners.\n\nUse it for hosting and proxy networks; think twice for an ISP.`)) return;
        const r = await post('ban', { cidr: banAsn, reason: `network blocked: ${name}`, minutes: 0 });
        msg('banMsg', `Blocked ${name}${r.kicked ? `, disconnected ${r.kicked}` : ''}.`);
        void refresh();
      }
      else if (ban) {
        // ★ CONFIRM, and say what it will do. This button sits in a table row next to a
        //   DISCONNECT, and the two are one careless click apart — but only one of them is
        //   remembered forever.
        if (!confirm(`Block ${ban} from this receiver?\n\n`
                   + `They will be disconnected now and refused in future, until you remove the `
                   + `block on this page.`)) return;
        const r = await post('ban', { cidr: ban, reason: 'blocked from the admin page', minutes: 0 });
        msg('banMsg', `Blocked ${ban}${r.kicked ? `, disconnected ${r.kicked}` : ''}.`);
        void refresh();
      }
    } catch (e) {
      msg('banMsg', (e as Error).message);
    }
  });

  // ── Maintenance ─────────────────────────────────────────────────────────────────────────
  // ★★ THE DESTRUCTIVE ONES ASK FIRST, AND NAME THE COST IN LISTENERS. "Reboot?" is a question
  //    about a machine; "reboot, disconnecting 6 listeners?" is a question about people, and it
  //    is the one the owner actually wants to be asked.
  let logTimer = 0;
  stopFollowing = () => {
    window.clearInterval(logTimer); logTimer = 0;
    // ★ b101: closing the panel mid-job must not leave the buttons held for the next open, with nothing following
    if (actBusy) jobDone();
  };

  // ── ★★★ b101 THE BUTTON SAYS IT IS WORKING, AND ITS OUTPUT IS IN VIEW ────────────────────────────────────
  //   Mac Ha (Discord, 2026-12-03): ticked beta updates, pressed UPDATE VIBESERVER, "nothing happening". It was
  //   working — the output box had drifted to the very foot of a panel that had grown maps, aircraft data and logos
  //   beneath these buttons (Stuart: "that menu has become bigger so the terminal has moved away from the buttons
  //   that control it"). Now #actLog sits DIRECTLY under the buttons (index.html), a press shows it at once with a
  //   waiting line and brings it into view, the pressed button reads UPDATING… / CHECKING…, and every button that
  //   writes to the same root helper is held until the job ends (one helper, one job at a time). The other
  //   sections' jobs (maps, aircraft data, logos, schedule, notice, learned stations) answer on a line of their own
  //   beside their own buttons, never here.
  const LOG_BUTTONS = ['actUpdateCheck', 'actUpdate', 'actUpdateAll', 'actRestart', 'actReboot', 'actDiag'];
  const BUSY_LABEL: Record<string, string> = {
    'update-check': 'CHECKING…', update: 'UPDATING…', 'update-stable': 'GOING BACK TO STABLE…',
    'update-all': 'UPDATING ALL PACKAGES…', restart: 'RESTARTING…', reboot: 'REBOOTING…',
    diagnostics: 'PREPARING…',
  };
  let busyBtn: HTMLElement | null = null, busyWas = '';
  const holdButtons = (btnId: string | null, action: string) => {
    actBusy = true;
    for (const id of LOG_BUTTONS) { const b = document.getElementById(id) as HTMLButtonElement | null; if (b) b.disabled = true; }
    busyBtn = btnId ? document.getElementById(btnId) : null;
    if (busyBtn) {
      busyWas = busyBtn.textContent ?? '';
      busyBtn.textContent = BUSY_LABEL[action] ?? 'WORKING…';
      busyBtn.classList.add('aBusy');
    }
  };
  const releaseButtons = () => {
    actBusy = false;
    for (const id of LOG_BUTTONS) { const b = document.getElementById(id) as HTMLButtonElement | null; if (b) b.disabled = false; }
    if (busyBtn) { busyBtn.textContent = busyWas; busyBtn.classList.remove('aBusy'); busyBtn = null; }
    // ★ the update button's label is the server's again (it may now offer nothing, or BACK TO STABLE)
    void refresh();
  };
  /** The job is over, whichever way: release the buttons, then whoever was waiting (the beta tick-box). */
  const jobDone = () => {
    const fin = onActionFinished; onActionFinished = null;
    releaseButtons();
    fin?.();
  };
  /** ★ 'nearest': no jump when it is already on screen; on a phone it brings the box up under the thumb. */
  const showLog = () => {
    // ★ after this frame's layout (the box has just been un-hidden); a timeout, so it also runs in a background tab
    window.setTimeout(() => {
      const box = $('actLog');
      (box.hidden ? $('actMsg') : box).scrollIntoView?.({ behavior: 'smooth', block: 'nearest' });
    }, 0);
  };

  /** ★★ FOLLOW THE ACTION'S OUTPUT until the server says it has finished.
   *  ★ Polled SEPARATELY from the main refresh, and faster: an apt run prints in bursts and the
   *    2 s page poll would make it look frozen between them. It stops itself when the action
   *    ends, so nothing keeps polling once there is nothing to watch.
   *  ★★★ b101 THE SERVER RESTARTS UNDER AN UPDATE. Fitting a new VibeServer restarts the service, so for some seconds
   *      every request fails — and the follower used to swallow that in silence, which is exactly when the panel
   *      looked dead. Now the line says VibeServer is restarting, the follower keeps going until it answers again
   *      (the root helper and its log carry on regardless), and when a new version was fitted the page RELOADS itself
   *      so the owner is running the client that version serves, not the old one talking to the new server.
   *  @param before what the log said BEFORE the request — the previous action's output, which
   *  the server only replaces once the helper starts. Seeing it again is "not started yet".
   *  @param installedBefore the version this server ran before the job (status.updates.installed). */
  const followLog = (before = '', action = '', installedBefore = '') => {
    const box = $('actLog');
    window.clearInterval(logTimer);
    let idleRounds = 0, down = 0, wentAway = false, inFlight = false;
    const stop = () => { window.clearInterval(logTimer); logTimer = 0; };
    const step = async () => {
      let j: any;
      try { j = await get('maintenance-log'); }
      catch {
        // ★ two misses in a row (~2 s) is the server going away, not a blip
        if (++down === 2) {
          wentAway = true;
          msg('actMsg', action === 'restart'
            ? 'VibeServer is restarting — this line says when it is back.'
            : 'VibeServer is restarting to fit the new version — this panel carries on by itself when it is back.');
        }
        // ★ five minutes with no answer: stop polling a silent address, and say what to do
        if (down > 330) {
          stop();
          msg('actMsg', 'VibeServer has not answered for five minutes. Reload this page to see whether it is back; '
                      + 'if it is not, the machine may need restarting.');
          jobDone();
        }
        return;
      }
      if (wentAway && down > 0) msg('actMsg', 'VibeServer is back — following the rest of the job…');
      down = 0;
      let text = String(j.text ?? '');
      // ★★★ THE PREVIOUS RUN'S LOG IS NOT THIS RUN'S. Until the helper truncates it the file
      //     still holds the last action's output AND its end marker, so this looked finished
      //     on the first poll and the button appeared dead until pressed again (Stuart,
      //     2026-09-10). Treat an unchanged log as "nothing yet" — newer servers also unlink
      //     it at the request, so this is belt and braces for older ones.
      if (!j.running && text && text === before) text = '';
      if (text) {
        box.hidden = false;
        const atBottom = box.scrollTop + box.clientHeight >= box.scrollHeight - 24;
        box.textContent = text;
        // ★ Only auto-scroll if the reader was already at the bottom — yanking the view while
        //   somebody is reading back through an error is worse than not scrolling at all.
        if (atBottom) box.scrollTop = box.scrollHeight;
      }
      if (j.running) { idleRounds = 0; return; }
      // ★★ Do not stop on the FIRST not-running reply. The helper is triggered by systemd
      //    noticing a file, so for a moment after the request there is no log and nothing
      //    running — stopping there would abandon the action just before it started.
      // ★ Up to ~11 s: a path unit normally fires within a second, but an apt lock or a slow
      //   SD card has been seen to hold the helper longer than the old 3.6 s allowed.
      if (++idleRounds < 12 && !text) return;
      stop();
      if (!text) {
        box.hidden = true;
        msg('actMsg', 'The maintenance helper did not start. Is vibeserver-maintenance.path enabled?');
        jobDone();
        return;
      }
      const failed = Number(j.exitCode) !== 0;
      box.classList.toggle('failed', failed);
      box.classList.toggle('done', !failed);
      // ★★ A NEW VERSION FITTED → load its page. The version is the server's answer (dpkg), compared with what it said
      //    before the job; a restart seen mid-update counts too, as only fitting a new package restarts it.
      if (!failed && action.startsWith('update') && action !== 'update-check') {
        let now = '';
        try { now = String((await get('status')).updates?.installed ?? ''); } catch { /* compare what we have */ }
        if ((now && installedBefore && now !== installedBefore) || wentAway) {
          msg('actMsg', `Finished — ${now ? `VibeServer ${now} is` : 'the new VibeServer is'} running. `
                      + 'Reloading this page in a few seconds to load it; open SERVER ADMIN from the menu again if you need it.');
          jobDone();
          window.setTimeout(() => location.reload(), 5000);
          return;
        }
      }
      msg('actMsg', failed ? `Finished with errors (exit ${j.exitCode}).`
                  : wentAway ? 'Finished — VibeServer restarted and is answering again.' : 'Finished.');
      jobDone();
    };
    const tick = async () => {
      if (inFlight) return;   // ★ a slow answer (a tunnel, a restart) must not stack polls on one another
      inFlight = true;
      try { await step(); } finally { inFlight = false; }
    };
    void tick();
    logTimer = window.setInterval(tick, 900);
  };

  /** ★ b101 REBOOT: the machine goes away and its log may not survive it, so watch for the machine itself instead —
   *  gone, then answering — and say so, rather than leaving a line that ends "will stop responding". */
  const waitForMachine = () => {
    window.clearInterval(logTimer);
    let rounds = 0, down = 0, inFlight = false;
    logTimer = window.setInterval(async () => {
      if (inFlight) return;
      inFlight = true;
      try {
        rounds++;
        let up = true;
        try { await get('status'); } catch { up = false; down++; }
        if (up && down > 0) {
          window.clearInterval(logTimer); logTimer = 0;
          msg('actMsg', 'The machine is back up.');
          jobDone();
        } else if (rounds > 100) {
          window.clearInterval(logTimer); logTimer = 0;
          msg('actMsg', down ? 'The machine has not answered for five minutes — it may need a hand.'
                             : 'The machine has not gone down after five minutes — the reboot may not have started.');
          jobDone();
        }
      } finally { inFlight = false; }
    }, 3000);
  };

  const act = async (action: string, confirmText?: string, btnId: string | null = null) => {
    if (actBusy) return;
    if (confirmText) {
      let n = 0;
      try { n = (await get('status')).listeners ?? 0; } catch { /* ask anyway */ }
      const who = n > 0 ? `\n\nThis will disconnect ${n} listener${n === 1 ? '' : 's'}.` : '';
      if (!confirm(confirmText + who)) return;
    }
    holdButtons(btnId, action);
    msg('actMsg', 'Asking the server…');
    const box = $('actLog');
    box.classList.remove('done', 'failed');
    // ★ b101: the box appears AT ONCE, under the button, with a line of its own — never a quiet gap until apt prints
    box.textContent = 'Waiting for the server’s maintenance helper to start…';
    box.hidden = false;
    showLog();
    const installedBefore = String(lastUpdates?.installed ?? '');
    // ★ Snapshot the previous action's output BEFORE asking, so the follower can tell it apart
    //   from this action's — see followLog.
    let before = '';
    try { before = String((await get('maintenance-log')).text ?? ''); } catch { /* none */ }
    try {
      await post('action', { action });
      // ★ Reboot and shutdown take the server away mid-action, so the follower will simply stop
      //   getting answers. That is not a failure and must not be reported as one.
      if (action === 'reboot' || action === 'shutdown') {
        box.hidden = true;
        waitForMachine();
        msg('actMsg', 'Rebooting. This page stops responding for a minute or two — this line says when the machine is back.');
        return;
      }
      followLog(before, action, installedBefore);
      msg('actMsg', action === 'restart'
        ? 'Restarting VibeServer — this line says when it is back.'
        : action === 'update' && lastMacApp
        ? 'Updating VibeServer on the Mac: download, check it is genuine, install, restart. The steps appear below; '
          + 'this page carries on by itself when it is back.'
        : action === 'update'
        ? 'Installing updates. VibeServer restarts itself if a new version is fitted, and this page reloads when it is back.'
        : action === 'update-stable'
        ? 'Going back to the stable version. VibeServer restarts itself when it is fitted, and this page reloads when it is back.'
        : action === 'update-all'
        ? 'Upgrading every package. This can take many minutes on a small board; the output is below as it happens.'
        : action === 'beta-on'
        ? 'Turning on beta updates…'
        : action === 'beta-off'
        ? 'Turning off beta updates…'
        : 'Checking for updates…');
    } catch (e) {
      box.hidden = true;
      msg('actMsg', (e as Error).message);
      jobDone();
    }
  };
  // ★★★ RECEIVE BETA UPDATES. Asked first; then the root helper adds or removes the beta apt source and works out the
  //     new offer. The box is held (disabled) until that finishes — and released either way, so a failed run never
  //     leaves a dead control — and the next refresh shows what the SYSTEM now says, not what was clicked.
  $('betaOptIn')?.addEventListener('change', () => {
    const box = $('betaOptIn') as HTMLInputElement;
    const want = box.checked;
    if (actBusy) { box.checked = !want; return; }   // ★ b101: one job at a time — the helper is busy with another
    if (!window.confirm(betaConfirmText(want, lastUpdates?.app === 'mac'))) { box.checked = !want; return; }
    betaBusy = true; box.disabled = true;
    onActionFinished = () => { betaBusy = false; box.disabled = false; void refresh(); };
    void act(want ? 'beta-on' : 'beta-off');
  });
  // ── Scheduled updates ───────────────────────────────────────────────────────────────────
  {
    const DAYS = [['-2', 'never'], ['-1', 'every day'], ['0', 'Sundays'], ['1', 'Mondays'],
                  ['2', 'Tuesdays'], ['3', 'Wednesdays'], ['4', 'Thursdays'], ['5', 'Fridays'],
                  ['6', 'Saturdays']];
    const fill = (daySel: string, hourSel: string, defDay: string, defHour: string) => {
      const d = $(daySel) as HTMLSelectElement, h = $(hourSel) as HTMLSelectElement;
      for (const [v, label] of DAYS) {
        const o = document.createElement('option'); o.value = v; o.textContent = label; d.appendChild(o);
      }
      for (let i = 0; i < 24; i++) {
        const o = document.createElement('option');
        o.value = String(i); o.textContent = `${String(i).padStart(2, '0')}:00`;
        h.appendChild(o);
      }
      d.value = defDay; h.value = defHour;
    };
    // ★ Small hours by default — least likely to interrupt someone listening.
    fill('updSrvDay', 'updSrvHour', '-2', '4');
    fill('updAllDay', 'updAllHour', '-2', '4');

    $('updSave')?.addEventListener('click', async () => {
      // ★ "never" is day -2 in the UI; the SERVER's definition of off is hour -1. Converting here
      //   keeps one definition of "off" on the server rather than two that must agree.
      const read = (daySel: string, hourSel: string) => {
        const d = Number(($(daySel) as HTMLSelectElement).value);
        const h = Number(($(hourSel) as HTMLSelectElement).value);
        return d === -2 ? { hour: -1, day: -1 } : { hour: h, day: d };
      };
      const srv = read('updSrvDay', 'updSrvHour');
      const all = read('updAllDay', 'updAllHour');
      try {
        await post('schedule', { updateSrvHour: srv.hour, updateSrvDay: srv.day,
                                 updateAllHour: all.hour, updateAllDay: all.day });
        const parts: string[] = [];
        if (srv.hour >= 0) parts.push(`VibeServer at ${String(srv.hour).padStart(2, '0')}:00`);
        if (all.hour >= 0) parts.push(`all packages at ${String(all.hour).padStart(2, '0')}:00`);
        msg('updSchedMsg', parts.length ? `Saved — ${parts.join(', ')}.` : 'Automatic updates turned off.');
      } catch (e) { msg('updSchedMsg', (e as Error).message); }
    });
  }

  // ── Decoders at once (B6) ─────────────────────────────────────────────────────────────────
  $('admDecSave')?.addEventListener('click', async () => {
    const v = Math.max(0, Math.min(64, parseInt(($('admDecMax') as HTMLInputElement).value || '0', 10) || 0));
    try {
      const r = await post('decoders', { max: v });
      msg('admDecMsg', v ? `Saved — at most ${r.max} decoders at once on this machine.`
                      : `Saved — automatic: ${r.max} decoders at once for this hardware.`);
    } catch (e) { msg('admDecMsg', (e as Error).message); }
  });

  // ── ★★ THE NOTICE TO LISTENERS ────────────────────────────────────────────────────────────
  const postNotice = async (text: string, mins: number) => {
    try {
      await post('notice', { text, minutes: mins });
      // ★ Re-read rather than assume: the server decides what is actually showing (it may have
      //   trimmed the text), and an admin page that displays what it SENT rather than what is
      //   live is the same fault as the governor and the mDNS name.
      await refreshNotice();
      msg('noticeMsg', text ? 'Notice posted.' : 'Notice cleared.');
    } catch (e) { msg('noticeMsg', (e as Error).message); }
  };
  $('noticePost')?.addEventListener('click', () => {
    const t = ($('noticeText') as HTMLInputElement | null)?.value.trim() ?? '';
    if (!t) { msg('noticeMsg', 'Type the message first.'); return; }
    const m = Number(($('noticeMins') as HTMLSelectElement | null)?.value ?? '30') || 0;
    void postNotice(t, m);
  });
  $('noticeClear')?.addEventListener('click', () => {
    const el = $('noticeText') as HTMLInputElement | null;
    if (el) el.value = '';
    void postNotice('', 0);
  });

  // ── The learned/cached data, and how to make the receiver forget it ────────────────────────
  const clear = async (kind: 'learned' | 'manual' | 'logos', confirmText: string) => {
    if (!window.confirm(confirmText)) return;
    try {
      await post(`clear?what=${kind}`, {});
      msg('learnedMsg', kind === 'logos' ? 'Logo cache cleared — the next lookup starts fresh.'
                  : kind === 'manual' ? 'Manual bookmarks cleared.'
                  : 'Learned stations cleared (RDS, DAB and scanned).');
    } catch (e) { msg('learnedMsg', (e as Error).message); }
  };
  $('actClearLearned')?.addEventListener('click', () => void clear('learned',
    'Clear every station this receiver has learned \u2014 from RDS, from DAB, and found by a DAB band scan?\n\n'
    + 'Bookmarks you typed or imported are kept.'));
  $('actClearLogos')?.addEventListener('click', () => void clear('logos',
    'Clear the station logo cache?\n\n'
    + 'The next listener on each station looks its artwork up again. Use this when a station is '
    + 'showing the wrong badge.'));
  $('actClearManual')?.addEventListener('click', () => void clear('manual',
    'Clear the bookmarks you typed or imported?\n\n'
    + 'Stations learned from RDS are kept. This cannot be undone.'));

  $('actUpdateCheck')?.addEventListener('click', () => act('update-check', undefined, 'actUpdateCheck'));
  // ★★★ DOWNLOAD DIAGNOSTICS (2026-10-20): ask the root helper to build the file (the maintenance action, its output
  //     shown in #actLog like any other), wait for it to finish, then fetch it as a DOWNLOAD — a plain GET answered
  //     with Content-Disposition: attachment, so every browser (iOS Safari too) saves it rather than leaving the page.
  $('actDiag')?.addEventListener('click', async () => {
    if (actBusy) return;
    holdButtons('actDiag', 'diagnostics');   // ★ b101: the same helper — hold the others, and say PREPARING…
    msg('actMsg', '');
    // ★★ A PROGRESS BAR (Stuart, 2026-11-05: on Saber's box "it looked like the button wasnt working … then the
    //    download link came up"). It moves from the first second — "waiting for the helper" until the root helper
    //    picks the request up — then follows the helper's "diagnostics: NN% — what" lines, with the seconds so far.
    const prog = $('actDiagProg'), fill = $('actDiagFill') as HTMLElement, what = $('actDiagWhat');
    const t0 = Date.now();
    const show = (pct: number, text: string) => {
      prog.hidden = false;
      fill.style.width = `${Math.max(2, Math.min(100, pct))}%`;
      what.textContent = `${text} \u00b7 ${Math.round((Date.now() - t0) / 1000)} s`;
    };
    show(1, 'Asking the server to build the diagnostics file');
    try {
      let before = '';
      try { before = String((await get('maintenance-log')).text ?? ''); } catch { /* none */ }
      await post('action', { action: 'diagnostics' });
      let done = false, pct = 1, label = 'Waiting for the server\u2019s maintenance helper to start';
      for (let i = 0; i < 120 && !done; i++) {
        show(pct, label);
        await new Promise((r) => setTimeout(r, 1000));
        let j: any;
        try { j = await get('maintenance-log'); } catch { continue; }
        const text = String(j.text ?? '');
        if (text && text !== before) {
          const p = diagProgress(text);
          if (p) { pct = Math.max(pct, p.pct); label = p.what; }
          else if (pct < 2) { pct = 2; label = 'Building the diagnostics file'; }
        }
        if (!j.running && text && text !== before) done = true;
      }
      if (!done) { prog.hidden = true; msg('actMsg', 'The diagnostics file was not ready in time. Is vibeserver-maintenance.path enabled?'); return; }
      show(100, 'Ready \u2014 your browser is saving it');
      const a = document.createElement('a');
      a.href = `${base()}/vibeserver/admin/diagnostics?${await q()}`;
      a.download = '';
      document.body.appendChild(a); a.click(); a.remove();
      msg('actMsg', 'Diagnostics saved by your browser — send the file to whoever is helping you.');
      window.setTimeout(() => { prog.hidden = true; }, 4000);
    } catch (e) {
      prog.hidden = true;
      msg('actMsg', (e as Error).message);
    } finally { jobDone(); }
  });
  // ★★ UPDATE VIBESERVER — or, with beta updates off on a beta, BACK TO STABLE (update-stable, the one downgrade).
  /* ★★★ b101 A MANUAL UPDATE NEVER WAITS FOR THE HEAT — it warns. Scheduled updates are held while the owner's heat rule
   *  is tripped (main.cpp); a person pressing the button has decided, so they are told and it goes ahead. */
  const heatNote = (): string => {
    const t = lastThermal;
    if (t?.rule?.shedding) return `\n\n\u26a0 This server is warm \u2014 at or above the ${t.rule.atC}\u00b0C set in Setup \u203a CPU. `
      + 'An update adds load; scheduled updates are waiting for it to cool. This one will run now if you go ahead.';
    if (t?.warn) return `\n\n\u26a0 ${t.warn}. An update adds load; it will run now if you go ahead.`;
    return '';
  };
  $('actUpdate')?.addEventListener('click', () => {
    const b = updateButton(lastOffered.includes('update-stable') ? lastUpdates : null);
    void act(b.action, b.confirm ? b.confirm + heatNote() : heatNote().trim() || undefined, 'actUpdate');
  });
  $('actUpdateAll')?.addEventListener('click', () => act('update-all',
    'Upgrade EVERY package on this machine?\n\n'
    + 'This is a full system upgrade, running unattended. It keeps security fixes current, but an '
    + 'OS upgrade can occasionally need attention and nobody will be watching.' + heatNote(), 'actUpdateAll'));
  $('actRestart')?.addEventListener('click', () => act('restart', 'Restart VibeServer?', 'actRestart'));
  $('mapglDetailBtn')?.addEventListener('click', () => void mapglDetailClick(msg));
  $('adsbDataCheck')?.addEventListener('click', () => void adsbDataAction('adsb-data-check', 'Checking for aircraft-data updates — this line says when it is done.', msg));
  $('adsbDataUpd')?.addEventListener('change', (e) => {
    const on = (e.target as HTMLInputElement).checked;
    void adsbDataAction(on ? 'adsb-updates-on' : 'adsb-updates-off', on ? 'Weekly aircraft-data updates on.' : 'Weekly aircraft-data updates off — the data you have stays.', msg);
  });
  $('adsbImgGo')?.addEventListener('click', () => void adsbImgUpload(msg));
  $('adsbLogoRm')?.addEventListener('click', () => { if (window.confirm('Remove every operator logo from this server?')) void adsbDataAction('adsb-logos-remove', 'Logos removed.', msg); });
  $('adsbSilRm')?.addEventListener('click', () => { if (window.confirm('Remove every silhouette from this server?')) void adsbDataAction('adsb-silhouettes-remove', 'Silhouettes removed.', msg); });
  $('actReboot')?.addEventListener('click', () => act('reboot', 'Reboot the whole machine?', 'actReboot'));
}
