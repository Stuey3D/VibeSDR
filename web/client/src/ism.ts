/* ism.ts — V12 ISM mode in the web client (docs/v12/ISM-DECODER.md): the report's types, the live device list (newest
 * first, one line per device, a filter by kind, last-heard times, units), and the box that shows it over the lower part
 * of the waterfall. The waterfall stays live above it — the bursts on it are half of what the mode is for.
 *
 * ★★★ PRIVACY IS THE SERVER'S (vibe_ism_service.h): a TPMS, a key fob or a fixed-code remote arrives already as
 *     "TPMS #2" — no ID, no code. Nothing here could show one; nothing here tries.
 * ★ The server's `line` is metric with PSI for tyres. A listener who picks mph or kPa/bar gets the line rebuilt here from
 *   the numeric fields (ismLine) — one rule, the same order as the server's readable(). */

import { meshSuspectWords, meshMarkSuspects } from '../../../src/utils/meshPlausible';
import { ISM_CARD_ROWS, ismCardNotListed, ismWithNotListed, ismNotListed, ismMergeCeiling } from '../../../src/utils/ismCaps';   // ★★★ 12-14 the caps, one rule with the app
import { snrChipHtml, ismSnrMode, loraSnrMode } from '../../../src/utils/snrColour';   // ★ beta96 the colour-coded SNR per message
import { meshName, meshPlausible, meshKm, meshDist, meshRelays, meshRoute, meshFurthest, meshFarText, meshHopsForRule, meshRouteButtonHtml, meshSortRows, meshHeardBy, meshNodeLines, meshNbrs, meshIsDirect, type MeshNbr,
         type MeshKnown, type MeshRoute, type MeshSort } from '../../../src/utils/meshRoute';
// ★★ b101 web trim: the report's types and its sanitiser live in ismWire.ts — the spectrum socket needs them on every visit,
//    the rest of this file (the ISM box, the lists, the map's cards) only once ISM or a mesh map is opened (main.ts ismMod).
export * from './ismWire';
import { ismSanitise, LORA_KINDS, NODE_TYPES, ISM_UNITS_EVENT, type IsmDevice, type IsmMsg, type IsmLora, type IsmRecord, type IsmBand,
         type IsmUnk, type IsmSteady, type IsmReport, type IsmUnits } from './ismWire';


/** The kinds the filter offers, in this order (Stuart's list). */
export const ISM_KINDS: Array<{ id: string; label: string }> = [
  { id: 'all', label: 'ALL' }, { id: 'weather', label: 'WEATHER' }, { id: 'tpms', label: 'TPMS' },
  { id: 'sensor', label: 'SENSOR' }, { id: 'doorbell', label: 'DOORBELL' }, { id: 'security', label: 'ALARM' }, { id: 'energy', label: 'ENERGY' },
  { id: 'keyfob', label: 'KEY FOB' }, { id: 'meter', label: 'METER' },
  // ★ V12 LoRa (868 / 433 / 915 bands): the mesh networks, LoRaWAN (with any LoRa frame we cannot name), the public messages
  { id: 'meshtastic', label: 'MESHTASTIC' }, { id: 'meshcore', label: 'MESHCORE' }, { id: 'lorawan', label: 'LORAWAN' },
  // ★ V12 2026-11-16: the amateur LoRa networks and FANET's paragliders (vibe_lora_ham.h)
  { id: 'loraaprs', label: 'LORA APRS' }, { id: 'meshcom', label: 'MESHCOM' }, { id: 'fanet', label: 'FANET' },
  { id: 'msgs', label: 'MESSAGES' },
  // ★ beta94 (Stuart 11-24, "65 bursts (65 unidentified)" on 868): what was heard but not named, described, and the carriers
  { id: 'unk', label: 'UNIDENTIFIED' },
];

/** ★ beta94 a rate as people say it: "1.0 kbit/s", "4.8 kBd", "512 bit/s" — bits for PWM / PPM (a bit a mark), BAUD for
 *  NRZ / Manchester (the shortest run's rate: NRZ's bit rate, twice a Manchester signal's). */
export function ismRateText(u: { rate?: number; code?: string }): string {
  if (!u.rate || !(u.rate > 0)) return '';
  const unit = u.code === 'NRZ/Manchester' ? 'Bd' : 'bit/s';
  return u.rate >= 1000 ? `${(u.rate / 1000).toFixed(1)} k${unit}` : `${Math.round(u.rate)} ${unit}`;
}
/** ★ beta94 one unidentified burst: "OOK · PWM · 1.0 kbit/s · 64 pulses · 63 ms · 434.040 MHz · −10 dBFS". The app says
 *  it in the same words (src/services/ism.ts). */
export function ismUnkLine(u: IsmUnk): string {
  const p: string[] = [u.mod === 'FSK' && u.dev ? `FSK ±${(u.dev / 1e3).toFixed(0)} kHz` : u.mod];
  if (u.code) p.push(u.code);
  const r = ismRateText(u); if (r) p.push(r);
  if (u.n) p.push(`${u.n} ${u.mod === 'FSK' ? (u.n === 1 ? 'high tone' : 'high tones') : (u.n === 1 ? 'pulse' : 'pulses')}`);
  p.push(`${u.ms < 10 ? u.ms.toFixed(1) : Math.round(u.ms)} ms`);
  p.push(`${(u.hz / 1e6).toFixed(3)} MHz`);
  p.push(`${Math.round(u.lvl)} dBFS${u.clipped ? ' (clipped)' : ''}`);
  return p.join(' · ');
}
/** ★ beta94 a steady carrier: "868.100 MHz · steady carrier · −31 dBFS · drifting 868.095–868.112 MHz". */
export function ismSteadyLine(c: IsmSteady): string {
  const drift = c.hi - c.lo >= 2000 ? ` · drifting ${(c.lo / 1e6).toFixed(3)}–${(c.hi / 1e6).toFixed(3)} MHz` : '';
  return `${(c.hz / 1e6).toFixed(3)} MHz · steady carrier · ${Math.round(c.lvl)} dBFS${drift} · probably local interference, not a device`;
}
/** ★ beta94 THE ISM AUTO CHIP — the AGC chip's words while ISM's own gain rule holds the radio (VibeAGC is off there, so
 *  the AGC chip used to go BLANK — Stuart 11-24 on the Sony read it as "VibeAGC not reporting"). "ISM AUTO 29.7 dB ·
 *  pk −8.1 dBFS", near full scale "· 3.0% NEAR FULL SCALE"; a gain a listener set by hand "ISM GAIN 29.7 dB (manual)".
 *  ★ Only where ISM's rule runs: the report carries `gain` only when the radio has a gain list for it to walk (RTL, RSP,
 *    Airspy R2 / Mini…); an HF+ reaches no ISM band at all. No gain on the report → '' (the chip says nothing). */
export function ismGainChip(r: IsmReport | null): string {
  if (!r || r.gain === undefined || !(r.gain >= 0)) return '';
  const head = r.gainAuto === 1 ? `ISM AUTO ${r.gain.toFixed(1)} dB` : `ISM GAIN ${r.gain.toFixed(1)} dB (manual)`;
  const pk = r.clipPct !== undefined && r.clipPct >= 1 ? ` · ${r.clipPct.toFixed(1)}% NEAR FULL SCALE`
    : r.peak !== undefined && r.peak > -90 ? ` · pk ${r.peak.toFixed(1)} dBFS` : '';
  return head + pk;
}
/** ★ V12 LoRa: does this row go on the map? */
export function ismOnMap(d: IsmDevice): boolean { return d.lat !== undefined && d.lon !== undefined; }
/** ★★ beta96 a mesh node's fix `km` from the receiver is believable for its hop count (meshPlausible; first-hand at least
 *  once = one hop of air). Other kinds: no rule here. */
export function ismPlausibleAt(d: IsmDevice, km: number): boolean {
  if (d.kind !== 'meshcore' && d.kind !== 'meshtastic') return true;
  return meshPlausible(km, meshHopsForRule(d));
}
/** ★★ beta96 PLOTTED: a position, and (the receiver's known) a believable one — a bad fix is never drawn (AIS's rule). */
export function ismPlotted(d: IsmDevice, rx: { lat: number; lon: number } | null): boolean {
  return ismOnMap(d) && (!rx || ismPlausibleAt(d, meshKm(rx, d.lat as number, d.lon as number)));
}
/** ★★ beta96 the repeaters and room servers a route may place (MeshCore ids, plotted positions; never a companion). */
export function ismRouteKnown(devs: readonly IsmDevice[], rx: { lat: number; lon: number } | null): MeshKnown[] {
  const out: MeshKnown[] = [];
  for (const d of devs) {
    if (d.kind !== 'meshcore' || !d.node || !/^[0-9a-fA-F]{2,16}$/.test(d.node) || !ismPlotted(d, rx)) continue;
    const t = ismNodeType(d);
    if (t !== 'repeater' && t !== 'room') continue;
    out.push({ id: d.node.toLowerCase(), name: ismMapLabel(d), lat: d.lat as number, lon: d.lon as number,
               seen: Number.isFinite(d.seen) ? d.seen : undefined, direct: meshIsDirect(d) });   // ★★ beta98 the solver prefers the recent / first-hand
  }
  return out;
}
/** ★★ (Stuart 11-27) mark each mesh node whose reported position looks wrong for its route (meshPlausible.ts): `_sus`
 *  for the badge, the card and the furthest, `_nofit` so FIT / AUTO never frame it. Run before the status / rows. */
