// test_ism_channels.ts — ★★ b98 THE ISM DECODER'S CHANNELS, NAMED (src/utils/ismChannels.ts) and the ONE layout rule both
// places draw them with (knownSignals.ts labelLayout — the radio's spectrum; mapWfModel.ts mapWfLabelLayout — the map
// drawer's waterfall). Stuart 11-28: "the ism band could do with the frequency labels that the mini waterfall gets", and
// the drawer's own labels overlapped ("FAI LoRaWAN", "MeshCor|Meshtastic", "Me Mesh MeshCore").
// Proves: names / short forms / heard from the report alone; never two boxes overlapping, never one past the edge, never a
// box over another label's line; full labels where there is room, then "MC 868.163", then "868.163", then left off (the
// quiet ones first); the x is the channel's exact frequency at any zoom; display only (no tap).   npx tsx scripts/test_ism_channels.ts
import { ismChannels, ismChannelSignals, ismChannelsKey, withIsmChannels, ismChsHold, ISM_CHS_HOLD_MS, ISM_HEARD_S, ISM_PRIO_HEARD, ISM_PRIO_QUIET, type IsmChsHeld } from '../src/utils/ismChannels';
import { labelLayout, knownLabelHit, knownLabelColour, ISM_LABEL_COLOUR, ISM_QUIET_COLOUR, ISM_LABEL_MAX, LABEL_GAP, LABEL_ROWS_MAX, type KnownSignal, type PlacedLabel } from '../src/utils/knownSignals';
import { wfModelIsm, wfModelChannels, mapWfLabelLayout, MWF_LABEL_ROWS, type MapWfPlaced } from '../src/utils/mapWfModel';
import { vfoLabelLayout } from '../src/utils/tunedStation';

let pass = 0, fail = 0;
const ok = (c: boolean, what: string) => { c ? pass++ : fail++; console.log(`  ${c ? 'ok  ' : 'FAIL'} ${what}`); };

// ── the Pi 500's 868 MHz SRD plan as the server lists it (lora.chs: 19 channels, 867.837–869.913 MHz) ──
const CHS = [
  { hz: 867_900_000, bw: 125e3, net: 'lorawan' }, { hz: 868_100_000, bw: 125e3, net: 'lorawan' },
  { hz: 868_163_000, bw: 62.5e3, net: 'meshcore' }, { hz: 868_200_000, bw: 125e3, net: 'fanet' },
  { hz: 868_300_000, bw: 125e3, net: 'lorawan' }, { hz: 868_500_000, bw: 125e3, net: 'lorawan' },
  { hz: 868_731_000, bw: 62.5e3, net: 'meshcore' }, { hz: 868_863_000, bw: 62.5e3, net: 'meshcore' },
  { hz: 869_024_000, bw: 62.5e3, net: 'meshcore' }, { hz: 869_071_000, bw: 62.5e3, net: 'meshcore' },
  { hz: 869_432_000, bw: 62.5e3, net: 'meshcore' }, { hz: 869_462_500, bw: 250e3, net: 'meshtastic' },
  { hz: 869_495_000, bw: 62.5e3, net: 'meshcore' }, { hz: 869_525_000, bw: 250e3, net: 'meshtastic' },
  { hz: 869_588_000, bw: 62.5e3, net: 'meshcore' }, { hz: 869_618_000, bw: 62.5e3, net: 'meshcore' },
  { hz: 869_650_000, bw: 125e3, net: 'loraaprs' }, { hz: 869_850_000, bw: 62.5e3, net: '' },
  { hz: 869_881_750, bw: 62.5e3, net: 'meshcom' },
];
const REPORT = {
  centre: 868_600_000, rate: 2.56e6, band: '868', bandName: '868 MHz SRD',
  lora: { chs: CHS },
  devices: [
    { kind: 'meshcore', freq: 868_164_200, seen: 3 },     // a MeshCore frame 1.2 kHz off its channel, 3 s ago → heard
    { kind: 'meshcore', freq: 869_618_000, seen: 400 },   // long ago → quiet
    { kind: 'sensor', freq: 868_300_000, seen: 1 },       // a sensor (FSK) on a LoRaWAN channel: never makes it heard
    { kind: 'lorawan', freq: 999_000_000, seen: 1 },      // outside every channel: nothing
  ],
  msgs: [{ freq: 869_525_000, ago: 20 }],                 // a public Meshtastic message 20 s ago → heard
};

