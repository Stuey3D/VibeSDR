// vibe_lora_service.h — V12 ISM mode's LoRa engine: the channel plans by band, the governor that decides how many
// channel × spreading-factor detectors run, and the worker thread that channelises the capture and runs them.
// docs/v12/LORA-MESH.md.
//
// ★★★ ITS OWN THREADS, AND IT DROPS RATHER THAN WAITS (Network > Audio > Spectrum > Decoders — ADS-B's and ISM's rule).
//     feed() copies the block and returns; a full queue (half a second of capture) loses its OLDEST block and counts it.
// ★★★ THREE THREADS (2026-10-31, the Pi 2 thread split): vibe-lora the channeliser's capture FFT and each channel's bins
//     × filter; vibe-lora2 each channel's inverse FFT, rotation and resampler; vibe-lora3 the detectors. The later two one
//     notch lower. Half a second of work may wait before each; past that the OLDEST goes, counted with the rest. On the
//     Pi 2 the default 433 set was one thread at ~70 % of a core, the 868 default set (five channels, twenty detectors)
//     over a whole core (it dropped). Cut where the Pi 2's own profile put the weight: the FFT, the channels, the detectors.
//     The sensor decoder (vibe_ism_service.h) has its own queue, so a LoRa backlog never costs a weather station.
// ★★ ONLY CHANNELS INSIDE THE CAPTURE RUN. A plan channel whose edge falls past ±45 % of the capture rate is left out
//    (the report says how many the capture holds).
#pragma once
#include "vibe_lora.h"
#include "vibe_ism_bands.h"   // ★ vibeism::Region — the 902–928 MHz plans follow the receiver's region
#include "vibe_lorawan.h"
#include "vibe_meshtastic.h"
#include "vibe_meshcore.h"
#include "vibe_lora_ham.h"   // ★ V12 LoRa-APRS, FANET, MeshCom
#include "vibe_lora_discover.h"   // ★ V12 2026-11-12: LoRa channels found on air
#include "vibe_thread.h"
#include <atomic>
#include <cstdlib>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