export function ismMarkSuspects(devs: readonly IsmDevice[], known: readonly MeshKnown[], rx: { lat: number; lon: number } | null): void {
  meshMarkSuspects(devs, known, rx);   // ★★★ 12-14 one function with the app (meshPlausible.ts)
}
/** ★★ beta96 a node's route on the map (meshRoute), or null — only MeshCore nodes carry one. */
export function ismRouteOf(d: IsmDevice, known: readonly MeshKnown[], rx: { lat: number; lon: number } | null): MeshRoute | null {
  if (d.kind !== 'meshcore' || !ismOnMap(d)) return null;
  // ★★★ beta98 (Stuart 11-29) a REPEATER / room server shows who heard it first-hand (HEARD BY) — not its advert's route
  const t = ismNodeType(d);
  //     ★★★ b98-2 AND the one likely route its newest advert took here (Stuart 11-29 "yes if possible"), drawn with it
  if (t === 'repeater' || t === 'room') return meshNodeLines(
    meshHeardBy({ lat: d.lat as number, lon: d.lon as number, node: d.node, nbrs: d.nbrs, dirN: d.dirN, relays: d.relays, direct: meshIsDirect(d) }, known, rx),
    meshRoute({ lat: d.lat as number, lon: d.lon as number, relays: d.relays, node: d.node, trusted: !(d as { _sus?: unknown })._sus }, known, rx));
  // ★★ beta98 ONE likely chain; a suspect position is not believed by the solver
  return meshRoute({ lat: d.lat as number, lon: d.lon as number, relays: d.relays, node: d.node, trusted: !(d as { _sus?: unknown })._sus }, known, rx);
}
/** The network's name as the list says it. */
export function ismNetName(kind: string): string {
  return kind === 'meshtastic' ? 'Meshtastic' : kind === 'meshcore' ? 'MeshCore' : kind === 'lorawan' ? 'LoRaWAN'
    : kind === 'loraaprs' ? 'LoRa APRS' : kind === 'meshcom' ? 'MeshCom' : kind === 'fanet' ? 'FANET' : 'LoRa';
}

/** ★ A LoRa row's detail (the hover / tap): the radio side, then what the node published, then its recent public messages. */
export function ismLoraDetail(d: IsmDevice, rx?: { lat: number; lon: number } | null, withMsgs = true, miles = false): string[] {
  const out: string[] = [];
  const head: string[] = [`${(d.freq / 1e6).toFixed(3)} MHz`];
  if (d.sf) head.push(`SF${d.sf}`);
  if (d.bw) head.push(`${d.bw >= 1e5 ? Math.round(d.bw / 1e3) : (d.bw / 1e3).toFixed(1)} kHz`);
  if (d.cr) head.push(`CR 4/${4 + d.cr}`);
  head.push(`SNR ${d.snr.toFixed(1)} dB`);
  if (d.hops !== undefined) head.push(d.hops === 0 ? 'heard first-hand' : `${d.hops} ${d.hops === 1 ? 'hop' : 'hops'}${d.direct === 1 ? ' (also heard first-hand)' : ''}`);
  out.push(head.join(' · '));
  const me: string[] = [];
  if (d.node) me.push(d.kind === 'lorawan' ? `DevAddr ${d.node}` : d.kind === 'meshcore' ? `key ${d.node}…` : d.node);
  if (d.hw) me.push(d.hw);
  if (d.role) me.push(d.role);
  if (d.chan) me.push(`channel ${d.chan}`);
  if (d.net) me.push(d.net);
  if (d.battPct !== undefined) me.push(d.battPct > 100 ? 'powered' : `battery ${d.battPct} %`);
  if (d.volt !== undefined) me.push(`${d.volt.toFixed(2)} V`);
  if (d.chUtil !== undefined) me.push(`channel use ${d.chUtil.toFixed(0)} %`);
  // ★ V12 LoRa-APRS / FANET / MeshCom: how it is moving, a weather station's wind, the digipeaters it came by
  if (d.speed !== undefined && d.speed >= 1) me.push(`${Math.round(d.speed)} km/h${d.course !== undefined ? ' ' + compass(d.course) : ''}`);
  if (d.climb !== undefined && Math.abs(d.climb) >= 0.1) me.push(`${d.climb > 0 ? '+' : ''}${d.climb.toFixed(1)} m/s`);
  if (d.kind === 'fanet' && d.wind !== undefined) me.push(`wind ${Math.round(d.wind)} km/h${d.dir !== undefined ? ' from ' + Math.round(d.dir) + '°' : ''}`);
  if (d.path) me.push(`via ${d.path}`);
  if (me.length) out.push(me.join(' · '));
  if (d.lat !== undefined && d.lon !== undefined) {
    let p = `${d.lat.toFixed(4)}, ${d.lon.toFixed(4)}`;
    if (d.alt !== undefined) p += ` · ${Math.round(d.alt)} m`;
    if (rx) { const k = rangeKm(rx, d.lat, d.lon); p += ` · ${meshDist(k.km, miles)} ${compass(k.brg)}`; if (!ismPlausibleAt(d, k.km)) p += ' · position implausible (not plotted)'; }
    if (d.approx) p += d.kind === 'fanet' ? ' · approximate (~1 km): the pilot has not chosen public tracking' : ' · approximate (~1 km): a companion node is a person';
    else if (d.prec && d.prec < 32) p += ' · position deliberately approximate';
    out.push(p);
  }
  if (d.kind === 'lorawan') out.push('Payload encrypted by the network — its length is shown, never its bytes.');
  if (d.priv && !d.msgs) out.push(d.kind === 'meshtastic' ? 'Heard on a private channel — only its header is shown.' : 'Encrypted traffic — only headers are shown.');
  if (withMsgs) for (const m of d.msgs ?? []) out.push(`${ismAgo(m.ago)} ago${m.from ? ' · ' + m.from : ''}: “${m.text}”`);
  return out;
}
/** Range and bearing from the receiver (great circle). */
export function rangeKm(rx: { lat: number; lon: number }, lat: number, lon: number): { km: number; brg: number } {
  const r = Math.PI / 180, p1 = rx.lat * r, p2 = lat * r, dl = (lon - rx.lon) * r;
  const a = Math.sin((p2 - p1) / 2) ** 2 + Math.cos(p1) * Math.cos(p2) * Math.sin(dl / 2) ** 2;
  const km = 12742 * Math.asin(Math.min(1, Math.sqrt(a)));
  const brg = (Math.atan2(Math.sin(dl) * Math.cos(p2), Math.cos(p1) * Math.sin(p2) - Math.sin(p1) * Math.cos(p2) * Math.cos(dl)) / r + 360) % 360;
  return { km, brg };
}

/** ★ A meter's detail (the hover / tap): the mode heard, the frequency, the signal, the reception, the access number, how
 *  long the encrypted part was, the route, and its readings. One string per line. */
export function ismMeterDetail(d: IsmDevice): string[] {
  const out: string[] = [];
  const head: string[] = [];
  if (d.wm) head.push(d.wm);
  head.push(`${(d.freq / 1e6).toFixed(3)} MHz`);
  head.push(`${Math.round(d.snr)} dB over the noise`);
  if (d.rx !== undefined) head.push(`heard ${Math.round(d.rx)} %`);
  if (d.acc !== undefined) head.push(`access number ${d.acc}`);
  out.push(head.join(' · '));
  const sec: string[] = [];
  if (d.secText) sec.push(d.secText);
  if (d.encBlocks) sec.push(`${d.encBlocks} ${d.encBlocks === 1 ? 'block' : 'blocks'}`);
  if (d.encLen && d.sec !== 0) sec.push(`${d.encLen} bytes`);
  if (d.auth) sec.push('authenticated');
  if (d.via) sec.push(`via ${d.via}`);
  if (d.damaged) sec.push('last frame damaged');
  if (sec.length) out.push(sec.join(' · '));
  for (const r of d.records ?? []) {
    const val = r.t ?? (r.v !== undefined ? `${r.v}${r.u ? ' ' + r.u : ''}` : '—');
    const when = r.st ? ` (stored ${r.st})` : '';
    const fn = r.fn && r.fn !== 'inst' ? ` ${r.fn}` : '';
    out.push(`${r.q}${fn}: ${val}${when}${r.qual ? ' (qualified)' : ''}`);
  }
  return out;
}

const COMPASS = ['N', 'NNE', 'NE', 'ENE', 'E', 'ESE', 'SE', 'SSE', 'S', 'SSW', 'SW', 'WSW', 'W', 'WNW', 'NW', 'NNW'];
export function compass(deg: number): string { return COMPASS[Math.floor((((deg % 360) + 360 + 11.25) % 360) / 22.5) & 15]; }

/** The readable line in the listener's units — the server's readable() order exactly. With the defaults (km/h, PSI) it
 *  is the server's own line, which is used as sent. */