console.log('── the channels: the server\'s list, named, heard from the report alone ──');
const chs = ismChannels(REPORT);
ok(chs.length === 19, `19 channels (${chs.length})`);
ok(chs.every((c, i) => i === 0 || chs[i - 1].hz <= c.hz), 'sorted by frequency');
const at = (hz: number) => chs.find((c) => c.hz === hz)!;
ok(at(868_163_000).label === 'MeshCore 868.163' && at(868_163_000).short === 'MC 868.163' && at(868_163_000).freq === '868.163', 'MeshCore 868.163 / MC 868.163 / 868.163');
ok(at(869_525_000).label === 'Meshtastic 869.525' && at(869_525_000).short === 'MT 869.525', 'Meshtastic 869.525 / MT');
ok(at(867_900_000).label === 'LoRaWAN 867.900' && at(867_900_000).short === 'LW 867.900', 'LoRaWAN 867.900 / LW');
ok(at(868_200_000).label === 'FANET 868.200', 'FANET 868.200');
ok(at(869_850_000).label === 'LoRa 869.850', 'no network named → LoRa 869.850');
// ★★ b100 the map drawer's names (Stuart 11-29: "the labels just need to say lora ch1 meshcore ch1 etc")
{
  const mcs = chs.filter((c) => c.net === 'meshcore');
  ok(mcs.length > 0 && mcs.every((c, i) => c.ch === i + 1 && c.chLabel === `MeshCore Ch${i + 1}` && c.chShort === `MC Ch${i + 1}`), `b100: MeshCore channels numbered up the band (${mcs.map((c) => c.chLabel).join(', ')})`);
  const loras = chs.filter((c) => !['meshcore', 'meshtastic', 'lorawan', 'loraaprs', 'fanet', 'meshcom'].includes(c.net));
  ok(loras.every((c, i) => c.chLabel === `LoRa Ch${i + 1}`), `b100: un-named channels count as one LoRa network (${loras.map((c) => c.chLabel).join(', ')})`);
  ok(chs.every((c) => c.label.endsWith(c.freq)), 'b100: the radio\'s spectrum labels keep the frequency');
}
ok(at(868_163_000).heard, 'a frame 1.2 kHz off the channel, 3 s ago → heard');
ok(at(869_525_000).heard, 'a public message on it 20 s ago → heard');
ok(!at(869_618_000).heard, `a frame ${400} s ago (> ${ISM_HEARD_S} s) → quiet`);
ok(!at(868_300_000).heard, 'a non-LoRa sensor on a LoRa channel → never heard');
ok(chs.filter((c) => c.heard).length === 2, 'exactly the two heard');
ok(ismChannels({ lora: { chs: [] } }).length === 0 && ismChannels(null).length === 0 && ismChannels({}).length === 0, 'no list (an older server, no LoRa) → none');
ok(ismChannels({ lora: { chs: [{ hz: 868e6 }, { hz: NaN }, { hz: -5 }] as any } }).length === 1, 'junk channels dropped, a missing width = 125 kHz');

console.log('── as spectrum labels ──');
const sigs = ismChannelSignals(REPORT);
ok(sigs.length === 19 && sigs.every((s) => s.src === 'ism' && s.dec === '' && !!s.ism), 'one label per channel, src ism, no decoder');
const mc = sigs.find((s) => s.hz === 868_163_000)!;
ok(mc.prio === ISM_PRIO_HEARD && sigs.find((s) => s.hz === 869_618_000)!.prio === ISM_PRIO_QUIET, 'heard wins a collision (higher priority)');
ok(mc.lo === 868_131_750 && mc.hi === 868_194_250, 'its channel width as the span bar (62.5 kHz)');
ok(JSON.stringify(mc.alts) === JSON.stringify(['MC 868.163', '868.163']), 'shorter forms: MC 868.163, then 868.163');
ok(knownLabelColour(mc) === ISM_LABEL_COLOUR && knownLabelColour(sigs.find((s) => s.hz === 869_618_000)!) === ISM_QUIET_COLOUR, 'colour: bright heard, dim quiet');
const k1 = ismChannelsKey(sigs);
ok(k1 === ismChannelsKey(ismChannelSignals({ ...REPORT, devices: [...REPORT.devices, { kind: 'meshcore', freq: 868_163_000, seen: 30 }] })), 'key unchanged by a report that changes nothing drawn');
ok(k1 !== ismChannelsKey(ismChannelSignals({ ...REPORT, devices: [] })), 'key changes when a channel goes quiet');
ok(withIsmChannels(null, []) === null && withIsmChannels(null, sigs)!.length === 19, 'merged: none → unchanged; the channels alone');

