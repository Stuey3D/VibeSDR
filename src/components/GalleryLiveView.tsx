/**
 * GalleryLiveView — ★★ b101 LIVE NOW in the app's gallery (Stuart, 2026-12-04): watching an item while it is received — a
 * WEFAX chart drawing, an SSTV picture filling in, NAVTEX text arriving — with the status / SNR strip and the clean-up
 * ("Auto Interference Removal") strip. A late joiner is sent everything so far first. When the server saves it, the view
 * becomes the saved item (onSaved — the picture is fetched first, so the swap shows no blank).
 *  ★ No radio, no listener slot, nothing to tune. ONE WebSocket (src/utils/galleryLive.ts — the web gallery's rules), closed
 *    when the view closes or the app goes to the background, reopened (a fresh snapshot) when it comes back.
 *  ★ The picture is the server's strips as PNGs (shared encodings), each an <Image> at its row: a 1,800-line chart is ~60.
 */
import React, { useEffect, useRef, useState } from 'react';
import { AppState, Image, ScrollView, Text, View } from 'react-native';
import { bytesToBase64 } from '../services/base64';
import { withReadAuth } from '../services/vibeAuth';
import { SCROLL_LANE, scrollLane } from '../constants/popupTokens';
import { applyLiveText, liveCleanupWords, liveItemGone, liveReconnectDelay, liveShouldCheck, liveSocketPath, liveStatusWords, parseLiveMsg, parseLiveStrip, savedItemOf,
         serverRoot, toWs, LIVE_ENDED_WORDS, LIVE_FULL_WORDS, LIVE_GONE_WORDS, LIVE_LOST_WORDS, type LiveMsg, type LiveRow } from '../utils/galleryLive';

type Hello = Extract<LiveMsg, { t: 'hello' }>;
type Status = Extract<LiveMsg, { t: 'status' }>;
interface Strip { row0: number; rows: number; uri: string; seq: number }

export interface SavedItem { f: string; k: string; title: string; hz: number; t: number; o: string }

