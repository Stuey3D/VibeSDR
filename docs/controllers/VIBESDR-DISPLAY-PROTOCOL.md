# The VibeSDR display protocol (v1)

A small, open MIDI SysEx protocol that lets a DIY controller with a screen (a Teensy, an Arduino, a Pico) show
what the receiver is doing: the frequency, the mode, the S-meter, the station name, the step and the VFO.
VibeSDR sends it from the web page (Chrome / Edge / Opera, Web MIDI) and from the app (iPhone, iPad, Mac, Android).

It is **off by default** for every device. Turn it on in **Menu → Controllers… → Advanced → Screen and lights**.

## Messages

One SysEx message per field. VibeSDR sends a field only when it changes, and sends each field at most **10 times a
second**. Sending never waits for the controller and never slows the controls down.

```
F0 7D 56 53 <field> <data …> F7
```

- `7D` is the MIDI manufacturer ID for non-commercial and educational use. No commercial device answers to it, so it
  is safe to send to anything.
- `56 53` is ASCII "VS".
- Every data byte is 7-bit (0–127). Text is printable ASCII (32–126). Any other character is sent as `?`.

| field | data | example |
|---|---|---|
| `01` | Line 1, 16 characters, padded with spaces: frequency and mode | `7.074.000 USB` |
| `02` | Line 2, 16 characters: the station (9) and the S-meter | `BBC R4    S9+10` |
| `03` | The S-meter, one byte 0–127 | `40` |
| `10` | The frequency in Hz, ASCII digits | `7074000` |
| `11` | The mode, up to 8 characters | `USB` |
| `12` | The station: RDS PS, DAB service label, up to 16 characters | `BBC R4` |
| `13` | The tuning step, up to 8 characters | `1k` |
| `14` | The VFO, one character | `A` |

A two-line 16×2 screen only needs fields `01` and `02`. Ignore any field you don't use, and ignore unknown fields:
later versions may add some.

## Lights

The lights are separate from the screen. When **Screen and lights** is on, each control that is mapped to a toggle
(mute, a decoder, AGC…) gets a Note On (velocity 127) or Note Off. A note button gets it on its own note; a CC
button gets CC value 127 or 0. A knob mapped to a level (volume, squelch, NR) gets its value back on its own CC, for
LED rings. The lights follow the receiver's state, including changes made on the screen or by another listener.

## Other screens

- **Mackie Control** surfaces (X-Touch, iCON, Platform M…) show their 2 × 56 character LCD with no setup: choose
  *Mackie Control screen*.
- Anything else can be described by a template in the device's profile (the exported JSON file). See
  `src/utils/controllers/output.ts` for the placeholders: `{text:N}`, `{u7}`, `{u14}`, `{nib:N}`, `{len}`, and CC / note
  outputs.

## Example

`vibesdr_display.ino` in this folder is a complete Teensy sketch for a 16×2 I2C LCD (about 40 lines). The same
code works on an Arduino with native USB MIDI (Leonardo, Micro, Pro Micro) using the MIDIUSB library.

## Sending us your controller

To add your controller as a built-in preset, send us:

1. A MIDI monitor dump of every control, in both directions (turn each wheel both ways, move each fader end to end,
   press each button). On a Mac use *MIDI Monitor*, on Windows *MIDI-OX*, or the monitor in your DAW.
2. The name your controller shows up as (for example "Teensy MIDI").
3. What its screen accepts, if it has one (or just use this protocol).

A preset is a JSON file. Adding one needs no code changes.
