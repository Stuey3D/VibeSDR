/**
 * ⚡ STORMS — sferics about, decided by the SERVER (rate per minute, seconds since the last; 0 = none).
 * ★★★ 12-17 UNDER THE RECEIVER'S NAME, as the web client has it (#rxLightning — Stuart: "the badge used to sit on the
 *  waterfall under the server name … there is no room in that status row anymore"). It answers the same question as the
 *  name block — "what am I looking at": those lines across the waterfall are lightning, not a fault.
 * ★★ It watches its own holder (utils/liveValue): its spoken rate and seconds-ago change every couple of seconds while
 *  storms are about, and as a prop each change re-rendered the whole SDR screen. Same text, same label as before.
 */
import React from 'react';
import { StyleSheet, Text } from 'react-native';
import { useLive, type LiveValue } from '../utils/liveValue';

export type StormInfo = { rate: number; ago: number } | null;

export default function StormBadge({ live, fontFamily }: { live: LiveValue<StormInfo> | null | undefined; fontFamily?: string }) {
  const storms = useLive(live, null);
  if (!storms) return null;
  return (
    <Text style={[styles.badge, fontFamily ? { fontFamily } : null]} numberOfLines={1}
          accessibilityLabel={`Lightning nearby — the broadband lines across the spectrum are sferics, not a fault (about ${Math.round(storms.rate)} a minute`
            + (storms.ago >= 0 && storms.ago < 90 ? `, last ${Math.round(storms.ago)} seconds ago)` : ')')}>
      ⚡ STORMS
    </Text>
  );
}

const styles = StyleSheet.create({
  // the web's #rxLightning: light blue, small, spaced, 2 px under the place line; the name block's own drop shadow
  badge: {
    fontSize: 11, color: '#9fd0ff', letterSpacing: 1.1, marginTop: 2,
    textShadowColor: 'rgba(0,0,0,0.55)', textShadowOffset: { width: 1, height: 1 }, textShadowRadius: 0,
  },
});
