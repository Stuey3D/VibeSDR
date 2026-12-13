/**
 * ★★ V12 EXPORT FOR ANALYSIS — the web page's half (Stuart 12-11; the shared parts are src/utils/analysisExport.ts).
 *
 * The key beside SIGNAL ID WIKI in the mode menu. The page always comes from the server it talks to, so a page with the key
 * talks to a server with the clean feed (hwinfo cleanRec) — there is no "as heard" path here (Stuart 12-11: the fallback is
 * the app's, for older servers and Kiwi / OpenWebRX). Press → {type:'cleanrec', on:true} → the server sends a second
 * stream (format 5, tag 2) that AudioPlayer.cleanTrack records; the spectrum rows that arrive meanwhile are kept. After a
 * minute: a .zip of the audio (WAV), the view (PNG from the raw rows), the bins (CSV) and the text file, downloaded.
 * Loaded the first time it is pressed (lazyModule): nothing here costs the page until then.
 */
import { ExportRows, renderView, spectrumCsv, analysisText, exportBaseName, dspFromHwinfo, type DspLine } from '../../../src/utils/analysisExport';
import { zipStore } from '../../../src/utils/zipStore';
import type { VfoTrack } from './audio';

export interface WebExportDeps {
  send(obj: Record<string, unknown>): void;
  cleanTrack(): VfoTrack | null;
  tuning(): { vfoHz: number; mode: string; loHz: number; hiHz: number };
  hw(): Record<string, unknown> | null;
  serverName(): string;
  radioName(): string;
  /** Settings the page itself holds (the squelch, the page's own NR) — the server's come from hwinfo. */
  pageDsp(): DspLine[];
  /** Spectrum rows to `fn` while set (main.ts's onBins), null to stop. */
  setRowTap(fn: ((bins: Float32Array, centreHz: number, spanHz: number) => void) | null): void;
}

const SECONDS = 60;
let run: {
  deps: WebExportDeps; rows: ExportRows; panel: HTMLDivElement; line: HTMLDivElement; key: HTMLButtonElement;
  started: number; startUtc: Date | null; timer: number; reply: Record<string, unknown> | null;
  tuning: ReturnType<WebExportDeps['tuning']>; dsp: DspLine[]; done: boolean; finishing: boolean;
} | null = null;

function panel(): { panel: HTMLDivElement; line: HTMLDivElement; key: HTMLButtonElement } {
  const p = document.createElement('div');
  p.id = 'mExport';
  p.setAttribute('role', 'status');
  const h = document.createElement('div');
  h.className = 'mExportHead';
  h.textContent = 'EXPORT FOR ANALYSIS';
  const line = document.createElement('div');
  line.className = 'mExportLine';
  const key = document.createElement('button');
  key.className = 'mModeClose';
  key.textContent = 'CANCEL';
  p.append(h, line, key);
  document.body.appendChild(p);
  return { panel: p, line, key };
}

function end(msg?: string) {
  const r = run;
  if (!r) return;
  r.done = true;
  clearInterval(r.timer);
  r.deps.setRowTap(null);
  if (msg) {
    r.line.textContent = msg;
    r.key.textContent = 'CLOSE';
    r.key.onclick = () => { r.panel.remove(); if (run === r) run = null; };
  } else { r.panel.remove(); run = null; }
}

/** The press. */
export function startExport(deps: WebExportDeps) {
  if (run && !run.done) return;
  run?.panel.remove();
  const track = deps.cleanTrack();
  if (!track) return;
  const { panel: p, line, key } = panel();
  const r = run = {
    deps, rows: new ExportRows(), panel: p, line, key, started: Date.now(), startUtc: null as Date | null, timer: 0,
    reply: null as Record<string, unknown> | null, tuning: deps.tuning(), dsp: [...dspFromHwinfo(deps.hw()), ...deps.pageDsp()], done: false, finishing: false,
  };
  line.textContent = 'Asking the server for 1 minute of unprocessed audio…';
  key.onclick = () => {
    deps.send({ type: 'cleanrec', on: false });
    track.stop();   // discarded
    end();
  };
  track.start();
  deps.setRowTap((bins, c, span) => r.rows.push(bins, c, span));
  deps.send({ type: 'cleanrec', on: true });
  r.timer = window.setInterval(() => {
    if (r.done || r.finishing) return;
    if (!r.startUtc) {
      if (Date.now() - r.started > 6000) { track.stop(); end('The server did not answer. Try again in a moment.'); }
      return;
    }
    const left = Math.max(0, SECONDS - Math.floor((Date.now() - r.startUtc.getTime()) / 1000));
    line.textContent = `Recording 1 minute of unprocessed audio… ${Math.floor(left / 60)}:${String(left % 60).padStart(2, '0')} left`;
    if (left <= 0) { deps.send({ type: 'cleanrec', on: false }); void finish(); }
  }, 250);
}