export function ismLine(d: IsmDevice, u: IsmUnits): string {
  if (!u.mph && u.pressure === 'psi') return d.line;
  if (d.kind === 'meter' || LORA_KINDS.includes(d.kind)) return d.line;   // ★ a meter's / a LoRa row's line has no unit choice
  const secret = d.kind === 'tpms' || d.kind === 'keyfob' || d.kind === 'doorbell' || d.kind === 'suspectfob' || d.kind === 'security';
  const p: string[] = [d.name];
  if (secret && d.kind === 'tpms' && d.model) p.push(d.model);
  if (secret && d.kind === 'keyfob' && d.make) p.push(d.make);
  // ★ V12 2026-11-11: a NAMED remote or alarm sensor says what it is (server readable(): "Alarm sensor #3 · Interlogix motion")
  if (secret && (d.kind === 'security' || d.kind === 'doorbell') && d.make && d.make !== 'Fixed-code')
    p.push(!d.model || d.model === 'Doorbell / remote' ? d.make : `${d.make} ${d.model}`);
  if (d.kind === 'tpms' && d.kpa !== undefined)
    p.push(u.pressure === 'kpa' ? `${Math.round(d.kpa)} kPa` : u.pressure === 'bar' ? `${(d.kpa / 100).toFixed(2)} bar` : `${Math.round(d.kpa * 0.1450377)} PSI`);
  if (d.temp !== undefined) p.push(`${d.kind === 'tpms' ? Math.round(d.temp) : d.temp.toFixed(1)} °C`);
  if (d.hum !== undefined) p.push(`${Math.round(d.hum)} % RH`);
  const sp = (kmh: number) => (u.mph ? `${Math.round(kmh / 1.609344)} mph` : `${Math.round(kmh)} km/h`);
  if (d.wind !== undefined) p.push(`wind ${sp(d.wind)}${d.dir !== undefined ? ' ' + compass(d.dir) : ''}`);
  if (d.gust !== undefined) p.push(`gust ${sp(d.gust)}`);
  // ★ rain since the server first heard the gauge (its own figure is a running total since new batteries); an older
  //   server sends only the total
  if (d.rainNew !== undefined) p.push(`rain ${d.rainNew.toFixed(1)} mm since listening`);
  else if (d.rain !== undefined) p.push(`rain ${d.rain.toFixed(1)} mm`);
  if (d.rainRate !== undefined && d.rainRate > 0) p.push(`${d.rainRate.toFixed(1)} mm/h`);
  if (d.uv !== undefined) p.push(`UV ${Math.round(d.uv)}`);
  if (d.baro !== undefined) p.push(`${Math.round(d.baro)} hPa`);
  if (d.watts !== undefined) p.push(d.watts >= 1000 ? `${(d.watts / 1000).toFixed(2)} kW` : `${Math.round(d.watts)} W`);
  if (d.kind === 'keyfob' || d.kind === 'doorbell' || d.kind === 'suspectfob') p.push(d.button ? `button ${d.button}` : d.note === 'learn' ? 'learn' : 'button press');
  if (d.extra) p.push(d.extra);
  if (d.batt === 1) p.push('battery OK'); else if (d.batt === 0) p.push('battery low');
  if (!secret && d.ch !== undefined) p.push(`ch ${d.ch}`);
  return p.join(' · ');
}

/** ★ V12: the report as it stands `sec` seconds after it arrived — every "last heard" aged by that much. A busy 868 band
 *  (many meters) is sent every 5 s rather than every second (local_sdr_shim.cpp ismTick), so the list ages itself. */
export function ismAged(r: IsmReport, sec: number): IsmReport {
  if (!(sec > 0)) return r;
  return { ...r, devices: r.devices.map((d) => ({ ...d, seen: d.seen + sec })),
           ...(r.unk ? { unk: r.unk.map((u) => ({ ...u, ago: u.ago + sec })) } : {}),
           ...(r.steady ? { steady: r.steady.map((c) => ({ ...c, age: c.age + sec })) } : {}) };
}

/** "now", "12 s", "3 min", "1 h 5 min" — how long since the device was last heard. */
export function ismAgo(sec: number): string {
  if (!(sec >= 0) || sec < 2) return 'now';
  if (sec < 60) return `${Math.round(sec)} s`;
  if (sec < 3600) return `${Math.round(sec / 60)} min`;
  const h = Math.floor(sec / 3600), m = Math.round((sec % 3600) / 60);
  return m ? `${h} h ${m} min` : `${h} h`;
}

/** The status line: "433.92 MHz ISM · 6 devices · 41 bursts (3 unidentified) · gain 33.8 dB auto · capture 100 %". */
export function ismStatus(r: IsmReport): string {
  const parts: string[] = [];
  parts.push(r.custom ? `${(r.centre / 1e6).toFixed(3)} MHz` : (r.bandName || 'ISM'));
  parts.push(`${r.devices.length} ${r.devices.length === 1 ? 'device' : 'devices'}`);
  if (r.meters) parts.push(`${r.meters} ${r.meters === 1 ? 'meter' : 'meters'}`);
  if (r.wmGap === 1 && r.rate) parts.push(`868.95 not covered at ${(r.rate / 1e6).toFixed(r.rate % 1e6 ? 1 : 0)} MS/s`);
  // ★ beta94: carriers are not unidentified bursts — said apart
  if (r.bursts !== undefined) {
    const sub = [r.unknown ? `${r.unknown} unidentified` : '', r.steadyN ? `${r.steadyN} carrier${r.steadyN === 1 ? '' : 's'}` : ''].filter(Boolean).join(', ');
    parts.push(`${r.bursts} bursts${sub ? ` (${sub})` : ''}`);
  }
  // ★ V12 LoRa: frames decoded, and how many of the band's LoRa channels this capture holds
  //   ★ V12 2026-11-12 + the channels FOUND ON AIR (vibe_lora_discover.h), and any the CPU budget holds back — said honestly
  if (r.lora) parts.push(`LoRa ${r.lora.frames} ${r.lora.frames === 1 ? 'frame' : 'frames'} · ${r.lora.chans} of ${r.lora.plan} channels`
    + (r.lora.found ? ` + ${r.lora.found} found on air` : '')
    + (r.lora.foundKnown > r.lora.found ? ` (${r.lora.foundKnown - r.lora.found} more found, waiting for CPU)` : ''));
  /* ★ THE GAIN ISM IS ACTUALLY USING (Stuart, 2026-10-25: "the gain is indicating 0dB but I know that not to be the case").
   *  ISM sets the radio's gain itself (vibe_ism_service.h GainRule: 60 % up the radio's own list, down only on clipping)
   *  and the dongle AGC off, so the ordinary gain readout has nothing true to say — the report's `gain` is the figure. */
  if (r.gain !== undefined && r.gain >= 0) parts.push(`gain ${r.gain.toFixed(1)} dB${r.gainAuto === 1 ? ' auto' : ''}`);
  if (r.capture !== undefined && r.capture >= 0) parts.push(`capture ${r.capture} %`);
  return parts.join(' · ');
}

function esc(s: string): string { return s.replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c] as string)); }

/** ★★ THE BAND A READING WAS HEARD ON (Stuart, 2026-11-14: "a column next to the reading to show the band the signal was
 *  received on … 3sec ago | 868 | Meshcore Message"). The radio's own ISM band nearest the reading's frequency (within
 *  2 MHz — MeshCore on 869.618 is the 868 band), else its whole MHz. Same rule in the app (src/services/ism.ts) and the
 *  R36S (handheld-ui). */
export function ismBandLabel(freq: number | undefined, bands: IsmBand[]): string {
  if (!freq || !(freq > 0)) return '';
  let best: IsmBand | null = null, bd = 2e6;
  for (const b of bands) { const d = Math.abs(b.hz - freq); if (d <= bd) { bd = d; best = b; } }
  return best ? best.id : String(Math.round(freq / 1e6));
}

/** The list's HTML: newest first (the server's order), filtered by kind. */
/** ★★ 12-12 THE ISM BOX'S PAGES (Stuart 12-12: "scroll 100 then the rest are pages" — ~964 rows redrawn each second
 *  lagged; the app's IsmPanel does the same, src/services/ism.ts ISM_PAGE_ROWS) */
export const ISM_PAGE_ROWS = 100;
export function ismListHtml(r: IsmReport, filter: string, u: IsmUnits, openKey = '', rx: { lat: number; lon: number } | null = null,
                            bands: IsmBand[] = [], page = 0): string {
  if (filter === 'msgs') return ismMsgsHtml(r, bands);
  if (filter === 'unk') return ismUnkHtml(r, bands);
  // ★ KEY FOB shows the suspected ones too (vibe_ism_service.h FobWatch): a car key we cannot name is still a key fob;
  //   LORAWAN shows the LoRa frames we cannot name as well
  const rows = r.devices.filter((d) => filter === 'all' || d.kind === filter || (filter === 'keyfob' && d.kind === 'suspectfob')
                                        || (filter === 'lorawan' && d.kind === 'lora'));
  if (!rows.length) return `<div class="ismEmpty">${esc(ismEmptyText(filter))}</div>`;
  const pages = Math.max(1, Math.ceil(rows.length / ISM_PAGE_ROWS)), pg = Math.max(0, Math.min(pages - 1, page));
  const from = pg * ISM_PAGE_ROWS, to = Math.min(rows.length, from + ISM_PAGE_ROWS);
  const pager = pages > 1
    ? `<div class="ismPager"><button data-pg="-1"${pg === 0 ? ' disabled' : ''} aria-label="Previous page">\u2039 PREV</button>`
      + `<span>${from + 1}\u2013${to} of ${rows.length} \u00b7 page ${pg + 1} of ${pages}</span>`
      + `<button data-pg="1"${pg >= pages - 1 ? ' disabled' : ''} aria-label="Next page">NEXT \u203a</button></div>` : '';
  return rows.slice(from, to).map((d) => {
    const mhz = (d.freq / 1e6).toFixed(3);
    const heard = `heard ${d.count} ${d.count === 1 ? 'time' : 'times'}`;
    // ★ a meter's detail is its hover AND, on a tap (touch has no hover), a block under its row
    const detail = d.kind === 'meter' ? ismMeterDetail(d) : LORA_KINDS.includes(d.kind) ? ismLoraDetail(d, rx, true, u.mph) : [];
    const tip = detail.length ? [...detail, heard].join('\n') : `${mhz} MHz · ${d.snr.toFixed(0)} dB over the noise · ${heard}`;
    const open = detail.length && openKey === d.key;
    return `<div class="ismRow k-${esc(d.kind)}${detail.length ? ' ismTap' : ''}" data-key="${esc(d.key)}" title="${esc(tip)}">`
         + `<span class="ismAgo">${esc(ismAgo(d.seen))}</span><span class="ismBand">${esc(ismBandLabel(d.freq, bands))}</span>`
         + `<span class="ismTxt">${ismPosLinked(d, esc(ismLine(d, u)))}`
         + (open ? `<span class="ismDetail">${detail.map(esc).join('<br>')}</span>` : '') + `</span>`
         // ★ beta92 (Stuart 11-23: "on ism is it possible to have a SNR readout?"): each reading's SNR, measured per burst
         //   by the server — blank where it is not known
         //   coloured by strength (Stuart: "coloured red amber green"): ≥ 20 dB green · 10-19 amber · under 10 red
         //   ★★ beta96 the shared chip (src/utils/snrColour.ts): the colour is the margin over THIS row's decode threshold —
         //   a sensor's burst gate, a LoRa node's spreading factor (a LoRa SNR is often below zero: shown, never hidden)
         + `<span class="ismSnr">${snrChipHtml(ismSnrMode(d.kind, d.sf, LORA_KINDS), LORA_KINDS.includes(d.kind) || d.snr > 0 ? d.snr : undefined)}</span></div>`;
  }).join('') + pager;
}
/** ★★ V12 (Stuart, 2026-11-01: "make the coordinates clickable so that you can see where they are on the map"): the
 *  position in a node's line — "51.6223, -1.1028" or a person's "51.62, -1.10 approx." — as a link (the QRZ callsign
 *  links' look, a.qrz) that opens the ISM map on that node. The text is the server's own (already rounded for a person),
 *  so the link goes where the line says. Keyboard / pad: an <a href> is a stop of its own; Enter presses it. */
