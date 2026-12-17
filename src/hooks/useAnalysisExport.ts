/**
 * ★★ V12 EXPORT FOR ANALYSIS — the app's half (Stuart 12-11; the shared parts are utils/analysisExport.ts, zipStore.ts,
 * pngStore.ts; the web page's twin is web/client/src/analysisExport.ts).
 *
 * The key beside SIGNAL ID WIKI. Two paths:
 *  · CLEAN — a VibeServer that says hwinfo `cleanRec`: native record track 2 (VfoTrack.kt / VibeVfoTrack) opens its file,
 *    then {type:'cleanrec', on:true}; the server sends this listener a clean minute (format 5, tag 2 — before NR, the
 *    notches, the hiss ease and the squelch) while the speaker plays the ordinary stream as before.
 *  · AS HEARD — an older VibeServer, a KiwiSDR, OpenWebRX, UberSDR: the advice first ("turn NR, NB and AN off"), then
 *    RECORD AS IT IS records the ordinary stream for the minute on the main recorder (its record buffer cleared first, so
 *    nothing from before the press — cleaned audio — is in it).
 * Either way the spectrum rows that arrive meanwhile are kept, and after the minute one .zip — the audio (.m4a, the
 * recorder's own format), the view drawn from the raw rows (PNG), the bins (CSV) and the text file — goes to the share sheet.
 */
import { useCallback, useEffect, useRef, useState } from 'react';
import { Platform } from 'react-native';
import { File, Paths } from 'expo-file-system';
import * as FileSystemLegacy from 'expo-file-system/legacy';
import { ExportRows, renderView, spectrumCsv, analysisText, exportBaseName, dspFromHwinfo, type DspLine } from '../utils/analysisExport';
import { encodeIndexedPng } from '../utils/pngStore';
import { zipStore } from '../utils/zipStore';

export const EXPORT_SECONDS = 60;

export type ExportPhase =
  | { k: 'idle' }
  | { k: 'advice' }                                   // no clean copy here: the advice and RECORD AS IT IS
  | { k: 'asking' }
  | { k: 'recording'; clean: boolean; endsAt: number }
  | { k: 'making' }
  | { k: 'done'; text: string };

interface CleanClient { cleanRecOk?: boolean; lastHw?: Record<string, unknown> | null; cleanRec?: (on: boolean) => void }

export interface AnalysisExportDeps {
  /** The connected client (duck-typed: only a VibeServer has cleanRec). */
  client(): unknown;
  /** VFO A's tuning: dial, mode, passband edges relative to the dial. */
  tuning(): { vfoHz: number; mode: string; loHz: number; hiHz: number };
  serverName(): string;
  serverKind(): string;
  radioName(): string;
  /** The app's own DSP settings (NR, notch, squelch) — for backends that do not report theirs. */
  appDsp(): DspLine[];
  /** The native module with startVfoRecording / stopVfoRecording / startRecording / stopRecording / shareRecording. */
  native(): any;
  /** The main recorder is busy (the listener is recording) — RECORD AS IT IS cannot start. */
  mainRecBusy(): boolean;
  /** Tell the screen the main recorder is ours for the minute (its REC timer shows it) or free again. */
  setMainRec(on: boolean): void;
  alert(title: string, text: string): void;
}