// ── the layout checks (the spectrum's labelLayout) ──
const MEAS = (t: string) => t.length * 6.2 + 6;   // web: 10 px monospace ≈ 6.0 px a char, + 3 px padding each side
function checkLayout(name: string, placed: readonly PlacedLabel[], width: number, lo: number, span: number, measure = MEAS, gap = LABEL_GAP) {
  let overlap = 0, outside = 0, offCarrier = 0, overLine = 0, badText = 0, badX = 0;
  for (const p of placed) {
    if (p.lx < -0.01 || p.lx + p.w > width + 0.01) outside++;
    if (p.x < p.lx - 1.01 || p.x > p.lx + p.w + 1.01) offCarrier++;
    const exp = (p.sig.hz - lo) / span * width;
    if (Math.abs(p.x - exp) > 0.01) badX++;
    const text = p.lines ? p.lines[0] : p.sig.label;
    if (p.sig.src === 'ism' && ![p.sig.label, ...(p.sig.alts ?? [])].includes(text)) badText++;
    if (Math.abs(p.w - measure(text)) > 0.01) badText++;
    for (const q of placed) {
      if (q === p) continue;
      if (q.row === p.row && p.lx < q.lx + q.w + gap - 0.01 && q.lx < p.lx + p.w + gap - 0.01) overlap++;
      // a box on a higher row never sits over the line rising from a lower row's label
      if (q.row > p.row && p.x >= q.lx - 1 && p.x <= q.lx + q.w + 1) overLine++;
    }
  }
  ok(overlap === 0, `${name}: no two boxes overlap on a row (gap ${gap} px kept)`);
  ok(outside === 0, `${name}: every box inside 0..${width} px`);
  ok(offCarrier === 0, `${name}: every box over its own carrier`);
  ok(overLine === 0, `${name}: no box over another label's line`);
  ok(badX === 0, `${name}: each line at its channel's exact frequency`);
  ok(badText === 0, `${name}: the text is the label or one of its short forms, its box its measured width`);
}
const textOf = (p: PlacedLabel) => (p.lines ? p.lines[0] : p.sig.label);

