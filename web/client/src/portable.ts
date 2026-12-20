/**
 * ★★★ PORTABLE VIEW SETTINGS AND BOOKMARKS across every *.vibeserver.vibesdr.net server (Stuart, 2026-09-19:
 *     "every new server that comes online I have to set Sonar Green 40% spectrum 5 brightness 5 sharpness
 *     ... colour to orange").
 *
 * THREE LAYERS, highest first:
 *   1. OVERRIDE — this server's own storage (LS_PREFS in main.ts). A server's vanity address never changes,
 *      so its origin's storage is a stable per-server place, and display tweaks already save there.
 *   2. MASTER  — one store in the DIRECTORY's origin (vibeserver.vibesdr.net), reached through a hidden
 *      iframe (/store.html) by postMessage. A page cannot read another origin's storage directly; every
 *      *.vibeserver.vibesdr.net address is one SITE, so Chromium and Firefox keep that one store shared
 *      between them. ★★ SAFARI DOES NOT: it keys the frame's localStorage by the page around it, so the
 *      store also keeps a COOKIE, which WebKit does share between same-site pages (store.html has the
 *      measurement, 2026-09-28). "Save view settings for all" writes it.
 *   3. The built-in defaults.
 *
 * ★ Nothing here leaves the browser: no cookie, nothing sent with a request, nothing stored by us. Only VIEW
 *   settings travel — never gain, hardware, where you were tuned, or any credential.
 * ★★ RESET IN THE MENU (Stuart, 2026-11-12: "clear defaults + this server") — clearViewForAll(): the store drops its
 *    VIEW (op 'clearView') and stamps clearedAt; bookmarks and both epochs are left alone, so every other server keeps
 *    what was set on it individually. clearedAt is what tells a server's own copy of the old master (MASTER_COPY_KEY)
 *    that the empty store is the listener's wish, not lost storage. The caller resets THIS server's menu.
 * ★ RESET lives on the directory page too. It clears MASTER and stamps a reset time; a server page that loads
 *   with overrides older than that stamp drops them, so a reset reaches every server, not just the master.
 * ★★ "SAVE FOR ALL" STAMPS ITS OWN TIME (viewAt) FOR THE SAME REASON. Writing MASTER is not enough on its
 *    own: layer 1 beats layer 2, and any server the listener has already tweaked is holding a layer-1
 *    override that would win forever. The stamp is what makes those servers let go of theirs.
 * ★ Only on *.vibeserver.vibesdr.net. A LAN, port-forwarded or raw tunnel address behaves exactly as before.
 */

/** The settings that travel — every LISTENER setting in the menu (Stuart, 2026-11-12: the save button sits "at the
 *  bottom of the collapsed menus just above the about so that all settings are saved and transferred"): DISPLAY
 *  (colour map, waterfall, spectrum, VFO), CONTROLS (colours and transparency, the mouse, the game controller), plus a
 *  few personal ones from elsewhere that have always travelled (freqUnit, volume). Hardware, the antenna, the owner's
 *  settings, tuning, squelch, DAB block and the like stay with the radio — they belong to the server, not to you.
 *  ★★ directory/public/store.html KEEPS ITS OWN COPY of this list and drops any other key a page
 *     writes (security audit, 2026-10-03) — add a key here, add it there, or it will not travel.
 *  ★ scripts/test-web-menu-cats.mjs walks the menu's listener rows and fails if one has a pref missing from here. */
