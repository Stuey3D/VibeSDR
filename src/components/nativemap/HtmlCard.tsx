/**
 * HtmlCard.tsx — ★★ the native map's ITEM CARDS: the very `.trkCard` HTML the screen builds for the WebView page
 * (TrackItem._cd — tracks.ts, aviationMap.ts, navtexMap.ts, vorMap.ts, sondes.ts …), drawn as React Native views in the
 * page's own look (tracks.ts TRACK_CARD_CSS + tracklayer's .vtl-card): the title 13 pt white, the key column 7.2 em
 * #8596a7, the values #e3eaf1, the raw block on #0d151c, ▲ green / ▼ coral, monospace 12 pt.
 *
 * ★ A SMALL, SAFE READER, not a browser: tags it knows become views or styled text; every attribute but `style` (colour,
 *   weight, opacity, size, background) and `class` is ignored; scripts, images and links are never run or fetched — an
 *   <a> is its text. Text is unescaped once, never re-parsed. A card it cannot read shows its text alone.
 * ★ The NAVTEX card's gallery text (<pre class="nvTx" data-f>) is filled by the host (fileText) — the page's __trkCardText.
 */
import React, { useMemo } from 'react';
import { Platform, StyleSheet, Text, View, type TextStyle, type ViewStyle } from 'react-native';

interface Node { tag: string; cls: string[]; style: string; attrs: Record<string, string>; kids: Array<Node | string> }

const VOID = new Set(['br', 'img', 'hr', 'input', 'meta', 'wbr']);
const DROP = new Set(['script', 'style', 'button', 'svg', 'img', 'iframe', 'object']);
const BLOCK = new Set(['div', 'p', 'pre', 'table', 'tr', 'section', 'ul', 'li', 'h1', 'h2', 'h3', 'h4', 'details', 'summary']);

const unesc = (t: string) => t.replace(/&(#x?[0-9a-f]+|lt|gt|amp|quot|apos|nbsp|middot);/gi, (m, e: string) => {
  const k = e.toLowerCase();
  if (k[0] === '#') { const n = k[1] === 'x' ? parseInt(k.slice(2), 16) : parseInt(k.slice(1), 10); return Number.isFinite(n) && n > 0 && n < 0x110000 ? String.fromCodePoint(n) : ''; }
  return ({ lt: '<', gt: '>', amp: '&', quot: '"', apos: "'", nbsp: ' ', middot: '·' } as Record<string, string>)[k] ?? m;
});

