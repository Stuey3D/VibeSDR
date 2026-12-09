// test-version.mjs — the version line under each server (index.js versionOf).
//   node directory/scripts/test-version.mjs
import assert from 'node:assert/strict';
const { versionOf } = await import(new URL('../src/index.js', import.meta.url));
// shown
for (const v of ['11.0.18', '11.0.0~b1', '12.0.0~beta103', '12.0.0~beta103r5', '12.0.0~beta103r12', '12.0.0~beta100-local1', '12.0.0~rc4'])
  assert.equal(versionOf(v), v, v);
// ★★ 12-09 the hotfix form that vanished: 9 characters after the ~
assert.equal(versionOf('12.0.0~beta103r5'), '12.0.0~beta103r5');
// not shown: not a version string
for (const v of ['', 'VibeServer', '12.0.0~', '12.0.0~-x', '12.0.0~beta<b>', '12.0.0 beta', '12.0.0~' + 'a'.repeat(25), 'v12.0.0', null, undefined, 12])
  assert.equal(versionOf(v), '', String(v));
console.log('test-version: ok');
