import React from 'react';
import { Modal, Pressable, ScrollView, Text, TouchableOpacity, View, StyleSheet, useWindowDimensions } from 'react-native';
import type { ThemeTokens } from '../contexts/ThemeContext';
import { scrollLane } from '../constants/popupTokens';
import { NavCtx, NavRow, NavSlot, usePanelNav } from './PanelNav';
import { FINE_SENS, FINE_SENS_LABEL, type FineSens } from '../utils/fineBySpeed';
import { TEF_SWATCHES, lookRows, lookLabel, TEF_LOOK_DEFAULT, type TefLook, type TefBarMode } from '../utils/tefLook';

/**
 * TefLookSheet — ★★ 12-10 THE TEF / FM-DX SCREEN'S MENU (Stuart: "the freed button becomes a MENU that opens the screen
 * customisation"). The web's DISPLAY rows for the TEF (VIEW_KEYS tefDialColor … tefBarMode): the dial, station, DX and
 * bar colours, how the bars are coloured, and the Advanced RDS colours. THE LISTENER'S CHOICE (feedback_tef_view_is_users_choice),
 * saved on this device (tefLook.ts) — never the server's.
 * ★ AGENTS.md: only rows that change something on THIS screen — no bar rows without a band snapshot, no DX row without
 *   a DX Log (an FM-DX server has neither).
 * ★★ 12-11 + SLOW DRUM = FINE (fine-by-speed's sensitivity, the same device setting as the SDR screen's CONTROL
 *   CUSTOMISATION row) — this screen has no other menu to hold it. Only while the drum tunes (`onDrumFine` absent under
 *   KEYS, or where no step on the band has a fine step the receiver can tune).
 * ★★ 12-12 THE SCREEN'S HEADER ROW WENT (Stuart: "the Keys/Drums and the ? can move to the cog"): DRUMS / KEYS heads the
 *   menu (with SLOW DRUM = FINE under it — both say how you tune) and ? REPLAY THE TOUR ends it. VFO NEEDLE COLOUR (the
 *   web's NEEDLE COLOUR, vfoColor) leads the colours, above DIAL COLOUR as on the web.
 * ★ Pad / keyboard: every key is a NavSlot in a NavRow (usePanelNav) — up / down between rows, left / right along one;
 *   Back closes the sheet (the screen's useOverlay 'look').
 */
interface Props {
  visible: boolean;
  onClose: () => void;
  look: TefLook;
  onLook: (l: TefLook) => void;
  /** a band snapshot exists here (bars + the bar mode) */
  bars: boolean;
  /** the DX Log tags catches here */
  dx: boolean;
  theme: ThemeTokens;
  /** the colour a row shows when unset ('#rrggbb') — so the "Default" chip says what default is */
  defaults: Partial<Record<keyof TefLook, string>>;
  /** ★★ 12-11 SLOW DRUM = FINE — absent = no row (keys instead of the drum, or no fine step here) */
  drumFine?: FineSens;
  onDrumFine?: (v: FineSens) => void;
  /** ★★ 12-12 drums ↔ keys (was the header's DRUMS / KEYS button): true = tap keys */
  vfoKeys: boolean;
  onToggleKeys: () => void;
  /** ★★ 12-12 replay the screen's tour (was the header's ?) — the screen closes this sheet first */
  onTour: () => void;
}

const MODES: Array<{ k: TefBarMode; label: string }> = [
  { k: '', label: 'ONE COLOUR' }, { k: 'pal', label: 'WATERFALL PALETTE' }, { k: 'snr', label: 'BY SNR' },
];

