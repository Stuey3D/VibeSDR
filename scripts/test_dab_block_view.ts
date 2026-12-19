/**
 * DAB block labels and the block swapper on a wide spectrum (src/utils/dabBlockView.ts) — shared by the app and the web.
 *
 * ★★★ Stuart, 2026-11-15, on the Almere USRP B210 at 56 MS/s in DAB on 7D: "add the spectrum labels to show the blocks
 *     and, if in the memory, show the MUX name next to it — DAB 7D – MTVNL, DAB 8A – 8A regio Alphen. And allow clicking
 *     the waterfall to tune to the specific DAB block … Maybe on radios with sample rates of 4 MS/s and above which can
 *     show 2 or more multiplexes side by side."
 *
 * Run: node --no-warnings scripts/test_dab_block_view.ts   (run-tests.sh does)
 */
import { DAB_BLOCKS, dabBlockIndex } from '../src/services/dabBlocks.ts';
import { DAB_BLOCK_HALF_HZ, DAB_WIDE_MIN_SPAN_HZ, PRIO_DAB_CURRENT, PRIO_DAB_NAMED, PRIO_DAB_BLOCK, dabWideView, dabMuxNames,
         dabBlockLabel, dabBlockSignals, isDabBlockSignal, dabBlocksInView, withDabBlocks, dabBlockHit, dabBlockHint }
  from '../src/utils/dabBlockView.ts';
import { labelLayout, knownLabelHit, KNOWN_SIGNALS, estimateLabelWidth, LABEL_MAX, LABEL_ROWS_MAX, type KnownSignal, type PlacedLabel } from '../src/utils/knownSignals.ts';
import { dabLabelLayout, dabFitName, parseDabBlockQ, dabFreshGrades, dabGradeLine, DAB_GRADE_COLOUR, isDabWideList, DAB_BLOCK_ROWS, DAB_BLOCK_ROWS_MIN, DAB_LABEL_MAX, type DabBlockSignal, dabBlockSignals as dabBlockSignals2, withDabBlocks as withDabBlocks2 } from '../src/utils/dabBlockView.ts';

let fails = 0, passes = 0;
const eq = (what: string, got: unknown, want: unknown) => {
  if (JSON.stringify(got) === JSON.stringify(want)) { passes++; return; }
  fails++; console.error(`FAIL ${what}\n   got  ${JSON.stringify(got)}\n   want ${JSON.stringify(want)}`);
};
const hz = (n: string) => DAB_BLOCKS[dabBlockIndex(n)].hz;
const i7D = dabBlockIndex('7D'), i8A = dabBlockIndex('8A');

// ── when: two whole blocks side by side ───────────────────────────────────────────────────────────────────────────
eq('two whole blocks need 1.712 + 1.536 MHz', DAB_WIDE_MIN_SPAN_HZ >= 1_712_000 + 1_536_000, true);
eq('an RTL at 2.4 MS/s is not wide', dabWideView(2_400_000), false);
eq('an RTL at 3.2 MS/s is not wide', dabWideView(3_200_000), false);
eq('an RSP at 4 MS/s is wide', dabWideView(4_000_000), true);
eq('the B210 at 56 MS/s is wide', dabWideView(56_000_000), true);
eq('no span, not wide', dabWideView(NaN), false);

// ── names: only what the receiver said, ranked ────────────────────────────────────────────────────────────────────
{
  const n = dabMuxNames({
    live: { channel: '7D', label: 'MTVNL' },
    memory: { '7D': 'old 7D name', '8A': '8A regio Alphen' },
    scan: [{ block: '8A', ensemble: 'scan 8A' }, { block: '11C', ensemble: 'NPO' }, { block: '5C', ensemble: '  ' }],
    bookmarks: [{ frequency: hz('11C'), mode: 'dab', ensemble: 'bm 11C' }, { frequency: hz('12C'), mode: 'dab', ensemble: 'Bm 12C' },
                { frequency: hz('12B'), mode: 'dab' }, { frequency: hz('9A'), mode: 'wfm', ensemble: 'not dab' }],
  });
  eq('the live ensemble outranks the memory', n.get('7D'), 'MTVNL');
  eq('the memory outranks the scan', n.get('8A'), '8A regio Alphen');
  eq('the scan outranks a bookmark', n.get('11C'), 'NPO');
  eq('a bookmark with an ensemble name counts', n.get('12C'), 'Bm 12C');
  eq('a bookmark without one is not invented', n.has('12B'), false);
  eq('a non-DAB bookmark is not a block name', n.has('9A'), false);
  eq('a blank name is no name', n.has('5C'), false);
  eq('nothing known, nothing named', dabMuxNames({}).size, 0);
}

