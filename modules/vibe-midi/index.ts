/**
 * ★★ beta98 VibeMidi — the app's MIDI ports (CoreMIDI on iPhone / iPad / Mac; android.media.midi on Android). This module
 * only REPORTS what a controller sends and SENDS what it is given; every mapping decision is the shared engine's
 * (src/utils/controllers/, driven by src/services/appControllers.ts) — the same as the web page's.
 *
 *   start()                 open every source / device and keep watching for new ones (nothing runs before this)
 *   stop()
 *   send(device, bytes)     to that device's output (lights, a screen's SysEx); false if it has none
 *   devices()               the controllers seen now
 *   events  onMidi { device, data: number[] }    one MIDI 1.0 message
 *           onDevices { devices: { name, input, output }[] }
 *
 * ★ Optional: a build without the native side (Expo Go, the web) has no module — requireOptionalNativeModule returns
 *   null and the Controllers card says MIDI is not available here, drawing no MIDI control.
 */
import { requireOptionalNativeModule } from 'expo';

export interface MidiDeviceInfo { name: string; input: boolean; output: boolean }
export interface VibeMidiNative {
  start(): void;
  stop(): void;
  send(device: string, bytes: number[]): boolean;
  devices(): MidiDeviceInfo[];
  /** Android: 'ok' | 'undeclared' | 'denied' | 'off' | 'none'; iOS / Mac: 'native' (paired BLE MIDI is a CoreMIDI source). */
  bluetoothState?(): string;
  /** Android: open every PAIRED BLE-MIDI device; how many. */
  openBluetooth?(): number;
  addListener(event: 'onMidi', f: (e: { device: string; data: number[] }) => void): { remove(): void };
  addListener(event: 'onDevices', f: (e: { devices: MidiDeviceInfo[] }) => void): { remove(): void };
}

const VibeMidi = requireOptionalNativeModule<VibeMidiNative & any>('VibeMidi') as VibeMidiNative | null;
export default VibeMidi;