export default function GalleryLiveView({ base, readAuth, ticketQ, row, width, ink, onSaved }: {
  base: string; readAuth: string; ticketQ: string; row: LiveRow; width: number;
  ink: { text: string; textDim: string; border: string; accent?: string };
  onSaved: (it: SavedItem) => void;
}) {
  const [hello, setHello] = useState<Hello | null>(null);
  const [strips, setStrips] = useState<Strip[]>([]);
  const [text, setText] = useState('');
  const [status, setStatus] = useState<Status | null>(null);
  const [note, setNote] = useState('');
  const [state, setState] = useState<'live' | 'saved' | 'over'>('live');
  const ws = useRef<WebSocket | null>(null);
  const seq = useRef(0);
  const finished = useRef(false);
  const attempt = useRef(0);
  const retry = useRef<ReturnType<typeof setTimeout> | null>(null);
  const helloRef = useRef<Hello | null>(null);
  const scroll = useRef<ScrollView | null>(null);
  const follow = useRef(true);

  useEffect(() => {
    let alive = true;
    const root = serverRoot(base);
    const url = withReadAuth(toWs(`${root}${liveSocketPath(row)}`), readAuth, ticketQ);
    const connect = () => {
      if (!alive || finished.current || ws.current) return;
      let s: WebSocket;
      try { s = new WebSocket(url); } catch { again(); return; }
      s.binaryType = 'arraybuffer';
      ws.current = s;
      s.onmessage = (e: WebSocketMessageEvent) => {
        if (!alive || ws.current !== s) return;
        if (typeof e.data !== 'string') {
          const st = parseLiveStrip(e.data as ArrayBuffer);
          if (!st) return;
          const strip: Strip = { row0: st.row0, rows: st.rows, uri: `data:image/png;base64,${bytesToBase64(st.png)}`, seq: ++seq.current };
          // ★ a strip replaces what it covers (a whole strip over the 4-row groups already drawn — the same rows, newer)
          setStrips((cur) => [...cur.filter((x) => !(x.row0 >= strip.row0 && x.row0 + x.rows <= strip.row0 + strip.rows)), strip]);
          return;
        }
        const m = parseLiveMsg(e.data);
        if (!m) return;
        attempt.current = 0;
        switch (m.t) {
          case 'hello': helloRef.current = m; setHello(m); setStrips([]); setText(''); setNote(''); break;
          case 'text': setText((cur) => applyLiveText(cur, m)); break;
          case 'status': setStatus(m); break;
          case 'done': {
            finished.current = true; setState('saved');
            const it = savedItemOf(helloRef.current, m);
            const done = () => { if (alive) onSaved(it); };
            // ★ the picture fetched first: the saved item shows at once, not a blank while it loads
            if (/\.(png|jpg)$/i.test(it.f)) {
              const furl = withReadAuth(`${base.replace(/\/+$/, '')}/vibeserver/gallery/file/${encodeURIComponent(it.f)}`, readAuth, ticketQ);
              Image.prefetch(furl).then(done, done);
            } else done();
            try { s.close(); } catch { /* gone */ }
            break;
          }
          case 'ended': finished.current = true; setState('over'); setNote(LIVE_ENDED_WORDS); break;
          case 'full': finished.current = true; setState('over'); setNote(LIVE_FULL_WORDS); break;
          case 'gone': finished.current = true; setState('over'); setNote(LIVE_GONE_WORDS); break;
        }
      };
      s.onclose = () => {
        if (ws.current === s) ws.current = null;
        if (alive && !finished.current && AppState.currentState === 'active') { setNote(LIVE_LOST_WORDS); void retryOrGone(); }
      };
      s.onerror = () => { /* onclose follows */ };
    };
    /* ★★ (Stuart 12-04, the web's retryOrGone — 562ec338f) after two failed reconnects, ask LIVE NOW whether this item is
     *  still being received; one that has finished (saved or dropped) stops here and says so, never "trying again…" for ever.
     *  Unknown (no answer) keeps trying. One read per failed attempt at most, on the reconnect back-off (2 s → 60 s). */
    const retryOrGone = async () => {
      if (liveShouldCheck(attempt.current)) {
        try {
          const r = await fetch(withReadAuth(`${base.replace(/\/+$/, '')}/vibeserver/gallery/live.json`, readAuth, ticketQ), { cache: 'no-store' } as any);
          const gone = r.ok && liveItemGone(await r.json(), row.id);
          if (!alive || finished.current) return;
          if (gone) { finished.current = true; setState('over'); setNote(LIVE_GONE_WORDS); return; }
        } catch { /* unknown: keep trying */ }
        if (!alive) return;
      }
      again();
    };
    const again = () => {
      if (retry.current) return;
      retry.current = setTimeout(() => { retry.current = null; attempt.current++; connect(); }, liveReconnectDelay(attempt.current));
    };
    const drop = () => { if (retry.current) { clearTimeout(retry.current); retry.current = null; } try { ws.current?.close(); } catch { /* gone */ } ws.current = null; };
    // ★ the app in the background: no stream; back in front: a fresh snapshot
    const sub = AppState.addEventListener('change', (st) => { if (st === 'active') connect(); else drop(); });
    connect();
    return () => { alive = false; sub.remove(); drop(); };
  }, [base, readAuth, ticketQ, row.id, row.via]);   // eslint-disable-line react-hooks/exhaustive-deps

  const w = Math.max(1, hello?.w || 1);
  // ★ scroll lane: the picture stops SCROLL_LANE short of the edge, so the scroll indicator never sits on it
  const picW = Math.max(1, width - SCROLL_LANE);
  const scale = picW / w;
  const drawn = strips.reduce((m, x) => Math.max(m, x.row0 + x.rows), 0);
  const statusLine = liveStatusWords(status, hello?.kind || row.kind);
  const clean = liveCleanupWords(status?.cleanup);
  const dim = { color: ink.textDim, fontSize: 12, marginTop: 4 } as const;
  const strip = { borderWidth: 1, borderColor: ink.border, borderRadius: 6, paddingHorizontal: 8, paddingVertical: 4, marginBottom: 4 } as const;

  return (
    <View style={{ flex: 1 }}>
      <Text style={{ color: ink.textDim, fontSize: 12, marginBottom: 6 }}>{`LIVE · ${hello?.title || row.title}`}</Text>
      <View style={strip} accessible accessibilityLiveRegion="polite" accessibilityLabel={statusLine || row.progress}>
        <Text style={{ color: ink.text, fontSize: 12 }}>{state === 'saved' ? 'saved to the gallery' : statusLine || row.progress || 'connecting…'}</Text>
      </View>
      {!!clean && (
        <View style={[strip, { borderColor: status?.cleanup?.active ? '#3cb371' : ink.border }]}>
          <Text style={{ color: ink.text, fontSize: 12 }}>{clean}</Text>
        </View>
      )}
      {!!note && <Text style={dim} accessibilityLiveRegion="polite">{note}</Text>}
      {hello?.image ? (
        <ScrollView ref={scroll} style={{ flex: 1, marginTop: 6 }} contentContainerStyle={scrollLane}
                    onScroll={(e) => { const n = e.nativeEvent; follow.current = n.contentOffset.y + n.layoutMeasurement.height >= n.contentSize.height - 24; }}
                    scrollEventThrottle={200}
                    onContentSizeChange={() => { if (follow.current) scroll.current?.scrollToEnd({ animated: false }); }}>
          <View style={{ width: picW, height: Math.max(1, drawn * scale), backgroundColor: hello.ch === 3 ? '#000' : '#fff' }}
                accessible accessibilityLabel={`${hello.title}, being received — ${drawn} lines so far`}>
            {strips.map((x) => (
              <Image key={x.seq} source={{ uri: x.uri }} fadeDuration={0}
                     style={{ position: 'absolute', left: 0, top: x.row0 * scale, width: picW, height: x.rows * scale }} />
            ))}
          </View>
        </ScrollView>
      ) : hello && !hello.image ? (
        <ScrollView ref={scroll} style={{ flex: 1, marginTop: 6, borderWidth: 1, borderColor: ink.border, borderRadius: 8, padding: 10 }}
                    contentContainerStyle={scrollLane}
                    onContentSizeChange={() => scroll.current?.scrollToEnd({ animated: false })}>
          <Text selectable style={{ color: ink.text, fontSize: 13, lineHeight: 19 }}>{text}</Text>
        </ScrollView>
      ) : null}
    </View>
  );
}