export const POS_RE = /(-?\d{1,2}\.\d{2,6}), (-?\d{1,3}\.\d{2,6})( approx\.)?/;
export function ismPosSplit(line: string): { pre: string; pos: string; post: string } | null {
  const m = POS_RE.exec(line);
  return m ? { pre: line.slice(0, m.index), pos: m[0], post: line.slice(m.index + m[0].length) } : null;
}
function ismPosLinked(d: IsmDevice, escLine: string): string {
  if (!ismOnMap(d)) return escLine;
  const sp = ismPosSplit(escLine);
  if (!sp) return escLine;
  const who = esc(`Show ${ismMapLabel(d)} on the map`);
  return `${sp.pre}<a class="qrz ismPos" href="#" role="button" data-pos="${esc(d.key)}" aria-label="${who}" title="${who}">${sp.pos}</a>${sp.post}`;
}
/** ★ V12 LoRa: the public messages, newest first — "12 s · Meshtastic LongFast · Bob: hello". */
export function ismMsgsHtml(r: IsmReport, bands: IsmBand[] = []): string {
  const m = r.msgs ?? [];
  if (!m.length) return `<div class="ismEmpty">${esc(ismEmptyText('msgs'))}</div>`;
  return m.map((x) => `<div class="ismRow k-msg"><span class="ismAgo">${esc(ismAgo(x.ago))}</span><span class="ismBand">${esc(ismBandLabel(x.freq, bands))}</span><span class="ismTxt">`
    + `${esc(ismNetName(x.net || ''))}${x.ch ? ' ' + esc(x.ch) : ''} · <b>${esc(x.from || x.node || '?')}</b>: ${esc(x.text)}</span>`
    + `<span class="ismSnr">${snrChipHtml(loraSnrMode(x.sf), x.snr)}</span></div>`).join('');   // ★ beta96 the frame's SNR chip
}
/** ★ beta94 UNIDENTIFIED: the steady carriers first (they explain a busy waterfall with nothing decoded), then the bursts
 *  nobody named, newest first, each described by its shape only. */
export function ismUnkHtml(r: IsmReport, bands: IsmBand[] = []): string {
  const st = r.steady ?? [], un = r.unk ?? [];
  if (!st.length && !un.length) return `<div class="ismEmpty">${esc(ismEmptyText('unk'))}</div>`;
  const rows = st.map((c) => `<div class="ismRow k-steady"><span class="ismAgo">${esc(ismAgo(c.age))}</span><span class="ismBand">${esc(ismBandLabel(c.hz, bands))}</span>`
    + `<span class="ismTxt">${esc(ismSteadyLine(c))}</span></div>`);
  for (const u of un) {
    const tip = `${u.unit ? `shortest run ${Math.round(u.unit)} µs · ` : ''}${Math.round(u.snr)} dB over the noise`;
    rows.push(`<div class="ismRow k-unk" title="${esc(tip)}"><span class="ismAgo">${esc(ismAgo(u.ago))}</span><span class="ismBand">${esc(ismBandLabel(u.hz, bands))}</span>`
      + `<span class="ismTxt">${esc(ismUnkLine(u))}</span>`
      + `<span class="ismSnr">${snrChipHtml('ism', u.snr)}</span></div>`);   // ★ beta96 the shared chip
  }
  return rows.join('');
}
/** What an empty list says (the app's ismEmptyText — the same words). */
export function ismEmptyText(filter: string): string {
  if (filter === 'meter') return 'No meters heard yet — they send every 16 s to a few minutes, on the 868 MHz band only.';
  if (filter === 'meshtastic' || filter === 'meshcore') return 'No mesh nodes heard yet — most send their name every few hours and their position every 15 min to an hour.';
  if (filter === 'lorawan') return 'No LoRaWAN heard yet — devices send every few minutes to an hour. Payloads are encrypted; only headers are shown.';
  if (filter === 'msgs') return "No public messages yet — only the mesh networks’ public channels are shown; private channels and direct messages never are.";
  if (filter === 'unk') return 'Nothing unidentified — every burst heard so far was named. Bursts no decoder knows are described here, with steady carriers.';
  return `${filter === 'all' ? 'No sensors heard yet' : 'Nothing of that kind heard yet'} — most send every 30–60 s; tyres only while the car moves.`;
}

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  THE BOX — over the lower part of the waterfall; header: EXIT ISM, the band, BANDS, the status; the filter chips; the list.
//  ★ beta72 (Stuart 11-13): BANDS replaces ◀ ▶ (they only duplicated the main tune keys) — every band this radio reaches,
//    with where it is used, in a scrolling list over the box; a pick jumps there. No region lock: every band is listed.
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
const CSS = `
#ismBox { position: fixed; left: 50%; transform: translateX(-50%); bottom: 96px; z-index: 30; width: min(760px, calc(100vw - 32px));
  max-height: 44vh; display: flex; flex-direction: column; background: rgba(9, 6, 2, 0.94); border: 1px solid rgba(255, 176, 0, 0.35);
  border-radius: 10px; color: #ffb000; font: 13px/1.45 ui-monospace, SFMono-Regular, Menlo, monospace; box-shadow: 0 6px 24px rgba(0,0,0,0.5); }
#ismBox[hidden] { display: none; }
/* ★★ BANDS OPEN = THE BOX AT ITS FULL HEIGHT (Stuart 2026-11-21, Safari: "ism box starts really tiny which makes choosing a
 *  band hard"). The band list lies over the box and the box is as tall as what it holds — one device heard = two band
 *  rows to scroll through. While the list is open the box takes its ceiling, 44vh. */
#ismBox.bands { height: 44vh; }
#ismHead { display: flex; align-items: center; gap: 8px; padding: 7px 9px; border-bottom: 1px solid rgba(255, 176, 0, 0.18); flex-wrap: wrap; }
#ismHead button, #ismChips button { font: inherit; font-size: 12px; letter-spacing: 1px; padding: 5px 9px; min-height: 30px; color: #ffb000;
  background: transparent; border: 1px solid rgba(255, 176, 0, 0.35); border-radius: 6px; cursor: pointer; }
#ismHead button:hover, #ismChips button:hover { background: rgba(255, 160, 0, 0.14); }
#ismHead button:disabled { opacity: 0.35; cursor: default; }
#ismBandList { position: absolute; left: 0; right: 0; top: 46px; bottom: 0; z-index: 2; overflow-y: auto; padding: 6px 8px 8px;
  background: rgba(9, 6, 2, 0.98); border-top: 1px solid rgba(255, 176, 0, 0.25); border-radius: 0 0 10px 10px; display: flex; flex-direction: column; gap: 5px; }
#ismBandList[hidden] { display: none; }
#ismBandList .ismBandRow { display: block; width: 100%; text-align: left; font: inherit; color: #ffb000; background: transparent; cursor: pointer;
  border: 1px solid rgba(255, 176, 0, 0.3); border-radius: 6px; padding: 6px 10px; min-height: 44px; }
#ismBandList .ismBandRow:hover, #ismBandList .ismBandRow:focus-visible { background: rgba(255, 160, 0, 0.14); }
#ismBandList .ismBandRow.cur { background: rgba(255, 176, 0, 0.18); border-color: rgba(255, 196, 64, 0.8); }
#ismBandList .ismBandName { display: block; font-size: 13px; letter-spacing: 0.5px; }
#ismBandList .ismBandRegion { display: block; font-size: 11px; color: rgba(255, 190, 40, 0.7); margin-top: 2px; }
#ismExit { font-weight: 600; border-color: rgba(255, 184, 51, 0.55) !important; }
#ismBandName { font-size: 14px; letter-spacing: 1.5px; min-width: 9.5em; text-align: center; }
#ismStat { flex: 1 1 12em; min-width: 0; font-size: 11px; color: rgba(255, 190, 40, 0.7); text-align: right; white-space: nowrap; overflow: hidden; text-overflow: ellipsis; }
#ismChips { display: flex; gap: 6px; padding: 6px 9px; flex-wrap: nowrap; overflow-x: auto; scrollbar-width: none; border-bottom: 1px solid rgba(255, 176, 0, 0.12); }
#ismChips::-webkit-scrollbar { display: none; }
#ismChips button { flex: 0 0 auto; }
#ismChips button.on { background: rgba(255, 176, 0, 0.85); color: #0b0b0b; }
#ismChips .ismUnits { margin-left: auto; }
/* ★★ NOTHING ABOVE THE LIST SHRINKS (Stuart 11-20, Safari: the messages ate into the chips). In a max-height column a
 *  scrolling row (overflow-x: auto) has a minimum height of 0, so a long list squeezed the chips flat; only the list gives. */
#ismHead, #ismChips { flex-shrink: 0; }
#ismList { overflow-y: auto; padding: 4px 0; flex: 1 1 auto; min-height: 0; }
.ismRow { display: flex; gap: 10px; padding: 3px 10px; }
.ismRow:nth-child(odd) { background: rgba(255, 176, 0, 0.04); }
.ismAgo { flex: 0 0 4.6em; text-align: right; color: rgba(255, 190, 40, 0.6); font-variant-numeric: tabular-nums; }
.ismBand { flex: 0 0 2.6em; text-align: right; color: rgba(255, 190, 40, 0.75); font-variant-numeric: tabular-nums; }
.ismSnr { flex: 0 0 3.4em; text-align: right; color: rgba(255, 190, 40, 0.6); font-variant-numeric: tabular-nums; }
.ismSnr .snrChip { margin-left: 0; }   /* ★ beta96 the shared chip (snrColour.ts) replaced the ok/warn/bad text colours */
.ismTxt { flex: 1 1 auto; min-width: 0; }
.ismEmpty { padding: 12px; color: rgba(255, 190, 40, 0.6); }
.ismTap { cursor: pointer; }
.ismPager { display: flex; align-items: center; justify-content: space-between; gap: 8px; padding: 8px 10px; color: rgba(255, 190, 40, 0.6); }
.ismPager span { flex: 1 1 auto; text-align: center; font-variant-numeric: tabular-nums; }
.ismPager button[disabled] { opacity: 0.35; cursor: default; }
.ismDetail { display: block; margin: 3px 0 2px; font-size: 11px; color: rgba(255, 190, 40, 0.72); }
@media (max-width: 600px) { #ismBox { font-size: 12px; } #ismHead button, #ismChips button { font-size: 11px; padding: 4px 7px; min-height: 30px; }
  #ismStat { flex-basis: 100%; text-align: left; } .ismAgo { flex-basis: 3.8em; } }
`;

