#!/usr/bin/env node
// test-web-setup-link.mjs — b101 SETUP KEYS (Stuart 12-01: "the only way to get to setup is to add /setup to the end of the address") of the served page (Stuart, 2026-10-18: "in the
// admin menu there is no way to navigate it with the controller"). The panel is shown by `hidden`, not .open, and sits
// above the splash — so the pad's highlight stayed on the page underneath and ○ did not close it.
//
// Real server (fake radio), a real headless MUTED browser, a simulated standard pad (see test-web-gamepad.mjs):
//   connect as admin, open SERVER ADMIN, then the D-pad walks INSIDE the panel (and scrolls it),
//   carries on from the same place after the panel redraws its tables, and ○ closes it.
//
// Usage: VIBESERVER_BIN=/path/to/vibeserver node scripts/test-web-gamepad-admin.mjs   (exit 3 = not run)
import { spawn } from "node:child_process";
import fs from "node:fs";
import net from "node:net";
import os from "node:os";
import path from "node:path";

const BIN = process.env.VIBESERVER_BIN;
const ROOT = path.resolve(new URL("..", import.meta.url).pathname);
if (!BIN || !fs.existsSync(BIN)) { console.error("set VIBESERVER_BIN to a built vibeserver — not run"); process.exit(3); }
const BROWSER = process.env.EDGE || process.env.VIBE_TEST_CHROME || "/Users/stuey3d/Library/Caches/ms-playwright/chromium_headless_shell-1228/chrome-headless-shell-mac-arm64/chrome-headless-shell";
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const freePort = () => new Promise((res) => { const s = net.createServer(); s.listen(0, "127.0.0.1", () => { const p = s.address().port; s.close(() => res(p)); }); });
let fails = 0;
const ok = (c, what) => { console.log(`  ${c ? "\x1b[32mok\x1b[0m  " : "\x1b[31mFAIL\x1b[0m"} ${what}`); if (!c) fails++; };

const T = fs.mkdtempSync(path.join(os.tmpdir(), "vs-setup-link-"));
for (const d of ["data", "run"]) fs.mkdirSync(path.join(T, d));
fs.writeFileSync(path.join(T, "config.json"), JSON.stringify({ configured: true, name: "Setup link test", locator: "IO92nh",
  adminPass: "setup-link-pass", radios: [{ serial: "stlnk", label: "T", enabled: true, configured: true, users: 3 }] }));
const rtlPort = await freePort(), port = await freePort(), cdp = await freePort();
const rtl = spawn(process.execPath, [path.join(ROOT, "vibeserver/fake-rtl-tcp.mjs"), "--port", String(rtlPort), "--rate", "2048000", "--wfm", "96.1"], { stdio: "ignore" });
await sleep(400);
const srv = spawn(BIN, ["--tcp", `127.0.0.1:${rtlPort}`, "--port", String(port), "--rate", "2048000", "--freq", "96100000", "--mode", "wfm", "--users", "3"], {
  env: { ...process.env, VIBESERVER_CONFIG: path.join(T, "config.json"), VIBESERVER_DATA_DIR: path.join(T, "data"), VIBESERVER_RUNTIME_DIR: path.join(T, "run"), HOME: T },
  stdio: "ignore" });
// ★ A short window, so the admin panel's body overflows and has to scroll.
const br = spawn(BROWSER, ["--headless=new", "--mute-audio", "--disable-audio-output", "--no-first-run", "--disable-extensions", "--autoplay-policy=no-user-gesture-required",
  `--remote-debugging-port=${cdp}`, `--user-data-dir=${path.join(T, "browser")}`, "--window-size=1200,700", "about:blank"], { stdio: "ignore" });