// ── label text ────────────────────────────────────────────────────────────────────────────────────────────────────
eq('Stuart\'s example', dabBlockLabel('7D', 'MTVNL'), 'DAB 7D — MTVNL');
eq('Stuart\'s other example', dabBlockLabel('8A', '8A regio Alphen'), 'DAB 8A — 8A regio Alphen');
eq('a bare block', dabBlockLabel('5A'), 'DAB 5A');
eq('a long name is shortened', dabBlockLabel('12B', 'An extremely long ensemble name here'), 'DAB 12B — An extremely long…');

// ── the rows ──────────────────────────────────────────────────────────────────────────────────────────────────────
{
  const names = new Map([['7D', 'MTVNL'], ['8A', '8A regio Alphen']]);
  const sigs = dabBlockSignals(names, i7D);
  eq('every Band III block, in order', sigs.length === DAB_BLOCKS.length && sigs.every((s, i) => i === 0 || s.hz >= sigs[i - 1].hz), true);
  eq('the current block outranks all', sigs[i7D].prio, PRIO_DAB_CURRENT);
  eq('the current block is flagged', [sigs[i7D].dabCurrent, sigs[i8A].dabCurrent], [true, false]);
  eq('a named block', [sigs[i8A].prio, sigs[i8A].label], [PRIO_DAB_NAMED, 'DAB 8A — 8A regio Alphen']);
  eq('a bare block', sigs[dabBlockIndex('5A')].prio, PRIO_DAB_BLOCK);
  eq('the bar is the block\'s bandwidth', [sigs[i7D].lo, sigs[i7D].hi], [hz('7D') - DAB_BLOCK_HALF_HZ, hz('7D') + DAB_BLOCK_HALF_HZ]);
  eq('the block outranks every signal label', Math.max(...KNOWN_SIGNALS.map(s => s.prio)) < PRIO_DAB_BLOCK, true);
  eq('recognised as a block row', [isDabBlockSignal(sigs[0]), isDabBlockSignal(KNOWN_SIGNALS[0])], [true, false]);

  // in view: 7D's centre ± 2.6 MHz holds 7C, 7D, 8A
  eq('blocks in view', dabBlocksInView(hz('7D') - 2_600_000, hz('7D') + 2_600_000).map(i => DAB_BLOCKS[i].name), ['7C', '7D', '8A']);

  // merged only on a wide view
  eq('narrow: the signal labels alone', withDabBlocks(null, sigs, 2_400_000), null);
  eq('narrow with signal labels: those', withDabBlocks(KNOWN_SIGNALS, sigs, 2_400_000) === KNOWN_SIGNALS, true);
  eq('wide: the blocks', withDabBlocks(null, sigs, 8_000_000) === sigs, true);
  const merged = withDabBlocks(KNOWN_SIGNALS.slice(0, 3) as KnownSignal[], sigs, 8_000_000)!;
  eq('wide with signal labels: one sorted list', merged.length === sigs.length + 3 && merged.every((s, i) => i === 0 || s.hz >= merged[i - 1].hz), true);

  // laid out on a 56 MS/s view at phone and desktop width: never overlapping, the current and named ones kept
  for (const W of [390, 1400]) {
    const span = 56_000_000, lo = hz('9A') - span / 2;
    const placed = labelLayout(sigs, lo, span, W, (t) => estimateLabelWidth(t, 9, 3, 0.62), hz('7D'), [], 4);
    const rows = [0, 1].map(r => placed.filter(p => p.row === r).sort((a, b) => a.lx - b.lx));
    let overlap = false;
    for (const r of rows) for (let k = 1; k < r.length; k++) if (r[k].lx < r[k - 1].lx + r[k - 1].w) overlap = true;
    eq(`${W} px: no two labels overlap`, overlap, false);
    eq(`${W} px: the current block is drawn first`, placed[0]?.sig.label, 'DAB 7D — MTVNL');
    eq(`${W} px: the named neighbour is kept`, placed.some(p => p.sig.label === 'DAB 8A — 8A regio Alphen'), true);
  }
}