const PREF_KEY = 'vibesdr.ismPrefs';
function loadPrefs(): { filter: string; units: IsmUnits } {
  try {
    const j = JSON.parse(localStorage.getItem(PREF_KEY) || '{}');
    const filter = ISM_KINDS.some((k) => k.id === j.filter) ? j.filter : 'all';
    const pressure = j.pressure === 'kpa' || j.pressure === 'bar' ? j.pressure : 'psi';
    return { filter, units: { mph: j.mph === true, pressure } };
  } catch { return { filter: 'all', units: { mph: false, pressure: 'psi' } }; }
}

/** ★★ beta96 (Stuart 11-26) ONE km ↔ miles preference: the ISM list's KM/H ↔ MPH key also sets the mesh maps' distances
 *  (the live map, the gallery's map, their lists and cards, the route card, the furthest line, the AMATEUR map's MESH tab).
 *  Read fresh each time — the key may be pressed while a map is open; it fires ISM_UNITS_EVENT on window. */
export function ismMilesPref(): boolean { return loadPrefs().units.mph; }

export class IsmBox {
  private el: HTMLElement | null = null;
  private last: IsmReport | null = null;
  private prefs = loadPrefs();
  private lastHtml = '';
  private page = 0;   // ★★ 12-12 the list's page (ISM_PAGE_ROWS a page)
  private openKey = '';   // ★ the meter row whose detail is open (a tap toggles it)
  /** EXIT ISM, and the band steps (±1). The page decides what they send. ★ V12 LoRa: `onMap` opens the map of everything
   *  with a position (main.ts ismMapOpen); `rx` is the receiver's position, for range and bearing in a row's detail. */
  constructor(private onExit: () => void, private onPick: (id: string) => void, private onMap: (key?: string) => void = () => {},
              private rx: () => { lat: number; lon: number } | null = () => null,
              /** ★ beta72: the bands this radio reaches and the one it is on (or heading for) — the BANDS list */
              private bandList: () => { bands: IsmBand[]; current: string } = () => ({ bands: [], current: '' })) {}

