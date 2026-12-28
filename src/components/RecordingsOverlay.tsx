/**
 * RecordingsOverlay — in-app browser for saved audio recordings.
 *
 * Recordings are written by the native engine as VibeSDR_<date>_<freq>_<mode>.m4a
 * into the app's document directory (iOS: Documents, visible in Files; Android:
 * app filesDir — see VibeStreamService). They used to be unreachable once you
 * dismissed the share sheet — this screen lists them so you can listen / share /
 * delete.
 *
 * Playback uses expo-audio. The live SDR is paused while this is open (see
 * onActiveChange) so the two don't fight over the audio session — the parent
 * mutes/pauses on open and resumes on close.
 */
import { useCallback, useEffect, useMemo, useState, useRef } from 'react';
import {
  ActivityIndicator, FlatList, Modal, NativeModules, PanResponder, Platform,
  StyleSheet, Text, TouchableOpacity, View,
} from 'react-native';
import { useRepeatingKeys, NAV_REPEAT_KEYS, useKeyboardMode } from './PanelNav';
import {
  usePopupStyles, usePopupTheme, onMetal, engraveText, PopupKey, PopupPlate, PopupWindow, type PopupTokens,
} from './PopupShell';
import { SafeAreaProvider, SafeAreaView } from 'react-native-safe-area-context';
import { useCoversScreen } from '../hooks/useScreenCovered';
import * as FileSystem from 'expo-file-system/legacy';
import { useAudioPlayer, useAudioPlayerStatus, setAudioModeAsync } from 'expo-audio';
import { useMacAudio } from '../services/macAudio';
import { groupRecordings, NO_SERVER } from '../services/recordingGroups';
import { loadRecordingIndex, pruneRecordingIndex } from '../services/recordingsIndex';
import { appAlert } from './AppAlert';

const REC = NativeModules.VibePowerModule as {
  shareRecording?: (path: string) => void;
  // ★★★ 12-26 iOS / Mac: recordings play at the live sound's level (VibeRecPlayer)
  recPlay?: (path: string) => void; recInfo?: (title: string, artist: string) => void; recPause?: () => void; recResume?: () => void; recSeek?: (sec: number) => void;
  recStop?: () => void; recSetVolume?: (v: number) => void;
  recStatus?: () => Promise<{ playing: boolean; current: number; duration: number }>;
};
/** ★★★ 12-26 the native player where there is one (iOS / Mac); Android keeps expo-audio */
const NATIVE_REC = Platform.OS === 'ios' && typeof REC.recPlay === 'function' && typeof REC.recStatus === 'function';

interface Rec {
  name: string;
  uri: string;        // file:// uri
  path: string;       // bare filesystem path (for native share)
  size: number;       // bytes
  mtime: number;      // epoch seconds
  freq: string;       // "7.1500MHz"
  mode: string;       // "LSB"
  when: string;       // "23 Jun 2026 14:02"
}

const MONTHS = ['Jan', 'Feb', 'Mar', 'Apr', 'May', 'Jun', 'Jul', 'Aug', 'Sep', 'Oct', 'Nov', 'Dec'];