// ── ★★★ 2026-11-16 (Stuart, the Almere B210): EVERY block on a wide view, known names named, the tuned pair ABOVE them ──
{
  // the names a server that has scanned Band III around Almere could hold (block memory) — most blocks named
  const almere: Record<string, string> = { '5A': 'NL Lokaal 5A', '5C': 'DAB-NL Regio', '6B': 'Flevoland', '6C': 'NPO',
    '6D': 'Noord-Holland', '7A': 'Lokaal Zuid', '7B': 'Utrecht Regio', '7C': 'Commercieel 2', '7D': 'MTVNL',
    '8A': '8A regio Alphen', '8B': 'Gelderland', '8C': 'Amsterdam Lokaal', '8D': 'Brabant', '9A': 'Regionaal 9A',
    '9B': 'Zuid-Holland', '9C': 'DAB+ Rotterdam', '11C': 'Commercieel', '12A': 'Landelijk 12A', '12C': 'NPO Landelijk' };
  const names = new Map(Object.entries(almere));
  const cur = dabBlockIndex('7D');
  const blocks = dabBlockSignals2(names, cur);
  const span = 56_000_000;
  const list = withDabBlocks2(KNOWN_SIGNALS, blocks, span)!;
  eq('a wide DAB list is recognised', isDabWideList(list), true);
  eq('an HF list is not', isDabWideList(KNOWN_SIGNALS), false);
  // web: a 2380-px canvas at dpr 2 (10 × dpr monospace ≈ 6.02 × dpr per character, + 6 × dpr padding); the app at 1190 pt
  const cases: Array<[string, number, (t: string) => number, number]> = [
    ['web 2380 px (dpr 2)', 2380, (t) => t.length * 12.04 + 12, 8],
    ['app 1190 pt', 1190, (t) => estimateLabelWidth(t, 9, 3, 0.62), 4],
    ['web 1440 px (dpr 1)', 1440, (t) => t.length * 6.02 + 6, 4],
  ];
  for (const [what, W, measure, pad] of cases) {
    for (const lo of [174_000_000, 184_000_000]) {
      const lsts = lo; const hi = lsts + span;
      const plan = dabLabelLayout(list, lsts, span, W, measure, hz('7D'), [], pad);
      const placed: PlacedLabel[] = plan.placed, TOP = plan.tunedRow;
      const tuned = placed.find((p) => isDabBlockSignal(p.sig) && (p.sig as DabBlockSignal).dabCurrent);
      eq(`${what} ${(lsts / 1e6).toFixed(0)} MHz: the tuned box above the block rows (two lines), LISTEN above it`,
         [plan.tunedRow, tuned?.span, plan.liveRow, plan.rows >= DAB_BLOCK_ROWS_MIN && plan.rows <= DAB_BLOCK_ROWS], [plan.rows, 2, plan.rows + 2, true]);
      const inView = DAB_BLOCKS.map((b, i) => [b, i] as const).filter(([b]) => b.hz >= lsts && b.hz <= hi).map(([, i]) => i);
      const got = new Set(placed.filter((p) => isDabBlockSignal(p.sig)).map((p) => (p.sig as DabBlockSignal).dabIdx));
      const tag = `${what}, ${(lsts / 1e6).toFixed(0)}–${(hi / 1e6).toFixed(0)} MHz`;
      eq(`${tag}: every block in view is labelled (${inView.length})`, inView.filter((i) => !got.has(i)).map((i) => DAB_BLOCKS[i].name), []);
      eq(`${tag}: ONE tuned box — the readout over the name ("194.064M: DAB 7D" / "MTVNL"), above the blocks, the readout merged`,
         [tuned?.lines, tuned?.row, plan.merged], [['194.064M: DAB 7D', 'MTVNL'], TOP, true]);
      eq(`${tag}: "7D" appears once`, placed.filter((p) => (p.lines ?? []).some((l) => /\b7D\b/.test(l))).length, 1);
      const needleX = (hz('7D') - lsts) / span * W;
      eq(`${tag}: the tuned box is centred on the needle`, !!tuned && Math.abs(tuned.lx + tuned.w / 2 - needleX) <= 2, true);
      eq(`${tag}: nothing else on the tuned rows or above`, placed.filter((p) => p !== tuned && p.row + (p.span ?? 1) - 1 >= TOP).length, 0);
      // ★ overlaps, counting a two-line box on BOTH of its rows
      let overlap = '';
      for (let r = 0; r <= TOP + 1; r++) {
        const row = placed.filter((p) => r >= p.row && r < p.row + (p.span ?? 1)).sort((a, b) => a.lx - b.lx);
        for (let k = 1; k < row.length; k++) if (row[k].lx < row[k - 1].lx + row[k - 1].w) overlap = `${row[k - 1].sig.label} / ${row[k].sig.label}`;
      }
      eq(`${tag}: no two labels overlap`, overlap, '');
      // ★★ each block's box sits over ITS OWN block (Stuart 2026-11-16: centred, not straddling it and the next one)
      const pxOf = (h: number) => (h - lsts) / span * W;
      const ov = (a0: number, a1: number, b0: number, b1: number) => Math.max(0, Math.min(a1, b1) - Math.max(a0, b0));
      const blockPx = pxOf(DAB_BLOCK_HALF_HZ * 2 + lsts);
      const nonTuned = placed.filter((p) => isDabBlockSignal(p.sig) && p !== tuned);
      const straddle = nonTuned.filter((p) => {
        const own = DAB_BLOCKS[(p.sig as DabBlockSignal).dabIdx];
        const mine = ov(p.lx, p.lx + p.w, pxOf(own.hz - DAB_BLOCK_HALF_HZ), pxOf(own.hz + DAB_BLOCK_HALF_HZ));
        return DAB_BLOCKS.some((o) => o !== own && ov(p.lx, p.lx + p.w, pxOf(o.hz - DAB_BLOCK_HALF_HZ), pxOf(o.hz + DAB_BLOCK_HALF_HZ)) > mine + 0.5);
      }).map((p) => p.sig.label);
      eq(`${tag}: every block's label covers its own block more than any other`, straddle, []);
      const offCentre = nonTuned.filter((p) => p.lx > 0 && p.lx + p.w < W && Math.abs(p.lx + p.w / 2 - p.x) > 0.5).map((p) => p.sig.label);
      eq(`${tag}: a block label away from the edges is centred on its block`, offCentre, []);
      // ★★ taller, not wider: a named box is two lines (block over name, no "DAB ", no " — "), no wider than its block
      //    unless its name could not be shortened to fit
      const twoLine = nonTuned.filter((p) => (p.span ?? 1) === 2);
      eq(`${tag}: every two-line box reads block over name, with no "DAB " or " — "`,
         twoLine.filter((p) => !(p.lines?.length === 2 && p.lines[0] === (p.sig as DabBlockSignal).block && !/DAB | — /.test(p.lines.join('|')))).map((p) => p.sig.label), []);
      const tooWide = twoLine.filter((p) => p.w > blockPx + 0.5 && dabFitName((p.sig as DabBlockSignal).mux, blockPx, measure) !== null).map((p) => p.lines?.join('/'));
      eq(`${tag}: no two-line box is wider than its block when its name could be shortened`, tooWide, []);
      eq(`${tag}: a bare block is ONE line reading just its block`,
         nonTuned.filter((p) => (p.span ?? 1) === 1).every((p) => p.lines?.length === 1 && /^\d+[A-N]$/.test(p.lines[0])), true);
      const namedInView = inView.filter((i) => names.has(DAB_BLOCKS[i].name) && i !== cur);
      const namedShown = twoLine.length;
      const shortened = twoLine.filter((p) => p.lines![1].endsWith('…')).length;
      console.log(`      (${tag}: ${plan.rows} block rows, ${namedShown} of ${namedInView.length} known names, ${shortened} shortened)`);
      eq(`${tag}: every known name is shown`, namedShown, namedInView.length);
      const e8a = placed.find((p) => p.lines?.[0] === '8A');
      eq(`${tag}: 8A (beside the tuned block) is labelled on a block row`, !!e8a && e8a.row < TOP, true);
    }
  }
  // a phone: whatever fits — still never an overlap, the tuned pair still on top
  {
    const W = 390, lo = 184_000_000, measure = (t: string) => estimateLabelWidth(t, 9, 3, 0.62);
    const plan = dabLabelLayout(list, lo, span, W, measure, hz('7D'), [], 4), placed = plan.placed;
    let overlap = false;
    for (let r = 0; r <= plan.tunedRow + 1; r++) {
      const row = placed.filter((p) => r >= p.row && r < p.row + (p.span ?? 1)).sort((a, b) => a.lx - b.lx);
      for (let k = 1; k < row.length; k++) if (row[k].lx < row[k - 1].lx + row[k - 1].w) overlap = true;
    }
    const n = placed.filter((p) => isDabBlockSignal(p.sig)).length;
    console.log(`      (390 pt phone, 56 MHz: ${n} block labels placed)`);
    eq('390 pt phone: no overlap, the tuned block on top', [overlap, placed.find((p) => (p.sig as DabBlockSignal).dabCurrent)?.row], [false, plan.tunedRow]);
  }
  eq('the cap covers all of Band III', DAB_LABEL_MAX >= DAB_BLOCKS.length, true);
  // ★★ 12-19 a small screen (names off, rows capped): blocks one line each, only the tuned block named, within the cap
  {
    const p = dabLabelLayout(list, hz('7D') - 4_000_000, 8_000_000, 1440, (t) => t.length * 6.02 + 6, hz('7D'), [], 4, undefined, 3, false);
    const nonT = p.placed.filter((x) => isDabBlockSignal(x.sig) && !(x.sig as DabBlockSignal).dabCurrent);
    const cur = p.placed.find((x) => isDabBlockSignal(x.sig) && (x.sig as DabBlockSignal).dabCurrent);
    eq('small screen: no names on the other blocks, rows within the cap, the tuned block keeps its name',
       [nonT.length > 0, nonT.every((x) => (x.span ?? 1) === 1), p.rows <= 3, (cur?.lines?.length ?? 0) >= 1], [true, true, true, true]);
  }
  // ★ a narrower wide view (8 MS/s, ~4 blocks) needs few rows: the spectrum keeps its room
  {
    const p = dabLabelLayout(list, hz('7D') - 4_000_000, 8_000_000, 1440, (t) => t.length * 6.02 + 6, hz('7D'), [], 4);
    const nonT = p.placed.filter((x) => isDabBlockSignal(x.sig) && !(x.sig as DabBlockSignal).dabCurrent);
    eq('8 MHz view: two block rows, every block named in full on two lines', [p.rows, nonT.filter((x) => x.span !== 2).length, nonT.filter((x) => x.lines?.[1]?.endsWith('…')).length], [2, 0, 0]);
    // ★ the tap: a two-line box is hit on its UPPER line too (knownLabelHit runs from its top row down)
    const two = nonT.find((x) => x.span === 2)!;
    const rowTop = (r: number) => 500 - 14 * r;
    const hitTop = knownLabelHit(p.placed, two.lx + two.w / 2, rowTop(two.row + 1) + 3, rowTop, 13, 1, 0);
    const hitLow = knownLabelHit(p.placed, two.lx + two.w / 2, rowTop(two.row) + 10, rowTop, 13, 1, 0);
    eq('a two-line box is tapped on either line', [hitTop === two, hitLow === two], [true, true]);
  }
  // ★ no received block in view (the needle elsewhere): no merged box — the caller draws its readout on liveRow
  {
    const p = dabLabelLayout(list, hz('11C') - 4_000_000, 8_000_000, 1440, (t) => t.length * 6.02 + 6, hz('11C'), [], 4);
    eq('the received block off screen: not merged, LISTEN on the row above the blocks', [p.merged, p.liveRow], [false, p.rows + 1]);
    const q = dabLabelLayout(withDabBlocks2(KNOWN_SIGNALS, dabBlockSignals2(new Map(), dabBlockIndex('7D')), span)!, hz('7D') - 4_000_000, 8_000_000, 1440, (t) => t.length * 6.02 + 6, hz('7D'), [], 4);
    const t = q.placed.find((x) => isDabBlockSignal(x.sig) && (x.sig as DabBlockSignal).dabCurrent);
    eq('a received block with no known name: one line, the readout', [t?.lines, t?.span, q.merged, q.liveRow], [['194.064M: DAB 7D'], 1, true, q.rows + 1]);
  }
  // ★ the DC spike's box (rows 2 and 3) lifts the tuned pair above it
  {
    const p = dabLabelLayout(list, hz('7D') - 4_000_000, 8_000_000, 1440, (t) => t.length * 6.02 + 6, hz('7D'), [{ row: 3, x0: 600, x1: 700 }], 4);
    eq('a blocked row 3: at least four block rows, the tuned name above', [p.rows >= 4, p.tunedRow === p.rows], [true, true]);
  }
  // ★ outside the wide DAB view nothing changes: the ordinary 12-label, 2-row layout
  {
    const lo = 7_000_000, sp = 12_000_000;
    const p = labelLayout(KNOWN_SIGNALS, lo, sp, 2400, (t) => t.length * 6 + 6, 10_000_000, [], 4);
    eq('HF view: still at most LABEL_MAX labels on LABEL_ROWS_MAX rows', p.length <= LABEL_MAX && p.every((x) => x.row < LABEL_ROWS_MAX), true);
  }
}

