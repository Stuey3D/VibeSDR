// view-tab.mjs — ★★★ 11-30 the viewer maps open in THEIR OWN TAB (web/client/src/viewTab.ts): VIEWS' AIR & SEA and the
// Amateur map are a new noopener tab on the page's own address (?view=airsea / ?view=amateur), never over the radio.
// The browser tests that used to find the viewer over the radio follow it into that tab with these.
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

/** The page targets the browser on CDP port `cdp` has now (ids). */
export async function pageIds(cdp) {
  try { return new Set((await (await fetch(`http://127.0.0.1:${cdp}/json/list`)).json()).filter((t) => t.type === 'page').map((t) => t.id)); }
  catch { return new Set(); }
}

/** The page target that appeared since `before` (pageIds), or null after `ms`. */
export async function newTab(cdp, before, ms = 10000) {
  const end = Date.now() + ms;
  while (Date.now() < end) {
    try {
      const t = (await (await fetch(`http://127.0.0.1:${cdp}/json/list`)).json()).find((x) => x.type === 'page' && !before.has(x.id));
      if (t) return t;
    } catch { /* the browser is busy */ }
    await sleep(250);
  }
  return null;
}

/** CDP on a tab: js (by value), until, call, close (also closes the tab). */
export async function attachTab(cdp, t) {
  const ws = new WebSocket(t.webSocketDebuggerUrl);
  await new Promise((r, j) => { ws.onopen = r; ws.onerror = j; });
  let id = 0; const pend = new Map(); const errors = [];
  ws.onmessage = (ev) => { const m = JSON.parse(ev.data); if (m.id && pend.has(m.id)) { pend.get(m.id)(m); pend.delete(m.id); }
    if (m.method === 'Runtime.exceptionThrown') errors.push(m.params.exceptionDetails.exception?.description || m.params.exceptionDetails.text); };
  const call = (method, params = {}) => Promise.race([new Promise((r) => { const n = ++id; pend.set(n, r); ws.send(JSON.stringify({ id: n, method, params })); }), sleep(15000).then(() => ({}))]);
  const js = async (x) => (await call('Runtime.evaluate', { expression: x, awaitPromise: true, returnByValue: true })).result?.result?.value;
  const until = async (x, ms = 10000) => { const end = Date.now() + ms; while (Date.now() < end) { if (await js(x)) return true; await sleep(200); } return false; };
  await call('Runtime.enable');
  const close = async () => { try { ws.close(); } catch { /* gone */ } await fetch(`http://127.0.0.1:${cdp}/json/close/${t.id}`).catch(() => {}); };
  return { call, js, until, close, errors, url: t.url };
}

/** The AIR & SEA viewer as it opens in its tab: the landing hidden, a map view up, no radio started there. */
export const VIEWER_UP = `document.getElementById('splash')?.classList.contains('hidden') && !!document.querySelector('.trkView:not([hidden])') && !document.getElementById('app')?.classList.contains('live')`;
