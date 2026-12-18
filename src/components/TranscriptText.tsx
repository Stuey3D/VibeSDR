// TranscriptText.tsx — the TRANSCRIBE captions with every callsign heard as a QRZ.com link (V12, 2026-10-30). Stuart:
// "when using the transcription … detect a callsign and put a link to it".
//
// ★★ WHAT IS DRAWN: a call SPELLED OUT ("Golf Four Tango Papa Juliet", "Hotel Boston 9 Charlie Zebra Kilo") is REPLACED
//    in the caption by the call itself — G4TPJ, underlined, in the spots' link colour (CwView CallLink, the same tap →
//    qrz.com/db/<CALL> in the in-app browser). The words that were heard are kept as the link's accessibility label
//    ("G4TPJ, heard as Golf Four Tango Papa Juliet, on QRZ.com"), so a screen reader still says what was spoken; a call
//    written plainly (G4TPJ) is simply made a link where it stands.
// ★ TRANSLATED CAPTIONS ("   → …" under the source line): callsigns are found on the SOURCE line — a translator may
//    turn "Golf" into a word — and any the translation lost are added at its end ("· G4TPJ") so the link still shows.
// ★ CHEAP: the transcript is a growing string; each LINE is parsed once (a bounded cache keyed by the line) and lines
//    with no call stay joined in one plain string. Partials are never parsed — they live in the status line, not here.
import { useMemo } from 'react';
import { Text } from 'react-native';
import { transcriptPieces } from '../utils/spokenCallsign';
import { CallLink } from './CwView';
import { autoVfoBColour } from '../services/vfoAB';

/* ★ 12-18 THE TRANSLATION IN ITS OWN COLOUR (Stuart, a German QSO translated on 80 m: "make the translated text a contrasting
 *  colour so it stands out"). The "→" lines under each source line take the colour OPPOSITE the theme's text, by VFO B's
 *  own rule (autoVfoBColour: cyan, or amber when the text is blue) — Stuart: "like the VFO B that picks its colour as an
 *  opposite to VFO A that would be the way I'd do it". ★ Never one fixed colour: amber vanished on Nixie. */
export function translationColourFor(textColour: string | undefined): string {
  const c = String(textColour ?? '').trim();
  const rgb = /rgba?\(\s*(\d+)\s*,\s*(\d+)\s*,\s*(\d+)/i.exec(c);
  const hex = rgb ? '#' + [rgb[1], rgb[2], rgb[3]].map((v) => Math.min(255, +v).toString(16).padStart(2, '0')).join('') : c;
  return autoVfoBColour(hex);
}
const isTranslation = (line: string) => line.trimStart().startsWith('→');

/** The transcript's pieces (callsign links found across the WHOLE text, as before — a translation's calls come from its
 *  source line) with each plain piece cut at line ends, every line knowing whether it is a translation. */
type Piece = ReturnType<typeof transcriptPieces>[number];
function colourPieces(pieces: Piece[]): { p: Piece; tr: boolean }[] {
  const out: { p: Piece; tr: boolean }[] = [];
  let tr = false, lineStart = true;
  for (const p of pieces) {
    if (p.call) { out.push({ p, tr }); lineStart = false; continue; }
    const segs = p.text.split('\n');
    segs.forEach((seg, i) => {
      if (i > 0) lineStart = true;
      if (lineStart && seg.length) tr = isTranslation(seg);
      const text = i < segs.length - 1 ? seg + '\n' : seg;
      if (text) {
        const last = out[out.length - 1];
        if (last && !last.p.call && last.tr === tr) last.p = { ...last.p, text: last.p.text + text };
        else out.push({ p: { text }, tr });
      }
      if (seg.length) lineStart = false;
    });
  }
  return out;
}

export default function TranscriptText({ text, linkStyle, textColour }: { text: string; linkStyle: any; textColour?: string }) {
  const trColour = translationColourFor(textColour);
  const pieces = useMemo(() => colourPieces(transcriptPieces(text)), [text]);
  return (
    <>
      {pieces.map(({ p, tr }, i) => p.call
        ? <CallLink key={i} inline call={p.call} style={linkStyle}
            label={p.spoken && p.spoken !== p.call ? `${p.call}, heard as ${p.spoken}, on QRZ.com` : undefined}>{p.text}</CallLink>
        : <Text key={i} style={tr ? { color: trColour } : undefined}>{p.text}</Text>)}
    </>
  );
}