/** HTML → a tree (tolerant: an unclosed tag closes at its parent's end). Exported for the test. */
export function parseHtml(html: string): Node {
  const root: Node = { tag: 'root', cls: [], style: '', attrs: {}, kids: [] };
  const stack: Node[] = [root];
  const re = /<!--[\s\S]*?-->|<\/([a-zA-Z0-9]+)\s*>|<([a-zA-Z0-9]+)((?:\s+[^\s=>/]+(?:\s*=\s*(?:"[^"]*"|'[^']*'|[^\s>]+))?)*)\s*\/?>|([^<]+)|</g;
  let m: RegExpExecArray | null;
  let dropDepth = 0;
  while ((m = re.exec(html))) {
    if (m[0].startsWith('<!--')) continue;
    if (m[1]) {   // a close
      const t = m[1].toLowerCase();
      if (dropDepth) { if (DROP.has(t)) dropDepth--; continue; }
      for (let i = stack.length - 1; i > 0; i--) if (stack[i].tag === t) { stack.length = i; break; }
      continue;
    }
    if (m[2]) {
      const t = m[2].toLowerCase();
      if (dropDepth || DROP.has(t)) { if (!VOID.has(t) && !/\/>$/.test(m[0])) dropDepth++; continue; }
      const attrs: Record<string, string> = {};
      (m[3] || '').replace(/([^\s=>/]+)(?:\s*=\s*("([^"]*)"|'([^']*)'|([^\s>]+)))?/g, (_a, k: string, _v, d1, d2, d3) => { attrs[k.toLowerCase()] = unesc(d1 ?? d2 ?? d3 ?? ''); return ''; });
      const n: Node = { tag: t, cls: (attrs.class || '').split(/\s+/).filter(Boolean), style: attrs.style || '', attrs, kids: [] };
      stack[stack.length - 1].kids.push(n);
      if (!VOID.has(t) && !/\/>$/.test(m[0])) stack.push(n);
      continue;
    }
    if (dropDepth) continue;
    const txt = m[4] != null ? m[4] : m[0];
    stack[stack.length - 1].kids.push(unesc(txt));
  }
  return root;
}

const sv = (s: string, k: string) => (s.match(new RegExp('(?:^|;)\\s*' + k + '\\s*:\\s*([^;]+)')) || [])[1]?.trim();
const COLOUR = /^(#[0-9a-f]{3,8}|rgba?\([0-9.,\s%]+\)|hsla?\([0-9.,\s%]+\)|[a-z]+)$/i;
function inlineStyle(s: string): TextStyle {
  const o: TextStyle = {};
  const c = sv(s, 'color'); if (c && COLOUR.test(c)) o.color = c;
  const w = sv(s, 'font-weight'); if (w && /^(bold|[6-9]00)$/.test(w)) o.fontWeight = '700';
  const op = Number(sv(s, 'opacity')); if (Number.isFinite(op) && op >= 0 && op <= 1) o.opacity = op;
  const fs = sv(s, 'font-size'); if (fs && /^[0-9.]+px$/.test(fs)) o.fontSize = Math.max(8, Math.min(20, parseFloat(fs)));
  if (sv(s, 'font-style') === 'italic') o.fontStyle = 'italic';
  return o;
}
function classStyle(cls: string[], tag: string): TextStyle {
  let o: TextStyle = {};
  if (tag === 'b' || tag === 'strong' || tag === 'th') o.fontWeight = '700';
  if (tag === 'i' || tag === 'em') o.fontStyle = 'italic';
  if (cls.includes('k')) o.color = '#8596a7';
  if (cls.includes('v')) o.color = '#e3eaf1';
  if (cls.includes('d')) o = { ...o, opacity: 0.75 };
  if (cls.includes('up')) o = { ...o, color: '#6dd36d', fontStyle: 'normal' };
  if (cls.includes('dn')) o = { ...o, color: '#ff8a6b', fontStyle: 'normal' };
  if (cls.includes('off')) o = { ...o, textDecorationLine: 'line-through', opacity: 0.7 };
  if (cls.includes('flag')) o.fontSize = 14;
  return o;
}

const isBlock = (n: Node | string): boolean => typeof n !== 'string' && (BLOCK.has(n.tag) || n.cls.includes('r') || n.cls.includes('t') || n.cls.includes('raw') || n.cls.includes('l'));

function textOf(n: Node | string): string { return typeof n === 'string' ? n : n.tag === 'br' ? '\n' : n.kids.map(textOf).join(''); }

/** The inline run of a node as nested <Text>. */
function Inline({ n, k }: { n: Node | string; k: string }): React.ReactElement | null {
  if (typeof n === 'string') return <Text key={k}>{n.replace(/\s+/g, ' ')}</Text>;
  if (n.tag === 'br') return <Text key={k}>{'\n'}</Text>;
  const st = { ...classStyle(n.cls, n.tag), ...inlineStyle(n.style) };
  return <Text key={k} style={st}>{n.kids.map((c, i) => <Inline key={i} n={c} k={k + '.' + i} />)}</Text>;
}

function Block({ n, k, fileText, hideTitle }: { n: Node; k: string; fileText?: (f: string) => string | null; hideTitle?: boolean }): React.ReactElement | null {
  const kids = n.kids;
  // ★ a key / value row (.r): the grid's two columns
  if (n.cls.includes('r') && kids.filter((c) => typeof c !== 'string').length >= 2) {
    const els = kids.filter((c) => typeof c !== 'string') as Node[];
    return (
      <View key={k} style={s.row}>
        <Text style={[s.txt, s.key]}><Inline n={els[0]} k={k + 'k'} /></Text>
        <Text style={[s.txt, s.val]}>{els.slice(1).map((c, i) => <Inline key={i} n={c} k={k + 'v' + i} />)}</Text>
      </View>
    );
  }
  if (n.tag === 'table') {
    const rows: Node[] = [];
    const walk = (x: Node) => { for (const c of x.kids) if (typeof c !== 'string') { if (c.tag === 'tr') rows.push(c); else walk(c); } };
    walk(n);
    return (
      <View key={k}>
        {rows.map((r, i) => {
          const cells = r.kids.filter((c) => typeof c !== 'string') as Node[];
          return (
            <View key={i} style={s.row}>
              {cells.map((c, j) => <Text key={j} style={[s.txt, j === 0 ? s.key : s.val]}><Inline n={c} k={`${k}t${i}.${j}`} /></Text>)}
            </View>
          );
        })}
      </View>
    );
  }
  const vs: ViewStyle = {};
  const bg = sv(n.style, 'background'); if (bg && COLOUR.test(bg)) vs.backgroundColor = bg;
  const ts: TextStyle[] = [s.txt, classStyle(n.cls, n.tag), inlineStyle(n.style)];
  const outer: ViewStyle[] = [vs];
  if (n.cls.includes('t') && hideTitle) return null;   // ★ the host's frame already shows it (MapChrome's item card)
  if (n.cls.includes('t')) ts.push(s.title);
  if (n.cls.includes('raw') || n.tag === 'pre') { outer.push(s.raw); ts.push(s.rawTxt); }
  if (n.tag === 'pre' && n.cls.includes('nvTx') && fileText) {
    const f = n.attrs['data-f'] || '';
    const t = f ? fileText(f) : null;
    return <View key={k} style={outer}><Text style={ts} selectable>{t ?? textOf(n)}</Text></View>;
  }
  if (n.cls.includes('nvTr') || n.cls.includes('nvTrNote')) return null;   // ★ the host draws TRANSLATE beside the card
  // runs of inline children become one Text; block children their own
  const out: React.ReactElement[] = [];
  let run: Array<Node | string> = [];
  const flush = () => {
    if (!run.length) return;
    const allBlank = run.every((x) => typeof x === 'string' && !x.trim());
    if (!allBlank) out.push(<Text key={k + 'r' + out.length} style={ts} selectable>{run.map((c, i) => <Inline key={i} n={c} k={k + 'i' + out.length + '.' + i} />)}</Text>);
    run = [];
  };
  for (const c of kids) {
    if (isBlock(c)) { flush(); out.push(<Block key={k + 'b' + out.length} n={c as Node} k={k + 'b' + out.length} fileText={fileText} hideTitle={hideTitle} />); }
    else run.push(c);
  }
  flush();
  return <View key={k} style={outer}>{out}</View>;
}

/** ★ The card's body (the host's frame — MapChrome's item card — draws the box, the title row and the ✕). */
export default function HtmlCard({ html, fileText, hideTitle }: { html: string; fileText?: (f: string) => string | null; hideTitle?: boolean }) {
  const tree = useMemo(() => parseHtml(html || ''), [html]);
  return <Block n={tree} k="c" fileText={fileText} hideTitle={hideTitle} />;
}

/** The card's first line (its .t), for the frame's title and the screen reader. */
export function cardTitle(html: string): string {
  const t = parseHtml(html || '');
  const find = (n: Node): Node | null => { for (const c of n.kids) if (typeof c !== 'string') { if (c.cls.includes('t')) return c; const f = find(c); if (f) return f; } return null; };
  const n = find(t);
  return (n ? textOf(n) : textOf(t)).replace(/\s+/g, ' ').trim().slice(0, 80);
}
/** The card's words for a screen reader. */
export function cardWords(html: string): string { return textOf(parseHtml(html || '')).replace(/\s+/g, ' ').trim().slice(0, 600); }

const MONO = Platform.select({ ios: 'Menlo', android: 'monospace', default: 'monospace' });
const s = StyleSheet.create({
  txt: { fontFamily: MONO, fontSize: 12, lineHeight: 17, color: '#dfe7ef' },
  title: { fontSize: 13, color: '#fff', marginBottom: 6, marginRight: 18 },
  row: { flexDirection: 'row', paddingVertical: 1, gap: 8 },
  key: { width: 86, color: '#8596a7' },
  val: { flex: 1, color: '#e3eaf1' },
  raw: { marginTop: 6, paddingVertical: 5, paddingHorizontal: 6, backgroundColor: '#0d151c', borderRadius: 4 },
  rawTxt: { color: '#9fb0c2', fontSize: 11 },
});