export default function TefLookSheet({ visible, onClose, look, onLook, bars, dx, theme: t, defaults, drumFine, onDrumFine,
                                      vfoKeys, onToggleKeys, onTour }: Props) {
  const { height } = useWindowDimensions();
  const rows = lookRows({ bars, dx, rds: true });
  const set = (patch: Partial<TefLook>) => onLook({ ...look, ...patch });
  const { navCtx, scrollProps } = usePanelNav(visible, { onTimeout: onClose });
  const seg = (on: boolean) => [s.mode, { borderColor: on ? t.btnActiveBdr : t.btnBorder, backgroundColor: on ? t.btnActiveBg : t.btnBg }];
  const segTxt = (on: boolean) => [s.modeTxt, { color: on ? t.btnActiveText : t.unitColor }];
  return (
    <Modal visible={visible} transparent animationType="fade" onRequestClose={onClose} supportedOrientations={['portrait', 'landscape']}>
      <Pressable style={s.backdrop} onPress={onClose}>
        <Pressable style={[s.sheet, { borderColor: t.barBorder, maxHeight: height * 0.86 }]} onPress={() => {}}>
          <Text style={[s.title, { color: t.freqColor }]}>MENU</Text>
          <Text style={[s.note, { color: t.unitColor }]}>How you tune and your own colours for this screen, kept on this device.</Text>
          <NavCtx.Provider value={navCtx}>
          <ScrollView {...scrollProps} contentContainerStyle={[{ gap: 12, paddingBottom: 6 }, scrollLane]}>
            {/* ★★ 12-12 DRUMS / KEYS — the header's button, now here: the same two keys the waterfall screen keeps */}
            <View>
              <Text style={[s.label, { color: t.sectionColor }]}>TUNE WITH</Text>
              <NavRow><View style={s.row}>
                {([false, true] as const).map((k) => (
                  <NavSlot key={k ? 'keys' : 'drums'} onPress={() => { if (vfoKeys !== k) onToggleKeys(); }} radius={6}>
                    <TouchableOpacity accessibilityRole="button" accessibilityLabel={k ? 'Switch to keys' : 'Switch to drums'}
                      accessibilityState={{ selected: vfoKeys === k }} onPress={() => { if (vfoKeys !== k) onToggleKeys(); }}
                      style={seg(vfoKeys === k)}>
                      <Text style={segTxt(vfoKeys === k)}>{k ? 'KEYS' : 'DRUMS'}</Text>
                    </TouchableOpacity>
                  </NavSlot>
                ))}
              </View></NavRow>
            </View>
            {!!onDrumFine && (
              <View>
                <Text style={[s.label, { color: t.sectionColor }]}>SLOW DRUM = FINE</Text>
                <NavRow><View style={s.row}>
                  {FINE_SENS.map((v) => {
                    const on = (drumFine ?? 'medium') === v;
                    return (
                      <NavSlot key={v} onPress={() => onDrumFine(v)} radius={6}>
                        <TouchableOpacity accessibilityRole="button" accessibilityLabel={`Slow drum = fine: ${FINE_SENS_LABEL[v]}`}
                          accessibilityState={{ selected: on }} onPress={() => onDrumFine(v)} style={seg(on)}>
                          <Text style={segTxt(on)}>{FINE_SENS_LABEL[v]}</Text>
                        </TouchableOpacity>
                      </NavSlot>
                    );
                  })}
                </View></NavRow>
                <Text style={[s.note, { color: t.unitColor, marginTop: 6 }]}>Keep your finger on the tuning drum and move it very slowly: each click tunes a tenth of the step, rounded to what the receiver can tune (10 kHz on a 100 kHz FM step, 1 kHz on MW and SW). A normal drag tunes by the step. HIGH counts more of your movement as slow; OFF never steps fine. The same setting as on the waterfall screen.</Text>
              </View>
            )}
            {rows.map((r) => {
              const cur = look[r];
              return (
                <View key={r}>
                  <Text style={[s.label, { color: t.sectionColor }]}>{lookLabel(r, dx)}</Text>
                  <NavRow><View style={s.row}>
                    <NavSlot onPress={() => set({ [r]: null } as Partial<TefLook>)} radius={15}>
                      <TouchableOpacity accessibilityRole="button" accessibilityLabel={`${lookLabel(r, dx)}: default`}
                        accessibilityState={{ selected: cur == null }} onPress={() => set({ [r]: null } as Partial<TefLook>)}
                        style={[s.def, { borderColor: cur == null ? '#ffffff' : 'rgba(255,255,255,0.25)' }]}>
                        {!!defaults[r] && <View style={[s.defDot, { backgroundColor: defaults[r] }]} />}
                        <Text style={[s.defTxt, { color: t.unitColor }]}>DEFAULT</Text>
                      </TouchableOpacity>
                    </NavSlot>
                    {TEF_SWATCHES.map((sw) => {
                      const on = cur === sw.hex;
                      return (
                        <NavSlot key={sw.hex} onPress={() => set({ [r]: sw.hex } as Partial<TefLook>)} radius={15}>
                          <TouchableOpacity accessibilityRole="button" accessibilityLabel={`${lookLabel(r, dx)}: ${sw.name}`}
                            accessibilityState={{ selected: on }} onPress={() => set({ [r]: sw.hex } as Partial<TefLook>)}
                            style={[s.sw, { backgroundColor: sw.hex }, on && s.swOn]} />
                        </NavSlot>
                      );
                    })}
                  </View></NavRow>
                  {r === 'bar' && (
                    <NavRow><View style={[s.row, { marginTop: 6 }]}>
                      {MODES.map((m) => {
                        const on = look.barMode === m.k;
                        return (
                          <NavSlot key={m.k || 'one'} onPress={() => set({ barMode: m.k })} radius={6}>
                            <TouchableOpacity accessibilityRole="button" accessibilityState={{ selected: on }}
                              onPress={() => set({ barMode: m.k })} style={seg(on)}>
                              <Text style={segTxt(on)}>{m.label}</Text>
                            </TouchableOpacity>
                          </NavSlot>
                        );
                      })}
                    </View></NavRow>
                  )}
                </View>
              );
            })}
            <NavRow><NavSlot onPress={() => onLook({ ...TEF_LOOK_DEFAULT, dxShow: look.dxShow })}>
              <TouchableOpacity accessibilityRole="button" onPress={() => onLook({ ...TEF_LOOK_DEFAULT, dxShow: look.dxShow })}
                style={[s.reset, { borderColor: t.btnBorder }]}>
                <Text style={[s.resetTxt, { color: t.unitColor }]}>ALL COLOURS TO DEFAULT</Text>
              </TouchableOpacity>
            </NavSlot></NavRow>
            {/* ★★ 12-12 the header's ? — the tour, now here (the screen closes this sheet, then starts it) */}
            <NavRow><NavSlot onPress={onTour}>
              <TouchableOpacity accessibilityRole="button" accessibilityLabel="Replay the tour" onPress={onTour}
                style={[s.reset, { borderColor: t.btnBorder }]}>
                <Text style={[s.resetTxt, { color: t.unitColor }]}>? REPLAY THE TOUR</Text>
              </TouchableOpacity>
            </NavSlot></NavRow>
          </ScrollView>
          <NavRow><NavSlot onPress={onClose}>
            <TouchableOpacity style={[s.close, { borderColor: t.btnBorder }]} onPress={onClose} accessibilityRole="button">
              <Text style={[s.closeTxt, { color: t.freqColor }]}>CLOSE</Text>
            </TouchableOpacity>
          </NavSlot></NavRow>
          </NavCtx.Provider>
        </Pressable>
      </Pressable>
    </Modal>
  );
}

