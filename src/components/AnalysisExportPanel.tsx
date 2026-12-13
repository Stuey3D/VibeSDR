/**
 * ★★ V12 EXPORT FOR ANALYSIS — the app's panel (hooks/useAnalysisExport): the advice and RECORD AS IT IS where the server
 * cannot send a clean copy, the minute's countdown with Cancel, then what was made. A card at the foot of the screen, over
 * the waterfall — the radio keeps playing underneath.
 */
import React, { useEffect, useState } from 'react';
import { StyleSheet, Text, TouchableOpacity, View } from 'react-native';
import { useTheme } from '../contexts/ThemeContext';
import type { ExportPhase } from '../hooks/useAnalysisExport';

export const EXPORT_ADVICE = 'This server cannot send a clean copy — turn NR, NB and AN off first for the best result.';

function Countdown({ endsAt, clean }: { endsAt: number; clean: boolean }) {
  const [now, setNow] = useState(Date.now());
  useEffect(() => { const i = setInterval(() => setNow(Date.now()), 500); return () => clearInterval(i); }, []);
  const left = Math.max(0, Math.ceil((endsAt - now) / 1000));
  return <>{`Recording ${clean ? '1 minute of unprocessed audio' : '1 minute as heard'}… ${Math.floor(left / 60)}:${String(left % 60).padStart(2, '0')} left`}</>;
}

export default function AnalysisExportPanel({ phase, onCancel, onRecordAsIs, onClose, bottom = 24 }: {
  phase: ExportPhase; onCancel: () => void; onRecordAsIs: () => void; onClose: () => void; bottom?: number;
}) {
  const { theme: t } = useTheme();
  if (phase.k === 'idle') return null;
  const key = (label: string, onPress: () => void, a11y: string) => (
    <TouchableOpacity key={label} onPress={onPress} activeOpacity={0.8} accessibilityRole="button" accessibilityLabel={a11y}
      style={[st.key, { borderColor: t.btnBorder }]}>
      <Text style={[st.keyText, { color: t.btnText, fontFamily: t.font }]}>{label}</Text>
    </TouchableOpacity>
  );
  let line: React.ReactNode;
  let keys: React.ReactNode[] = [];
  switch (phase.k) {
    case 'advice':
      line = EXPORT_ADVICE;
      keys = [key('RECORD AS IT IS', onRecordAsIs, 'Record a minute as it is heard'), key('CANCEL', onCancel, 'Cancel')];
      break;
    case 'asking':
      line = 'Asking the server for 1 minute of unprocessed audio…';
      keys = [key('CANCEL', onCancel, 'Cancel the export')];
      break;
    case 'recording':
      line = <Countdown endsAt={phase.endsAt} clean={phase.clean} />;
      keys = [key('CANCEL', onCancel, 'Cancel the export')];
      break;
    case 'making':
      line = 'Making the file…';
      break;
    case 'done':
      line = phase.text;
      keys = [key('CLOSE', onClose, 'Close')];
      break;
  }
  return (
    <View style={[st.card, { bottom, backgroundColor: t.pillBg, borderColor: t.btnBorder }]} accessibilityLiveRegion="polite">
      <Text style={[st.head, { color: t.sectionColor, fontFamily: t.font }]}>EXPORT FOR ANALYSIS</Text>
      <Text style={[st.line, { color: t.btnText }]}>{line}</Text>
      {keys.length > 0 && <View style={st.row}>{keys}</View>}
    </View>
  );
}

const st = StyleSheet.create({
  card: { position: 'absolute', alignSelf: 'center', width: '92%', maxWidth: 380, borderWidth: 1, borderRadius: 10, padding: 10,
          zIndex: 50, elevation: 12 },
  head: { fontSize: 11, letterSpacing: 1, textAlign: 'center', marginBottom: 6 },
  line: { fontSize: 14, lineHeight: 19, textAlign: 'center' },
  row: { flexDirection: 'row', justifyContent: 'center', gap: 8, marginTop: 10 },
  key: { flex: 1, borderWidth: 1, borderRadius: 7, paddingVertical: 9, alignItems: 'center' },
  keyText: { fontSize: 13, letterSpacing: 1 },
});