export const VIEW_KEYS = [
  'palette', 'autoContrast', 'minDb', 'maxDb', 'wfBrightness', 'wfContrast', 'wfSharpness', 'wfCoarse',
  'wfSpeed', 'wfScroll', 'smoothingFrames', 'spatialSmooth', 'peakHold', 'specFloor', 'specPeakScale',
  'specAlpha', 'specRatio', 'specShow', 'vfoColor', 'vfoIntensity', 'vfoFrost', 'freqUnit', 'volume',
  'tefDialColor', 'tefStnColor', 'tefDxColor', 'tefPsColor', 'tefRtColor', 'tefNpColor', 'tefBarColor', 'tefBarMode',   // ★★ a TEF6686's dial colours, beside the needle's (tefUi)
  // ★ The CONTROLS colours and transparency (controlColours.ts CTL_KEYS) — Stuart: "saved in the same way
  //   as the display settings so it can travel between servers".
  'ctlBg', 'ctlBtn', 'ctlFont', 'ctlSolid',
  // ★★ 2026-11-12, when SAVE FOR ALL moved under the categories to carry the whole menu: the rest of DISPLAY (speed up
  //    while tuning, DATA, signal labels) and of CONTROLS (mouse wheel, frequency at pointer, tuck away tune and zoom).
  'wfBoost', 'wfData', 'knownLabels', 'voiceLabels', 'wheelAction', 'ptrFreq', 'padTuck',
  // ★★ 12-02 the marker that says wfBrightness is in the new reading (src/utils/wfBright.ts) — travels WITH it
  'wfBrightV',
] as const;

import { PERSONAL_LS_KEYS } from '../../../src/utils/settingsKeys.ts';   // ★★ b100 page diet: not the whole settings file

const DIRECTORY = 'https://vibeserver.vibesdr.net';
const EPOCH_KEY = 'vsPortableEpoch';          // this origin's copy of the last reset it has honoured
/* ★★★ THE VIEW EPOCH IS ITS OWN, AND MUST STAY THAT WAY. "Save view settings for all" has to reach
 *     servers this browser is not currently on, and the only way it can is by making them drop their
 *     own overrides next time they load — the same trick RESET uses. It cannot BORROW resetAt to do
 *     it: search.ts clears the listener's BOOKMARKS when resetAt advances, so a colour change would
 *     have silently binned their bookmarks on every other server. Two readers, two epochs. */
const VIEW_EPOCH_KEY = 'vsPortableViewEpoch';
/* ★★★ THIS SERVER'S COPY OF THE LAST MASTER IT SAW — AND WITHOUT IT "SAVE FOR ALL" MADE THINGS WORSE.
 *     Stuart, 2026-09-27, on the Pi 500 that had carried his view since day one, loading at the
 *     defaults: "I got that save view for all vibeservers setting to reduce the amount of times I had
 *     to set up the view to my liking, no INCREASE it!"
 *     Save-for-all DELETES the server's own overrides so that it follows master — which left every
 *     server holding NOTHING of its own, and reading its whole view from a hidden iframe on another
 *     origin at every load, with 2 s for the frame and 1.5 s for the answer. Any load where that did
 *     not come back in time (a cold tunnel, a slow directory) — or where the directory's storage had
 *     been cleared — fell straight through to the BUILT-IN DEFAULTS, silently. One round-trip stood
 *     between the listener and their view, and it was allowed to fail to "factory".
 *     ★ So each origin keeps the last master view it was given, and uses it whenever the store does
 *       not answer, or answers EMPTY without a reset having been done. A deliberate RESET (resetAt
 *       moved on) still clears it — that is the one time empty is the answer. */
const MASTER_COPY_KEY = 'vsPortableMasterCopy';
interface MasterCopy { view: Record<string, unknown>; resetAt: number; viewAt: number }
function readCopy(): MasterCopy | null {
  try {
    const c = JSON.parse(localStorage.getItem(MASTER_COPY_KEY) || 'null');
    return c && c.view && typeof c.view === 'object' && Object.keys(c.view).length ? c : null;
  } catch { return null; }
}
function writeCopy(c: MasterCopy | null) {
  try {
    if (c && Object.keys(c.view).length) localStorage.setItem(MASTER_COPY_KEY, JSON.stringify(c));
    else localStorage.removeItem(MASTER_COPY_KEY);
  } catch { /* private mode */ }
}

export interface Portable { view: Record<string, unknown>; bookmarks: unknown[] | null; resetAt: number; viewAt: number;
                           clearedAt: number;
                           /** ★★ b100 the controller mappings (engine.ts saveStoreText) and PERSONAL_LS_KEYS, saved with the view */
                           controllers: string | null; ls: Record<string, string> }
