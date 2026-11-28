/**
 * ★★★ beta98 SATELLITES IS THE ONE-STOP SHOP (Stuart, 2026-11-28: "it should all be handled by the one-stop-shop SATELLITES
 * button"). The satellite decoders — METEOR LRPT, FUNcube telemetry, ORBCOMM, the transponder finder — are started ONLY by a
 * SATELLITES pick (or the server's unattended passes). No decoder menu lists them and no decoder box shows them, on the web
 * page, the app or the handheld. Any older way in (a decoder choice remembered from before, a shared-dial room running one,
 * a hand-rolled attach) opens the SATELLITES panel instead — where the satellite's own decoder, its picture and the
 * constellation card live. The server keeps decoding them for the satellite engine and the unattended passes: only the
 * client's entry point went.
 * ★ SSTV is NOT one of them: SSTV is an HF / VHF picture mode a listener decodes anywhere (the ISS's SSTV is a SATELLITES
 *   pick's decoder, but the SSTV key stays in the decoder menu for everything else). There is no APT decoder.
 */

/** The decoder keys / server extensions that only SATELLITES starts. */
export const SAT_ONLY_DECODERS = ['lrpt', 'fctlm', 'orbcomm', 'xpdr'] as const;
export type SatOnlyDecoder = (typeof SAT_ONLY_DECODERS)[number];

export function satOnlyDecoder(d: string | null | undefined): d is SatOnlyDecoder {
  return !!d && (SAT_ONLY_DECODERS as readonly string[]).includes(d);
}

/** Where a request to open decoder `d` goes: the SATELLITES panel for a satellite-only decoder, else its decoder box. */
export function decoderEntry(d: string | null | undefined): 'satellites' | 'decoder' {
  return satOnlyDecoder(d) ? 'satellites' : 'decoder';
}

/** What the SATELLITES panel's note says when it was opened from an older way in (null = opened from its own key). */
export function satRedirectNote(d: string | null | undefined): string | null {
  if (!satOnlyDecoder(d)) return null;
  const what = d === 'lrpt' ? 'METEOR pictures' : d === 'fctlm' ? 'FUNcube telemetry' : d === 'orbcomm' ? 'ORBCOMM' : 'The transponder finder';
  return `${what}: in SATELLITES now — pick the satellite (or its next pass) below.`;
}
