/**
 * lazy/explainText.ts — b100 main.ts split (Stuart 11-29). EXPLAIN's two readers — the CW / RTTY dictionary
 * (src/utils/cwVocab) and the amateur messages' explainer (src/utils/amateurExplain), ~37 KB of script — are fetched the
 * first time a box EXPLAIN can read is shown (main.ts syncCwPlain → explainNow: a CW, RTTY or PSK box, a spots list), so
 * the key's first press explains at once. ★ The CW TERMS GUIDE (cwGuide.ts, which searches the same dictionary) comes when
 * it is opened (mobile.ts).
 */
export { plainEnglish } from '../../../../src/utils/cwVocab';
export { explainSpot, explainFreeText, showRawUnder } from '../../../../src/utils/amateurExplain';