export function useAnalysisExport(deps: AnalysisExportDeps) {
  const [phase, setPhase] = useState<ExportPhase>({ k: 'idle' });
  const d = useRef(deps); d.current = deps;
  const rowsRef = useRef<ExportRows | null>(null);
  const run = useRef<{ clean: boolean; startUtc: Date | null; reply: Record<string, unknown> | null; tuning: ReturnType<AnalysisExportDeps['tuning']>;
                       dsp: DspLine[]; timer: ReturnType<typeof setTimeout> | null; ask: ReturnType<typeof setTimeout> | null; finishing: boolean;
                       arm: (() => void) | null } | null>(null);

  const clear = useCallback(() => {
    const r = run.current;
    if (r?.timer) clearTimeout(r.timer);
    if (r?.ask) clearTimeout(r.ask);
    rowsRef.current = null;
    run.current = null;
  }, []);
  useEffect(() => () => {   // the screen goes: stop everything (the server stops on its own at 65 s anyway)
    const r = run.current;
    if (!r) return;
    if (r.clean) { (d.current.client() as CleanClient)?.cleanRec?.(false); void d.current.native()?.stopVfoRecording?.(2); }
    else { void d.current.native()?.stopRecording?.(); d.current.setMainRec(false); }
    clear();
  }, [clear]);

  /** Each spectrum frame (SDRScreen onSpectrum) — one ref read while nothing records. */
  const onRow = useCallback((bins: ArrayLike<number>, centreHz: number, spanHz: number) => {
    rowsRef.current?.push(bins, centreHz, spanHz);
  }, []);

  const finish = useCallback(async () => {
    const r = run.current;
    if (!r || r.finishing) return;
    r.finishing = true;
    if (r.timer) clearTimeout(r.timer);
    const rows = rowsRef.current?.rows ?? [];
    rowsRef.current = null;
    setPhase({ k: 'making' });
    const D = d.current, nat = D.native();
    const endUtc = new Date();
    let path: string | null = null;
    try {
      if (r.clean) { (D.client() as CleanClient)?.cleanRec?.(false); path = await nat?.stopVfoRecording?.(2); }
      else { path = await nat?.stopRecording?.(); D.setMainRec(false); }
    } catch { path = null; }
    if (!path) { clear(); setPhase({ k: 'done', text: r.clean ? 'No audio arrived from the server. Try again.' : 'The recording was stopped before the minute was up.' }); return; }
    try {
      const audio = new File(path.startsWith('file://') ? path : 'file://' + path);
      const audioBytes = await audio.bytes();
      const t = r.tuning;
      const title = `${(t.vfoHz / 1e6).toFixed(6)} MHZ  ${t.mode.toUpperCase()}  PASSBAND ${Math.round(t.loHz)} TO ${Math.round(t.hiHz)} HZ  ${D.serverName()}`;
      const img = renderView({ rows, vfoHz: t.vfoHz, passLoHz: t.vfoHz + t.loHz, passHiHz: t.vfoHz + t.hiHz, title });
      const reply = r.reply || {};
      const text = analysisText({
        appName: `VibeSDR app (${Platform.OS === 'ios' ? (Platform.isPad ? 'iPad' : Platform.isTV ? 'Apple TV' : 'iOS') : 'Android'})`,
        serverName: D.serverName(), serverKind: D.serverKind(), radio: D.radioName() || undefined,
        vfoHz: t.vfoHz, mode: t.mode, passLoHz: t.loHz, passHiHz: t.hiHz, startUtc: r.startUtc ?? endUtc, endUtc,
        audioFile: 'audio.m4a',
        audioFormat: r.clean
          ? `AAC in .m4a, 48000 Hz (the server's clean copy, sent as ${reply.codec === 'opus' ? 'Opus' : '16-bit PCM'}, re-encoded by the app's recorder)`
          : 'AAC in .m4a, 48000 Hz (the app\'s recorder, the stream as heard)',
        clean: r.clean, cleanTap: typeof reply.tap === 'string' ? reply.tap : undefined, nbInClean: reply.nb === true,
        dsp: r.dsp, rows, imageFile: 'view.png', csvFile: 'spectrum.csv',
        notes: r.clean ? undefined : ['If noise reduction, the noise blanker or a notch was on, this audio has been treated by it.'],
      });
      const enc = new TextEncoder();
      const files = [
        { name: 'signal-info.txt', data: enc.encode(text) },
        { name: 'audio.m4a', data: audioBytes },
        ...(img ? [{ name: 'view.png', data: encodeIndexedPng(img.width, img.height, img.pixels, img.palette) }] : []),
        ...(rows.length ? [{ name: 'spectrum.csv', data: enc.encode(spectrumCsv(rows)) }] : []),
      ];
      const name = exportBaseName(t.vfoHz, t.mode, r.startUtc ?? endUtc) + '.zip';
      const zf = new File(Paths.cache, name);
      try { zf.create({ overwrite: true }); } catch { /* exists: write overwrites */ }
      zf.write(zipStore(files, endUtc));
      try { audio.delete(); } catch { /* the zip has it; a leftover is harmless */ }
      clear();
      setPhase({ k: 'done', text: `Made ${name}. Share it with whoever helps you identify signals: a club, a forum, another app or an AI assistant.` });
      if (Platform.OS === 'android') {
        const cu = await FileSystemLegacy.getContentUriAsync(zf.uri);
        nat?.shareRecording?.(cu);
      } else nat?.shareRecording?.(zf.uri.replace(/^file:\/\//, ''));
    } catch (e) {
      clear();
      setPhase({ k: 'done', text: `Could not make the file: ${(e as Error)?.message || e}` });
    }
  }, [clear]);

  const begin = useCallback((clean: boolean) => {
    const D = d.current;
    const c = D.client() as CleanClient;
    rowsRef.current = new ExportRows();
    run.current = { clean, startUtc: null, reply: null, tuning: D.tuning(), finishing: false, timer: null, ask: null, arm: null,
                    dsp: c?.lastHw ? dspFromHwinfo(c.lastHw) : D.appDsp() };
    const t = run.current.tuning;
    const nat = D.native();
    const armMinute = () => {
      const rr = run.current;
      if (!rr) return;
      rr.startUtc = new Date();
      setPhase({ k: 'recording', clean, endsAt: Date.now() + EXPORT_SECONDS * 1000 });
      rr.timer = setTimeout(() => { void finish(); }, EXPORT_SECONDS * 1000);
    };
    if (clean) {
      setPhase({ k: 'asking' });
      Promise.resolve(nat?.startVfoRecording?.(2, Math.round(t.vfoHz), t.mode))
        .then(() => {
          if (!run.current) return;
          c.cleanRec?.(true);
          run.current.ask = setTimeout(() => {
            if (run.current && !run.current.startUtc) { void nat?.stopVfoRecording?.(2); clear(); setPhase({ k: 'done', text: 'The server did not answer. Try again in a moment.' }); }
          }, 6000);
        })
        .catch((e: Error) => { clear(); setPhase({ k: 'done', text: `This app build cannot record the unprocessed audio (${e?.message || e}). Update the app.` }); });
      run.current.arm = armMinute;   // the minute starts on the server's on:true (onCleanRec)
      return;
    }
    if (D.mainRecBusy()) { clear(); setPhase({ k: 'idle' }); D.alert('Export for analysis', 'A recording is already running. Stop it first, then try again.'); return; }
    try { nat?.clearRecordBuffer?.(); } catch { /* an older build: no buffer to clear */ }
    D.setMainRec(true);
    Promise.resolve(nat?.startRecording?.(Math.round(t.vfoHz), t.mode))
      .then(() => armMinute())
      .catch((e: Error) => { D.setMainRec(false); clear(); setPhase({ k: 'done', text: `Could not start recording: ${e?.message || e}` }); });
  }, [clear, finish]);

  /** The press (the mode menu's key). */
  const start = useCallback(() => {
    if (run.current) return;
    const c = d.current.client() as CleanClient | null;
    if (c?.cleanRecOk && typeof c.cleanRec === 'function') begin(true);
    else setPhase({ k: 'advice' });
  }, [begin]);

  /** The server's word ({type:'cleanrec', …}) — VibeServerWsClient's onCleanRec. */
  const onCleanRec = useCallback((m: Record<string, unknown>) => {
    const r = run.current;
    if (!r || !r.clean || r.finishing) return;   // ★ our own "off" is answered too
    if (m.on === true) {
      if (!r.startUtc) { if (r.ask) clearTimeout(r.ask); r.reply = m; r.arm?.(); }
      return;
    }
    if (typeof m.error === 'string') {
      void d.current.native()?.stopVfoRecording?.(2);
      clear();
      setPhase({ k: 'done', text: `No unprocessed audio: ${m.error}.` });
      return;
    }
    if (r.startUtc) void finish();   // ended early by the server (its 65 s limit): keep what came
  }, [clear, finish]);

  const cancel = useCallback(() => {
    const r = run.current;
    if (r && !r.finishing) {
      const nat = d.current.native();
      if (r.clean) { (d.current.client() as CleanClient)?.cleanRec?.(false); void nat?.stopVfoRecording?.(2); }
      else { void nat?.stopRecording?.(); d.current.setMainRec(false); }
    }
    clear();
    setPhase({ k: 'idle' });
  }, [clear]);

  return {
    phase, start, cancel, onRow, onCleanRec,
    /** ★ 12-17 frames must carry their bins while this records rows (SDRScreen onSpectrum → setWantBins). */
    wantsRows: useCallback(() => rowsRef.current != null, []),
    recordAsIs: useCallback(() => begin(false), [begin]),
    close: useCallback(() => setPhase({ k: 'idle' }), []),
  };
}
