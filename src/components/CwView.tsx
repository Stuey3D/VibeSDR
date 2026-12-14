/**
 * CwView — the V12 CW decoder's body inside the decoder box (DecoderPanel): the web client's CW panel (main.ts renderCw).
 * ★ V12 PSK31/63 uses it too (`psk`): the web draws both in one list box — PSK shows its mode where CW shows its speed.
 *
 *   ONE SIGNAL: the primary signal's text (as RTTY's) · the signals list · SPOTS
 *   SKIMMER:    the signals list across the segment · SPOTS
 *
 * Each row: frequency · call · wpm · SNR · confidence · age, and its recent text under it in its confidence's colour (the
 * health pill's: red poor, orange low, amber medium, green high — cwList CW_Q_COLOURS). Lowest frequency first, always.
 * Tap a row or a spot = tune to it in CW. A keyboard / pad reaches every row (DecoderPanel's list zone; `focusIdx`).
 *
 * ★★★ THE VIEW NEVER LEAVES THE ROW YOU ARE READING (useSpotsPin): whatever is at the top of the view stays put while
 *    signals arrive above it — even at the very top (Stuart, 2026-10-31).
 * ★ The decoder font throughout (DECODER_FONT) — never the display font (memory: display font on the main controls + VTS
 *   only).
 */
import React, { useEffect, useMemo, useRef } from 'react';
import { Modal, ScrollView, StyleSheet, Text, TouchableOpacity, View, type StyleProp, type ViewStyle } from 'react-native';
import { DECODER_FONT, useDecoderStyles, useDecoderTokens, type DecoderTokens } from './DecoderShell';
import { scrollLane } from '../constants/popupTokens';
import { fmtSpotTime } from '../utils/spotTime';   // ★ HH:MM:SS UTC (one helper for every spot list)
import { plainEnglish } from '../utils/cwVocab';
import { cwHasWpmRange, qrzCallUrl } from '../utils/cwFormat';
import { openWebPage } from '../utils/openWebPage';
import {
  CW_Q_COLOURS, cwAge, cwFreqText, cwSnrText, kbIdleText, kbRateText, kbSpotRateText, pskRowMode,
  rttyRateText, rttyRowText, RTTY_WAITING, sortCwSignals, type CwList, type CwSignal, type CwSpot,
} from '../services/cwList';

/** ★★ V12 (2026-10-29) A CALLSIGN OPENS ITS QRZ.COM PAGE — in the same in-app browser as the Signal ID wiki
 *  (utils/openWebPage). A nested Text with its own onPress takes the touch, so the row's own tap (tune) does not fire.
 *  Not a callsign (qrzCallUrl null: "—", a garbled call) = plain text. Used by every list with callsigns (CW, PSK,
 *  JTTY, the digital spots). Nothing is fetched from QRZ: it is a link. */
export function CallLink({ call, style, children, inline, label }: {
  call: string; style: any; children?: React.ReactNode;
  /** ★ Inside a running caption (TRANSCRIBE): no one-line clamp, the text flows with the sentence. */
  inline?: boolean;
  /** The accessibility label, when the link stands for more than its call (a spoken run). */
  label?: string;
}) {
  const url = qrzCallUrl(call);
  const lines = inline ? undefined : 1;
  if (!url) return <Text style={style} numberOfLines={lines}>{children ?? call}</Text>;
  return (
    <Text style={[style, { textDecorationLine: 'underline' }]} numberOfLines={lines} suppressHighlighting={false}
      accessibilityRole="link" accessibilityLabel={label ?? `${call} on QRZ.com`}
      onPress={(e: any) => { e?.stopPropagation?.(); openWebPage(url); }}>
      {children ?? call}
    </Text>
  );
}

/** The spots drawn (the web keeps 200 and draws 60). */
export const CW_SPOTS_SHOWN = 60;

/** Every row a keyboard / pad can land on, in the order drawn: the signals, then the spots. */
export function cwItems(list: CwList | null, spots: readonly CwSpot[]): Array<{ hz: number; id?: number }> {
  const sigs = sortCwSignals(list?.signals ?? []);
  return [...sigs.map((s) => ({ hz: s.hz, id: s.id })), ...spots.slice(0, CW_SPOTS_SHOWN).map((s) => ({ hz: s.frequency }))];
}

/** ★ The confidence marker, short enough for an SE in Display Zoom; the colour carries it as much as the word. */
export const Q_SHORT: Record<CwSignal['q'], string> = { high: 'HIGH', medium: 'MED', low: 'LOW', poor: 'POOR' };

