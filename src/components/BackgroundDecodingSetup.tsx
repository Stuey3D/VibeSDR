/**
 * ★★★ V12 BACKGROUND DECODING on the Android server screen (ServerModeScreen → RADIO SETTINGS → WHEN NOBODY IS LISTENING),
 * for the main app's server mode AND VibeServer Lite, which renders the same screen.
 *
 * The Linux/Mac Setup page's editor (vibe_setup_page.h, "Background Decoding", Radio tab beside the power save) drawn in
 * React Native: the same words, the same order — the switch, Stuart's headline and his sentence with the wait, "Keep
 * decoding stations still in range while listeners are on", then each PROFILE: what it decodes (stations on VFOs, ISM
 * sensors on a whole band, AIS ships — only what this radio can do), the RF Centre, the VFO rows in the order a listener
 * picks (frequency → demodulator → decoder), "+ Add another VFO", "+ DSC watch", and "Background profile active between
 * [00:00] - [00:00]" (UTC; equal = all day). "Want to add another background decoding profile?" appears only under a
 * profile that is not all day.
 * ★ The DECODERS come from the engine on this phone (caps, LocalSdrShim::backgroundCapsJson), never a list kept here.
 * ★ ONE radio per phone: no multi-radio tier list. The priority order (▲ / ▼) appears exactly where the Setup page draws
 *   it on a one-radio server — when the slots can run short (keep-in-range on, or a locked radio); otherwise the VFOs are
 *   simply capped at the decoders this phone runs at once.
 * ★ TV boxes run Lite: every control here is a TouchableOpacity / Switch / TvTextInput, which Android's own focus search
 *   (TvNav.kt) reaches with a D-pad — there is no drag gesture to need a stick; the ▲ / ▼ keys are the reorder.
 */
import React, { useState } from 'react';
import { View, Text, TouchableOpacity, Switch, StyleSheet } from 'react-native';
import TextInput from './TvTextInput';
import BgInRangeSetup from './BgInRangeSetup';   // ★★★ b101-setup-parity Decode everything in range
import { bgAskAdviceText, bgLowEnd, bgPlanCost } from '../utils/bgInRange';
import { meaningText } from '../constants/decoderTokens';
import {
  type BgCaps, type BgModel, type BgProfile, type BgVfo, BG_DEMODS, BG_ISM_WORDS, BG_WAIT_CHOICES,
  bgBandHint, bgBandReach, bgDecoderSetsFreq, bgFaxHint, bgFaxIn, bgFaxKhz, bgFaxDefault, BG_FAX_MAX, bgDscWatch, bgLocal, bgNdbHint, bgNewProfile, bgSpotBand, bgTime,
  bgHalfWindow, BG_SAT_MIN_EL, bgSatBothFits, bgSatIsMeteor, bgSkimPointAt, bgSkimPoints, bgSkimPointLabel, bgSkimDecoderChange, bgSkimFits, bgSkimHint, bgUsbOnly, BG_HFDL_NOTE,
} from '../services/bgDecode';

type Props = {
  C: any; F: string | undefined;
  /** ★★★ b100 a whole-radio background mode is chosen: only UNATTENDED SATELLITE PASSES is drawn — they still run (a pass
   *  takes the radio, or shares its capture), while the manual profiles do not (Stuart 11-29, the XCover: "when in whole radio
   *  mode the unattended satellites dont show up"). The Setup page keeps the two apart the same way. */
  satOnly?: boolean;
  model: BgModel;
  /** Every change hands back a NEW model; the screen stores collectBg(model). */
  onChange: (m: BgModel) => void;
  caps: BgCaps;
  driver: string;
  /** What this radio may do in the background (services/bgDecode bgReach, minus what the owner switched off). */
  ismOk: boolean; aisOk: boolean; ndbOk: boolean; ndbBlocked: boolean; bandOk: boolean; dscOk: boolean;
  /** ★ V12 beta90: may a CW / RTTY / PSK skimmer run here (not an Icom, not with the mode switched off)? */
  skimOk: (kind: 'cw' | 'rtty' | 'psk') => boolean;
  /** The capture rate the radio runs at (Hz); 0 = not known yet. */
  rate: number;
  /** A locked range: its centre (Hz) — background never moves it; 0 = not locked. */
  lockCentre: number;
  /** The listener slots of a locked radio (each free one is a background channel). */
  users: number;
  /** "Decoders at once" as typed (0 = this device's default, caps.decoderSlotsDefault). */
  decoderMax: number;
  /** ADS-B kept running with nobody connected — it owns the idle radio, so profiles do not run. */
  adsbKeeps: boolean;
  /** ★★★ beta96 the landing map's kept mode by name ('' = none) — any kept mode owns the idle radio (ADS-B too). */
  keepName?: string;
  /** ★★★ beta96 the satellites beside it (utils/keepRun keepSatWords: VDL2 SHARES the 137 MHz capture, the rest pause). */
  keepSat?: string;
  /** The engine's sentence when the profiles would be refused ('' = good). */
  problem: string;
  /** ★★★ beta96 the radio is Single mode: SATELLITES — its linear transponders are offered (nowhere else: a dead control) */
  satSingle?: boolean;
  /** ★★★ b101-setup-parity DECODE EVERYTHING IN RANGE (BgInRangeSetup): the rate is pinned under CAPTURE WIDTH, the rates this
   *  radio offers, the phone's last benchmark, the owner's place. Absent rateOptions = not drawn (an older caller). */
  rateLock?: boolean;
  rateOptions?: { value: number; label: string }[];
  bench?: any;
  lat?: number; lon?: number;
};

const clone = (m: BgModel): BgModel => JSON.parse(JSON.stringify(m));

