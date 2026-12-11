import React, { useEffect, useState } from 'react';
import { AppState, StyleSheet, Text, View } from 'react-native';
import HealthPill, { type Health } from './HealthPill';

/**
 * TefServerBox — ★★ 12-10 the web TEF page's SERVER box (#srvHealth + #rxTimeLeft) on the app's TEF screen: the
 * server's health pill (the waterfall screen's own HealthPill) and, on a time-limited receiver, the time left — in the
 * receiver screen's words (SDRScreen SessionClock): a SOFT limit is a guarantee, never a red countdown.
 * Drawn only when there is something to say (no health yet and no limit = nothing).
 */
export default function TefServerBox({ health, endsAt, limitSoft, keyColor, font }: {
  health: Health | null; endsAt: number | null; limitSoft: boolean; keyColor: string; font?: string;
}) {
  const [left, setLeft] = useState(() => (endsAt ? Math.max(0, endsAt - Date.now()) : 0));
  useEffect(() => {
    if (!endsAt) return;
    const read = () => setLeft(Math.max(0, endsAt - Date.now()));
    read();
    const t = setInterval(() => { if (AppState.currentState === 'active') read(); }, 1000);
    return () => clearInterval(t);
  }, [endsAt]);
  if (!health && !endsAt) return null;
  const stage = !endsAt || limitSoft ? 0 : left < 120_000 ? 2 : left < 300_000 ? 1 : 0;
  const c = stage === 2 ? '#ff6b6b' : stage === 1 ? '#ffe14d' : '#ffb833';
  return (
    <View style={s.box} accessibilityLabel="Server">
      <Text style={[s.key, { color: keyColor, fontFamily: font }]}>SERVER</Text>
      <View style={s.row}>
        {!!health && <HealthPill health={health} />}
        {!!endsAt && (
          <View style={s.clock}>
            <Text style={[s.cap, { color: c, fontFamily: font }]}>
              {limitSoft ? (left <= 0 ? 'GUARANTEED TIME OVER' : 'GUARANTEED TIME ENDS IN') : 'YOUR TURN ENDS IN'}
            </Text>
            <Text style={[s.num, { color: c, fontFamily: font }]}>
              {limitSoft && left <= 0 ? 'yours until someone else wants it'
                : `${Math.floor(left / 60000)}:${String(Math.floor((left % 60000) / 1000)).padStart(2, '0')}`}
            </Text>
          </View>
        )}
      </View>
    </View>
  );
}
const s = StyleSheet.create({
  box: { gap: 6 },
  key: { fontSize: 11, fontWeight: 'bold', letterSpacing: 1 },
  row: { flexDirection: 'row', flexWrap: 'wrap', alignItems: 'center', gap: 12 },
  clock: { gap: 1 },
  cap: { fontSize: 9, fontWeight: 'bold', letterSpacing: 1 },
  num: { fontSize: 16, fontWeight: 'bold', fontVariant: ['tabular-nums'] },
});
