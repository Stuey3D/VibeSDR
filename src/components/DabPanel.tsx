/**
 * DabPanel — the DAB decoder window on the phone, and a deliberate MIRROR of the web client's.
 *
 * ★★★ THE BRIEF WAS "A SIMPLE MIRROR OF THE WEBCLIENT" (Stuart, 2026-09-08): zoom locked out, the
 *     VFO moves the BLOCK, and the decoder window shows what the browser's shows. So the rows
 *     below are in the browser's order, with the browser's wording and the browser's thresholds —
 *     web/client/src/main.ts dabRender(). Two clients that disagree about whether a multiplex is
 *     healthy is worse than one client that cannot show it at all.
 *
 * ★★★ AND IT CONTAINS NO DSP, exactly like AdvRdsPanel. Every number here is MEASURED beside the
 *     decoder on the server and arrives in one `dab` message about once a second. If you find
 *     yourself deriving a value in this file, it belongs in vibe_dab_service.h instead — and if it
 *     cannot be measured, the row says so rather than showing a plausible number. That is the
 *     standard the Advanced RDS panel set and this panel keeps.
 *
 * ★★ THE STRINGS ARRIVE PRE-GATED. parseDabMessage() has already stripped control characters and
 *    lone surrogates and bounded every label — see dabTypes.ts for why that is not paranoia but
 *    the RDS fault, pre-empted. Nothing in here re-checks them, and nothing in here should build a
 *    string by concatenating one into JSON.
 */
import React, { useEffect, useMemo, useRef, useState } from 'react';
import { captureRegion, capturedRegion, useKeyboardMode, useListNav, useNavFocus, NavRing } from './PanelNav';
import { screenNavRef, screenNavFocus } from './ScreenNav';
import { Animated, Easing, Image, ScrollView, StyleSheet, Text, TouchableOpacity, View, useWindowDimensions } from 'react-native';
import { LOGO_DECODE } from '../constants/logoDecode';
import { marqueeAt, marqueeHold, marqueeShape } from '../utils/marqueeHold';
import { MarqueeClock, marqueeMoving, marqueeNow } from '../services/marqueeClock';
import type { DabLive } from '../services/dabLive';
import { sameForService, sameServiceShown } from '../services/dabLive';
import Reanimated, { Easing as REasing, withTiming, runOnUI, useAnimatedStyle, useSharedValue, type SharedValue } from 'react-native-reanimated';
import { DecoderShell, useDecoderSplit, decoderBodyInset, useDecoderTokens, DecoderHeader, DecoderTitle, DecoderKey, DecoderBody, DECODER_FONT, engraveStyle,
         useDecoderStyles, type DecoderTokens } from './DecoderShell';
import { Canvas, Points, Rect } from '@shopify/react-native-skia';
import { dabLicensedTail, dabTxSpecsTail, type DabState } from '../services/dabTypes';
import { DAB_BLOCKS, DAB_PTY, dabBlockAt } from '../services/dabBlocks';
import { lookupStationLogo, tidyStationName } from '../services/stationLogo';
import { receiverIso } from '../services/rdsCountry';
import { withReadAuth } from '../services/vibeAuth';
import { dabSlideQuery } from '../services/dabSlide';
import { DabRowFlap, dabChooseProg, dabProgSourceLabel, type DabProgInfo, type DabRowView } from '../services/dabNowRow';   // ★★ 12-12 (the web reads the same)
import { useMotionEffects } from '../contexts/FaceplateContext';
import { limiter } from '../utils/limit';
import { dabLogoKey } from '../services/logoCachePolicy';
import { forgetShownLogo, logoDue, offerAirLogo, peekLogo, peekLogoEntry, resolveLogo, useLogoStoreVersion } from '../services/logoStore';
import { cuPct, dabCuSegments } from '../utils/dabCapacity';
import { dabScanKey, dabUnscannedLine, dabScanRows, dabScanLine, dabScanQuality, dabScanCount, dabScanMHz, dabScanToggle, type DabScanState } from '../services/dabBandScan';

/** ★ Three RadioDNS lookups at a time — under the server's cap of four (src/utils/limit.ts). */
const dabLogoQueue = limiter(3);

/* ★★ THE PALETTE IS THE SHELL'S (DecoderShell, brief §10.1), and it is LIVE: every component below
 *  reads `useDecoderStyles(makeStyles)`, so a chassis, colour or Transparency change reaches
 *  the text as well as the frame. Aliased to the names the body already used.
 * ★★★ THE TINT IS THE USER'S NOW (§10.2, now TRANSPARENCY EFFECTS). This box was 0.94 + blur, nearly
 *  opaque, for a measured reason — on the Xcover over 11A (2026-09-08) the service list was
 *  unreadable at 0.72 wherever the waterfall ran hot, and in DAB there is nothing behind it to tune
 *  by. That reason is exactly what Transparency OFF answers ("solid panels, easier to read"); ON is
 *  the same glass as every other box. See DecoderShell. */
/* ★★ 560 IS KEPT, AND IT IS THE CONTENT'S WIDTH (brief §10.1 asked: justify or drop). Every line in
 *  this box is ONE column — a 124 pt label and its value, or a logo and a station name — and the
 *  widest thing in it, the signal pane's constellation + impulse-response pair, is ~450 pt. The
 *  spots table (DecoderPanel, 760) has seven columns and RDS's two-column BIG (800) has fields
 *  beside plots; this has neither, so a wider box on a tablet or the Mac is only a longer run of
 *  empty glass to the right of short values. Same rule as RDS's stacked 600: content decides. */
const DAB_MAX_W = 560;
const FONT = DECODER_FONT;
const DASH = '—';

type Tone = 'ok' | 'warn' | 'bad' | undefined;
const toneColour = (C: Palette, t: Tone) => t === 'ok' ? C.good : t === 'warn' ? C.warn : t === 'bad' ? C.bad : C.value;

/** One label/value row. Memoised for the same reason AdvRdsPanel's is: this panel is ~40 rows and
 *  the message arrives about once a second, but the spectrum trace is tweened on the JS thread and
 *  a burst of reconciliation there shows up as a stuttering waterfall, not as a slow panel. */
const Row = React.memo(function Row({ label, value, tone, level }: {
  label: string; value: string; tone?: Tone;
  /** A live figure kept OUT of the scrolling text, fixed at the right (the web's .lvl): it changes every block. */
  level?: string;
}) {
  const { s, C } = useDecoderStyles(makeStyles);
  return (
    <View style={s.row}>
      <Text style={s.lbl} numberOfLines={2}>{label}</Text>
      {value.length <= FITS_CHARS && !level
        ? <Text style={[s.val, { flex: 1, color: toneColour(C, tone) }, tone === 'bad' && C.badBold && s.valBad]} numberOfLines={1}>{value}</Text>
        : <Marquee text={value} style={[s.val, { color: toneColour(C, tone) }, tone === 'bad' && C.badBold && s.valBad]} />}
      {!!level && <Text style={[s.val, { color: toneColour(C, tone), marginLeft: 6 }]} numberOfLines={1}>{level}</Text>}
    </View>
  );
});

/** ★ The multiplex's 864 capacity units as a little bar under the readout (Stuart, 2026-10-09: "keep the readout but
 *  add a little bar too") — every sub-channel faint, the playing one lit. Same segments as the web client
 *  (src/utils/dabCapacity.ts). Sits under the VALUE column, so it lines up with the figures it illustrates. */
const CuBar = React.memo(function CuBar({ services, subch }: { services: DabState['services']; subch: number }) {
  const { s, C } = useDecoderStyles(makeStyles);
  const segs = useMemo(() => dabCuSegments(services, subch), [services, subch]);
  if (!segs.length) return null;
  return (
    <View style={[s.cuBar, { borderColor: C.axis }]} accessible={false} importantForAccessibility="no-hide-descendants">
      {segs.map((g) => {
        const p = cuPct(g);
        return (
          <View key={g.start}
                style={[s.cuSeg, { left: `${p.left}%`, width: `${p.width}%`,
                                   backgroundColor: g.current ? C.sel : C.bar, opacity: g.current ? 1 : 0.45 }]} />
        );
      })}
    </View>
  );
});

const Section = ({ t }: { t: string }) => {
  const { s } = useDecoderStyles(makeStyles);
  return <Text style={s.section}>{t}</Text>;
};

/** ★ The constellation, drawn as ONE Skia primitive rather than a node per point — the lesson
 *  AdvRdsPanel paid for: a React element per sample, several hundred of them, reconciled on every
 *  message, is the cost that starves the trace. Points arrive as 192 int8 pairs, ideal radius 60. */
const Constellation = React.memo(function Constellation({ iq, size }: { iq: number[]; size: number }) {
  const { C } = useDecoderStyles(makeStyles);
  const pts = useMemo(() => {
    const out: { x: number; y: number }[] = [];
    const half = size / 2;
    const k = half / 90;                      // ideal radius 60 of a ~90 full scale
    for (let i = 0; i + 1 < iq.length; i += 2) {
      out.push({ x: half + iq[i] * k, y: half - iq[i + 1] * k });
    }
    return out;
  }, [iq, size]);
  return (
    <Canvas style={{ width: size, height: size }}>
      <Rect x={0} y={0} width={size} height={size} color={C.plot} />
      <Rect x={size / 2 - 0.5} y={0} width={1} height={size} color={C.axis} />
      <Rect x={0} y={size / 2 - 0.5} width={size} height={1} color={C.axis} />
      {/* ★ Chart marks take the controls colour on silver / black (§10.2); today's green on default. */}
      <Points points={pts} mode="points" style="stroke" strokeWidth={2.2}
              strokeCap="round" color={C.dot} />
    </Canvas>
  );
});

/** ★★ THE IMPULSE RESPONSE IS THE ONE PLOT THAT EXPLAINS A DAB FAILURE. 128 bins, 4 samples each
 *  (32 µs per division), 255 = peak. One spike = one path; a second spike beyond the guard
 *  interval is the reflection that no amount of gain will fix. Drawn as bars, like the browser. */
const ImpulseResponse = React.memo(function ImpulseResponse({ ir, width, height }: {
  ir: number[]; width: number; height: number;
}) {
  const { C } = useDecoderStyles(makeStyles);
  const bars = useMemo(() => {
    const out: { x: number; y: number }[] = [];
    const n = Math.max(1, ir.length);
    const w = width / n;
    for (let i = 0; i < n; i++) {
      const h = Math.max(0, Math.min(1, ir[i] / 255)) * (height - 2);
      // Two points per bar (base and top) drawn in 'lines' mode = one primitive for the plot.
      out.push({ x: i * w + w / 2, y: height }, { x: i * w + w / 2, y: height - h });
    }
    return out;
  }, [ir, width, height]);
  return (
    <Canvas style={{ width, height }}>
      <Rect x={0} y={0} width={width} height={height} color={C.plot} />
      <Points points={bars} mode="lines" style="stroke" strokeWidth={Math.max(1, width / 128 - 0.4)}
              color={C.bar} />
    </Canvas>
  );
});

/**
 * ★★★ THE STATION'S OWN ARTWORK, BY THE SAME CHAIN THE WEB CLIENT USES — and it is three sources,
 * not one. Stuart, 2026-09-08: "no station logos at all… the DAB experience is not on par with the
 * Web Client."
 *
 *   1. OFF THE AIR FIRST. `logoAir` means the multiplex's own SPI carousel carried this service's
 *      logo, or RadioDNS resolved one and the SERVER kept the file. Either way it is the
 *      broadcaster's file, served from the receiver we are already talking to.
 *   2. RADIODNS BY IDENTITY, asked once per service: /vibeserver/dablogo?ecc&eid&sid&scids answers
 *      with a URL (and keeps the bytes server-side, so the next client gets case 1 immediately).
 *   3. THE SLIDESHOW, last. Programme artwork changes through the day, so it must never displace
 *      the broadcaster's own logo — but for a small station that publishes neither it is the only
 *      picture of that station in existence.
 *
 * ★★★ REMEMBERED ON THE DEVICE, AND A MISS IS NO LONGER FOR EVER (V12, Stuart, 2026-10-30: "cache the logos and only
 *     change them when a new one is published"). This used to claim a service with `null` BEFORE its fetch and never ask
 *     again, so ONE fetch lost in a Cloudflare quick-tunnel stall blanked that logo for the whole session (the Sony TV
 *     server, while RadioDNS was answering perfectly). Now every answer goes through the logo store (logoStore.ts, the
 *     policy in logoCachePolicy.ts, one copy with the web client): the BYTES are kept on disk keyed on ECC/EId/SId and
 *     drawn at once next time, offline and from any server; a held logo is re-checked at most daily and REPLACED ONLY
 *     WHEN THE PICTURE CHANGED (md5); a miss is retried 1 min, 5 min, 30 min, then daily.
 * ★★ THE AIR LOGO IS KEPT TOO ("that needs to be cached too"), and still wins: while the multiplex carries it the store
 *    downloads it (once a session, compared by md5), and from then on it outranks RadioDNS and the name search — a new
 *    one from the ensemble replaces it; nothing lower ever does.
 * ★ Safe per render (the list redraws every second): the store refuses a key that is being asked, is backing off, or was
 *   checked within the day — the job the `null` claim used to do.
 */
