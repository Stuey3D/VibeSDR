/**
 * ★★ THE ABOUT SCREEN'S ONE-LINE HEADLINES (Stuart 12-14: "it reads like a novel now").
 *
 * VERSION_HISTORY is ~440 paragraphs. Each one OPENS with its own headline — usually in capitals up to the first
 * " — " or ". " ("BINAURAL AM — …", "FIXED — the tour sent people…"), on the older entries a plain first sentence.
 * The About screen lists only that headline and opens the paragraph on a tap, so the headline is DERIVED here,
 * never typed: nothing in the 440 strings is edited, and a new entry gets its line for free.
 *
 * ★ Pure TypeScript, no React Native — scripts/test_about_headline.ts runs it over every entry.
 */

/** Longest headline drawn; anything longer is cut at a word with an ellipsis (the paragraph is a tap away). */
export const HEADLINE_MAX = 110;
/** A headline shorter than this ("FIXED", "DAB", "ON TOUR") is only a label: its next clause is added to it. */
const HEADLINE_SHORT = 12;
/** Words a full stop follows without ending the sentence. */
const ABBREV = /(?:^|[\s(])(?:e\.g|i\.e|vs|approx|etc|incl|Mr|Dr|St|No|cf)$/i;

/** One clause boundary at bracket depth 0, searching from `from`: a sentence end, " — ", ": " or "; " — and ", " when
 *  the text after it is lower case and the text before it is capitals ("…AUTOMATICALLY, so a radio…").
 *  Returns [end of the clause, start of the next one] or null. */
function clauseEnd(t: string, from: number): [number, number] | null {
  let depth = 0;
  for (let i = from; i < t.length; i++) {
    const c = t[i];
    if (c === '(' || c === '[' || c === '\u201c') depth++;
    else if ((c === ')' || c === ']' || c === '\u201d') && depth > 0) depth--;
    if (depth > 0) continue;
    const next = t[i + 1];
    if ((c === '.' || c === '!' || c === '?') && (next === undefined || /\s/.test(next))) {
      const before = t.slice(Math.max(0, i - 8), i);
      // "e.g." / "vs." / a lone initial or letter ("VFO B.") do not end a sentence.
      if (!ABBREV.test(before) && !/(?:^|[\s.])\p{L}$/u.test(before)) return [c === '.' ? i : i + 1, i + 1];
    }
    if (c === ' ' && (next === '\u2014' || next === '\u2013') && t[i + 2] === ' ') return [i, i + 3];
    if ((c === ':' || c === ';') && next === ' ') return [i, i + 1];
    if (c === ',' && next === ' ' && /^\s*\p{Ll}/u.test(t.slice(i + 1, i + 4)) && isCaps(t.slice(from, i))) return [i, i + 1];
  }
  return null;
}

/** Mostly capitals — the house style for a headline ("THE MAP TAKES CENTRE STAGE"). */
export function isCaps(text: string): boolean {
  const s = text.replace(/\([^()]*\)|\u201c[^\u201d]*\u201d/g, '');   // an aside "(asked for by …)" is not the headline's voice
  // By word, two letters or more: "RADIOSONDES ON A VibeServer" is capitals with one of our names in it.
  const words = s.match(/\p{L}[\p{L}\p{N}\u2019'\u2011\-]+/gu) ?? [];
  const caps = words.filter((w) => (w.match(/\p{Lu}/gu) ?? []).length > (w.match(/\p{Ll}/gu) ?? []).length).length;   // "iPHONE" too
  return caps >= 1 && caps >= words.length * 0.6;
}

/** The raw headline. A capitals headline runs as long as the capitals do, across ": " and " — "
 *  ("SATELLITE: FUNCUBE TELEMETRY DECODES WHEN…"); any headline that is only a short label ("FIXED", "DAB",
 *  "ON TOUR") takes its next clause with it; then it is cut to HEADLINE_MAX at a word. */
export function rawHeadline(detail: string): string {
  const t = detail.trim();
  let end = clauseEnd(t, 0);
  let h = end ? t.slice(0, end[0]) : t;
  let carried = false;
  while (end && end[1] < t.length && t[end[0]] !== '.' && t[end[0]] !== '!' && t[end[0]] !== '?') {
    const next = clauseEnd(t, end[1]);
    const clause = t.slice(end[1], next ? next[0] : t.length);
    // The capitals carry on only through a clause that is wholly capitals and more than one word — not a list
    // that happens to start with an acronym ("THE AVIATION MAP — ADS‑B, ACARS…", "M17 DIGITAL VOICE — M17, the…").
    const cw = clause.replace(/\([^()]*\)/g, '').match(/\p{L}[\p{L}\p{N}\u2019'\u2011\-]*/gu) ?? [];
    const caps = isCaps(h) && cw.length >= 2 && cw.every((w) => !/\p{Ll}/u.test(w));
    if (!caps && (carried || h.length >= HEADLINE_SHORT)) break;
    if (!caps) carried = true;
    h = t.slice(0, next ? next[0] : t.length);
    end = next;
  }
  h = h.replace(/\s+/g, ' ').trim().replace(/[,:;\u2014\s]+$/, '');
  if (h.length > HEADLINE_MAX) {
    // A trailing aside goes first ("… (Stuart's design — holding still…)"), then a cut at a word.
    const noParen = h.replace(/\s*\([^()]*\)?$/, '');
    if (noParen.length >= HEADLINE_SHORT && noParen.length <= HEADLINE_MAX) return noParen;
    const cut = h.slice(0, HEADLINE_MAX - 1);
    h = cut.slice(0, Math.max(cut.lastIndexOf(' '), HEADLINE_SHORT)).replace(/[,:;(\u2014\s]+$/, '') + '\u2026';
  }
  return h;
}

/** How each word is written in the BODY text of every entry (headlines left out), by majority: "dab" → "DAB",
 *  "vibeserver" → "VibeServer", "map" → "map". Built once, when the About screen first asks for a headline. */
export type CaseMap = Map<string, string>;
const WORD = /[\p{L}\p{N}][\p{L}\p{N}’'‑\-/+&.]*[\p{L}\p{N}]|[\p{L}\p{N}]/gu;
const keyOf = (w: string) => w.toLowerCase();

export function buildCaseMap(details: string[]): CaseMap {
  const counts = new Map<string, Map<string, number>>();
  const isUpper = (w: string) => /\p{Lu}/u.test(w) && !/\p{Ll}/u.test(w);
  // ★ Only the words some headline uses are counted (and the bare form of a possessive): a fraction of the work.
  const heads = details.map((d) => rawHeadline(d).replace(/\u2026$/, ''));
  const needed = new Set<string>();
  for (const h of heads) for (const m of h.matchAll(WORD)) {
    const k = keyOf(m[0]);
    needed.add(k);
    const poss = /^(.*)[\u2019']s$/u.exec(k);
    if (poss) needed.add(poss[1]);
  }
  const re = new RegExp(WORD.source, 'gu');
  details.forEach((d, di) => {
    const head = heads[di];
    const body = d.startsWith(head) ? d.slice(head.length) : d;
    // Plain arrays and case comparisons, not a regex per word: this runs over ~90 000 words once.
    const ws: string[] = [], at: number[] = [], up: boolean[] = [];
    re.lastIndex = 0;
    for (let m = re.exec(body); m; m = re.exec(body)) {
      const w = m[0], lo = w.toLowerCase(), hi = w.toUpperCase();
      if (lo === hi) continue;                                            // a number
      ws.push(w); at.push(m.index); up.push(w === hi);
    }
    for (let j = 0; j < ws.length; j++) {
      const w = ws[j];
      const k = keyOf(w);
      if (!needed.has(k)) continue;
      // A run of three or more capital words is a shouted sentence ("STEADIER, CLEANER AND…"), not a name.
      if (up[j]) {
        let run = 1;
        for (let q = j - 1; q >= 0 && up[q] && run < 3; q--) run++;
        for (let q = j + 1; q < ws.length && up[q] && run < 3; q++) run++;
        if (run >= 3) continue;
      }
      // The first word of a sentence is capitalised by grammar, not by name: it says nothing.
      if (!up[j] && w[0] !== w[0].toLowerCase() && w.slice(1) === w.slice(1).toLowerCase()
          && (at[j] < 2 || /[.!?:\u2014\u201c(]\s*$/.test(body.slice(Math.max(0, at[j] - 3), at[j])))) continue;
      let forms = counts.get(k);
      if (!forms) counts.set(k, forms = new Map());
      forms.set(w, (forms.get(w) ?? 0) + 1);
    }
  });
  const out: CaseMap = new Map();
  for (const [k, forms] of counts) {
    const lower = forms.get(k) ?? 0;
    let best = k, n = lower;
    for (const [f, c] of forms) {
      if (f === k) continue;
      // Capitals have to WIN to be kept: an acronym ("DAB") is never written lower case; a key's label ("SEA" in
      // AIR & SEA) is written both ways, and in a sentence-case line it reads as the word.
      const need = isUpper(f) ? lower * 3 : lower;
      if (c > need && c > n) { best = f; n = c; }
    }
    out.set(k, best);
  }
  return out;
}

/** Common words a key's label writes in capitals, and "US" in "THE SIGNAL OR US?": plain words in a headline. */
const PLAIN: Record<string, string> = { us: 'us', cleaner: 'cleaner' };

/** One capital word as the body text writes it ("DAB", "VibeServer", "map"). */
function caseWord(w: string, cases: CaseMap): string {
  if (/\p{Ll}/u.test(w)) return cases.get(keyOf(w)) ?? w;           // mixed case as the body writes it: "iPHONE" → "iPhone"
  if (/\d/.test(w)) return w;                                       // "TEF6686", "M17", "RC26", "AO-73"
  if (/^\p{Lu}$/u.test(w) && w !== 'A') return w;                    // a lone letter: "VFO B", "CH 1", "I"
  const k = keyOf(w);
  if (PLAIN[k]) return PLAIN[k];
  // "AUSTRALIA’S" when only "Australia" is in the text.
  const poss = /^(.*)[\u2019'](s)$/u.exec(k);
  const base = poss ? cases.get(poss[1]) : undefined;
  return cases.get(k) ?? (base ? base + w.slice(poss![1].length).toLowerCase() : k);
}

/** The headline as it is drawn: every clause written in capitals ("BINAURAL AM", "ON TOUR — a server…") in sentence
 *  case, each word as the body text writes it; clauses already in sentence case untouched. */
/** Split at " — ", ": ", "; ", ", " and "? " outside brackets: [clause, separator, clause, …]. */
function splitClauses(h: string): string[] {
  const out: string[] = [];
  let depth = 0, from = 0;
  for (let i = 0; i < h.length; i++) {
    const c = h[i];
    if (c === '(' || c === '[' || c === '\u201c') depth++;
    else if ((c === ')' || c === ']' || c === '\u201d') && depth > 0) depth--;
    if (depth > 0) continue;
    const sep = /^(?: [\u2014\u2013] |[:;,?] )/.exec(h.slice(i, i + 3))?.[0];
    if (sep) { out.push(h.slice(from, i), sep); from = i + sep.length; i += sep.length - 1; }
  }
  out.push(h.slice(from));
  return out;
}

/** The headline as it is drawn: every clause written in capitals ("BINAURAL AM", "ON TOUR — a server…") in sentence
 *  case, each word as the body text writes it; clauses already in sentence case untouched. */
export function headlineOf(detail: string, cases: CaseMap): string {
  const h = rawHeadline(detail);
  const out = splitClauses(h).map((p, i) => (i % 2 === 1 || !isCaps(p) ? p : p.replace(WORD, (w) => caseWord(w, cases)))).join('');
  // The line starts with a capital, unless its first word is one of ours that starts small ("iPhone").
  const m = /^\p{Ll}+(?![\p{L}])/u.exec(out);
  return m ? out.charAt(0).toUpperCase() + out.slice(1) : out;
}
