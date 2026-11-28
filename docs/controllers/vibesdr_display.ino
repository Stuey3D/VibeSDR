// vibesdr_display.ino — show VibeSDR's frequency, mode, station and S-meter on a 16x2 I2C LCD.
// The VibeSDR display protocol, v1: docs/controllers/VIBESDR-DISPLAY-PROTOCOL.md
//
// Teensy (3.x / 4.x): Tools > USB Type > "MIDI" (or "Serial + MIDI"). Libraries: LiquidCrystal_I2C.
// Arduino Leonardo / Micro / Pro Micro: install MIDIUSB and see the note at the bottom.
//
// MIT License. Copyright (c) 2026 VibeSDR. Use it, change it, ship it in your controller.

#include <Wire.h>
#include <LiquidCrystal_I2C.h>

LiquidCrystal_I2C lcd(0x27, 16, 2);       // the usual address for a PCF8574 backpack; some are 0x3F

// F0 7D 56 53 <field> <data...> F7
void onSysEx(const uint8_t *data, uint16_t length, bool complete) {
  if (!complete || length < 6) return;                      // a long message can arrive in parts: wait for the end
  if (data[0] != 0xF0 || data[1] != 0x7D || data[2] != 0x56 || data[3] != 0x53) return;   // not VibeSDR's
  uint8_t field = data[4];
  const uint8_t *text = data + 5;
  uint16_t n = length - 6;                                  // the bytes between the field and F7
  if (field == 0x01 || field == 0x02) {                     // line 1 / line 2, 16 characters
    lcd.setCursor(0, field == 0x01 ? 0 : 1);
    for (uint16_t i = 0; i < 16; i++) lcd.write(i < n ? text[i] : ' ');
  }
  // field 0x03 is the S-meter (0-127): drive an LED bar or a meter needle with it if you have one.
}

void setup() {
  lcd.init();
  lcd.backlight();
  lcd.print("VibeSDR");
  usbMIDI.setHandleSystemExclusive(onSysEx);
}

void loop() {
  usbMIDI.read();                                           // keep reading: your wheels and buttons are sent from here too
}

// Arduino with MIDIUSB instead of a Teensy: MIDIUSB delivers SysEx in 3-byte packets (header 0x04 = start/continue,
// 0x05/0x06/0x07 = the end with 1/2/3 bytes). Collect them into a buffer until a packet with header 0x05-0x07 arrives,
// then call onSysEx(buffer, length, true).
