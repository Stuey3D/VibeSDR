/**
 * ★★ 12-12 the TEF screen's stereo rings, as the web lights them (src/utils/tefStereo.ts): the native side / middle
 * measure ("VibeAudioSide", VibePowerModule.swift sideFeed / VibeAudioAnalyser.kt) runs only while this is mounted with
 * `active`, the app in the foreground. An older native build without setStereoMeter: no measure, the pilot's word alone.
 */
import { useEffect, useRef, useState } from 'react';
import { AppState, NativeEventEmitter, NativeModules } from 'react-native';
import { stereoMeterFeed, stereoMeterInit, stereoMeterRetune, tefScreenStereo } from '../utils/tefStereo';

export function useMeasuredStereo(o: { active: boolean; freqHz: number; fm: boolean; forcedMono: boolean; vibeTef: boolean;
                                        pilot: boolean; carrier: boolean }): boolean {
  const meter = useRef(stereoMeterInit());
  const [, bump] = useState(0);
  // ★ the screen re-renders only when the LIGHT changes — never once a second for nothing (TunerScreen is big)
  const props = useRef(o); props.current = o;
  const shown = useRef(false);
  const lit = () => tefScreenStereo({ ...props.current, meter: meter.current, now: Date.now() });
  const recheck = () => { if (lit() !== shown.current) bump((n) => n + 1); };
  // a retune forgets the last station's stereo at once
  const lastFreq = useRef(o.freqHz);
  if (lastFreq.current !== o.freqHz) { lastFreq.current = o.freqHz; stereoMeterRetune(meter.current); }

  const measure = o.active && o.vibeTef && o.fm && !o.forcedMono;
  useEffect(() => {
    if (!measure) return;
    const mod = NativeModules.VibePowerModule as { setStereoMeter?: (on: boolean) => void } | undefined;
    if (!mod?.setStereoMeter) return;
    const em = new NativeEventEmitter(NativeModules.VibePowerModule);
    const sub = em.addListener('VibeAudioSide', (b: { sd?: number }) => {
      if (stereoMeterFeed(meter.current, typeof b?.sd === 'number' ? b.sd : -200, Date.now())) recheck();
    });
    const set = (on: boolean) => mod.setStereoMeter!(on);
    set(AppState.currentState === 'active');
    const app = AppState.addEventListener('change', (s) => set(s === 'active'));
    // the "no audio measured for 3 s → the pilot's word" edge is a matter of time, not of an event: look once a second
    const t = setInterval(recheck, 1000);
    return () => { clearInterval(t); sub.remove(); app.remove(); set(false); };
  }, [measure]);   // eslint-disable-line react-hooks/exhaustive-deps

  shown.current = lit();
  return shown.current;
}
