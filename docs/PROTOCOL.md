# The VibeServer protocol number

**Status:** in force from VibeServer 5.6.18 / app and Jr builds after 2026-09-17.
**Companion:** `docs/BRIEF-v11-compatibility.md` (why), `scripts/compat/` (the gate).

## The number, not the version

A client sends `&proto=N` on every WebSocket upgrade (`/ws/user-spectrum`, `/ws/audio`, and the
dxcluster and iq sockets), on the `POST /connection` preflight, and on `GET /vibeserver/radios`.
A client that sends nothing is **legacy** and counts as `proto = 0`.

A server publishes `proto` (the highest contract it speaks) and `minProto` (the lowest it
accepts) in `/vibeserver.json` and `/vibeserver/radios`; the directory forwards both per server,
and each radio in `/vibeserver/radios` carries its own `minProto` (see §Unsupported hardware).

The marketing version (`version` in `/vibeserver.json`, `APP_VERSION`, `JrVersion`) is still
reported and shown, and decides nothing.

| Where | Sends | Reads |
|---|---|---|
| App (`src/constants/version.ts` `APP_PROTO`) | `proto` on every request above | `proto`, `minProto`, per-radio `minProto` |
| Jr (`JrVersion.proto`) | its **own** `proto` — rises only when Jr is updated | the same |
| Web client | `proto` on both sockets | nothing (it is served by the server it talks to) |
| Server (`VS_PROTO`, `VS_MIN_PROTO` in the shim) | `proto`, `minProto` | the requester's `proto` |

## Refusal

When a client's `proto` is below the server's `minProto`, `POST /connection` answers

```json
{"allowed":false,"reason":"update-app","proto":1,"minProto":1,"webUrl":"/"}
```

before any socket is opened (a refused upgrade is a bare 1006 to an app, indistinguishable from
"server down"). The app shows *"This server needs a newer VibeSDR. Update the app, or open the
receiver in your browser for now."* with **Open in browser** to `webUrl` resolved against the
server's origin. Every refusal is logged with the peer, its `client` string and its `proto`. The
front door forwards a bare `/connection` to the primary radio, which applies the same check.

## Liveness (dead-session release)

A client at `proto ≥ 1` is judged alive by its **application messages** — any text frame (`ping`,
`tune`, anything) on **any** socket of its session — within 30 s. WebSocket pongs do not count:
they prove a kernel and a process, not a listener. Legacy clients keep the old rule (any frame,
including a pong, within 20 s).

**`lv=1` — judged by pongs as well (2026-11-30).** A socket whose URL carries `lv=1` (the web page and the app from
V12 b100; never Jr) puts its whole session under a more lenient rule, because a page's JavaScript can be kept from
sending a text frame for 30 s while the page is alive and in use (Stuart's Safari page on the RX888 box was released
three times in four minutes), and the browser's network stack — like OkHttp and SocketRocket — answers a WebSocket ping
without it. Such a session is released when **either** nothing at all, not even a pong, has arrived on any of its sockets
for 30 s (dead link, closed lid, suspended phone), **or** no application message has arrived for **120 s** even though
pongs still come (a page hung for minutes, a tab frozen with its network alive). It is never released earlier than the
30 s application rule would have. The server pings every quiet socket every 5 s, as it always has. Every release logs
its reason with a running tally (`[releases: pong-timeout N, app-stale N, app-quiet N, legacy-idle N; busy pages kept
N]`) and `/vibeserver.json` carries the same as `wsLive` (`pong`, `stale`, `quiet`, `legacy`, `kept`).

So a `proto ≥ 1` client sends `{"type":"ping"}` every 10 s when nothing else is happening. Jr sends
it on every open socket while its process runs — which includes wrist-down background listening
(the audio keeps the process alive) and excludes a Jr that stopped playing and was forgotten.

## proto = 1 — the locked core

Any client at `proto ≥ 1`, and legacy clients while `scripts/compat/legacy-10.3.1.mjs` passes,
always get:

- **Discovery and access:** `POST /connection`, `GET /vibeserver/auth`, `GET /vibeserver.json`,
  `GET /vibeserver/radios`, and `/r/<id>/…` routing (including the trailing-slash case a tunnel
  produces).
- **Streams:** `/ws/user-spectrum` (SPEC binary8 frames, `config`, `hwinfo`, `sig`, `dial`,
  session messages) and `/ws/audio` (Opus, always stereo since 5.6.1; ADPCM/PCM for older asks).
- **Controls:** `tune`, `mode`, `bandwidth` (`low_cut`/`high_cut`), `squelch`, `zoom`, `fftRate`,
  `set_rate`, gain as each radio exposes it (`gain`, `agc`, the RSP and Airspy controls), and the
  session/turn/TIME UP messages.
- **Station data:** base RDS (`rds`: PS, RadioText, PI, stereo), the DAB service list and audio.

Rules for everything after this number:

1. **Additive only.** New message types and new JSON fields; old clients ignore what they don't know.
2. **Never change the meaning or units of an existing field or message.** Add a new one and keep
   sending the old until `minProto` passes it.
3. **Advertise new features as capability flags** (`dab`, `rdsx`, `rawIq`, `modes`, …). A client
   draws a button only for a flag it both sees and understands.
4. **Defaults for silence.** A parameter a client does not send behaves as it did before the
   parameter existed.

## Unsupported hardware

Each radio in `/vibeserver/radios` carries `minProto`: the lowest client protocol with controls
for it, set from the **driver** in the server (never listed in an app). Every driver shipping
today (`rtlsdr`, `sdrplay`, `airspyhf`, `hackrf`) is 0.

