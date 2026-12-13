#!/usr/bin/env node
// test-web-midi.mjs — ★★★ beta98 CONTROLLERS on the served page, end to end: THIS tree's web/dist in front of the real
// vibeserver and a fake radio, a real headless (MUTED) Edge, a FAKE Web MIDI access object (requestMIDIAccess replaced
// before the page loads) and a fake game controller.
//
//  1  Sloper's "Teensy MIDI" is recognised by its name: CC 35 / 36 tune up / down, CC 25 fine, CC 46 ×10 — no setup.
//  2  An unknown 2-wheel, 3-fader, 8-button controller: "New controller found … SET UP" → move every control → DONE →
//     USE THIS LAYOUT (3 taps): wheel 1 tunes, wheel 2 zooms, fader 1 is the volume (with pick-up), button 1 the mode.
//  3  The plain wizard: MAP A CONTROL → press a button → "Mute: on / off" → DONE, and it mutes (3 taps).
//  4  A fader as a slider through the wizard's type (lowest / highest) → Volume across its recorded range.
//  5  Sloper's pad buttons 9 / 7 learnt as a wheel: they tune up / down, pressed fast they tune faster, and the default
//     pad scheme no longer acts on them.
//  6  The screen: VibeSDR display protocol SysEx out, only when switched ON, only on change.
//  7  Safari (no Web MIDI): no MIDI control is drawn; pads and keys still learn.
//  Screenshots → $SHOTS (default: the system temp dir).
//
// Usage: VIBESERVER_BIN=/path/to/vibeserver node scripts/test-web-midi.mjs   (exit 3 = not run)
import { spawn } from "node:child_process";
import fs from "node:fs";
import http from "node:http";
import net from "node:net";
import os from "node:os";
import path from "node:path";

const BIN = process.env.VIBESERVER_BIN;
const ROOT = path.resolve(new URL("..", import.meta.url).pathname);
const DIST = path.join(ROOT, "web/dist");
const BROWSER = process.env.EDGE || process.env.VIBE_TEST_CHROME || "/Users/stuey3d/Library/Caches/ms-playwright/chromium_headless_shell-1228/chrome-headless-shell-mac-arm64/chrome-headless-shell";
const SHOTS = process.env.SHOTS || os.tmpdir();
if (!BIN || !fs.existsSync(BIN)) { console.error("set VIBESERVER_BIN to a built vibeserver — not run"); process.exit(3); }
if (!fs.existsSync(path.join(DIST, "vibesdr.html"))) { console.log("   not run — build the page first: node scripts/build-web.mjs"); process.exit(3); }
if (!fs.existsSync(BROWSER)) { console.log(`   not run — no browser at ${BROWSER}`); process.exit(3); }
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const freePort = () => new Promise((res) => { const s = net.createServer(); s.listen(0, "127.0.0.1", () => { const p = s.address().port; s.close(() => res(p)); }); });
let fails = 0, taps = 0;
const ok = (c, what) => { console.log(`  ${c ? "\x1b[32mok\x1b[0m  " : "\x1b[31mFAIL\x1b[0m"} ${what}`); if (!c) fails++; };

const T = fs.mkdtempSync(path.join(os.tmpdir(), "vs-midi-"));
for (const d of ["data", "run"]) fs.mkdirSync(path.join(T, d));
fs.writeFileSync(path.join(T, "config.json"), JSON.stringify({ configured: true, name: "MIDI test", locator: "IO92nh",
  adminPass: "midi-admin-pass", radios: [{ serial: "md", label: "T", enabled: true, configured: true, users: 3 }] }));
const rtlPort = await freePort(), port = await freePort(), proxyPort = await freePort(), cdp = await freePort();
const rtl = spawn(process.execPath, [path.join(ROOT, "vibeserver/fake-rtl-tcp.mjs"), "--port", String(rtlPort), "--rate", "2048000", "--wfm", "96.1"], { stdio: "ignore" });
await sleep(400);
const srv = spawn(BIN, ["--tcp", `127.0.0.1:${rtlPort}`, "--port", String(port), "--rate", "2048000", "--freq", "96100000", "--mode", "wfm", "--users", "3"], {
  env: { ...process.env, VIBESERVER_CONFIG: path.join(T, "config.json"), VIBESERVER_DATA_DIR: path.join(T, "data"), VIBESERVER_RUNTIME_DIR: path.join(T, "run"), HOME: T },
  stdio: "ignore" });

