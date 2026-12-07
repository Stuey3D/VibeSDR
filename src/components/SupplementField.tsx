/**
 * SupplementField — the frequency window's SUPPLEMENTAL LINE (constants/deckSupplement): the airband tag's own text,
 * unchanged on every Display — pm.chanTag's letter-spacing and weight, the unit's grey, the tag's size and font —
 * now also carrying the satellite Doppler and the AM-sync lock. A FIXED width per kind (SUPP_CHARS), right-aligned in
 * the label column as the tag always was, so a changing figure never moves the digits.
 */

import React from 'react';
import { Text, View } from 'react-native';
import Svg, { Path, Rect } from 'react-native-svg';
import { SUPP_CHARS, type Supplement } from '../constants/deckSupplement';

/** ★★ b103 the Doppler line's SATELLITE (Stuart 12-07: "a satellite logo with ^4KHz"): a body and two solar panels, drawn in
 *  the line's own colour so it sits on every Display (a colour emoji would not). One em wide, counted as 2 of the 11. */
function SatGlyph({ h, color }: { h: number; color: string }) {
  const s = Math.round(h * 1.05);
  return (
    <Svg width={s} height={s} viewBox="0 0 24 24" style={{ marginRight: Math.max(1, Math.round(h * 0.15)) }}>
      <Rect x="9" y="9" width="6" height="6" rx="1" fill={color} transform="rotate(45 12 12)" />
      <Path d="M3 7 L7 3 L10 6 L6 10 Z M14 18 L18 14 L21 17 L17 21 Z" fill={color} opacity={0.85} />
      <Path d="M8 8 L10 10 M14 14 L16 16" stroke={color} strokeWidth={1.6} />
    </Svg>
  );
}

/** The line's width (pt) at text size `h` — the airband tag's old rule (0.62 em a character), per kind. */
export function supplementWidth(sup: Supplement | null, h: number): number {
  return sup ? Math.ceil(h * 0.62 * SUPP_CHARS[sup.kind]) : 0;
}

export const SupplementField = React.memo(function SupplementField({ sup, h, color, font }: {
  sup: Supplement | null; h: number; color: string; font?: string;
}) {
  if (!sup) return null;
  const text = (
    <Text numberOfLines={1} allowFontScaling={false} minimumFontScale={0.6} adjustsFontSizeToFit
          accessibilityLabel={sup.label}
          style={{ maxWidth: supplementWidth(sup, h) - (sup.kind === 'sat' ? Math.ceil(h * 1.24) : 0), textAlign: 'right', color, fontFamily: font, fontSize: h,
                   letterSpacing: 0.5, fontWeight: '700', includeFontPadding: false, opacity: sup.dim ? 0.5 : 1 }}>
      {sup.text}
    </Text>
  );
  if (sup.kind !== 'sat') return text;
  return (
    <View style={{ flexDirection: 'row', alignItems: 'center', justifyContent: 'flex-end', maxWidth: supplementWidth(sup, h) }}
          accessible accessibilityLabel={sup.label}>
      <SatGlyph h={h} color={color} />
      {text}
    </View>
  );
});