/** ★★★ THE VIEW NEVER LEAVES THE ROW YOU ARE READING (Stuart, 2026-10-31: "when I am trying to read messages on it it keeps
 *  getting pulled away by new signals being detected … do not keep pulling the view away from me when I am reading a
 *  message"). Shared by every list-with-SPOTS view (CW, PSK, JTTY).
 *  The old pin held the SPOTS HEADING still — so a new signal at a LOWER frequency (rows are lowest first, always) was
 *  inserted above the row being read and pushed it off the screen, and at the very top nothing was held at all.
 *  Now the anchor is whatever is at the top of the view — a signal row (keyed by its id), the heading or a spot —
 *  and it stays exactly where it is on screen while rows arrive, go, or grow above it: maintainVisibleContentPosition,
 *  natively, before the frame is drawn, so nothing flickers. minIndexForVisible 0 and NO autoscrollToTopThreshold:
 *  even at the top, a new row above does not move you (scroll up to see it). The order (frequency) and the confidence
 *  colours are untouched. A keyboard / pad row is still brought into view. */
export function useSpotsPin(scrollRef: React.RefObject<ScrollView | null> | undefined, onScrollY: ((y: number) => void) | undefined,
                            focusIdx: number, owns?: (i: number) => boolean) {
  const own = useRef<ScrollView | null>(null);
  const sv = scrollRef ?? own;
  const rowY = useRef<number[]>([]);
  useEffect(() => {
    if (focusIdx < 0) return;
    // ★ beta96 half-open BIG: each panel brings into view only the rows it draws (a stale y from a row that has since
    //   moved to the other panel would scroll this one for nothing).
    if (owns && !owns(focusIdx)) return;
    const y = rowY.current[focusIdx];
    if (y == null) return;
    try { sv.current?.scrollTo({ y: Math.max(0, y - 40), animated: false }); } catch { /* detached */ }
  }, [focusIdx]);   // eslint-disable-line react-hooks/exhaustive-deps
  const scrollProps = {
    ref: sv as any,
    scrollEventThrottle: 32,
    onScroll: (e: any) => { onScrollY?.(e?.nativeEvent?.contentOffset?.y ?? 0); },
    maintainVisibleContentPosition: { minIndexForVisible: 0 },
  };
  return { scrollProps, rowY };
}


export interface CwViewProps {
  skim: boolean;
  /** ★ V12: the PSK decoder's list (its mode where CW has its speed). */
  psk?: boolean;
  list: CwList | null;
  spots: readonly CwSpot[];
  /** ONE SIGNAL's primary text (the decoder text); not drawn for the skimmer. */
  text: string;
  bodySize: StyleProp<ViewStyle>;
  /** The row the keyboard / pad is on, -1 for none. */
  focusIdx: number;
  onTune: (hz: number) => void;
  /** The panel's scroll hooks (bodyScrollY for the arrows) — merged with the pin's own. */
  scrollRef?: React.RefObject<ScrollView | null>;
  onScrollY?: (y: number) => void;
  /** ★★ V12 (2026-10-29) THE PLAIN ENGLISH KEY (DecoderPanel's header): every row's text, and ONE SIGNAL's, read
   *  through utils/cwVocab plainEnglish — codes in plain words, callsigns / names / numbers as sent. CW, RTTY, PSK. */
  plain?: boolean;
  /** ★★ V12 THE RTTY SKIMMER: each signal's whole text so far (by id, joined from the lists — cwList mergeRttyHistory).
   *  Present = the RTTY list: rows show the shift and "waiting for parameter detection" until set, and a row opens its
   *  CARD (`cardId` / `onCard`, held by the panel so the keyboard can open it too) instead of tuning. */
  rttyHistory?: Readonly<Record<number, string>>;
  cardId?: number | null;
  onCard?: (id: number | null) => void;
  /** ★★ beta96 iPhone Duo half-open BIG (decoderShellLayout LIST_DECODER_SPLIT): 'upper' = the live view (ONE SIGNAL's
   *  text, the signals, the RTTY card), 'lower' = SPOTS — each panel its own scroll. Absent = the whole list, as always. */
  part?: 'upper' | 'lower';
}