// ── the proxy: THIS tree's page and scripts; everything else (APIs, WebSockets) to the server ──
const MIME = { ".js": "text/javascript", ".css": "text/css", ".html": "text/html; charset=utf-8" };
const proxy = http.createServer((req, res) => {
  const u = new URL(req.url, "http://x");
  const isPage = u.pathname === "/" || u.pathname === "/index.html";
  const isScript = u.pathname.startsWith("/vs/") && !u.pathname.includes("..");
  if (isPage || isScript) {
    const f = isPage ? path.join(DIST, "vibesdr.html") : path.join(DIST, u.pathname);
    if (fs.existsSync(f)) { res.writeHead(200, { "content-type": MIME[path.extname(f)] || "application/octet-stream", "cache-control": "no-store" }); res.end(fs.readFileSync(f)); return; }
  }
  const up = http.request({ host: "127.0.0.1", port, path: req.url, method: req.method, headers: { ...req.headers, host: `127.0.0.1:${port}` } }, (r) => { res.writeHead(r.statusCode || 502, r.headers); r.pipe(res); });
  up.on("error", () => { try { res.writeHead(502); res.end(); } catch {} });
  req.pipe(up);
});
proxy.on("upgrade", (req, sock, head) => {
  const up = net.connect(port, "127.0.0.1", () => {
    let h = `${req.method} ${req.url} HTTP/1.1\r\n`;
    for (let i = 0; i < req.rawHeaders.length; i += 2) h += `${req.rawHeaders[i]}: ${req.rawHeaders[i + 1]}\r\n`;
    up.write(h + "\r\n"); if (head && head.length) up.write(head);
    sock.pipe(up); up.pipe(sock);
  });
  up.on("error", () => sock.destroy()); sock.on("error", () => up.destroy());
});
await new Promise((r) => proxy.listen(proxyPort, "127.0.0.1", r));

const br = spawn(BROWSER, ["--headless=new", "--mute-audio", "--disable-audio-output", "--no-first-run", "--disable-extensions", "--autoplay-policy=no-user-gesture-required",
  `--remote-debugging-port=${cdp}`, `--user-data-dir=${path.join(T, "browser")}`, "--window-size=1200,900", "about:blank"], { stdio: "ignore" });

// ★ The fake Web MIDI: ports the test plugs in, messages it sends, everything the page sends back. #nomidi = Safari.
// ★ And a fake pad (Sloper's wheel arrives as pad buttons 7 and 9).
const FAKES = `
  if (location.hash === '#nomidi') { try { delete Navigator.prototype.requestMIDIAccess; } catch {} navigator.requestMIDIAccess = undefined; }
  else {
    window.__midiOut = [];
    const ins = new Map(), outs = new Map();
    const access = { inputs: ins, outputs: outs, sysexEnabled: true, onstatechange: null };
    window.__midiPlug = (name) => {
      ins.set(name, { id: name, name, manufacturer: 'Test', state: 'connected', type: 'input', onmidimessage: null });
      outs.set(name, { id: name + ':out', name, state: 'connected', type: 'output', send: (b) => window.__midiOut.push([name, Array.from(b)]) });
      access.onstatechange && access.onstatechange({});
    };
    window.__midiSend = (name, bytes) => { const i = ins.get(name); i && i.onmidimessage && i.onmidimessage({ data: new Uint8Array(bytes) }); };
    navigator.requestMIDIAccess = async (o) => { window.__midiAsked = (window.__midiAsked || 0) + 1; access.sysexEnabled = !!(o && o.sysex) || access.sysexEnabled; return access; };
  }
  window.__pad = { id: 'Sloper Keyboard Mouse Joystick', index: 0, connected: true, mapping: '', timestamp: 0,
    axes: [0, 0], buttons: Array.from({ length: 12 }, () => ({ pressed: false, touched: false, value: 0 })) };
  navigator.getGamepads = () => [window.__padOn ? window.__pad : null, null, null, null];
  window.__btn = (i, on) => { window.__pad.buttons[i] = { pressed: on, touched: on, value: on ? 1 : 0 }; };
  window.__connect = () => { window.__padOn = true; window.dispatchEvent(Object.assign(new Event('gamepadconnected'), { gamepad: window.__pad })); };
  window.__bb = [];
  const s0 = WebSocket.prototype.send;
  WebSocket.prototype.send = function (d) {
    if (typeof d === 'string') { const m = /"binBandwidth":\\s*([0-9.eE+-]+)/.exec(d); if (m) window.__bb.push(+m[1]); }
    return s0.call(this, d);
  };
`;

