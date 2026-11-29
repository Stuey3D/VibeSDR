/**
 * skyRadio.ts — "which radio is this page?" from its …/r/<id> base, for the sky plot's own-radio pick. Its own small file
 * (b100 main.ts split, Stuart 11-29) so the web page's start-up code can ask without carrying the whole sky plot
 * (skyPlot.ts re-exports it — every caller there is unchanged).
 */
export function skyRadioFromBase(base: string | null | undefined): string {
  const m = String(base ?? '').match(/\/r\/([0-9a-z]{1,16})\/?(?:[?#].*)?$/);
  return m ? m[1] : '';
}
