/**
 * ★★★ b101 THE GALLERY'S OWNER CLEAN-UP — the rules behind the gallery's ADMIN key, ONE copy for both clients: the app
 * (GalleryOverlay) and the web (galleryPanel.ts — filter query and words, the chunked delete, the sweep, the messages).
 *
 * The server (local_sdr_shim.cpp, POST /vibeserver/gallery/delete): admin only — the admin ticket or a fresh nonce pair;
 * 403 where there is no admin password, 401 without the proof, 429 while another clean-up runs. Body = item names, one a
 * line, at most 1,000 a request. `all=1` + gallery.json's own filters deletes everything those filters show: `dry=1`
 * counts it and fixes `until` from the server's clock; the sweep then goes with that `until`, at most 2,000 a request,
 * `more` while some are left. Answers {ok, removed, bytes} (and matched / until for a count).
 *
 * Pure: no React, no fetch of its own — the caller hands in `post`.
 */
import { radioQuery } from './logRadio.ts';
import { galleryRangeQuery, galleryRangePhrase } from './galleryPager.ts';
import { qualityQuery, QUALITY_FILTERS, type QualityFilter } from './captureQuality.ts';
import { galleryViewQuery, galleryViewWords, type GalleryDxView } from './galleryDx.ts';

/** The server takes up to this many names in one request. */
export const GALLERY_DELETE_CHUNK = 1000;

/** The admin ticket as a query ("vs_admin_ticket=…"), or '' — a nonce pair is single-use, so it cannot sign the several
 *  requests a clean-up makes; only a ticket counts as "already signed in" here. */
export function galleryTicketQuery(cred: string | null | undefined): string {
  const q = String(cred || '').replace(/^[?&]+/, '');
  const m = /(?:^|&)(vs_admin_ticket=[^&#]+)/.exec(q);
  return m ? m[1] : '';
}

/** The list's filters as the delete reads them (gallery.json's own names) — the web's galFilterQuery.
 *  ★★ b101 + the DX key and the search (galleryDx.ts): DELETE ALL SHOWN must sweep exactly what the list shows. */
export function galleryFilterQuery(o: { kind: string; radio: string; range: string; qfOk: boolean; qf: QualityFilter;
                                        complete: boolean; noLoss: boolean; view?: GalleryDxView; dxOk?: boolean; findOk?: boolean }): string {
  return `kind=${o.kind ? encodeURIComponent(o.kind) : ''}${radioQuery(o.radio)}${galleryRangeQuery(o.range)}`
    + (o.qfOk ? qualityQuery(o.qf, o.complete, o.noLoss) : '')
    + (o.view ? galleryViewQuery({ ...o.view, far: false }, !!o.dxOk, !!o.findOk) : '');
}

/** What the filters show, in words, for the confirm: "METEOR · last 24 hours · complete only". */
export function galleryFilterWords(o: { kindLabel: string; radioLabel: string; range: string; rangeOk: boolean; qfOk: boolean;
                                        qf: QualityFilter; complete: boolean; noLoss: boolean; view?: GalleryDxView; dxOk?: boolean; findOk?: boolean }): string {
  const parts = [o.kindLabel || 'every decoder'];
  if (o.radioLabel) parts.push(o.radioLabel);
  const range = o.rangeOk ? galleryRangePhrase(o.range) : '';
  if (range) parts.push(range);
  if (o.qfOk && o.complete) parts.push('complete only');
  if (o.qfOk && o.noLoss) parts.push('no loss on our side');
  if (o.qfOk && o.qf) parts.push(QUALITY_FILTERS.find((f) => f.id === o.qf)?.label.toLowerCase() || o.qf);
  const v = o.view ? galleryViewWords(o.view, !!o.dxOk, !!o.findOk) : '';
  if (v) parts.push(v);
  return parts.join(' · ');
}

const n = (x: number) => x.toLocaleString('en-GB');
export const GALLERY_SIGNIN_ENDED = 'Your admin sign-in has ended — press ADMIN and sign in again.';

/** A refused request in words. */
export function galleryDeleteError(status: number, j: unknown): string {
  if (status === 401) return GALLERY_SIGNIN_ENDED;
  if (status === 429) return 'Another clean-up is running on this server — try again in a moment.';
  const e = (j as { error?: unknown } | null)?.error;
  return typeof e === 'string' && e ? e.slice(0, 200) : status ? `The server refused (${status}).` : 'Could not reach the server.';
}

/** The sign-in's refusal in words (GET /vibeserver/admin-ticket). */
export function galleryTicketError(status: number): string {
  return status === 401 ? 'Wrong admin password — or too many attempts; wait a moment and try again.'
    : status === 404 ? 'This server has no admin password set.' : 'This server cannot issue an admin session.';
}

export type GalleryPost = (query: string, body?: string) => Promise<{ ok: boolean; j: any; err: string }>;

/** The result line under the bar after a delete. */
export function galleryDeletedWords(removed: number, bytesText: string, err = ''): string {
  if (err) return `${err}${removed ? ` (${n(removed)} deleted before that)` : ''}`;
  return `Deleted ${n(removed)} item${removed === 1 ? '' : 's'} · ${bytesText} freed.`;
}

/** DELETE SELECTED: the names in chunks the server takes. → what went, and the first refusal. */
export async function galleryDeleteNames(names: readonly string[], post: GalleryPost,
                                         progress?: (done: number, of: number) => void): Promise<{ removed: number; bytes: number; err: string }> {
  let removed = 0, bytes = 0, err = '';
  for (let i = 0; i < names.length; i += GALLERY_DELETE_CHUNK) {
    progress?.(Math.min(i + GALLERY_DELETE_CHUNK, names.length), names.length);
    const r = await post('', names.slice(i, i + GALLERY_DELETE_CHUNK).join('\n') + '\n');
    if (!r.ok) { err = r.err; break; }
    removed += Number(r.j?.removed) || 0; bytes += Number(r.j?.bytes) || 0;
  }
  return { removed, bytes, err };
}

/** DELETE ALL SHOWN, after its count: the sweep with the count's `until` (anything saved since is kept), until the server
 *  says nothing is left or removes nothing. */
export async function galleryDeleteAll(filterQ: string, until: number, post: GalleryPost,
                                       progress?: (removed: number) => void): Promise<{ removed: number; bytes: number; err: string }> {
  let removed = 0, bytes = 0, err = '';
  for (let pass = 0; pass < 1000; pass++) {
    progress?.(removed);
    const r = await post(`all=1&${filterQ}&until=${until}`);
    if (!r.ok) { err = r.err; break; }
    removed += Number(r.j?.removed) || 0; bytes += Number(r.j?.bytes) || 0;
    if (!r.j?.more || !r.j?.removed) break;
  }
  return { removed, bytes, err };
}

/** The confirm for DELETE ALL SHOWN. */
export function galleryDeleteAllConfirm(count: number, words: string, bytesText: string): string {
  return `Delete ALL ${n(count)} item${count === 1 ? '' : 's'} shown — ${words} — ${bytesText}?\n\n`
    + 'That is every page of this list, not just this one. Anything saved from now on is kept. It cannot be undone. '
    + 'Nobody listening is affected.';
}
