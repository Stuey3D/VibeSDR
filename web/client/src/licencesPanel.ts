/**
 * licencesPanel.ts — MENU → ABOUT → OPEN-SOURCE LICENCES: every library, font and data source this page runs and this
 * server is built with, each with its licence in full (licence audit 12-02: the BSD, MIT, Apache and OFL licences ask for
 * their text to travel with the software, and the ABOUT text only named them — the bundle strips every licence comment).
 *  ★★ A CHUNK OF ITS OWN (with the ~190 KB of text it imports): main.ts reaches it only through import() when the key is
 *     pressed — never on the first visit (project rule: decoders + receiver up front, nothing heavy preloaded).
 *  ★ The list is scripts/gen-licences.mjs's output (generated/licencesWeb.ts) — the same list the app and the .deb carry.
 *  ★ Text, never HTML: every string goes in through textContent.
 */
import { LICENCES, LICENCE_TEXTS, type LicenceItem } from './generated/licencesWeb.ts';   // ★ with its extension: scripts/test_licences.ts runs this under plain node

const GROUPS: ReadonlyArray<{ on: 'web' | 'server'; title: string; intro: string }> = [
  { on: 'web', title: 'IN THIS PAGE',
    intro: 'Code, fonts and data this page runs in your browser.' },
  { on: 'server', title: 'IN THIS SERVER',
    intro: 'Built into VibeServer for Linux and the Mac (an Android phone’s VibeServer carries the Android app’s list). '
         + 'On Linux the same texts are in /usr/share/doc/vibeserver.' },
];

function el<K extends keyof HTMLElementTagNameMap>(tag: K, cls?: string, text?: string): HTMLElementTagNameMap[K] {
  const e = document.createElement(tag);
  if (cls) e.className = cls;
  if (text !== undefined) e.textContent = text;
  return e;
}

function row(item: LicenceItem): HTMLElement {
  const d = el('details', 'licItem');
  const s = el('summary');
  s.append(el('b', undefined, item.n + (item.v ? ' ' + item.v : '')), document.createTextNode(' — ' + item.l));
  d.append(s);
  // ★ The text is built on first open: a closed list is a few dozen short rows, not 190 KB of DOM.
  d.addEventListener('toggle', () => {
    if (!d.open || d.dataset.built) return;
    d.dataset.built = '1';
    if (item.c) d.append(el('div', 'lbl wrap', item.c));
    if (item.note) d.append(el('div', 'lbl wrap', item.note));
    for (const i of item.t) d.append(el('pre', 'licText', LICENCE_TEXTS[i]));
  });
  return d;
}

/** Fill `box` with the list once; later calls only show or hide it. */
export function toggleLicences(box: HTMLElement): void {
  if (!box.dataset.built) {
    box.dataset.built = '1';
    box.append(el('div', 'lbl wrap',
      'VibeServer is free software under the GNU GPL v3, built with the open-source software and data below. '
      + 'Each is used under its own licence, reproduced here in full: open one to read it.'));
    for (const g of GROUPS) {
      box.append(el('div', 'licHead', g.title), el('div', 'lbl wrap', g.intro));
      for (const item of LICENCES) if (item.on.includes(g.on)) box.append(row(item));
    }
  }
  box.hidden = !box.hidden;
}