namespace vibelora {

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  THE CHANNEL PLANS — what is listened for, by band
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
struct PlanCh {
    const char* name;          ///< "LoRaWAN 868.1"
    const char* net;           ///< "lorawan" | "meshtastic" | "meshcore" | "loraaprs" | "fanet" | "meshcom" — what is
                               ///<   expected there (the sync word decides, then this)
    double hz, bw;
    std::vector<int> sfs;
    std::vector<uint8_t> syncs;
    bool inv;                  ///< inverted IQ (LoRaWAN downlinks)
    int tier;                  ///< 0 = the default set (runs on the minimum-spec Pi 2); 1, 2 = added as the budget allows
    unsigned home = 0;         ///< ★ 902–928 MHz: the regions (homeBit) whose network this is; 0 = everywhere. Away from
                               ///<   home a channel drops to tier 2 (still there with the budget or "lora+all")
    bool found = false;        ///< ★ a channel FOUND ON AIR (vibe_lora_discover.h), not a standard one
};
inline unsigned homeBit(vibeism::Region r) { return 1u << unsigned(r); }
/** A channel's tier where the receiver is: its own at home and where the region is unknown (no position set: every
 *  region's default set — at most 17.6 units, on the 915 band, against 868's 25.85), tier 2 anywhere else. Each mesh
 *  band's own main channel has no home — it is what the band is named for. */
inline int tierAt(const PlanCh& c, vibeism::Region r) {
    if (!c.home || r == vibeism::Region::Unknown || (c.home & homeBit(r))) return c.tier;
    return 2;
}
/** ★ Sources per channel in LORA-MESH.md §Plans: LoRaWAN Regional Parameters (EU868 default channels 868.1/.3/.5 and the
 *  common 867.1-867.9 additions, RX2 869.525; EU433 433.175/.375/.575; US915 sub-band 8; US915 902.3 + 0.2n, AU915
 *  915.2 + 0.2n and 915.9 + 1.6n, AS923 923.2/923.4 − offsets — TTN lorawan-stack pkg/band, lorawan-frequency-plans,
 *  where BR is listed under AU_915_928); meshtastic.org radio-settings
 *  (EU_868 869.4-869.65 MHz, one 250 kHz slot at 869.525; EU_433 433-434 MHz, LongFast on 433.875); MeshCore's preset
 *  list (EU/UK Narrow 869.618 SF8 BW62.5; NL/PT/SK/HU 869.618 SF7; CZ 869.432 SF7; EU 433 Narrow 433.650 SF8;
 *  api.meshcore.nz/api/v1/config 2026-11-12: USA/Canada 910.525 SF7 BW62.5; Costa Rica 910.525 SF11 BW125; Australia
 *  915.800 SF10 BW250, (Mid) 915.075 SF9 BW125; "Australia: SA, WA" and Brazil 923.125 SF8 BW62.5 CR4/8 — meshcore.com.br
 *  /configuracao tells Brazil to pick it; Vietnam 920.250 SF8 BW62.5; Thailand 921.000 SF7 BW62.5). */
inline const std::vector<PlanCh>& planFor(const std::string& band) {
    static const std::vector<uint8_t> LW = {0x34, 0x12}, MT = {0x2B, 0x12}, MC = {0x12};
    /* ★ V12 2026-11-16 (vibe_lora_ham.h): LoRa-APRS sync 0x12 (the lora-aprs firmware's), FANET 0xF1 (protocol.txt),
     *  MeshCom 0x2B (MeshCom's LoRa settings). */
    static const std::vector<uint8_t> LA = {0x12}, FN = {0xF1}, MX = {0x2B};
    static const std::vector<int> ALL = {7, 8, 9, 10, 11, 12};
    static const std::vector<PlanCh> eu868 = {
        {"Meshtastic LongFast 869.525", "meshtastic", 869.525e6, 250e3, {11}, MT, false, 0},
        {"MeshCore EU/UK 869.618", "meshcore", 869.618e6, 62.5e3, {8}, MC, false, 0},
        {"LoRaWAN 868.1", "lorawan", 868.1e6, 125e3, ALL, LW, false, 0},
        {"LoRaWAN 868.3", "lorawan", 868.3e6, 125e3, ALL, LW, false, 0},
        {"LoRaWAN 868.5", "lorawan", 868.5e6, 125e3, ALL, LW, false, 0},
        /* ★ V12 FANET (paragliders, hang gliders, gliders — protocol.txt: 868.2 MHz SF7 250 kHz). Tier 1, FIRST of it: busy
         *  on flying days, silent the rest of the week, so not in the Pi 2's default set — on wherever the budget allows. */
        {"FANET 868.2", "fanet", 868.2e6, 250e3, {7}, FN, false, 1},
        {"MeshCore 869.618 SF7", "meshcore", 869.618e6, 62.5e3, {7}, MC, false, 1},
        {"Meshtastic 869.525 other presets", "meshtastic", 869.525e6, 250e3, {7, 8, 9, 10}, MT, false, 1},
        {"LoRaWAN 867.1", "lorawan", 867.1e6, 125e3, ALL, LW, false, 1},
        {"LoRaWAN 867.3", "lorawan", 867.3e6, 125e3, ALL, LW, false, 1},
        {"LoRaWAN 867.5", "lorawan", 867.5e6, 125e3, ALL, LW, false, 1},
        {"LoRaWAN 867.7", "lorawan", 867.7e6, 125e3, ALL, LW, false, 1},
        {"LoRaWAN 867.9", "lorawan", 867.9e6, 125e3, ALL, LW, false, 1},
        {"LoRaWAN RX2 869.525 (downlink)", "lorawan", 869.525e6, 125e3, {9, 12}, LW, true, 2},
        {"Meshtastic LongModerate 869.4625", "meshtastic", 869.4625e6, 125e3, {11}, MT, false, 2},
        {"Meshtastic LongModerate 869.5875", "meshtastic", 869.5875e6, 125e3, {11}, MT, false, 2},
        {"MeshCore CZ 869.432", "meshcore", 869.432e6, 62.5e3, {7}, MC, false, 2},
    };
    static const std::vector<PlanCh> eu433 = {
        {"Meshtastic LongFast 433.875", "meshtastic", 433.875e6, 250e3, {11}, MT, false, 0},
        {"MeshCore EU 433 Narrow 433.650", "meshcore", 433.650e6, 62.5e3, {8}, MC, false, 0},
        /* ★ V12 LoRa-APRS (433.775 MHz SF12 125 kHz CR 4/5 — the amateur trackers and iGates of Europe): the default set,
         *  1.5 units (one SF12 detector). MeshCom (433.175 MHz SF11 250 kHz CR 4/6, mostly Austria and Germany): tier 1. */
        {"LoRa APRS 433.775", "loraaprs", 433.775e6, 125e3, {12}, LA, false, 0},
        {"MeshCom 433.175", "meshcom", 433.175e6, 250e3, {11}, MX, false, 1},
        {"LoRaWAN 433.175", "lorawan", 433.175e6, 125e3, ALL, LW, false, 1},
        {"LoRaWAN 433.375", "lorawan", 433.375e6, 125e3, ALL, LW, false, 1},
        {"LoRaWAN 433.575", "lorawan", 433.575e6, 125e3, ALL, LW, false, 1},
        {"MeshCore EU 433 Long Range 433.650", "meshcore", 433.650e6, 250e3, {11}, MC, false, 2},
        {"MeshCore PT 433.375", "meshcore", 433.375e6, 62.5e3, {9}, MC, false, 2},
        /* ★ V12 2026-11-16 — the rest of 433's amateur and mesh channels (docs/v12/LORA-MESH.md §LoRa-APRS / MeshCom;
         *  sources: the LoRa_APRS_Tracker / iGate default profiles, MeshCom-Firmware country_profile.cpp, Meshtastic's
         *  djb2 slot for "LongFast" in UA_433 and ANZ_433). Poland's LoRa APRS "1200 bps" profile is busy there: tier 1. */
        {"LoRa APRS PL 434.855 (1200 bps)", "loraaprs", 434.855e6, 125e3, {9}, LA, false, 1},
        {"MeshCom LA/ON 433.175 SF10", "meshcom", 433.175e6, 125e3, {10}, MX, false, 2},
        {"MeshCom LA 433.925 SF10", "meshcom", 433.925e6, 125e3, {10}, MX, false, 2},
        {"Meshtastic UA_433 LongFast 434.375", "meshtastic", 434.375e6, 250e3, {11}, MT, false, 2},
        {"Meshtastic ANZ_433 LongFast 434.425", "meshtastic", 434.425e6, 250e3, {11}, MT, false, 2, homeBit(vibeism::Region::Oceania)},
    };
    /* ★★ V12 2026-11-16 — THE UK's LoRa APRS (vibe_ism_bands.h "439"): 439.9125 MHz, SF12 125 kHz CR 4/5 as on 433.775
     *  (OARC wiki packet:lora), and MeshCom UK on the same frequency at SF10 125 kHz CR 4/6 (MeshCom country profile). */
    static const std::vector<PlanCh> b439 = {
        {"LoRa APRS UK 439.9125", "loraaprs", 439.9125e6, 125e3, {12}, LA, false, 0},
        {"MeshCom UK 439.9125", "meshcom", 439.9125e6, 125e3, {10}, MX, false, 1},
    };
    /* ★★ V12 2026-11-12 — THE 902–928 MHz PLANS (LORA-MESH.md §Plans, a source for every line). `home` = the regions
     *  whose network a channel is (tierAt): at home its tier, unknown position one lower, elsewhere tier 2 — so a Pi 2
     *  (the default tier only) in Brazil runs Brazil's channels, not Asia's. Meshtastic slots are djb2(preset name) %
     *  slots (firmware RadioInterface.cpp; checked in test-lora); MeshCore's from its preset list (api.meshcore.nz). */
    using vibeism::Region;
    static const unsigned NA = homeBit(Region::NorthAmerica), SA = homeBit(Region::SouthAmerica),
                          OC = homeBit(Region::Oceania), AS = homeBit(Region::Asia);
    static const std::vector<int> SF7_10 = {7, 8, 9, 10};
    /* ★ US915 FSB2 (903.9–905.3, TTN's and most public US networks') is the 904 block's (beta72, below). The 915 band's
     *  FSB8 914.3–914.9 stays for whoever uses it. */
    static const std::vector<PlanCh> b907 = {
        {"Meshtastic US LongFast 906.875", "meshtastic", 906.875e6, 250e3, {11}, MT, false, 0},
        {"Meshtastic BR_902 MediumFast 906.625", "meshtastic", 906.625e6, 250e3, {9}, MT, false, 1, SA},
    };
    static const std::vector<PlanCh> b910 = {
        {"MeshCore USA/Canada 910.525", "meshcore", 910.525e6, 62.5e3, {7}, MC, false, 0},
        {"MeshCore Costa Rica 910.525", "meshcore", 910.525e6, 125e3, {11}, MC, false, 1, NA},
        {"LoRaWAN US915 909.9", "lorawan", 909.9e6, 125e3, SF7_10, LW, false, 2, NA},
        {"LoRaWAN US915 910.1", "lorawan", 910.1e6, 125e3, SF7_10, LW, false, 2, NA},
        {"LoRaWAN US915 910.3", "lorawan", 910.3e6, 125e3, SF7_10, LW, false, 2, NA},
        {"LoRaWAN US915 910.7", "lorawan", 910.7e6, 125e3, SF7_10, LW, false, 2, NA},
        {"LoRaWAN US915 910.9", "lorawan", 910.9e6, 125e3, SF7_10, LW, false, 2, NA},
        {"LoRaWAN US915 911.1", "lorawan", 911.1e6, 125e3, SF7_10, LW, false, 2, NA},
    };
    /* The 915 band (the radio at 915.25 at 2.4 MS/s: 914.17–916.33). ★ Brazil's MeshCore users pick from the AUSTRALIAN
     *  presets (meshcore.com.br: "Australia: SA, WA, Brazil"), so AU's 915.8 and 915.075 are at home in South America
     *  too; Brazil's LoRaWAN is AU915 (TTN frequency-plans.yml lists BR under AU_915_928). */
    static const std::vector<PlanCh> b915 = {
        {"MeshCore Australia 915.800", "meshcore", 915.8e6, 250e3, {10}, MC, false, 0, OC | SA},
        {"MeshCore Australia (Mid) 915.075", "meshcore", 915.075e6, 125e3, {9}, MC, false, 0, OC | SA},
        {"LoRaWAN AU915 915.2", "lorawan", 915.2e6, 125e3, SF7_10, LW, false, 0, SA | OC},
        {"LoRaWAN US915 914.3", "lorawan", 914.3e6, 125e3, SF7_10, LW, false, 0, NA},
        {"LoRaWAN US915 914.5", "lorawan", 914.5e6, 125e3, SF7_10, LW, false, 0, NA},
        {"LoRaWAN US915 914.7", "lorawan", 914.7e6, 125e3, SF7_10, LW, false, 1, NA},
        {"LoRaWAN US915 914.9", "lorawan", 914.9e6, 125e3, SF7_10, LW, false, 1, NA},
        {"LoRaWAN AU915 915.4", "lorawan", 915.4e6, 125e3, SF7_10, LW, false, 1, SA | OC},
        {"LoRaWAN AU915 915.6", "lorawan", 915.6e6, 125e3, SF7_10, LW, false, 1, SA | OC},
        {"LoRaWAN AU915 915.8", "lorawan", 915.8e6, 125e3, SF7_10, LW, false, 2, SA | OC},
        {"LoRaWAN AU915 916.0", "lorawan", 916.0e6, 125e3, SF7_10, LW, false, 2, SA | OC},
        {"LoRaWAN AU915 916.2", "lorawan", 916.2e6, 125e3, SF7_10, LW, false, 2, SA | OC},
        {"LoRaWAN AU915 915.9 (500 kHz)", "lorawan", 915.9e6, 500e3, {8}, LW, false, 2, SA | OC},
        /* ✗ LoRa APRS's 915.000 profile (the LoRa_APRS_Tracker default list) is NOT a plan channel: how widely it is used is
         *  unclear, and adaptive discovery (vibe_lora_discover.h) finds a busy unknown channel there by itself. */
    };
    static const std::vector<PlanCh> b920 = {
        {"Meshtastic ANZ LongFast 919.875", "meshtastic", 919.875e6, 250e3, {11}, MT, false, 0},
        {"MeshCore Vietnam 920.250", "meshcore", 920.25e6, 62.5e3, {8}, MC, false, 0, AS},
        {"MeshCore Thailand 921.000", "meshcore", 921.0e6, 62.5e3, {7}, MC, false, 0, AS},
        {"LoRaWAN AS923-2 921.4", "lorawan", 921.4e6, 125e3, SF7_10, LW, false, 1, AS},
        {"LoRaWAN AS923-2 921.6", "lorawan", 921.6e6, 125e3, SF7_10, LW, false, 1, AS},
        /* ★ V12 FANET zone 2 (protocol.txt: 920.8 MHz SF7 500 kHz — the Americas, Australia/NZ, Japan, China). 4 units for
         *  one SF7 detector at 500 kHz and little traffic: tier 2 (the budget, or "every channel"). */
        {"FANET zone 2 920.8", "fanet", 920.8e6, 500e3, {7}, FN, false, 2},
    };
    static const std::vector<PlanCh> b923 = {
        {"MeshCore Brazil / AU 923.125", "meshcore", 923.125e6, 62.5e3, {8}, MC, false, 0},
        {"Meshtastic JP LongFast 923.375", "meshtastic", 923.375e6, 250e3, {11}, MT, false, 0, AS},
        {"Meshtastic KR/MY LongFast 922.875", "meshtastic", 922.875e6, 250e3, {11}, MT, false, 0, AS},
        {"Meshtastic TW/TH LongFast 923.875", "meshtastic", 923.875e6, 250e3, {11}, MT, false, 0, AS},
        {"LoRaWAN AS923 923.2", "lorawan", 923.2e6, 125e3, SF7_10, LW, false, 1, AS},
        {"LoRaWAN AS923 923.4", "lorawan", 923.4e6, 125e3, SF7_10, LW, false, 1, AS},
        {"MeshCore 923.125 SF7", "meshcore", 923.125e6, 62.5e3, {7}, MC, false, 2},
    };
    /* ★★ V12 beta72 — THE WORLD BLOCKS' PLANS (docs/v12/LORA-WORLD-BANDS.md: Meshtastic slots computed from the firmware's
     *  djb2 formula and checked in test-lora; MeshCore from its preset list; LoRaWAN from RP002-1.0.4 / TTN frequency
     *  plans). Tier 0 = each block's regional DEFAULT channels — what a Pi 2 runs; `home` drops another region's defaults
     *  to tier 2 where the server's position is known. LoRaWAN uplinks SF7–10 where the plan's dwell limit caps them
     *  (US915/AU915/AS923), SF7–12 elsewhere. 500 kHz downlinks are 4× an SF's cost at 125 k: tier 2 only. */
    static const unsigned IN = homeBit(Region::India), CN = homeBit(Region::China);
    static const std::vector<PlanCh> b479 = {
        {"Meshtastic CN LongFast 478.875", "meshtastic", 478.875e6, 250e3, {11}, MT, false, 0},
        {"LoRaWAN CN470 479.9 (join)", "lorawan", 479.9e6, 125e3, {7, 8, 9, 10, 11}, LW, false, 0, CN},
    };
    static const std::vector<PlanCh> b865 = {
        {"Meshtastic IN LongFast 865.875", "meshtastic", 865.875e6, 250e3, {11}, MT, false, 0},
        {"Meshtastic NZ_865 LongFast 864.875", "meshtastic", 864.875e6, 250e3, {11}, MT, false, 0, OC},
        /* ★ SF7–11 in the default set and SF12 at tier 2: with SF12 the block's default set (no position) cost 28.1 units
         *  against the 868 band's 25.85 — the Pi 2's measured budget */
        {"LoRaWAN IN865 865.0625", "lorawan", 865.0625e6, 125e3, {7, 8, 9, 10, 11}, LW, false, 0, IN},
        {"LoRaWAN IN865 865.4025", "lorawan", 865.4025e6, 125e3, {7, 8, 9, 10, 11}, LW, false, 0, IN},
        {"LoRaWAN IN865 865.985", "lorawan", 865.985e6, 125e3, {7, 8, 9, 10, 11}, LW, false, 0, IN},
        {"LoRaWAN IN865 865.0625 SF12", "lorawan", 865.0625e6, 125e3, {12}, LW, false, 2, IN},
        {"LoRaWAN IN865 865.4025 SF12", "lorawan", 865.4025e6, 125e3, {12}, LW, false, 2, IN},
        {"LoRaWAN IN865 865.985 SF12", "lorawan", 865.985e6, 125e3, {12}, LW, false, 2, IN},
        {"Meshtastic EU_866 LiteFast 866.3", "meshtastic", 866.3e6, 125e3, {9}, MT, false, 1},
        {"Meshtastic EU_866 LiteSlow 865.7", "meshtastic", 865.7e6, 125e3, {10}, MT, false, 1},
        {"LoRaWAN IN865 RX2 866.55 (downlink)", "lorawan", 866.55e6, 125e3, {10}, LW, true, 2, IN},
    };
    static const std::vector<PlanCh> b867 = {
        {"Meshtastic KZ_863 LongFast 866.875", "meshtastic", 866.875e6, 250e3, {11}, MT, false, 0},
        {"Meshtastic NP_865 LongFast 867.875", "meshtastic", 867.875e6, 250e3, {11}, MT, false, 0},
        {"LoRaWAN 867.1", "lorawan", 867.1e6, 125e3, ALL, LW, false, 1},
        {"LoRaWAN 867.3", "lorawan", 867.3e6, 125e3, ALL, LW, false, 1},
        {"LoRaWAN 867.5", "lorawan", 867.5e6, 125e3, ALL, LW, false, 1},
        {"LoRaWAN 867.7", "lorawan", 867.7e6, 125e3, ALL, LW, false, 1},
        {"LoRaWAN 867.9", "lorawan", 867.9e6, 125e3, ALL, LW, false, 1},
    };
    /* US915 FSB2 = channels 8–15 (902.3 + 0.2n) + the 500 kHz channel 65 (903.0 + 1.6n) — TTN US_902_928_FSB_2 */
    static const std::vector<PlanCh> b904 = {
        {"LoRaWAN US915 FSB2 903.9", "lorawan", 903.9e6, 125e3, SF7_10, LW, false, 0, NA},
        {"LoRaWAN US915 FSB2 904.1", "lorawan", 904.1e6, 125e3, SF7_10, LW, false, 0, NA},
        {"LoRaWAN US915 FSB2 904.3", "lorawan", 904.3e6, 125e3, SF7_10, LW, false, 0, NA},
        {"LoRaWAN US915 FSB2 904.5", "lorawan", 904.5e6, 125e3, SF7_10, LW, false, 0, NA},
        {"Meshtastic BR_902 LongFast 903.875", "meshtastic", 903.875e6, 250e3, {11}, MT, false, 0, SA},
        {"LoRaWAN US915 FSB2 904.7", "lorawan", 904.7e6, 125e3, SF7_10, LW, false, 1, NA},
        {"LoRaWAN US915 FSB2 904.9", "lorawan", 904.9e6, 125e3, SF7_10, LW, false, 1, NA},
        {"LoRaWAN US915 FSB2 905.1", "lorawan", 905.1e6, 125e3, SF7_10, LW, false, 1, NA},
        {"LoRaWAN US915 FSB2 905.3", "lorawan", 905.3e6, 125e3, SF7_10, LW, false, 1, NA},
        {"LoRaWAN US915 FSB2 904.6 (500 kHz)", "lorawan", 904.6e6, 500e3, {8}, LW, false, 2, NA},
    };
    static const std::vector<PlanCh> b913 = {
        {"Meshtastic US MediumFast 913.125", "meshtastic", 913.125e6, 250e3, {9}, MT, false, 0, NA},
        {"LoRaWAN US915 913.5", "lorawan", 913.5e6, 125e3, SF7_10, LW, false, 2, NA},
        {"LoRaWAN US915 913.7", "lorawan", 913.7e6, 125e3, SF7_10, LW, false, 2, NA},
        {"LoRaWAN US915 913.9", "lorawan", 913.9e6, 125e3, SF7_10, LW, false, 2, NA},
        {"LoRaWAN US915 914.1", "lorawan", 914.1e6, 125e3, SF7_10, LW, false, 2, NA},
    };
    /* AU915 FSB2 = channels 8–15 (915.2 + 0.2n) + 500 kHz channel 65 (915.9 + 1.6n) — TTN AU_915_928_FSB_2 */
    static const std::vector<PlanCh> b917 = {
        {"MeshCore NZ Narrow 917.375", "meshcore", 917.375e6, 62.5e3, {7}, MC, false, 0, OC},
        {"MeshCore Australia (Narrow) 916.575", "meshcore", 916.575e6, 62.5e3, {7}, MC, false, 0, OC | SA},
        {"Meshtastic SG/PH LongFast 917.875", "meshtastic", 917.875e6, 250e3, {11}, MT, false, 0, AS},
        {"LoRaWAN AU915 FSB2 916.8", "lorawan", 916.8e6, 125e3, SF7_10, LW, false, 0, OC | SA},
        {"LoRaWAN AU915 FSB2 917.0", "lorawan", 917.0e6, 125e3, SF7_10, LW, false, 0, OC | SA},
        {"LoRaWAN AS923-3 916.6", "lorawan", 916.6e6, 125e3, SF7_10, LW, false, 0, AS},
        {"LoRaWAN AS923-4 917.3", "lorawan", 917.3e6, 125e3, SF7_10, LW, false, 1},
        {"LoRaWAN AS923-4 917.5", "lorawan", 917.5e6, 125e3, SF7_10, LW, false, 1},
        {"LoRaWAN AU915 FSB2 917.2", "lorawan", 917.2e6, 125e3, SF7_10, LW, false, 1, OC | SA},
        {"LoRaWAN AU915 FSB2 917.4", "lorawan", 917.4e6, 125e3, SF7_10, LW, false, 1, OC | SA},
        {"LoRaWAN AU915 FSB2 917.6", "lorawan", 917.6e6, 125e3, SF7_10, LW, false, 1, OC | SA},
        {"LoRaWAN AU915 FSB2 917.8", "lorawan", 917.8e6, 125e3, SF7_10, LW, false, 1, OC | SA},
        {"LoRaWAN AU915 FSB2 918.0", "lorawan", 918.0e6, 125e3, SF7_10, LW, false, 2, OC | SA},
        {"LoRaWAN AU915 FSB2 918.2", "lorawan", 918.2e6, 125e3, SF7_10, LW, false, 2, OC | SA},
        {"MeshCore NZ Gisborne 917.375", "meshcore", 917.375e6, 250e3, {11}, MC, false, 2, OC},
        {"LoRaWAN AU915 FSB2 917.5 (500 kHz)", "lorawan", 917.5e6, 500e3, {8}, LW, false, 2, OC | SA},
    };
    static const std::vector<PlanCh> b922 = {
        {"LoRaWAN AS923-2 921.4", "lorawan", 921.4e6, 125e3, SF7_10, LW, false, 0, AS},
        {"LoRaWAN AS923-2 921.6", "lorawan", 921.6e6, 125e3, SF7_10, LW, false, 0, AS},
        {"LoRaWAN KR920 922.1", "lorawan", 922.1e6, 125e3, ALL, LW, false, 0, AS},
        {"MeshCore Thailand 921.000", "meshcore", 921.0e6, 62.5e3, {7}, MC, false, 0, AS},
        {"LoRaWAN KR920 922.3", "lorawan", 922.3e6, 125e3, ALL, LW, false, 1, AS},
        {"LoRaWAN KR920 922.5", "lorawan", 922.5e6, 125e3, ALL, LW, false, 1, AS},
        {"LoRaWAN KR920 RX2 921.9 (downlink)", "lorawan", 921.9e6, 125e3, {12}, LW, true, 2, AS},
    };
    static const std::vector<PlanCh> b925 = {
        {"LoRaWAN UZ923 926.2 (draft)", "lorawan", 926.2e6, 125e3, SF7_10, LW, false, 0},
        {"Meshtastic US MediumTurbo 925.25", "meshtastic", 925.25e6, 500e3, {9}, MT, false, 1, NA},
        {"LoRaWAN US/AU 925.1 (downlink, 500 kHz)", "lorawan", 925.1e6, 500e3, {7, 8, 9, 10, 11, 12}, LW, true, 2, NA | OC | SA},
        {"LoRaWAN US/AU 925.7 (downlink, 500 kHz)", "lorawan", 925.7e6, 500e3, {7, 8, 9, 10, 11, 12}, LW, true, 2, NA | OC | SA},
    };
    static const std::vector<PlanCh> b927 = {
        {"MeshCore USA Southern California 927.875", "meshcore", 927.875e6, 62.5e3, {7}, MC, false, 0},
        {"LoRaWAN UZ923 926.4 (draft)", "lorawan", 926.4e6, 125e3, SF7_10, LW, false, 1},
        {"LoRaWAN UZ923 926.6 (draft)", "lorawan", 926.6e6, 125e3, SF7_10, LW, false, 1},
        {"LoRaWAN UZ923 926.8 (draft)", "lorawan", 926.8e6, 125e3, SF7_10, LW, false, 1},
        {"LoRaWAN US/AU 926.9 (downlink, 500 kHz)", "lorawan", 926.9e6, 500e3, {7, 8, 9, 10, 11, 12}, LW, true, 2, NA | OC | SA},
        {"LoRaWAN US/AU 927.5 (downlink, 500 kHz)", "lorawan", 927.5e6, 500e3, {7, 8, 9, 10, 11, 12}, LW, true, 2, NA | OC | SA},
    };
    static const std::vector<PlanCh> none;
    if (band == "479") return b479;
    if (band == "865") return b865;
    if (band == "867") return b867;
    if (band == "904") return b904;
    if (band == "913") return b913;
    if (band == "917") return b917;
    if (band == "922") return b922;
    if (band == "925") return b925;
    if (band == "927") return b927;
    if (band == "868") return eu868;
    if (band == "433") return eu433;
    if (band == "439") return b439;
    if (band == "907") return b907;
    if (band == "910") return b910;
    if (band == "915") return b915;
    if (band == "920") return b920;
    if (band == "923") return b923;
    return none;
}

/** ★ A detector's relative cost: its sample rate × (the FFT's log2 N + the dechirp and peak search). One unit = an SF7
 *  detector on a 125 kHz channel. The channeliser's own FFT is a fixed cost and is not in the budget. */
inline double detCost(double bw, int sf) { return bw / 125e3 * (sf + 3.0) / 10.0; }
inline double chanCost(const PlanCh& c) { double u = 0; for (int sf : c.sfs) u += detCost(c.bw, sf) * (c.inv ? 1.0 : 1.0); return u; }

/** Which plan channels run: everything inside the capture, the default tier always (never hidden by the benchmark —
 *  only the owner switches LoRa off), then the next tiers while `budgetUnits` lasts (∞ = all; "all" forced by the owner). */
/** ★ `found` (V12 2026-11-12, vibe_lora_discover.h): channels found on air — after the default set, before tiers 1 and 2,
 *  while the budget lasts (they never push the default set out, and never run on a Pi 2 with no benchmark). */
inline std::vector<const PlanCh*> choose(const std::vector<PlanCh>& plan, double hwCentreHz, double rateHz, double budgetUnits,
                                         double edge = 0.45, vibeism::Region region = vibeism::Region::Unknown,
                                         const std::vector<PlanCh>* found = nullptr) {
    std::vector<const PlanCh*> out;
    double used = 0;
    for (int tier = 0; tier <= 2; ++tier) {
        if (tier == 1 && found)
            for (const auto& c : *found) {
                if (std::fabs(c.hz - hwCentreHz) + c.bw / 2 > edge * rateHz + 1) continue;
                const double u = chanCost(c);
                if (used + u > budgetUnits) continue;
                used += u; out.push_back(&c);
            }
        for (const auto& c : plan) {
            if (tierAt(c, region) != tier) continue;
            if (std::fabs(c.hz - hwCentreHz) + c.bw / 2 > edge * rateHz + 1) continue;
            const double u = chanCost(c);
            if (tier > 0 && used + u > budgetUnits) continue;
            used += u; out.push_back(&c);
        }
    }
    return out;
}

/** ★★ THE BENCHMARK SETS THE DEFAULT, NEVER HIDES (Stuart's rule). `pctDefault`: the benchmark's dec_lora row — the 868
 *  default tier's cost, % of one core, as the WHOLE engine's work: since LoRa runs on three threads the row is scored by
 *  its hottest thread, and the shim's vsLoraBenchPct reads the sum of its vibe-lora threads from the row's detail (a
 *  result from before the split carries the inline total, the same quantity) — so this arithmetic is unchanged. The default tier always runs while LoRa is on; further tiers are added while the
 *  whole LoRa engine would stay under kCorePct of one core. No benchmark yet: every tier on 64-bit machines, the default
 *  tier only on 32-bit ARM (the Pi 2 — the minimum spec). The owner can force everything ("lora+all") or switch LoRa off. */
static constexpr double kCorePct = 25.0;
inline double budgetFromBench(double pctDefault) {
    double units = 0;
    for (const auto& c : planFor("868")) if (c.tier == 0) units += chanCost(c);
    if (!(pctDefault > 0)) {
#if defined(__arm__)
        return 0;
#else
        return INFINITY;
#endif
    }
    return units * (kCorePct / pctDefault);
}

/** One decoded frame with what it said. */
struct Heard { Frame f; Msg m; };

/** The protocol of a frame: by its sync word first, then what the channel expects. */
inline Msg interpret(const Frame& f, const char* expect) {
    Msg m;
    bool ok = false;
    const std::string ex(expect ? expect : "");
    if (f.sync == 0xF1) ok = fanet::parse(f.bytes, m);
    else if (f.sync == 0x2B && ex == "meshcom") { ok = meshcom::parse(f.bytes, m); if (!ok) { m = Msg(); ok = meshtastic::parse(f.bytes, m); } }
    else if (f.sync == 0x12 && loraaprs::parse(f.bytes, m)) ok = true;   // ★ its '<' 0xFF 0x01 prefix says what it is
    else if (f.sync == 0x2B) ok = meshtastic::parse(f.bytes, m);
    else if (f.sync == 0x34) ok = lorawan::parse(f.bytes, f.crcOn, m);
    else if (f.sync == 0x12) {
        m = Msg();
        if (ex == "meshcore" || ex == "meshtastic") ok = meshcore::parse(f.bytes, m);
        if (!ok) { m = Msg(); ok = lorawan::parse(f.bytes, f.crcOn, m); if (ok) m.net = "private network"; }
    }
    if (!ok) { m = Msg(); m.proto = "lora"; m.what = "frame"; }
    m.sf = f.sf; m.bw = f.bw; m.cr = f.cr; m.sync = f.sync; m.len = int(f.bytes.size());
    m.freqHz = f.freqHz; m.snrDb = f.snrDb; m.levelDb = f.levelDb;
    return m;
}

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  THE ENGINE
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
class Engine {
public:
    ~Engine() { stop(); }
    /** Start on `band` ("868"…) with the radio at `hwCentreHz`, `rateHz`. Returns the channels that run. */
    size_t start(const std::string& band, double hwCentreHz, double rateHz, double budgetUnits, double edge = 0.45,
                 vibeism::Region region = vibeism::Region::Unknown, const std::vector<FoundCh>* found = nullptr, double now = 0) {
        /* ★★★ beta98-2 A RESTART IS NOT AN OFF (a change of found-on-air channels restarts the engine): the threads stop
         *  and start again, but what the report says — the channel set, the plan, the detectors — is the last SNAPSHOT
         *  (publish()) until the new one is ready, and shown() stays true. Only stop() from outside ends it. */
        stopThreads();
        std::lock_guard<std::mutex> lk(mtx_);
        hc_ = hwCentreHz; rate_ = rateHz;
        chans_.clear(); demods_.clear(); streams_.clear(); names_.clear();
        /* ★ V12 the owner's per-network switches (LoRa-APRS, FANET, MeshCom — under LoRa): their channels are not run */
        planOn_.clear();
        for (const auto& c : planFor(band)) if (!netOff(c.net)) planOn_.push_back(c);
        const auto& plan = planOn_;
        planSize_ = plan.size();
        /* ★ the found channels as plan channels: the engine OWNS their names (the book may change while this runs) */
        foundPlan_.clear(); foundNames_.clear();
        if (found) {
            for (const auto& f : *found) if (f.active(now)) foundNames_.push_back(f.name());
            size_t ni = 0;
            for (const auto& f : *found) if (f.active(now)) {
                PlanCh c{foundNames_[ni++].c_str(), "meshcore", f.hz, f.bw, f.sfs, {0x12, 0x2B, 0x34}, false, 1};
                c.found = true;
                foundPlan_.push_back(c);
            }
        }
        chosen_ = choose(plan, hwCentreHz, rateHz, budgetUnits, edge, region, &foundPlan_);
        foundRun_ = 0; for (auto* c : chosen_) foundRun_ += c->found;
        if (discover_) { std::lock_guard<std::mutex> sl(shapeMtx_); shaper_.reset(rateHz, hwCentreHz); shapes_.clear(); }
        if (chosen_.empty() && !discover_) { publish(); return 0; }
        if (chosen_.empty()) {   // ★ nothing to decode yet, but the capture is still searched for LoRa (one thread)
            ch_.reset(); { std::lock_guard<std::mutex> il(infoMtx_); lanes_.clear(); } nLanes_ = 1;
            queue_.clear(); queued_ = 0; dropped_ = 0;
            run_ = true;
            worker_ = std::thread([this] { loop(); });
            publish();
            return 0;
        }
        ch_.reset(new Channeliser(rateHz));
        // ★ one stream per distinct (frequency, bandwidth) — Meshtastic's two 869.525 entries share theirs
        for (const PlanCh* c : chosen_) {
            int si = -1;
            for (size_t i = 0; i < chans_.size(); ++i) if (chans_[i].hz == c->hz && chans_[i].bw == c->bw) si = int(i);
            if (si < 0) {
                streams_.emplace_back(new Stream(c->bw, 17));
                ch_->add(c->hz - hwCentreHz, c->bw, streams_.back().get());
                chans_.push_back({c->hz, c->bw});
                si = int(streams_.size()) - 1;
            }
            for (int sf : c->sfs) {
                Demod::Cfg k; k.sf = sf; k.bw = c->bw; k.invertIq = c->inv; k.carrierHz = c->hz; k.syncs = c->syncs; k.name = c->name;
                k.minPreamble = 4;
                k.searchStride = sf >= 11 ? 2 : 1;   // ★ SF11/12 search every other window: half their search cost, no loss (test-lora)
                demods_.push_back({std::unique_ptr<Demod>(new Demod(k)), size_t(si), c});
            }
        }
        queue_.clear(); queued_ = 0; dropped_ = 0;
        specCap_ = size_t(0.5 * rateHz / (0.75 * ch_->fftSize())) + 1;   // half a second of blocks (a block steps 3/4 of the FFT)
        /* ★★ LANES (2026-11-01, docs/v12/DECODER-THREADING.md). Stages 2 (deliver: each channel's inverse FFT, phase, NCO,
         *  resampler) and 3 (the detectors) run once per LANE, each lane owning a round-robin share of the channels
         *  (and every detector on them). One lane is exactly the old vibe-lora2 + vibe-lora3. "lora+all" (13 of 16 868
         *  channels) had both near 80 % of a Pi 2 core; two lanes halve each. Lanes from the channel count AND the cores:
         *  one per 7 channels, at most half the cores (each lane is two threads), never more than 2; 1 on ≤ 3 cores. */
        std::unique_lock<std::mutex> il(infoMtx_);   // ★★★ beta98-2 lanes_ is read by dropped() / counts() from the report
        lanes_.clear();
        nLanes_ = lanesOverride_ > 0 ? lanesOverride_
                : std::max(1, std::min({ 2, int(std::thread::hardware_concurrency()) / 2, int((streams_.size() + 6) / 7) }));
        nLanes_ = std::max(1, std::min(nLanes_, int(streams_.size())));
        for (int l = 0; l < nLanes_; ++l) lanes_.emplace_back(new Lane);
        /* ★ BALANCED, NOT ROUND-ROBIN: a channel costs about one unit for its slice and one per detector (SF) on it, so
         *  the channels go heaviest first to the lightest lane (round-robin left lane 0 at 2.8 % and lane 1 at 1.6 % of a
         *  Mac core on lora+all). */
        std::vector<int> laneOf(streams_.size(), 0);
        {
            // ★ a channel's work scales with its chip rate (its bandwidth): the slice, the inverse FFT, the resampler and
            //   every detector's dechirp all run per chip
            std::vector<double> w(streams_.size(), 1.0), load(size_t(nLanes_), 0.0);
            for (const auto& d : demods_) w[d.stream] += 1.0;
            for (size_t si = 0; si < streams_.size(); ++si) w[si] *= chans_[si].bw / 125e3;
            std::vector<size_t> ord(streams_.size());
            for (size_t i = 0; i < ord.size(); ++i) ord[i] = i;
            std::stable_sort(ord.begin(), ord.end(), [&](size_t a, size_t b) { return w[a] > w[b]; });
            for (size_t si : ord) {
                const int l = int(std::min_element(load.begin(), load.end()) - load.begin());
                laneOf[si] = l; load[size_t(l)] += w[si];
            }
        }
        for (size_t si = 0; si < streams_.size(); ++si) lanes_[size_t(laneOf[si])]->chans.push_back(si);
        for (size_t di = 0; di < demods_.size(); ++di) lanes_[size_t(laneOf[demods_[di].stream])]->dets.push_back(di);
        for (auto& L : lanes_) {
            double bw = 0; for (size_t si : L->chans) bw += chans_[si].bw;
            L->chipCap = size_t(0.5 * bw) + 1;                     // half a second of its channels' chips
        }
        ch_->setLazySlices(nLanes_ > 1);   // ★ with lanes, each lane slices its own channels too
        il.unlock();
        run_ = true;
        worker_ = std::thread([this] { loop(); });
        for (int l = 0; l < nLanes_; ++l) {
            Lane* L = lanes_[size_t(l)].get();
            L->t2 = std::thread([this, L, l] { loop2(*L, l); });
            L->t3 = std::thread([this, L, l] { loop3(*L, l); });
        }
        publish();
        return chosen_.size();
    }
    /** The engine off (ISM leaves, a band change): the threads stopped AND the snapshot withdrawn — the report says no LoRa. */
    void stop() {
        stopThreads();
        std::lock_guard<std::mutex> il(infoMtx_);
        snap_ = Snap{}; shown_ = false;
    }
    /** ★★★ beta98-2 true from a start() until stop() — through a restart too (the report keeps its `lora` section). */
    bool shown() const { return shown_.load(std::memory_order_relaxed); }
private:
    void stopThreads() {
        { std::lock_guard<std::mutex> lk(mtx_); if (!run_) return; run_ = false; }
        cv_.notify_all(); space_.notify_all();
        for (auto& L : lanes_) {
            { std::lock_guard<std::mutex> lk(L->sMtx); } L->sCv.notify_all(); L->sSpace.notify_all();
            { std::lock_guard<std::mutex> lk(L->cMtx); } L->cCv.notify_all(); L->cSpace.notify_all();
        }
        if (worker_.joinable()) worker_.join();
        for (auto& L : lanes_) { if (L->t2.joinable()) L->t2.join(); if (L->t3.joinable()) L->t3.join(); }
    }
public:
    /** ★ Tests and ism-offline only, before start(): full queues WAIT instead of dropping. */
    void setLossless(bool on) { lossless_ = on; }
    /** Benches / tests: force the lane count (0 = from the channels and the cores). */
    void setLanes(int n) { lanesOverride_ = n; }
    int lanes() const { return nLanes_; }
    /** ★ Tests: nothing queued and nothing being worked on. */
    bool idle() {
        { std::lock_guard<std::mutex> lk(mtx_); if (!queue_.empty() || busy1_) return false; }
        for (auto& L : lanes_) {
            { std::lock_guard<std::mutex> lk(L->sMtx); if (!L->specQ.empty() || L->busy2) return false; }
            { std::lock_guard<std::mutex> lk(L->cMtx); if (!L->chipQ.empty() || L->busy3) return false; }
        }
        return true;
    }
    bool running() const { return run_.load(std::memory_order_relaxed); }
    /** From the DSP thread (via the ISM service): copy and return; never waits on the decoder. */
    void feed(const cf* iq, size_t n) {
        if (!run_.load(std::memory_order_relaxed) || !n) return;
        std::vector<cf> b(iq, iq + n);
        {
            std::unique_lock<std::mutex> lk(mtx_);
            if (lossless_) space_.wait(lk, [&] { return !run_ || queue_.empty() || queued_ + n <= size_t(rate_ * 0.5); });
            queued_ += n;
            queue_.push_back(std::move(b));
            while (queued_ > size_t(rate_ * 0.5) && queue_.size() > 1) { queued_ -= queue_.front().size(); queue_.pop_front(); ++dropped_; }
        }
        cv_.notify_one();
    }
    /** Everything decoded since the last call. */
    std::vector<Heard> take() { std::lock_guard<std::mutex> lk(outMtx_); std::vector<Heard> v; v.swap(out_); return v; }
    /** Capture blocks lost before the first thread, transformed blocks before the second, chips before the third. */
    uint64_t dropped() {
        uint64_t n = 0;
        { std::lock_guard<std::mutex> lk(mtx_); n += dropped_; }
        std::lock_guard<std::mutex> il(infoMtx_);   // ★★★ beta98-2 start() rebuilds lanes_ on another thread
        for (auto& L : lanes_) {
            { std::lock_guard<std::mutex> lk(L->sMtx); n += L->droppedSpec; }
            { std::lock_guard<std::mutex> lk(L->cMtx); n += L->droppedChip; }
        }
        return n;
    }
    /* ★★★ beta98-2 THE REPORT'S VIEW, LOCKED (a data race found by the b98-2-landing-map agent: channelSpans() walked
     *  chosen_ — pointers into planOn_ / foundPlan_ — while discoverStep's start() rebuilt them on the housekeeping
     *  thread). Every one of these reads the snapshot start() publishes, under infoMtx_, never the live vectors. */
    size_t channelsRun() const { std::lock_guard<std::mutex> il(infoMtx_); return snap_.names.size(); }
    /** ★ V12 found on air: how many of channelsRun() are found channels; search the capture for LoRa-shaped bursts. */
    size_t foundRun() const { std::lock_guard<std::mutex> il(infoMtx_); return snap_.foundRun; }
    void setDiscover(bool on) { discover_ = on; }
    /** ★ V12 networks the owner switched off ("loraaprs", "fanet", "meshcom"): their plan channels are left out. */
    void setNetsOff(std::vector<std::string> nets) { std::lock_guard<std::mutex> lk(mtx_); netsOff_ = std::move(nets); }
    bool netOff(const char* net) const { for (const auto& n : netsOff_) if (n == net) return true; return false; }
    bool discovering() const { return discover_; }
    std::vector<Shape> takeShapes() { std::lock_guard<std::mutex> sl(shapeMtx_); std::vector<Shape> v; v.swap(shapes_); return v; }
    Shaper::Counts shapeCounts() { std::lock_guard<std::mutex> sl(shapeMtx_); return shaper_.counts(); }
    size_t planSize() const { std::lock_guard<std::mutex> il(infoMtx_); return snap_.plan; }
    size_t detectors() const { std::lock_guard<std::mutex> il(infoMtx_); return snap_.dets; }
    std::vector<std::string> channelNames() const { std::lock_guard<std::mutex> il(infoMtx_); return snap_.names; }
    /** ★★ beta97 hotfix: each running channel's centre and width (Hz) and its network — the map drawer's waterfall fits them */
    struct ChOut { double hz, bw; const char* net; };
    std::vector<ChOut> channelSpans() const { std::lock_guard<std::mutex> il(infoMtx_); return snap_.spans; }
    /** Frames with a good CRC / headers that failed / CRCs that failed, across every detector (for the status). */
    void counts(uint64_t& ok, uint64_t& badHdr, uint64_t& badCrc) {
        std::lock_guard<std::mutex> lk(statMtx_); ok = okN_; badHdr = hdrN_; badCrc = crcN_;
        std::lock_guard<std::mutex> il(infoMtx_);   // ★★★ beta98-2 lanes_ (see dropped)
        for (auto& L : lanes_) { badHdr += L->hdrN; badCrc += L->crcN; }
    }