console.log('── the radio\'s spectrum: two zooms of the 2.56 MHz capture ──');
{ // the whole capture across a desktop window — every channel, full names where they fit
  const lo = 867.32e6, span = 2.56e6, W = 2380;
  const placed = labelLayout(sigs, lo, span, W, MEAS, 868.6e6);
  checkLayout('2.56 MHz at 2380 px', placed, W, lo, span);
  // (869.43–869.53 MHz holds four channels in 93 kHz = 86 px: one quiet one may have no room even as a frequency)
  ok(placed.length >= 18 && sigs.filter((s) => s.ism!.heard).every((s) => placed.some((p) => p.sig === s)), `all but at most one quiet placed (${placed.length} of 19), every heard one`);
  ok(placed.filter((p) => !p.lines).length >= 12, `most at full name (${placed.filter((p) => !p.lines).length} of 19)`);
  ok(placed.every((p) => p.row < LABEL_ROWS_MAX), 'within the label rows');
}
{ // zoomed ×8 onto 869.4–869.72 MHz: channels far apart → every one in view at its full name, the rest out of view
  const lo = 869.40e6, span = 0.32e6, W = 2380;
  const placed = labelLayout(sigs, lo, span, W, MEAS, 869.56e6);
  checkLayout('320 kHz at 2380 px', placed, W, lo, span);
  const inView = sigs.filter((s) => s.hz >= lo && s.hz <= lo + span);
  ok(placed.length === inView.length && placed.every((p) => !p.lines), `zoomed in: all ${inView.length} in view, every one its full name`);
  const p = placed.find((q) => q.sig.hz === 869_525_000)!;
  ok(Math.abs(p.x - (869_525_000 - lo) / span * W) < 0.01, 'Meshtastic 869.525 at its exact x');
}
{ // a phone (390 px) at the whole capture: stack, then shorten, then freq only, then left off — the quiet ones first
  const lo = 867.32e6, span = 2.56e6, W = 390;
  const placed = labelLayout(sigs, lo, span, W, MEAS, 868.6e6);
  checkLayout('2.56 MHz at 390 px', placed, W, lo, span);
  const texts = placed.map(textOf);
  ok(texts.some((t) => /^(MC|MT|LW|FN|APRS|MCM|LoRa) \d/.test(t)) || texts.some((t) => /^\d{3}\.\d{3}$/.test(t)), `crowded: short forms used (${texts.join(' | ')})`);
  ok(!texts.some((t) => t.includes('…')), 'never cut with "…" — a channel keeps a readable form or is left off');
  ok(placed.some((p) => p.sig.hz === 868_163_000) && placed.some((p) => p.sig.hz === 869_525_000), 'both HEARD channels kept');
  ok(placed.length < 19, `some quiet ones left off for room (${placed.length} of 19 shown)`);
}
{ // the cap: ISM channels count apart from LABEL_MAX
  const others: KnownSignal[] = Array.from({ length: 14 }, (_, i) => ({ hz: 867.35e6 + i * 1e3, label: `B${i}`, dec: '', dialHz: 0, mode: 'usb', prio: 4, src: 'personal' }));
  const placed = labelLayout(withIsmChannels(others, sigs)!, 867.32e6, 2.56e6, 6000, MEAS, 868.6e6);
  const alone = labelLayout(sigs, 867.32e6, 2.56e6, 6000, MEAS, 868.6e6);
  const nIsm = placed.filter((p) => p.sig.src === 'ism').length;
  ok(nIsm === alone.length && nIsm > 12, `as many ISM channels placed beside other labels as alone (${nIsm}; their own cap ${ISM_LABEL_MAX}, not LABEL_MAX)`);
  ok(placed.filter((p) => p.sig.src !== 'ism').length <= 12, 'the others still capped at LABEL_MAX');
}
{ // with the VFO box (vfoLabelLayout, what both clients call): the channels still never overlap
  const W = 800, lo = 867.32e6, span = 2.56e6;
  const plan = vfoLabelLayout(sigs, lo, span, W, MEAS, 868.6e6, [{ row: 0, x0: 0, x1: 30, labelsOnly: true }], null, () => ({ label: null, highlight: -1 }));
  checkLayout('vfoLabelLayout 800 px', plan.placed, W, lo, span);
}
{ // a tap on an ISM channel is never a label tap (display only: ISM holds the whole radio)
  const placed = labelLayout(sigs, 867.32e6, 2.56e6, 2380, MEAS, 868.6e6);
  const p = placed[0];
  ok(knownLabelHit(placed, p.lx + p.w / 2, 100 - p.row * 14 + 6, (r) => 100 - r * 14, 13) === null, 'knownLabelHit ignores an ISM channel');
  const bm: KnownSignal = { hz: p.sig.hz, label: 'MY MARK', dec: '', dialHz: p.sig.hz, mode: 'usb', prio: 9, src: 'personal' };
  const pl2 = labelLayout([bm], 867.32e6, 2.56e6, 2380, MEAS, 868.6e6);
  ok(knownLabelHit(pl2, pl2[0].lx + 2, 100 + 6, (r) => 100 - r * 14, 13)?.sig === bm, '…a bookmark there is still tappable');
}

