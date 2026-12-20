/** test_known_labels_feed.ts — ★★★ 12-20 the voice and satellite labels merged by the waterfall (src/hooks/useKnownLabels.ts), not the
 *  SDR screen: the same list, in the same order, as the screen's own chain made; and no new list reaches the screen's state again.
 *  Run: npx tsx scripts/test_known_labels_feed.ts */
import { readFileSync } from 'node:fs';
import { mergeKnownLabels, type KnownLabelFeed } from '../src/hooks/useKnownLabels';
import { makeLive } from '../src/utils/liveValue';
import { parseSatLabels, satLabelSignals, withSatLabels, sameSatLabels, KNOWN_SIGNALS, type KnownSignal, type SatLabelEntry } from '../src/utils/knownSignals';
import { orbLabelPlan } from '../src/utils/orbcommView';
import { withSkimLabels } from '../src/services/bandSkim';
import { voiceMarks, parseVoices, VOICE_STALE_MS, type VoiceList } from '../src/services/voiceSkim';
import { withIsmChannels } from '../src/utils/ismChannels';
let pass = 0, fail = 0; const ok = (c: boolean, m: string) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${m}`); };
const now = 1_766_000_000_000;
const sats = parseSatLabels({ sats: [{ id: 'ISS', n: 'ISS', norad: 25544, tx: 'Voice / SSTV', hz: 145802254, r: -20, el: 38, m: 'nfm' },
  { id: 'O', n: 'ORBCOMM FM114', norad: 41179, tx: 'Data', hz: 137500000, lo: 137000000, hi: 138000000, r: 3, el: 20, m: 'nfm' }] });
const V = { v: 1, on: true, at: now - 1000, list: null } as unknown;
const voices = { on: true, at: now - 1000, v: [{ id: 1, lo: 7_150_000, hi: 7_152_700, sb: 'lsb', sure: true, st: 'voice', conf: 88, on: true },
  { id: 2, lo: 14_200_000, hi: 14_202_700, sb: 'usb', sure: false, st: 'voice', conf: 60, on: true }] } as unknown as VoiceList; void V; void parseVoices;
const base = [...KNOWN_SIGNALS].sort((a, b) => a.hz - b.hz).slice(0, 60) as KnownSignal[];
const skim = [{ ...base[0], hz: 7_030_000, label: 'CW' }] as KnownSignal[], ism = [{ ...base[1], hz: 868_100_000, label: 'LoRa' }] as KnownSignal[];
const old = (b: KnownSignal[] | null, s: SatLabelEntry[], sk: KnownSignal[], v: VoiceList | null, on: boolean, i: KnownSignal[]) => {   // ★ SDRScreen's chain before 12-20
  const plan = orbLabelPlan(s, null), ws = !b || !plan.entries.length ? b : withSatLabels(b, satLabelSignals(plan.entries));
  return withIsmChannels(withSkimLabels(ws, [...sk, ...(on ? voiceMarks(v, now) : [])].sort((x, y) => x.hz - y.hz)), i);
};
const feed = (o: Partial<KnownLabelFeed>): KnownLabelFeed => ({ base, sats: makeLive(sats), orb: null, skim, voices: makeLive<VoiceList | null>(voices), voiceNow: { current: voices }, voiceOn: true, ism, ...o });
let same = true, n = 0;
for (const b of [base, null]) for (const s of [sats, []]) for (const sk of [skim, []]) for (const on of [true, false]) for (const i of [ism, []]) {
  n++; if (JSON.stringify(mergeKnownLabels(feed({ base: b, skim: sk, voiceOn: on, ism: i }), s, voices, now)) !== JSON.stringify(old(b, s, sk, voices, on, i))) same = false;
}
ok(same, `the same labels in the same order as the screen made (${n} combinations)`);
const full = mergeKnownLabels(feed({}), sats, voices, now)!;
ok(full.some((x) => x.src === 'voice') && full.some((x) => /ISS/.test(x.label)) && full.some((x) => x.label === 'LoRa'), 'voice, satellite and ISM marks are all in it');
ok(!mergeKnownLabels(feed({ voiceNow: { current: { ...voices, at: now - VOICE_STALE_MS - 1 } } }), [], voices, now)!.some((x) => x.src === 'voice'), 'a voice list gone stale draws nothing');
ok(mergeKnownLabels(feed({ voiceNow: { current: voices } }), [], { ...voices, at: now - VOICE_STALE_MS - 1 }, now)!.some((x) => x.src === 'voice'), 'steady voices: the newest list counts, not the drawn one');
let woke = 0; const live = makeLive<SatLabelEntry[]>(sats); live.subscribe(() => woke++);
for (let k = 1; k <= 4; k++) { const e = sats.map((x) => ({ ...x, hz: x.hz + 10 * k })); if (!sameSatLabels(live.get(), e)) live.set(e); }
ok(woke === 0, 'a few Hz of Doppler wakes nobody');
const scr = readFileSync('src/screens/SDRScreen.tsx', 'utf8');
ok(!/setVoiceList|setSatLabels/.test(scr) && /voiceLive\.set\(l\)/.test(scr) && /satLive\.set\(es\)/.test(scr), '★★★ neither list is SDRScreen state');
const bar = readFileSync('src/components/ControlsBar.tsx', 'utf8'), deck = bar.slice(bar.indexOf('\nfunction ControlsBar('));
ok(deck.length > 1000 && !/useAmSyncShown\(\)/.test(deck) && /useAmSyncSelect\(/.test(deck), '★★ the bar does not follow the AM-sync figure; only its text does');
console.log(`\n${pass} passed, ${fail} failed`); process.exit(fail ? 1 : 0);