let master: Portable = { view: {}, bookmarks: null, resetAt: 0, viewAt: 0, clearedAt: 0, controllers: null, ls: {} };
/* ★★ b100 THE CONTROLLER MAPPINGS FOLLOW SAVE FOR ALL (Stuart 11-29: "if sloper saves his settings on his vibeserver they
 *  should port across to every vibesdr.net server" · "all mapped midi controls need to transfer too"). They live in their
 *  own localStorage key (controllers.ts STORE_KEY), not the prefs, so the prefs' layering cannot carry them. The rule is
 *  the view's: a SAVE FOR ALL done since this server last looked (viewPending) replaces this server's own; a server with
 *  none of its own takes the saved ones. Adopted here, as the store answers — controllers.ts reloads its engine when
 *  told (portableCtlAdopted). The two personal settings (settingsFile.ts PERSONAL_LS_KEYS) go the same way. */
const CTL_KEY = 'vibe.controllers';
let ctlAdopted = false;
function adoptExtras() {
  const take = (k: string, v: string) => {
    let here: string | null = null;
    try { here = localStorage.getItem(k); } catch { return false; }
    if (here === v || (here && !viewPending)) return false;
    try { localStorage.setItem(k, v); return true; } catch { return false; }
  };
  if (master.controllers) ctlAdopted = take(CTL_KEY, master.controllers);
  for (const k of PERSONAL_LS_KEYS) { const v = master.ls[k]; if (typeof v === 'string') take(k, v); }
}
/** True once, when the store's mappings were written into this server's storage at load — reload the engine then. */
export function portableCtlAdopted(): boolean { const a = ctlAdopted; ctlAdopted = false; return a; }
/** ★ Decided ONCE, when the store loads, before anything can write the epoch: was the directory reset since
 *  this origin last looked? Settings (honourReset) and bookmarks (search.ts) both act on this one answer —
 *  deciding it twice raced, and the second reader saw the epoch the first had already written. */
let resetPending = false;
/** ★ Decided once alongside resetPending: has "save for all" run somewhere since this origin looked?
 *  Drops this server's VIEW overrides only — bookmarks are not involved. */
let viewPending = false;
let frame: HTMLIFrameElement | null = null;
/** Resolves when the store frame has loaded (set by startFrame: portableReady, or portableStoreFrame in a view tab). */
let frameLoaded: Promise<void> | null = null;
let ready: Promise<boolean> | null = null;
let seq = 0;
const waiting = new Map<number, (v: any) => void>();

export function onVibeDomain(): boolean {
  const h = location.hostname;
  return h.endsWith('.vibeserver.vibesdr.net') && location.protocol === 'https:';
}

function ask(msg: Record<string, unknown>, timeoutMs = 1500, transfer: Transferable[] = []): Promise<any> {
  return new Promise((resolve) => {
    if (!frame?.contentWindow) return resolve(null);
    const id = ++seq;
    const t = setTimeout(() => { waiting.delete(id); resolve(null); }, timeoutMs);
    waiting.set(id, (v) => { clearTimeout(t); resolve(v); });
    // ★ targetOrigin is the DIRECTORY, always: if the frame is anything else, the message is dropped.
    frame.contentWindow.postMessage({ ...msg, id }, DIRECTORY, transfer);
  });
}

/** One request to the store frame, answered within `timeoutMs` in TOTAL (frame load included) or
 *  null. For the shared chunk cache (chunkCache.ts): a store that is not up yet is a miss, never a
 *  wait — so it does not create the frame, only uses the one portableReady() made at start-up. */
export async function storeRequest(msg: Record<string, unknown>, timeoutMs: number,
                                   transfer: Transferable[] = []): Promise<any> {
  if (!onVibeDomain() || !frameLoaded) return null;
  const t0 = performance.now();
  const up = await Promise.race([frameLoaded.then(() => true), new Promise<boolean>((r) => setTimeout(() => r(false), timeoutMs))]);
  if (!up) return null;
  return ask(msg, Math.max(1, timeoutMs - (performance.now() - t0)), transfer);
}