console.log('── the map drawer\'s waterfall: the same rule (mapWfLabelLayout) ──');
const MW = (t: string) => t.length * 5.8 + 6;   // .mwLbl 600 9.5 px monospace ≈ 5.7 px a char + padding
function checkMw(name: string, placed: readonly MapWfPlaced[], width: number, lo: number, hi: number) {
  let overlap = 0, outside = 0, offCarrier = 0, overLine = 0, badW = 0;
  for (const p of placed) {
    if (p.lx < -0.01 || p.lx + p.w > width + 0.01) outside++;
    if (p.x < p.lx - 1.01 || p.x > p.lx + p.w + 1.01) offCarrier++;
    if (Math.abs(p.x - (p.mark.hz - lo) / (hi - lo) * width) > 0.01) offCarrier++;
    if (Math.abs(p.w - MW(p.text)) > 0.01) badW++;
    if (p.row >= MWF_LABEL_ROWS) outside++;
    for (const q of placed) {
      if (q === p) continue;
      if (q.row === p.row && p.lx < q.lx + q.w + 4 - 0.01 && q.lx < p.lx + p.w + 4 - 0.01) overlap++;
      if (q.row > p.row && p.x >= q.lx - 1 && p.x <= q.lx + q.w + 1) overLine++;   // row 0 on top: a line runs DOWN past lower rows
    }
  }
  ok(overlap === 0, `${name}: no two labels overlap`);
  ok(outside === 0, `${name}: every label inside the panel, on its ${MWF_LABEL_ROWS} rows`);
  ok(offCarrier === 0, `${name}: every label over its own channel`);
  ok(overLine === 0, `${name}: no label over another's line`);
  ok(badW === 0, `${name}: each box its measured width`);
}
const m = wfModelIsm(REPORT)!;
ok(!!m && m.marks.length === 19 && m.marks.every((k) => !!k.alts?.length), 'the drawer\'s model: 19 marks from the same list, each with its short forms');
ok(m.marks.filter((k) => k.active).length === 2, 'the drawer\'s bright ones = the heard ones');
{ const c = at(868_163_000); ok(m.marks.find((k) => k.hz === 868_163_000)!.label === c.chLabel && c.label === mc.label, `b100: the same channel — the drawer says ${c.chLabel}, the spectrum ${mc.label}`); }
for (const W of [710, 316]) {   // Stuart's drawer (710 px) and a phone's narrow panel
  const placed = mapWfLabelLayout(m.marks, m.lo, m.hi, W, MW);
  checkMw(`ISM drawer ${W} px`, placed, W, m.lo, m.hi);
  ok(placed.some((p) => p.mark.hz === 868_163_000) && placed.some((p) => p.mark.hz === 869_525_000), `${W} px: both heard channels labelled`);
  ok(placed.every((p) => [p.mark.label, ...(p.mark.alts ?? [])].includes(p.text)), `${W} px: label, short form or frequency only (${placed.map((p) => p.text).join(' | ')})`);
}
{ // the drawer at a wide maximised panel: every channel, mostly full names
  const placed = mapWfLabelLayout(m.marks, m.lo, m.hi, 2380, MW);
  checkMw('ISM drawer 2380 px', placed, 2380, m.lo, m.hi);
  ok(placed.length === 19, `maximised: all 19 labelled (${placed.length})`);
}
{ // VDL2 channels keep their old short form ("Ch12 136.975" → "12")
  const band = { id: 'vdl2', name: 'VDL2', chans: Array.from({ length: 12 }, (_, i) => 136_700_000 + i * 25_000) };
  const mv = wfModelChannels(band)!;
  const placed = mapWfLabelLayout(mv.marks, mv.lo, mv.hi, 316, MW);
  checkMw('VDL2 drawer 316 px', placed, 316, mv.lo, mv.hi);
  ok(placed.length === 12, `VDL2 at 316 px: all 12 channels labelled (${placed.map((p) => p.text).join(' ')})`);
  ok(placed.some((p) => /^\d+$/.test(p.text)) || placed.every((p) => p.text.startsWith('Ch')), 'crowded VDL2 falls back to the bare channel number');
}

// ── ★★ b98-2 the list HELD over a LoRa restart (Stuart 11-29 10:56: labels gone, the drawer's history wiped) ──
{
  const t0 = 1_000_000;
  const noLora = { centre: REPORT.centre, rate: REPORT.rate, band: '868', bandName: '868 MHz SRD', devices: REPORT.devices, msgs: [] };
  let h = ismChsHold(null, REPORT, t0);
  ok(h.report === REPORT && h.held?.chs.length === 19, 'a report with the list: passed through untouched, the list kept');
  const a = ismChsHold(h.held, noLora, t0 + 5_000);
  ok(ismChannels(a.report).length === 19 && ismChannelSignals(a.report).length === 19, 'a report WITHOUT it (the engine restarting) 5 s later: the same 19 channels');
  const mA = wfModelIsm(REPORT)!, mB = wfModelIsm(a.report)!;
  ok(mA.key === mB.key && mB.marks.length === 19, `…and the drawer's key is unchanged, so its history is kept (${mA.key})`);
  ok(!('heldChs' in noLora), 'the report itself is never written to');
  const late = ismChsHold(a.held, noLora, t0 + ISM_CHS_HOLD_MS + 1);
  ok(ismChannels(late.report).length === 0, `past ${ISM_CHS_HOLD_MS / 1000} s with no list: let go (the server's word stands)`);
  const other = ismChsHold(h.held, { ...noLora, band: '433', centre: 433_920_000 }, t0 + 1_000);
  ok(ismChannels(other.report).length === 0 && other.held === null, 'another band: nothing carried over');
  const typed = ismChsHold(h.held, { ...noLora, custom: 1 }, t0 + 1_000);
  ok(ismChannels(typed.report).length === 0 && typed.held === null, 'a typed frequency (no LoRa there): nothing carried over');
  const fewer = { ...REPORT, lora: { chs: CHS.slice(0, 18) } };
  h = ismChsHold(h.held as IsmChsHeld, fewer, t0 + 2_000);
  ok(h.report === fewer && h.held?.chs.length === 18, "a new list replaces the held one at once (the server's list rules)");
  const fewerChs = CHS.filter((c) => c.hz !== 868_731_000);
  ok(wfModelIsm({ ...REPORT, lora: { chs: fewerChs } })!.key === mA.key, 'a channel inside the span coming or going is a marker, not a retune: the key holds');
}

console.log(`\ntest_ism_channels: ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