function useServiceLogo(base: string, d: DabState | null,
                        sv: DabState['services'][number] | undefined, readAuth = ''): string | null {
  useLogoStoreVersion();                             // re-render when a logo arrives or changes
  const ecc = sv?.ecc ?? d?.ecc ?? -1;
  if (!sv || !d) return null;
  /* ★★★ DO NOT FILE A SERVICE UNDER AN IDENTITY WE DO NOT YET HAVE. A service rendered in the seconds before the
   *  ensemble identity has decoded has no EId; keyed then, its answer would sit under the wrong key on disk. The
   *  slideshow (below) covers those seconds. */
  const key = d.eid ? dabLogoKey(ecc, d.eid, sv.sid) : '';
  const held = peekLogoEntry(key);
  if (sv.logoAir) {
    const air = `${base}/vibeserver/dablogoair?sid=${sv.sid}`;
    if (key) offerAirLogo(key, air);
    // ★ OFF THE AIR FIRST, as before — from the disk when the store already holds this multiplex's picture.
    return held?.src === 'air' ? held.show : air;
  }
  if (key && logoDue(key)) {
    /* ★★★ THREE SOURCES, NOT TWO — the web client's fourth fallback was missing here, and it is the
     *  one that fills most of the gaps. `dabLogoLookup` in main.ts ends with a NAME SEARCH when
     *  RadioDNS has nothing: "provisional, but far better than a blank tile". Without it a station
     *  that carries no logo over the air AND has no RadioDNS entry showed artwork in the browser
     *  and a blank tile in the app — Stuart, 2026-09-11: "the app also seems to be missing some of
     *  the station logos compared to the client too". SOME, because the two chains agree on every
     *  station that does have one of the first two.
     * ★ Identity first, name second, exactly as the browser ranks them: RadioDNS is the
     *   broadcaster's own file for THIS service, a name match is a guess that is usually right. */
    const hex = (n: number, w: number) => n.toString(16).toUpperCase().padStart(w, '0');
    const label = sv.label || '';
    const sid = sv.sid, scids = sv.scids ?? 0, eid = d.eid;
    void resolveLogo(key, [
      { src: 'radiodns', run: async () => {
        if (!(ecc >= 0 && eid)) return null;
        const q = `ecc=${hex(ecc, 2)}&eid=${hex(eid, 4)}&sid=${hex(sid, 4)}&scids=${Math.max(0, scids)}`;
        /* ★★ A DEADLINE. A stalled tunnel accepted the request and said nothing; the promise never settled, and a key
         *  that is still being asked is a key that is never asked again. */
        const ac = new AbortController();
        const t = setTimeout(() => ac.abort(), 12000);
        try {
          // ★★ A stall or a 5xx THROWS (the store retries it in a minute); a clean "none" is null.
          const r = await dabLogoQueue(() => fetch(`${base}/vibeserver/dablogo?${q}`, { signal: ac.signal }));
          if (r.status >= 500) throw new Error(`dablogo ${r.status}`);
          if (!r.ok) return null;
          const j: { logo?: string } | null = await r.json();
          const u = j && typeof j.logo === 'string' && j.logo ? j.logo : '';
          // ★ An absolute third-party URL (the Sony Lite server answers with Global's own) is fetched and kept by the
          //   store itself; a relative one is the server's copy.
          return u ? (u.startsWith('http') ? u : `${base}${u}`) : null;
        } finally { clearTimeout(t); }
      } },
      { src: 'name', run: async () => {
        const nm = tidyStationName(label);
        if (!nm) return null;
        try { return await lookupStationLogo(nm, undefined, receiverIso() || undefined); }
        catch { return null; }
      } },
    ]);
  }
  const known = held?.show ?? peekLogo(key);
  if (known) return known;
  return sv.logoSlide ? withReadAuth(`${base}/vibeserver/dabslide?sid=${sv.sid}`, readAuth) : null;
}

/** ★★ THE SIGNAL PANE OPENS WITH WHO YOU ARE LISTENING TO — the web client's `dabHead`: a large
 *  picture, the name, the codec and the radio text — before the numbers. And OFF THE AIR FIRST: the
 *  slideshow image the service is transmitting (TS 101 499) outranks the RadioDNS file, because it
 *  is what the broadcaster is sending THIS listener right now (cover art, a presenter, a weather
 *  map). The app had no header at all; the slide was only a last-resort row logo. Keyed on the
 *  picture's HASH (`?h=`, dabSlide.ts; `?seq=` from an older server) so a new picture replaces the
 *  old one and an unchanged one is never refetched — the server sends `?h=` immutable, so iOS's URL
 *  cache and Android's Fresco both keep it, and a server restart cannot alias an old cached picture. */
const SignalHead = React.memo(function SignalHead({ d, cur, base, readAuth }: {
  d: DabState; cur: DabState['services'][number] | undefined; base: string; readAuth: string;
}) {
  const { s } = useDecoderStyles(makeStyles);
  const { pick, setDead } = useHeadPicture(d, cur, base, readAuth);
  if (!cur) return null;
  const ann = (d.announce ?? []).filter(a => a.subChId === cur.subch && a.types.length);
  const alarm = ann.some(a => a.alarm);
  const sub = `${cur.codec}${cur.kbps ? ` ${cur.kbps} kbit/s` : ''}`;
  return (
    <View style={s.head}>
      {pick
        ? <Image key={pick} source={{ uri: pick }} style={s.headLogo} resizeMode="contain" {...LOGO_DECODE}
                 onError={() => setDead(pick)} />
        : <View style={s.headLogo} />}
      <View style={{ flex: 1, minWidth: 0 }}>
        <Text style={s.headName} numberOfLines={1}>
          {cur.label || cur.sid.toString(16).toUpperCase()}
          {ann.length ? (alarm ? '  ⚠ ALARM' : '  ● ANN') : ''}
        </Text>
        <Text style={s.headSub} numberOfLines={1}>{sub}</Text>
        {!!d.dls && <Marquee text={d.dls} style={s.headDls} />}
      </View>
    </View>
  );
});

/** The playing service's picture: the slideshow, else the logo off the air, else the looked-up logo — skipping one
 *  that failed to load. Shared by the signal pane's head and the half-open upper panel (ServiceDetail). */
function useHeadPicture(d: DabState, cur: DabState['services'][number] | undefined, base: string, readAuth: string) {
  const logo = useServiceLogo(base, d, cur, readAuth);
  const [dead, setDead] = React.useState<string | null>(null);
  const slide = dabSlideQuery(d.slide) ? withReadAuth(`${base}/vibeserver/dabslide?${dabSlideQuery(d.slide)}`, readAuth) : null;
  const air = cur?.logoAir ? `${base}/vibeserver/dablogoair?sid=${cur.sid}` : null;
  const pick = [slide, air, logo].find(u => !!u && u !== dead) ?? null;
  return { pick, setDead };
}

/**
 * ★★★ THE PLAYING SERVICE, LARGE — the UPPER panel of the half-open BIG box (iPhone Duo; Stuart: "treat the decoder box
 * as 2 halves"). The station list is the lower panel; this is what it is playing: the slideshow (or logo) at the
 * panel's width, the name, codec and bit rate, the whole Dynamic Label wrapped rather than scrolled (there is room),
 * and what DL Plus says it means. Only drawn there — every other layout keeps the list alone.
 */
const ServiceDetail = React.memo(function ServiceDetail({ d, cur, base, readAuth, waiting, maxPic }: {
  d: DabState; cur: DabState['services'][number] | undefined; base: string; readAuth: string; waiting: string;
  /** The picture's largest height — what the panel can spare after the text. */
  maxPic: number;
}) {
  const { s, C } = useDecoderStyles(makeStyles);
  const { pick, setDead } = useHeadPicture(d, cur, base, readAuth);
  if (!cur) {
    return <Text style={s.notice}>{d.services.length ? 'Pick a station below.' : ''}</Text>;
  }
  const ann = (d.announce ?? []).filter(a => a.subChId === cur.subch && a.types.length);
  const alarm = ann.some(a => a.alarm);
  const sub = [cur.codec + (cur.kbps ? ` ${cur.kbps} kbit/s` : ''), cur.prot ?? '',
               cur.pty !== undefined && cur.pty >= 0 ? (DAB_PTY[cur.pty] ?? '') : ''].filter(Boolean).join(' · ');
  const label = waiting || d.dls || '';
  return (
    <View style={s.detail}>
      {pick
        ? <Image key={pick} source={{ uri: pick }} style={[s.detailPic, { maxHeight: maxPic }]} resizeMode="contain"
                 {...LOGO_DECODE} onError={() => setDead(pick)} />
        : null}
      <Text style={s.headName} numberOfLines={2}>
        {cur.label || cur.sid.toString(16).toUpperCase()}
        {ann.length ? (alarm ? '  ⚠ ALARM' : '  ● ANN') : ''}
      </Text>
      <Text style={s.headSub} numberOfLines={1}>{sub}</Text>
      {!!label && <Text style={[s.detailDls, !!waiting && { color: C.selLive }]} numberOfLines={5}>{label}</Text>}
      {!waiting && !!d.dlp && DLP_ORDER.filter(k => d.dlp![k]).slice(0, 4).map(k => (
        <Row key={k} label={k[0].toUpperCase() + k.slice(1)} value={d.dlp![k]} />
      ))}
      {!!d.epgNow && <Row label="On now" value={`${d.epgNow.at} · ${d.epgNow.name}`} />}
    </View>
  );
});

/**
 * ★★★ TEXT THAT IS TOO LONG SCROLLS, AS IT DOES IN THE WEB CLIENT. Stuart, 2026-09-08: "the
 * decoder window in the app needs to mirror the dab window in the web client so anything that
 * needs to scroll will scroll". A Dynamic Label is up to 128 characters and a row is ~30 wide, so
 * truncating it threw away most of the one thing DAB shows that FM cannot.
 *
 * ★ PING-PONG, NOT A CIRCULAR TICKER: the browser's ticker needs a duplicated copy of the text and
 *   a measured gap; on the native driver a two-way sweep with a pause at each end reads the same
 *   and costs one transform. It only animates when the text is actually wider than its box — a
 *   label that fits sits still, exactly like the browser's `dls` span.
 * ★ Restarts only when its own TEXT changes (the key), not on every `dab` message: the list is
 *   re-rendered every second, and a marquee that restarted with it "scrolls for a second then
 *   resets" — the browser's own fault, 2026-09-07.
 */
type Span = { y: number; h: number };
/** Where a line's row is and what part of the list shows (content dp) — a row scrolled out of view does not animate. */
type InView = { box: SharedValue<Span>; view: SharedValue<Span> };
/* ★★★ 12-20 ONLY A LINE THAT OVERRUNS CARRIES THE SWEEP. Every line had its own animated style, and each of them is worked out again
 *  on every tick of the shared clock — some 40 on the SIGNAL pane, two or three a station on a 30-station list — to answer "0". */
const Sweep = React.memo(function Sweep({ text, over, inView, children }: { text: string; over: number; inView?: InView; children: React.ReactNode }) {
  /* ★★★ ON THE SHARED CLOCK (marqueeClock.ts; the UI thread, so React's re-renders cannot stop it): the line's place is a
   *  function of the time since it began, worked out on the frames the clock runs — and held still while its row is out of view.
   *  ★ The same line with another figure keeps its sweep (marqueeHold.ts). */
  const t0 = useSharedValue(0), span = useSharedValue(0);
  const run = React.useRef<{ shape: string; over: number } | null>(null);
  React.useEffect(() => {
    const shape = marqueeShape(text);
    if (marqueeHold(run.current, shape, over)) return;
    run.current = { shape, over };
    runOnUI((o: number) => { 'worklet'; t0.value = marqueeNow.value; span.value = o; })(over);
  }, [over, text, t0, span]);
  React.useEffect(() => { marqueeMoving(true); return () => marqueeMoving(false); }, []);
  const anim = useAnimatedStyle(() => {
    if (!(span.value > 0)) return { transform: [{ translateX: 0 }] };
    if (inView && (inView.view.value.h > 0) && (inView.box.value.y > inView.view.value.y + inView.view.value.h
        || inView.box.value.y + inView.box.value.h < inView.view.value.y)) return { transform: [{ translateX: 0 }] };
    return { transform: [{ translateX: marqueeAt(marqueeNow.value - t0.value, span.value) }] };
  });
  return <Reanimated.View style={[{ flexDirection: 'row' }, anim]}>{children}</Reanimated.View>;
});
const Marquee = React.memo(function Marquee({ text, style, inView }: { text: string; style: object; inView?: InView }) {
  const [boxW, setBoxW] = React.useState(0);
  const [textW, setTextW] = React.useState(0);
  const over = boxW ? textW - boxW : 0;
  const line = (
    <Text style={style} numberOfLines={1}
          onLayout={e => setTextW(e.nativeEvent.layout.width)}>{text}</Text>
  );
  return (
    // ★★ showsVerticalScrollIndicator={false} TOO (2026-11-20, the Mac app with a mouse attached: macOS's classic,
    //    always-visible scroll bars drew a small dark VERTICAL track at the end of every row of the DAB panel).
    // ★★★ A HORIZONTAL SCROLLVIEW, NOT A VIEW — the one container Yoga measures unconstrained, so
    //     the text takes its natural width and textW really exceeds boxW (measured on the Xcover
    //     three times before this was found). Scrolling is disabled; the transform moves it.
    <ScrollView horizontal showsVerticalScrollIndicator={false} scrollEnabled={false} showsHorizontalScrollIndicator={false}
                style={{ flex: 1 }} contentContainerStyle={{ flexGrow: 0 }}
                onLayout={e => setBoxW(e.nativeEvent.layout.width)}>
      {over > 4 ? <Sweep text={text} over={over} inView={inView}>{line}</Sweep>
                : <View style={{ flexDirection: 'row' }}>{line}</View>}
    </ScrollView>
  );
});
/** ★ 12-20 a figure this short fits the value column on every screen: plain text, nothing to measure. (The SIGNAL pane has some 20
 *  that change with every report, each a scroll view, two measurements and a second render.) */