// ── each block's grade (the server's blockQ — vibe_dab_block_quality.h) ──────────────────────────────────────────────
{
  const now = Date.UTC(2026, 10, 16, 16, 50) / 1000;
  const raw = { '6C': { g: 'good', mer: 16.4, fib: 1, t: now - 120 }, '6D': { g: 'bad', mer: 7.0, fib: 0, t: now - 180 },
                '7D': { g: 'marginal', mer: 9, fib: 0.8, t: now - 8 * 86400 }, 'ZZ': { g: 'good', mer: 1, fib: 1, t: now },
                '8A': { g: 'great', mer: 1, fib: 1, t: now }, '8B': { g: 'bad', mer: 'x', fib: 9, t: now }, '9A': 'bad', '9B': { g: 'good' } };
  const q = parseDabBlockQ(raw);
  eq('blockQ parsed: known blocks and grades only; MER defaulted, FIB clamped', Object.keys(q).sort(), ['6C', '6D', '7D', '8B']);
  eq('…8B kept with safe numbers', [q['8B'].mer, q['8B'].fib], [0, 1]);
  eq('nothing usable: {}', [parseDabBlockQ(null), parseDabBlockQ([1]), parseDabBlockQ('x')], [{}, {}, {}]);
  const fresh = dabFreshGrades(q, now);
  eq('a grade older than a week is not shown', [fresh.has('6C'), fresh.has('6D'), fresh.has('7D')], [true, true, false]);
  const sigs = dabBlockSignals2(new Map([['6C', '6C']]), dabBlockIndex('6C'), fresh);
  eq('the grade rides on its block', [sigs[dabBlockIndex('6D')].grade?.g, sigs[dabBlockIndex('6C')].grade?.g, sigs[dabBlockIndex('5A')].grade], ['bad', 'good', undefined]);
  eq('an older server (no grades): no mark', dabBlockSignals2(new Map(), -1).every((b) => b.grade === undefined), true);
  const at = (h: number, m: number) => new Date(2026, 10, 16, h, m).getTime() / 1000;
  eq('the hint: "go to 6D · not decoding, MER 7 dB, measured 16:47"',
     dabBlockHint(dabBlockIndex('6D'), new Map(), -1, new Map([['6D', { g: 'bad', mer: 7.0, fib: 0, t: at(16, 47) }]]), at(16, 50)),
     'go to 6D · not decoding, MER 7 dB, measured 16:47');
  eq('an older grade gives its date', dabGradeLine('6C', { g: 'good', mer: 16.4, fib: 1, t: at(9, 0) - 2 * 86400 }, at(16, 50)), '6C — decoding, MER 16 dB, measured 14 Nov');
  eq('three distinct colours', new Set(Object.values(DAB_GRADE_COLOUR)).size, 3);
}