export default function CwView({ skim, psk = false, list, spots, text, bodySize, focusIdx, onTune, scrollRef, onScrollY,
                                 plain = false, rttyHistory, cardId = null, onCard, part }: CwViewProps) {
  const rtty = !!rttyHistory;
  const tk = useDecoderTokens();
  const cs = useDecoderStyles(makeCs);
  const sigs = useMemo(() => sortCwSignals(list?.signals ?? []), [list]);
  const shownSpots = spots.slice(0, CW_SPOTS_SHOWN);
  const now = Date.now();
  const showSigs = part !== 'lower', showSpots = part !== 'upper';
  const { scrollProps, rowY } = useSpotsPin(scrollRef, onScrollY, focusIdx,
    part ? (i: number) => (i < sigs.length) === (part === 'upper') : undefined);

  const ring = (i: number) => (i === focusIdx ? { borderColor: tk.focus, borderWidth: 2, borderRadius: 6 } : null);
  // ★ EXPLAIN: CW's and the RTTY skimmer's text — one dictionary, utils/cwVocab. ★★ beta98 and PSK's (Stuart 2026-11-28:
  //   EXPLAIN for every amateur messaging mode — PSK operators type the same TNX / UR / RST / QTH)
  // ★★ b101 the RTTY skimmer's text is read as a teleprinter's (codes only as whole words, garbled lines as sent)
  const read = (t: string) => (plain ? plainEnglish(t, rtty ? { teleprinter: true } : undefined) : t);
  const card = rtty && cardId != null ? sigs.find((s) => s.id === cardId) ?? null : null;
  // ★ A speed RANGE ("17–21 wpm") needs a wider column — only while a row shows one, so an older server's list keeps
  //   its call column as wide as before.
  const wideRows = !psk && sigs.some(cwHasWpmRange);
  const wideSpots = !psk && shownSpots.some(cwHasWpmRange);

  return (
    <ScrollView
      {...scrollProps}
      style={[cs.body, bodySize]}
      contentContainerStyle={[cs.content, scrollLane]}
      showsVerticalScrollIndicator
    >
      {showSigs && !skim && !!text && (
        <Text style={[cs.primary, { color: tk.value }]} selectable>{read(text)}</Text>
      )}
      {showSigs && !sigs.length && (
        <Text style={[cs.idle, { color: tk.muted }]}>{rtty ? 'listening across the segment \u2014 each RTTY signal appears here as soon as it is heard, '
          + 'then its text once its speed, shift and polarity are found' : kbIdleText(psk, skim)}</Text>
      )}
      {showSigs && sigs.map((sg: CwSignal, i: number) => {
        const primary = !!list && !list.skimmer && sg.id === list.primary;
        const qc = CW_Q_COLOURS[sg.q];
        // ★ RTTY: no confidence badge until its settings are found (the web's rttyRow — the quality of what?)
        const noBadge = rtty && !sg.rtty?.set;
        return (
          <TouchableOpacity key={`s${sg.id}`} activeOpacity={0.6}
            onLayout={(e) => { rowY.current[i] = e.nativeEvent.layout.y; }}
            accessibilityLabel={`${sg.call || 'unidentified'} ${cwFreqText(sg.hz, sg.audio)}${sg.hz > 0 ? ' kilohertz' : ''}, `
              + `${rtty ? (sg.rtty?.set ? sg.rtty.settings : RTTY_WAITING) : sg.baud !== undefined ? pskRowMode(sg) : `${Math.round(sg.wpm)} words a minute`}, ${cwSnrText(sg.snr)}, `
              + `${sg.q} confidence — ${rtty ? 'tap to read all it sent' : 'tap to tune'}`}
            style={[cs.row, { borderBottomColor: tk.divider }, primary && { backgroundColor: tk.selectedBg }, ring(i),
                    !sg.active && cs.gone]}
            onPress={() => (rtty ? onCard?.(sg.id) : onTune(sg.hz))}>
            <View style={cs.line}>
              <Text style={[cs.cell, cs.freq, { color: tk.value }]} numberOfLines={1}>{cwFreqText(sg.hz, sg.audio)}</Text>
              <CallLink call={sg.call} style={[cs.cell, cs.call, { color: sg.call ? tk.accent : tk.muted }]}>{sg.call || '—'}</CallLink>
              <Text style={[cs.cell, cs.wpm, wideRows && cs.wpmWide, { color: tk.value }]} numberOfLines={1}>{rtty ? rttyRateText(sg) : kbRateText(sg)}</Text>
              <Text style={[cs.cell, cs.snr, { color: tk.value }]} numberOfLines={1}>{cwSnrText(sg.snr)}</Text>
              <Text style={[cs.cell, cs.q, { color: qc, borderColor: noBadge ? 'transparent' : qc }]} numberOfLines={1}>{noBadge ? '' : Q_SHORT[sg.q]}</Text>
              <Text style={[cs.cell, cs.age, { color: tk.muted }]} numberOfLines={1}>{cwAge(sg.last, now)}</Text>
            </View>
            {/* ★ RTTY: the waiting words until its settings are found; then what it sent (the settings scroll away in it) */}
            {rtty ? (
              <Text style={[cs.tx, { color: sg.rtty?.set ? qc : tk.muted }]} numberOfLines={2} ellipsizeMode="head">{sg.rtty?.set ? read(rttyRowText(sg)) : rttyRowText(sg)}</Text>
            ) : !!sg.text.trim() && (
              <Text style={[cs.tx, { color: qc }]} numberOfLines={2}>{read(sg.text.trim())}</Text>
            )}
          </TouchableOpacity>
        );
      })}
      {showSpots && (
      <View style={[cs.head, { borderBottomColor: tk.divider }, part === 'lower' && cs.headFirst]}>
        <Text style={[cs.headTxt, { color: tk.label }]}>SPOTS</Text>
      </View>
      )}
      {showSpots && !shownSpots.length && (
        <Text style={[cs.idle, { color: tk.muted }]}>a callsign heard calling (CQ, DE, TEST) twice is spotted here</Text>
      )}
      {showSpots && shownSpots.map((s, j) => {
        const i = sigs.length + j;
        return (
          <TouchableOpacity key={`p${s.callsign}`} activeOpacity={0.6}
            onLayout={(e) => { rowY.current[i] = e.nativeEvent.layout.y; }}
            accessibilityLabel={`${s.callsign} ${s.how} ${cwFreqText(s.frequency, s.audio)} — tap to tune`}
            style={[cs.row, { borderBottomColor: tk.divider }, ring(i)]}
            onPress={() => onTune(s.frequency)}>
            <View style={cs.line}>
              <Text style={[cs.cell, cs.time, { color: tk.muted }]} numberOfLines={1}>{fmtSpotTime(s.timestamp)}</Text>
              <Text style={[cs.cell, cs.freq, { color: tk.value }]} numberOfLines={1}>{cwFreqText(s.frequency, s.audio)}</Text>
              <CallLink call={s.callsign} style={[cs.cell, cs.call, { color: tk.accent }]} />
              <Text style={[cs.cell, cs.country, { color: tk.value }]} numberOfLines={1}>{s.country}</Text>
              <Text style={[cs.cell, cs.wpm, wideSpots && cs.wpmWide, { color: tk.value }]} numberOfLines={1}>{kbSpotRateText(s)}</Text>
            </View>
          </TouchableOpacity>
        );
      })}
      {rtty && showSigs && (
        <Modal visible={!!card} transparent animationType="fade" onRequestClose={() => onCard?.(null)} supportedOrientations={['portrait', 'landscape']}>
          <View style={cs.cardBack}>
            <View style={[cs.card, { backgroundColor: tk.selectedBg, borderColor: tk.divider }]}>
              {card && (<>
                <View style={cs.line}>
                  <Text style={[cs.cardTitle, { color: tk.value }]} numberOfLines={1}>{`${cwFreqText(card.hz, card.audio)} kHz`}</Text>
                  <CallLink call={card.call} style={[cs.cell, cs.call, { color: card.call ? tk.accent : tk.muted }]}>{card.call || ''}</CallLink>
                  {/* ★ its country beside the call, as the web's card heading "7002.00 kHz · CALL (Country)" */}
                  {!!card.call && !!card.country && (
                    <Text style={[cs.cell, cs.cardCountry, { color: tk.muted }]} numberOfLines={1}>{`(${card.country})`}</Text>
                  )}
                  {/* ★ TUNE: put the dial on this signal (the web's rttyCardTune) — a row opens the card, so without this a
                   *  signal could not be tuned until a call was spotted */}
                  {card.hz > 0 && (
                    <TouchableOpacity accessibilityRole="button" accessibilityLabel={`Tune to ${cwFreqText(card.hz, card.audio)} kilohertz`}
                      onPress={() => { onTune(card.hz); onCard?.(null); }}
                      style={[cs.cardBtn, { borderColor: tk.divider }]}>
                      <Text style={[cs.headTxt, { color: tk.label }]}>TUNE</Text>
                    </TouchableOpacity>
                  )}
                  <TouchableOpacity accessibilityRole="button" accessibilityLabel="Close" onPress={() => onCard?.(null)}
                    style={[cs.cardBtn, { borderColor: tk.divider }]}>
                    <Text style={[cs.headTxt, { color: tk.label }]}>CLOSE</Text>
                  </TouchableOpacity>
                </View>
                {/* ★ its settings at the top (they also ran through its text, where they were found) */}
                <Text style={[cs.cardSet, { color: card.rtty?.set ? tk.label : tk.muted }]}>
                  {card.rtty?.set ? card.rtty.settings : RTTY_WAITING}
                </Text>
                <ScrollView style={cs.cardBody} contentContainerStyle={scrollLane}>
                  <Text style={[cs.tx, { color: CW_Q_COLOURS[card.q] }]} selectable>
                    {read((rttyHistory?.[card.id] ?? card.text).trim()) || '\u2014'}
                  </Text>
                </ScrollView>
              </>)}
            </View>
          </View>
        </Modal>
      )}
    </ScrollView>
  );
}