const FITS_CHARS = 14;

/** One service row's picture, or the space where it would be — a list whose rows change width as
 *  logos land is worse than one with none, so the box is always there. */
const SvcLogo = React.memo(function SvcLogo({ uri, big }: { uri: string | null; big?: boolean }) {
  const { s } = useDecoderStyles(makeStyles);
  const [dead, setDead] = React.useState(false);
  React.useEffect(() => { setDead(false); }, [uri]);
  const st = big ? s.logoBoxOn : s.logoBox;   // ★★ 12-12 the tuned row's logo is bigger
  if (!uri || dead) return <View style={st} />;
  return (
    <Image source={{ uri }} style={st} resizeMode="contain" {...LOGO_DECODE}
           /* ★ A URL that resolves is not a picture that loads — the RDS panel learned this first.
            *  A logo that fails is dropped rather than left as a broken tile. */
           onError={() => { setDead(true); forgetShownLogo(uri); }} />
  );
});

/**
 * ★★★ THE TUNED ROW EXPANDS DOWN WITH ITS PROGRAMME (Stuart, 12-12) — the web's dabNowRowPaint, on the same rules
 * (src/services/dabNowRow.ts: the multiplex first — slideshow, then the SPI schedule — then RadioVIS relayed by the
 * server; opens after ~3 s steady, closes only after ~2 min without, a new picture/text replaces the old in place, a
 * retune starts closed). The part SLIDES open under the logo and RadioText: the programme picture, then one more line
 * that scrolls like the RadioText. MOTION EFFECTS off (or the OS's reduce-motion until picked): no slide, a crossfade.
 */
const NowRowExpand = React.memo(function NowRowExpand({ view }: { view: DabRowView }) {
  const { s, C } = useDecoderStyles(makeStyles);
  const motion = useMotionEffects();
  // the last thing shown stays drawn while the part closes over it
  const last = React.useRef<DabProgInfo | null>(null);
  if (view.shown) last.current = view.shown;
  const shown = view.shown ?? last.current;
  const [h, setH] = React.useState(0);
  const hv = useSharedValue(0);
  React.useEffect(() => {
    const to = view.open ? h : 0;
    hv.value = motion ? withTiming(to, { duration: 450, easing: REasing.out(REasing.cubic) }) : to;
  }, [view.open, h, motion, hv]);
  const boxStyle = useAnimatedStyle(() => ({ height: hv.value }));
  if (!shown) return null;
  return (
    <Reanimated.View style={[{ overflow: 'hidden', alignSelf: 'stretch' }, boxStyle]}>
      {/* measured at its natural height whatever the box is doing */}
      <View style={{ position: 'absolute', left: 0, right: 0, top: 0 }} onLayout={e => setH(e.nativeEvent.layout.height)}>
        <ProgPic uri={shown.img} motion={motion} />
        {!!shown.text && (
          <View style={s.progTx}>
            {!!dabProgSourceLabel(shown.textSrc) && <Text style={s.progSrc}>{dabProgSourceLabel(shown.textSrc)}</Text>}
            <Marquee text={shown.text} style={[s.svcDls, s.svcDlsOn, { color: C.value }]} />
          </View>
        )}
      </View>
    </Reanimated.View>
  );
});

/** The programme picture: fetched first, then the old one leaves moving right → left and the new one comes in FROM the
 *  left (the web's transition — the TEF box's, on its side). Motion off: a crossfade. A picture that will not load is
 *  never swapped in; the last good one stays. */
const PROG_W = 240;
const ProgPic = React.memo(function ProgPic({ uri, motion }: { uri: string; motion: boolean }) {
  const { s } = useDecoderStyles(makeStyles);
  const [shown, setShown] = useState('');
  const [ar, setAr] = useState(4 / 3);
  const x = useRef(new Animated.Value(0)).current;
  const op = useRef(new Animated.Value(1)).current;
  const busy = useRef(false);
  const [tick, setTick] = useState(0);   // re-check after a swap finished, in case the wanted picture moved on meanwhile
  useEffect(() => {
    if (uri === shown || busy.current) return;
    busy.current = true;
    const done = () => { busy.current = false; setTick(t => t + 1); };
    const enter = () => {
      if (!uri) { setShown(''); done(); return; }
      Image.prefetch(uri).then((ok) => {
        if (!ok) { done(); return; }
        x.setValue(motion ? -PROG_W * 1.05 : 0); op.setValue(0);
        setShown(uri);
        Animated.parallel([
          Animated.timing(x, { toValue: 0, duration: motion ? 600 : 1, easing: Easing.out(Easing.cubic), useNativeDriver: true }),
          Animated.timing(op, { toValue: 1, duration: motion ? 600 : 300, useNativeDriver: true }),
        ]).start(done);
      }).catch(done);
    };
    if (!shown) { enter(); return; }
    Animated.parallel([
      Animated.timing(x, { toValue: motion ? -PROG_W * 1.05 : 0, duration: motion ? 600 : 1, easing: Easing.in(Easing.cubic), useNativeDriver: true }),
      Animated.timing(op, { toValue: 0, duration: motion ? 600 : 300, useNativeDriver: true }),
    ]).start(enter);
  }, [uri, shown, tick, motion]);   // eslint-disable-line react-hooks/exhaustive-deps
  if (!shown) return null;
  return (
    <View style={[s.progPic, { width: PROG_W, height: Math.round(PROG_W / ar) }]} accessibilityLabel="Programme image">
      <Animated.View style={{ transform: [{ translateX: x }], opacity: op }}>
        <Image source={{ uri: shown }} style={{ width: PROG_W, height: Math.round(PROG_W / ar) }} resizeMode="contain"
               onLoad={(e) => { const src = e?.nativeEvent?.source; if (src && src.width > 0 && src.height > 0) setAr(Math.max(1, Math.min(2.4, src.width / src.height))); }} />
      </Animated.View>
    </View>
  );
});

/**
 * ★★★ EVERY SERVICE'S OWN LIVE TEXT, ON EVERY ROW — WHICH IS THE FEATURE, not a detail of it.
 * Stuart, 2026-09-08: "our full ensemble radio text is a huge boost none of the others do which is
 * cool", and, when this panel shipped without it: "the simultaneous radio text from all stations on
 * an ensemble is missing too". A DAB receiver decodes ONE service; we decode the whole multiplex's
 * X-PAD, so this list shows what twenty stations are playing AT ONCE. Drawing it only for the
 * tuned service threw away the one thing no other receiver can do.
 * ★ `sv.dls` is per service and already gated (dabTypes.parseDabMessage); `d.dls` is the tuned
 *   one's and is the fallback for the row that is playing, since the server sends it there.
 */
/** ★★★ 12-20 A ROW IS DRAWN AGAIN ONLY WHEN SOMETHING ON IT CHANGED. Every report is a new `d`, so all thirty rows of 11A were rebuilt
 *  twice a second (~100 ms of JavaScript each time on the G35). The tuned row follows every report; another row takes from `d` only
 *  what is compared here. `beat` moves every 30 s: a logo lookup that failed is retried when its row is drawn. */
function sameServiceRow(a: ServiceRowProps, b: ServiceRowProps): boolean {
  if (!sameServiceShown(a.sv, b.sv)) return false;
  if (a.beat !== b.beat || a.base !== b.base || a.readAuth !== b.readAuth || a.waiting !== b.waiting || a.focused !== b.focused
      || a.ring !== b.ring || a.prog !== b.prog || a.onPick !== b.onPick || a.onY !== b.onY || a.view !== b.view) return false;
  return sameForService(a.d, b.d, b.sv);
}

type ServiceRowProps = {
  sv: DabState['services'][number]; d: DabState; base: string; readAuth: string; onPick: (sid: number) => void;
  beat: number;
  /** The part of the list that shows (the rows out of it hold their text still). */
  view?: SharedValue<Span>;
  /** ★★ 12-12 the tuned row's programme part (DabRowFlap's view) — given to the tuned row only. */
  prog?: DabRowView;
  /** ★ The pad / keyboard highlight (the box has the keys — see DabPanel). */
  focused?: boolean; ring?: string;
  /** Its y in the list, for scrolling the highlight into view. */
  onY?: (sid: number, y: number) => void;
  /** The "tuning in" line, shown in this row's live-text slot while it is the picked station. */
  waiting?: string;
};
const ServiceRow = React.memo(function ServiceRow({ sv, d, base, readAuth, onPick, waiting, focused, ring, onY, prog, view }: ServiceRowProps) {
  const { s, C } = useDecoderStyles(makeStyles);
  const box = useSharedValue<Span>({ y: 0, h: 0 });
  const inView = useMemo(() => (view ? { box, view } : undefined), [box, view]);
  const active = sv.sid === d.sid;
  const logo = useServiceLogo(base, d, sv, readAuth);
  const text = (active && waiting) || sv.dls || (active ? d.dls : '') || '';
  /* ★ THE ANNOUNCEMENT LAMP — a car's TA indicator with TA SWITCHING OFF. Stuart: "dont auto tune
   *  but if we can show the signal being recieved that would be good. Like in a car with TA off."
   *  We never retune to it: on a shared VFO one listener's traffic flash drags everybody else off
   *  the station they chose. */
  const ann = (d.announce ?? []).filter(a => a.subChId === sv.subch && a.types.length);
  /* ★★ V12 beta83 ONLY WITH OWN STATIONS ON (Stuart, 2026-11-18: a server with them off showed "▶ 2", he took it for
   *  multi-station, picked another and the "▶ 2" moved with him — the station was everyone's). Off, there is one station
   *  for the whole dial and the count says nothing a listener can act on. */
  const listening = d.own?.on ? ((d.playing ?? []).find(p => p.sid === sv.sid)?.n ?? 0) : 0;
  const alarm = ann.some(a => a.alarm);
  return (
    <TouchableOpacity /* nav-registered: DabPanel's list (focused prop) */ onPress={() => onPick(sv.sid)} style={[s.svcOuter, active && s.svcActive]} activeOpacity={0.7}
                      onLayout={(e) => { const { y, height } = e.nativeEvent.layout; box.value = { y, h: height }; onY?.(sv.sid, y); }}>
     {/* ★★ 12-12 THE TUNED ROW IS LARGER (Stuart): a bigger logo and name, its RadioText easier to read — in line with the
         others and scrolling off like any row; it only grows. Its programme part opens UNDER it (NowRowExpand). */}
     <View style={s.svc}>
      <SvcLogo uri={logo} big={active} />
      <View style={{ flex: 1 }}>
        {/* ★ GREEN for the station that is playing — the browser's `.dabSvc.on` — because gold on
            gold did not stand out (Stuart: "the highlighted station being green to stand out").
            ★★ A MEANING, not the look (2026-10-12): WHITE when the text colour is green (selectedFor). */}
        <Text style={[s.svcName, active && s.svcNameOn, active && { color: C.sel }]} numberOfLines={1}>
          {sv.label || sv.sid.toString(16).toUpperCase()}
          {ann.length ? (alarm ? '  ⚠ ALARM' : '  ● ANN') : ''}
        </Text>
        {!!text && <Marquee inView={inView} text={text} style={[s.svcDls, active && s.svcDlsOn, active && { color: C.selLive }]} />}
      </View>
      {/* ★★ V12 OWN STATION: "▶ 2" — this service is playing on the radio for two listeners (the server's `playing`), so
          joining one is obvious. Absent on an older server. */}
      {listening > 0 && <Text style={s.svcCodec}>{'\u25B6 '}{listening}{'  '}</Text>}
      <Text style={s.svcCodec}>{sv.codec}{sv.kbps ? ` ${sv.kbps}k` : ''}</Text>
     </View>
      {active && !!prog && <NowRowExpand view={prog} />}
      <NavRing on={!!focused} color={ring ?? '#fff'} radius={6} />
    </TouchableOpacity>
  );
}, sameServiceRow);

/** ★ The transmitter memory — one per multiplex, cleared on a block change. Mirrors dabTxRemember
 *  in the web client, and for the same reason: a line that appears and disappears with the SNR
 *  makes everything under it jump. */
type DabTx = NonNullable<DabState['tii']>[number];
const txSeen = new Map<string, { t: DabTx; order: number }>();
let txChannel = '';
let txOrder = 0;
function rememberTransmitters(d: DabState): Array<{ t: DabTx; lost: boolean }> {
  /* ★★★ THE SERVER KEEPS THE LIST (2026-11-15, the Almere B210's forty "signal lost" lines — vibe_dab_tii.h TiiTrack).
   *  A server that sends `tiiHeld` confirms a code before listing it, holds it "signal lost" and removes it after five
   *  minutes unseen: drawn as sent, in its order (`o`), candidates last, nothing remembered here. An older server
   *  sends `tii` alone, and the memory below still applies to it. */
  if (d.tiiHeld) {
    txSeen.clear(); txChannel = d.channel;
    const key = (t: DabTx) => (t.c === 2 ? 1e6 : 0) + (t.o ?? 0);
    return [...(d.tii ?? []).map(t => ({ t, lost: false })), ...d.tiiHeld.map(t => ({ t, lost: true }))]
      .sort((a, b) => key(a.t) - key(b.t));
  }
  if (d.channel !== txChannel) { txSeen.clear(); txChannel = d.channel; }
  /* ★ A CANDIDATE (c 2: one of several on a shared Sub Id, no directory to choose by) is shown while it
   *  is offered and never remembered — a "signal lost" line for a guess would be clutter. Same in
   *  dabTxRemember (web). */
  for (const t of d.tii ?? []) {
    if (t.c === 2) continue;
    const k = `${t.main}/${t.sub}`;
    const e = txSeen.get(k);
    if (e) e.t = t; else txSeen.set(k, { t, order: txOrder++ });
  }
  const live = new Set((d.tii ?? []).map(t => `${t.main}/${t.sub}`));
  return [...txSeen.values()].sort((a, b) => a.order - b.order)
    .map(e => ({ t: e.t, lost: !live.has(`${e.t.main}/${e.t.sub}`) }))
    .concat((d.tii ?? []).filter(t => t.c === 2).map(t => ({ t, lost: false })));
}