    /** Per detector: preambles seen, SFDs aligned, headers failed, CRCs failed, frames — for lora-offline and the tests. */
    std::string stats() const {
        std::string s;
        for (const auto& dt : demods_) {
            const Demod& d = *dt.d;
            if (!d.preambles()) continue;
            char b[200];
            std::snprintf(b, sizeof b, "  %-34s SF%-2d preambles %4llu  SFDs %4llu  bad headers %3llu  bad CRCs %3llu  frames %4llu\n",
                          dt.ch->name, d.cfg().sf, (unsigned long long)d.preambles(), (unsigned long long)d.sfds(),
                          (unsigned long long)d.badHeaders(), (unsigned long long)d.badCrc(), (unsigned long long)d.found());
            s += b;
        }
        return s;
    }
#if defined(VIBE_ISM_PROF)
    double profChan = 0, profDemod = 0;   ///< seconds: the channeliser, and every detector (ism-offline's profile)
    const Channeliser* channeliser() const { return ch_.get(); }
#endif
    /** ★ For the tests and the offline runner: the same work as the thread, inline. */
    void process(const cf* x, size_t n) { work(x, n); }
    /** `edge`: how far out a channel may reach, as a share of the rate (0.5 = a narrow recording made for ONE channel). */
    void startInline(const std::string& band, double hwCentreHz, double rateHz, double budgetUnits, double edge = 0.45,
                     vibeism::Region region = vibeism::Region::Unknown, const std::vector<FoundCh>* found = nullptr, double now = 0) {
        start(band, hwCentreHz, rateHz, budgetUnits, edge, region, found, now);
        stopThreads();   // the worker is not wanted; the channels and detectors stay built (and the view: channelsRun …)
    }

private:
    struct Det { std::unique_ptr<Demod> d; size_t stream; const PlanCh* ch; };
    /** A lane: some channels, their detectors, and the two threads (deliver, detect) with their own bounded queues. */
    struct Lane {
        std::vector<size_t> chans, dets;
        std::mutex sMtx; std::condition_variable sCv, sSpace;
        std::deque<std::shared_ptr<std::vector<Channeliser::Spectra>>> specQ; size_t specQueued = 0; uint64_t droppedSpec = 0;
        std::mutex cMtx; std::condition_variable cCv, cSpace;
        std::deque<Channeliser::ChipOut> chipQ; size_t chipQueued = 0, chipCap = 0; uint64_t droppedChip = 0;
        bool busy2 = false, busy3 = false;
        uint64_t hdrN = 0, crcN = 0;
        std::thread t2, t3;
    };
    struct ChF { double hz, bw; };
    void shapeFeed(const cf* x, size_t n) {
        std::lock_guard<std::mutex> sl(shapeMtx_);
        shaper_.feed(x, n);
        for (auto& s : shaper_.take()) if (shapes_.size() < 256) shapes_.push_back(s);
    }
    void work(const cf* x, size_t n) {
        if (discover_) shapeFeed(x, n);
        if (!ch_) return;
        VIBE_ISM_P(const double tp0 = vibeism::ismProfNow();)
        ch_->feed(x, n);
        VIBE_ISM_P(profChan += vibeism::ismProfNow() - tp0;)
        detectAll();
    }
    /** Every detector over what its stream now holds; frames out, counts kept. */
    void detectAll() { detect(nullptr); }
    /** The detectors in `dets` (a lane's), or all of them; its own bad-header/CRC counts kept in the lane. */
    void detect(Lane* lane) {
        VIBE_ISM_P(const double tp1 = vibeism::ismProfNow();)
        std::vector<Heard> got;
        const size_t nd = lane ? lane->dets.size() : demods_.size();
        for (size_t k = 0; k < nd; ++k) {
            auto& dt = demods_[lane ? lane->dets[k] : k];
            dt.d->run(*streams_[dt.stream], [&](Frame&& f) {
                f.freqHz = dt.ch->hz + f.cfoHz;
                Heard h; h.m = interpret(f, dt.ch->net); h.m.found = dt.ch->found; h.f = std::move(f);
                got.push_back(std::move(h));
            });
        }
        VIBE_ISM_P(profDemod += vibeism::ismProfNow() - tp1;)
        uint64_t hb = 0, cb = 0;
        for (size_t k = 0; k < nd; ++k) { auto& dt = demods_[lane ? lane->dets[k] : k]; hb += dt.d->badHeaders(); cb += dt.d->badCrc(); }
        {
            std::lock_guard<std::mutex> lk(statMtx_);
            okN_ += got.size();
            if (lane) { lane->hdrN = hb; lane->crcN = cb; } else { hdrN_ = hb; crcN_ = cb; }
        }
        if (!got.empty()) {
            std::lock_guard<std::mutex> lk(outMtx_);
            for (auto& h : got) out_.push_back(std::move(h));
            if (out_.size() > 512) out_.erase(out_.begin(), out_.begin() + long(out_.size() - 512));
        }
    }
    // ── vibe-lora: the transforms (the expensive half of the channeliser) ──
    void loop() {
        /* ★★ NAMED AND AT THE DECODERS' RUNG (2026-10-31). Unnamed, it inherited whatever thread started ISM mode — on the
         *  Pi 2 a connection thread, so /proc called it "vibe-conn" at nice 0, level with nothing it should be level with. */
        vibeDecoderThread("vibe-lora");
        std::unique_lock<std::mutex> lk(mtx_);
        while (run_) {
            cv_.wait_for(lk, std::chrono::milliseconds(250), [this] { return !run_ || !queue_.empty(); });
            while (run_ && !queue_.empty()) {
                std::vector<cf> blk = std::move(queue_.front());
                queue_.pop_front();
                queued_ -= blk.size();
                busy1_ = true;
                lk.unlock();
                space_.notify_all();
                if (discover_) shapeFeed(blk.data(), blk.size());
                if (!ch_) { lk.lock(); busy1_ = false; continue; }
                auto batch = std::make_shared<std::vector<Channeliser::Spectra>>();
                ch_->feedSpectra(blk.data(), blk.size(), [&](Channeliser::Spectra&& sp) { batch->push_back(std::move(sp)); });
                // ★ one batch per capture block, to every lane: the detectors then run exactly as often as on one thread
                if (!batch->empty()) for (auto& L : lanes_) pushSpec(*L, batch);
                lk.lock();
                busy1_ = false;
            }
        }
    }
    /* ★ A BATCH IS SHARED by every lane (a shared_ptr): each lane's deliver() transforms only ITS channels' slices of
     *  each spectrum in place, so lanes never write the same memory. */
    using Batch = std::shared_ptr<std::vector<Channeliser::Spectra>>;
    void pushSpec(Lane& L, const Batch& batch) {
        {
            std::unique_lock<std::mutex> lk(L.sMtx);
            if (lossless_) L.sSpace.wait(lk, [&] { return !run_ || L.specQ.empty() || L.specQueued + batch->size() <= specCap_; });
            L.specQueued += batch->size();
            L.specQ.push_back(batch);
            while (L.specQueued > specCap_ && L.specQ.size() > 1) { L.specQueued -= L.specQ.front()->size(); L.specQ.pop_front(); ++L.droppedSpec; }
        }
        L.sCv.notify_one();
    }
    void loop2(Lane& L, int l) {
        char nm[16]; std::snprintf(nm, sizeof nm, l ? "vibe-lora2.%d" : "vibe-lora2", l);
        vibeDecoderLagThread(nm);
        std::unique_lock<std::mutex> lk(L.sMtx);
        while (run_) {
            L.sCv.wait_for(lk, std::chrono::milliseconds(250), [&] { return !run_ || !L.specQ.empty(); });
            while (run_ && !L.specQ.empty()) {
                Batch batch = std::move(L.specQ.front());
                L.specQ.pop_front();
                L.specQueued -= batch->size();
                L.busy2 = true;
                lk.unlock();
                L.sSpace.notify_all();
                Channeliser::ChipOut out;
                for (auto& sp : *batch) ch_->deliver(sp, &out, nLanes_ > 1 ? &L.chans : nullptr);
                pushChip(L, std::move(out));   // ★ one per capture block: the detectors run exactly as often as on one thread
                lk.lock();
                L.busy2 = false;
            }
        }
    }
    static size_t chipsOf(const Channeliser::ChipOut& o) { size_t n = 0; for (const auto& v : o) n += v.size(); return n; }
    void pushChip(Lane& L, Channeliser::ChipOut&& out) {
        const size_t n = chipsOf(out);
        {
            std::unique_lock<std::mutex> lk(L.cMtx);
            if (lossless_) L.cSpace.wait(lk, [&] { return !run_ || L.chipQ.empty() || L.chipQueued + n <= L.chipCap; });
            L.chipQueued += n;
            L.chipQ.push_back(std::move(out));
            while (L.chipQueued > L.chipCap && L.chipQ.size() > 1) { L.chipQueued -= chipsOf(L.chipQ.front()); L.chipQ.pop_front(); ++L.droppedChip; }
        }
        L.cCv.notify_one();
    }
    void loop3(Lane& L, int l) {
        char nm[16]; std::snprintf(nm, sizeof nm, l ? "vibe-lora3.%d" : "vibe-lora3", l);
        vibeDecoderLagThread(nm);
        std::unique_lock<std::mutex> lk(L.cMtx);
        while (run_) {
            L.cCv.wait_for(lk, std::chrono::milliseconds(250), [&] { return !run_ || !L.chipQ.empty(); });
            while (run_ && !L.chipQ.empty()) {
                Channeliser::ChipOut out = std::move(L.chipQ.front());
                L.chipQ.pop_front();
                L.chipQueued -= chipsOf(out);
                L.busy3 = true;
                lk.unlock();
                L.cSpace.notify_all();
                ch_->pushOut(out, nLanes_ > 1 ? &L.chans : nullptr);
                if (nLanes_ > 1) detect(&L); else detectAll();
                lk.lock();
                L.busy3 = false;
            }
        }
    }