  private mount(): HTMLElement {
    if (this.el) return this.el;
    if (!document.getElementById('ismCss')) {
      const st = document.createElement('style'); st.id = 'ismCss'; st.textContent = CSS; document.head.appendChild(st);
    }
    const el = document.createElement('div');
    el.id = 'ismBox'; el.hidden = true;
    el.setAttribute('role', 'region'); el.setAttribute('aria-label', 'ISM sensors');
    el.setAttribute('data-navbox', '');
    el.innerHTML = `<div id="ismHead"><button id="ismExit" title="Leave ISM — the receiver goes back to where it was">EXIT ISM</button>`
      + `<span id="ismBandName"></span>`
      + `<button id="ismBands" hidden title="Every ISM band this receiver reaches, and where each is used" aria-haspopup="listbox"`
      + ` aria-expanded="false">BANDS</button><span id="ismStat"></span>`
      // ★★ V12 MAP (Stuart, 2026-10-27: "add a map button to the ISM decoder to switch to a Map view for the nodes"): drawn
      //    only while something listed has a position — the spots MAP's rule, no dead button
      + `<button id="ismMap" hidden title="Everything heard with a position, on a map">MAP</button></div>`
      + `<div id="ismChips"></div><div id="ismList" aria-live="polite"></div>`
      + `<div id="ismBandList" hidden role="listbox" aria-label="ISM bands"></div>`;
    document.body.appendChild(el);
    (el.querySelector('#ismExit') as HTMLButtonElement).onclick = () => this.onExit();
    (el.querySelector('#ismBands') as HTMLButtonElement).onclick = () => this.toggleBands();
    const bl = el.querySelector('#ismBandList') as HTMLElement;
    bl.onclick = (e) => {
      const row = (e.target as HTMLElement).closest('.ismBandRow') as HTMLElement | null;
      if (!row) return;
      const id = row.dataset.id || '';
      this.closeBands();
      if (id && id !== this.bandList().current) this.onPick(id);
    };
    bl.onkeydown = (e) => { if (e.key === 'Escape') { e.preventDefault(); e.stopPropagation(); this.closeBands(); } };
    (el.querySelector('#ismMap') as HTMLButtonElement).onclick = () => this.onMap('');
    (el.querySelector('#ismList') as HTMLElement).onclick = (e) => {
      // ★ a position link: the map, on that node — not the row's detail
      const pos = (e.target as HTMLElement).closest('.ismPos') as HTMLElement | null;
      if (pos) { e.preventDefault(); e.stopPropagation(); this.onMap(pos.dataset.pos || ''); return; }
      const pgb = (e.target as HTMLElement).closest('[data-pg]') as HTMLButtonElement | null;
      if (pgb) {
        this.page = Math.max(0, this.page + Number(pgb.dataset.pg)); this.openKey = '';
        this.lastHtml = ''; if (this.last) this.update(this.last, this.bandsCan);
        const list = this.el?.querySelector('#ismList') as HTMLElement | null; if (list) list.scrollTop = 0;
        (this.el?.querySelector(`#ismList [data-pg="${pgb.dataset.pg}"]`) as HTMLButtonElement | null)?.focus({ preventScroll: true });
        return;
      }
      const row = (e.target as HTMLElement).closest('.ismTap') as HTMLElement | null;
      if (!row) return;
      this.openKey = this.openKey === row.dataset.key ? '' : (row.dataset.key || '');
      this.lastHtml = ''; if (this.last) this.update(this.last, this.bandsCan);
    };
    this.el = el;
    this.drawChips();
    return el;
  }
  private savePrefs() {
    try { localStorage.setItem(PREF_KEY, JSON.stringify({ filter: this.prefs.filter, mph: this.prefs.units.mph, pressure: this.prefs.units.pressure })); } catch { /* private window */ }
  }
  private drawChips() {
    const c = this.el?.querySelector('#ismChips') as HTMLElement | null;
    if (!c) return;
    const u = this.prefs.units;
    c.innerHTML = ISM_KINDS.map((k) => `<button data-k="${k.id}" class="${this.prefs.filter === k.id ? 'on' : ''}">${k.label}</button>`).join('')
      + `<button class="ismUnits" data-u="speed" title="Speed and distance units: km/h and km, or mph and miles (the mesh maps too)">${u.mph ? 'MPH' : 'KM/H'}</button>`
      + `<button data-u="pressure" title="Tyre pressure units">${u.pressure.toUpperCase()}</button>`;
    c.querySelectorAll('button').forEach((b) => {
      (b as HTMLButtonElement).onclick = () => {
        const k = (b as HTMLElement).dataset.k, uu = (b as HTMLElement).dataset.u;
        if (k) { this.prefs.filter = k; this.page = 0; }
        // ★★ beta96 the same switch is the mesh maps' km ↔ miles (ismMilesPref) — they redraw on the event
        if (uu === 'speed') { this.prefs.units.mph = !this.prefs.units.mph; queueMicrotask(() => { try { window.dispatchEvent(new Event(ISM_UNITS_EVENT)); } catch { /* none */ } }); }
        if (uu === 'pressure') this.prefs.units.pressure = u.pressure === 'psi' ? 'kpa' : u.pressure === 'kpa' ? 'bar' : 'psi';
        this.savePrefs(); this.drawChips(); this.lastHtml = ''; if (this.last) this.update(this.last, this.bandsCan);
      };
    });
  }
  private bandsCan = false;   // ★ more than one band: BANDS drawn
  get bandsOpen() { return !!this.el && !(this.el.querySelector('#ismBandList') as HTMLElement).hidden; }
  /** ★ beta72: the BANDS list — every band, its region underneath, the current one marked, scrolled into view. */
  toggleBands() { if (this.bandsOpen) this.closeBands(); else this.openBands(); }
  openBands() {
    const el = this.mount();
    const { bands, current } = this.bandList();
    if (bands.length < 2) return;
    const bl = el.querySelector('#ismBandList') as HTMLElement;
    const esc = (t: string) => t.replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c] as string));
    bl.innerHTML = bands.map((b) => `<button class="ismBandRow${b.id === current ? ' cur' : ''}" role="option" data-id="${esc(b.id)}"`
      + ` aria-selected="${b.id === current}"><span class="ismBandName">${b.id === current ? '● ' : ''}${esc(b.name)}</span>`
      + (b.region ? `<span class="ismBandRegion">${esc(b.region)}</span>` : '') + `</button>`).join('');
    const head = el.querySelector('#ismHead') as HTMLElement;
    bl.style.top = `${head.offsetHeight}px`;
    el.classList.add('bands');   // ★ the box at its full height while choosing (see #ismBox.bands)
    bl.hidden = false;
    (el.querySelector('#ismBands') as HTMLElement).setAttribute('aria-expanded', 'true');
    const cur = bl.querySelector('.ismBandRow.cur') as HTMLElement | null;
    if (cur) { bl.scrollTop = Math.max(0, cur.offsetTop - bl.clientHeight / 2 + cur.offsetHeight / 2); cur.focus({ preventScroll: true }); }
  }
  closeBands() {
    if (!this.el) return;
    (this.el.querySelector('#ismBandList') as HTMLElement).hidden = true;
    this.el.classList.remove('bands');
    (this.el.querySelector('#ismBands') as HTMLElement).setAttribute('aria-expanded', 'false');
  }

  private at = 0;                                  // ★ when the last report arrived (ms)
  private ager: ReturnType<typeof setInterval> | null = null;
  show() {
    this.mount().hidden = false; this.place();
    if (!this.onResize) { this.onResize = () => this.place(); window.addEventListener('resize', this.onResize); }
    // ★ between reports (5 s apart on a busy meter band) the ages tick on here
    if (!this.ager) this.ager = setInterval(() => { if (this.last && Date.now() - this.at > 1500) this.drawList(); }, 1000);
  }
  private onResize: (() => void) | null = null;
  /** ★ Just above the control deck, whatever its height (a phone's deck is ~4× a desktop's): the box must never sit over
   *  the controls, and on a short screen it shrinks rather than covering the waterfall entirely. */
  private place() {
    const el = this.el;
    if (!el || el.hidden) return;
    let top = window.innerHeight;
    for (const id of ['mFreqBox', 'mVfoDown', 'mVfoUp', 'mZoomIn', 'mStep']) {
      const r = document.getElementById(id)?.getBoundingClientRect();
      if (r && r.height > 0) top = Math.min(top, r.top);
    }
    const gap = top < window.innerHeight ? 18 : 16;
    el.style.bottom = `${Math.round(window.innerHeight - top + gap)}px`;
    el.style.maxHeight = `${Math.round(Math.max(150, (top - gap - 70) * 0.62))}px`;
  }
  hide() {
    this.closeBands();
    if (this.el) this.el.hidden = true; this.last = null; this.lastHtml = '';
    if (this.ager) { clearInterval(this.ager); this.ager = null; }
    if (this.onResize) { window.removeEventListener('resize', this.onResize); this.onResize = null; }
  }
  get visible() { return !!this.el && !this.el.hidden; }

  /** A report. `can`: more than one band to choose from (BANDS drawn). `remembered`: ★ beta92 the gallery holds nodes of
   *  this band heard in the last 24 h (main.ts ismStoredLoad) — MAP is drawn for them too. */
  update(r: IsmReport, can: boolean, remembered = false) {
    const el = this.mount();
    if (r !== this.last) this.at = Date.now();
    this.last = r; this.bandsCan = can;
    (el.querySelector('#ismBandName') as HTMLElement).textContent = r.custom ? `${(r.centre / 1e6).toFixed(3)} MHz` : (r.bandName || 'ISM');
    (el.querySelector('#ismStat') as HTMLElement).textContent = ismStatus(r);
    (el.querySelector('#ismBands') as HTMLButtonElement).hidden = !can;
    if (!can) this.closeBands();
    (el.querySelector('#ismMap') as HTMLButtonElement).hidden = !(remembered || r.devices.some(ismOnMap));
    this.place();
    this.drawList();
  }
  private drawList() {
    if (!this.el || !this.last) return;
    const r = ismAged(this.last, Math.floor((Date.now() - this.at) / 1000));
    const html = ismListHtml(r, this.prefs.filter, this.prefs.units, this.openKey, this.rx(), this.bandList().bands, this.page);
    if (html !== this.lastHtml) {
      const list = this.el.querySelector('#ismList') as HTMLElement;
      // ★ a focused position link survives the redraw (the ages tick every second) — keyboard and pad keep their place
      const had = (document.activeElement as HTMLElement | null)?.closest?.('#ismList .ismPos') as HTMLElement | null;
      const key = had?.dataset.pos;
      list.innerHTML = html; this.lastHtml = html;
      if (key) (list.querySelector(`.ismPos[data-pos="${(globalThis as any).CSS?.escape ? (globalThis as any).CSS.escape(key) : key.replace(/["\\]/g, "")}"]`) as HTMLElement | null)?.focus({ preventScroll: true });
    }
  }
}

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  ★★ V12 THE ISM MAP — every row with a position (Meshtastic and MeshCore nodes today; any ISM kind that ever carries
//  one), on the shared map view (tracks.ts TrackView, as APRS's map). These are what the page hands it.
//  ★★ 2026-11-01 (Stuart: "any LoRa / meshcore etc with GPS coordinates in them like this for the repeaters can we put it
//     on a map please"): an icon per node TYPE (repeater mast, room server, sensor, companion person) in the NETWORK's
//     colour (MeshCore orange, Meshtastic green); the name always shown; a node fades as it ages (24 h); a person's node
//     is drawn where the server put it (~1 km) and labelled approximate.
//  ★★★ NO MESSAGE CONTENT ON THE MAP — the card is the node's own description and the radio side, never its texts.
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
const MAP_COLOURS: Record<string, string> = { meshtastic: '#67ea94', meshcore: '#ff9f43', lorawan: '#7ab8ff', lora: '#b9a7ff',
  loraaprs: '#ff6fb5', meshcom: '#5fd3e8', fanet: '#ffe066' };
function escM(s: string): string { return s.replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c] as string)); }
/** The node's type: the server's `ntype`, else from its role (an older server). */
export function ismNodeType(d: { ntype?: string; role?: string; kind: string }): string {
  if (d.ntype && NODE_TYPES.includes(d.ntype)) return d.ntype;
  const r = d.role || '';
  if (r === 'repeater' || r === 'router' || r === 'router-client' || r === 'router (late)') return 'repeater';
  if (r === 'room server') return 'room';
  if (r === 'sensor') return 'sensor';
  return 'companion';
}
export const NODE_TYPE_WORD: Record<string, string> = { repeater: 'repeater', room: 'room server', sensor: 'sensor', companion: 'companion', aircraft: 'aircraft' };
/** ★ How strongly a node is drawn by how long since it was heard: full for 15 min, then down to 0.35 at 24 h. */
export function ismAgeOpacity(seen: number): number {
  if (!(seen > 900)) return 1;
  if (seen > 86400) return 0.25;   // ★★★ beta98-2 not heard for 24 h (kept 7 days): plainly older
  return Math.max(0.35, 1 - 0.65 * Math.min(1, (seen - 900) / (86400 - 900)));
}
/** The glyph of each type, drawn on a 22-px disc (stroke = the dark ink). */
const GLYPH: Record<string, string> = {
  // a mast with its waves
  repeater: '<path d="M11 6.5 L8 17 M11 6.5 L14 17 M9 13 H13" stroke="#111" stroke-width="1.6" fill="none" stroke-linecap="round"/>'
          + '<path d="M7.2 5.2 a5 5 0 0 0 0 5.6 M14.8 5.2 a5 5 0 0 1 0 5.6" stroke="#111" stroke-width="1.3" fill="none" stroke-linecap="round"/>',
  // a server: two stacked boxes
  room: '<rect x="6.5" y="5.5" width="9" height="4.6" rx="1" fill="none" stroke="#111" stroke-width="1.5"/>'
      + '<rect x="6.5" y="11.6" width="9" height="4.6" rx="1" fill="none" stroke="#111" stroke-width="1.5"/>'
      + '<circle cx="13.3" cy="7.8" r=".9" fill="#111"/><circle cx="13.3" cy="13.9" r=".9" fill="#111"/>',
  // a thermometer
  sensor: '<path d="M11 5.5 V13" stroke="#111" stroke-width="2.6" stroke-linecap="round"/><circle cx="11" cy="15" r="2.6" fill="#111"/>',
  // a person
  companion: '<circle cx="11" cy="7.6" r="2.6" fill="#111"/><path d="M6.6 16.6 a4.4 4.4 0 0 1 8.8 0 Z" fill="#111"/>',
  // ★ V12 FANET: a paraglider's wing over its pilot
  aircraft: '<path d="M4.5 9.5 Q11 3.8 17.5 9.5" stroke="#111" stroke-width="2" fill="none" stroke-linecap="round"/>'
          + '<path d="M6 9.5 L11 15 L16 9.5" stroke="#111" stroke-width="1" fill="none"/><circle cx="11" cy="16" r="1.8" fill="#111"/>',
};
/** The marker: the type's glyph on a disc in the network's colour (a square for infrastructure, a circle for a person),
 *  fading with age; a person's dashed ring says "approximate". */
export function ismMapIcon(d: IsmDevice): { html: string; w: number; h: number } {
  const c = MAP_COLOURS[d.kind] || '#ffb833';
  const t = ismNodeType(d);
  const op = ismAgeOpacity(d.seen).toFixed(2);
  const shape = t === 'companion' || t === 'aircraft'
    ? `<circle cx="11" cy="11" r="9.5" fill="${c}" stroke="#111" stroke-width="1.2"/>`
    : `<rect x="1.5" y="1.5" width="19" height="19" rx="4.5" fill="${c}" stroke="#111" stroke-width="1.2"/>`;
  const ring = d.approx ? `<circle cx="11" cy="11" r="10.6" fill="none" stroke="${c}" stroke-width="1" stroke-dasharray="2 2"/>` : '';
  // ★★ meshPlausible.ts: a suspect position wears a "?" badge, the whole icon dimmed
  const sus = d._sus ? `<circle cx="18.5" cy="3.5" r="4.6" fill="#ffd34d" stroke="#111" stroke-width="1"/><text x="18.5" y="6.3" text-anchor="middle" font-size="7.5" font-weight="800" font-family="system-ui,sans-serif" fill="#111">?</text>` : '';
  const o2 = d._sus ? Math.min(+op, 0.6).toFixed(2) : op;
  return { html: `<svg width="24" height="24" viewBox="-1 -1 24 24" style="opacity:${o2}" aria-hidden="true">${shape}${GLYPH[t] || GLYPH.companion}${ring}${sus}</svg>`, w: 24, h: 24 };
}
/** ★ What the layer pulses on: a node heard again (its packet count grew). */
export function ismMapHeard(d: IsmDevice): number { return d.count; }
/** ★ Who keeps its name when two labels collide (tracklayer declutter): repeaters first, then room servers and sensors,
 *  then people; within each, the most recently heard. */