/** The server's word ({type:'cleanrec', …}). */
export function onCleanRec(m: Record<string, unknown>) {
  const r = run;
  if (!r || r.done || r.finishing) return;   // ★ our own "off" is answered too — never a second finish
  if (m.on === true) {
    if (!r.startUtc) { r.startUtc = new Date(); r.reply = m; r.line.textContent = `Recording 1 minute of unprocessed audio… 1:00 left`; }
    return;
  }
  if (typeof m.error === 'string') { r.deps.cleanTrack()?.stop(); end(`No unprocessed audio: ${m.error}.`); return; }
  // the server ended it early (its 65 s limit, the listener's socket gone) — keep what came
  if (r.startUtc) void finish();
}

async function finish() {
  const r = run;
  if (!r || r.done || r.finishing) return;
  r.finishing = true;
  clearInterval(r.timer);
  r.deps.setRowTap(null);
  r.line.textContent = 'Making the file…';
  r.key.hidden = true;
  const endUtc = new Date();
  const wav = r.deps.cleanTrack()?.stop() ?? null;
  if (!wav) { r.key.hidden = false; end('No audio arrived from the server. Try again.'); return; }
  try {
    const wavBytes = new Uint8Array(await wav.arrayBuffer());
    const ch = wavBytes.length > 24 ? wavBytes[22] : 1;
    const t = r.tuning;
    const title = `${(t.vfoHz / 1e6).toFixed(6)} MHZ  ${t.mode.toUpperCase()}  PASSBAND ${Math.round(t.loHz)} TO ${Math.round(t.hiHz)} HZ  ${r.deps.serverName()}`;
    const img = renderView({ rows: r.rows.rows, vfoHz: t.vfoHz, passLoHz: t.vfoHz + t.loHz, passHiHz: t.vfoHz + t.hiHz, title });
    let png: Uint8Array | null = null;
    if (img) {
      const cv = document.createElement('canvas');
      cv.width = img.width; cv.height = img.height;
      const ctx = cv.getContext('2d');
      if (ctx) {
        const id = ctx.createImageData(img.width, img.height);
        for (let i = 0; i < img.pixels.length; i++) {
          const c = img.palette[img.pixels[i]];
          id.data[i * 4] = c[0]; id.data[i * 4 + 1] = c[1]; id.data[i * 4 + 2] = c[2]; id.data[i * 4 + 3] = 255;
        }
        ctx.putImageData(id, 0, 0);
        const blob = await new Promise<Blob | null>((res) => cv.toBlob(res, 'image/png'));
        if (blob) png = new Uint8Array(await blob.arrayBuffer());
      }
    }
    const reply = r.reply || {};
    const text = analysisText({
      appName: `VibeSDR web page (${location.host})`, serverName: r.deps.serverName(), serverKind: 'VibeServer', radio: r.deps.radioName() || undefined,
      vfoHz: t.vfoHz, mode: t.mode, passLoHz: t.loHz, passHiHz: t.hiHz, startUtc: r.startUtc ?? new Date(r.started), endUtc,
      audioFile: 'audio.wav',
      audioFormat: `WAV, 16-bit PCM, 48000 Hz, ${ch === 2 ? 'stereo' : 'mono'} (sent by the server as ${reply.codec === 'opus' ? 'Opus' : '16-bit PCM'}, decoded by the page)`,
      clean: true, cleanTap: typeof reply.tap === 'string' ? reply.tap : undefined, nbInClean: reply.nb === true,
      dsp: r.dsp, rows: r.rows.rows, imageFile: 'view.png', csvFile: 'spectrum.csv',
    });
    const enc = new TextEncoder();
    const files = [
      { name: 'signal-info.txt', data: enc.encode(text) },
      { name: 'audio.wav', data: wavBytes },
      ...(png ? [{ name: 'view.png', data: png }] : []),
      ...(r.rows.rows.length ? [{ name: 'spectrum.csv', data: enc.encode(spectrumCsv(r.rows.rows)) }] : []),
    ];
    const zip = zipStore(files, endUtc);
    const name = exportBaseName(t.vfoHz, t.mode, r.startUtc ?? endUtc) + '.zip';
    const url = URL.createObjectURL(new Blob([zip as BlobPart], { type: 'application/zip' }));
    const a = document.createElement('a');
    a.href = url; a.download = name; a.rel = 'noopener';
    document.body.appendChild(a); a.click(); a.remove();
    setTimeout(() => URL.revokeObjectURL(url), 30_000);
    r.key.hidden = false;
    end(`Saved ${name} — share it with whoever helps you identify signals: a club, a forum, another app or an AI assistant.`);
  } catch (e) {
    r.key.hidden = false;
    end(`Could not make the file: ${(e as Error)?.message || e}`);
  }
}