    std::mutex mtx_, outMtx_, statMtx_;
    /** ★★★ beta98-2 what the report reads: published at the end of each start(), withdrawn by stop(). `net` points at the
     *  plan's static network words ("meshtastic", "meshcore" …), never at the engine's own storage. */
    struct Snap { std::vector<std::string> names; std::vector<ChOut> spans; size_t plan = 0, dets = 0, foundRun = 0; };
    mutable std::mutex infoMtx_;   ///< snap_ and the lanes_ vector itself (lock order: mtx_ → infoMtx_ → a lane's own)
    Snap snap_;
    std::atomic<bool> shown_{false};
    /** Called by start() with mtx_ held, the new set built. */
    void publish() {
        Snap n; n.plan = planSize_; n.dets = demods_.size(); n.foundRun = foundRun_;
        for (const PlanCh* c : chosen_) { n.names.push_back(c->name); n.spans.push_back({ c->hz, c->bw, netWord(c->net) }); }
        std::lock_guard<std::mutex> il(infoMtx_);
        snap_ = std::move(n); shown_ = run_.load();
    }
    /** A network's static word (a found channel's PlanCh lives in foundPlan_, rebuilt by the next start). */
    static const char* netWord(const char* n) {
        static const char* w[] = { "meshtastic", "meshcore", "lorawan", "fanet", "meshcom", "loraaprs" };
        if (n) for (const char* x : w) if (std::strcmp(n, x) == 0) return x;
        return "";
    }
    std::condition_variable cv_, space_;
    std::thread worker_;
    bool lossless_ = false, busy1_ = false;
    size_t specCap_ = 0;
    std::vector<std::unique_ptr<Lane>> lanes_;
    int nLanes_ = 1, lanesOverride_ = std::getenv("VIBE_LORA_LANES") ? std::atoi(std::getenv("VIBE_LORA_LANES")) : 0;   // ★ benches: force the lanes
    std::atomic<bool> run_{false};
    double hc_ = 0, rate_ = 0;
    std::unique_ptr<Channeliser> ch_;
    std::vector<std::unique_ptr<Stream>> streams_;
    std::vector<ChF> chans_;
    std::vector<Det> demods_;
    std::vector<const PlanCh*> chosen_;
    std::vector<std::string> names_;
    size_t planSize_ = 0;
    std::vector<PlanCh> foundPlan_;
    std::vector<PlanCh> planOn_;             ///< the band's plan less the networks switched off (chosen_ points in here)
    std::vector<std::string> netsOff_;
    std::vector<std::string> foundNames_;
    size_t foundRun_ = 0;
    bool discover_ = false;
    std::mutex shapeMtx_;
    Shaper shaper_;
    std::vector<Shape> shapes_;
    std::deque<std::vector<cf>> queue_;
    size_t queued_ = 0;
    uint64_t dropped_ = 0, okN_ = 0, hdrN_ = 0, crcN_ = 0;
    std::vector<Heard> out_;
};

} // namespace vibelora