export function ismMapRank(d: IsmDevice): number {
  const t = ismNodeType(d);
  return (t === 'repeater' ? 3e7 : t === 'companion' ? 0 : 2e7) - Math.min(d.seen, 1e7);
}
export function ismMapLabel(d: IsmDevice): string {
  const n = meshName(d.long) || meshName(d.short) || meshName(d.name) || d.node || d.key;
  return d.approx ? `${n} (approximate)` : d._sus ? `${n} ?` : n;
}
/** The card: the name, the network and what it is, how long ago it was heard, then the radio side and what it said about
 *  itself (ismLoraDetail WITHOUT its messages). */
export function ismMapCard(d: IsmDevice, rx: { lat: number; lon: number } | null, miles = false, route: MeshRoute | null = null): string {
  const lines = [...(d._sus ? [meshSuspectWords(d._sus, rx && d.lat !== undefined && d.lon !== undefined ? meshKm(rx, d.lat, d.lon) : null, miles)] : []),
                 ...ismLoraDetail(d, rx, false, miles), ...(route ? route.words : [])];   // ★★ beta96 the route card
  const t = NODE_TYPE_WORD[ismNodeType(d)];
  return `<div class="pop"><b>${escM(d.long || d.name)}</b>${d.short && d.short !== d.long ? ` (${escM(d.short)})` : ''}<br>`
    + `${escM(ismNetName(d.kind))} ${escM(t)} · heard ${escM(ismAgo(d.seen))}${d.seen >= 2 ? ' ago' : ''} · ${d.count} ${d.count === 1 ? 'packet' : 'packets'}<br>`
    + lines.map(escM).join('<br>') + (route ? meshRouteButtonHtml('data-rtk', escM(d.key), route.label) : '') + '</div>';
}
/** The map's list: NEAREST or LATEST first (the list's sort key, meshSortRows); with no receiver position, newest first. */
export function ismMapRows(r: IsmReport, rx: { lat: number; lon: number } | null, miles = false, sort: MeshSort = 'nearest'): string {
  const items = r.devices.filter((d) => ismPlotted(d, rx));
  if (!items.length) return `<div class="trkEmpty">Nothing heard with a position yet — mesh nodes send theirs every 15 min to an hour.</div>`;
  const withKm = items.map((d) => ({ d, k: rx ? rangeKm(rx, d.lat!, d.lon!) : null }));
  meshSortRows(withKm, sort, rx);   // ★★ beta96 NEAREST | LATEST (meshRoute.ts)
  return withKm.map(({ d, k }) => {
    const second = [`${ismNetName(d.kind)} ${NODE_TYPE_WORD[ismNodeType(d)]}`, d.hops !== undefined ? (d.hops === 0 ? 'first-hand' : `${d.hops} hop${d.hops === 1 ? '' : 's'}${d.direct === 1 ? ' (also first-hand)' : ''}`) : '',
                    d.battPct !== undefined && d.battPct <= 100 ? `${d.battPct} %` : '', `${d.snr.toFixed(0)} dB`].filter(Boolean).join(' · ');
    return trkRowHtml(d, second, k, ismAgo(d.seen), miles);
  }).join('');
}
/** ★ One row of the map's list in the shared list's own markup (tracks.ts aprsRows): name over a second line, range, age. */
function trkRowHtml(d: IsmDevice, second: string, k: { km: number; brg: number } | null, age: string, miles = false): string {
  const where = k ? `${meshDist(k.km, miles)} <span class="brg">${compass(k.brg)}</span>` : '';
  return `<div class="trkRow" role="button" tabindex="0" data-key="${escM(d.key)}">`
    + `<span class="id"><b><i class="sw" style="background:${MAP_COLOURS[d.kind] || '#ffb833'}"></i>${escM(ismMapLabel(d))}</b><small>${escM(second)}</small></span>`
    + `<span class="sp"></span><span class="rg">${where}</span><span class="ag">${escM(age)}</span></div>`;
}
/** The map's status line: how many on the map, of which repeaters, the furthest. */
export function ismMapStatus(r: IsmReport | null, rx: { lat: number; lon: number } | null, miles = false): string {
  if (!r) return '';
  const items = r.devices.filter((d) => ismPlotted(d, rx));
  // ★★ beta96 furthest DIRECT (first-hand) and VIA MESH, each plausible, in the list's km / miles
  const far = meshFarText(meshFurthest(items, rx, ismMapLabel), miles);
  const rep = items.filter((d) => ismNodeType(d) === 'repeater').length;
  return `${items.length} on the map${rep ? ` · ${rep} ${rep === 1 ? 'repeater' : 'repeaters'}` : ''}${far}`;
}

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  ★★ V12 2026-11-01 THE GALLERY'S "STATIONS RECEIVED" (vibe_ism_gallery.h NodeRow — keep the two in step). Stuart: "being
//  able to open up the map in the Gallery so that if I have this set as the background profile we can see which stations
//  we received". A gallery item whose slot starts "ismnodes-" has a MAP key; its body's table becomes IsmDevice rows the
//  map above draws as it draws the live ones — heard in the background or live, first and last heard, how many times.
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
export interface IsmGalNode extends IsmDevice { first: number; last: number; origin: string;
  /** ★★★ beta96 the radios whose cards held it (the card's "ri"; absent = unknown) — src/services/ism.ts's twin */
  radios?: string[] }