async function cleanup() { for (const p of [br, srv, rtl]) { try { p.kill(); } catch {} } proxy.close(); await sleep(500); fs.rmSync(T, { recursive: true, force: true }); }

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
  const tapXY = async (x, y) => { for (const type of ["mousePressed", "mouseReleased"]) await call("Input.dispatchMouseEvent", { type, x, y, button: "left", clickCount: 1 }); };
  /** A REAL tap on the element the selector finds (counted: the "taps to usable" figures). */
  const tap = async (sel, count = true) => {
    const r = await js(`(() => { const e = document.querySelector(${JSON.stringify(sel)}); if (!e) return null; e.scrollIntoView({ block: 'center' }); const b = e.getBoundingClientRect(); return [b.left + b.width / 2, b.top + b.height / 2]; })()`);
    if (!r) return false;
    await sleep(60); await tapXY(r[0], r[1]); if (count) taps++; await sleep(150); return true;
  };
  const shot = async (name) => {
    const r = await call("Page.captureScreenshot", { format: "png" });
    if (r.result?.data) fs.writeFileSync(path.join(SHOTS, name), Buffer.from(r.result.data, "base64"));
  };
  await call("Runtime.enable"); await call("Page.enable");
  await call("Page.addScriptToEvaluateOnNewDocument", { source: FAKES });
  await call("Page.navigate", { url });
  return { ws, call, js, until, tap, tapXY, shot, errors };
}

const freq = (p) => p.js(`parseFloat(document.getElementById("freqInput").value)`);
const send = (p, name, ...b) => p.js(`__midiSend(${JSON.stringify(name)}, ${JSON.stringify(b)}); 1`);
const vol = (p) => p.js(`+document.getElementById("mPanelVol").value`);

