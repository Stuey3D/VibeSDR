/**
 * test_bw_link.ts — src/services/bwLink.ts: the passband SYNC (edge link) follows the mode (b101, Stuart 12-02), and both
 * clients read it. Run: node --no-warnings scripts/test_bw_link.ts   ★ SILENT: no audio, no network.
 */
import { readFileSync } from 'node:fs';
import { groupChanged, linkOnArrival, rememberLink, symmetricPassband, type LinkMemory } from '../src/services/bwLink.ts';

let pass = 0, fail = 0;
const ok = (c: boolean, what: string) => { (c ? pass++ : fail++); console.log(`  ${c ? 'ok  ' : 'FAIL'} ${what}`); };

console.log('── which passbands are symmetric ──');
for (const m of ['am', 'sam', 'sau', 'sal', 'amst', 'dsb', 'fm', 'nfm', 'wfm', 'AM']) ok(symmetricPassband(m), `${m}: symmetric (linked by default)`);
for (const m of ['usb', 'lsb', 'cw', 'cwu', 'cwl', 'ecssu', 'ecssl', 'drm', '', undefined]) ok(!symmetricPassband(m), `${String(m)}: one-sided (unlinked)`);

console.log('── a listener\'s session, mode by mode ──');
// a small model of either client: the link is set only when the mode crosses groups; a hand toggle is remembered by rememberLink
let mem: LinkMemory = null, mode: string | null = null, link = false;
const go = (m: string) => { if (groupChanged(mode, m)) link = linkOnArrival(m, mem); mode = m; return link; };
const tap = () => { link = !link; mem = rememberLink(mode, link, mem); return link; };
ok(go('am') === true, 'first arrival in AM: linked');
ok(go('usb') === false, 'AM → USB: unlinked');
ok(go('ecssu') === false, 'USB → ECSS-U: still unlinked');
ok(go('sam') === true, 'ECSS → SAM: linked again');
ok(tap() === false, 'unlink by hand in SAM');
ok(go('am') === false, 'SAM → AM (same group): stays unlinked — nothing re-set');
ok(go('lsb') === false, 'AM → LSB: unlinked');
ok(tap() === true, 'link by hand in LSB (lasts while there)');
ok(go('usb') === true, 'LSB → USB (same group): the hand link stays');
ok(go('cw') === true && go('am') === false, 'back to AM: AM\'s OWN choice (unlinked by hand earlier), not LSB\'s');
ok(go('wfm') === false, 'AM → WFM (same group): unchanged');
ok(go('usb') === false, 'WFM → USB: unlinked again, whatever was linked by hand in SSB before');
ok(go('nfm') === false && tap() === true, 'relink by hand in NFM…');
ok(go('lsb') === false && go('am') === true, '…and AM arrives linked from then on');

console.log('── both clients read it ──');
const web = readFileSync(new URL('../web/client/src/main.ts', import.meta.url), 'utf8');
const app = readFileSync(new URL('../src/components/ModeSelector.tsx', import.meta.url), 'utf8');
ok(/from '\.\.\/\.\.\/\.\.\/src\/services\/bwLink'/.test(web) && /bwLinkFollowMode\(\);/.test(web) && /rememberLink\(/.test(web), 'web: syncBw follows the mode, the tap remembers');
ok(/from '\.\.\/services\/bwLink'/.test(app) && /linkOnArrival\(current, bwLinkMem\)/.test(app) && /rememberLink\(current/.test(app), 'app: ModeSelector follows the mode, the tap remembers');
ok(!/\['am', 'sam', 'sau', 'sal', 'amst', 'dsb', 'fm', 'nfm', 'wfm'\]/.test(web + app), 'no client keeps its own copy of the symmetric list');

console.log(`\n${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
