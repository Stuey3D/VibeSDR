// eibiLang.ts — EiBi's language codes, for both clients (no app-only imports: the web's search reads this too).

/* ★★ EiBi language codes → the ISO codes the on-device transcriber uses (EiBi README §language codes; checked
 *  2026-10-15). Only languages the phones can transcribe are listed — the rest are no help to TRANSCRIBE. */
export const EIBI_LANG_ISO: Record<string, string> = {
  A: 'ar', C: 'zh', CA: 'yue', D: 'de', E: 'en', F: 'fr', HI: 'hi', I: 'it', IN: 'id', J: 'ja', K: 'ko',
  M: 'zh', NL: 'nl', P: 'pt', PO: 'pl', R: 'ru', S: 'es', T: 'th', TU: 'tr', UK: 'uk', VN: 'vi',
  // ★ Added 2026-10-15 — CRI's Czech hour on 7415 (CZ) gave AUTO no hint at all. A code the phone cannot transcribe
  //   is dropped by the caller (`supported`), so listing it costs nothing.
  CZ: 'cs', SK: 'sk', HU: 'hu', RO: 'ro', GR: 'el', SWE: 'sv', DA: 'da', NO: 'nb', FI: 'fi', HB: 'he', HR: 'hr',
  SR: 'sr', BU: 'bg', CT: 'ca', FS: 'fa', ML: 'ms', UR: 'ur', BE: 'bn', TAM: 'ta', SWA: 'sw', LT: 'lt', LV: 'lv',
  ES: 'et', AL: 'sq', BY: 'be', KZ: 'kk', AZ: 'az', GE: 'ka', IS: 'is', MA: 'mt',
};

/** ★★ 12-16 the languages of one schedule slot, as a listener reads them (Stuart: "On Air (EN)"): the ISO code in capitals
 *  ("E" → "EN", "F" → "FR", "M" → "ZH"); a code the table does not know is shown as EiBi wrote it. The comment is a
 *  server's "HHMM-HHMM · F" or the app's own schedule's bare language column ("E", "F,S"). */
export function eibiLangsOf(comment: string | undefined): string[] {
  const raw = String(comment || '');
  const i = raw.indexOf('·');
  const part = /\d{4}-\d{4}/.test(raw) ? (i >= 0 ? raw.slice(i + 1) : '') : raw;
  const out: string[] = [];
  for (const c of part.toUpperCase().split(/[,/ ]+/)) {
    const code = c.trim();
    if (!code || !/^[A-Z-]{1,5}$/.test(code)) continue;
    const shown = (EIBI_LANG_ISO[code] ?? code).toUpperCase();
    if (!out.includes(shown)) out.push(shown);
  }
  return out;
}