// VibeSDR_2026-06-23T14-02-11_7.1500MHz_LSB.m4a
function parseRec(name: string, uri: string, size: number, mtime: number): Rec {
  const base = name.replace(/\.m4a$/i, '');
  const parts = base.split('_');
  const freq = parts[2] ?? '';
  const mode = (parts[3] ?? '').toUpperCase();
  let when = '';
  const d = parts[1];                       // 2026-06-23T14-02-11
  const m = d?.match(/^(\d{4})-(\d{2})-(\d{2})T(\d{2})-(\d{2})/);
  if (m) when = `${+m[3]} ${MONTHS[+m[2] - 1]} ${m[1]} ${m[4]}:${m[5]}`;
  return { name, uri, path: uri.replace(/^file:\/\//, ''), size, mtime, freq, mode, when };
}

function fmtSize(b: number): string {
  if (b >= 1_048_576) return (b / 1_048_576).toFixed(1) + ' MB';
  if (b >= 1024) return Math.round(b / 1024) + ' KB';
  return b + ' B';
}
function fmtTime(s: number): string {
  if (!isFinite(s) || s < 0) s = 0;
  const m = Math.floor(s / 60);
  const sec = Math.floor(s % 60);
  return `${m}:${sec.toString().padStart(2, '0')}`;
}

/** A row of the list: a server heading, or a recording. */
type Row = { kind: 'h'; server: string; count: number } | { kind: 'r'; rec: Rec; i: number };

export interface RecordingsOverlayProps {
  visible: boolean;
  /** ★ Inside a receiver: its name, so its own recordings head the list. Absent on the server list (all equal). */
  currentServer?: string;
  onClose: () => void;
  /** Fired true on open / false on close so the parent can pause+mute the live
   *  SDR while a recording plays, then resume. */
  onActiveChange?: (active: boolean) => void;
}

/** ★ 12-17 MOUNTED ONLY WHILE OPEN (and for its close animation): it was always mounted under the SDR screen, so its
 *  audio player and useAudioPlayerStatus ran for the whole session — the Mac app's JS profile at rest found them there.
 *  Closing already stops playback (the visible effect below), so unmounting changes nothing a user can hear. */
export default function RecordingsOverlay(props: RecordingsOverlayProps) {
  const [mounted, setMounted] = useState(props.visible);
  useEffect(() => {
    if (props.visible) { setMounted(true); return; }
    const t = setTimeout(() => setMounted(false), 800);   // after the modal's slide-out
    return () => clearTimeout(t);
  }, [props.visible]);
  return mounted ? <RecordingsOverlayOpen {...props} /> : null;
}

/** ★★ 12-28 THE SEEK BAR (Stuart: "the scrub bar is hit or miss sometimes it works other times it ignores me clicking on it"): the
 *  6 pt bar was its own whole touch area. Now 34 pt tall, a click or a drag; the list may not take the drag. The bar follows
 *  the finger, the seek goes once on release, and the bar stays there until the player's own position (4× a second) catches up. */
function SeekBar({ frac, enabled, onSeek, styles }: {
  frac: number; enabled: boolean; onSeek: (f: number) => void; styles: ReturnType<typeof makeStyles>;
}) {
  const [held, setHeld] = useState<number | null>(null);
  const w = useRef(0), x0 = useRef(0), at = useRef(0);
  const timer = useRef<ReturnType<typeof setTimeout> | null>(null);
  const now = useRef({ enabled, onSeek }); now.current = { enabled, onSeek };
  useEffect(() => () => { if (timer.current) clearTimeout(timer.current); }, []);
  const pan = useMemo(() => {
    const to = (x: number) => { if (w.current > 0) { at.current = Math.max(0, Math.min(1, x / w.current)); setHeld(at.current); } };
    return PanResponder.create({
      onStartShouldSetPanResponder: () => now.current.enabled && w.current > 0,
      onMoveShouldSetPanResponder: () => now.current.enabled && w.current > 0,
      onPanResponderTerminationRequest: () => false,
      onShouldBlockNativeResponder: () => true,
      onPanResponderGrant: (e) => { if (timer.current) clearTimeout(timer.current); x0.current = e.nativeEvent.locationX; to(x0.current); },
      onPanResponderMove: (_e, g) => to(x0.current + g.dx),
      onPanResponderRelease: () => { now.current.onSeek(at.current); timer.current = setTimeout(() => setHeld(null), 600); },
      onPanResponderTerminate: () => setHeld(null),
    });
  }, []);
  return (
    <View style={styles.progHit} onLayout={(e) => { w.current = e.nativeEvent.layout.width; }} {...pan.panHandlers}>
      <View pointerEvents="none" style={styles.progTrack}>
        <View style={[styles.progFill, { width: `${(held ?? frac) * 100}%` }]} />
      </View>
    </View>
  );
}

function RecordingsOverlayOpen({ visible, onClose, onActiveChange, currentServer }: RecordingsOverlayProps) {
  // ★ An opaque full-screen modal: the receiver's clocks under it stop drawing (useScreenCovered).
  useCoversScreen(visible);
  const styles = usePopupStyles(makeStyles);
  const pt = usePopupTheme();
  /* ★★ BY SERVER, THEN NEWEST FIRST (Stuart, 2026-10-10). `recs` is the play order the keyboard walks (group by
   *  group); `rows` is the same with a heading before each server. */
  const [recs, setRecs] = useState<Rec[] | null>(null);
  const [rows, setRows] = useState<Row[]>([]);
  const [sel, setSel] = useState<string | null>(null);    // uri of the selected/playing rec
  const player = useAudioPlayer();
  const expoStatus = useAudioPlayerStatus(player);
  /* ★★★ 12-26 the native player's state, read 4× a second only while a recording is selected (the seek bar) */
  const [nat, setNat] = useState({ playing: false, current: 0, duration: 0 });
  useEffect(() => {
    if (!NATIVE_REC || !sel) return;
    let live = true;
    const tick = () => { REC.recStatus?.().then((v) => { if (live && v) setNat(v); }).catch(() => {}); };
    tick(); const t = setInterval(tick, 250);
    return () => { live = false; clearInterval(t); };
  }, [sel]);
  const status = NATIVE_REC ? { playing: nat.playing, duration: nat.duration, currentTime: nat.current } : expoStatus;

  // Play even when the ringer switch is silent (it's a deliberate action).
  useEffect(() => { setAudioModeAsync({ playsInSilentMode: true }).catch(() => {}); }, []);

  /* ★ The Mac VOLUME / MUTE (services/macAudio.ts) covers playback too — on a Mac a recording played
   *   here must not be the one sound the fader cannot reach. Off a Mac it is left alone. Set on
   *   every change and after each replace(), which hands the player a new item. */
  const { gain: macGain, onMac } = useMacAudio();
  useEffect(() => {
    if (!onMac) return;   // never touch the player anywhere else
    if (NATIVE_REC) { REC.recSetVolume?.(macGain); return; }
    try { player.volume = macGain; } catch { /* released player */ }
  }, [player, macGain, sel, onMac]);

  const load = useCallback(async () => {
    setRecs(null);
    try {
      const dir = FileSystem.documentDirectory ?? '';
      const names = await FileSystem.readDirectoryAsync(dir);
      const list: Rec[] = [];
      for (const n of names) {
        if (!/^VibeSDR_.*\.m4a$/i.test(n)) continue;
        const uri = dir + n;
        const info = await FileSystem.getInfoAsync(uri);
        if (!info.exists) continue;
        list.push(parseRec(n, uri, (info as any).size ?? 0, (info as any).modificationTime ?? 0));
      }
      const ix = await loadRecordingIndex();
      const groups = groupRecordings(list, (n) => ix[n]?.server, currentServer);
      const ordered: Rec[] = [];
      const out: Row[] = [];
      for (const g of groups) {
        out.push({ kind: 'h', server: g.server, count: g.recs.length });
        for (const rec of g.recs) { out.push({ kind: 'r', rec, i: ordered.length }); ordered.push(rec); }
      }
      setRows(out);
      setRecs(ordered);
      void pruneRecordingIndex(list.map((x) => x.name));
    } catch {
      setRows([]);
      setRecs([]);
    }
  }, [currentServer]);

  // Open/close lifecycle: tell the parent to pause the SDR, (re)load the list.
  useEffect(() => {
    if (visible) { onActiveChange?.(true); load(); }
    else { if (NATIVE_REC) REC.recStop?.(); else { try { player.pause(); } catch {} } setSel(null); onActiveChange?.(false); }
  // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [visible]);

  const togglePlay = useCallback((rec: Rec) => {
    if (sel === rec.uri) {
      if (NATIVE_REC) { if (status.playing) REC.recPause?.(); else REC.recResume?.(); return; }
      if (status.playing) player.pause();
      else { if (status.duration > 0 && status.currentTime >= status.duration - 0.2) player.seekTo(0); player.play(); }   // at the end ▶ starts again
      return;
    }
    setSel(rec.uri);
    if (NATIVE_REC) { setNat({ playing: true, current: 0, duration: 0 }); REC.recPlay?.(rec.path); REC.recInfo?.(`${rec.freq} ${rec.mode}`.trim(), `Recorded ${rec.when}`); return; }
    try {
      player.replace({ uri: rec.uri });
      player.seekTo(0);
      player.play();
    } catch {}
  }, [sel, status.playing, status.duration, status.currentTime, player]);

  const share = useCallback(async (rec: Rec) => {
    try {
      // Android: bare filesDir paths aren't shareable — wrap in Expo's content
      // provider. iOS: the native share takes the Documents path directly.
      if (Platform.OS === 'android') {
        const cu = await FileSystem.getContentUriAsync(rec.uri);
        REC.shareRecording?.(cu);
      } else {
        REC.shareRecording?.(rec.path);
      }
    } catch {}
  }, []);

  const remove = useCallback((rec: Rec) => {
    appAlert('Delete recording', `Delete "${rec.freq} ${rec.mode}" (${rec.when})?`, [
      { text: 'Cancel', style: 'cancel' },
      { text: 'Delete', style: 'destructive', onPress: async () => {
        try {
          if (sel === rec.uri) { if (NATIVE_REC) REC.recStop?.(); else { try { player.pause(); } catch {} } setSel(null); }
          await FileSystem.deleteAsync(rec.uri, { idempotent: true });
        } catch {}
        load();
      } },
    ]);
  }, [sel, player, load]);

  // ── Keyboard ────────────────────────────────────────────────────────────────
  //
  // ★ ONE SCHEME (2026-10-18): up / down (or W / S) move through the recordings, Enter plays and pauses, Back
  // (Backspace / Escape) closes the list. Backspace used to DELETE the highlighted recording — a destructive key that
  // now means back everywhere else, so deleting is the row's own ✕ (with its confirmation), by touch.
  //
  // ★ SHARE is deliberately absent. It hands off to the system share sheet, which is not ours
  // to drive — the same reason share is left off the keyboard path in the frequency card.
  const kbInUse = useKeyboardMode();
  const [navIdx, setNavIdx] = useState(0);
  const listRef = useRef<FlatList<Row> | null>(null);
  const kb = useRef({ recs, rows, navIdx, togglePlay: (_r: Rec) => {}, remove: (_r: Rec) => {}, onClose });
  kb.current = { recs, rows, navIdx, togglePlay, remove, onClose };

  useEffect(() => { if (visible) setNavIdx(0); }, [visible]);

  useRepeatingKeys(visible, (k: string) => {
    const { recs: all, navIdx: i } = kb.current;
    const rs = all ?? [];
    if (k === 'Back') { kb.current.onClose(); return true; }
    if (!rs.length) return;
    if (k === 'ArrowUp' || k === 'ArrowDown') {
      const next = Math.max(0, Math.min(rs.length - 1, i + (k === 'ArrowDown' ? 1 : -1)));
      setNavIdx(next);
      // ★ The list has headings between the recordings: scroll to the ROW that holds recording `next`.
      const at = kb.current.rows.findIndex((x) => x.kind === 'r' && x.i === next);
      try { if (at >= 0) listRef.current?.scrollToIndex({ index: at, viewPosition: 0.5, animated: true }); } catch {}
      return true;
    }
    if (k === 'Enter') { const r = rs[i]; if (r) kb.current.togglePlay(r); return true; }
  }, NAV_REPEAT_KEYS);

  const renderRec = useCallback(({ item, index }: { item: Rec; index: number }) => {
    // ★ Only while a keyboard or pad is driving (controller audit group H, 2026-10-20): the first row wore the ring for
    //   every touch user too, which read as a stuck selection.
    const navOn = kbInUse && index === navIdx;
    const isSel = sel === item.uri;
    const playing = isSel && status.playing;
    const dur = isSel ? status.duration : 0;
    const cur = isSel ? status.currentTime : 0;
    const frac = isSel && dur > 0 ? Math.min(1, cur / dur) : 0;
    return (
      <View style={[styles.row, isSel && styles.rowSel,
                    navOn && { borderColor: pt.ink.focus, borderWidth: 2 }]}>
        <View style={styles.rowTop}>
          {pt.metal ? (
            // ★ §10.3: dome keys — play lit while it plays, share plain, delete in the danger red.
            <PopupKey label={playing ? '❚❚' : '▶'} active={playing} onPress={() => togglePlay(item)} hitSlop={8}
              height={38} fontSize={13} accessibilityLabel={playing ? 'Pause' : 'Play'}
              style={{ width: 44, marginRight: 10, paddingHorizontal: 0 }} />
          ) : (
          <TouchableOpacity style={styles.playBtn} onPress={() => togglePlay(item)} hitSlop={8}>
            <Text style={styles.playIcon}>{playing ? '❚❚' : '▶'}</Text>
          </TouchableOpacity>
          )}
          <View style={styles.meta}>
            <Text style={styles.freq} numberOfLines={1}>{item.freq}  <Text style={styles.mode}>{item.mode}</Text></Text>
            <Text style={styles.sub} numberOfLines={1}>{item.when} · {fmtSize(item.size)}</Text>
          </View>
          {pt.metal ? (<>
            <PopupKey label="⤴" onPress={() => share(item)} hitSlop={6} height={32} fontSize={15}
              accessibilityLabel="Share" style={{ width: 38, marginLeft: 4, paddingHorizontal: 0 }} />
            <PopupKey label="🗑" danger onPress={() => remove(item)} hitSlop={6} height={32} fontSize={14}
              accessibilityLabel="Delete" style={{ width: 38, marginLeft: 4, paddingHorizontal: 0 }} />
          </>) : (<>
          <TouchableOpacity style={styles.actBtn} onPress={() => share(item)} hitSlop={6}>
            <Text style={styles.actIcon}>⤴</Text>
          </TouchableOpacity>
          <TouchableOpacity style={styles.actBtn} onPress={() => remove(item)} hitSlop={6}>
            <Text style={[styles.actIcon, styles.del]}>🗑</Text>
          </TouchableOpacity>
          </>)}
        </View>
        {isSel && (
          <View style={styles.progWrap}>
            <SeekBar key={item.uri} frac={frac} enabled={dur > 0} styles={styles}
              onSeek={(f) => { const t = f * dur; if (NATIVE_REC) REC.recSeek?.(t); else player.seekTo(t); }} />
            <Text style={styles.time}>{fmtTime(cur)} / {fmtTime(dur)}</Text>
          </View>
        )}
      </View>
    );
  }, [navIdx, kbInUse, sel, status.playing, status.duration, status.currentTime, togglePlay, share, remove, player, pt, styles]);

  const renderItem = useCallback(({ item }: { item: Row }) => item.kind === 'h' ? (
    <Text style={styles.group} numberOfLines={1} accessibilityRole="header">
      {item.server === NO_SERVER ? 'SERVER NOT RECORDED' : item.server.toUpperCase()}
      <Text style={styles.groupN}>{'  '}{item.count}</Text>
    </Text>
  ) : renderRec({ item: item.rec, index: item.i }), [renderRec, styles]);

  return (
    <Modal visible={visible} animationType="slide" onRequestClose={onClose} transparent={false}>
      {/* Modals render outside the app's SafeAreaProvider, so SafeAreaView reads
          zero insets (title drew under the status bar / notch). Own provider fixes it. */}
      <SafeAreaProvider>
      <SafeAreaView style={styles.root} edges={['top', 'bottom']}>
        {/* ★ §10.3 silver / black: the whole screen is the brushed plate; the list sits in a window. */}
        <PopupPlate radius={0} />
        <View style={styles.bar}>
          <Text style={styles.title}>RECORDINGS</Text>
          <View style={{ flexDirection: 'row', alignItems: 'center', gap: 10 }}>
          {pt.metal ? (
            <PopupKey label="✕" onPress={onClose} hitSlop={10} height={30} fontSize={14}
              accessibilityLabel="Close" style={{ width: 40, paddingHorizontal: 0 }} />
          ) : (
          <TouchableOpacity onPress={onClose} hitSlop={10}><Text style={styles.close}>✕</Text></TouchableOpacity>
          )}
          </View>
        </View>
        {/* ★ Keyboard hint in the header, only while a keyboard is in use — the same shape as
            the server list's subtitle. Share is absent because it hands off to the system
            sheet, which is not ours to drive. */}
        {kbInUse && (
          <Text style={styles.kbHint}>
            ↑↓ select · space play/pause · ⌫ delete · esc close
          </Text>
        )}
        <PopupWindow style={styles.listWrap} metalStyle={styles.listWin}>
        {recs == null ? (
          <View style={styles.center}><ActivityIndicator color="#3ddc84" /></View>
        ) : recs.length === 0 ? (
          <View style={styles.center}>
            <Text style={styles.empty}>No saved recordings</Text>
            <Text style={styles.emptySub}>Recordings you make with the ⏺ button appear here.</Text>
          </View>
        ) : (
          <FlatList
            ref={listRef}
            data={rows}
            extraData={[navIdx, renderRec]}
            keyExtractor={(r) => (r.kind === 'h' ? 'h:' + r.server : r.rec.uri)}
            renderItem={renderItem}
            /* ★ scroll lane: each row's own 12 pt side margin keeps its keys clear */
            contentContainerStyle={{ paddingVertical: 8 }}
          />
        )}
        </PopupWindow>
      </SafeAreaView>
      </SafeAreaProvider>
    </Modal>
  );
}

/* ★★ The default skin follows the user's colours (Stuart, 2026-10-12: "yes colours apply everywhere including
 *  directory if possible") — it was green whatever they were. Text in the TEXT colour; play key, progress fill
 *  and close in the CONTROLS colour; the selected recording in the selected-item meaning (green, white on green
 *  or teal text); delete stays red (a meaning). `d(metal, def)` keeps silver / black exactly as they were. */
const makeStyles = (pt: PopupTokens) => { const d = (metal: string, def: string) => (pt.metal ? metal : def); return StyleSheet.create({
  root: onMetal(pt, { flex: 1, backgroundColor: '#0a0d0b' }, { backgroundColor: pt.silver ? '#c9c6bf' : '#161719' }),
  listWrap: { flex: 1 },
  listWin:  { marginHorizontal: 10, marginBottom: 10 },
  bar: {
    flexDirection: 'row', alignItems: 'center', justifyContent: 'space-between',
    paddingHorizontal: 16, paddingVertical: 12,
    ...(pt.metal ? null : { borderBottomWidth: 1, borderBottomColor: pt.ink.border }),
  },
  title: onMetal(pt, { color: pt.ink.text, fontSize: 16, fontWeight: '800', letterSpacing: 2 }, { ...engraveText(pt), fontWeight: '700' }),
  close: { color: d('#ddd', pt.gold.close), fontSize: 20, fontWeight: '700' },
  center: { flex: 1, alignItems: 'center', justifyContent: 'center', padding: 24 },
  empty: { color: d('#ccc', pt.ink.textSoft), fontSize: 16, fontWeight: '700' },
  kbHint: { color: pt.metal ? pt.note : pt.ink.textDim, fontSize: 10, letterSpacing: 0.5, opacity: pt.metal ? 1 : 0.85,
            paddingHorizontal: 16, paddingBottom: 8 },
  emptySub: { color: d('#888', pt.ink.textDim), fontSize: 13, marginTop: 8, textAlign: 'center' },
  // ★ A server heading: the same small spaced capitals as the section labels elsewhere.
  group: onMetal(pt, { color: pt.ink.section, fontSize: 11, fontWeight: '800', letterSpacing: 2,
                       marginHorizontal: 16, marginTop: 14, marginBottom: 4 }, { ...engraveText(pt), fontWeight: '700' }),
  groupN: { color: pt.metal ? pt.note : pt.ink.textDim, fontWeight: '400', letterSpacing: 0 },
  row: {
    marginHorizontal: 12, marginVertical: 4, padding: 10,
    backgroundColor: 'rgba(255,255,255,0.04)', borderRadius: 10,
    borderWidth: 1, borderColor: 'transparent',
  },
  rowSel: { borderColor: d('rgba(61,220,132,0.6)', pt.ink.selected), backgroundColor: d('rgba(61,220,132,0.07)', pt.ink.selectedBg) },
  rowTop: { flexDirection: 'row', alignItems: 'center' },
  playBtn: {
    width: 38, height: 38, borderRadius: 19, marginRight: 10,
    alignItems: 'center', justifyContent: 'center',
    backgroundColor: pt.ink.keyBgAct, borderWidth: 1, borderColor: pt.gold.selBorder,
  },
  playIcon: { color: pt.gold.sel, fontSize: 14, fontWeight: '800' },
  meta: { flex: 1, minWidth: 0 },
  freq: { color: d('#fff', pt.ink.text), fontSize: 15, fontWeight: '700' },
  // ★ In the window on metal: the text colour (a readout), not the plate's engraved amber role.
  mode: { color: pt.metal ? pt.readout : pt.gold.amber, fontSize: 13, fontWeight: '700' },
  sub: { color: d('#9aa', pt.ink.textDim), fontSize: 12, marginTop: 2 },
  actBtn: { paddingHorizontal: 8, paddingVertical: 6, marginLeft: 2 },
  actIcon: { color: d('#bcd', pt.ink.key), fontSize: 18 },
  del: { color: '#ff7676' },   // destructive: a meaning, red on every colour
  progWrap: { marginTop: 10, flexDirection: 'row', alignItems: 'center' },
  /* the touch area: 34 pt tall round a 6 pt bar, the margins giving the extra height back to the row */
  progHit: { flex: 1, height: 34, marginVertical: -10, marginRight: 10, justifyContent: 'center' },
  progTrack: {
    height: 6, borderRadius: 3,
    backgroundColor: 'rgba(255,255,255,0.12)', overflow: 'hidden',
  },
  progFill: { height: 6, backgroundColor: d('#3ddc84', pt.gold.fill) },
  time: { color: d('#9aa', pt.ink.textDim), fontSize: 11, width: 78, textAlign: 'right' },
}); };
