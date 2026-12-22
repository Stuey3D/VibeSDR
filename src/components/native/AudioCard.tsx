/* ★★★ 12-22 THE AUDIO CARDS, NATIVE (Stuart: "everything native, anything I ask for in future must never use javascript
 *  unless there is no other way for it to work"). The audio spectrum and audio waterfall cards are drawn by
 *  VibeAudioCardView (ios/VibeSDR/VibePowerModule.swift): the analyser feeds them on the native side; this component
 *  only mounts the view and passes the colour, the palette (once, on a change) and the filter's top. iOS / Mac only —
 *  Android has no native card yet, so the two cards are not offered there (MenuSheet). */
import React, { useMemo } from 'react';
import { Platform, UIManager, requireNativeComponent, type StyleProp, type ViewStyle } from 'react-native';
import { DEFAULT_PALETTE, getColorLUT } from '../../assets/colormapUtils';

type Props = { kind: 'spec' | 'wf'; colour: string; topHz?: number; lut?: number[]; style?: StyleProp<ViewStyle> };
const hasView = (n: string) => {
  try { return !!(UIManager as unknown as { hasViewManagerConfig?: (n: string) => boolean }).hasViewManagerConfig?.(n) || !!UIManager.getViewManagerConfig?.(n); }
  catch { return false; }
};
export const AUDIO_CARD_OK = Platform.OS === 'ios' && hasView('VibeAudioCard');
const Native = AUDIO_CARD_OK ? requireNativeComponent<Props & { pointerEvents?: 'none' }>('VibeAudioCard') : null;

export default function AudioCard({ kind, colour, topHz = 0, palette, style }: { kind: 'spec' | 'wf'; colour: string; topHz?: number; palette?: string; style?: StyleProp<ViewStyle> }) {
  const lut = useMemo(() => (kind === 'wf' ? Array.from(getColorLUT(palette || DEFAULT_PALETTE)) : undefined), [kind, palette]);
  if (!Native) return null;
  return <Native kind={kind} colour={colour} topHz={topHz} lut={lut} style={style} pointerEvents="none" />;
}

/* ★★★ 12-22 THE SNR / MER HISTORY CARD, NATIVE (VibeHistoryCardView + VibeLevelHistory, VibePowerModule.swift): sampled
 *  natively while the card is on the rail; on DAB it is the multiplex MER (Stuart: "SNR history should probably be MER
 *  history on DAB"). JS only mounts it, says when it is on the rail and hands over DAB's MER when that changes. */
export const HISTORY_CARD_OK = Platform.OS === 'ios' && hasView('VibeHistoryCard');
const NativeHistory = HISTORY_CARD_OK ? requireNativeComponent<{ style?: StyleProp<ViewStyle>; pointerEvents?: 'none' }>('VibeHistoryCard') : null;
export function HistoryCard({ style }: { style?: StyleProp<ViewStyle> }) {
  return NativeHistory ? <NativeHistory style={style} pointerEvents="none" /> : null;
}