try {
  for (let i = 0; i < 60; i++) { try { await fetch(`http://127.0.0.1:${port}/vibeserver.json`); break; } catch { await sleep(250); } }
  console.log("controllers on the served page — fake Web MIDI, a fake pad, a real browser, the real binary");
  const p = await open(`http://127.0.0.1:${proxyPort}/`);
  await p.until(`!!document.getElementById("btnConnect")`);
  await p.js(`document.getElementById("btnConnect").click(); 1`);
  await sleep(1500); await p.tapXY(596, 312);
  ok(await p.until(`parseFloat(document.getElementById("freqInput").value) > 0`), "the receiver is running");
  ok(await p.js(`!!document.getElementById("btnCtlCard")`), "the menu has CONTROLLERS…");

  // ── 1 Sloper's Teensy: known by its name, no setup ──
  await p.js(`__midiPlug("Teensy MIDI"); 1`);
  await p.js(`document.getElementById("btnCtlCard").click(); 1`);
  ok(await p.until(`document.getElementById("ctlCard").classList.contains("open")`, 3000), "CONTROLLERS… opens the card");
  await p.shot("ctl-1-connect.png");
  taps = 0;
  ok(await p.tap("#ctlMidi"), "CONNECT MIDI CONTROLLERS");
  ok(await p.until(`[...document.querySelectorAll("#ctlCard [data-dev]")].some((b) => b.textContent.includes("Teensy MIDI"))`, 3000), "the Teensy is listed");
  ok(await p.until(`document.getElementById("ctlToast")?.textContent.includes("ready")`, 3000), "…and is READY by itself (Sloper SDR controller preset)");
  await p.js(`document.querySelector("[data-dev='Teensy MIDI']")?.click(); 1`);
  await sleep(300);
  await p.shot("ctl-2-teensy.png");
  let f0 = await freq(p);
  for (let i = 0; i < 3; i++) { await send(p, "Teensy MIDI", 0xb0, 35, 127); await sleep(300); }
  await sleep(600);
  let f1 = await freq(p);
  ok(f1 > f0, `CC 35 tunes UP (${f0} → ${f1} MHz)`);
  await send(p, "Teensy MIDI", 0xb0, 36, 127); await sleep(700);
  const f2 = await freq(p);
  ok(f2 < f1, `CC 36 tunes DOWN (${f1} → ${f2})`);
  await send(p, "Teensy MIDI", 0xb0, 46, 127); await sleep(700);
  const f3 = await freq(p);
  ok(f3 - f2 > 0.5, `CC 46 tunes ×10 (${f2} → ${f3}: ${(f3 - f2).toFixed(3)} MHz)`);
  ok(await p.js(`[...document.querySelectorAll("#ctlCard .ctlRow")].length >= 3`), "his three wheels are in YOUR CONTROLLER, with what they do");
  ok(await p.js(`[...document.querySelectorAll("#ctlCard .ctlTo")].some((e) => /Tune/.test(e.textContent))`), "…each row says → Tune");

  // ── 2 an unknown 2-wheel, 3-fader, 8-button controller: the suggested layout in 3 taps ──
  await p.js(`document.getElementById("ctlClose").click(); 1`); await sleep(300);
  await p.js(`__midiPlug("Test Surface"); 1`); await sleep(300);
  await send(p, "Test Surface", 0xb0, 16, 1);
  ok(await p.until(`document.getElementById("ctlToast")?.textContent.includes("New controller found: Test Surface")`, 3000), "an unknown controller: “New controller found … Set it up?”");
  await p.shot("ctl-3-newfound.png");
  taps = 0;
  await p.tap("#ctlToast .btn.on");
  ok(await p.until(`!!document.getElementById("ctlScan")`, 3000), "SET UP → “Move every control once.”");
  for (const cc of [16, 17]) for (const v of [1, 1, 1, 127, 127]) { await send(p, "Test Surface", 0xb0, cc, v); await sleep(30); }
  for (const cc of [1, 2, 3]) for (const v of [10, 40, 80, 100]) { await send(p, "Test Surface", 0xb0, cc, v); await sleep(20); }
  for (let b = 0; b < 8; b++) { await send(p, "Test Surface", 0x90, 36 + b, 100); await send(p, "Test Surface", 0x80, 36 + b, 0); await sleep(20); }
  ok(await p.until(`(document.getElementById("ctlScanCount")?.textContent || "").includes("13")`, 3000), `all 13 controls found (${await p.js(`document.getElementById("ctlScanCount")?.textContent`)})`);
  await p.shot("ctl-4-scan.png");
  if (process.env.DEBUG_CTL) console.log(await p.js(`JSON.stringify([...document.querySelectorAll('#ctlCard .ctlRow')].map((e) => e.textContent.replace(/\\s+/g, ' ')))`));
  await p.tap("#ctlScanDone");
  ok(await p.until(`!!document.getElementById("ctlSugUse")`, 2000), "“Here's a suggested layout. Try it, or set it up yourself.”");
  await p.shot("ctl-5-suggest.png");
  await p.tap("#ctlSugUse");
  ok(taps <= 3, `usable in ${taps} taps (≤ 3)`);
  await p.js(`document.getElementById("ctlClose").click(); 1`); await sleep(300);
  f0 = await freq(p);
  for (let i = 0; i < 2; i++) { await send(p, "Test Surface", 0xb0, 16, 1); await sleep(300); }
  await sleep(500);
  ok(await freq(p) > f0, `wheel 1 tunes (${f0} → ${await freq(p)})`);
  const bb0 = await p.js(`__bb.length ? __bb[__bb.length - 1] : 0`);
  for (let i = 0; i < 3; i++) { await send(p, "Test Surface", 0xb0, 17, 1); await sleep(200); }
  await sleep(600);
  const bb1 = await p.js(`__bb.length ? __bb[__bb.length - 1] : 0`);
  ok(bb1 > 0 && bb1 < bb0, `wheel 2 zooms in (${bb0} → ${bb1} Hz per bin)`);
  const v0 = await vol(p);
  await send(p, "Test Surface", 0xb0, 1, 127); await sleep(100);
  ok(await vol(p) === v0, `fader 1 at the top does NOT jump the volume (pick-up; ${v0} %)`);
  for (let v = 127; v >= 30; v -= 6) { await send(p, "Test Surface", 0xb0, 1, v); await sleep(15); }
  await sleep(200);
  const v1 = await vol(p);
  ok(Math.abs(v1 - Math.round(30 / 127 * 100)) <= 2, `…brought down through it, it drives the volume (${v1} %)`);
  const m0 = await p.js(`document.getElementById("mMode")?.textContent || ""`);
  await send(p, "Test Surface", 0x90, 36, 100); await send(p, "Test Surface", 0x80, 36, 0); await sleep(1200);
  const m1 = await p.js(`document.getElementById("mMode")?.textContent || ""`);
  ok(m1 !== m0, `button 1 → the next mode (${m0} → ${m1})`);

  // ── 3 the plain wizard: map a button to Mute in 3 taps ──
  await p.js(`document.getElementById("btnCtlCard").click(); 1`); await sleep(300);
  await p.js(`document.querySelector("[data-dev='Test Surface']")?.click(); 1`); await sleep(200);
  taps = 0;
  await p.tap("#ctlMap");
  ok(await p.until(`(document.querySelector("#ctlWiz .ctlStep")?.textContent || "").includes("Move a control or press a button")`, 2000), "MAP A CONTROL: “Move a control or press a button on your device.”");
  await p.shot("ctl-6-wizard-move.png");
  await send(p, "Test Surface", 0x90, 60, 100); await send(p, "Test Surface", 0x80, 60, 0);
  ok(await p.until(`(document.querySelector("#ctlWiz")?.textContent || "").includes("What should it do?")`, 2000), "it says what it heard and asks “What should it do?”");
  ok(await p.js(`(document.querySelector("#ctlWiz .ctlDet")?.textContent || "") === "A button pressed."`), "…in plain words (no “Note 60” until ADVANCED)");
  await p.shot("ctl-7-wizard-assign.png");
  const muteKey = await p.js(`(() => { const b = [...document.querySelectorAll("#ctlWiz [data-qa]")].find((x) => x.textContent === "Mute: on / off"); if (b) b.id = "__muteKey"; return !!b; })()`);
  ok(muteKey, "the short list has “Mute: on / off”");
  await p.tap("#__muteKey");
  ok(await p.until(`(document.querySelector("#ctlWiz .ctlOk")?.textContent || "") === "Success: control mapped."`, 2000), "“Success: control mapped.”");
  await p.shot("ctl-8-wizard-done.png");
  await p.tap("#ctlWizDone");
  ok(taps <= 3, `mapped in ${taps} taps`);
  await send(p, "Test Surface", 0x90, 60, 100); await send(p, "Test Surface", 0x80, 60, 0); await sleep(300);
  ok(await p.js(`document.getElementById("mAudio")?.classList.contains("muted")`), "the button mutes");
  await send(p, "Test Surface", 0x90, 60, 100); await send(p, "Test Surface", 0x80, 60, 0); await sleep(300);
  ok(await p.js(`!document.getElementById("mAudio")?.classList.contains("muted")`), "…and unmutes");
  ok(await p.until(`/IF Button \\d+ is pressed THEN Mute: on \\/ off/.test(document.getElementById("ctlLast")?.textContent || "")`, 2000), `touching it shows its rule in plain words: ${await p.js(`document.getElementById("ctlLast")?.textContent`)}`);

  // ── 3b BOOKMARKS (phase 2): store, next / previous from the dial, recall a slot ──
  const mapVia = async (note, search, label) => {
    await p.tap("#ctlMap", false);
    await send(p, "Test Surface", 0x90, note, 100); await send(p, "Test Surface", 0x80, note, 0);
    await p.until(`!!document.getElementById("ctlMore")`, 2000);
    await p.tap("#ctlMore", false);
    await p.js(`(() => { const s = document.getElementById("ctlSearch"); s.value = ${JSON.stringify(search)}; s.dispatchEvent(new Event("input")); })(); 1`);
    await sleep(200);
    const found = await p.js(`(() => { const b = [...document.querySelectorAll("#ctlWiz [data-act]")].find((x) => x.textContent.startsWith(${JSON.stringify(label)})); if (b) b.id = "__act"; return !!b; })()`);
    if (found) { await p.tap("#__act", false); await p.until(`!!document.querySelector("#ctlWiz .ctlOk")`, 2000); await p.tap("#ctlWizDone", false); }
    return found;
  };
  ok(await mapVia(70, "store", "Store a bookmark"), "the list has “Store a bookmark (what is playing now)”");
  const bmA = await freq(p);
  await send(p, "Test Surface", 0x90, 70, 100); await send(p, "Test Surface", 0x80, 70, 0); await sleep(300);
  for (let i = 0; i < 3; i++) { await send(p, "Test Surface", 0xb0, 16, 1); await sleep(350); }
  await sleep(500);
  const bmB = await freq(p);
  await send(p, "Test Surface", 0x90, 70, 100); await send(p, "Test Surface", 0x80, 70, 0); await sleep(300);
  ok(bmB > bmA, `two bookmarks stored (${bmA}, ${bmB} MHz)`);
  ok(await mapVia(71, "bookmark next", "Bookmark (next / previous): down"), "“Bookmark (next / previous): down” mapped");
  await send(p, "Test Surface", 0x90, 71, 100); await send(p, "Test Surface", 0x80, 71, 0); await sleep(800);
  ok(Math.abs(await freq(p) - bmA) < 0.0005, `previous bookmark from the dial: back to ${bmA} (${await freq(p)})`);
  ok(await mapVia(72, "bookmark 2", "Bookmark 2"), "“Bookmark 2 (…)” — a slot — mapped");
  await send(p, "Test Surface", 0x90, 72, 100); await send(p, "Test Surface", 0x80, 72, 0); await sleep(800);
  ok(Math.abs(await freq(p) - bmB) < 0.0005, `slot 2 recalls the second bookmark (${await freq(p)})`);

  // ── 3c HIDE THE ON-SCREEN CONTROLS while the controller drives (phase 2): covered keys only, first tap only reveals ──
  await p.tap("#ctlAdv", false);
  await p.tap("#ctlHideTg", false);
  ok(await p.js(`document.getElementById("ctlHideTg")?.textContent === "ON"`), "ADVANCED: HIDE THE ON-SCREEN CONTROLS → ON (off by default)");
  await p.tap("#ctlAdv", false);
  await p.js(`document.getElementById("ctlClose").click(); 1`); await sleep(400);
  const wfBox0 = await p.js(`JSON.stringify([...document.querySelectorAll("canvas")].map((c) => [c.width, c.height, c.getBoundingClientRect().height]))`);
  await send(p, "Test Surface", 0xb0, 16, 1); await sleep(500);
  ok(await p.js(`document.body.classList.contains("ctlHide") && getComputedStyle(document.getElementById("mVfoDial")).visibility === "hidden"`), "the wheel drives: the tune keys it covers are hidden");
  ok(await p.js(`getComputedStyle(document.getElementById("mChat")).visibility !== "hidden"`), "CHAT, which no rule covers, stays on screen");
  ok(await p.js(`JSON.stringify([...document.querySelectorAll("canvas")].map((c) => [c.width, c.height, c.getBoundingClientRect().height]))`) === wfBox0, "the waterfall and spectrum canvases kept their size (nothing resized)");
  await p.shot("ctl-12-hidden.png");
  const hf0 = await freq(p);
  await p.tapXY(300, 330); await sleep(700);
  ok(await p.js(`!document.body.classList.contains("ctlHide") && getComputedStyle(document.getElementById("mVfoDial")).visibility !== "hidden"`), "a tap brings them back…");
  ok(await freq(p) === hf0, `…and that first tap did NOT tune (${hf0})`);
  await p.tapXY(300, 330); await sleep(900);
  ok(await freq(p) !== hf0, `the second tap acts: it tunes (${hf0} → ${await freq(p)})`);
  await send(p, "Test Surface", 0xb0, 16, 1); await sleep(400);
  ok(await p.js(`document.body.classList.contains("ctlHide")`), "the wheel again: hidden again");
  await p.call("Input.dispatchMouseEvent", { type: "mouseMoved", x: 200, y: 200 }); await p.call("Input.dispatchMouseEvent", { type: "mouseMoved", x: 260, y: 260 }); await sleep(300);
  ok(await p.js(`!document.body.classList.contains("ctlHide")`), "moving the mouse brings them back");
  await send(p, "Test Surface", 0xb0, 16, 1); await sleep(300);
  await p.call("Input.dispatchKeyEvent", { type: "rawKeyDown", key: "Shift", windowsVirtualKeyCode: 16 }); await p.call("Input.dispatchKeyEvent", { type: "keyUp", key: "Shift", windowsVirtualKeyCode: 16 }); await sleep(300);
  ok(await p.js(`!document.body.classList.contains("ctlHide")`), "a key press brings them back");
  await p.js(`document.getElementById("btnCtlCard").click(); 1`); await sleep(300);
  await p.js(`document.querySelector("[data-dev='Test Surface']")?.click(); 1`); await sleep(200);
  // ★ off again: the rest of this test taps the page, and a hidden card would (rightly) eat the first tap
  await p.tap("#ctlAdv", false); await p.tap("#ctlHideTg", false); await p.tap("#ctlAdv", false);

  // ── 4 a slider by type: lowest / highest, then Volume across that range ──
  await p.tap("#ctlAdv", false);
  await p.tap("#ctlCard .ctlAdv [data-type='slider']", false);
  ok(await p.until(`(document.querySelector("#ctlWiz .ctlStep")?.textContent || "") === "Move the slider to its LOWEST position."`, 2000), "“Move the slider to its LOWEST position.”");
  for (const v of [60, 40, 20]) { await send(p, "Test Surface", 0xb0, 9, v); await sleep(40); }
  ok(await p.until(`(document.querySelector("#ctlWiz .ctlStep")?.textContent || "") === "Now move it to its HIGHEST position."`, 3000), "“Now move it to its HIGHEST position.”");
  for (const v of [60, 90, 110]) { await send(p, "Test Surface", 0xb0, 9, v); await sleep(40); }
  ok(await p.until(`(document.querySelector("#ctlWiz")?.textContent || "").includes("Choose the VibeSDR slider control to map")`, 3000), "“Choose the VibeSDR slider control to map”");
  await p.js(`(() => { const b = [...document.querySelectorAll("#ctlWiz [data-qa]")].find((x) => x.textContent === "Volume (whole range)"); if (b) b.id = "__volKey"; })(); 1`);
  await p.tap("#__volKey", false);
  ok(await p.until(`(document.querySelector("#ctlWiz .ctlOk")?.textContent || "").startsWith("Done: the slider now drives Volume across its range.")`, 2000), "“Done: the slider now drives Volume across its range.”");
  await p.tap("#ctlWizDone", false);
  const vNow = await vol(p);
  for (let v = 20; v <= 110; v += 5) { await send(p, "Test Surface", 0xb0, 9, v); await sleep(15); }   // sweep up through it (pick-up)
  await sleep(200);
  ok(await vol(p) === 100, `the slider's recorded HIGHEST (110 of 127) is full volume (${vNow} → ${await vol(p)} %)`);
  await p.shot("ctl-9-advanced.png");

  // ── 5 Sloper's pad buttons 9 / 7 as a wheel ──
  await p.js(`__connect(); 1`); await sleep(400);
  await p.js(`document.querySelector("[data-dev^='pad:']")?.click(); 1`); await sleep(300);
  await p.tap("#ctlCard .ctlAdv [data-type='encoder']", false);
  ok(await p.until(`(document.querySelector("#ctlWiz .ctlStep")?.textContent || "").includes("RIGHT")`, 2000), "a pad: “Turn it to the RIGHT…”");
  for (let i = 0; i < 2; i++) { await p.js(`__btn(9, true); 1`); await sleep(60); await p.js(`__btn(9, false); 1`); await sleep(60); }
  ok(await p.until(`(document.querySelector("#ctlWiz .ctlStep")?.textContent || "").includes("LEFT")`, 2000), "“Now turn it to the LEFT…”");
  for (let i = 0; i < 2; i++) { await p.js(`__btn(7, true); 1`); await sleep(60); await p.js(`__btn(7, false); 1`); await sleep(60); }
  ok(await p.until(`(document.querySelector("#ctlWiz")?.textContent || "").includes("Buttons 9/7")`, 3000), "buttons 9 / 7 are one wheel (shown with ADVANCED open)");
  await p.js(`(() => { const b = [...document.querySelectorAll("#ctlWiz [data-qa]")].find((x) => x.textContent === "Tune"); if (b) b.id = "__tuneKey"; })(); 1`);
  await p.tap("#__tuneKey", false);
  ok(await p.until(`!!document.querySelector("#ctlWiz .ctlOk")`, 2000), "mapped: buttons 9 / 7 → Tune");
  await p.tap("#ctlWizDone", false);
  await p.js(`document.getElementById("ctlClose").click(); 1`); await sleep(300);
  const press = async (i, n, gap) => { for (let k = 0; k < n; k++) { await p.js(`__btn(${i}, true); 1`); await sleep(gap); await p.js(`__btn(${i}, false); 1`); await sleep(gap); } };
  // ★ one press first: the size of a step at this frequency
  let g0 = await freq(p);
  await press(9, 1, 160); await sleep(700);
  const stepHz = Math.round((await freq(p) - g0) * 1e6);
  ok(stepHz > 0, `button 9 tunes up one step (${stepHz} Hz)`);
  g0 = await freq(p);
  await press(9, 4, 160); await sleep(700);
  const slowSteps = Math.round((await freq(p) - g0) * 1e6 / stepHz);
  ok(slowSteps === 4, `button 9 pressed slowly: 4 presses, ${slowSteps} steps up`);
  g0 = await freq(p);
  await press(9, 12, 18); await sleep(800);
  const fastSteps = Math.round((await freq(p) - g0) * 1e6 / stepHz);
  ok(fastSteps > 14, `pressed FAST it tunes faster: 12 presses, ${fastSteps} steps`);
  g0 = await freq(p);
  await press(7, 2, 200); await sleep(700);
  ok(await freq(p) < g0, `button 7 tunes down (${g0} → ${await freq(p)})`);
  ok(!(await p.js(`!!document.querySelector(".open:not(#ctlCard)")`)), "the default pad scheme did not ALSO act on 7 / 9 (no guide or panel opened)");

  // ── 6 the screen: off until switched on; then the VibeSDR display protocol, only on change ──
  await p.js(`__midiOut.length = 0; 1`); await sleep(500);
  ok(await p.js(`!__midiOut.some(([n, b]) => b[0] === 0xf0)`), "nothing sent to a controller's screen while it is OFF");
  await p.js(`document.getElementById("btnCtlCard").click(); 1`); await sleep(300);
  await p.js(`document.querySelector("[data-dev='Test Surface']")?.click(); 1`); await sleep(300);
  await p.js(`const s = document.getElementById("ctlTpl"); s.value = "vibesdr"; s.dispatchEvent(new Event("change")); 1`); await sleep(200);
  await p.tap("#ctlOut", false);
  ok(await p.until(`__midiOut.some(([n, b]) => n === "Test Surface" && b[0] === 0xf0 && b[1] === 0x7d && b[2] === 0x56 && b[3] === 0x53 && b[4] === 0x10)`, 3000), "ON: F0 7D 56 53 10 <frequency> F7 is sent");
  const fText = await p.js(`(() => { const m = __midiOut.find(([n, b]) => b[4] === 0x10); return m ? String.fromCharCode(...m[1].slice(5, -1)) : ''; })()`);
  ok(Math.abs(+fText / 1e6 - await freq(p)) < 0.001, `…carrying the dial (${fText} Hz)`);
  const n0 = await p.js(`__midiOut.filter(([n, b]) => b[4] === 0x10).length`); await sleep(1000);
  ok(await p.js(`__midiOut.filter(([n, b]) => b[4] === 0x10).length`) === n0, "…and nothing more while nothing changes");
  ok(await p.js(`__midiOut.some(([n, b]) => n === "Test Surface" && b[0] === 0x90 && b[1] === 60) || __midiOut.some(([n, b]) => n === "Test Surface" && b[0] === 0x80 && b[1] === 60)`), "the mute button's light is sent");

  // ── phone width ──
  await p.call("Emulation.setDeviceMetricsOverride", { width: 390, height: 844, deviceScaleFactor: 2, mobile: true });
  await sleep(500);
  const wide = await p.js(`(() => { const c = document.getElementById("ctlCard"); return c.scrollWidth <= c.clientWidth + 1 && c.getBoundingClientRect().width <= 390; })()`);
  ok(wide, "390 px: the card fits, nothing scrolls sideways");
  await p.shot("ctl-10-phone.png");
  await p.call("Emulation.clearDeviceMetricsOverride");
  ok(!p.errors.length, `no page errors${p.errors.length ? ": " + p.errors.slice(0, 3).join(" | ") : ""}`);

  // ── 7 Safari: no Web MIDI ──
  await p.js(`location.href = location.origin + "/#nomidi"; 1`); await sleep(400);
  await p.js(`location.reload(); 1`);
  await p.until(`!!document.getElementById("btnConnect")`);
  await p.js(`document.getElementById("btnConnect").click(); 1`);
  await sleep(1500); await p.tapXY(596, 312);
  await p.until(`parseFloat(document.getElementById("freqInput").value) > 0`);
  await p.js(`document.getElementById("btnCtlCard").click(); 1`); await sleep(400);
  ok(await p.js(`!document.getElementById("ctlMidi") && !window.__midiAsked`), "Safari: no MIDI button, MIDI never asked for");
  ok(await p.js(`(document.querySelector("#ctlCard .ctlHelp")?.textContent || "").includes("no MIDI")`), "…the card says so, and keys can still be mapped");
  await p.shot("ctl-11-safari.png");
} catch (e) {
  console.error(e); fails++;
} finally {
  await cleanup();
}
console.log(fails ? `\n${fails} FAILED` : "\nall passed");
process.exit(fails ? 1 : 0);