export function ismIsNodeCard(it: { s?: string }): boolean { return typeof it.s === 'string' && it.s.startsWith('ismnodes-'); }
/** The card's table → rows. `dayUtc` = the item's day (seconds); `nowSec` = now (for "heard … ago"). Bounded: 500 rows. */
export function ismNodesParse(body: string, dayUtc: number, nowSec: number): { nodes: IsmGalNode[]; rx: { lat: number; lon: number } | null } {
  const out: IsmGalNode[] = [];
  let rx: { lat: number; lon: number } | null = null;
  const rm = /^Receiver:\s+(-?\d+\.\d+), (-?\d+\.\d+)$/m.exec(body);
  if (rm) { const la = Number(rm[1]), lo = Number(rm[2]); if (Math.abs(la) <= 90 && Math.abs(lo) <= 180) rx = { lat: la, lon: lo }; }
  const at = body.indexOf('Each node, most recent first');
  if (at < 0) return { nodes: out, rx };
  const day = Math.floor(dayUtc / 86400) * 86400;
  const hms = (s: string) => { const m = /^(\d\d):(\d\d):(\d\d)$/.exec(s); return m ? day + Number(m[1]) * 3600 + Number(m[2]) * 60 + Number(m[3]) : NaN; };
  const lines = body.slice(at).split('\n').slice(1);
  let cut = ismCardNotListed(body);   // ★★★ 12-14 the card's own "Not listed: N", and anything past ISM_CARD_ROWS here
  for (const ln of lines) {
    const f = ln.split(' · ');
    if (f.length !== 12) continue;
    const last = hms(f[0]), first = hms(f[1]), count = parseInt(f[2], 10);
    const net = f[4] === 'MeshCore' ? 'meshcore' : f[4] === 'Meshtastic' ? 'meshtastic' : '';
    const type = f[5] === 'room server' ? 'room' : NODE_TYPES.includes(f[5]) ? f[5] : '';
    const pm = /^(-?\d+\.\d+), (-?\d+\.\d+)( approx)?$/.exec(f[8]);
    if (!isFinite(last) || !isFinite(first) || !(count > 0) || !net || !type || !pm) continue;
    let lat = Number(pm[1]), lon = Number(pm[2]);
    if (Math.abs(lat) > 90 || Math.abs(lon) > 180) continue;
    let approx = pm[3] ? 1 : undefined;
    // ★ belt and braces: a person's node is never drawn exactly, whatever a file says
    if (type === 'companion' && !approx) { lat = Math.round(lat * 100) / 100; lon = Math.round(lon * 100) / 100; approx = 1; }
    const node = f[7] === '-' ? '' : f[7].slice(0, 16), name = meshName(f[6], 40) || node || '?';
    if (out.length >= ISM_CARD_ROWS) { cut++; continue; }   // ★★★ 12-14 the server's own table (was 500 — 4 500 a day dropped, silently)
    out.push({
      key: `g${out.length}`, kind: net, make: ismNetName(net), model: '', name, long: name, node, line: '', ntype: type, approx,
      lat, lon, hops: f[9] === '-' ? undefined : Number(f[9]), snr: Number(f[10]) || 0, freq: (Number(f[11]) || 0) * 1e6,
      level: -99, seen: Math.max(0, nowSec - last), age: Math.max(0, nowSec - first), count,
      first, last, origin: f[3] === 'background' || f[3] === 'live' || f[3] === 'both' ? f[3] : '',
    });
  }
  // ★★ beta96 the card's ROUTES section (vibe_ism_gallery.h): "<id> · 5a 9f 1c" — the relays of a node's newest packet
  const ra = body.indexOf('\nRoutes heard (');
  if (ra >= 0) {
    const byId = new Map<string, IsmGalNode>();
    for (const n of out) if (n.kind === 'meshcore' && n.node) byId.set(n.node, n);
    for (const ln of body.slice(ra + 1).split('\n').slice(1, ISM_CARD_ROWS + 2)) {
      const f = ln.split(' · ');
      if (f.length !== 2) continue;
      const n = byId.get(f[0]); const r = meshRelays(f[1]);
      if (n && r) n.relays = r;
    }
  }
  // ★ beta98 the card's POSITION PRECISION section (vibe_ism_gallery.h): "<id> · 13" — a Meshtastic node that keeps its own
  //   position coarse on purpose (precision_bits 1-31): its card says so, as the live map's does
  const pa = body.indexOf('\nPosition precision (');
  if (pa >= 0) {
    const byId = new Map<string, IsmGalNode>();
    for (const n of out) if (n.kind === 'meshtastic' && n.node) byId.set(n.node, n);
    for (const ln of body.slice(pa + 1).split('\n').slice(1, ISM_CARD_ROWS + 2)) {
      if (!ln) break;
      const f = ln.split(' · ');
      const b = f.length === 2 ? parseInt(f[1], 10) : NaN;
      const n = byId.get(f[0]);
      if (n && b > 0 && b < 32) n.prec = b;
    }
  }
  return { nodes: ismWithNotListed(out, cut), rx };
}
const galOrigin = (o: string) => (o === 'background' ? 'heard in the background' : o === 'live' ? 'heard live' : o === 'both' ? 'heard in the background and live' : '');
const hhmm = (t: number) => { const d = new Date(t * 1000); return `${String(d.getUTCHours()).padStart(2, '0')}:${String(d.getUTCMinutes()).padStart(2, '0')}`; };
/** A gallery node's card: as the live one, with first / last heard (UTC), times heard and background / live. */
export function ismGalCard(d: IsmGalNode, rx: { lat: number; lon: number } | null, miles = false, route: MeshRoute | null = null): string {
  const t = NODE_TYPE_WORD[ismNodeType(d)];
  const lines: string[] = [];
  const head = [`${(d.freq / 1e6).toFixed(3)} MHz`, `SNR ${d.snr.toFixed(1)} dB`];
  if (d.hops !== undefined) head.push(d.hops === 0 ? 'heard first-hand' : `${d.hops} ${d.hops === 1 ? 'hop' : 'hops'} at the fewest`);
  lines.push(head.join(' · '));
  if (d.node) lines.push(d.kind === 'meshcore' ? `key ${d.node}…` : d.node);
  let p = `${d.lat!.toFixed(d.approx ? 2 : 4)}, ${d.lon!.toFixed(d.approx ? 2 : 4)}`;
  if (rx) { const k = rangeKm(rx, d.lat!, d.lon!); p += ` · ${meshDist(k.km, miles)} ${compass(k.brg)}`; if (!ismPlausibleAt(d, k.km)) p += ' · position implausible (not plotted)'; }
  if (d.approx && ismNodeType(d) === 'companion') p += ' · approximate (~1 km): a companion node is a person';
  else if (d.prec && d.prec < 32) p += ' · position deliberately approximate';   // ★ beta98 the node's own precision
  else if (d.approx) p += ' · approximate';
  lines.push(p);
  if (route) lines.push(...route.words);   // ★★ beta96 the route card
  return `<div class="pop"><b>${escM(d.name)}</b><br>${escM(ismNetName(d.kind))} ${escM(t)} · ${escM(galOrigin(d.origin))}<br>`
    + `first heard ${hhmm(d.first)} · last heard ${hhmm(d.last)} UTC · ${d.count} ${d.count === 1 ? 'time' : 'times'}<br>`
    + lines.map(escM).join('<br>') + (route ? meshRouteButtonHtml('data-rtk', escM(d.key), route.label) : '') + '</div>';
}
const ORIGIN_TAG: Record<string, string> = { background: 'BG', live: 'LIVE', both: 'BG + LIVE' };
export function ismGalRows(nodes0: IsmGalNode[], rx: { lat: number; lon: number } | null, miles = false, sort: MeshSort = 'nearest'): string {
  const nodes = nodes0.filter((d) => ismPlotted(d, rx));
  if (!nodes.length) return `<div class="trkEmpty">This card holds no node with a position.</div>`;
  const withKm = nodes.map((d) => ({ d, k: rx ? rangeKm(rx, d.lat!, d.lon!) : null }));
  meshSortRows(withKm, sort, rx);   // ★★ beta96 NEAREST | LATEST (meshRoute.ts)
  return withKm.map(({ d, k }) => trkRowHtml(d, [ORIGIN_TAG[d.origin] || '', `${ismNetName(d.kind)} ${NODE_TYPE_WORD[ismNodeType(d)]}`, `${d.count}×`,
                                                   `${hhmm(d.first)}–${hhmm(d.last)} UTC`].filter(Boolean).join(' · '), k, hhmm(d.last), miles)).join('');
}
export function ismGalStatus(nodes: IsmGalNode[], rx: { lat: number; lon: number } | null, miles = false): string {
  const rep = nodes.filter((d) => ismNodeType(d) === 'repeater').length;
  const far = meshFarText(meshFurthest(nodes.filter((d) => ismPlotted(d, rx)), rx, ismMapLabel), miles);   // ★★ beta96
  return `${nodes.length} ${nodes.length === 1 ? 'node' : 'nodes'} heard${rep ? ` · ${rep} ${rep === 1 ? 'repeater' : 'repeaters'}` : ''}${far}`;
}

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  ★★ V12 2026-11-01 THE TIME FILTER (Stuart: "filter the map based on last hour last day last week last month all
//  time"). The live map holds what the receiver keeps — 24 h (vibe_lora_track.h kMeshKeepSec) — so it offers 1 H and
//  24 H only (no key whose every use is a no-op); the gallery's map merges the day cards still in the gallery and offers
//  all five. A choice is remembered per map (web: localStorage; app: AsyncStorage).
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
export const ISM_RANGES = [
  { id: '1h', label: '1 H', words: 'Heard in the last hour', sec: 3600 },
  { id: '24h', label: '24 H', words: 'Heard in the last 24 hours', sec: 86400 },
  { id: '7d', label: '7 DAYS', words: 'Heard in the last 7 days', sec: 7 * 86400 },
  { id: '30d', label: '30 DAYS', words: 'Heard in the last 30 days', sec: 30 * 86400 },
  { id: 'all', label: 'ALL', words: 'Everything still in the gallery', sec: Infinity },
];
/** ★★★ beta98-2 (Stuart 11-29: "map could do with a 7 day option"): the receiver keeps 7 days of mesh nodes — the live map
 *  offers 1 H · 24 H · 7 DAYS, 7 DAYS by default; a node not heard for 24 h is drawn faded (ismAgeOpacity). */
export const ISM_LIVE_RANGES = ISM_RANGES.slice(0, 3);
export const ISM_RANGE_HINT_LIVE = 'The receiver keeps 7 days of nodes; one not heard for 24 hours is drawn faded. The GALLERY keeps the days before.';
export const ISM_RANGE_HINT_GAL = 'ALL is every day still in the gallery — the oldest go when it is full.';
/** The rows heard within the range (`seen` = seconds since last heard). */
export function ismInRange<T extends { seen: number }>(rows: T[], range: string): T[] {
  const r = ISM_RANGES.find((x) => x.id === range);
  return !r || !isFinite(r.sec) ? rows : rows.filter((d) => d.seen <= r.sec);
}
/** A remembered choice, or the default (24 h live, ALL in the gallery). */
export function ismRangeOf(saved: string | null | undefined, live: boolean): string {
  const ok = (live ? ISM_LIVE_RANGES : ISM_RANGES).some((r) => r.id === saved);
  return ok ? (saved as string) : live ? '7d' : 'all';   // ★★★ beta98-2 live: 7 days (the receiver's keep)
}
/** ★ Several day cards → one node per network + id (or name): first heard the earliest, last heard the latest (its
 *  position, name and radio side the latest), times heard summed, background / live merged. ★★★ 12-14 bounded by this
 *  device's map ceiling (ismMergeCeiling — was a fixed 2000); what it leaves out, and what the cards themselves did not
 *  list, ride on the result as `notListed` (ismCaps.ts) for the status's "Not listed: N". */
export function ismGalMerge(cards: IsmGalNode[][], nowSec: number): IsmGalNode[] {
  const by = new Map<string, IsmGalNode>();
  const ceil = ismMergeCeiling(), dropped = new Set<string>();
  for (const c of cards) for (const n of c) {
    const k = `${n.kind}|${n.node || n.name}`;
    const had = by.get(k);
    if (!had) { if (by.size < ceil) by.set(k, { ...n }); else dropped.add(k); continue; }
    const newer = n.last > had.last ? n : had;
    // ★ beta96 the FEWEST hops of the days (0 = heard first-hand), the newer day's route
    const hops = had.hops === undefined ? n.hops : n.hops === undefined ? had.hops : Math.min(had.hops, n.hops);
    // ★★★ beta96 the radios: every card's (unknown if any card was untagged — the logs' rule)
    const radios = had.radios && n.radios ? [...new Set([...had.radios, ...n.radios])] : undefined;
    by.set(k, { ...newer, first: Math.min(had.first, n.first), last: Math.max(had.last, n.last), count: had.count + n.count,
                origin: had.origin === n.origin ? had.origin : 'both', hops, relays: newer.relays ?? (newer === n ? had.relays : n.relays), radios });
  }
  // ★ a STABLE key (network + id): a card fetched again must not move a marker to another node
  const merged = [...by.entries()].map(([k, n]) => ({ ...n, key: `${n.kind === "meshcore" ? "c" : "t"}:${n.node || n.name}`.slice(0, 40), seen: Math.max(0, nowSec - n.last), age: Math.max(0, nowSec - n.first) }));
  return ismWithNotListed(merged, dropped.size + cards.reduce((a, c) => a + ismNotListed(c), 0));
}
/** The band a "stations received" card is for ("ismnodes-868-2026-11-01" → "868"). */
export function ismNodeCardBand(s: string | undefined): string {
  const m = /^ismnodes-([^-]+)-\d{4}-\d\d-\d\d$/.exec(s || '');
  return m ? m[1] : '';
}
