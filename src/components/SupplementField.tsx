/**
 * SupplementField — the frequency window's SUPPLEMENTAL LINE (constants/deckSupplement): the airband tag's own text,
 * unchanged on every Display — pm.chanTag's letter-spacing and weight, the unit's grey, the tag's size and font —
 * now also carrying the satellite Doppler and the AM-sync lock. A FIXED width per kind (SUPP_CHARS), right-aligned in
 * the label column as the tag always was, so a changing figure never moves the digits.
 */

import React from 'react';
import { Text } from 'react-native';
import { SUPP_CHARS, type Supplement } from '../constants/deckSupplement';

/** The line's width (pt) at text size `h` — the airband tag's old rule (0.62 em a character), per kind. */
export function supplementWidth(sup: Supplement | null, h: number): number {
  return sup ? Math.ceil(h * 0.62 * SUPP_CHARS[sup.kind]) : 0;
}

export const SupplementField = React.memo(function SupplementField({ sup, h, color, font }: {
  sup: Supplement | null; h: number; color: string; font?: string;
}) {
  if (!sup) return null;
  return (
    <Text numberOfLines={1} allowFontScaling={false} minimumFontScale={0.6} adjustsFontSizeToFit
          accessibilityLabel={sup.label}
          style={{ maxWidth: supplementWidth(sup, h), textAlign: 'right', color, fontFamily: font, fontSize: h,
                   letterSpacing: 0.5, fontWeight: '700', includeFontPadding: false, opacity: sup.dim ? 0.5 : 1 }}>
      {sup.text}
    </Text>
  );
});
