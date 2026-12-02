/**
 * LicencesSheet — About → LICENCE → "Open-source licences": every library, font and map source this app ships, each
 * with its licence in full (licence audit 12-02 — BSD, MIT, Apache and the OFL ask for their text to travel with the
 * binary; the About screen's CREDITS only named them).
 *  ★ The list is scripts/gen-licences.mjs's output (src/utils/licences.generated.ts), the same list the web page and the
 *    server packages carry. Add a component THERE, never here.
 *  ★★ LAZY: ~280 KB of text, read only when this sheet opens — required inside the component, so the receiver never
 *     evaluates it (project rule: nothing heavy up front).
 *  ★ This platform's entries only: the iPhone/iPad/Mac/Apple TV app (with the Watch app inside it) or the Android app.
 */
import React from 'react';
import { FlatList, Modal, Platform, StyleSheet, Text, TouchableOpacity, View } from 'react-native';
import { SafeAreaView } from 'react-native-safe-area-context';
import type { LicenceItem } from '../utils/licences.generated';
import {
  usePopupStyles, usePopupTheme, onMetal, engraveText, PopupKey, PopupPlate, PopupWindow, type PopupTokens,
} from './PopupShell';

export interface LicencesSheetProps {
  visible: boolean;
  onClose: () => void;
}

export default function LicencesSheet(props: LicencesSheetProps) {
  if (!props.visible) return null;
  return <LicencesBody {...props} />;
}

function LicencesBody({ onClose }: LicencesSheetProps) {
  const styles = usePopupStyles(makeStyles);
  const pt = usePopupTheme();
  const data = React.useMemo(() => {
    // eslint-disable-next-line @typescript-eslint/no-require-imports
    const m = require('../utils/licences.generated') as typeof import('../utils/licences.generated');
    const mine = Platform.OS === 'android' ? 'android' : 'apple';
    return { items: m.LICENCES.filter((l) => l.on.includes(mine)), texts: m.LICENCE_TEXTS };
  }, []);
  const [open, setOpen] = React.useState<string | null>(null);

  const renderItem = React.useCallback(({ item }: { item: LicenceItem }) => {
    const shown = open === item.n;
    return (
      <View style={styles.item}>
        <TouchableOpacity onPress={() => setOpen(shown ? null : item.n)} activeOpacity={0.7}
                          accessibilityRole="button" accessibilityState={{ expanded: shown }}
                          accessibilityHint={shown ? 'Hides the licence text' : 'Shows the licence text'}>
          <Text style={styles.name}>{item.n}{item.v ? `  ${item.v}` : ''}</Text>
          <Text style={styles.lic}>{item.l}</Text>
          {!!item.c && <Text style={styles.copy}>{item.c}</Text>}
          <Text style={styles.toggle}>{shown ? 'Hide licence ▴' : 'Read licence ▾'}</Text>
        </TouchableOpacity>
        {shown && (
          <View style={styles.textBox}>
            {!!item.note && <Text style={styles.note}>{item.note}</Text>}
            {item.t.map((i) => <Text key={i} style={styles.text} selectable>{data.texts[i]}</Text>)}
          </View>
        )}
      </View>
    );
  }, [open, styles, data.texts]);

  return (
    <Modal visible animationType="slide" supportedOrientations={['portrait', 'landscape']} onRequestClose={onClose}>
      <SafeAreaView style={styles.root} edges={['top']}>
        <PopupPlate radius={0} />
        <View style={styles.bar}>
          {pt.metal ? (
            <PopupKey label="← ABOUT" onPress={onClose} hitSlop={12} height={30} fontSize={12} style={{ minWidth: 80 }} />
          ) : (
            <TouchableOpacity onPress={onClose} hitSlop={12} activeOpacity={0.7}>
              <Text style={styles.back}>← ABOUT</Text>
            </TouchableOpacity>
          )}
          <Text style={styles.title}>Open-source licences</Text>
          <View style={{ width: 66 }} />
        </View>
        <PopupWindow style={styles.scroll} metalStyle={styles.scrollWin}>
          <FlatList
            style={styles.scroll}
            contentContainerStyle={styles.content}   /* ★ scroll lane: content's own 18 pt side padding (as About) */
            data={data.items}
            keyExtractor={(l) => l.n}
            renderItem={renderItem}
            extraData={open}
            initialNumToRender={20}
            ListHeaderComponent={
              <Text style={styles.intro}>
                VibeSDR is free software under the GNU GPL v3, and it is built with the open-source software, fonts and
                map data below. Each is used under its own licence, reproduced here in full: tap one to read it.
              </Text>
            }
            ListFooterComponent={<View style={{ height: 40 }} />}
          />
        </PopupWindow>
      </SafeAreaView>
    </Modal>
  );
}

const F = 'Atkinson Hyperlegible';
const MONO = Platform.select({ ios: 'Menlo', default: 'monospace' });

/* Same skin as AboutOverlay (its makeStyles): text in the TEXT colour, the BACK key in the CONTROLS colour. */
const makeStyles = (pt: PopupTokens) => { const d = (metal: string, def: string) => (pt.metal ? metal : def); return StyleSheet.create({
  root:  onMetal(pt, { flex: 1, backgroundColor: '#000' }, { backgroundColor: pt.silver ? '#c9c6bf' : '#161719' }),
  bar:   {
    flexDirection: 'row', alignItems: 'center', justifyContent: 'space-between',
    paddingHorizontal: 14, paddingTop: 6, paddingBottom: 8,
    ...(pt.metal ? null : { backgroundColor: '#0a0a0a', borderBottomWidth: StyleSheet.hairlineWidth, borderBottomColor: pt.ink.border }),
  },
  back:  { color: d('#ffe566', pt.gold.sel), fontFamily: F, fontSize: 16 },
  title: onMetal(pt, { color: pt.ink.text, fontFamily: F, fontSize: 15 }, { ...engraveText(pt), fontWeight: '700' }),
  scrollWin: { marginHorizontal: 8, marginBottom: 8 },
  scroll:  { flex: 1 },
  content: { paddingHorizontal: 18, paddingTop: 16 },
  intro: { color: d('rgba(255,255,255,0.85)', pt.ink.textSoft), fontFamily: F, fontSize: 13, lineHeight: 19, marginBottom: 14 },
  item:  {
    paddingVertical: 10,
    borderTopWidth: StyleSheet.hairlineWidth, borderTopColor: d('rgba(255,255,255,0.12)', pt.ink.divider),
  },
  name:  { color: d('#fff', pt.ink.text), fontFamily: F, fontSize: 13, fontWeight: 'bold' },
  lic:   { color: pt.metal ? pt.readout : pt.gold.readout, fontFamily: F, fontSize: 12, marginTop: 2 },
  copy:  { color: d('rgba(255,255,255,0.70)', pt.ink.textDim), fontFamily: F, fontSize: 12, lineHeight: 17, marginTop: 2 },
  toggle: { color: '#6ec8ff', fontFamily: F, fontSize: 12, marginTop: 4 },
  textBox: { marginTop: 8 },
  note:  { color: d('rgba(255,255,255,0.85)', pt.ink.textSoft), fontFamily: F, fontSize: 12, lineHeight: 17, marginBottom: 8 },
  text:  { color: d('rgba(255,255,255,0.80)', pt.ink.textSoft), fontFamily: MONO, fontSize: 10.5, lineHeight: 14, marginBottom: 12 },
}); };
