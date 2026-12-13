/**
 * ★★★ b104 OFF / ADMIN ONLY / EVERYBODY — WHO SEES A MESSAGE TYPE'S CONTENT (Stuart 12-13: "add it so that they can be made
 * public with a warning"; then one "Off / Admin only / Everybody" choice per message type). The app's twin of the Setup
 * page's TEXT_REACH (android/app/src/main/cpp/vibe_setup_page.h); the server reads the same tokens (local_sdr_shim.cpp
 * VsTextGroup / vsTextLevel). Pure logic — the screen draws it (ServerModeScreen TextReachChoice).
 *
 *   TOKENS (in blockedModes, "+" options): a row's `pub` = Everybody, its `text` = Admin only, neither = Off. Everybody writes
 *   BOTH, so an older server reads it as Admin only — never more. A group's `legacy` token (an older build's one switch for
 *   several rows — "avdata+text") = Admin only on every row while none of the rows' own tokens is in the list; written back
 *   alone when every row is Admin only.
 *
 *   TO ADD A MODE (as paging was, b104): one TEXT_REACH entry { warning, note, rows: [{ id, label, text, pub, cap }] },
 *   one BLOCKABLE row { id: <its first text token>, label, parent, on: true, reach: '<key>' } in ServerModeScreen, the tokens
 *   in utils/newModes.ts OPTION_GENS and vibe_decoder_reach.h, the same entry on the Setup page, and a VsTextGroup on the
 *   server. Drawing, the confirm, greying and the summary come free.
 *
 *   ★★★ b104 (Stuart 12-13) ONE GROUP, DRAWN IN SEVERAL PLACES: a BLOCKABLE row's `only: [rowIds]` draws just those rows —
 *   ACARS + VDL2 in VHF ("avdata+text"), HFDL under the HFDL switch in VLF–HF ("hfdl+text"). Reading and writing are the
 *   group's, unchanged (the legacy word still means Admin only on all three).
 */

/** ★ ONE TEXT, TWO READERS: vibe_setup_page.h AVDATA_PUBLIC_NOTICE (Stuart 12-13, his words). */
export const AVDATA_PUBLIC_NOTICE = 'Aircraft messages aren’t intended for the public. Some countries allow them to be shared openly '
  + '(the US, for example, permits unencrypted aeronautical radio); others, including the UK, make passing on their contents an '
  + 'offence. Only switch this on if the law where this server is allows it — it’s your decision as the server’s owner.';
/** ★ ONE TEXT, TWO READERS: vibe_setup_page.h OFFBAND_PUBLIC_NOTICE. */
export const OFFBAND_PUBLIC_NOTICE = 'These messages aren’t intended for the public. Some countries allow them to be shared openly; '
  + 'others, including the UK, make passing on their contents an offence. Only switch this on if the law where this server is '
  + 'allows it — it’s your decision as the server’s owner.';
/** ★ ONE TEXT, TWO READERS: vibe_setup_page.h AVDATA_TEXT_NOTICE. */
export const AVDATA_TEXT_NOTICE = 'Flight IDs, registrations, positions and the label’s name are always shown. The message text: Off, '
  + 'Admin only (you, the owner, while you are signed in) or Everybody (every listener of this server, in the DATALINK list '
  + 'and the air & sea map’s MESSAGES). Never in the gallery or sent anywhere beyond this server.';
/** ★ ONE TEXT, TWO READERS: vibe_setup_page.h ALE_AMD_NOTICE. */
export const ALE_AMD_NOTICE = 'Off the amateur bands an ALE text message (AMD) is a private message between government, military '
  + 'or commercial stations. Admin only: the text is shown to you, the owner, while you are signed in. Everybody: to every '
  + 'listener of this server. Never in the gallery. Without it, listeners see who called whom and the message’s length.';
/** ★ ONE TEXT, TWO READERS: vibe_setup_page.h TONES_DIGITS_NOTICE. */
export const TONES_DIGITS_NOTICE = 'Off the amateur bands a 5-tone call’s number says who is being called on a private radio system. '
  + 'Admin only: the numbers are shown to you, the owner, while you are signed in. Everybody: to every listener of this server. '
  + 'Never in the gallery. DTMF off the amateur bands is never shown (it can be a phone number).';
/** ★ ONE TEXT, TWO READERS: vibe_setup_page.h DVSIG_IDS_NOTICE. */
export const DVSIG_IDS_NOTICE = 'Off the amateur bands a DMR, NXDN or dPMR radio ID says who is talking, and to whom, on someone '
  + 'else’s private radio system. Admin only: the IDs are shown to you, the owner, while you are signed in. Everybody: to every '
  + 'listener of this server. Never on the map. Otherwise listeners see only “DMR heard”, the colour code and the slot. '
  + 'On the amateur bands callsigns and IDs are always shown. The voice is never decoded.';

