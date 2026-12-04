// test_gallery_admin.ts — the app's gallery clean-up (src/utils/galleryAdmin.ts; the web's galleryPanel.ts rules, 3bac3d813):
// only a TICKET counts as signed in, the filter query is gallery.json's own, the delete goes in the server's chunks, DELETE
// ALL SHOWN sweeps with the count's `until` until nothing is left, and refusals read in words. Also checks the app wires it.
//   node --no-warnings scripts/test_gallery_admin.ts
import { readFileSync } from 'node:fs';
import { galleryTicketQuery, galleryFilterQuery, galleryFilterWords, galleryDeleteError, galleryTicketError, galleryDeletedWords,
         galleryDeleteNames, galleryDeleteAll, galleryDeleteAllConfirm, GALLERY_DELETE_CHUNK, type GalleryPost } from '../src/utils/galleryAdmin.ts';

let pass = 0, fail = 0;
const ok = (c: boolean, what: string) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };

// ── the credential ──
ok(galleryTicketQuery('&vs_admin_ticket=abc%2B1') === 'vs_admin_ticket=abc%2B1', 'a ticket (leading & as the screen keeps it)');
ok(galleryTicketQuery('vs_admin_ticket=t1&vs_takeover=1') === 'vs_admin_ticket=t1', 'the ticket alone, never the takeover flag');
ok(galleryTicketQuery('&vs_admin_nonce=n&vs_admin_auth=a') === '', 'a nonce pair is single-use: not "signed in" here');
ok(galleryTicketQuery('') === '' && galleryTicketQuery(undefined) === '' && galleryTicketQuery(null) === '', 'nothing = nothing');

// ── the filters, as gallery.json names them ──
const base = { kind: '', radio: '', range: 'all', qfOk: false, qf: '' as const, complete: false, noLoss: false };
ok(galleryFilterQuery(base) === 'kind=&since=0', 'ALL, every radio, all time: kind= (empty) + since=0');
ok(galleryFilterQuery({ ...base, kind: 'lrpt', range: '24h' }).startsWith('kind=lrpt&since='), 'METEOR in the last 24 h');
ok(galleryFilterQuery({ ...base, radio: 'a1b2c3d4' }).includes('&radio=a1b2c3d4'), 'a radio pick rides along');
ok(!galleryFilterQuery({ ...base, complete: true, qf: 'poor' }).includes('complete'), 'quality keys only where the server knows them (qf)');
ok(galleryFilterQuery({ ...base, qfOk: true, complete: true, noLoss: true, qf: 'poor' }).endsWith('&complete=1&clean=1&q=poor'),
   'COMPLETE ONLY · NO LOSS · POOR');
const w = galleryFilterWords({ kindLabel: 'METEOR', radioLabel: '', range: '24h', rangeOk: true, qfOk: true, qf: 'poor', complete: true, noLoss: false });
ok(w.startsWith('METEOR · ') && w.includes('complete only') && w.endsWith('poor'), `the confirm's words: "${w}"`);
ok(galleryFilterWords({ kindLabel: '', radioLabel: '', range: 'all', rangeOk: true, qfOk: false, qf: '', complete: false, noLoss: false }) === 'every decoder',
   'nothing filtered = every decoder');

// ── refusals in words ──
ok(galleryDeleteError(401, null).includes('sign in again'), '401 = the sign-in ended');
ok(galleryDeleteError(429, null).includes('Another clean-up'), '429 = another clean-up is running');
ok(galleryDeleteError(403, { error: 'this server has no admin password' }) === 'this server has no admin password', "the server's own words");
ok(galleryDeleteError(0, null) === 'Could not reach the server.', 'no answer');
ok(galleryTicketError(401).startsWith('Wrong admin password') && galleryTicketError(404).includes('no admin password'), 'the sign-in refusals');
ok(galleryDeletedWords(1, '2 KB') === 'Deleted 1 item · 2 KB freed.' && galleryDeletedWords(2500, '9 MB').startsWith('Deleted 2,500 items'), 'the result line');
ok(galleryDeletedWords(3, '', 'Nope') === 'Nope (3 deleted before that)', 'a failure part-way says what went');
ok(galleryDeleteAllConfirm(1, 'METEOR', '1 MB').startsWith('Delete ALL 1 item shown — METEOR — 1 MB?'), 'the DELETE ALL confirm');

