/**
 * useKnownLabels.ts — ★★★ 12-20 THE SIGNAL LABELS THAT CHANGE ON THEIR OWN, MERGED WHERE THEY ARE DRAWN.
 *
 * The voice skimmer's marks and the satellites in range arrive every 2–4 s for as long as anybody listens. As SDRScreen state each
 * new list re-rendered that whole 21k-line screen (7053 at rest on the Mac: 15 times in 20 s — over half of all its JavaScript). Now
 * the screen holds them in LiveValues and passes the FEED, whose identity changes only with the steady parts; the waterfall, which
 * draws them, is the one component a new list wakes. The order of the merges is the screen's old one: table / bookmarks / tags →
 * satellites → skimmer and voice marks → ISM channels.
 */
import { useMemo } from 'react';
import { useLive, type LiveValue } from '../utils/liveValue';
import { satLabelSignals, withSatLabels, type KnownSignal, type SatLabelEntry } from '../utils/knownSignals';
import { orbLabelPlan } from '../utils/orbcommView';
import type { OrbStatus } from '../services/orbcomm';
import { withSkimLabels } from '../services/bandSkim';
import { voiceMarks, type VoiceList } from '../services/voiceSkim';
import { withIsmChannels } from '../utils/ismChannels';

export interface KnownLabelFeed {
  base: readonly KnownSignal[] | null;
  sats: LiveValue<SatLabelEntry[]>;
  /** The ORBCOMM decoder's report while it runs (it confirms or places its birds), else null. */
  orb: OrbStatus | null;
  skim: readonly KnownSignal[];
  voices: LiveValue<VoiceList | null>;
  /** The NEWEST voice list: `voices` moves only when what is drawn changes, and voiceMarks drops an old list. */
  voiceNow: { readonly current: VoiceList | null };
  voiceOn: boolean;
  ism: readonly KnownSignal[];
}

const NO_SATS: SatLabelEntry[] = [];

export function mergeKnownLabels(f: KnownLabelFeed, sats: readonly SatLabelEntry[], voices: VoiceList | null, now = Date.now()): readonly KnownSignal[] | null {
  const plan = orbLabelPlan(sats, f.orb);
  const withSats = !f.base || !plan.entries.length ? f.base : withSatLabels(f.base as KnownSignal[], satLabelSignals(plan.entries));
  const marks = [...f.skim, ...(f.voiceOn ? voiceMarks(f.voiceNow.current ?? voices, now) : [])].sort((a, b) => a.hz - b.hz);
  return withIsmChannels(withSkimLabels(withSats, marks), f.ism);
}

export function useKnownLabels(f: KnownLabelFeed | null | undefined): readonly KnownSignal[] | null {
  const sats = useLive(f?.base ? f.sats : null, NO_SATS);
  const voices = useLive(f?.voiceOn ? f.voices : null, null);
  return useMemo(() => (f ? mergeKnownLabels(f, sats, voices) : null), [f, sats, voices]);
}