export interface DabPanelProps {
  /** The last `dab` message, or null while the server has not sent one (starting, or off). */
  d: DabState | null;
  /** ★★★ b101 the RTL DAB AGC's readout ("gain 8.7→20.7 dB · lock FIC 1.2 s · audio 2.9 s" — utils/dabAgc.ts) and when it
   *  came (ms). Shown in SIGNAL under the error rate only while fresh (≤ 6 s, the web's rule); '' = the server sends none
   *  (another tuner or radio, an older server) and there is no row. */
  agcText?: string; agcAt?: number;
  /** The server's refusal, when it could not start DAB at all. An explanation, not an error. */
  error?: string;
  /** Index into DAB_BLOCKS of the block being decoded or asked for. */
  blockIndex: number;
  /* ★ No onBlock any more: the block is stepped by the MAIN tuning arrows, the drum and the
   *  lock-screen skip, all in SDRScreen. A prop nothing reads is the "written and never read"
   *  trap this repo keeps finding — so it is gone rather than left for later. */
  onService: (sid: number) => void;
  /** ★★ 12-14 the radio's gain loop (the web's hwAgcOn / hwGainChangedAt): whether an AGC is running and the gain it
   *  reports now (tenths of dB). The "Tuning in" line waits for it to settle (2 s unmoved) and says so, and a pick is
   *  only re-sent once it has. Absent = no AGC known: settled. */
  gainAuto?: boolean;
  gainTenthDb?: number;
  /** The logo of the service that is PLAYING, as it resolves — for the OS Now Playing card. */
  onActiveLogo?: (uri: string | null) => void;
  /** Date.now() of the last audio packet the app received, read on demand — for the "tuning in"
   *  line: a picked station stays marked as loading until sound has arrived SINCE the press. */
  lastAudioAt?: () => number;
  /** Date.now() when the current unbroken run of audio packets began (see SDRScreen). */
  audioRunStartAt?: () => number;
  /** Close the WINDOW and leave DAB running — the X. See onExit for the other one. */
  /* ★ No onClose: the ✕ is gone (see the header), so nothing closes this window while DAB is running —
   *  EXIT DAB leaves the mode and the window together. A prop nothing uses is the dead shape this project
   *  keeps paying for. */
  /** ★★★ TWO DOORS, AND THE DIFFERENCE MATTERS. Stuart, 2026-09-08: "the X button on the decoder
   *  box closes the decoder but leaves DAB active but when you press DAB again from the
   *  demodulator menu it deactivates DAB fully rather than restore the box." Closing a window and
   *  leaving a mode are different intentions and now have different controls. */
  onExit: () => void;
  /** ★★ V12 DAB ONLY: EXIT DAB removed and the box says why once (the server's `dabOnly`, or an older server's blocked modes). */
  dabOnly?: boolean;
  /** ★ The Signal pane opened / closed — the server sends the constellation + impulse response only while it is
   *  open (dab=2, src/services/dabAssemble.ts). Optional: a host that does not pass it changes nothing. */
  onSignalPane?: (open: boolean) => void;
  bottomOffset: number;
  /** BIG/SMALL — the same control the browser's window and the RDS analyser have, and equally
   *  just a height. Stuart: "the big/small button is missing". */
  tall: boolean;
  onTall: (v: boolean) => void;
  /** ★ On a short portrait window (SDRScreen boxTopLimit): the y the box may reach up to — it then FILLS
   *  the room down to the controls, and BIG / SMALL go (there is nothing bigger to offer). */
  topLimit?: number;
  /** ★ BIG's ceiling: just below the status row (SDRScreen boxTopSafe) — the health / time cards tuck away now
   *  (EdgeChip), so BIG no longer has to stop short of them. */
  topSafe?: number;
  /** ★ Bookmarks filtered to the DAB stations this receiver has learned — the web's `dabBm`. */
  onBookmarks?: () => void;
  /** The receiver's own base URL — logos are fetched FROM the server we are listening to, which is
   *  the only thing that holds this multiplex's carousel. */
  base: string;
  /** ★ The PIN proof for /vibeserver/dabslide, which a PIN-locked server now requires (the
   *  socket's auth suffix; withReadAuth lifts the PIN pair out of it). '' on an open server. */
  readAuth?: string;
  /** ★★ V12: THE DAB BAND SCAN (M7EIW, 2026-10-26). `scanOk` = the server's hwinfo `dabScan` for this socket (a single-
   *  user radio, or the admin) — the SCAN key is not drawn without it (Stuart: "on shared user servers I won't enable
   *  scanning"). `scan` = the last `dab_scan`; onScan starts/stops; onScanTune tunes a found block (and service). */
  scanOk?: boolean;
  scan?: DabScanState | null;
  onScan?: (on: boolean) => void;
  onScanTune?: (channel: number, sid?: number) => void;
  /** ★★ V12 2026-11-04: may a row of the list TUNE for this listener (dabScanMayTune)? false = the list is read-only. */
  scanMayTune?: boolean;
}

/** ★★★ 12-20 the panel on the live reports: each one redraws this box, not the screen around it (dabLive.ts). */
export function DabPanelLive({ live, ...p }: Omit<DabPanelProps, 'd'> & { live: DabLive }) {
  const d = React.useSyncExternalStore(live.subscribe, live.get, live.get);
  return <DabPanel {...p} d={d} />;
}

