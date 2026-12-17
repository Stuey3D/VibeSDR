// The faceplate's resolved tokens for every chassis × display (src/constants/faceplate.ts), as JSON for the harness.
const f = await import('../../src/constants/faceplate.ts');
const out = {};
for (const chassis of ['default', 'silver', 'black']) for (const display of ['hyper', 'nixie', 'dot', 'seg']) {
  const base = f.DEFAULT_SETTINGS;
  const t = f.resolveFaceplate({ ...base, chassis, display, text: display === 'hyper' ? base.text : display === 'dot' ? 'green' : 'cyan',
                                 controls: chassis === 'default' ? 'green' : 'amber' });
  const c = t.chassis, d = t.deck;
  out[`${chassis}/${display}`] = { meterTrack: c.meterTrack, meterZones: c.meterZones, peakLine: c.peakLine, sqlHalo: c.sqlHalo,
    sqlLine: c.sqlLine, reading: d.reading, sqlClosed: d.sqlClosed, sqlGlow: d.sqlGlow, modeGlow: d.modeGlow, rgb: d.rgb,
    dspTagText: c.dspTagText, dspTagBorder: c.dspTagBorder, dspTagBg: c.dspTagBg, linkRate: c.linkRate };
}
console.log(JSON.stringify(out, null, 1));