// ── the requests ──
(async () => {
  const sent: { q: string; body?: string }[] = [];
  const post: GalleryPost = async (q, body) => { sent.push({ q, body }); const n = (body ?? '').split('\n').filter(Boolean).length; return { ok: true, j: { removed: n, bytes: n * 10 }, err: '' }; };
  const names = Array.from({ length: 2345 }, (_, i) => `item-${i}.png`);
  const r = await galleryDeleteNames(names, post);
  ok(sent.length === 3 && sent.every((x) => x.q === ''), `2,345 names = ${sent.length} requests of at most ${GALLERY_DELETE_CHUNK}`);
  ok(sent[0].body!.split('\n').filter(Boolean).length === 1000 && sent[2].body!.split('\n').filter(Boolean).length === 345, 'one name a line, 1000 + 1000 + 345');
  ok(r.removed === 2345 && r.bytes === 23450 && !r.err, 'removed and bytes summed');

  let calls = 0;
  const failing: GalleryPost = async () => (++calls === 2 ? { ok: false, j: null, err: 'refused' } : { ok: true, j: { removed: 1000, bytes: 1 }, err: '' });
  const f = await galleryDeleteNames(names, failing);
  ok(f.err === 'refused' && f.removed === 1000 && calls === 2, 'a refusal stops the run and keeps the count so far');

  const sweep: string[] = [];
  let left = 4500;
  const allPost: GalleryPost = async (q) => { sweep.push(q); const n = Math.min(2000, left); left -= n; return { ok: true, j: { removed: n, bytes: n, more: left > 0 }, err: '' }; };
  const a = await galleryDeleteAll('kind=lrpt&since=0', 1765000000, allPost);
  ok(sweep.length === 3 && sweep.every((q) => q === 'all=1&kind=lrpt&since=0&until=1765000000'), 'DELETE ALL: the same filters and until every pass');
  ok(a.removed === 4500 && !a.err, '2,000 a pass until the server says none are left');
  let spins = 0;
  const stuck: GalleryPost = async () => { spins++; return { ok: true, j: { removed: 0, more: true }, err: '' }; };
  await galleryDeleteAll('kind=', 1, stuck);
  ok(spins === 1, 'a pass that removes nothing ends the sweep (no endless loop)');

  // ── the app wires it ──
  const g = readFileSync(new URL('../src/components/GalleryOverlay.tsx', import.meta.url), 'utf8');
  ok(/\/vibeserver\/gallery\/delete\?/.test(g) && /method: 'POST'/.test(g), 'GalleryOverlay posts to /vibeserver/gallery/delete');
  ok(/\/vibeserver\/admin-ticket\?/.test(g) && /resolveVibeAdminAuth\(b, pw\)/.test(g), 'sign-in: the challenge and the ticket from one base');
  ok(/\{keyAvail && \(/.test(g) && /srvAdmin \|\| adminHint \|\| !!ticketQ/.test(g), 'the ADMIN key only where there is an admin password');
  ok(/dry=1/.test(g) && /galleryDeleteAll\(filterQ, until/.test(g), 'DELETE ALL SHOWN counts first, then sweeps with until');
  const sdr = readFileSync(new URL('../src/screens/SDRScreen.tsx', import.meta.url), 'utf8');
  ok(/adminTicket=\{adminAuthQ\}/.test(sdr) && /adminHint=\{adminSet\}/.test(sdr), 'SDRScreen hands the gallery its admin state');

  const web = readFileSync(new URL('../web/client/src/galleryPanel.ts', import.meta.url), 'utf8');
  ok(/galleryDeleteNames\(names, galPost/.test(web) && /galleryDeleteAll\(fq, until, galPost/.test(web) && /galleryFilterQuery\(\{/.test(web),
     'web: the same rules (galleryAdmin.ts) — one copy for both clients');
  console.log(`\ntest_gallery_admin: ${pass} passed, ${fail} failed`);
  process.exit(fail ? 1 : 0);
})();