export default function DabPanel(p: DabPanelProps) {
  const { s, C } = useDecoderStyles(makeStyles);
  const [pane, setPane] = React.useState<'stations' | 'signal' | 'scan'>('stations');
  const [scanOpen, setScanOpen] = React.useState<Set<string>>(() => new Set());
  const { height: winH, width: winW } = useWindowDimensions();
  const dtk = useDecoderTokens();
  /* ★★★ THE PANEL MUST NOT GROW UP INTO THE TOP CHIPS, AND THE REASON IS TOUCH, NOT LOOKS.
   *  A full multiplex is ~20 services, which made the panel tall enough to reach the "Servers"
   *  chip, the session timer and the listener count — and those are drawn ABOVE it and swallow
   *  every touch that lands on them. The header ended up underneath: SIGNAL and EXIT DAB rendered
   *  perfectly and did nothing at all (measured on the Xcover on 11A, 2026-09-08, where the taps
   *  fell through to the list instead).
   *  ★ So the BODY is capped to what is left after the chips, and the list scrolls inside it. */
  /* ★ 280 px of headroom on a PHONE, not 190: the tall box grows upward from the bottom, and on
   *  the iPhone its header rode over the GUARANTEED TIME card top-right (Stuart's screenshot,
   *  2026-09-14 23:52). The card sits below the server name, itself below the safe area; 280
   *  clears it on every notched phone. Tablets and the Mac keep the tighter reserve. */
  const tallBody = Math.max(140, winH - p.bottomOffset - (winW < 500 ? 280 : 190));
  /* ★★ BIG ONLY WHERE IT IS BIGGER (Stuart, 2026-10-03, the SE in Display Zoom: "remove the option for Big
   *  since big and small take the full screen"). There, BIG's body came out at its 140 floor — SMALLER than
   *  SMALL's 230 — so the key did nothing useful and pushed EXIT DAB off the header. Offered only when BIG
   *  gains at least 80 pt; otherwise the box is SMALL and the key is not drawn (a saved BIG comes back by
   *  itself on a bigger window). */
  const fitBody = p.topLimit != null
    ? Math.max(100, winH - p.bottomOffset - p.topLimit - 46 - decoderBodyInset(dtk)) : 0;
  // ★ BIG back on every box (Stuart, 2026-10-03: "may as well restore it to the DAB box too") — up to the status row.
  const bigBody = p.topSafe != null
    ? Math.max(140, winH - p.bottomOffset - p.topSafe - 46 - decoderBodyInset(dtk)) : tallBody;
  const smallBody = p.topLimit != null ? fitBody : 230;
  /* ★★★ HALF-OPEN (iPhone Duo): BIG is the two-panel box — header + the playing service (or the SIGNAL pane) above
   *  the fold, the station list below it (DecoderShell, useDecoderSplit). Offered whenever the split is. */
  const split = useDecoderSplit();
  const bigUseful = split ? true : bigBody >= smallBody + 40;
  const tall = p.tall && bigUseful;
  const splitOn = tall && !!split;
  const maxBody = tall ? bigBody : smallBody;
  const d = p.d;
  const cur = d ? d.services.find(x => x.sid === d.sid) : undefined;
  /* ★★ 12-12 THE TUNED ROW'S PROGRAMME PART — stepped once per report (a new `d`), on the shared rules (dabNowRow.ts).
   *  Images only for the tuned station: the slideshow is the playing service's, the schedule's picture by name from the
   *  multiplex's carousel, RadioVIS as the server relays it. */
  const rowFlap = useRef<DabRowFlap | null>(null);
  if (!rowFlap.current) rowFlap.current = new DabRowFlap();
  const rowView = useMemo<DabRowView>(() => {
    if (!d) { rowFlap.current!.reset(); return { open: false, shown: null }; }
    const tuned = d.services.find(x => x.sid === d.sid);
    let info: DabProgInfo | null = null;
    if (tuned && d.locked) {
      const q = dabSlideQuery(d.slide);
      const slideUrl = q ? withReadAuth(`${p.base}/vibeserver/dabslide?${q}`, p.readAuth ?? '') : '';
      const gi = d.epgNow?.img ?? '';
      const guideImgUrl = !gi ? '' : /^https?:\/\//i.test(gi) ? gi
        : withReadAuth(`${p.base}/vibeserver/dabmot?name=${encodeURIComponent(gi)}`, p.readAuth ?? '');
      info = dabChooseProg({ slideUrl, guide: d.epgNow ?? null, guideImgUrl, vis: d.prog ?? null, dls: d.dls });
    }
    return rowFlap.current!.step(Date.now(), tuned ? `${d.eid}|${tuned.sid}` : '', info);
  }, [d, p.base, p.readAuth]);
  const txLines = useMemo(() => (d ? rememberTransmitters(d) : []), [d]);
  const noDecoder = !!d && (d.sfTried ?? 0) > 0 && d.aacServerSide === false;
  /* ★★ SAY WE HAVE NOT GIVEN UP — mirror of the web client's line. A service can take a good few
   *  seconds to start, even on the same multiplex (AGC settling, re-lock, decoder priming, the
   *  sample-rate clock), and a picked station with a silent radio reads as broken (Stuart,
   *  2026-09-10). Shown from the press until audio has arrived at least 400 ms AFTER it — the old
   *  station's buffered tail drains for a moment and must not clear it. This panel re-renders on
   *  every DAB state update (about once a second), which is what makes the seconds count. */
  const [pickedAt, setPickedAt] = useState(0);
  const pcm = useRef({ last: -1, roseAt: 0, runStart: 0 });
  /* ★★★ RE-ARM THE RUN TRACKER, NOT JUST THE CLOCK — the half of the web client's click handler
   *  that did not get copied across. `runStart` below only advances when the PCM counter has
   *  PAUSED for more than 1.5 s, so on a stream that is already decoding — a shared VFO playing
   *  DAB, or simply switching service inside a multiplex you are already listening to — there is
   *  no pause, `runStart` keeps its old value, and `runStart >= pickedAt` is never true again.
   *  `decoderFlowing` then stays false for ever and the "Tuning in" line sticks while the station
   *  plays perfectly (Stuart, 2026-09-11: "the DAB station connection text works perfect on the web
   *  client but in the app it gets stuck even though the station is connected and playing the audio
   *  perfectly").
   *  ★★ The browser does exactly this on its own row click — `dabPcmRunStart = 0; dabPcmRoseAt = 0`
   *     — which is what makes the next rise start a FRESH run (now - 0 is always > 1500). The gate
   *     was mirrored from it faithfully; the two lines that arm the gate were left behind.
   *  ★ `last` is deliberately NOT reset, matching the browser: clearing it would make the next
   *    report a first sighting with no rise to detect, costing a whole second before the run can
   *    even begin. */
  /* ★★ 12-14 A PICK THAT NEVER STARTED (the web's fae969beb, Stuart 12-12: Asian Network "sat waiting for audio to start
   *  for 20 seconds before I clicked it again and it started straight away"; the server sent 16 s of silence on a clean
   *  lock). The decoder has produced nothing 6 s after a pick with the gain settled: the same pick is sent again, ONCE —
   *  what the second tap did. Not while the gain settles (a weak or new multiplex), never more than once per tap.
   *  Client-only: the server's DAB path is untouched (the RTL DAB path rule). */
  const repick = useRef({ sid: 0, n: 0 });
  const pick = (sid: number) => {
    pcm.current.runStart = 0; pcm.current.roseAt = 0;
    repick.current = { sid, n: 0 };
    setPickedAt(Date.now());
    p.onService(sid);
  };
  const pickNow = useRef(pick); pickNow.current = pick;
  const onPick = React.useCallback((sid: number) => pickNow.current(sid), []);
  const rowBeat = Math.floor(Date.now() / 30000);
  const listView = useSharedValue<Span>({ y: 0, h: 0 });
  const listH = useRef(0), listY = useRef(0);
  const listProps = {
    scrollEventThrottle: 100,
    onLayout: (e: { nativeEvent: { layout: { height: number } } }) => { listH.current = e.nativeEvent.layout.height; listView.value = { y: listY.current, h: listH.current }; },
    onScroll: (e: { nativeEvent: { contentOffset: { y: number } } }) => { listY.current = e.nativeEvent.contentOffset.y; listView.value = { y: listY.current, h: listH.current }; },
  };
  /** The gain has settled: no AGC, or the reported gain has not moved for 2 s (the web's gainSettled). */
  const gainMoved = useRef({ v: NaN, at: 0 });
  if (p.gainTenthDb !== undefined && p.gainTenthDb !== gainMoved.current.v) gainMoved.current = { v: p.gainTenthDb, at: Date.now() };
  const gainSettled = !p.gainAuto || Date.now() - gainMoved.current.at > 2000;
  // ★ TWO THINGS, BOTH TRUE, mirror of the web client: (1) the DECODER's PCM counter has been
  //   climbing for a second (the digital flow — "like the advanced analysis", Stuart), and (2) a
  //   sustained second of audio packets whose run began after the press. A start-up flash then
  //   silence never reaches a second on either, so the line stays up through it.
  {
    const v = typeof d?.pcmPushed === 'number' ? d.pcmPushed : -1, now = Date.now();
    if (v >= 0 && v !== pcm.current.last) {
      /* ★ 3000 ms between rises before it counts as a NEW run (the web uses 1500). The phone
       *  receives DAB state less often than the browser and a report that is late by a few hundred
       *  ms restarted the run on every rise, so "waiting for the decoder to run clean" never
       *  cleared on a playing station (iPhone, 2026-09-14 23:52). A real stall is seconds. */
      if (pcm.current.last >= 0 && v > pcm.current.last) { if (now - pcm.current.roseAt > 3000) pcm.current.runStart = now; pcm.current.roseAt = now; }
      pcm.current.last = v;
    }
  }
  const decoderFlowing = pcm.current.runStart >= pickedAt && pcm.current.roseAt >= pickedAt + 400
    && pcm.current.roseAt - pcm.current.runStart >= 1000 && Date.now() - pcm.current.roseAt < 3500;
  /* ★★★ AND THIS IS WHY THE APP NEVER SETTLED. Stuart, 2026-09-13: "its rare on the browser by
   *     the way, but the app never seems to settle."
   *
   *  It demanded an audio run that BEGAN after the press — and a new run only begins after a gap
   *  in the audio. On a same-multiplex service switch the app's native jitter buffer does not drop
   *  out at all, so no gap occurs, so `runStart` stays OLDER than the press and this could never
   *  become true. The line then sat there for ever, at 336 s on BBC Radio 1 with the audio
   *  perfect: "the audio has been perfect and it settled after the usual 3-4 seconds."
   *
   *  ★★★ THE TEST REWARDED THE WORSE AUDIO PIPELINE. The browser usually stutters briefly on a
   *      switch, and that accidental gap armed the condition; the app, whose audio is better, never
   *      armed it. A receiver that played flawlessly was the one that looked broken — which is why
   *      this read as an app bug rather than as a condition nothing could satisfy.
   *
   *  ★ Novelty is not this test's job: `decoderFlowing` above already proves the NEW service is
   *    producing samples after the press (runStart >= pickedAt, a full second of rises, seen
   *    recently). All that is left here is whether output is actually reaching the listener — so
   *    ask about NOW, not about a beginning.
   *  ★★ SAME FAULT, TWO READERS — the web client carried the identical condition and is fixed with
   *     it (AGENTS.md). The 2026-09-11 round fixed the DECODER counters in both and left the AUDIO
   *     run, in both, with this dependency. */
  const runStart = p.audioRunStartAt?.() ?? 0, lastPkt = p.lastAudioAt?.() ?? 0;
  const audioClean = lastPkt > 0 && lastPkt - runStart >= 1000 && Date.now() - lastPkt < 1500;
  const heardSincePick = pickedAt > 0 && gainSettled && decoderFlowing && audioClean;
  if (heardSincePick && pickedAt > 0) { repick.current.sid = 0; setTimeout(() => setPickedAt(0), 0); }
  const waitingSecs = (!!d && d.locked && !!d.sid && pickedAt > 0 && !heardSincePick)
    ? Math.floor((Date.now() - pickedAt) / 1000) : -1;
  // ★ In the STATION'S live-text line (the marquee), not a notice above the list — the header and
  //   a notice are both too squashed on a phone; the radio text comes back when the audio does.
  const why = !gainSettled ? 'waiting for the gain to settle'
            : !decoderFlowing ? 'waiting for the decoder to run clean' : 'waiting for the audio to run clean';
  const wantRepick = waitingSecs >= 6 && repick.current.sid > 0 && repick.current.n === 0 && gainSettled && !decoderFlowing;
  useEffect(() => {
    if (!wantRepick) return;
    repick.current.n = 1;
    console.info(`[DAB] no audio 6 s after picking ${repick.current.sid.toString(16)} — asking again`);
    p.onService(repick.current.sid);
  });   // eslint-disable-line react-hooks/exhaustive-deps
  const waitingText = waitingSecs < 0 ? '' : waitingSecs < 30
    ? `Tuning in — ${why}… ${waitingSecs}s`
    : `Still tuning in (${waitingSecs}s) — ${why}; a weak multiplex can take a while and the decoder has not given up`;

  /* ★ The pane resets to STATIONS when the ENSEMBLE changes, as the browser's does: a new
   *  multiplex means a new list, and leaving the reader on a signal pane full of the last one's
   *  numbers is how a stale reading gets believed. */
  const eid = d?.eid ?? -1;
  // ★ …except the SCAN pane: a scan walks every block, so the ensemble changes under it on purpose.
  React.useEffect(() => { setPane((pp) => (pp === 'scan' ? pp : 'stations')); }, [eid]);
  // ★ A scan this listener did not start in this panel (a reconnect mid-scan) still gets its pane while it runs.
  const scanRunning = !!p.scan?.running;
  React.useEffect(() => { if (scanRunning && p.scanOk) setPane('scan'); }, [scanRunning, p.scanOk]);
  // ★ Tell the host when the scopes are on screen, and that they are not once this panel goes.
  const onSignalPane = p.onSignalPane;
  React.useEffect(() => { onSignalPane?.(pane === 'signal'); }, [pane, onSignalPane]);
  React.useEffect(() => () => { onSignalPane?.(false); }, [onSignalPane]);
  // ★ The playing service's artwork, for the lock-screen card — same three sources as its row.
  const activeSv = d ? d.services.find(x => x.sid === d.sid) : undefined;
  const activeLogo = useServiceLogo(p.base, d, activeSv, p.readAuth ?? '');
  React.useEffect(() => { p.onActiveLogo?.(activeLogo); }, [activeLogo]);   // eslint-disable-line react-hooks/exhaustive-deps

  const block = p.blockIndex >= 0 ? DAB_BLOCKS[p.blockIndex] : undefined;
  const muxTitle = d?.label || (d && !d.locked ? 'searching…' : block ? block.name : DASH);

  // ── THE DAB BOX BY PAD AND KEYBOARD (controller audit group B, 2026-10-20) ─────────────────────────────────────
  // ★★ It opens by itself on entering DAB and had no keys at all: the service rows, STATIONS/SIGNAL, BIG, ★ and
  //    EXIT DAB were unreachable and Back did nothing. It now behaves as the decoder box does on DAB (DecoderPanel,
  //    Stuart 2026-07-26: "the box IS the interface" — the VFO is locked to the multiplex): it TAKES the keyboard once
  //    on arrival, the arrows walk [header keys, then each station], Enter picks, Back hands the keys back to the
  //    screen (where the highlight can return to it — Enter on the box takes them again). A touch hands them back too.
  //    Tune and zoom still step the block from anywhere (the screen's own keys).
  const kbOn = useKeyboardMode();
  const navRing = useNavFocus().ring;
  const [grab, setGrab] = useState(false);
  const autoGrabbed = useRef(false);
  // ★ Release only what WE hold — the decoder box is a different region and must not be let go by this one.
  useEffect(() => { if (grab) captureRegion('dab'); else if (capturedRegion() === 'dab') captureRegion(null); }, [grab]);
  useEffect(() => () => { if (capturedRegion() === 'dab') captureRegion(null); }, []);   // never leave it captured on unmount
  useEffect(() => {
    if (!kbOn) { setGrab(false); return; }               // a touch: the hand has it
    if (autoGrabbed.current) return;
    autoGrabbed.current = true;
    setGrab(true);
  }, [kbOn]);
  type DabKey = 'pane' | 'big' | 'bm' | 'exit';
  const hdrKeys: DabKey[] = ['pane', ...(bigUseful ? ['big' as const] : []), ...(p.onBookmarks ? ['bm' as const] : []), 'exit'];
  const navSvcs = d && pane === 'stations' ? d.services : [];
  /* ★★ V12 band scan by pad/keyboard: the stations pane ends with the SCAN key; the scan pane is its CANCEL/STATIONS key,
   *  each ensemble row, and each station of an expanded row — one flat list after the header keys. */
  const canScan = !!p.scanOk && !!p.onScan;
  const scanRows = dabScanRows(p.scan ?? null);
  type ScanItem = { k: 'ctl' } | { k: 'again' } | { k: 'ens'; block: string } | { k: 'svc'; ch: number; sid?: number };
  // ★★ V12 2026-11-04 a finished scan keeps its list (Stuart: "dont know how to get back to this screen after a scan"):
  //    the foot key REOPENS it, and the scan pane gains SCAN AGAIN beside STATIONS. Same rule as the web client.
  const haveScan = !!p.scan && !p.scan.running && scanRows.length > 0;
  // ★★ V12 2026-11-04 (Stuart: "change the button's name from scan to multiplexes … that way it can be shown on shared VFO
  //    servers too"): MULTIPLEXES for ANY listener once a list exists, SCAN ALL DAB BLOCKS only where they may scan.
  const footKey = dabScanKey(p.scan ?? null, canScan);
  const mayTune = p.scanMayTune !== false;
  const scanItems: ScanItem[] = pane !== 'scan' ? [] : [{ k: 'ctl' }, ...(canScan && !p.scan?.running ? [{ k: 'again' as const }] : []), ...scanRows.flatMap((h) => [
    { k: 'ens' as const, block: h.block },
    ...(mayTune && scanOpen.has(h.block) ? [{ k: 'svc' as const, ch: h.channel }, ...h.services.map((sv) => ({ k: 'svc' as const, ch: h.channel, sid: sv.sid }))] : []),
  ])];
  const tailKeys = pane === 'stations' && footKey ? 1 : 0;   // the SCAN / MULTIPLEXES key after the stations
  const startScan = () => { setScanOpen(new Set()); setPane('scan'); p.onScan?.(true); };
  const openOrScan = () => { if (haveScan) setPane('scan'); else if (canScan) startScan(); };
  const scanTune = (ch: number, sid?: number) => { setPane('stations'); p.onScanTune?.(ch, sid); };
  const runScanItem = (it: ScanItem) => {
    if (it.k === 'ctl') { if (p.scan?.running && canScan) p.onScan?.(false); else setPane('stations'); }
    else if (it.k === 'again') startScan();
    else if (it.k === 'ens') setScanOpen((o) => dabScanToggle(o, it.block));
    else scanTune(it.ch, it.sid);
  };
  const dabNav = useRef({ hdrKeys, navSvcs, scanItems, tailKeys }); dabNav.current = { hdrKeys, navSvcs, scanItems, tailKeys };
  const listRef = useRef<ScrollView | null>(null);
  const rowY = useRef<Record<number, number>>({});
  const onRowY = React.useCallback((sid: number, y: number) => { rowY.current[sid] = y; }, []);
  const activeAt = navSvcs.findIndex((x) => x.sid === d?.sid);
  const dabFocus = useListNav(
    grab, hdrKeys.length + navSvcs.length + scanItems.length + tailKeys,
    (i) => {
      const { hdrKeys: hk, navSvcs: sv } = dabNav.current;
      if (i < hk.length) {
        const k = hk[i];
        if (k === 'pane') setPane(pane === 'signal' ? 'stations' : 'signal');
        else if (k === 'big') p.onTall(!tall);
        else if (k === 'bm') { setGrab(false); p.onBookmarks?.(); }
        else { setGrab(false); p.onExit(); }
        return;
      }
      const x = sv[i - hk.length];
      if (x) { pick(x.sid); return; }
      const { scanItems: si, tailKeys: tk } = dabNav.current;
      const j = i - hk.length - sv.length;
      if (j >= 0 && j < si.length) { runScanItem(si[j]); return; }
      if (tk && j === si.length) openOrScan();
    },
    (i) => {
      const { hdrKeys: hk, navSvcs: sv } = dabNav.current;
      const x = sv[i - hk.length];
      const y = x ? rowY.current[x.sid] : undefined;
      if (y != null) listRef.current?.scrollTo({ y: Math.max(0, y - 60), animated: true });
    },
    undefined,
    () => { setGrab(false); screenNavFocus('dabBox'); return true; },   // ★ 12-23 the highlight back on the box
    {
      rowOf: (i) => (i < dabNav.current.hdrKeys.length ? 0 : i - dabNav.current.hdrKeys.length + 1),
      startAt: navSvcs.length ? hdrKeys.length + Math.max(0, activeAt) : hdrKeys.length - 1,
    },
  );
  const keyHl = (k: DabKey) => grab && dabFocus === hdrKeys.indexOf(k) ? { borderColor: navRing, borderWidth: 2 } : null;
  const navHl = (i: number) => grab && dabFocus === i ? { borderColor: navRing, borderWidth: 2 } : null;
  const scanBase = hdrKeys.length + navSvcs.length;   // index of the first scan item (or of the SCAN key)

  /* ★★ V12: THE SCAN PANE — progress, CANCEL / STATIONS, then one row per ensemble (block, name, frequency · count, FIC
   *  quality), each opening to its stations. Words from src/services/dabBandScan.ts, the web's own. */
  const scanPane = (() => {
    if (pane !== 'scan') return null;
    const st = p.scan ?? null;
    let n = 0;
    const idx = () => scanBase + n++;
    const ctlAt = idx();
    const againAt = canScan && !st?.running ? idx() : -1;
    return (
      <>
        <View style={s.scanTop}>
          <Text style={[s.scanLine, { flex: 1 }]}>{dabScanLine(st) || 'Starting the scan\u2026'}</Text>
          <DecoderKey active onPress={() => runScanItem({ k: 'ctl' })} style={navHl(ctlAt)} label={st?.running && canScan ? 'CANCEL' : 'STATIONS'} />
          {canScan && !st?.running && <DecoderKey onPress={() => runScanItem({ k: 'again' })} style={navHl(againAt)} label="SCAN AGAIN" />}
        </View>
        <View style={s.scanBar}><View style={[s.scanBarFill, { width: `${st && st.total ? Math.round((100 * st.done) / st.total) : 0}%` }]} /></View>
        {!scanRows.length && !!st?.running && <Text style={[s.notice, { color: C.muted }]}>Nothing found yet {'\u2014'} each empty block takes about three seconds.</Text>}
        {scanRows.map((h) => {
          const q = dabScanQuality(h), open = scanOpen.has(h.block), at = idx();
          // nav-registered: scanItems { k: 'ens' } — the pad walks it by index (navHl) and Enter runs runScanItem.
          return (
            <View key={h.block}>
              <TouchableOpacity onPress={() => setScanOpen((o) => dabScanToggle(o, h.block))} style={[s.scanHd, navHl(at)]}
                                accessibilityRole="button" accessibilityState={{ expanded: open }}>
                <Text style={s.scanBlk}>{h.block}</Text>
                <View style={{ flex: 1, minWidth: 0 }}>
                  <Text style={s.svcName} numberOfLines={1}>{h.ensemble || 'Unnamed ensemble'}</Text>
                  <Text style={s.svcCodec} numberOfLines={1}>{dabScanMHz(h.hz)} {'\u00b7'} {dabScanCount(h)}</Text>
                </View>
                <Text style={[s.scanQ, { color: q.word === 'strong' ? C.sel : q.word === 'weak' ? C.warn : C.muted }]}>{q.word.toUpperCase()}</Text>
                <Text style={s.svcCodec}>{open ? '\u25be' : '\u25b8'}</Text>
              </TouchableOpacity>
              {/* \u2605\u2605 V12: read-only where this listener may not tune (dabScanMayTune) \u2014 the names, nothing to press */}
              {open && !mayTune && h.services.map((sv) => (
                <View key={sv.sid} style={s.scanSvc}><Text style={s.svcDls} numberOfLines={1}>{sv.label}</Text></View>
              ))}
              {open && mayTune && [{ sid: 0, label: `\u25b6 Tune to ${h.block}` }, ...h.services].map((sv) => {
                const si = idx();
                // nav-registered: scanItems { k: 'svc' } — walked by index (navHl), Enter runs runScanItem.
                return (
                  <TouchableOpacity key={sv.sid} onPress={() => scanTune(h.channel, sv.sid || undefined)} style={[s.scanSvc, navHl(si)]} accessibilityRole="button">
                    <Text style={s.svcDls} numberOfLines={1}>{sv.label}</Text>
                  </TouchableOpacity>
                );
              })}
            </View>
          );
        })}
      </>
    );
  })();

  /* ★ The body in three pieces so the half-open split can place them in its two panels; everywhere else they are
   *  put back together in one scroll, exactly as before. */
  const notices = (<>
      {!!p.error && <Text style={s.notice}>{p.error}</Text>}
      {/* ★★★ SAY WHY IT IS SILENT, IN BOTH PANES. DAB+ is decoded ON THE SERVER — Stuart,
          2026-09-08: "dab+ audio should always be handled on the server the client shouldnt do
          anything other then play the Opus audio" — so a server without an AAC decoder gives a
          locked multiplex, a full station list, a moving DLS and no sound whatever. There is
          nothing the app can or should do about it, which is exactly why it has to SAY so: a
          silent radio with a perfect display reads as a broken app.
          ★ MEASURED, not inferred: `aacServerSide` is the server's own report of whether its
            platform decoder opened, and `sfTried` says DAB+ super frames are actually arriving. */}
      {noDecoder && (
        <Text style={[s.notice, { color: C.bad }]}>
          No sound: this server has no DAB+ decoder. MP2 services still play.
        </Text>
      )}
      {!d && !p.error && pane !== 'scan' && <Text style={s.notice}>Tuning the multiplex…</Text>}

  </>);
  const stationList = (<>
      {!!d && pane === 'stations' && (
        <>
          {d.services.length === 0 && (
            <Text style={s.notice}>
              {d.locked ? 'Locked — reading the service list…' : 'Searching for the multiplex…'}
            </Text>
          )}
          {/* ★★ V12: opened on 12B with nothing to go on (the server's `unscanned`) — SCAN suggested only where this
              listener may press it (dabUnscannedLine; canScan is the key's own rule). */}
          {d.services.length === 0 && !!dabUnscannedLine(!!d.unscanned, p.scan ?? null, canScan) && (
            <Text style={s.notice}>{dabUnscannedLine(!!d.unscanned, p.scan ?? null, canScan)}</Text>
          )}
          {d.services.map(sv => (
            <ServiceRow key={sv.sid} sv={sv} d={d} base={p.base} readAuth={p.readAuth ?? ''}
                        waiting={sv.sid === d.sid ? waitingText : ''} prog={sv.sid === d.sid ? rowView : undefined}
                        focused={grab && dabFocus === hdrKeys.length + d.services.indexOf(sv)} ring={navRing} onY={onRowY}
                        onPick={onPick} beat={rowBeat} view={listView} />
          ))}
          {/* ★ The list is the last good one, kept while the FIC is not reading — say so, as the
              web does, rather than letting a stale list pass for a live one. */}
          {d.held && <Text style={[s.notice, { color: C.muted, fontSize: 10 }]}>list held — the multiplex is not reading at the moment</Text>}
        </>
      )}
      {/* ★★ V12: SCAN at the foot of the station list, not in the header — the header's keys already fill an SE in
          Display Zoom, and EXIT DAB must never be pushed off it. Drawn only where the server offers it. */}
      {pane === 'stations' && !!footKey && (
        <DecoderKey onPress={openOrScan} style={[{ alignSelf: 'flex-start', marginTop: 8 }, navHl(scanBase)]}
                    label={footKey === 'multiplexes' ? `MULTIPLEXES \u00b7 ${scanRows.length}` : 'SCAN ALL DAB BLOCKS'} />
      )}
      {scanPane}

  </>);
  const signalPane = (<>
      {!!d && pane === 'signal' && (
        <>
          <SignalHead d={d} cur={cur} base={p.base} readAuth={p.readAuth ?? ''} />
          <Section t="SERVICE" />
          <Row label="Codec" value={d.codecDetail ?? cur?.codec ?? DASH} />
          <Row label="Bit rate" value={d.bitrate ? `${d.bitrate} kbit/s` : DASH} />
          <Row label="Protection" value={cur?.prot ?? (d.protection || DASH)} />
          {!!cur && cur.cuSize !== undefined && (
            <>
              <Row label="Capacity units"
                   value={`${cur.cuStart}–${(cur.cuStart ?? 0) + (cur.cuSize ?? 0) - 1} (${cur.cuSize} CU, sub-channel ${cur.subch})`} />
              <CuBar services={d.services} subch={cur.subch} />
            </>
          )}
          {/* ★ FIG 0/17's S/D flag (EN 300 401 8.1.5): "dynamic" follows the ITEMS within a
              programme, so it is live; static is the programme's overall genre. Saying which is
              the difference between a live readout and a label. */}
          {!!cur && cur.pty !== undefined && cur.pty >= 0 && (
            <Row label="Programme type"
                 value={`${DAB_PTY[cur.pty] ?? String(cur.pty)}${cur.ptyDyn ? ' · dynamic' : ' · static genre'}`} />
          )}
          {!!cur && cur.ecc !== undefined && cur.ecc >= 0 && (
            <Row label="Service id"
                 value={`${cur.ecc.toString(16).toUpperCase()}:${cur.sid.toString(16).toUpperCase().padStart(4, '0')}`} />
          )}
          {/* ★ The RDS side, from the ensemble's own signalling (FIG 0/6 links, FIG 0/21
              frequencies): which FM station this programme is, where it is on FM, and which other
              DAB services carry it. Stuart, 2026-09-07: "the real full RDS info from DAB". */}
          <Row label="RDS PI" value={cur?.pi?.length
            ? cur.pi.map(x => x.toString(16).toUpperCase().padStart(4, '0')).join(', ')
              + (cur.piImplicit ? ' (SId, implicit)' : cur.linkActive === false ? ' (linked, inactive)' : ' (linked)')
            : DASH} />
          <Row label="On FM" value={cur?.fm?.length
            ? cur.fm.map(hz => (hz / 1e6).toFixed(1)).join(', ') + ' MHz' : DASH} />
          <Row label="Also carried by" value={cur?.linkSids?.length
            ? cur.linkSids.map(sid => d.services.find(x => x.sid === sid)?.label
                                     ?? sid.toString(16).toUpperCase().padStart(4, '0')).join(' · ')
              + (cur.linkHard === false ? ' (soft link)' : '')
              + (cur.linkActive === false ? ' (link inactive)' : '')
            : DASH} />

          <Section t="ERROR RATE" />
          {/* ★ Errors, not passes: "it's easier to read 5 % errors rather than 95 % pass". */}
          <Row label="FIB errors this frame"
               value={`${Math.max(0, d.fibTotal - d.fibOk)} of ${d.fibTotal}`}
               tone={d.fibOk >= d.fibTotal ? 'ok' : d.fibOk >= d.fibTotal - 2 ? 'warn' : 'bad'} />
          <Row label="FIB error rate" value={`${((1 - d.fibRate) * 100).toFixed(1)} %`}
               tone={d.fibRate >= 0.99 ? 'ok' : d.fibRate >= 0.9 ? 'warn' : 'bad'} />
          {/* ★★★ b101 the RTL DAB AGC — only where it runs (the server sends it there and nowhere else); older than 6 s: gone */}
          {!!p.agcText && Date.now() - (p.agcAt ?? 0) < 6000 && <Row label="AGC" value={p.agcText} />}

          <Section t="MULTIPLEX" />
          <Row label="Ensemble" value={d.label || DASH} />
          <Row label="EId" value={(d.ecc !== undefined && d.ecc >= 0 ? d.ecc.toString(16).toUpperCase() + ':' : '')
                                  + d.eid.toString(16).toUpperCase().padStart(4, '0')} />
          <Row label="Services" value={String(d.services.length)
            + (d.nsvc !== undefined && d.nsvc >= 0 ? ` of ${d.nsvc}` : '')
            + (d.mci ? '' : ' (reading…)')} />
          {d.cif !== undefined && d.cif >= 0 && <Row label="CIF count" value={String(d.cif)} />}
          <Row label="Ensemble clock" value={d.utc ? `${d.utc} UTC` : DASH} />
          <Row label="Also on" value={d.altHz?.length
            ? d.altHz.map(hz => { const i = dabBlockAt(hz); return i >= 0 ? DAB_BLOCKS[i].name : (hz / 1e6).toFixed(3); }).join(', ')
            : DASH} />
          {/* ★ TII — the transmitters behind the ensemble, with how far each stands above the
              null's noise. And when there are none, SAY WHY: a null symbol with no TII energy at
              all is a multiplex that does not transmit identification, not a receiver that has
              failed to find it. ★ 11D was cited here (2026-09-07) — wrongly: it does carry TII, which
              the detector could not read until 2026-11-04 (vibe_dab_tii.h, the top). */}
          {/* ★★★ TRANSMITTER LINES THAT DO NOT BOUNCE — the same memory the web client keeps. A site
              is remembered for the life of the multiplex; while unheard its line stays, dimmed and
              marked, rather than vanishing and letting the Ofcom record take its place (Stuart:
              "the whole box grows and shrinks significantly with the licenced transmitters row"). */}
          {txLines.length
            ? txLines.map((e, i) => (
                <Row key={`${e.t.main}.${e.t.sub}`} label={i === 0 ? 'Transmitters' : ''}
                     value={`${e.t.main.toString(16).toUpperCase()}/${e.t.sub.toString(16).toUpperCase().padStart(2, '0')}`
                          /* ★ ≈ = resolved from a shared Sub Id by the directory; "one of several" = a
                              candidate with no directory to choose by (vibe_dab_tii.h). Same words as the web. */
                          + (e.t.site ? ` · ${e.t.c === 1 ? '≈ ' : ''}${e.t.site}` : '')
                          + (e.t.c === 2 ? ' · one of several on a shared Sub Id' : '')
                          + (e.t.area && e.t.area !== e.t.site ? ` (${e.t.area})` : '')
                          + (e.t.km !== undefined && e.t.km >= 0 ? ` · ${(e.t.km * 0.621371).toFixed(e.t.km < 16 ? 1 : 0)} mi` : '')
                          /* ★★ The regulator's ERP and height (2026-11-25) — shared words with the web. The row is a
                              Marquee, so nothing drops on a narrow window: it scrolls. */
                          + (e.t.site ? dabTxSpecsTail(e.t) : '')
                          + (e.t.ambiguous ? ' · ambiguous' : '')}
                     // ★★★ 12-20 the level outside the sweep, as the web has had it since 2026-09-08
                     level={e.lost ? 'signal lost' : `${e.t.db.toFixed(1).padStart(4, '\u2007')} dB`}
                     tone={e.lost ? 'warn' : undefined} />
              ))
            : <Row label="Transmitters" value={!d.locked ? DASH
                : (d.tiiDiag && d.tiiDiag.frames > 0 && d.tiiDiag.f4s < 2
                    ? 'none transmitted — no TII in the null symbol' : 'none identified yet')} />}
          {/* ★ The regulator's licence record, ONLY when the air gives nothing to go on. With a real
              site identified it is clutter (Stuart: "that just adds too much in a small space").
              ★ Whose record it is comes from the server (2026-10-06): Ofcom, BAKOM, ČTÚ, RDI or the
                owner's own list — dabLicensedTail, shared with the web client. */}
          {!txLines.some(e => !!e.t.site) && d.licensed?.map((l, i) => (
            <Row key={l.code + i} label={i === 0 ? 'Licensed sites' : ''}
                 value={`${l.site}${l.area && l.area !== l.site ? ` (${l.area})` : ''}`
                      + (l.km >= 0 ? ` · ${(l.km * 0.621371).toFixed(l.km < 16 ? 1 : 0)} mi` : '')
                      + dabTxSpecsTail(l)
                      + dabLicensedTail(l)} />
          ))}
          {/* ★ Always present, whatever it says: a row that comes and goes with its value rebuilds
              the pane and makes everything below it jump. */}
          <Row label="Now playing" value={d.dls || DASH} />
          {/* ★★★ AN ANNOUNCEMENT IS RUNNING (FIG 0/19), drawn right under "Now playing" because
              that is what it is about — the label above may describe a programme that has been
              interrupted. ALARM leads whatever order the multiplex sent them in. */}
          {(d.announce ?? []).slice().sort((a, b) => Number(b.alarm) - Number(a.alarm)).map((a, i) => (
            <Row key={`ann${i}`} label={a.alarm ? 'ALARM' : 'Announcement'}
                 value={`${a.types.join(', ')}${a.on ? ` on ${a.on}` : ''}`}
                 tone={a.alarm ? 'bad' : 'warn'} />
          ))}
          {!!d.announceSupport?.length && <Row label="Can carry" value={d.announceSupport.join(', ')} />}
          {/* ★★★ THE PROGRAMME GUIDE OFF THE AIR (TS 102 371), and the row is drawn EVEN WHEN
              EMPTY. A feature that renders nothing is indistinguishable from a decoder that
              failed, and this one renders nothing for every UK listener — measured 2026-09-08.
              Same posture as the TII row on 11D. */}
          {d.epgNow || d.epgNext ? (
            <>
              {!!d.epgNow && <Row label="On now" value={`${d.epgNow.at} · ${d.epgNow.name}`
                + (d.epgNow.mins ? ` · ${d.epgNow.mins} min` : '')
                + (d.epgNow.desc ? ` — ${d.epgNow.desc}` : '')} />}
              {!!d.epgNext && <Row label="On next" value={`${d.epgNext.at} · ${d.epgNext.name}`
                + (d.epgNext.mins ? ` · ${d.epgNext.mins} min` : '')} />}
            </>
          ) : (d.spi ? <Row label="Guide" value="no programme information transmitted" tone="warn" /> : null)}
          {/* ★ The categorised slideshow (TS 101 499 5.3.5). An Alert is an emergency warning and
              is not buried — but it does not seize the screen either, the same reasoning as the
              announcement lamp on a shared VFO. */}
          {!!d.slideAlert && <Row label="Slideshow" value="emergency warning signalled by the broadcaster" tone="bad" />}
          {!!d.slideCats?.length && (
            <Row label="Gallery" value={d.slideCats.map(c => `${c.title} (${c.slides.length})`).join(' · ')} />
          )}
          {/* ★★★ DL PLUS — what the station says the label MEANS. Fixed order, not transmission
              order, or the rows reshuffle themselves mid-track. */}
          {!!d.dlp && DLP_ORDER.filter(k => d.dlp![k]).map(k => (
            <Row key={k} label={k[0].toUpperCase() + k.slice(1)} value={d.dlp![k]} />
          ))}
          {d.dlpRunning === false && (
            <Row label="Item" value="ended — the label is not the current item" tone="warn" />
          )}

          <Section t="PHYSICAL LAYER" />
          <Row label="Lock" value={d.locked ? 'locked' : 'searching'} tone={d.locked ? 'ok' : 'bad'} />
          {/* ★ Requested and actual side by side — the pair that separates "cannot decode" from
              "pointed at the wrong frequency" (2026-09-04, four deploys to learn it). */}
          <Row label="Radio centre" value={d.rfCentreHz
            ? `${(d.rfCentreHz / 1e6).toFixed(4)} MHz`
              + (Math.abs(d.rfCentreHz - d.centreHz) > 500 ? ` (asked ${(d.centreHz / 1e6).toFixed(4)})` : '')
            : DASH} />
          <Row label="Capture rate" value={d.rfRateHz ? `${(d.rfRateHz / 1e6).toFixed(3)} MS/s` : DASH} />
          <Row label="Null depth" value={`${d.nullDepthDb.toFixed(1)} dB`}
               tone={d.nullDepthDb >= 14 ? 'ok' : d.nullDepthDb >= 8 ? 'warn' : 'bad'} />
          <Row label="Frequency offset" value={`${d.offsetHz.toFixed(0)} Hz (${d.offsetPpm.toFixed(2)} ppm)`}
               // ★ 2026-11-12 (dabdrift): an offset costs nothing up to ±48 carriers; what a ppm error costs is the sample clock —
               //   MER 35.6 dB at 0 ppm, 33.2 at 4, 28.1 at 10, 22.7 at 20, 16.9 at 40. Red at 3 ppm alarmed over a healthy lock.
               tone={Math.abs(d.offsetPpm) < 10 ? 'ok' : Math.abs(d.offsetPpm) < 30 ? 'warn' : 'bad'} />
          <Row label="Carrier shift" value={String(d.carrierShift)} />
          <Row label="Phase reference" value={d.prs.toFixed(3)
            + (d.prsRatio !== undefined ? ` (${d.prsRatio.toFixed(2)} of ref)` : '')} />
          <Row label="MER" value={d.mer ? `${d.mer.toFixed(1)} dB` : DASH}
               tone={d.mer ? (d.mer >= 16 ? 'ok' : d.mer >= 10 ? 'warn' : 'bad') : undefined} />
          <Row label="MSC bit errors" value={d.mscBer !== undefined && d.sid
            ? `${(d.mscBer * 100).toFixed(2)} % before Viterbi` : DASH}
               tone={d.mscBer === undefined || !d.sid ? undefined
                     : d.mscBer < 0.005 ? 'ok' : d.mscBer < 0.03 ? 'warn' : 'bad'} />

          {!!(d.iq?.length || d.ir?.length) && (
            <View style={s.plots}>
              {!!d.iq?.length && (
                <View>
                  <Text style={s.plotLbl}>CONSTELLATION</Text>
                  <Constellation iq={d.iq} size={110} />
                </View>
              )}
              {!!d.ir?.length && (
                <View style={{ flex: 1 }}>
                  <Text style={s.plotLbl}>IMPULSE RESPONSE · 32 µs per division</Text>
                  <ImpulseResponse ir={d.ir} width={190} height={72} />
                </View>
              )}
            </View>
          )}

          <Row label="Frames seen" value={String(d.frames)} />
          <Row label="Frames erased" value={String(d.erased ?? 0)}
               tone={!(d.erased ?? 0) || (d.erased ?? 0) / Math.max(1, d.frames) < 0.02 ? 'ok'
                     : (d.erased ?? 0) / Math.max(1, d.frames) < 0.1 ? 'warn' : 'bad'} />
          <Row label="Re-acquisitions" value={String(d.reacquires ?? 0)}
               tone={!(d.reacquires ?? 0) ? 'ok' : (d.reacquires ?? 0) < 3 ? 'warn' : 'bad'} />
          <Row label="IQ dropped" value={String(d.dropped ?? 0)} tone={!(d.dropped ?? 0) ? 'ok' : 'warn'} />

          <Section t="AUDIO CHANNEL" />
          {!!d.mp2In && (
            <Row label="Layer II frames"
                 value={`${d.mp2In} in, ${d.mp2Bad ?? 0} bad, ${d.mp2Concealed ?? 0} concealed`}
                 tone={(d.mp2Bad ?? 0) / d.mp2In < 0.01 ? 'ok' : (d.mp2Bad ?? 0) / d.mp2In < 0.1 ? 'warn' : 'bad'} />
          )}
          {!!d.sfTried && (
            <>
              {/* ★★★ THE AUDIO ITSELF (2026-10-06): a super frame is "OK" if ONE access unit survives, so
                  the row above read ~100 % on bubbling mud. This one counts what the listener hears. */}
              {!!d.auIn && (
                <Row label="Audio units" value={`${d.auBad ?? 0} of ${d.auIn} lost`}
                     tone={(d.auBad ?? 0) / d.auIn < 0.01 ? 'ok' : (d.auBad ?? 0) / d.auIn < 0.08 ? 'warn' : 'bad'} />
              )}
              <Row label="DAB+ super frames" value={`${d.sfOk ?? 0} of ${d.sfTried}`}
                   tone={(d.sfOk ?? 0) / d.sfTried > 0.98 ? 'ok' : (d.sfOk ?? 0) / d.sfTried > 0.9 ? 'warn' : 'bad'} />
              <Row label="Reed-Solomon" value={`${d.rsFixed ?? 0} fixed, ${d.rsLost ?? 0} lost`}
                   tone={!(d.rsLost ?? 0) ? 'ok' : (d.rsLost ?? 0) / Math.max(1, d.sfTried) < 0.05 ? 'warn' : 'bad'} />
            </>
          )}
          {!!d.aacRateHz && (
            <Row label="AAC" value={`${d.aacRateHz} Hz, ${d.aacCh} ch`
              + (d.aacServerSide ? ', decoded on the server' : '')} />
          )}
          {/* ★ The same fact as the notice at the top, in the place a reader diagnosing silence
              will look for it — beside the super-frame and Reed-Solomon counters that prove the
              DECODE is fine and the problem is downstream of it. */}
          {noDecoder && (
            <Row label="DAB+ decoder" value="not available on this server — DAB+ services are silent"
                 tone="bad" />
          )}
          {!!d.spi?.sid && (
            <Row label="Service information"
                 value={`${d.spi.logoSvcs} services with logos · ${d.spi.complete} of ${d.spi.named} files`
                      + ` · ${d.spi.groups} groups, ${d.spi.crcFail} bad, ${d.spi.lost} lost`}
                 tone={!d.spi.crcFail && !d.spi.lost ? 'ok'
                       : (d.spi.crcFail + d.spi.lost) < Math.max(1, d.spi.groups) / 10 ? 'warn' : 'bad'} />
          )}
          {d.motGroups !== undefined && (
            <Row label="Slideshow"
                 value={`${d.motObjects ?? 0} images, ${d.motGroups} groups, ${d.motCrcFail ?? 0} bad`
                      + (d.slide?.name ? ` · ${d.slide.name}` : '')}
                 tone={!(d.motCrcFail ?? 0) ? 'ok' : (d.motCrcFail ?? 0) < d.motGroups / 10 ? 'warn' : 'bad'} />
          )}
          {d.dlsCrcOk !== undefined && (
            <Row label="DLS groups" value={`${d.dlsCrcOk} ok, ${d.dlsCrcFail ?? 0} bad`}
                 tone={!(d.dlsCrcFail ?? 0) ? 'ok' : (d.dlsCrcFail ?? 0) < d.dlsCrcOk / 10 ? 'warn' : 'bad'} />
          )}
          {/* ★★★ THE SERVER SAYS WHEN IT HAD TO TRUNCATE, AND WE SHOW IT. A 512-byte stats buffer
              silently cutting this JSON short is what "DAB never locks" turned out to be
              (2026-09-05, APK 431). A number that prints oddly short is the message being cut —
              so the message now says so out loud rather than looking like a dead decoder. */}
          {!!d.truncated && (
            <Row label="Report truncated" value={`server needed ${d.truncated} bytes`} tone="bad" />
          )}
        </>
      )}
  </>);
  const body = (
    <ScrollView ref={listRef} {...listProps} style={{ maxHeight: maxBody }} contentContainerStyle={s.body}
                showsVerticalScrollIndicator={false}>
      {notices}
      {stationList}
      {signalPane}
    </ScrollView>
  );
  /* ★★★ HALF-OPEN BIG — the two panels. UPPER (under the header): the playing service, large, or the SIGNAL pane when
   *  that is chosen. LOWER: the station list, filling its panel. The picture gives way to the text when room is short. */
  const inset = decoderBodyInset(dtk);
  const upperBody = split ? Math.max(80, split.upperH - 46 - inset) : 0;
  const upper = splitOn && split ? (
    <ScrollView style={{ maxHeight: upperBody }} contentContainerStyle={s.body} showsVerticalScrollIndicator={false}>
      {notices}
      {!!d && pane === 'stations' && (
        <ServiceDetail d={d} cur={cur} base={p.base} readAuth={p.readAuth ?? ''} waiting={waitingText}
                       maxPic={Math.max(0, Math.min((split.width - 24) * 3 / 4, upperBody - 150))} />
      )}
      {signalPane}
    </ScrollView>
  ) : null;
  const lower = splitOn && split ? (
    /* ★ No header above it, so on metal the window keeps the same margin at its top as at its sides. */
    <DecoderBody style={{ marginTop: inset }}>
      <ScrollView ref={listRef} {...listProps} style={{ height: Math.max(80, split.lowerH - 2 * inset) }} contentContainerStyle={s.body}
                  showsVerticalScrollIndicator={false}>
        {/* ★ V12: the scan pane lives in stationList too (scanPane), so only the SIGNAL pane swaps the list for rows. */}
        {(pane !== 'signal' || !d) ? stationList : (
          /* ★ On the SIGNAL pane the list still sits below: the stations pane's rows, the readings above. */
          <>
            {d.services.map(sv => (
              <ServiceRow key={sv.sid} sv={sv} d={d} base={p.base} readAuth={p.readAuth ?? ''}
                          waiting={sv.sid === d.sid ? waitingText : ''} prog={sv.sid === d.sid ? rowView : undefined}
                          onPick={onPick} beat={rowBeat} view={listView} />
            ))}
          </>
        )}
      </ScrollView>
    </DecoderBody>
  ) : undefined;

  return (
    <DecoderShell bottom={p.bottomOffset} maxWidth={DAB_MAX_W} tall={tall} borderColor={grab ? navRing : undefined} lower={lower}>
      <MarqueeClock />
        {/* ★ A place the screen's highlight can land: Enter takes the keys back into the box. */}
        <View pointerEvents="none" style={StyleSheet.absoluteFill} ref={screenNavRef('dabBox', () => setGrab(true))} />
        <DecoderHeader>
          <DecoderTitle>DAB</DecoderTitle>
          {/* ★★★ A READOUT, NOT A CONTROL. This was a pair of chevrons either side of the block —
              and they were tiny, in a panel header, duplicating a control the app already has in
              the right place. Stuart: "2 extremely tiny buttons in the decoder header are there
              instead which we moved away from in the client."
              ★★ THE BLOCK IS THE TUNING, so the MAIN tuning arrows step it (see onVfoStep), and so
                 do the drum and the lock-screen skip. One meaning, in the controls the hand is
                 already on. AGENTS.md: when a control moves, the copy that says where it is moves
                 with it — which is why nothing here says "tap these". */}
          {/* ★★★ THE TEXT GIVES WAY, NEVER EXIT DAB (Stuart, 2026-10-03: on the SE in Display Zoom the keys
              ran off the right edge and EXIT DAB could not be reached). The block and multiplex shrink and
              truncate; every key keeps its width. A clipped decoration is untidy; a clipped way out is a trap. */}
          <Text style={[s.blockTxt, { flexShrink: 1, minWidth: 0 }]} numberOfLines={1}>
            {block ? `${block.name}` : DASH}
            <Text style={s.blockHz}>{block ? `  ${(block.hz / 1e6).toFixed(3)}` : ''}</Text>
          </Text>
          <Text style={[s.mux, { flex: 1, flexShrink: 1, minWidth: 0 }]} numberOfLines={1}>{muxTitle}</Text>
          {/* ★ The label names where the button GOES, and the state is readable without pressing
              it — the browser's rule for this same control. */}
          <DecoderKey active onPress={() => setPane(pane === 'signal' ? 'stations' : 'signal')}
                      style={keyHl('pane')} label={pane === 'signal' ? 'STATIONS' : 'SIGNAL'} />
          {bigUseful && <DecoderKey active={tall} style={keyHl('big')} onPress={() => p.onTall(!tall)} label={tall ? 'SMALL' : 'BIG'} />}
          {!!p.onBookmarks && (
            <DecoderKey onPress={p.onBookmarks} style={keyHl('bm')} accessibilityLabel="DAB bookmarks" label="★" />
          )}
          {/* ★★★ NO ✕ (Stuart, 2026-09-20). Closing this window left the receiver IN DAB with nothing on
              screen to control it — no station list, no way back except pressing DAB again, which reads as
              having lost the mode rather than having hidden a panel. The web client has never offered it.
              EXIT DAB is the honest way out: it leaves the mode as well as the window. SMALL is there for
              anyone who wants the picture back without leaving DAB. */}
          {!p.dabOnly && <DecoderKey onPress={p.onExit} style={keyHl('exit')} label="EXIT DAB" />}
        </DecoderHeader>

        <DecoderBody>
          {/* ★★ V12 DAB ONLY: EXIT DAB is gone — say why once, so nobody hunts for it */}
          {!!p.dabOnly && <Text style={[s.mux, s.note]} accessibilityRole="text">DAB only on this receiver</Text>}
          {/* ★★ V12 beta83 own stations on: say so at the top of the list, where the pick is made (Stuart, 2026-11-18 — the
              header has no room; the banner alternates the same news, dialChat DAB_FREE_FLIP_MS). */}
          {pane === 'stations' && !!p.d?.own?.on && (
            <Text style={[s.mux, s.note]} accessibilityRole="text">
              Every user can choose their own station on this multiplex</Text>
          )}
          {upper ?? body}
        </DecoderBody>
    </DecoderShell>
  );
}

