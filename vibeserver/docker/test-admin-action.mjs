// Ask a running VibeServer for one maintenance action exactly as the admin page does (web/client/src/admin.ts post('action')):
// GET /vibeserver/auth for a nonce, HMAC-SHA256(admin password, nonce) as the proof, POST /vibeserver/admin/action.
// Then follow the helper's log (GET /vibeserver/admin/maintenance-log, as the page polls it) until it has finished.
//
//   node test-admin-action.mjs http://127.0.0.1:48100 <admin password> <action> [timeout s]
//
// ★ Used by vibeserver/docker/test-docker.sh to prove the container's self-update end to end. No dependencies.
import { createHmac } from 'node:crypto';

const [base, pass, action, tmo = '600'] = process.argv.slice(2);
if (!base || !pass || !action) { console.error('usage: test-admin-action.mjs BASE PASSWORD ACTION [TIMEOUT_S]'); process.exit(2); }
const proof = async () => {
  const r = await fetch(`${base}/vibeserver/auth`, { cache: 'no-store' });
  const { nonce } = await r.json();
  if (!nonce) throw new Error('no nonce offered');
  return `vs_admin_nonce=${encodeURIComponent(nonce)}&vs_admin_auth=${createHmac('sha256', pass).update(nonce).digest('hex')}`;
};
const r = await fetch(`${base}/vibeserver/admin/action?${await proof()}`, { method: 'POST', body: JSON.stringify({ action }) });
const j = await r.json().catch(() => ({}));
console.log(`POST action=${action}: HTTP ${r.status} ${JSON.stringify(j)}`);
if (!r.ok) process.exit(1);

// ★ Follow the status the page polls. The server goes away during an update's restart — keep asking.
const end = Date.now() + Number(tmo) * 1000;
let last = '';
while (Date.now() < end) {
  await new Promise(res => setTimeout(res, 2000));
  try {
    const s = await (await fetch(`${base}/vibeserver/admin/maintenance-log?${await proof()}`, { cache: 'no-store' })).json();
    const log = String(s.text ?? '');
    if (log && log !== last) { process.stdout.write(log.slice(last.length && log.startsWith(last) ? last.length : 0)); last = log; }
    if (s.running === false && log) { console.log(`\n[done, exit ${s.exitCode}]`); process.exit(0); }
  } catch { /* restarting */ }
}
console.log('\n[timed out following the log]');
process.exit(3);