/** The store frame and its answer channel, made once — by portableReady (a radio page) or portableStoreFrame (a view
 *  tab), whichever comes first; the other reuses it. */
function startFrame(): Promise<void> {
  if (frameLoaded) return frameLoaded;
  window.addEventListener('message', (e) => {
    if (e.origin !== DIRECTORY || !e.data || typeof e.data.id !== 'number') return;
    const cb = waiting.get(e.data.id); if (cb) { waiting.delete(e.data.id); cb(e.data); }
  });
  frame = document.createElement('iframe');
  frame.src = `${DIRECTORY}/store`;   // ★ the assets binding serves store.html here (a .html path 307s to it)
  frame.style.display = 'none';
  frame.setAttribute('aria-hidden', 'true');
  frameLoaded = new Promise<void>((r) => { frame!.onload = () => r(); });
  document.body.appendChild(frame);
  return frameLoaded;
}

/** ★★ 12-15 THE VIEW TABS (?view=amateur | airsea) GET THE SHARED CHUNK CACHE TOO — the frame, and NOTHING ELSE of
 *  portable settings. Since the maps moved into their own tab (11-30/12-02) the map's ~100 KB renderer was loaded in a page
 *  that never made the store frame, so storeRequest() answered null and every server's map tab fetched it afresh
 *  (test-web-chunk-cache). A view tab owns no settings, so it must not run portableReady: that reads the master view and
 *  MOVES THIS ORIGIN'S EPOCHS (vsPortableEpoch / vsPortableViewEpoch) and adopts the controller mappings — done here, a map
 *  tab would consume a "save for all" / RESET on the radio page's behalf and the radio page's next load would keep its
 *  stale overrides. The chunk ops (chunkGet / chunkPut) are store.html's own handler; no settings op is ever sent. */
export function portableStoreFrame(): void {
  if (onVibeDomain() && typeof document !== 'undefined' && document.body) void startFrame();
}

/** Load MASTER once. Resolves false (and changes nothing) off the VibeSDR domain, or if the store does not
 *  answer in time — a blocked or slow store must never hold up the radio. */
export function portableReady(): Promise<boolean> {
  if (ready) return ready;
  ready = (async () => {
    if (!onVibeDomain()) return false;
    /* ★ Until (and unless) the store answers, this origin's copy IS master. Set first, so a store that
     *  never answers leaves the page on the listener's view, not on the defaults. No epochs move: a
     *  copy is only what we already knew, so it must never drop anything. */
    const copy = readCopy();
    if (copy) master = { view: copy.view, bookmarks: null, resetAt: copy.resetAt, viewAt: copy.viewAt, clearedAt: 0, controllers: null, ls: {} };
    await Promise.race([startFrame(), new Promise((r) => setTimeout(r, 2000))]);
    const got = await ask({ op: 'get' });
    if (!got || !got.data) {
      if (copy) console.warn('portable settings: store did not answer; using this server\'s copy of the master view');
      return false;
    }
    const fresh: Portable = { view: got.data.view || {}, bookmarks: got.data.bookmarks ?? null,
                              resetAt: Number(got.data.resetAt) || 0, viewAt: Number(got.data.viewAt) || 0,
                              clearedAt: Number(got.data.clearedAt) || 0,
                              controllers: typeof got.data.controllers === 'string' ? got.data.controllers : null,
                              ls: got.data.ls && typeof got.data.ls === 'object' ? got.data.ls : {} };
    const storeEmpty = !Object.keys(fresh.view).length;
    // ★ Emptied ON PURPOSE since this copy was taken: the menu's RESET (clearedAt) or the directory's (resetAt).
    const clearedSince = fresh.resetAt > (copy?.resetAt ?? 0) || fresh.clearedAt > (copy?.viewAt ?? 0);
    if (storeEmpty && copy && !clearedSince) {
      /* ★★ THE STORE LOST ITS VIEW WITHOUT A RESET — browser storage cleared, a new profile. That is
       *  not the listener asking for defaults; keep their view. (Not written back: this page does not
       *  get to stamp viewAt on every other server's behalf.) */
      console.warn('portable settings: store answered empty with no reset; using this server\'s copy');
      fresh.view = copy.view;
      fresh.viewAt = copy.viewAt;
    }
    master = fresh;
    writeCopy(storeEmpty && clearedSince ? null
              : { view: master.view, resetAt: master.resetAt, viewAt: master.viewAt });
    let seen = 0, seenView = 0;
    try { seen = Number(localStorage.getItem(EPOCH_KEY)) || 0; } catch { /* private mode */ }
    try { seenView = Number(localStorage.getItem(VIEW_EPOCH_KEY)) || 0; } catch { /* private mode */ }
    resetPending = master.resetAt > seen;
    viewPending  = master.viewAt  > seenView;
    if (resetPending) try { localStorage.setItem(EPOCH_KEY, String(master.resetAt)); } catch { /* private mode */ }
    if (viewPending)  try { localStorage.setItem(VIEW_EPOCH_KEY, String(master.viewAt)); } catch { /* private mode */ }
    adoptExtras();   // ★★ b100 the controller mappings and personal settings
    return true;
  })();
  return ready;
}

