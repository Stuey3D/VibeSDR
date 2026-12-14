// test_gallery_save_name.ts — 12-14 the name a gallery item is saved under (src/utils/gallerySaveName.ts): the web's
// DOWNLOAD and the app's OPEN / SAVE share it, and the app's save hands out no admin ticket.
//   npx --no-install tsx scripts/test_gallery_save_name.ts
import { readFileSync } from 'node:fs';
import { galleryPicName, galleryStripName, galleryFileSafe, GALLERY_SKY_NAME } from '../src/utils/gallerySaveName';
import { GALLERY_ALIGN_NONE } from '../src/utils/galleryAlign';

let pass = 0, fail = 0;
const eq = (what: string, got: unknown, want: unknown) => {
  const ok = JSON.stringify(got) === JSON.stringify(want); ok ? pass++ : fail++;
  console.log(`   ${ok ? 'ok  ' : 'FAIL'} ${what}${ok ? '' : `\n        got  ${JSON.stringify(got)}\n        want ${JSON.stringify(want)}`}`);
};
const N = 'WEFAX Northwood 2026-12-14 0600.png';
eq('as saved: its own name', galleryPicName(N, GALLERY_ALIGN_NONE, 0), N);
eq('shifted: "… aligned.png"', galleryPicName(N, { s: 120, k: 0 }, 0), 'WEFAX Northwood 2026-12-14 0600 aligned.png');
eq('turned: "… rotated 90.png"', galleryPicName(N, GALLERY_ALIGN_NONE, 90), 'WEFAX Northwood 2026-12-14 0600 rotated 90.png');
eq('both: "… aligned rotated 270.png"', galleryPicName(N, { s: 0, k: -8 }, 270), 'WEFAX Northwood 2026-12-14 0600 aligned rotated 270.png');
eq('a text item keeps its name', galleryPicName('ISM 433.92 2026-10-25.txt', GALLERY_ALIGN_NONE, 0), 'ISM 433.92 2026-10-25.txt');
eq('the strip: "… SNR strip.png"', galleryStripName(N, 0), 'WEFAX Northwood 2026-12-14 0600 SNR strip.png');
eq('…turned', galleryStripName(N, 180), 'WEFAX Northwood 2026-12-14 0600 SNR strip rotated 180.png');
eq('the sky plot', GALLERY_SKY_NAME, 'Sky plot.png');
eq('file-safe: the words stay', galleryFileSafe(N), N);
eq('…no path separators or refused characters', galleryFileSafe('a/b\\c:d*e?"f"<g>|h.png'), 'a b c d e f g h.png');
eq('…never a dot file', galleryFileSafe('..hidden.txt'), 'hidden.txt');
eq('…never empty', galleryFileSafe('///'), 'gallery item');
eq('…bounded', galleryFileSafe('x'.repeat(300)).length, 120);
// ★ both clients wired
const web = readFileSync(new URL('../web/client/src/galleryPanel.ts', import.meta.url), 'utf8');
const app = readFileSync(new URL('../src/components/GalleryOverlay.tsx', import.meta.url), 'utf8');
eq('the web names its downloads from it', ['galleryPicName(', 'galleryStripName(', 'GALLERY_SKY_NAME'].every((k) => web.includes(k)), true);
eq('the app names its saves from it', ['galleryPicName(', 'galleryStripName(', 'GALLERY_SKY_NAME'].every((k) => app.includes(k)), true);
{ const calls = app.match(/Linking\.openURL\([^\n]*/g) || [];
  eq('the app hands no admin ticket to the browser: every Linking.openURL goes through takeUrl (read auth only)',
     calls.length > 0 && calls.every((c) => c.includes('takeUrl(')), true);
  eq('…the share sheet gets a cache file, never a server URL', /Share\.share\(\{ url: uri \}/.test(app) && !/Share\.share\(\{ url: (?!uri)/.test(app), true);
  eq('…and takeUrl passes no ticket', /const takeUrl = \(url: string\) => withReadAuth\(url, readAuth\);/.test(app), true); }
console.log(`gallery save name: ${pass} passed, ${fail} failed`);
if (fail) process.exit(1);
