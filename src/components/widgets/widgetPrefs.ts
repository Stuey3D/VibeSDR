/**
 * ★★★ WIDGET CARDS (Stuart 12-22) — optional cards for power users, on slim strips at the LEFT and RIGHT edges of the
 * waterfall (Samsung edge-panel style). They NEVER touch the main control deck: the deck stays exactly as it is.
 * Chosen in MAIN MENU → WIDGET CARDS; saved for every server (lsv_widgets). A card is drawn only while it is open —
 * the one thing that moves while closed is the RECORDER tab, which breathes while a recording runs.
 */
import AsyncStorage from '@react-native-async-storage/async-storage';

export type WidgetId = 'rec' | 'snr' | 'sql' | 'noise' | 'vol' | 'spec' | 'wf' | 'clock' | 'gallery' | 'now' | 'bm' | 'peak' | 'eq';
export type WidgetSide = 'L' | 'R';
export type WidgetPick = { id: WidgetId; side: WidgetSide };

export const WIDGETS: { id: WidgetId; label: string; colour: string; note: string }[] = [
  { id: 'rec',     label: 'RECORDER',       colour: '#E6E9EC', note: 'A record button on the edge: tap to start, tap again to stop. It breathes red while recording.' },
  { id: 'snr',     label: 'SNR HISTORY',    colour: '#F5A623', note: 'The signal-to-noise ratio over the last two minutes — kept up to date even while the card is shut.' },
  { id: 'sql',     label: 'SQUELCH',        colour: '#4FD1E8', note: 'The squelch bar and auto squelch.' },
  { id: 'noise',   label: 'NOISE CONTROLS', colour: '#2EC4B6', note: 'Noise reduction, noise blanker and notch.' },
  { id: 'spec',    label: 'AUDIO SPECTRUM', colour: '#4C8DFF', note: 'The audio you hear, as 15 bands.' },
  { id: 'wf',      label: 'AUDIO WATERFALL', colour: '#A98BFF', note: 'The audio you hear, scrolling down: fine detail from 0 to the top of your filter.' },
  { id: 'now',     label: 'NOW PLAYING',    colour: '#FF6FB0', note: 'The station\'s name and text (RDS, DAB), or the bookmark you are on.' },
  { id: 'bm',      label: 'BOOKMARKS',      colour: '#E0A33A', note: 'Your bookmarks for this server — tap one to tune to it.' },
  { id: 'peak',    label: 'PEAK HOLD',      colour: '#E8B4F8', note: 'The strongest signal and best SNR since you opened it, with a reset.' },
  { id: 'eq',      label: 'EQ PRESETS',     colour: '#7CE07A', note: 'Your EQ presets and your own saved EQs: tap one to switch (AUDIO › AUDIO SHAPING).' },
  { id: 'vol',     label: 'VOLUME',         colour: '#FFD84D', note: 'The app\'s own volume (Mac).' },
  { id: 'gallery', label: 'GALLERY LATEST', colour: '#FF8A4C', note: 'The newest SSTV, WEFAX or NAVTEX in this server\'s gallery.' },
  { id: 'clock',   label: 'CLOCK',          colour: '#CFD8DC', note: 'UTC and local time.' },
];
export const widgetColour = (id: WidgetId) => WIDGETS.find((w) => w.id === id)?.colour ?? '#ccc';

const KEY = 'lsv_widgets';
export async function loadWidgetPicks(): Promise<WidgetPick[]> {
  try {
    const v = await AsyncStorage.getItem(KEY);
    const a = v ? JSON.parse(v) : [];
    return Array.isArray(a) ? a.filter((p) => p && WIDGETS.some((w) => w.id === p.id) && (p.side === 'L' || p.side === 'R')) : [];
  } catch { return []; }
}
export function saveWidgetPicks(p: WidgetPick[]): void { AsyncStorage.setItem(KEY, JSON.stringify(p)).catch(() => {}); }

/** Off / left / right for one widget, keeping the order the user added them in. */
export function setWidgetSide(picks: WidgetPick[], id: WidgetId, side: WidgetSide | null): WidgetPick[] {
  const i = picks.findIndex((p) => p.id === id);
  if (side == null) return i < 0 ? picks : picks.filter((p) => p.id !== id);
  if (i < 0) return [...picks, { id, side }];
  return picks.map((p) => (p.id === id ? { id, side } : p));
}
