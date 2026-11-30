# WS LIVENESS: a busy page is not a dead one (branch ws-liveness, 2026-11-30)

## RESUME HERE

- **Branch `ws-liveness`** (off `rx888-play` 379b691b3), pushed. The fix is general and also goes to v12-experimental.
- **Page** 773ccbcef: the keep-alive clock restarts, the main-thread audio socket pings.
- **Server + client flag** 0c19da3ea: the `lv=1` pong liveness and the release tally.
- `vibe_web_page.h` is **not committed**. Rebuild the page (`node scripts/build-web.mjs`) before building a server.
- **Owed:** Stuart's live check in Safari on the RX888 box. Expect **no** `releasing the dead session` lines, and
  `busy pages kept N` in the tally whenever the page stalls.

## The fault

Stuart's Safari page on the RX888 box, in use (admin unlocked, tuning, Setup open), was released three times in four
minutes. Each time the log read "no application message from session … for 30 s" (spectrum, and twice on audio). An
idle headless Edge on the same box ran four minutes with no drop. Server, network and radio were fine; the Safari page's
text frames stopped reaching the server.

## What was found in the page

1. **The keep-alive clock died on the first reconnect** (`web/client/src/keepAlive.ts`). `stopClock()` runs when the
   last subscriber goes (every spectrum close: `onclose` stops its beat, `onopen` starts a new one). It stops the
   Worker's interval but keeps the Worker. `startClock()` returned as soon as a Worker **existed**, so after the first
   reconnect the 5 s spectrum ping never ran again.
   - Edge survived on the audio Worker's own 10 s ping.
   - A page with no audio Worker had nothing at all.
   - Fixed with a `ticking` flag. A window guard also runs the beats if the Worker never ticks (a Blob worker that
     fails silently).
2. **The main-thread audio socket never pinged** (`audio.ts _openWs`). This path runs with no worklet (plain-http LAN
   page), no WebCodecs, `#legacyaudio`, or a Worker that errored. It now pings every 10 s on the same clock.
3. **Even a healthy clock depends on the main thread.** The Worker only ticks; `ws.send` runs on the main thread. In
   WebKit, a Worker's own WebSocket is also bridged through the main thread. So a long Safari main-thread stall
   silences every text frame. The page cannot fix this, so the server rule below covers it.

## The server rule (local_sdr_shim.cpp, `kAppStaleMs`, `sessionFrames`)

**Before:** a `proto ≥ 1` session is released after 30 s with no text frame on any of its sockets. Pongs do not count.
A `proto 0` socket is released after 20 s with no frame of any kind.

**After:**
- Unchanged for sockets without `lv=1`: Jr, older apps and older pages. The half-alive Jr that kept ponging is still
  released at 30 s.
- A session in which any socket carried `lv=1` (the web page and the app) is released only when, **beyond** the old
  30 s condition, one of these also holds:
  - **pong-timeout:** no frame of any kind, pongs included, on any of its sockets for 30 s. That is a dead link, a
    closed lid or a suspended phone, and it goes exactly as promptly as before.
  - **app-stale:** no text frame for 120 s although pongs still come. That is a page hung for minutes, or a tab the OS
    froze while its network stack still answers.
- A closed tab sends a close frame and goes at once.
- The server pings every quiet socket every 5 s, as before.
- Each release logs its reason with a running tally: `[releases: pong-timeout N, app-stale N, app-quiet N,
  legacy-idle N; busy pages kept N]`.
- `/vibeserver.json` → `wsLive {pong, stale, quiet, legacy, kept}`.

**Compatibility:**
- An older server ignores `lv`, and the new page still pings, so the old rule applies.
- Every client answers pings: browsers, OkHttp (Android), SocketRocket (iOS RN), URLSession.

## Tests

- `scripts/test-server-ws-liveness.mjs` (raw RFC 6455 clients, about 2.5 min): **17/17**. It covers:
  - lv=1 answering pings: kept, then released at 120 s.
  - lv=1 deaf: released at 30 s.
  - proto=1 without lv: released at 30 s.
  - lv=1 with app pings: alive.
  - A deaf spectrum socket is kept by its session's answering audio socket.
  - proto 0 alive and deaf.
  - A close frame goes within 0.1 s.
  - The log lines and `wsLive`.
- `scripts/test-web-busy-page-liveness.mjs` (built page, headless Edge `--mute-audio`, about 3.5 min): **14/14**. It
  covers:
  - The spectrum socket is closed under the page, and the ping comes back on the new socket.
  - No JS frame leaves the page for 40 s (main thread in a busy loop, every Worker's send muted to model Safari): not
    released.
  - **Control:** the same with `lv=1` stripped from the URLs is released (2×). The new rule logged "busy page kept" 2×.
  - The page is navigated away, and no listener socket is open on the server 0.3 s later.

### Driver notes

- CDP `Page.close` and `Target.closeTarget` did **not** tear the page down within 40 s in headless Edge while the
  driver was attached. Its sockets closed only when Edge was killed, so the "gone" case navigates away instead.
- The page's Workers and its AudioWorklet are both Blob modules. The harness's Worker prelude is guarded for the
  worklet scope.

## Seen on the way (not changed)

A closing page says goodbye (presence `bye`: "released at once, never held") and then, on `pagehide`/`visibilitychange`,
"now in the background". The later message seems to win, so the session is HELD for 180 s rather than released. That
belongs to the presence/hold owners.
