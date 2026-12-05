#include "radios.h"
#include <rtl-sdr.h>
#include "airspyhf_source.h"
#include "sdrplay_source.h"
#include "hackrf_source.h"
#include "airspy_source.h"
#include "usrp_source.h"
#include "rx888_source.h"   // ★ V12 RX888 MkII (inline stub off Linux amd64/arm64 and the Mac)
#include "vibe_usrp_caps.h"
#include "icom_transport.h"
#include "vibe_serial.h"      // ★ configSerial — what a radio is known by in the config
#include <algorithm>
#include "sdr_presence.h"   // sysfsClaimedCounts
#if __has_include(<libusb.h>)
#  include <libusb.h>
#  define VIBE_HAVE_LIBUSB_H 1
#endif

namespace vibe {

std::vector<DetectedRadio> detectRadios() {
    std::vector<DetectedRadio> out;

    const uint32_t nRtl = rtlsdr_get_device_count();
    for (uint32_t i = 0; i < nRtl; i++) {
        DetectedRadio r;
        r.driver = "rtlsdr";
        char mfr[256] = {0}, prd[256] = {0}, ser[256] = {0};
        // ★ THE USB DESCRIPTOR, NOT librtlsdr's GUESS. rtlsdr_get_device_name() returns the TUNER
        //   chip's generic name — "Generic RTL2832U OEM" — which is identical across wildly
        //   different dongles and tells the owner nothing about which one they are looking at.
        if (rtlsdr_get_device_usb_strings(i, mfr, prd, ser) == 0 && prd[0]) {
            r.name = mfr[0] ? (std::string(mfr) + " " + prd) : std::string(prd);
            // ★★ CLEANED, like the Icom's (vibe_serial.h): an EEPROM serial is free text — `rtl_eeprom -s "my dongle"`
            //    writes a space validSerial refuses, so that dongle could never be added. A stock serial is unchanged.
            r.serial = configSerial(ser);
        } else {
            const char* n = rtlsdr_get_device_name(i);
            r.name = n ? n : "RTL-SDR";
        }
        r.driverIndex = (int)i;
        out.push_back(r);
    }

    const int nRsp = SdrplaySource::deviceCount();
    for (int i = 0; i < nRsp; i++) {
        DetectedRadio r;
        r.driver = "sdrplay";
        r.name   = SdrplaySource::deviceName(i);
        // ★ The API's name already ends with the serial ("SDRplay RSP1B 240513CA60"), and there is
        //   no USB serial to fall back on, so take it from there rather than inventing a lookup.
        const size_t sp = r.name.find_last_of(' ');
        if (sp != std::string::npos) r.serial = r.name.substr(sp + 1);
        r.driverIndex = i;
        out.push_back(r);
    }

    const int nAhf = AirspyHfSource::deviceCount();
    for (int i = 0; i < nAhf; i++) {
        DetectedRadio r;
        r.driver = "airspyhf";
        r.name   = AirspyHfSource::deviceName(i);
        // Named like "Airspy HF+ (DD52B980BE4946DA)".
        const size_t open = r.name.find('('), close = r.name.find(')');
        if (open != std::string::npos && close != std::string::npos && close > open + 1)
            r.serial = r.name.substr(open + 1, close - open - 1);
        r.driverIndex = i;
        out.push_back(r);
    }

    /* ★★ HackRF LAST, AND THAT ORDER IS DELIBERATE. detectRadios() decides the order radios
     *    appear in, and an EXPERIMENTAL driver nobody here can test should not push a working
     *    radio down the list on a machine that has both. It is also the only one that can be
     *    absent from the build entirely — deviceCount() returns 0 in that case, so this loop
     *    simply does not run and nothing else has to know. */
    const int nHrf = HackRfSource::deviceCount();
    for (int i = 0; i < nHrf; i++) {
        DetectedRadio r;
        r.driver = "hackrf";
        r.name   = HackRfSource::deviceName(i);
        // Named like "HackRF One (a1b2c3d4)" — the tail of the serial, see deviceName().
        const size_t open = r.name.find('('), close = r.name.find(')');
        if (open != std::string::npos && close != std::string::npos && close > open + 1)
            r.serial = r.name.substr(open + 1, close - open - 1);
        r.driverIndex = i;
        out.push_back(r);
    }

    /* ★★★ AIRSPY R2 / MINI — AFTER THE HACKRF, AND THAT ORDER IS THE CONTRACT TOO. Every
     *     VibeServer build must drive every radio we support (Stuart, 2026-09-28); the R2/Mini
     *     worked on Android from 2026-09-22 and the desktop never enumerated it at all, so a Pi
     *     with one attached reported "no radio". Appending it LAST keeps every flat index that
     *     existed before it exactly where it was — a config that says `--radio 2` still means
     *     the same hardware on a machine that gains an R2.
     *  ★ A different driver from the HF+ ("airspyhf"): different library, different gain model.
     *    Absent from the build = deviceCount() 0, so this loop does not run. */
    const int nAsp = AirspySource::deviceCount();
    for (int i = 0; i < nAsp; i++) {
        DetectedRadio r;
        r.driver = "airspy";
        r.name   = AirspySource::deviceName(i);
        // Named like "Airspy (0123456789ABCDEF)" — libairspy's 64-bit serial, see deviceName().
        const size_t open = r.name.find('('), close = r.name.find(')');
        if (open != std::string::npos && close != std::string::npos && close > open + 1)
            r.serial = r.name.substr(open + 1, close - open - 1);
        r.driverIndex = i;
        out.push_back(r);
    }

    /* ★★★ ICOM TRANSCEIVERS — LAST, so no existing flat index moves (receive only; docs/ICOM-SUPPORT-PLAN.md).
     *     NOT "every CP2102": that chip is in GPS units, programming leads and half the hobby world, and
     *     claiming one would detach its kernel driver from under whoever is using it. An Icom programs its
     *     model into the chip's USB serial ("IC-7300 03001234"), read from sysfs on Linux with nothing
     *     opened and nothing sent — that string IS the identity, and it is unique per radio. The radio
     *     must then still answer CI-V (19 00) at start, or IcomSource refuses it. */
    {
        int k = 0;
        for (const auto& u : icom::listUsbIcoms()) {
            DetectedRadio r;
            r.driver = "icom";
            /* ★★★ THE CONFIG SERIAL, NOT THE RAW ONE (2026-11-03, a real IC-7300 on a Pi 4): the USB serial is
             *     "IC-7300 03001234" with a SPACE, which validSerial and vibeserver-radios' unit-name check both
             *     refuse, so the radio could never be added or started. It is "IC-7300_03001234" here
             *     (icom::configSerialOf) — the number kept, so two 7300s stay two radios. The name reads the raw
             *     string: "Icom IC-7300 (03001234)". */
            r.name = icom::displayNameOf(u);
            r.serial = icom::configSerialOf(u);
            r.driverIndex = k++;
            out.push_back(r);
        }
    }

    /* ★★ V12: ETTUS USRP B2xx — LAST, after the Icom, so no existing flat index moves (EXPERIMENTAL, usrp_source.h).
     *  Our own claim-free descriptor walk, NOT uhd::device::find(), which loads firmware into every B2xx it meets.
     *  Absent from the build (armhf, i386) = deviceCount() 0, so this loop does not run and nothing is offered. */
    {
        const int nUsrp = UsrpSource::deviceCount();
        for (int i = 0; i < nUsrp; i++) {
            DetectedRadio r;
            r.driver = "usrp";
            r.name   = UsrpSource::deviceName(i);
            r.serial = UsrpSource::deviceSerial(i);
            r.driverIndex = i;
            out.push_back(r);
        }
    }

    /* ★★ V12: RX888 MkII — LAST, after the USRP, so no existing flat index moves (EXPERIMENTAL, rx888_source.h).
     *  Our own descriptor walk: a board still in the Cypress ROM bootloader (04b4:00f3) is listed with NO serial and a
     *  name that says its firmware loads when it starts — listing never loads anything. Absent from the build = none. */
    {
        const int nRx = Rx888Source::deviceCount();
        for (int i = 0; i < nRx; i++) {
            DetectedRadio r;
            r.driver = "rx888";
            r.name   = Rx888Source::deviceName(i);
            r.serial = Rx888Source::deviceSerial(i);
            r.driverIndex = i;
            out.push_back(r);
        }
    }

    for (size_t i = 0; i < out.size(); i++) {
        out[i].index = (int)i;
        /* ★★ EVERY SERIAL LEAVES HERE IN THE CONFIG FORM (vibe_serial.h) — a backstop for any driver whose own
         *  string could one day carry a byte the config, the status files and systemd cannot hold. Every serial
         *  seen so far (RTL, RSP, HF+, HackRF, R2/Mini, USRP) already fits and passes through unchanged; the Icom's
         *  and an RTL's free-text EEPROM serial are cleaned above, where they are read. */
        out[i].serial = configSerial(out[i].serial);
    }
    return out;
}

bool serialsCollide(const std::vector<DetectedRadio>& radios) {
    std::vector<std::string> seen;
    for (const auto& r : radios) {
        // ★ An EMPTY serial is not a collision on its own — it is simply no identity, which the
        //   caller handles differently (fall back to the port) than two radios claiming to be the
        //   same one.
        if (r.serial.empty()) continue;
        if (std::find(seen.begin(), seen.end(), r.serial) != seen.end()) return true;
        seen.push_back(r.serial);
    }
    return false;
}

UsbBusCounts usbBusCounts() {
    UsbBusCounts c;
#if VIBE_HAVE_LIBUSB_H
    /* ★★ A PRIVATE CONTEXT, and nothing but descriptors. libusb_get_device_descriptor() reads the
     *    copy the OS cached at enumeration (Linux: sysfs/usbfs, macOS: IOKit) — no open, no control
     *    transfer, no claim — so this cannot disturb a radio somebody is streaming. That matters:
     *    repeated USB probing has knocked running radios over before, and this runs only on demand. */
    libusb_context* ctx = nullptr;
    if (libusb_init(&ctx) != 0) return c;
    libusb_device** list = nullptr;
    const ssize_t n = libusb_get_device_list(ctx, &list);
    if (n >= 0) {
        c.ok = true;
        for (ssize_t i = 0; i < n; i++) {
            libusb_device_descriptor d{};
            if (libusb_get_device_descriptor(list[i], &d) != 0) continue;
            if (d.idVendor == 0x1df7) c.sdrplay++;
            else if (d.idVendor == 0x03eb && d.idProduct == 0x800c) c.airspyhf++;
            else if (d.idVendor == 0x1d50 && (d.idProduct == 0x6089 || d.idProduct == 0x604b
                                              || d.idProduct == 0xcc15)) c.hackrf++;
            else if (d.idVendor == 0x1d50 && d.idProduct == 0x60a1) c.airspy++;
            else if (usrpcaps::nameForUsbId(d.idVendor, d.idProduct)) c.usrp++;   // ★ V12 B2xx (vibe_usrp_caps.h)
            else if (d.idVendor == rx888::kVid && (d.idProduct == rx888::kPidFw || d.idProduct == rx888::kPidBoot)) c.rx888++;   // ★ V12 RX888
        }
        libusb_free_device_list(list, 1);
    }
    libusb_exit(ctx);
    // ★ librtlsdr's own table (dozens of VID:PIDs) — counted by the same descriptor walk inside it.
    if (c.ok) c.rtlsdr = (int)rtlsdr_get_device_count();
#endif
#if defined(__linux__)
    // ★★ WHO HAS CLAIMED WHAT, from sysfs — never by asking the device. See sysfsClaimedCounts.
    c.claimedOk = sysfsClaimedCounts("/sys/bus/usb/devices", c.claimedSdrplay, c.claimedAirspyhf,
                                     c.claimedHackrf, c.claimedAirspy, &c.claimedUsrp);
#endif
    return c;
}

}  // namespace vibe