- A V11 app greys such a radio out with **"Unsupported SDR — update VibeSDR"** (Jr: "… update
  VibeSDR Jr", against Jr's own `proto`).
- A **legacy** requester (no `proto`) is not told about it: the server and the directory omit it
  from the list. The directory filters **per request** from its `proto` query parameter.

## Additions under proto 1 (additive — no bump)

| Date | Addition | Older clients |
|---|---|---|
| 2026-09-17 | `{"type":"battery","level":N,"charging":b,"pauseAt":P,"resumeAt":R,"paused":b}` on the spectrum socket every minute and on change; `batteryLevel`/`batteryCharging`/`batteryPaused`/`batteryPauseAt`/`batteryResumeAt` in `/vibeserver.json`; `battery` in the admin status and the directory listing; preflight reason `battery-paused` (`level`, `resumeAt`) and a 503 with the same body on a bare upgrade while suspended; VTS notices at pauseAt+10, pauseAt+5 and pauseAt | Ignore the message and the fields; show the reason string |
| 2026-10-14 | `squelch` takes an optional `"on": true\|false`; when present it decides on/off and `db` is the threshold however low. hwinfo carries `"sqlOn":true` on a server that honours it. (Without `on`, `db <= -100` still means off — and that sentinel sat inside real channel levels: an Airspy HF+'s quiet airband channel reads ≈ -110, so auto squelch's threshold went out as OFF.) Clients send `db:-100,on:false` for off | Unchanged: no `on` → the old rule. A new client against a server without `sqlOn` treats `db <= -100` as off itself |
| 2026-10-28 | **The full-capture row, SPWB** (V12). A spectrum socket that adds `&wide=1` to its URL, while its view is narrower than the capture (< 98 %), receives after every 4th SPEC frame it is sent one binary frame describing the WHOLE capture (format in `android/app/src/main/cpp/vibe_wide_row.h`): `'S','P','W','B'`, `2` (version), `0` (flags), u64 LE timestamp ns, u64 LE centre Hz (the capture's physical centre), u32 LE span Hz (the capture width), u16 F, u16 C, u16 P; then F floor bytes (low → high, dB + 256 — each the median of its FFT bins; 0 = no data), F spread bytes (the floor's σ in 0.1 dB), then P triples (u8 cell delta from the previous peak — the first from −1 —, u8 level dB + 256 ≥ 1, u8 shape = offset/16 \| (width/16 − 1) << 4; `255,0,0` = advance 255 cells, no peak) for every one of C cells whose strongest bin stands ≥ max(6 dB, 3.5 σ) over the floor, the strongest 110 kept. Never raises the frame rate (it rides the listener's own frames); dropped first while the listener's audio is backed up. `hwinfo` carries `"wide":2` (the format version) on a server that sends it. Cost: ≤ 618 B every 4th frame — at most +14 % of a listener's spectrum bytes, +4–7 % measured on a quiet band; nothing while not zoomed | Never ask, never receive it: the URL, the SPEC stream and its rate are unchanged. A new client against an older server simply gets no SPWB (and draws black outside its view, as before) |
| 2026-11-18 | **The span stamp, SPEC version 2** (V12 beta83). A spectrum socket that adds `&span=1` to its URL receives every SPEC frame the server can vouch for as **version 2**: byte 4 = `2`, the same 22 bytes as before, then an **f64 LE — the Hz per bin of THIS frame's bins** (the span they were built for ÷ the bin count), then the body at offset **30**. Frames the server cannot vouch for (SpyServer, Icom scope) stay version 1 on the same socket — read byte 4, never assume. A client places each row by the frame's own span, and when the stamp has disagreed with the last `config`'s `binBandwidth` for a second with no view request of its own in flight, the config is stale and the view takes the frames' span (`VibeServerWsClient._stampHeal`, `web/client/src/spectrum.ts` `stampHeal`). On a healthy server the settled stamp equals the config exactly (scripts/test-server-span-stamp.mjs) | Never ask, never receive it: the URL and the 22-byte frames are unchanged (the R36S, the watch and older apps/pages). A new client against an older server simply gets version-1 frames and keeps the config's span, as before |
| 2026-11-30 | `lv=1` on a socket URL: the session is judged by pongs as well as application messages (§Liveness); `wsLive` counts in `/vibeserver.json` | Unchanged: no `lv` → the 30 s application rule. A new client against an older server keeps sending its pings and gets that rule |
| 2026-10-22 | `dial` (shared dial) carries `"cc":"BR"` — THIS listener's own country (GeoIP, ISO alpha-2), sent only to that listener's socket and never in anything broadcast; absent on loopback/LAN or when GeoIP has no answer. Clients use it to choose the canned chat's language when the device's language is not one they speak | Ignore the field (the chat stays in the device's language or English) |

## Changing the number

Bump `proto` only when wire behaviour changes; raise `minProto` only when a change cannot be
made additive. Each bump gets a dated line here stating what changed and what a lower client
still gets. The server supports at least `proto − 1`.

| proto | Date | What changed | What a lower client still gets |
|---|---|---|---|
| 1 | 2026-09-17 | The locked core above; application-message liveness; `update-app` refusal | Legacy (0): the core, judged alive by any frame within 20 s |

## The gate

`scripts/compat/` holds one fixture per shipped client — the exact request sequence that client
sends, **captured** from a real session (`VIBE_COMPAT_RECORD=<file>` on a test server writes the
lines a fixture is made from), never typed from today's code, and never edited once recorded. Each
checks a 101 on both sockets, a spectrum frame, an audio frame, and the squelch/tune/mode
round-trips — or the `update-app` refusal. `scripts/compat/run.sh <url>` runs them all;
`publish-apt-remote.sh` (and the backup `publish-apt-docker.sh`) refuse to publish unless they pass against
`VIBE_COMPAT_TARGET`.
