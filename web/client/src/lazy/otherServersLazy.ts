/**
 * lazy/otherServersLazy.ts — ★★★ "OTHER SERVERS I HOST" on the landing screen (Stuart 12-20): the owner's links to their other
 * SDR servers, description and logo, never the raw link. Fetched only where a server has such links (the logos are most of
 * this chunk), so every other first visit pays nothing. The rule is src/utils/otherServers.ts, shared with the app.
 * ★ Built with the DOM, not innerHTML: the text came from a server's owner.
 * ★ noopener + noreferrer: the opened page must not be able to steer this tab.
 */
import { OTHER_SERVERS_HEAD, OTHER_SERVERS_SUB, otherServerName, otherServersOf } from '../../../../src/utils/otherServers';
import { SERVER_LOGOS } from './serverLogosData';

export function drawOtherServers(host: HTMLElement, list: unknown): void {
  const rows = otherServersOf(list);
  host.textContent = '';
  host.style.display = rows.length ? '' : 'none';
  if (!rows.length) return;
  const head = document.createElement('div');
  head.className = 'sub osHead';
  const b = document.createElement('b'); b.textContent = OTHER_SERVERS_HEAD;
  head.append(b, `, ${OTHER_SERVERS_SUB}`);
  host.append(head);
  for (const s of rows) {
    const name = otherServerName(s.type);
    const a = document.createElement('a');
    a.className = 'osLink'; a.href = s.url; a.target = '_blank'; a.rel = 'noopener noreferrer';
    a.title = `Opens this ${name} in a new tab`;
    if (s.desc) { const t = document.createElement('span'); t.textContent = s.desc; a.append(t); }
    const type = document.createElement('span'); type.className = 'osType'; type.textContent = name;
    const img = document.createElement('img');
    img.src = SERVER_LOGOS[s.type] ?? SERVER_LOGOS.other; img.alt = ''; img.width = 34; img.height = 34;
    type.append(img); a.append(type);
    host.append(a);
  }
}