const s = StyleSheet.create({
  backdrop: { flex: 1, backgroundColor: 'rgba(0,0,0,0.55)', justifyContent: 'flex-end', alignItems: 'center' },
  sheet: { width: '100%', maxWidth: 620, backgroundColor: '#101018', borderTopLeftRadius: 18, borderTopRightRadius: 18, borderWidth: 1, padding: 18, paddingBottom: 30, gap: 8 },
  title: { fontSize: 15, fontWeight: 'bold', letterSpacing: 1.5 },
  note: { fontSize: 12, marginBottom: 4 },
  label: { fontSize: 11, fontWeight: 'bold', letterSpacing: 1, marginBottom: 6 },
  row: { flexDirection: 'row', flexWrap: 'wrap', alignItems: 'center', gap: 6 },
  sw: { width: 30, height: 30, borderRadius: 15, borderWidth: 1, borderColor: 'rgba(255,255,255,0.25)' },
  swOn: { borderWidth: 3, borderColor: '#ffffff' },
  def: { height: 30, borderRadius: 15, borderWidth: 1, paddingHorizontal: 10, flexDirection: 'row', alignItems: 'center', gap: 6 },
  defDot: { width: 12, height: 12, borderRadius: 6 },
  defTxt: { fontSize: 10, fontWeight: 'bold', letterSpacing: 0.8 },
  mode: { paddingVertical: 7, paddingHorizontal: 10, borderRadius: 6, borderWidth: 1 },
  modeTxt: { fontSize: 11, fontWeight: 'bold', letterSpacing: 0.6 },
  reset: { marginTop: 4, alignItems: 'center', paddingVertical: 10, borderRadius: 8, borderWidth: 1 },
  resetTxt: { fontSize: 12, fontWeight: 'bold', letterSpacing: 1 },
  close: { marginTop: 8, alignItems: 'center', paddingVertical: 12, borderRadius: 8, borderWidth: 1 },
  closeTxt: { fontSize: 14, fontWeight: 'bold', letterSpacing: 1 },
});
