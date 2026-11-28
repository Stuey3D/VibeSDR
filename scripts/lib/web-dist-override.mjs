/* web-dist-override.mjs — ★ b98 VIBE_WEB_DIST: a web e2e drives a FRESH `node scripts/build-web.mjs` output (web/dist) against
 * an already-built vibeserver, instead of the page compiled into that binary. A client fix is checked before a server build
 * carries it; the socket, the data and everything else stay the real server's. Unset: nothing changes.
 *
 *   import { distEdgeFlags, distOverride } from './lib/web-dist-override.mjs';
 *   spawn(EDGE, [...flags, ...distEdgeFlags(), 'about:blank'])
 *   await distOverride(send, wsC, port);   // after Page.enable, BEFORE Page.navigate
 *
 * ★ The dist must come from a tree whose server protocol matches the binary's (build-web in the binary's own branch with
 *   the client change applied); the page and its /vs/ scripts are served from it, nothing else.
 */
import fs from 'node:fs';
import path from 'node:path';

const DIST = process.env.VIBE_WEB_DIST || '';

/** A page fulfilled by the driver has no address space of its own: its socket to 127.0.0.1 is then refused by Local Network
 *  Access (ERR_BLOCKED_BY_LOCAL_NETWORK_ACCESS_CHECKS) — the check off, for an override run only. */
export function distEdgeFlags() {
  return DIST ? ['--disable-features=LocalNetworkAccessChecks,LocalNetworkAccessChecksWebSockets'] : [];
}

/** Serve `/` and `/vs/*` from VIBE_WEB_DIST (only those: a WebSocket's handshake paused here never upgrades). */
export async function distOverride(send, wsC, port) {
  if (!DIST) return false;
  await send('Fetch.enable', { patterns: [{ urlPattern: `http://127.0.0.1:${port}/`, resourceType: 'Document', requestStage: 'Request' },
    { urlPattern: `http://127.0.0.1:${port}/vs/*`, requestStage: 'Request' }] });
  let n = 0;
  wsC.addEventListener('message', (e) => {
    const m = JSON.parse(e.data); if (m.method !== 'Fetch.requestPaused') return;
    const u = new URL(m.params.request.url);
    const f = u.pathname === '/' ? path.join(DIST, 'vibesdr.html') : u.pathname.startsWith('/vs/') ? path.join(DIST, u.pathname) : '';
    const id = 9_000_000 + (++n);
    if (f && fs.existsSync(f)) {
      wsC.send(JSON.stringify({ id, method: 'Fetch.fulfillRequest', params: { requestId: m.params.requestId, responseCode: 200,
        responseHeaders: [{ name: 'content-type', value: f.endsWith('.html') ? 'text/html; charset=utf-8' : f.endsWith('.css') ? 'text/css' : 'text/javascript' },
          { name: 'cache-control', value: 'no-store' }], body: fs.readFileSync(f).toString('base64') } }));
    } else wsC.send(JSON.stringify({ id, method: 'Fetch.continueRequest', params: { requestId: m.params.requestId } }));
  });
  console.log(`   (the page from ${DIST}, not the binary's own)`);
  return true;
}