const makeCs = (T: DecoderTokens) => StyleSheet.create({
  body:    {},
  content: { paddingHorizontal: 8, paddingVertical: 6 },
  primary: { fontFamily: DECODER_FONT, fontSize: 12, letterSpacing: 0.8, lineHeight: 20, marginBottom: 6,
             textShadowColor: T.outputGlow, textShadowOffset: { width: 0, height: 0 }, textShadowRadius: 4 },
  idle:    { fontFamily: DECODER_FONT, fontSize: 11, padding: 10, textAlign: 'center' },
  // ★ 44 pt is Apple's touch minimum — a row is a tune target
  row:     { minHeight: 44, justifyContent: 'center', paddingHorizontal: 6, paddingVertical: 4,
             borderBottomWidth: StyleSheet.hairlineWidth, borderWidth: 0, borderColor: 'transparent' },
  gone:    { opacity: 0.55 },
  line:    { flexDirection: 'row', alignItems: 'center', gap: 5 },
  // ★ tabular-nums: frequency, speed, SNR and age are columns and line up down the list
  cell:    { fontFamily: DECODER_FONT, fontSize: 11, letterSpacing: 0.3, fontVariant: ['tabular-nums'] },
  freq:    { width: 58 },
  call:    { flex: 1, fontSize: 13, fontWeight: '700' },
  wpm:     { width: 44, textAlign: 'right' },
  wpmWide: { width: 64 },   // ★ "17–21 wpm"
  snr:     { width: 40, textAlign: 'right' },
  q:       { width: 38, fontSize: 9, letterSpacing: 0.8, textAlign: 'center', borderWidth: 1, borderRadius: 3,
             paddingVertical: 1, overflow: 'hidden' },
  age:     { width: 26, textAlign: 'right' },
  time:    { width: 52 },   // ★ HH:MM:SS (was HH:MM, 38)
  country: { flex: 1, textAlign: 'right' },
  tx:      { fontFamily: DECODER_FONT, fontSize: 12, letterSpacing: 0.6, lineHeight: 17, marginTop: 2 },
  head:    { paddingTop: 10, paddingBottom: 4, paddingHorizontal: 6, borderBottomWidth: StyleSheet.hairlineWidth },
  headFirst: { paddingTop: 2 },   // ★ beta96 the lower panel's first line (no rows above it to clear)
  headTxt: { fontFamily: DECODER_FONT, fontSize: 10, fontWeight: '700', letterSpacing: 1.4 },
  // ★ V12 the RTTY card
  cardBack: { flex: 1, backgroundColor: 'rgba(0,0,0,0.55)', justifyContent: 'center', padding: 16 },
  card:     { maxHeight: '80%', width: '100%', maxWidth: 560, alignSelf: 'center', borderRadius: 10, borderWidth: 1, padding: 12 },
  cardTitle: { fontFamily: DECODER_FONT, fontSize: 14, fontWeight: '700', letterSpacing: 0.5, fontVariant: ['tabular-nums'] },
  cardCountry: { flexShrink: 1 },
  cardBtn:  { minHeight: 44, minWidth: 64, justifyContent: 'center', alignItems: 'center', borderWidth: 1, borderRadius: 6, paddingHorizontal: 10 },
  cardSet:  { fontFamily: DECODER_FONT, fontSize: 12, letterSpacing: 0.6, marginTop: 6, marginBottom: 8 },
  cardBody: { flexGrow: 0 },
});