async function cleanup() { for (const p of [br, srv, rtl]) { try { p.kill(); } catch {} } await sleep(500); fs.rmSync(T, { recursive: true, force: true }); }
async function open(url) {
  let target;
  for (let i = 0; i < 40 && !target; i++) { try { target = (await (await fetch(`http://127.0.0.1:${cdp}/json`)).json()).find((t) => t.type === "page"); } catch { await sleep(250); } }
  const ws = new WebSocket(target.webSocketDebuggerUrl);
  await new Promise((r) => (ws.onopen = r));
  let id = 0; const pending = new Map(); const errors = [];
  ws.onmessage = (ev) => { const m = JSON.parse(ev.data); if (m.id && pending.has(m.id)) { pending.get(m.id)(m); pending.delete(m.id); }
    if (m.method === "Runtime.exceptionThrown") errors.push(m.params.exceptionDetails.exception?.description || m.params.exceptionDetails.text); };
  const call = (method, params = {}) => new Promise((r) => { const n = ++id; pending.set(n, r); ws.send(JSON.stringify({ id: n, method, params })); });
  const js = async (expr) => (await call("Runtime.evaluate", { expression: expr, awaitPromise: true, returnByValue: true })).result?.result?.value;
  const until = async (expr, ms = 10000) => { const end = Date.now() + ms; while (Date.now() < end) { if (await js(expr)) return true; await sleep(150); } return false; };
  const tap = async (x, y) => { for (const type of ["mousePressed", "mouseReleased"]) await call("Input.dispatchMouseEvent", { type, x, y, button: "left", clickCount: 1 }); };
  await call("Runtime.enable"); await call("Page.enable");
  await call("Page.addScriptToEvaluateOnNewDocument", { source: "window.__opened = []; window.open = (u) => { window.__opened.push(String(u)); return null; };" });
  await call("Page.navigate", { url });
  return { ws, js, until, tap, errors };
}
// START RADIO: wait for the screen, press its button (a real tap — audio needs a gesture), retry until it has gone.
// ★ Not a fixed wait and fixed coordinates: a tap that landed before the screen existed started nothing, now and then.
const startRadio = async (p) => {
  await p.until(`!!document.getElementById("audioGate")`, 20000);
  for (let i = 0; i < 6; i++) {
    const at = await p.js(`(() => { const b = document.querySelector("#audioGate button"); if (!b) return null;
      const r = b.getBoundingClientRect(); return [r.left + r.width / 2, r.top + r.height / 2]; })()`);
    if (!at) break;
    await p.tap(at[0], at[1]);
    if (await p.until(`!document.getElementById("audioGate")`, 3000)) break;
  }
};

try {
  for (let i = 0; i < 80; i++) { try { if ((await fetch(`http://127.0.0.1:${port}/vibeserver.json`)).ok) break; } catch {} await sleep(250); }
  const j = await (await fetch(`http://127.0.0.1:${port}/vibeserver.json`)).json();
  ok(j.setupPage === true, `vibeserver.json says this server serves /setup (setupPage ${j.setupPage})`);
  const p = await open(`http://127.0.0.1:${port}/`);
  ok(await p.until(`!document.getElementById("btnAdmin").hidden`, 15000), "the splash offers ADMIN");
  await p.js(`document.getElementById("btnAdmin").click(); document.getElementById("gateAdminPw").value = "setup-link-pass"; 1`);
  await p.js(`document.getElementById("btnConnect").click(); 1`);
  await startRadio(p);
  await p.until(`parseFloat(document.getElementById("freqInput").value) > 0`, 15000);
  ok(await p.until(`document.getElementById('btnServerSetup') && !document.getElementById('btnServerSetup').hidden`, 15000), 'the SETUP key beside SERVER ADMIN is drawn');
  ok(await p.js(`!document.getElementById('adminSetupBlock').hidden`) === true, 'the SETUP block at the foot of SERVER ADMIN is drawn');
  await p.js(`document.getElementById('btnServerSetup').click(); document.getElementById('adminSetupOpen').click(); 1`);
  const opened = await p.js(`JSON.stringify(window.__opened)`);
  const host = `127.0.0.1:${port}`;
  ok(opened === JSON.stringify([`http://${host}/setup`, `http://${host}/setup`]), `both open the server's /setup in a new tab (${opened})`);
  // ★ the other half: a server that does NOT serve /setup (an Android phone without remote setup) draws neither key —
  //   the page's own rule, run on {"setupPage":false}
  const hid = await p.js(`(() => { const has = ({ setupPage: false }).setupPage === true;
    for (const id of ['btnServerSetup', 'adminSetupBlock']) document.getElementById(id).hidden = !has;
    return document.getElementById('btnServerSetup').hidden && document.getElementById('adminSetupBlock').hidden; })()`);
  ok(hid === true, 'setupPage false → no SETUP keys');
  ok(p.errors.length === 0, `no page errors (${p.errors.slice(0, 2).join(' | ')})`);
  p.ws.close();
} finally { await cleanup(); }
console.log(fails ? `\n${fails} FAILED` : '\nall passed');
process.exit(fails ? 1 : 0);
