/**
 * timeStations.ts — the TIME decoder's per-station tuning hint, ONE TABLE for both clients (web main.ts #timeHint, app
 * ModeSelector's STATION row). Each station implies its own FREQUENCY and its own MODE, and the mode matters as much as
 * the frequency: these carry their code as carrier amplitude, so CW turns it into a beat note the decoder can follow.
 * In AM a DC-blocking demodulator flattens a steady carrier to silence. `<b>` marks the words the web draws bold; the
 * app takes the plain text (timeHintText).
 */
export const TIME_STATIONS: Record<string, { label: string; hint: string }> = {
  msf:   { label: 'MSF',   hint: 'MSF, Anthorn — tune <b>60.000 kHz</b> in <b>CW</b>.' },
  dcf77: { label: 'DCF77', hint: 'DCF77, Mainflingen — tune <b>77.500 kHz</b> in <b>CW</b>.' },
  // ★ V12 2026-11-16 TDF (ALS162): the code is in the carrier's PHASE, so it must be a CW beat note — AM shows nothing.
  tdf:   { label: 'TDF',   hint: 'TDF, Allouis (France) — tune <b>162.000 kHz</b> in <b>CW</b>. Its code is in the carrier’s '
                                 + '<b>phase</b>, so in AM there is nothing to read. French time (CET/CEST).' },
  wwvb:  { label: 'WWVB', hint: 'WWVB, Fort Collins — tune <b>60.000 kHz</b> in <b>CW</b>. '
                                 + 'Note MSF shares this frequency: which one you hear is geography.' },
  // ★ V12: JJY (NICT) — 40 kHz Ohtakadoya-yama, 60 kHz Hagane-yama; JST (UTC+9).
  jjy:   { label: 'JJY',   hint: 'JJY, Japan — tune <b>40.000 kHz</b> (Ohtakadoya-yama) or <b>60.000 kHz</b> (Hagane-yama) '
                                 + 'in <b>CW</b>. The time shown is <b>JST</b> (UTC+9). Strongest in East Asia.' },
  // ★★ AM, not CW, and the only station here that is: WWV's code rides a 100 Hz subcarrier on the
  //    AM signal rather than switching the carrier. Tuned in CW there is nothing to decode.
  // ★ The year is not shown from the air — see decodeWwv: its year field could not be identified
  //   against real signals, so the date is built from day-of-year and this machine's year.
  wwv:   { label: 'WWV',   hint: 'WWV, Fort Collins — <b>2.5 / 5 / 10 / 15 / 20 MHz</b> in <b>AM</b> '
                                 + '(not CW). Strongest in North America; from Europe try 15 MHz in '
                                 + 'the afternoon.' },
  rwm:   { label: 'RWM',   hint: 'RWM, Moscow — <b>4.996 / 9.996 / 14.996 MHz</b> in <b>CW</b>. '
                                 + 'Markers only: RWM transmits <b>no date or time code</b>, so none can be shown.' },
};

/** The whole hint as the web's #timeHint draws it (HTML: the table's <b> marks). */
export function timeHintHtml(station: string): string {
  const st = TIME_STATIONS[station];
  if (!st) return '';
  return st.hint + ' The fields fill in as they arrive' + (station === 'rwm' ? '.' : '; a reading is only shown once a second minute confirms it.');
}
/** ★ The app's line under STATION: the same words, plain. AUTO (the app's default — the station picked from the dial) says so. */
export function timeHintText(station: string): string {
  if (station === 'auto') return 'AUTO picks the station from the dial. 60 kHz is both MSF and WWVB — pick one here if AUTO picks the wrong one.';
  return timeHintHtml(station).replace(/<\/?b>/g, '');
}