/** ★ ONE TEXT, TWO READERS: vibe_setup_page.h PAGING_NOTICE (★★★ b104 the paging decoder: Off / Admin only / Everybody). */
export const PAGING_NOTICE = 'POCSAG and FLEX pagers \u2014 one PAGE key, AUTO finds the protocol and rate. Off: nobody can run it, you included \u2014 '
  + 'switch it on here. Admin only: the PAGE key, and everything it decodes (addresses and message text), are for you, the owner, '
  + 'while you are signed in; nobody else sees any trace of it. Everybody: every listener of this server gets the PAGE key, can run '
  + 'it and sees everything it decodes. While PAGE runs, the audio of whoever runs it is silent (the whole stream on a shared dial) '
  + 'and raw IQ out is off. Pages are never kept in the gallery or a log, or sent beyond this server.';

export type TextReachRow = { id: string; label?: string; text: string; pub: string; cap?: string };
export type TextReachGroup = { legacy?: string; warning: string; note: string; rows: TextReachRow[] };
export type TextReachLevel = 0 | 1 | 2;

/** ONE TABLE, TWO READERS: vibe_setup_page.h TEXT_REACH (same keys, rows and tokens). */
export const TEXT_REACH: Record<string, TextReachGroup> = {
  avtext: { legacy: 'avdata+text', warning: AVDATA_PUBLIC_NOTICE, note: AVDATA_TEXT_NOTICE, rows: [
    { id: 'acars', label: 'ACARS', text: 'acars+text', pub: 'acars+public', cap: 'avdata' },
    { id: 'vdl2',  label: 'VDL2',  text: 'vdl2+text',  pub: 'vdl2+public',  cap: 'avdata' },
    { id: 'hfdl',  label: 'HFDL',  text: 'hfdl+text',  pub: 'hfdl+public',  cap: 'hfdl' } ] },
  ale:   { warning: OFFBAND_PUBLIC_NOTICE, note: ALE_AMD_NOTICE, rows: [{ id: 'ale', text: 'ale+amd', pub: 'ale+public' }] },
  tones: { warning: OFFBAND_PUBLIC_NOTICE, note: TONES_DIGITS_NOTICE, rows: [{ id: 'tones', text: 'tones+digits', pub: 'tones+public' }] },
  dvsig: { warning: OFFBAND_PUBLIC_NOTICE, note: DVSIG_IDS_NOTICE, rows: [{ id: 'dvsig', text: 'dvsig+ids', pub: 'dvsig+public' }] },
  // ★★★ b104 the PAGING decoder itself (Off / Admin only / Everybody — whoever may run it sees everything)
  paging: { warning: OFFBAND_PUBLIC_NOTICE, note: PAGING_NOTICE, rows: [{ id: 'paging', text: 'paging+owner', pub: 'paging+public' }] },
};
export const TEXT_REACH_WORDS = ['Off', 'Admin only', 'Everybody'] as const;

/** Every token the choice writes (never a mode). */
export function textReachTokens(): Set<string> {
  const t = new Set<string>();
  for (const g of Object.values(TEXT_REACH)) { if (g.legacy) t.add(g.legacy); for (const r of g.rows) { t.add(r.text); t.add(r.pub); } }
  return t;
}

const ownOf = (csv: string) => new Set(String(csv || '').split(/[,;\s]+/).filter(Boolean).map((t) => t.toLowerCase()));

/** A row's level in the list: 0 Off, 1 Admin only, 2 Everybody — the server's vsTextLevel. */
export function textReachLevel(key: string, rowId: string, csvOrOwn: string | Set<string>): TextReachLevel {
  const g = TEXT_REACH[key];
  if (!g) return 0;
  const own = typeof csvOrOwn === 'string' ? ownOf(csvOrOwn) : csvOrOwn;
  let any = false;
  for (const r of g.rows) {
    const pub = own.has(r.pub), txt = own.has(r.text);
    if (r.id === rowId && pub) return 2;
    if (r.id === rowId && txt) return 1;
    any = any || pub || txt;
  }
  return !any && g.legacy && own.has(g.legacy) ? 1 : 0;
}

/** The list with one row set to `level`, every other row of the group kept, written canonically (the page's textReachSet). */
export function textReachSet(csv: string, key: string, rowId: string, level: TextReachLevel): string {
  const g = TEXT_REACH[key];
  const toks = String(csv || '').split(/[,;\s]+/).filter(Boolean);
  if (!g) return toks.join(',');
  const own = ownOf(csv);
  const lv: Record<string, number> = {};
  for (const r of g.rows) lv[r.id] = r.id === rowId ? level : textReachLevel(key, r.id, own);
  const mine = new Set<string>([...(g.legacy ? [g.legacy] : []), ...g.rows.flatMap((r) => [r.text, r.pub])]);
  const out = toks.filter((t) => !mine.has(t.toLowerCase()));
  if (g.legacy && g.rows.every((r) => lv[r.id] === 1)) return [...out, g.legacy].join(',');
  for (const r of g.rows) { if (lv[r.id] >= 1) out.push(r.text); if (lv[r.id] >= 2) out.push(r.pub); }
  if (g.legacy && g.rows.every((r) => lv[r.id] >= 1)) out.push(g.legacy);   // ★ an older server: Admin only on all — never more
  return out.join(',');
}