/** MASTER's view settings, for prefs() to lay under this server's own. */
export function masterView(): Record<string, unknown> { return master.view; }
export function masterBookmarks(): unknown[] | null { return master.bookmarks; }

/** Drop this server's VIEW overrides if either epoch has moved since this origin last looked — a RESET on
 *  the directory page, or a "save for all" done on some other server. Returns true if anything was dropped.
 *  `local` is this origin's prefs object; the caller writes it back. */
export function honourReset(local: Record<string, unknown>): boolean {
  if (!resetPending && !viewPending) return false;
  let dropped = false;
  for (const k of VIEW_KEYS) if (k in local) { delete local[k]; dropped = true; }
  return dropped;
}
/** Whether the directory was reset since this server's page last looked — bookmarks honour it too. */
export function portableWasReset(): boolean { return resetPending; }

/** "Save view settings for all VibeSDR.net servers": the given values become MASTER. */
export async function saveViewForAll(values: Record<string, unknown>, extra?: { controllers: string | null; ls: Record<string, string> }): Promise<boolean> {
  const view: Record<string, unknown> = {};
  for (const k of VIEW_KEYS) if (values[k] !== undefined) view[k] = values[k];
  // ★★ b100 + the controller mappings and personal settings (store.html cleanCtl / cleanLs keep only what is theirs)
  const r = await ask(extra ? { op: 'setView', view, controllers: extra.controllers ?? '', ls: extra.ls } : { op: 'setView', view });
  if (r?.ok) {
    master.view = view;
    if (extra) { master.controllers = extra.controllers; master.ls = extra.ls; }
    writeCopy({ view, resetAt: master.resetAt, viewAt: Date.now() });
    /* ★ This page has just deleted its own overrides, so it is already in step with the master it
     *  wrote; record the stamp it caused so its NEXT load does not treat its own save as news. */
    try { localStorage.setItem(VIEW_EPOCH_KEY, String(Date.now())); } catch { /* private mode */ }
  }
  return !!r?.ok;
}

/** ★★ RESET (the menu's ALL SERVERS block): clear the all-servers defaults in the store. Bookmarks, resetAt and viewAt
 *  are left alone — other servers keep their own settings, and nobody's bookmarks move. This origin's copy of the old
 *  master goes too, or it would stand in for the store the next time the store is slow. True when the store said so. */
export async function clearViewForAll(): Promise<boolean> {
  const r = await ask({ op: 'clearView' });
  if (r?.ok) {
    master.view = {};
    master.ls = {};   // ★★ b100 the store drops them with the view; the controller mappings stay
    master.clearedAt = Date.now();
    writeCopy(null);
  }
  return !!r?.ok;
}

/** Keep the portable bookmark list in step with this page's own. */
export async function saveBookmarks(list: unknown[]): Promise<void> {
  if (!frame) return;
  const r = await ask({ op: 'setBookmarks', bookmarks: list });
  if (r?.ok) master.bookmarks = list;
}