/** TS 102 980's content types, in the order a reader wants them rather than the order they were
 *  transmitted in — see the note at the DL Plus rows. */
const DLP_ORDER = ['artist', 'title', 'album', 'track', 'composer', 'band', 'presenter',
  'programme', 'genre', 'station', 'slogan', 'comment', 'homepage', 'phone', 'email', 'sms',
  'news', 'sport', 'weather', 'traffic', 'alarm', 'advertisement', 'country'];

type Palette = ReturnType<typeof palette>;
const palette = (T: DecoderTokens) => ({
  gold:    T.accent,
  goldDim: T.label,
  /** ★ The playing station — green, or white on green text (decoderTokens `selectedFor`). */
  sel:     T.selected,
  selLive: T.selectedLive,
  selBg:   T.selectedBg,
  muted:   T.muted,
  good:    T.good,
  warn:    T.warn,
  bad:     T.bad,
  badBold: T.badBold,   // ★ red text: `bad` is white BOLD (decoderTokens meaningsFor)
  value:   T.value,
  plot:    T.plot,
  axis:    T.axis,
  dot:     T.dot,
  bar:     T.bar,
});

/** ★ Built once per setting (useDecoderStyles), never per render. */
const makeStyles = (T: DecoderTokens) => {
  const C = palette(T);
  const s = StyleSheet.create({
  /* ★ Frame, header, title and header keys are DecoderShell's. */
  // The header's read-outs sit on the metal with Transparency OFF: engraved, in the header's own colours.
  blockTxt: { fontFamily: FONT, fontSize: 13, color: T.hdrAccent, ...engraveStyle(T) },
  blockHz:  { fontFamily: FONT, fontSize: 10, color: T.hdrMuted },
  // ★ The notes above the station list line up with the rows' text (rows pad 6), one line wide (Stuart 12-07: on the edge)
  note:     { opacity: 0.75, fontSize: 11, marginBottom: 4, paddingHorizontal: 6, maxWidth: '100%' },
  mux:      { fontFamily: FONT, fontSize: 12, color: T.hdrValue, maxWidth: 150, ...engraveStyle(T) },
  body:   { paddingHorizontal: 12, paddingVertical: 8, gap: 3 },
  notice: { fontFamily: FONT, fontSize: 12, color: C.warn, paddingVertical: 6 },
  row:    { flexDirection: 'row', alignItems: 'flex-start', gap: 8 },
  lbl:    { fontFamily: FONT, fontSize: 12, letterSpacing: 1, color: T.rowLabel, width: 124 },
  val:    { fontFamily: FONT, fontSize: 14, color: C.value, fontVariant: ['tabular-nums'] },
  valBad: { fontWeight: '700' },
  // ★ The capacity-unit bar: under the value column (lbl 124 + gap 8), thin, the empty track is unused capacity.
  cuBar:  { marginLeft: 132, height: 6, marginTop: 1, marginBottom: 3, borderRadius: 2, borderWidth: StyleSheet.hairlineWidth,
            overflow: 'hidden', backgroundColor: 'rgba(255,255,255,0.06)' },
  cuSeg:  { position: 'absolute', top: 0, bottom: 0, borderRightWidth: StyleSheet.hairlineWidth, borderRightColor: 'rgba(0,0,0,0.55)' },
  section:{ fontFamily: FONT, fontSize: 10, letterSpacing: 2, color: C.goldDim,
            marginTop: 10, marginBottom: 2 },
  /* ★ The web's .dabHead: 56 px picture, green name (the playing station's colour), codec line, scrolling radio text. */
  head:     { flexDirection: 'row', alignItems: 'center', gap: 10, paddingVertical: 6, marginBottom: 4 },
  headLogo: { width: 56, height: 56, borderRadius: 8, backgroundColor: 'rgba(255,255,255,0.05)' },
  headName: { fontFamily: FONT, fontSize: 16, letterSpacing: 1, color: C.sel },
  headSub:  { fontFamily: FONT, fontSize: 12, color: C.muted, marginTop: 1 },
  headDls:  { fontFamily: FONT, fontSize: 13, color: C.value, marginTop: 2 },
  // ★ Half-open upper panel (ServiceDetail): the picture at the panel's width, the label wrapped.
  detail:    { gap: 4, paddingBottom: 4 },
  detailPic: { alignSelf: 'stretch', aspectRatio: 4 / 3, borderRadius: 8, backgroundColor: 'rgba(255,255,255,0.05)', marginBottom: 4 },
  detailDls: { fontFamily: FONT, fontSize: 13, lineHeight: 18, color: C.value, marginTop: 2 },
  svc:      { flexDirection: 'row', alignItems: 'center', gap: 8 },
  // ★★ 12-12 the row's box: the line above, and (tuned only) the programme part under it
  svcOuter: { paddingVertical: 6, paddingHorizontal: 6, borderRadius: 6 },
  svcActive:{ backgroundColor: C.selBg },
  /* ★ A FIXED BOX WHETHER OR NOT THERE IS A PICTURE. Logos arrive one at a time over a second or
   *  two; if the box appeared with them, every name in the list would shuffle sideways as they
   *  landed. 34 px — up from the browser's 24: on a phone the picture is the fastest way to find a
   *  station (Stuart, 2026-09-09: "logos larger, font"). */
  logoBox:  { width: 34, height: 34, borderRadius: 4 },
  logoBoxOn:{ width: 52, height: 52, borderRadius: 6 },   // ★★ 12-12 the tuned row
  /* ★ Up from 14/11/10: on the Mac the list was tiny (Stuart). The browser's row is 15px. */
  svcName:  { fontFamily: FONT, fontSize: 17, color: C.value },
  svcDls:   { fontFamily: FONT, fontSize: 14, color: C.muted, marginTop: 2 },
  svcNameOn:{ fontSize: 20, letterSpacing: 0.5 },          // ★★ 12-12 the tuned row: bigger, more prominent
  svcDlsOn: { fontSize: 15 },
  progPic:  { overflow: 'hidden', borderRadius: 6, marginTop: 8, backgroundColor: 'rgba(255,255,255,0.04)' },
  progTx:   { flexDirection: 'row', alignItems: 'center', gap: 6, marginTop: 6 },
  progSrc:  { fontFamily: FONT, fontSize: 9, letterSpacing: 1, color: C.muted },
  svcCodec: { fontFamily: FONT, fontSize: 11, color: C.muted },
  plots:    { flexDirection: 'row', gap: 10, marginTop: 8, alignItems: 'flex-end' },
  plotLbl:  { fontFamily: FONT, fontSize: 9, letterSpacing: 1, color: C.muted, marginBottom: 2 },
  // ★★ V12 band scan
  scanTop:  { flexDirection: 'row', alignItems: 'center', gap: 8, paddingVertical: 4 },
  scanLine: { fontFamily: FONT, fontSize: 13, color: C.value },
  scanBar:  { height: 3, borderRadius: 2, backgroundColor: 'rgba(255,255,255,0.08)', overflow: 'hidden', marginBottom: 6 },
  scanBarFill: { height: 3, backgroundColor: C.sel },
  scanHd:   { flexDirection: 'row', alignItems: 'center', gap: 8, paddingVertical: 7, paddingHorizontal: 6, borderRadius: 6 },
  scanBlk:  { fontFamily: FONT, fontSize: 14, letterSpacing: 1, color: T.hdrAccent, minWidth: 40 },
  scanQ:    { fontFamily: FONT, fontSize: 10, letterSpacing: 1 },
  scanSvc:  { paddingVertical: 7, paddingLeft: 54, paddingRight: 6, borderRadius: 6 },
  });
  return { s, C };
};
