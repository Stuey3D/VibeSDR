/**
 * The RDS IDENTITY in an OpenWebRX / OWRX+ WFM metadata message (12-12). Both pass redsea's JSON through: `"pi":"0xC201"` on
 * every group, `"ecc":"0xe1"` (or a number) once group 1A has been seen. The app read only `ps` + `radiotext`, so an OWRX
 * station had no PI — no identity-keyed logo, no "PI:" in the station strip, and no RadioDNS programme info.
 * ★ Pure, so the test can load it without the adapter's React Native imports.
 */
export function owrxRdsIdentity(v: { pi?: unknown; ecc?: unknown } | null | undefined): { pi?: string; ecc?: number } {
  const out: { pi?: string; ecc?: number } = {};
  if (!v) return out;
  const p = typeof v.pi === 'number' ? v.pi.toString(16) : typeof v.pi === 'string' ? v.pi.trim().replace(/^0x/i, '') : '';
  if (/^[0-9a-f]{1,4}$/i.test(p)) {
    const s = p.toUpperCase().padStart(4, '0');
    if (s !== '0000') out.pi = s;
  }
  const e = typeof v.ecc === 'number' ? v.ecc
          : typeof v.ecc === 'string' && /^\s*(0x)?[0-9a-f]{1,2}\s*$/i.test(v.ecc) ? parseInt(v.ecc.trim().replace(/^0x/i, ''), 16) : NaN;
  if (Number.isInteger(e) && e > 0 && e <= 0xff) out.ecc = e;
  return out;
}
