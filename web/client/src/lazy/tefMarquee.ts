/**
 * lazy/tefMarquee.ts — ★★ 12-09 (Stuart) on a PHONE a long RadioText / RT+ / Long PS CIRCLES on one line instead of wrapping
 * and moving the RDS block: the VTS's ticker (doubled + gap, seamless, ~42 px/s, no dwell). Phased per ROW from when it began
 * circling, so RadioText assembling in pieces (the row rebuilt on every RDS update) never restarts it — the VTS's rule.
 * Its own chunk: only a phone-width TEF screen fetches it (tefUi.ts scrollLong).
 */
const STYLE = `@media (max-width:640px){#tefView .tefRds .np .v{display:block;white-space:nowrap;overflow:hidden;text-overflow:ellipsis;word-break:normal}}
#tefView .tefRds .v .mq{display:inline-block;animation:tefMq var(--mq-t) linear infinite;animation-delay:var(--mq-o)}
@keyframes tefMq{to{transform:translateX(var(--mq-d))}}
@media (prefers-reduced-motion:reduce){#tefView .tefRds .v .mq{animation:none}}`;

const start = new Map<string, number>();   // row → when it began circling (ms)

export function scrollLong(g: HTMLElement, el: (tag: 'span', cls: string, text?: string) => HTMLElement): void {
  if (!document.getElementById('tefMqStyle')) {
    const s = document.createElement('style'); s.id = 'tefMqStyle'; s.textContent = STYLE; document.head.appendChild(s);
  }
  const now = performance.now(), seen = new Set<string>();
  for (const d of g.querySelectorAll<HTMLElement>('.np')) {
    const v = d.querySelector<HTMLElement>('.v'), row = d.querySelector('.k')?.textContent ?? '';
    /* ★ 12-10 already circling — the RadioDNS row, which tefRadioVis keeps and RE-INSERTS after every redraw (an element put
     *  back restarts its animation): set its phase again from when it began, so it carries on instead of jumping back */
    const sp = v?.querySelector<HTMLElement>('.mq');
    if (sp) {
      const dur = parseFloat(sp.style.getPropertyValue('--mq-t')) || 1, s0 = Number(sp.dataset.s0) || now;
      sp.style.setProperty('--mq-o', `${(-(((now - s0) / 1000) % dur)).toFixed(2)}s`);
      seen.add(row); continue;
    }
    if (!v || v.scrollWidth - v.clientWidth <= 4) continue;
    const t = v.textContent ?? '';
    seen.add(row);
    if (!start.has(row)) start.set(row, now);
    const span = el('span', 'mq', t + '\u00a0\u00a0\u2022\u00a0\u00a0');
    span.dataset.s0 = String(start.get(row));
    v.textContent = ''; v.style.textOverflow = 'clip'; v.append(span);
    const shift = span.offsetWidth, dur = shift / 42;   // one copy + gap = one revolution, ~42 px/s (the VTS's pace)
    span.append(t);
    span.style.setProperty('--mq-d', `-${shift}px`);
    span.style.setProperty('--mq-t', `${dur.toFixed(2)}s`);
    span.style.setProperty('--mq-o', `${(-(((now - start.get(row)!) / 1000) % dur)).toFixed(2)}s`);
  }
  for (const k of start.keys()) if (!seen.has(k)) start.delete(k);
}
