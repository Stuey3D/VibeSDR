// vibe_ism_sink.h — what ISM mode hands to whoever keeps its readings (V12, 2026-10-25: the gallery's daily ISM log and
// summary card, vibe_ism_gallery.h). Its own tiny header so the decoder service (vibe_ism_service.h) knows nothing about
// files, and the gallery knows nothing about the decoders.
//
// ★★★ PRIVACY (Stuart, 2026-10-25): a Heard carries ONLY what the device list already shows — the kind, the device's
//     name and its readable line, exactly as vibeism::Tracker built them. A TPMS / key fob / fixed-code remote /
//     "Suspected key fob" is its anonymous per-server name ("TPMS #2"); there is no field here an ID, a code or a bit
//     could travel in.
#pragma once
#include <cmath>
#include <string>
#include <vector>

namespace vibeism {

/** One reading the device list counted as NEW (Tracker::accept returned true — a repeat of the same line inside 3 s is
 *  not one). */
struct Heard {
    std::string kind;     ///< weather | tpms | keyfob | suspectfob | doorbell | sensor | energy | meter
    std::string name;     ///< "Oregon Scientific THGR810" / "TPMS #2"
    std::string line;     ///< the list's readable line, the server's units (metric, PSI) — what every client shows by default
    double freqHz = 0;    ///< the burst's frequency
    bool secret = false;  ///< a kind whose identity never leaves the Tracker (its name is the nickname)
    /** ★ V12 meters (kind "meter"): the line WITHOUT its signal and interval — the meter's own news. The day's log writes a
     *  meter only when this changes, or once per 15 minutes (vibe_ism_gallery.h). Empty for every other kind. */
    std::string core;
    /** ★ beta96 (Stuart 11-26: "yes save snr history") the burst's SNR, dB (vibe_ism.h level − noise); NAN = none. The day
     *  log writes it as " · SNR 18 dB" at the line's end, which the gallery viewers draw as the colour-coded chip. */
    double snr = NAN;
};

/** ★ V12 2026-11-01 (the ISM map, "stations received" in the gallery): one packet from a MESH NODE WITH A POSITION.
 *  ★★★ The position is already the PUBLISHED one (vibe_lora_track.h publishedPos: a person's node rounded to ~1 km and
 *      `approx`); there is no field a message's text could travel in. */
struct NodeFix {
    std::string net;      ///< "meshcore" | "meshtastic"
    std::string type;     ///< "repeater" | "room" | "sensor" | "companion"
    std::string name;     ///< the node's advertised name (or its id)
    std::string node;     ///< its id ("!a1b2c3d4" / a MeshCore key prefix) — what makes two names one node
    double lat = 0, lon = 0;
    bool approx = false;
    int hops = -1;
    float snr = 0;
    double freqHz = 0;
    std::string relays;   ///< ★ beta96 MeshCore: the relays its newest flood packet came through ("a3 9f 1c"), first first
    int prec = 0;         ///< ★ beta98 Meshtastic: precision_bits 1-31 = the node keeps its position coarse on purpose; else 0
};

/** ★★ b98 (Stuart 2026-11-28: "store these public messages in a time stamped list in the gallery split every hour"): one
 *  PUBLIC-CHANNEL text message, the first time this process heard it (vibelora::MeshTable folds a flood's relayed copies
 *  and a sender's retries, 10 minutes). Only what the list already shows as public reaches here — a broadcast on a
 *  published channel (Meshtastic's default key, MeshCore's Public channel, MeshCom "*" or a
 *  group, a FANET broadcast, a LoRa APRS bulletin). A direct message, or one on a private channel, never does: its text
 *  is never decoded (vibelora::publicText is the one test). The gallery's hourly mesh log (vibe_mesh_gallery.h) keeps it. */
struct MeshText {
    std::string net;      ///< "meshcore" | "meshtastic" | "meshcom" | "fanet" | "loraaprs"
    std::string channel;  ///< "Public", "LongFast", "#test", "all", "BLN1" … ("" = not said)
    std::string from;     ///< the sender as decoded (MeshCore's name as written in the message, a node's long name, a callsign)
    std::string node;     ///< the sender's id where the network carries one ("!a1b2c3d4", a key prefix, a callsign)
    std::string text;     ///< the message, printable UTF-8 (≤ 240 bytes)
    int hops = -1;        ///< hops travelled (-1 = not known)
    std::string route;    ///< MeshCore: the relays it came through, first first ("a3 9f 1c"); MeshCom / APRS: the path
    double snr = NAN;     ///< dB (LoRa's in-band SNR)
    double level = NAN;   ///< the frame's level, dBFS (the receiver's own scale — not an RSSI in dBm)
    double freqHz = 0;
};

/** ★★★ beta98-2 a mesh node as a day card remembers it, for seeding the live table on a start (Sink::recentNodes): the
 *  card's fields (the PUBLISHED position — a person's node already ~1 km and approximate) and its UTC first / last heard. */
struct NodeSeed {
    NodeFix fix;
    int64_t first = 0, last = 0;   ///< UTC seconds
    uint64_t count = 0;
};

/** ★ Called on the ISM decoder's OWN thread (never the DSP thread): heard() for each new reading, tick() about once a
 *  second, finish() once when the service stops (a band change, leaving ISM, a clean shutdown). */
class Sink {
public:
    virtual ~Sink() = default;
    virtual void heard(const Heard& h) = 0;
    /** ★ V12: a mesh node with a position was heard (every packet, not only news — the card counts them). */
    virtual void node(const NodeFix&) {}
    /** ★★ b98: a public mesh message, heard for the first time (see MeshText). */
    virtual void meshText(const MeshText&) {}
    /** ★★★ beta98-2: the mesh nodes this sink's records hold for its band, last heard at or after `sinceUtc`, newest
     *  first, at most `cap`. Called by Service::start (its lock held) — never from the decoder's thread. */
    virtual std::vector<NodeSeed> recentNodes(int64_t /*sinceUtc*/, size_t /*cap*/) { return {}; }
    virtual void tick() {}
    virtual void finish() {}
};

} // namespace vibeism
