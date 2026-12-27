/** ★★ The widget cards' icons (Stuart 12-22: "SNR History … a little line graph … dB somewhere in that icon").
 *  24×24, round caps — the same drawing as the approved sheet (widget-icons-draft.png). */
import React from 'react';
import Svg, { Circle, Path, Rect, Text as SvgText } from 'react-native-svg';
import type { WidgetId } from './widgetPrefs';

/** ★ 12-22 the CLOCK card's "time local to you" mark — a head and shoulders (Stuart). */
export function PersonIcon({ colour, size = 13 }: { colour: string; size?: number }) {
  return (
    <Svg width={size} height={size} viewBox="0 0 24 24">
      <Circle cx={12} cy={8} r={4} fill="none" stroke={colour} strokeWidth={2} />
      <Path d="M4 21c0-4.4 3.6-7.5 8-7.5s8 3.1 8 7.5" fill="none" stroke={colour} strokeWidth={2} strokeLinecap="round" />
    </Svg>
  );
}

export default function WidgetIcon({ id, colour, size = 18 }: { id: WidgetId; colour: string; size?: number }) {
  const s = { stroke: colour, strokeWidth: 1.9, strokeLinecap: 'round' as const, strokeLinejoin: 'round' as const, fill: 'none' };
  return (
    <Svg width={size} height={size} viewBox="0 0 24 24">
      {id === 'rec' && (<>
        <Circle cx={12} cy={12} r={8.5} {...s} />
        <Circle cx={12} cy={12} r={4.2} fill={colour} />
      </>)}
      {id === 'snr' && (<>
        <Path d="M3 3.5V20h18" {...s} />
        <Path d="M5.5 17l3-3.5 2.5 2 3-4.5 2.5 2.5 3.5-3.5" {...s} />
        <SvgText x={21.6} y={8.2} textAnchor="end" fontSize={8} fontWeight="700" fill={colour}>dB</SvgText>
      </>)}
      {id === 'sql' && (<>
        <Path d="M2.5 11h19" {...s} strokeDasharray="2 2.4" opacity={0.6} />
        <Path d="M2.5 16.5h3.5l.9-1.6.9 1.6h2.4L12.5 4.5l2.3 12h6.7" {...s} />
      </>)}
      {id === 'noise' && (<>
        <Path d="M2.5 12l1.5-5 1.6 10 1.6-8 1.6 6" {...s} />
        <Path d="M11.5 12c1.5-5 3.5-5 5 0s3.3 5 5 0" {...s} />
      </>)}
      {id === 'spec' && (<>
        <Path d="M4.5 20v-5M8.5 20V8M12.5 20v-9M16.5 20V5M20 20v-7" {...s} />
        <Path d="M3 20.5h18.5" {...s} opacity={0.5} />
      </>)}
      {id === 'wf' && (<>
        <Path d="M5 8V5.5M8 8V3.5M11 8V5M14 8V3M17 8V6M20 8V4.5" {...s} />
        <Path d="M3.5 12h17" {...s} opacity={0.85} />
        <Path d="M3.5 15.5h17" {...s} opacity={0.55} />
        <Path d="M3.5 19h17" {...s} opacity={0.3} />
      </>)}
      {id === 'now' && (<>
        <Path d="M9 17.5V6.5l8-2v11" {...s} />
        <Circle cx={7} cy={17.5} r={2.2} {...s} />
        <Circle cx={15} cy={15.5} r={2.2} {...s} />
        <Path d="M20 4.5a5 5 0 010 6" {...s} opacity={0.6} />
      </>)}
      {id === 'bm' && (<>
        <Path d="M7 3.5h10v17l-5-4-5 4z" {...s} />
        <Path d="M10 8.5h4" {...s} opacity={0.6} />
      </>)}
      {id === 'eq' && (<>
        <Path d="M6 4v16M12 4v16M18 4v16" {...s} opacity={0.45} />
        <Path d="M4 14h4M10 8h4M16 12h4" {...s} />
      </>)}
      {id === 'peak' && (<>
        <Path d="M5 20v-6M9.5 20v-10M14 20v-7M18.5 20v-4" {...s} />
        <Path d="M7.5 5h4" {...s} />
        <Path d="M3 20.5h18" {...s} opacity={0.5} />
      </>)}
      {id === 'vol' && (<>
        <Path d="M4 9.5h3.5L12 5.5v13l-4.5-4H4z" {...s} />
        <Path d="M15.5 9a4.5 4.5 0 010 6M18 6.5a8 8 0 010 11" {...s} />
      </>)}
      {id === 'gallery' && (<>
        <Rect x={3} y={5} width={15} height={12} rx={1.8} {...s} />
        <Path d="M3.5 15l4-4.5 3.5 3.5 2.5-2.5 4 3.5" {...s} />
        <Circle cx={13.5} cy={8.6} r={1.3} {...s} />
        <Path d="M21 8.5V19a1.5 1.5 0 01-1.5 1.5H7" {...s} />
      </>)}
      {id === 'clock' && (<>
        <Circle cx={12} cy={12} r={8.5} {...s} />
        <Path d="M12 7.2V12l3.2 2" {...s} />
      </>)}
    </Svg>
  );
}