export default function BackgroundDecodingSetup(p: Props) {
  const { C, F, model, caps } = p;
  const [openDec, setOpenDec] = useState<string>('');   // "pi:vi" — the VFO whose decoder list is open
  const [dscMsg, setDscMsg] = useState<Record<number, string>>({});
  const set = (f: (m: BgModel) => void) => { const m = clone(model); f(m); p.onChange(m); };
  // ★ A change that moves rows (reorder, remove, a profile deleted, DSC watch) remounts the typed boxes, so no box keeps
  //   the text of the row that used to sit where it is.
  const [gen, setGen] = useState(0);
  const [evPlan, setEvPlan] = useState<any | null>(null);   // ★★★ b101-setup-parity the plan BgInRangeSetup drew (the question's N)
  const setS = (f: (m: BgModel) => void) => { setGen((g) => g + 1); set(f); };
  const hint = [st.hint, { color: C.textDim, fontFamily: F }];
  const badHint = [st.hint, { ...meaningText(C.m, C.bad), fontFamily: F }];
  const locked = p.lockCentre > 0;
  const slots = p.decoderMax > 0 ? p.decoderMax : caps.decoderSlotsDefault;
  // ★★ The priority list wherever slots can run short on a one-radio server (Stuart, 2026-10-22)
  const tiers = model.keepInRange || locked;
  const cap = tiers || !slots ? caps.maxVfos : Math.min(slots, caps.maxVfos);
  const ismBands = p.ismOk && !locked ? caps.ismBands : [];
  const aisOk = p.aisOk && !locked;
  const utcOff = -new Date().getTimezoneOffset();
  /* ★★★ b101-setup-parity the question's N and advice — the page's bgAskPaint: the server's plan while Decode everything in
   *  range is on, else the most VFOs a manual profile has; the advice from the benchmark (bgLowEnd / bgAskAdviceText). */
  const evOn = !!(model.keep as any)?.everything;
  const askN = evOn && evPlan ? Number(evPlan.vfos) || 0 : Math.max(0, ...model.profiles.map((pr) => (pr.vfos || []).length));
  const askCost = evOn && evPlan ? bgPlanCost(evPlan.cats || [], p.bench ?? null, slots, Number(evPlan.vfos)) : null;
  const askAdvice = bgAskAdviceText(bgLowEnd(p.bench ?? null, askCost), locked ? 'locked' : 'inrange');   // ★ the phone IS the server: its local time is the server's

  const key = (label: string, onPress: () => void, active = false, disabled = false, extra?: any) => (
    <TouchableOpacity onPress={disabled ? undefined : onPress} disabled={disabled}
      style={[st.chip, { borderColor: active ? C.keyBorderAct : C.keyBorder, opacity: disabled ? 0.45 : 1 }, extra]}>
      <Text style={{ color: active ? C.keyAct : C.key, fontFamily: F, fontSize: 12 }}>{label}</Text>
    </TouchableOpacity>
  );
  const link = (label: string, onPress: () => void) => (
    <TouchableOpacity onPress={onPress} style={{ paddingVertical: 8 }}>
      <Text style={{ color: C.key, fontFamily: F, fontSize: 13, textDecorationLine: 'underline' }}>{label}</Text>
    </TouchableOpacity>
  );

  const decodersFor = (pr: BgProfile, v: BgVfo) => caps.decoders.filter((d) =>
    d.modes.includes(v.mode)
    && (!d.band || p.bandOk || v.dec === d.id)
    && (!d.ndb || (p.ndbOk && !pr.vfos.some((o) => o !== v && o.dec === 'ndb-skim')) || v.dec === d.id)
    && (!d.skim || p.skimOk(d.skim) || v.dec === d.id)    // ★ V12 beta90: a skimmer only where it can run here
    && (!d.fax || caps.wefaxStations.length > 0 || v.dec === d.id));   // ★ WEFAX stations only where this radio reaches one
  const decLabel = (id: string) => caps.decoders.find((d) => d.id === id)?.label ?? id;

  const vfoRow = (pr: BgProfile, pi: number, v: BgVfo, vi: number) => {
    const fixed = bgDecoderSetsFreq(v.dec);
    const centre = locked ? p.lockCentre : pr.centre;
    const bands = v.dec === 'spots-band' && caps.spotBands.length ? caps.spotBands : null;
    const open = openDec === `${pi}:${vi}`;
    const fits = decodersFor(pr, v);
    /* ★★ V12 beta90 (Stuart 2026-11-21): a CW / RTTY / PSK skimmer row PICKS ITS BAND — the engine's segments
     *  (caps.skimBands), the window at segment bottom + width / 2 — or "Own centre…", which shows the kHz box. A stored
     *  centre that is no band's is the owner's own. With no band list (an older engine), the box alone, as before. */
    const sk = caps.decoders.find((d) => d.id === v.dec && d.skim);
    const skBands = sk && caps.skimBands && caps.skimBands[sk.skim!].length ? caps.skimBands[sk.skim!] : null;
    const skW = sk?.width || 0;
    const own = !!skBands && (!!v.own || (v.hz > 0 && !bgSkimPointAt(skBands, skW, v.hz)));
    const curSkim = skBands && !own ? bgSkimPointAt(skBands, skW, v.hz) : null;
    /* ★★ V12 beta90 follow-up: SEVERAL WINDOWS PER BAND (the engine's points), grouped under their band's name — only those
     *  this capture holds (and the row's own, said to be outside); "Own centre…" last. */
    const skPts = skBands ? bgSkimPoints(skBands, skW).filter((q) => bgSkimFits(q.hz, skW, centre, p.rate) || curSkim?.hz === q.hz) : [];
    const skGroups = skPts.reduce<{ name: string; pts: typeof skPts }[]>((a, q) => {
      if (!a.length || a[a.length - 1].name !== q.band.name) a.push({ name: q.band.name, pts: [] });
      a[a.length - 1].pts.push(q); return a;
    }, []);
    const fax = v.dec === 'wefax-stations';
    const h = v.dec === 'ndb-skim' ? bgNdbHint(p.ndbOk, p.ndbBlocked, centre, p.rate, locked)
            : fax ? bgFaxHint(caps.wefaxStations, v.fax, centre, p.rate)
            : v.dec === 'spots-band' ? bgBandHint(p.bandOk, caps.spotBands, v.hz, centre, p.rate)
            : sk && skBands ? bgSkimHint(sk, p.skimOk(sk.skim!), p.driver === 'icom', skBands, v.hz, own, centre, p.rate) : null;
    const setV = (f: (v2: BgVfo, pr2: BgProfile) => void) => set((m) => f(m.profiles[pi].vfos[vi], m.profiles[pi]));
    /* ★★★ b101 A FREQUENCY ROW OUTSIDE THE WINDOW IS SAID, NEVER DELETED (the setup page's bgOutWin): the lock as edited on this
     *  screen, or the profile's RF centre, does not hold its dial — one red line; the owner moves or removes it. */
    const halfW = bgHalfWindow(p.rate);
    const outWin = !bands && !fax && !sk && v.dec !== 'ndb-skim' && v.hz > 0 && centre > 0 && halfW > 0 && Math.abs(v.hz - centre) > halfW;
    return (
      <View key={vi} style={[st.vfo, { borderColor: C.border }]}>
        <View style={st.row}>
          {tiers && (<>
            <Text style={{ color: C.textDim, fontFamily: F, fontSize: 12 }} accessibilityLabel={`Priority ${vi + 1}`}>{vi + 1}</Text>
            {key('▲', () => setS((m) => { const a = m.profiles[pi].vfos; const x = a.splice(vi, 1)[0]; a.splice(vi - 1, 0, x); }), false, vi === 0)}
            {key('▼', () => setS((m) => { const a = m.profiles[pi].vfos; const x = a.splice(vi, 1)[0]; a.splice(vi + 1, 0, x); }), false, vi === pr.vfos.length - 1)}
          </>)}
          <Text style={{ color: C.text, fontFamily: F, fontSize: 13 }}>VFO {vi + 1}</Text>
          {!bands && !fax && (!skBands || own) && (
            <View style={[st.row, { flexShrink: 1 }]}>
              <TextInput editable={v.dec !== 'ndb-skim'}
                defaultValue={v.hz > 0 && v.dec !== 'ndb-skim' ? String(v.hz / 1e3) : ''}
                key={`f${gen}:${pi}:${vi}:${v.dec}`}
                onChangeText={(t) => { const hz = Math.round((parseFloat(t.replace(',', '.')) || 0) * 1e3); setV((x) => { x.hz = hz; }); }}
                keyboardType="decimal-pad" placeholder={v.dec === 'ndb-skim' ? 'auto' : '517.5'} placeholderTextColor={C.placeholderDim}
                style={[st.input, { width: 100, color: C.text, borderColor: C.border, fontFamily: F, opacity: v.dec === 'ndb-skim' ? 0.45 : 1 }]} />
              <Text style={{ color: C.textDim, fontFamily: F, fontSize: 12 }}>kHz</Text>
            </View>
          )}
        </View>
        {outWin && (
          <Text style={{ color: '#ff8a7d', fontFamily: F, fontSize: 12 }}>
            {`${(v.hz / 1e3).toFixed(1).replace(/\.0$/, '')} kHz is outside this radio\u2019s ${locked ? 'locked range' : 'window at this RF centre'} (`
              + `${(Math.max(0, centre - halfW) / 1e6).toFixed(3)}\u2013${((centre + halfW) / 1e6).toFixed(3)} MHz) \u2014 it cannot decode there. `
              + (locked ? 'Change it, remove it, or move the lock.' : 'Change it, remove it, or move the RF centre.')}
          </Text>
        )}
        {bands && (
          <View style={[st.row, { flexWrap: 'wrap' }]}>
            {/* ★ a Band VFO picks its BAND, from the engine's own list — only the bands this capture holds */}
            {bands.filter((b) => bgBandReach(b, centre, p.rate) || bgSpotBand(bands, v.hz)?.id === b.id).map((b) =>
              <React.Fragment key={b.id}>{key(b.name + (bgBandReach(b, centre, p.rate) ? '' : ' (outside this window)'),
                () => setV((x) => { x.hz = b.hz; }), bgSpotBand(bands, v.hz)?.id === b.id)}</React.Fragment>)}
          </View>
        )}
        {fax && caps.wefaxStations.map((stn) => (
          /* ★★ V12 2026-11-22: a WEFAX stations row TICKS the engine's stations' frequencies — one outside this window is
           *  said to be; at BG_FAX_MAX ticked the rest are greyed (the engine refuses more, in words) */
          <View key={stn.id} style={[st.row, { flexWrap: 'wrap' }]}>
            <Text style={{ color: C.textDim, fontFamily: F, fontSize: 12, minWidth: 120 }}>{stn.name} {stn.call}</Text>
            {stn.freqs.map((hz) => {
              const on = !!v.fax && v.fax.includes(hz);
              return <React.Fragment key={hz}>{key(bgFaxKhz(hz) + (bgFaxIn(hz, centre, p.rate) ? '' : ' (outside this window)'),
                () => setV((x) => { const f = (x.fax || []).filter((q) => q !== hz); if (!on && f.length < BG_FAX_MAX) f.push(hz); x.fax = f; }),
                on, !on && (v.fax || []).length >= BG_FAX_MAX)}</React.Fragment>;
            })}
          </View>
        ))}
        {skBands && (<>
          {skGroups.map((g) => (
            <View key={g.name} style={[st.row, { flexWrap: 'wrap' }]}>
              <Text style={{ color: C.textDim, fontFamily: F, fontSize: 12, minWidth: 40 }}>{g.name}</Text>
              {g.pts.map((q) => <React.Fragment key={q.hz}>{key(bgSkimPointLabel(q) + (bgSkimFits(q.hz, skW, centre, p.rate) ? '' : ' (outside this window)'),
                () => { setGen((n) => n + 1); setV((x) => { x.own = false; x.hz = q.hz; }); }, curSkim?.hz === q.hz)}</React.Fragment>)}
            </View>
          ))}
          <View style={[st.row, { flexWrap: 'wrap' }]}>
            {key('Own centre…', () => { setGen((g) => g + 1); setV((x) => { x.own = true; }); }, own)}
          </View>
        </>)}
        <View style={[st.row, { flexWrap: 'wrap' }]}>
          {Object.keys(BG_DEMODS).map((k) => <React.Fragment key={k}>{key(BG_DEMODS[k], () => setV((x, pr2) => {
            x.mode = k;
            // ★ only the decoders that make sense for this demodulator (Stuart) — refilled when it changes
            const ok = decodersFor(pr2, x);
            if (!ok.some((d) => d.id === x.dec)) x.dec = ok.length ? ok[0].id : '';
          }), v.mode === k, fixed || !!sk)}</React.Fragment>)}
          {key(decLabel(v.dec) + (open ? '  ▴' : '  ▾'), () => setOpenDec(open ? '' : `${pi}:${vi}`), true)}
          {key('Remove', () => setS((m) => { const a = m.profiles[pi].vfos; a.splice(vi, 1); if (!a.length) a.push({ hz: 0, mode: 'usb', dec: 'navtex' }); }))}
        </View>
        {open && (
          <View style={{ gap: 4, marginTop: 4 }}>
            {fits.map((d) => (
              <TouchableOpacity key={d.id} onPress={() => { setOpenDec(''); setGen((g) => g + 1); setV((x) => {
                  const from = caps.decoders.find((q) => q.id === x.dec);
                  x.dec = d.id;
                  bgSkimDecoderChange(x, from, d, caps.skimBands, centre, p.rate);
                  // ★ V12 2026-11-22: ticks belong to a WEFAX stations row only; one starts with what this window holds
                  if (d.id === 'wefax-stations') { x.hz = 0; if (!x.fax || !x.fax.length) x.fax = bgFaxDefault(caps.wefaxStations, centre, p.rate); }
                  else delete x.fax;
                  if (bgDecoderSetsFreq(d.id)) {
                    x.mode = 'usb';
                    if (d.id === 'ndb-skim') x.hz = 0;
                    // ★ a row becoming Band lands on the first band this capture holds (never a stray NAVTEX frequency)
                    if (d.id === 'spots-band' && caps.spotBands.length && !bgSpotBand(caps.spotBands, x.hz)) {
                      const first = caps.spotBands.find((b) => bgBandReach(b, centre, p.rate));
                      x.hz = first ? first.hz : 0;
                    }
                  }
                }); }}
                style={[st.opt, { borderColor: v.dec === d.id ? C.keyBorderAct : C.border }]}>
                <Text style={{ color: v.dec === d.id ? C.keyAct : C.key, fontFamily: F, fontSize: 13 }}>{d.label}</Text>
                {v.dec === d.id && <Text style={{ color: C.keyAct, fontFamily: F }}>✓</Text>}
              </TouchableOpacity>
            ))}
            {/* ★★ beta98 an LSB row lists the USB-only decoders GREYED, "USB only" — never silently missing (the Setup page's
                bgUsbOnly; Stuart 11-28) */}
            {bgUsbOnly(caps.decoders, v.mode).map((d) => (
              <View key={d.id} accessibilityState={{ disabled: true }} style={[st.opt, { borderColor: C.border, opacity: 0.45 }]}>
                <Text style={{ color: C.textDim, fontFamily: F, fontSize: 13 }}>{d.label + ' — USB only'}</Text>
              </View>
            ))}
          </View>
        )}
        {h && <Text style={h.bad ? badHint : hint}>{h.text}</Text>}
        {/* ★★ beta98 HFDL: what the frequency is and where the messages go (the Setup page's line) */}
        {v.dec === 'hfdl' && <Text style={hint}>{BG_HFDL_NOTE}</Text>}
      </View>
    );
  };

  const profile = (pr: BgProfile, pi: number) => {
    const kind = pr.ism && ismBands.length ? 'ism' : pr.ais && aisOk ? 'ais' : pr.ism || pr.ais ? 'cannot' : 'vfo';
    const allDay = pr.from === pr.to;
    const over = !tiers && slots && pr.vfos.length > slots;
    return (
      <View key={pi} style={[st.card, { borderColor: C.border }]}>
        <View style={[st.row, { justifyContent: 'space-between' }]}>
          <Text style={{ color: C.text, fontFamily: F, fontSize: 14 }}>Profile {pi + 1}</Text>
          {key('Delete profile', () => setS((m) => { m.profiles.splice(pi, 1); }))}
        </View>
        {(ismBands.length > 0 || aisOk || !!pr.ism || !!pr.ais) && (<>
          <Text style={hint}>Decodes</Text>
          <View style={[st.row, { flexWrap: 'wrap' }]}>
            {key('Stations on VFOs (RF centre + VFOs)', () => set((m) => { const q = m.profiles[pi]; delete q.ism; delete q.ais; if (!q.vfos.length) q.vfos.push({ hz: 0, mode: 'usb', dec: 'navtex' }); }), kind === 'vfo')}
            {ismBands.length > 0 && key('ISM sensors on a whole band', () => set((m) => { const q = m.profiles[pi]; delete q.ais; q.ism = ismBands.includes('433') ? '433' : ismBands[0]; q.centre = 0; q.vfos = []; }), kind === 'ism')}
            {aisOk && key('AIS ships (161.975 + 162.025 MHz)', () => set((m) => { const q = m.profiles[pi]; delete q.ism; q.ais = true; q.centre = 0; q.vfos = []; }), kind === 'ais')}
          </View>
        </>)}
        {kind === 'cannot' && (
          <Text style={badHint}>{'This profile decodes ' + (pr.ism ? 'ISM' : 'AIS') + ', which this radio cannot do'
            + (locked ? ' — its range is locked, and background decoding never moves a locked radio.'
                      : pr.ais ? ' — it does not reach 162 MHz, or AIS is switched off on it.' : '.')
            + ' Choose “Stations on VFOs” or delete the profile.'}</Text>
        )}
        {kind === 'ais' && (
          <Text style={hint}>AIS takes the whole radio onto 162.000 MHz and decodes every ship on both channels {'—'} so it runs
            only while nobody is listening, and stops the moment anybody connects. The ships (each one{'’'}s latest report and a
            short track) are kept in the gallery for the SHIPPING MAP, which every radio on this server can show, beside NAVTEX and
            DSC. Each day{'’'}s AIS log and summary go to the gallery too.</Text>
        )}
        {kind === 'ism' && (<>
          <Text style={hint}>ISM band</Text>
          {ismBands.map((id) => (
            <TouchableOpacity key={id} onPress={() => set((m) => { m.profiles[pi].ism = id; })}
              style={[st.opt, { borderColor: pr.ism === id ? C.keyBorderAct : C.border }]}>
              <Text style={{ color: pr.ism === id ? C.keyAct : C.key, fontFamily: F, fontSize: 13, flex: 1 }}>{BG_ISM_WORDS[id] ?? id + ' MHz'}</Text>
              {pr.ism === id && <Text style={{ color: C.keyAct, fontFamily: F }}>✓</Text>}
            </TouchableOpacity>
          ))}
          <Text style={hint}>ISM takes the whole radio onto the band and decodes every sensor in it {'—'} so it runs only while
            nobody is listening, and stops the moment anybody connects. Each day{'’'}s readings and a summary go to the gallery.
            Tyre sensors, key fobs and remotes are only ever kept by nickname.</Text>
        </>)}
        {kind === 'vfo' && (<>
          {!locked && (
            <View style={st.row}>
              <Text style={{ color: C.textDim, fontFamily: F, fontSize: 12 }}>RF Centre</Text>
              <TextInput defaultValue={pr.centre > 0 ? String(pr.centre / 1e3) : ''} key={`c${gen}:${pi}`}
                onChangeText={(t) => { const hz = Math.round((parseFloat(t.replace(',', '.')) || 0) * 1e3); set((m) => { m.profiles[pi].centre = hz; }); }}
                keyboardType="decimal-pad" placeholder="500" placeholderTextColor={C.placeholderDim}
                style={[st.input, { width: 120, color: C.text, borderColor: C.border, fontFamily: F }]} />
              <Text style={{ color: C.textDim, fontFamily: F, fontSize: 12 }}>kHz</Text>
            </View>
          )}
          {pr.vfos.map((v, vi) => vfoRow(pr, pi, v, vi))}
          {over ? (
            <Text style={badHint}>{(() => {
              const o: string[] = []; for (let k = slots + 1; k <= pr.vfos.length; k++) o.push(String(k));
              return 'VFO ' + (o.length === 1 ? o[0] : o.slice(0, -1).join(', ') + ' and ' + o[o.length - 1])
                + ' won’t run — this server can run ' + slots + ' decoders.';
            })()}</Text>
          ) : null}
          {tiers && locked ? (
            /* ★★ b101 as the setup page: how many there are, how many at once, singular where it is one */
            <Text style={hint}>{(() => {
              const u = Math.max(1, p.users), nv = pr.vfos.length, pl = (n: number, one: string, many: string) => `${n} ${n === 1 ? one : many}`;
              return pl(nv, 'VFO', 'VFOs') + ' · up to ' + u + ' at once while nobody listens (this radio’s ' + pl(u, 'user slot', 'user slots') + ')'
                + (nv > u ? ', the highest in the list first' : '') + (slots ? ' · ' + pl(slots, 'decoder', 'decoders') + ' on this server' : '')
                + ' · listeners always come first';
            })()}</Text>
          ) : tiers && slots ? (
            <Text style={hint}>{pr.vfos.length + (pr.vfos.length === 1 ? ' VFO' : ' VFOs') + ' · up to ' + Math.min(pr.vfos.length, slots)
              + ' of this server’s ' + slots + ' decoder slots · listeners always come first; the lowest in the list pauses when a listener needs a decoder'}</Text>
          ) : null}
          {pr.vfos.length < cap && link('+ Add another VFO', () => set((m) => { m.profiles[pi].vfos.push({ hz: 0, mode: 'usb', dec: 'navtex' }); }))}
          {pr.vfos.length < cap && p.dscOk && link('+ DSC watch', () => {
            const m = clone(model);
            const msg = bgDscWatch(m.profiles[pi], p.rate, locked, p.lockCentre, cap, p.driver);
            setDscMsg((d) => ({ ...d, [pi]: msg }));
            setGen((g) => g + 1);
            p.onChange(m);
          })}
          {!!dscMsg[pi] && <Text style={hint}>{dscMsg[pi]}</Text>}
        </>)}
        {/* times (UTC) with this server's local time beside */}
        <View style={[st.row, { flexWrap: 'wrap', marginTop: 6 }]}>
          <Text style={{ color: C.textDim, fontFamily: F, fontSize: 12 }}>Background profile active between</Text>
          {(['from', 'to'] as const).map((w, i) => (
            <React.Fragment key={w}>
              {i === 1 && <Text style={{ color: C.textDim, fontFamily: F }}>-</Text>}
              <TextInput defaultValue={pr[w]} key={`${w}${gen}:${pi}`} maxLength={5}
                onEndEditing={(e) => { const t = bgTime(e.nativeEvent.text) ?? '00:00'; set((m) => { m.profiles[pi][w] = t; }); }}
                onSubmitEditing={(e) => { const t = bgTime(e.nativeEvent.text) ?? '00:00'; set((m) => { m.profiles[pi][w] = t; }); }}
                keyboardType="numbers-and-punctuation" placeholder="00:00" placeholderTextColor={C.placeholderDim}
                style={[st.input, { width: 78, textAlign: 'center', color: C.text, borderColor: C.border, fontFamily: F }]} />
            </React.Fragment>
          ))}
          <Text style={{ color: C.textDim, fontFamily: F, fontSize: 12 }}>
            {allDay ? 'UTC — all day' : 'UTC (' + bgLocal(pr.from, utcOff) + ' – ' + bgLocal(pr.to, utcOff) + ' server time)'}
          </Text>
        </View>
      </View>
    );
  };

  const half = bgHalfWindow(p.rate);
  return (
    <View style={{ gap: 6 }}>
      {!p.satOnly && (<>
      <View style={[st.row, { justifyContent: 'space-between' }]}>
        <Text style={{ color: C.text, fontFamily: F, fontSize: 15, flex: 1 }}>Background Decoding</Text>
        <Switch value={model.on}
          onValueChange={(v) => set((m) => { m.on = v; if (v && !m.profiles.length) m.profiles.push(bgNewProfile()); })}
          trackColor={{ false: C.trackOff, true: C.trackOn }} thumbColor={C.thumb} />
      </View>
      <Text style={[hint, { color: C.text }]}>Background Decoding {'—'} make your radios work while the server is idle.</Text>
      <Text style={hint}>When the last user leaves the server after</Text>
      <View style={[st.row, { flexWrap: 'wrap' }]}>
        {(BG_WAIT_CHOICES.includes(model.waitMin) ? BG_WAIT_CHOICES : [...BG_WAIT_CHOICES, model.waitMin].sort((a, b) => a - b)).map((w) =>
          <React.Fragment key={w}>{key(w === 60 ? '1 hour' : w === 1 ? '1 minute' : `${w} minutes`, () => set((m) => { m.waitMin = w; }), model.waitMin === w)}</React.Fragment>)}
      </View>
      <Text style={hint}>
        the SDR will move to your selected RF Centre. Set an RF centre here and choose 1 or multiple VFO's and decoders for
        background decoding.
        {p.ndbOk ? ' A VFO can also be the NDB skimmer — every beacon in as much of the 190–535 kHz band as the profile’s RF centre holds, beside the other VFOs.' : ''}
        {ismBands.length ? ' Or let a profile decode ISM sensors (weather stations, tyre sensors, doorbells, and on 868 MHz water, heat and gas meters) on a whole band instead.' : ''}
        {'\n'}The moment anybody connects, background decoding stops and the radio goes back to exactly where it was left. What it
        decodes is kept in the gallery (GALLERY, under Server settings).
      </Text>
      {/* ★★★ b101-bg-in-range (Stuart 12-02) the question per radio — AGENTS.md: a control works here or is not drawn. A
          LOCKED range never moves, so "in range" means nothing there: it asks run-alongside or wait (lockedWait) instead. */}
      {locked ? (<>
        <Text style={[hint, { color: C.text }]}>{'The decoders selected will use ' + askN + ' VFO' + (askN === 1 ? '' : 's')
          + '. Run them while people are listening, or wait until listeners leave and use their slots?'}</Text>
        <View style={[st.row, { flexWrap: 'wrap' }]}>
          {key('Run while people listen', () => set((m) => { m.lockedWait = false; }), !model.lockedWait)}
          {key('Wait until listeners leave', () => set((m) => { m.lockedWait = true; }), !!model.lockedWait)}
        </View>
        <Text style={hint}>{askAdvice}</Text>
      </>) : (<>
      <View style={[st.row, { justifyContent: 'space-between' }]}>
        <Text style={{ color: C.text, fontFamily: F, fontSize: 13, flex: 1 }}>Allow background decoding while listeners are on, for whatever is still within their range</Text>
        <Switch value={model.keepInRange} onValueChange={(v) => set((m) => { m.keepInRange = v; })}
          trackColor={{ false: C.trackOff, true: C.trackOn }} thumbColor={C.thumb} />
      </View>
      {p.rateOptions && <Text style={hint}>{askAdvice}</Text>}</>)}
      {(!!p.keepName || p.adsbKeeps) && (
        <Text style={[hint, { borderLeftWidth: 3, borderLeftColor: C.warn, paddingLeft: 8 }]}>{p.keepName || 'ADS-B'} is this radio's background
          mode (BACKGROUND DECODING, above), so these profiles do not run. Choose Manual there to decode them instead.</Text>
      )}
      {model.on && (<>
        {/* ★★★ b101-setup-parity DECODE EVERYTHING IN RANGE — the Setup page's box, here under the master switch and above
            the manual profiles, exactly where the page draws it (every radio but an Icom; not with a whole-radio mode). */}
        {!!p.rateOptions && p.driver !== 'icom' && (
          <BgInRangeSetup C={C} F={F} model={model} onChange={p.onChange} driver={p.driver} lockCentre={p.lockCentre} rate={p.rate}
            rateLock={!!p.rateLock} rateOptions={p.rateOptions} slots={slots} bench={p.bench ?? null} lat={p.lat} lon={p.lon} onPlan={setEvPlan} />)}
        {locked && (
          <Text style={hint}>{'This radio’s range is locked (' + (Math.max(0, p.lockCentre - half) / 1e6).toFixed(3) + '–'
            + ((p.lockCentre + half) / 1e6).toFixed(3) + ' MHz): background VFOs must sit inside it. ' + (model.lockedWait ? 'They decode once the last listener has left, and stop when anybody connects' : 'They decode all through their profile’s hours, listeners or not') + ' — the radio is never moved.'}</Text>
        )}
        {tiers ? (
          <Text style={hint}>On CPU-limited servers with a limited number of decoders, real listeners get decoder priority {'—'} the
            lowest VFO in this list pauses when a listener needs a decoder and resumes when one is free.</Text>
        ) : slots ? (
          <Text style={hint}>{'This server can run ' + slots + (slots === 1 ? ' decoder' : ' decoders') + ' at once — that’s the most VFOs a profile can have.'}</Text>
        ) : null}
        {model.profiles.map(profile)}
        {model.profiles.length > 0 && model.profiles[model.profiles.length - 1].from !== model.profiles[model.profiles.length - 1].to
          && model.profiles.length < caps.maxProfiles
          && link('Want to add another background decoding profile?', () => set((m) => { m.profiles.push(bgNewProfile()); }))}
        {model.profiles.length === 0 && link('+ Add a profile', () => set((m) => { m.profiles.push(bgNewProfile()); }))}
        {!!p.problem && <Text style={badHint}>{p.problem}</Text>}
      </>)}
      </>)}
      {/* ★★ V12 beta90 UNATTENDED SATELLITE PASSES — its own switch beside Background Decoding (the Setup page's block,
           the same words). The downlinks are the engine's (caps.satPasses); an older engine lists none → not drawn.
           Not on a locked range in this version: said, not greyed. */}
      {caps.satPasses && caps.satPasses.length > 0 && (<>
        <View style={[st.row, { justifyContent: 'space-between', marginTop: 10 }]}>
          <Text style={{ color: C.text, fontFamily: F, fontSize: 15, flex: 1 }}>Unattended satellite passes</Text>
          <Switch value={model.sat.on} onValueChange={(v) => set((m) => {
            m.sat.on = v;
            // ★★★ beta94 switched on with nothing chosen yet: Meteor ticked (the Setup page does the same)
            if (v && caps.satBoth && !m.sat.meteor && !m.sat.orbcomm && !m.sat.birds.length) m.sat.meteor = true; })}
            trackColor={{ false: C.trackOff, true: C.trackOn }} thumbColor={C.thumb} />
        </View>
        <Text style={hint}>When a satellite you tick below passes higher than</Text>
        <View style={[st.row, { flexWrap: 'wrap' }]}>
          {(BG_SAT_MIN_EL.includes(model.sat.minEl) ? BG_SAT_MIN_EL : [...BG_SAT_MIN_EL, model.sat.minEl].sort((a, b) => a - b)).map((e) =>
            <React.Fragment key={e}>{key(e + '\u00b0', () => set((m) => { m.sat.minEl = e; }), model.sat.minEl === e, !model.sat.on)}</React.Fragment>)}
        </View>
        <Text style={hint}>and nobody is listening, the radio follows it {'—'} tuned, Doppler-corrected and decoding {'—'} and what it
          decodes goes to the gallery. A pass waits until nobody has been connected for a while (the same wait a listener whose
          connection drops is given {'—'} up to a minute, or the time their place is kept), so a blink in somebody{'’'}s WiFi
          never loses them the radio. Background decoding, or a mode kept running, pauses for the pass and carries on when the
          satellite has set. The moment anybody connects, the pass is given up, a mode it paused comes straight back, and the
          radio is theirs.</Text>
        {/* ★★ beta95 WARN, DON'T BLOCK (Stuart 11-25): ADS-B kept running and the passes both run — the server pauses ADS-B
             for a pass and resumes it at LOS (the Setup page's spKeepNote, the same words). */}
        {!!p.keepSat && model.sat.on && (
          <Text style={[hint, { borderLeftWidth: 3, borderLeftColor: C.warn, paddingLeft: 8 }]}>{p.keepSat}</Text>
        )}
        {!p.keepSat && p.adsbKeeps && model.sat.on && (
          <Text style={[hint, { borderLeftWidth: 3, borderLeftColor: C.warn, paddingLeft: 8 }]}>ADS-B is kept running on
            this radio: a satellite pass takes the radio {'—'} ADS-B pauses for the pass, about 10{'–'}15 min, and resumes
            after. ORBCOMM sky-plot monitoring runs only beside a pass while ADS-B is kept running.</Text>
        )}
        {/* ★★★ beta94 THE TWO GROUPS + THEIR PRIORITY (Stuart 11-25; the Setup page's spGroups, the same words). Where one
             capture holds both (caps.satBoth) they run together and the priority is not drawn (AGENTS.md: no control that
             does nothing on this radio). An older engine (no satBoth) keeps the beta90 ticks. */}
        {caps.satBoth && (() => {
          const fits = bgSatBothFits(caps.satBoth, p.driver, p.rate);
          const both = model.sat.meteor && model.sat.orbcomm;
          const row = (label: string, what: string, v: boolean, f: (m: BgModel, v: boolean) => void) => (
            <View style={[st.row, { justifyContent: 'space-between', paddingLeft: 12 }]}>
              <Text style={{ color: model.sat.on ? C.text : C.textDim, fontFamily: F, fontSize: 13, flex: 1 }}>
                <Text style={{ fontWeight: '700' }}>{label}</Text>{' \u00b7 ' + what}</Text>
              <Switch value={v} disabled={!model.sat.on} onValueChange={(x) => set((m) => f(m, x))}
                trackColor={{ false: C.trackOff, true: C.trackOn }} thumbColor={C.thumb} />
            </View>);
          return (<>
            <Text style={[hint, { color: C.text }]}>Satellite passes</Text>
            {row('Meteor', 'weather pictures (LRPT) from every Meteor-M pass', model.sat.meteor, (m, x) => { m.sat.meteor = x; })}
            {row('ORBCOMM', 'the sky plot — where your aerial hears satellites, filled in whenever an ORBCOMM satellite is up (nearly always). Only each satellite\u2019s position and signal strength are logged, no messages, so it is light on the processor.',
                 model.sat.orbcomm, (m, x) => { m.sat.orbcomm = x; })}
            {both && fits !== false && <Text style={hint}>On this radio both run together: one capture holds the Meteor downlink and the whole ORBCOMM band, so the sky plot keeps filling right through every Meteor pass.</Text>}
            {both && fits === false && (<>
              <Text style={hint}>{'This radio\u2019s capture is too narrow to hold a Meteor pass and the ORBCOMM band at once'
                + (caps.satBoth!.narrow.includes(p.driver) ? '' : ' at its sample rate') + ' \u2014 the order below decides which runs.'}</Text>
              <View style={[st.row, { flexWrap: 'wrap', paddingLeft: 12 }]}>
                {key('Meteor first', () => set((m) => { m.sat.first = 'meteor'; }), model.sat.first === 'meteor', !model.sat.on)}
                {key('ORBCOMM first', () => set((m) => { m.sat.first = 'orbcomm'; }), model.sat.first === 'orbcomm', !model.sat.on)}
              </View>
              <Text style={hint}>{model.sat.first === 'orbcomm' ? 'ORBCOMM first: the sky plot is never interrupted for a pass.' : 'Meteor first: ORBCOMM pauses until the pass has set.'}</Text>
            </>)}
            <Text style={[hint, { color: C.text }]}>Other downlinks</Text>
          </>);
        })()}
        {caps.satPasses.filter((d) => !caps.satBoth || !bgSatIsMeteor(d)).map((d) => {
          const on = model.sat.birds.some((b) => b.norad === d.norad && b.label === d.label);
          return (
            <View key={d.norad + ':' + d.label} style={[st.row, { justifyContent: 'space-between', paddingLeft: 12 }]}>
              <Text style={{ color: model.sat.on ? C.text : C.textDim, fontFamily: F, fontSize: 13, flex: 1 }}>{d.name + ' \u00b7 ' + d.what}</Text>
              <Switch value={on} disabled={!model.sat.on}
                onValueChange={(v) => set((m) => {
                  m.sat.birds = m.sat.birds.filter((b) => !(b.norad === d.norad && b.label === d.label));
                  if (v) m.sat.birds.push({ norad: d.norad, label: d.label });
                })}
                trackColor={{ false: C.trackOff, true: C.trackOn }} thumbColor={C.thumb} />
            </View>
          );
        })}
        {/* ★★★ beta97 THE SATELLITE DIGITAL-MODE SKIMMER (the Setup page's spSkim / spSkimMode / spSkimIq, the same words):
             under its switch the speed and keep-the-IQ; on, it draws the transponder ticks on any radio */}
        {(caps.satXpdr ?? []).length > 0 && (<>
          <View style={[st.row, { justifyContent: 'space-between' }]}>
            <Text style={{ color: model.sat.on ? C.text : C.textDim, fontFamily: F, fontSize: 13, flex: 1 }}>
              <Text style={{ fontWeight: '700' }}>Skim transponder digital modes</Text>{' \u00b7 FT8 and FT4 decoded across the whole passband of each linear transponder ticked below, as each slot ends. Spots are tagged with the satellite and the pass, appear in the spots list and on the map, and are not sent to PSK Reporter.'}</Text>
            <Switch value={model.sat.skim} disabled={!model.sat.on} onValueChange={(x) => set((m) => { m.sat.skim = x; })}
              trackColor={{ false: C.trackOff, true: C.trackOn }} thumbColor={C.thumb} />
          </View>
          {model.sat.skim && (<>
            <Text style={hint}>Skimmer speed (here and in a listener{'\u2019'}s SATELLITE box):</Text>
            <View style={[st.row, { flexWrap: 'wrap', paddingLeft: 12 }]}>
              {key('Auto', () => set((m) => { m.sat.skimMode = 'auto'; }), model.sat.skimMode === 'auto', !model.sat.on)}
              {key('Live', () => set((m) => { m.sat.skimMode = 'live'; }), model.sat.skimMode === 'live', !model.sat.on)}
              {key('Catch-up', () => set((m) => { m.sat.skimMode = 'catchup'; }), model.sat.skimMode === 'catchup', !model.sat.on)}
            </View>
            <Text style={hint}>{model.sat.skimMode === 'auto' ? 'Auto: the benchmark decides. ' : ''}Live decodes every window as each slot ends; catch-up queues what it cannot decode in time (bounded by this machine{'\u2019'}s memory {'\u2014'} the oldest goes first) and works it off during and after the pass. A listener can always switch SKIM on in the SATELLITE box.</Text>
            <View style={[st.row, { justifyContent: 'space-between', paddingLeft: 12 }]}>
              <Text style={{ color: model.sat.on ? C.text : C.textDim, fontFamily: F, fontSize: 13, flex: 1 }}>Keep the corrected IQ of each skimmed pass (a WAV in the gallery with the Doppler already taken out, up to 64 MB or a quarter of the gallery{'\u2019'}s size), to skim again or share</Text>
              <Switch value={model.sat.skimIq} disabled={!model.sat.on} onValueChange={(x) => set((m) => { m.sat.skimIq = x; })}
                trackColor={{ false: C.trackOff, true: C.trackOn }} thumbColor={C.thumb} />
            </View>
          </>)}
        </>)}
        {/* ★★★ beta96 SINGLE MODE: SATELLITES — linear transponders: for the pass every listener has their own VFO across the
             passband with their own AUTO DOPPLER (the Setup page's spXpdr, the same words). ★★★ beta97 also wherever the skimmer is on. */}
        {(!!p.satSingle || model.sat.skim) && (caps.satXpdr ?? []).length > 0 && (<>
          <Text style={[hint, { color: C.text }]}>{p.satSingle
            ? 'Linear transponders \u2014 for the pass every listener gets their own VFO across the passband, SSB or CW, with their own AUTO DOPPLER; at loss of signal everyone is back to watching.'
            : 'Linear transponders \u2014 when one ticked here passes, the radio follows it and the skimmer decodes FT8 and FT4 across its passband.'}</Text>
          {caps.satXpdr.map((d) => {
            const on = model.sat.birds.some((b) => b.norad === d.norad && b.label === d.label);
            return (
              <View key={'x' + d.norad + ':' + d.label} style={[st.row, { justifyContent: 'space-between', paddingLeft: 12 }]}>
                <Text style={{ color: model.sat.on ? C.text : C.textDim, fontFamily: F, fontSize: 13, flex: 1 }}>{d.name + ' \u00b7 ' + d.label + ' \u00b7 ' + d.what}</Text>
                <Switch value={on} disabled={!model.sat.on}
                  onValueChange={(v) => set((m) => {
                    m.sat.birds = m.sat.birds.filter((b) => !(b.norad === d.norad && b.label === d.label));
                    if (v) m.sat.birds.push({ norad: d.norad, label: d.label });
                  })}
                  trackColor={{ false: C.trackOff, true: C.trackOn }} thumbColor={C.thumb} />
              </View>
            );
          })}
        </>)}
        {locked && <Text style={hint}>This radio{'’'}s range is locked, so passes are not followed on it in this version (a pass has to move the radio).</Text>}
      </>)}
    </View>
  );
}

const st = StyleSheet.create({
  row: { flexDirection: 'row', alignItems: 'center', gap: 8 },
  card: { borderWidth: 1, borderRadius: 10, padding: 12, gap: 8, marginTop: 6 },
  vfo: { borderTopWidth: 1, paddingTop: 8, gap: 6 },
  chip: { borderWidth: 1, borderRadius: 14, paddingHorizontal: 10, paddingVertical: 6 },
  opt: { borderWidth: 1, borderRadius: 8, paddingHorizontal: 12, paddingVertical: 10, flexDirection: 'row', justifyContent: 'space-between', alignItems: 'center' },
  input: { borderWidth: 1, borderRadius: 8, paddingHorizontal: 10, paddingVertical: 8, fontSize: 15 },
  hint: { fontSize: 11.5, lineHeight: 16 },
});