// ── the click ─────────────────────────────────────────────────────────────────────────────────────────────────────
eq('a click on 8A\'s centre', dabBlockHit(hz('8A'), 56e6), i8A);
eq('a click 700 kHz above 8A', dabBlockHit(hz('8A') + 700_000, 56e6), i8A);
eq('a click in the guard between 7D and 8A', dabBlockHit((hz('7D') + hz('8A')) / 2, 56e6), -1);
eq('a click below Band III', dabBlockHit(170_000_000, 56e6), -1);
eq('a narrow view never swaps', dabBlockHit(hz('8A'), 2_400_000), -1);
eq('10A / 10N overlap: the nearer centre', [dabBlockHit(hz('10A') - 100_000, 56e6), dabBlockHit(hz('10N') + 50_000, 56e6)],
   [dabBlockIndex('10A'), dabBlockIndex('10N')]);
eq('no frequency', dabBlockHit(NaN, 56e6), -1);

// ── the hint ──────────────────────────────────────────────────────────────────────────────────────────────────────
{
  const names = new Map([['8A', '8A regio Alphen']]);
  eq('hint: go to a named block', dabBlockHint(i8A, names, i7D), 'go to 8A — 8A regio Alphen');
  eq('hint: go to a bare block', dabBlockHint(dabBlockIndex('5A'), names, i7D), 'go to 5A');
  eq('hint: the block already on', dabBlockHint(i7D, new Map([['7D', 'MTVNL']]), i7D), 'on 7D — MTVNL');
  eq('hint: none', dabBlockHint(-1, names, i7D), '');
}

console.log(`dab block view: ${passes} passed, ${fails} failed`);
if (fails) process.exit(1);
