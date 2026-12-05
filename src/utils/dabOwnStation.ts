/**
 * ★★★ b101-setup-parity DAB OWN STATION PER LISTENER — the note under the owner's choice (RadioConfig::dabOwnStation,
 * docs/v12/DAB-OWN-STATION.md). ONE RULE, TWO READERS: vibe_setup_page.h dabOwnText says exactly the same, word for word;
 * scripts/test-setup-parity-native.mjs runs both on the same inputs.
 *   setting: -1 the benchmark's rule (on when the box measured N >= the listener limit), 1 on, 0 off
 *   n:       the benchmark's dabStations.n (0 = not measured) · limit: the listener limit
 */
export function dabOwnText(setting: number, n: number, limit: number): string {
  if (!(n > 0)) return 'Not measured yet: run the benchmark to see how many listeners this box can give their own station.';
  const on = setting === 1 || (setting === -1 && n >= Math.max(1, limit));
  if (setting === -1 && on) return 'On: this box can give up to ' + n + ' listeners their own DAB station, and the listener limit is ' + limit + '.';
  if (setting === -1) return 'Off: this box can give up to ' + n + ' listeners their own DAB station. Lower the listener limit to ' + n + ' to turn it on.';
  if (setting === 1 && n < limit) return 'On by your choice: up to ' + n + ' listeners get their own station — what this box measured, below the listener limit of ' + limit + '. Past that, a pick changes the station for everyone on it.';
  if (setting === 1) return 'On by your choice: this box can give up to ' + n + ' listeners their own DAB station.';
  return 'Off by your choice: everyone hears the same station. This box could give up to ' + n + ' listeners their own.';
}
