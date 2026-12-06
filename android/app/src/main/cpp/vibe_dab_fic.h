// vibe_dab_fic.h — FIB / FIG parsing: the ensemble, its services and their labels.
//
// This is the layer that produces THE STATION LIST, and it does so with no audio decoded at all —
// which is why it is the honest milestone to build towards: if services with correct names and
// labels appear, everything from the null symbol up through Viterbi is demonstrably working.
//
// Structure (EN 300 401 V2.2.1 clause 5.2.2): the FIC carries FIBs of 32 bytes — 30 of payload
// plus a CRC. Each FIB packs FIGs: one header byte (3-bit type, 5-bit length) then that many
// bytes. "FIGs shall not be split between FIBs", which is what makes a FIB independently
// parseable and therefore what makes a single CRC failure cost only that FIB.
//
// What we parse (2026-09-07 — audited against the standard and the open decoders):
//   FIG 0/0  ensemble information       — EId, CIF count (TII needs its phase), change flags
//   FIG 0/1  sub-channel organisation   — where a service sits in the mux, and its protection
//   FIG 0/2  service organisation       — the services and their components
//   FIG 0/7  configuration information  — service COUNT (is the MCI complete?) and version
//   FIG 0/8  component global definition — SCIdS, which binds labels and user apps to components
//   FIG 0/9  country / LTO / ECC        — what makes an EId and a SId unique in the world
//   FIG 0/13 user application info      — which X-PAD application carries the slideshow
//   FIG 0/17 programme type            — with the S/D flag: static genre or dynamic PTy
//   FIG 0/18 announcement support     — which types a service can carry, and its clusters
//   FIG 0/19 announcement switching   — an announcement ON AIR now, and its sub-channel
//   FIG 1/0  ensemble label             — the multiplex name
//   FIG 1/1  programme service label    — the station name
//   FIG 1/4  service component label    — secondary components (TS 103 176 6.2.1 says shall)
//   FIG 1/5  data service label
//
// ★★★ THE TYPE 0 HEADER BYTE IS C/N (b7), OE (b6), P/D (b5), Extension (b4-b0) — clause 5.2.2.1.
//     The previous parser read P/D from BIT 7, which is C/N: a FIG 0/2 announcing the NEXT
//     configuration was parsed as 32-bit SIds and written into the live service map, and a
//     genuine data service (P/D = 1) was read as pairs of 16-bit ones. Found by comparing against
//     welle.io's reader, then confirmed in the clause. C/N = 1 and OE = 1 FIGs describe a
//     configuration that is not this one, and are now skipped.
#pragma once

#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>
#include <algorithm>
#include <chrono>

#include "vibe_dab_fec.h"
#include "vibe_dab_charset.h"

namespace vibedab {

struct SubChannel {
    int  id        = -1;
    int  startCu   = 0;     ///< where it begins in the CIF
    int  sizeCu    = 0;
    bool eep       = true;  ///< equal (true) or unequal (false) error protection
    int  protLevel = 0;     ///< EEP protection level 1-4 (stored 0-3), or the UEP table index
    /** ★★★ EEP OPTION: 0 = EEP-A, 1 = EEP-B. A SEPARATE FIELD because it is a separate field on
     *  air, and folding it into protLevel is what broke 11D — see the parse in FIG 0/1. */
    int  option    = 0;
};

/** One user application (FIG 0/13) — what rides in a component's PAD or data channel. */
struct UserApp {
    uint16_t type    = 0;    ///< TS 101 756 table 16: 0x002 MOT SlideShow, 0x007 SPI, 0x44A Journaline…
    int      xpadApp = -1;   ///< the X-PAD application type carrying it (audio components only)
    int      dscty   = -1;
    bool     ca      = false;
};

/** ★ FIG 0/6 service linking (8.1.15): one set per (LSN, IdLQ). IdLQ 0 lists DAB SIds (the first
 *  is the key service), IdLQ 1 lists RDS PI codes, 3 DRM/AMSS ids. With ILS the ECC rides in the
 *  top byte of a 16-bit id. This is the DAB side of RDS's PI and EON: which FM station IS this
 *  service, and which other DAB services carry the same programme. */
struct LinkSet {
    uint16_t lsn = 0;
    bool hard = false, active = false, ils = false;
    int  idlq = 0;
    std::vector<uint32_t> ids;
};
/** ★ FIG 0/21 frequency information (8.1.8): an id (EId for R&M 0000, RDS PI for 1000) and the
 *  frequencies, in Hz, it can be found on. The DAB side of RDS's AF list. */
struct FreqInfo {
    uint16_t id = 0;
    int rm = 0;
    std::vector<uint32_t> hz;
};

struct ServiceComponent {
    int  tmid     = 0;      ///< 0 stream audio, 1 stream data, 3 packet data
    int  subChId  = -1;
    int  scType   = 0;      ///< audio type: 0 = MPEG Layer II (DAB), 63 = DAB+ (AAC); DSCTy for data
    int  scid     = -1;     ///< packet-mode service component id (TMId 3)
    int  scids    = -1;     ///< SCIdS from FIG 0/8 — 0 is the primary component
    bool primary  = false;
    bool ca       = false;  ///< ★ "a non-CA receiver shall not decode a component with CA flag = 1"
    std::string label;      ///< FIG 1/4, secondary components only
    std::vector<UserApp> apps;
    int  packetAddr = -1;      ///< FIG 0/3: the packet address inside the sub-channel (packet mode)
    int  dscty = -1;           ///< FIG 0/3: data service component type
    bool dataGroups = false;   ///< FIG 0/3: DG flag — MSC data groups are used
};

struct Service {
    uint32_t sid = 0;                 ///< service identifier — half the recall key
    bool     isData = false;          ///< 32-bit SId (P/D = 1)
    std::string label;                ///< 16-char label, UTF-8
    std::string shortLabel;           ///< the abbreviated label the character flag field selects
    int      pty = -1;                ///< FIG 0/17 international programme type code
    bool     ptyDynamic = false;      ///< FIG 0/17 S/D: the code follows the ITEMS, not the programme
    int      ecc = -1;                ///< FIG 0/9 override; -1 = the ensemble's
    std::vector<ServiceComponent> components;

    const ServiceComponent* primaryComponent() const {
        for (const auto& c : components) if (c.primary) return &c;
        return components.empty() ? nullptr : &components.front();
    }
    /** ★ TS 103 176 6.3.3: "a service element for which incomplete MCI is provided shall be
     *  ignored". Complete means: a label, and a primary component whose sub-channel we know. */
    bool complete(const std::map<int, SubChannel>& subs) const {
        if (label.empty()) return false;
        const ServiceComponent* p = primaryComponent();
        return p && p->subChId >= 0 && subs.count(p->subChId) > 0;
    }
    bool hasSlideshow() const {
        for (const auto& c : components) for (const auto& a : c.apps) if (a.type == 0x002) return true;
        return false;
    }
};

/** Seconds on a monotonic clock. An announcement is only true NOW, so the FIC has to stamp one:
 *  FIG 0/19 is repeated while the announcement runs and simply STOPS when it ends — a transmitter
 *  is not required to send the clearing flags — so anything reading announceActive must be able to
 *  age an entry out rather than show a traffic flash for the rest of the evening. */
inline double ficNowSec() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

/** ★★★ ANNOUNCEMENT TYPES (EN 300 401 table 15). The ASu and ASw flag words share this table:
 *  bit 0 is the MOST significant bit of the 16, and bit 0 is ALARM — the one type a receiver is
 *  required to honour whatever else it is doing (8.1.6.1). */
inline const char* dabAnnouncementName(int bit) {
    static const char* kNames[11] = {
        "Alarm", "Road traffic", "Transport", "Warning/Service", "News",
        "Area weather", "Event", "Special event", "Programme information",
        "Sport", "Financial",
    };
    return (bit >= 0 && bit < 11) ? kNames[bit] : nullptr;
}

/** FIG 0/18: which announcement types a service supports, and the clusters it listens to. */
struct AnnouncementSupport {
    uint16_t asuFlags = 0;              ///< the types this service can carry
    std::vector<uint8_t> clusters;      ///< cluster ids it belongs to
};

/** FIG 0/19: an announcement that is ON AIR right now, and where to hear it. */
struct AnnouncementSwitch {
    uint16_t aswFlags = 0;              ///< the types currently active for this cluster
    int      subChId  = -1;             ///< the sub-channel carrying it
    bool     newFlag  = false;
    bool     regional = false;
    double   at       = 0.0;            ///< when it was last signalled (seconds), so it can expire
};

/** Everything the FIC has told us so far. Persistent across FIBs on purpose — see the note on
 *  parseFib, and the "station list that does not flap" goal in briefs/BRIEF-dab.md. */
struct Ensemble {
    uint16_t eid = 0;
    std::string label;
    std::string shortLabel;
    int  ecc      = -1;      ///< FIG 0/9 ensemble ECC (UK: 0xE1)
    int  ltoHalfHours = 0;   ///< FIG 0/9 local time offset, signed half hours
    /** ★ FIG 0/0: CIF count mod 5000, updated every frame. The TII pattern is present only in the
     *  null symbol of frames whose CIF count mod 8 is 0..3 (14.8), so a TII decoder needs this. */
    int  cifCount = -1;
    uint8_t changeFlags = 0;      ///< FIG 0/0: 0 none, 3 complete next MCI signalled
    int  occurrenceChange = -1;   ///< the lower CIF count at which the new configuration applies
    bool alarm = false;           ///< FIG 0/0 Al flag
    int  serviceCount = -1;       ///< FIG 0/7: how many services the MCI describes
    int  configCount  = -1;       ///< FIG 0/7: reconfiguration counter, mod 1024
    std::map<uint32_t, LinkSet>  links;        ///< FIG 0/6, keyed by (LSN << 2) | IdLQ
    std::map<uint32_t, FreqInfo> freqInfo;     ///< FIG 0/21, keyed by (R&M << 16) | Id
    /** ★ FIG 0/10 date and time (8.1.3.1): the DAB side of RDS's CT. -1 until heard. */
    int mjd = -1, utcHour = -1, utcMin = -1, utcSec = -1;
    /** ★★ FOR SETTING A CLOCK (Stuart, 2026-11-08: the R36S set from DAB came out ~3 s slow). The long form's
     *  milliseconds (0 in the short form), and THIS machine's wall clock (ms since 1970) at the moment the decoded
     *  value CHANGED — taken here, in the decoder, not by a client that sees the report up to 0.5 s later. A client
     *  setting its clock uses (utc − timeChangedAtMs) as the error at that instant. 0 = no change seen yet. */
    int utcMilli = 0; double timeChangedAtMs = 0;
    std::map<uint32_t, Service> services;      ///< by SId, so repeats update rather than duplicate
    std::map<int, SubChannel>   subChannels;   ///< by SubChId
    /** ★★★ ANNOUNCEMENTS (8.1.6). 0/18 is the standing capability — which services support which
     *  types, and which clusters they belong to; 0/19 is the live event. Kept separate because
     *  they expire differently: support persists for the ensemble, a switch is only true NOW. */
    std::map<uint32_t, AnnouncementSupport> announceSupport;   ///< by SId
    std::map<uint8_t,  AnnouncementSwitch>  announceActive;    ///< by cluster id
    bool empty() const { return services.empty() && label.empty(); }
    /** ★ The MCI is complete when FIG 0/7 has said how many services there are and we have that
     *  many with sub-channels. Under a weak signal this is the difference between "reading the
     *  multiplex" and a list that is genuinely finished (EN 300 401 6.4.2). */
    bool mciComplete() const {
        int n = 0, audio = 0, dataNamed = 0;
        for (const auto& kv : services) {
            if (kv.second.isData) {                  // ★ never listed; must not hold "complete" open…
                if (!kv.second.label.empty()) ++dataNamed;
                continue;
            }
            ++audio;
            if (kv.second.complete(subChannels)) ++n;
        }
        /* ★ BBC National (12B, measured 2026-09-07) does not transmit FIG 0/7 at all, so without
         *  the count the best available answer is "every audio service we know of is complete".
         *  Driven through the web client the same day, the pane sat on "14 (reading…)" for ever
         *  because the ensemble also carries data services that never get a label. */
        if (serviceCount < 0) return n > 0 && n == audio;
        /* ★★★ b102 …BUT FIG 0/7 COUNTS IT (Stuart 12-06, 7D NNDAB from 2 miles: 7 announced = 6 stations + the "SPI"
         *  logo/EPG data service, so 6 >= 7 never held — every scan waited its whole 6 s, the pane said "6 of 7 (reading…)"
         *  for ever, and the DX log's confirm never fired). Every station complete, and the named data services make up
         *  the rest of the count. */
        if (n >= serviceCount) return true;
        return n > 0 && n == audio && n + dataNamed >= serviceCount;
    }
};

/** ★ What the FIC says about a sub-channel's capacity, for the list and the DX panel.
 *  UEP: table 8 index -> bit rate and level 1-5. EEP-A: sizes 12n/8n/6n/4n CU for 8n kbit/s at
 *  levels 1-4, code rates 1/4 3/8 1/2 3/4 (table 9). EEP-B: 27n/21n/18n/15n CU for 32n kbit/s,
 *  code rates 4/9 4/7 4/6 4/5 (table 10). EN 300 401 6.2.1. */
struct SubChannelInfo { int bitrateKbps = 0; const char* set = ""; int level = 0; const char* codeRate = ""; };
inline SubChannelInfo subChannelInfo(const SubChannel& sc, const struct UepIndex* uep = nullptr) {
    SubChannelInfo i;
    if (!sc.eep) {
        i.set = "UEP"; i.level = 0;
        (void)uep;   // the UEP table lives in vibe_dab_uep.h; callers that have it pass the row
        return i;
    }
    static const int  divA[4] = { 12, 8, 6, 4 }, divB[4] = { 27, 21, 18, 15 };
    static const char* rateA[4] = { "1/4", "3/8", "1/2", "3/4" };
    static const char* rateB[4] = { "4/9", "4/7", "4/6", "4/5" };
    const int lvl = sc.protLevel & 3;
    i.level = lvl + 1;
    if (sc.option == 1) { i.set = "EEP-B"; i.codeRate = rateB[lvl]; i.bitrateKbps = 32 * (sc.sizeCu / divB[lvl]); }
    else                { i.set = "EEP-A"; i.codeRate = rateA[lvl]; i.bitrateKbps =  8 * (sc.sizeCu / divA[lvl]); }
    return i;
}

/** ★★ A label is 16 bytes in the charset the FIG names (EBU Latin, 0000, is what the standard
 *  requires for type 1), with unused bytes 0x00 — "the characters are coded from byte 15 to byte
 *  0" is the standard's way of numbering bits, not a reversal: byte 15 is the FIRST byte on the
 *  wire. Trailing spaces are padding, not a name. */
inline std::string labelFromBytes(const uint8_t* p, size_t n = 16, uint8_t charset = kCharsetEbuLatin) {
    size_t end = n;
    while (end > 0 && (p[end - 1] == 0x00 || p[end - 1] == ' ')) --end;
    return dabTextToUtf8(p, end, charset);
}

/** The abbreviated label: the characters whose flag bit is set (b15 = first character). Falls
 *  back to the full label when the flag field is empty, which some ensembles transmit. */
inline std::string shortLabelFromBytes(const uint8_t* p, uint16_t flags, uint8_t charset = kCharsetEbuLatin) {
    if (flags == 0) return labelFromBytes(p, 16, charset);
    std::string s;
    for (int i = 0; i < 16; ++i)
        if (flags & (0x8000u >> i)) appendUtf8(s, charset == kCharsetEbuLatin ? ebuLatinCodePoint(p[i]) : p[i]);
    while (!s.empty() && s.back() == ' ') s.pop_back();
    return s;
}

/* ★★★ CAPS ON WHAT THE FIC MAY GROW (audit 2026-10-03). Every map in Ensemble is keyed by a
 *  number off the air — a 32-bit SId, a linkage set, a frequency-list id — and nothing ever
 *  removed an entry, so a transmitter (or a corrupt FIB that passed its CRC-16) inventing new keys
 *  grew them for as long as the tune lasted. FIG 0/7 allows at most 63 services in an ensemble;
 *  a busy linkage table is a few dozen sets of a handful of ids. Each cap is several times that.
 *  A key past the cap is parsed into a spare and dropped, so the FIG is still stepped over. */
inline constexpr size_t kFicMaxServices  = 256;   ///< services (0/2, 1/1, 1/5)
inline constexpr size_t kFicMaxLinks     = 256;   ///< linkage sets (0/6)
inline constexpr size_t kFicMaxLinkIds   = 64;    ///< ids in one linkage set
inline constexpr size_t kFicMaxFreqInfo  = 256;   ///< frequency lists (0/21)
inline constexpr size_t kFicMaxFreqs     = 64;    ///< frequencies in one list
inline constexpr size_t kFicMaxAnnounce  = 256;   ///< announcement support records (0/18)
/** The entry for `k`, created only while the map is under `cap`; nullptr past it. */
template <class M>
inline typename M::mapped_type* ficSlot(M& m, const typename M::key_type& k, size_t cap) {
    auto it = m.find(k);
    if (it != m.end()) return &it->second;
    if (m.size() >= cap) return nullptr;
    return &m[k];
}

/** Parse one 32-byte FIB into `e`. Returns false when the CRC fails (and changes nothing).
 *
 *  ★★★ A FAILED CRC MUST CHANGE NOTHING. Half-applying a corrupt FIB is how a station list starts
 *      flapping — a service appears with a mangled name, then corrects, then vanishes. The CRC is
 *      checked before a single byte is interpreted.
 *  ★★ Clause 5.2.2.0: an unrecognised FIG is skipped by its length; a FIG that cannot be parsed
 *     is abandoned and the NEXT one is read. Neither aborts the FIB.
 */
inline bool parseFib(const uint8_t* fib32, Ensemble& e) {
    if (!fibCrcOk(fib32)) return false;

    size_t i = 0;
    while (i < 30) {
        const uint8_t hdr = fib32[i];
        if (hdr == 0xFF) break;                       // end marker (type 7, length 31)
        if (hdr == 0x00) break;                       // padding
        const int type = hdr >> 5;
        const int len  = hdr & 0x1F;                  // bytes FOLLOWING the header
        if (len == 0 || i + 1 + size_t(len) > 30) break;
        const uint8_t* p = fib32 + i + 1;
        i += 1 + size_t(len);                          // ★ advance FIRST: nothing below can skip it

        if (type == 0) {
            const bool cn  = (p[0] & 0x80) != 0;      // 1 = the NEXT configuration
            const bool oe  = (p[0] & 0x40) != 0;      // 1 = another ensemble
            const bool pd  = (p[0] & 0x20) != 0;      // 1 = 32-bit (data) SIds
            const int  ext = p[0] & 0x1F;
            const uint8_t* q = p + 1;
            const size_t qn = size_t(len) - 1;
            /* ★ MCI for a configuration that is not the current one, or for a different ensemble,
             *  must not be written into this one. Announcing it is what the change flags in 0/0
             *  are for; applying it early is what plays the wrong sub-channel at the switch. */
            const bool foreign = cn || oe;

            if (ext == 0 && qn >= 4) {                 // ensemble information
                e.eid          = uint16_t((q[0] << 8) | q[1]);
                e.changeFlags  = uint8_t(q[2] >> 6);
                e.alarm        = (q[2] & 0x20) != 0;
                const int hi   = q[2] & 0x1F;          // 0..19
                const int lo   = q[3];                 // 0..249
                if (hi < 20 && lo < 250) e.cifCount = hi * 250 + lo;
                e.occurrenceChange = (e.changeFlags != 0 && qn >= 5) ? int(q[4]) : -1;
            } else if (ext == 7 && qn >= 2) {          // configuration information
                e.serviceCount = q[0] >> 2;
                e.configCount  = ((q[0] & 0x03) << 8) | q[1];
            } else if (ext == 1 && !foreign) {         // sub-channel organisation
                size_t j = 0;
                while (j + 3 <= qn) {
                    SubChannel sc;
                    sc.id      = q[j] >> 2;
                    sc.startCu = ((q[j] & 0x03) << 8) | q[j + 1];
                    const bool shortForm = (q[j + 2] & 0x80) == 0;
                    if (shortForm) {
                        sc.eep       = false;                       // UEP table
                        sc.protLevel = q[j + 2] & 0x3F;
                        j += 3;
                    } else {
                        if (j + 4 > qn) break;
                        /* ★★★ THREE FIELDS, NOT TWO. EN 300 401 §6.2.1 packs this byte as
                         *  [1 bit short/long][3 bits Option][2 bits protection level][2 bits of
                         *  the 10-bit size]. Reading `(>>2) & 0x07` took the LOW BIT OF THE
                         *  OPTION together with both protection bits — accidentally right for
                         *  EEP-A (option 0), which is why 12B decoded and 11D did not (talkSPORT,
                         *  EEP-B: mp2In 1865 / mp2Bad 1865 / mp2Out 0, 2026-09-05). */
                        sc.eep       = true;
                        sc.option    = (q[j + 2] >> 4) & 0x07;
                        sc.protLevel = (q[j + 2] >> 2) & 0x03;
                        sc.sizeCu    = ((q[j + 2] & 0x03) << 8) | q[j + 3];
                        j += 4;
                    }
                    /* ★★★ A CIF IS 864 CUs (EN 300 401 §5.1.3) and the 10-bit start address can
                     *  say up to 1023. The MSC slices the sub-channel straight out of the CIF at
                     *  startCu x 64 bits for sizeCu CUs, so one that runs off the end is a read past
                     *  the buffer, not a bad decode. Refuse it here (audit 2026-10-03); the short
                     *  form's size comes from the UEP table and is checked again in profileFor(). */
                    if (sc.startCu >= 864 || sc.startCu + sc.sizeCu > 864) continue;
                    if (sc.id >= 0) e.subChannels[sc.id] = sc;
                }
            } else if (ext == 2 && !foreign) {         // service organisation
                size_t j = 0;
                while (j + (pd ? 5u : 3u) <= qn) {
                    uint32_t sid;
                    if (pd) { sid = (uint32_t(q[j]) << 24) | (uint32_t(q[j+1]) << 16)
                                  | (uint32_t(q[j+2]) << 8) | q[j+3]; j += 4; }
                    else    { sid = (uint32_t(q[j]) << 8) | q[j + 1]; j += 2; }
                    const int ncomp = q[j] & 0x0F; ++j;
                    Service spare; Service* sp = ficSlot(e.services, sid, kFicMaxServices);
                    Service& s = sp ? *sp : spare;                   // ★ cap: parsed, then dropped
                    s.sid    = sid;
                    s.isData = pd;
                    std::vector<ServiceComponent> comps;
                    for (int c = 0; c < ncomp && j + 2 <= qn; ++c, j += 2) {
                        ServiceComponent sc;
                        sc.tmid = q[j] >> 6;
                        if (sc.tmid == 3) {                          // packet data: SCId 12 bits
                            sc.scid    = ((q[j] & 0x3F) << 6) | (q[j + 1] >> 2);
                        } else {                                     // stream audio / stream data
                            sc.scType  = q[j] & 0x3F;
                            sc.subChId = (q[j + 1] >> 2) & 0x3F;
                        }
                        sc.primary = (q[j + 1] & 0x02) != 0;
                        sc.ca      = (q[j + 1] & 0x01) != 0;
                        /* ★ Keep what other FIGs have attached to this component (SCIdS, a label,
                         *  its user apps) across the repeat — 0/2 is sent every frame and must
                         *  not wipe them, or the slideshow flag flaps at the FIG rate. */
                        for (const auto& old : s.components)
                            if (old.tmid == sc.tmid && old.scid == sc.scid && (sc.tmid == 3 || old.subChId == sc.subChId)) {
                                sc.scids = old.scids; sc.label = old.label; sc.apps = old.apps;
                                // ★ and what FIG 0/3 attached to a packet-mode component, which 0/2 never carries
                                if (sc.tmid == 3) { sc.subChId = old.subChId; sc.packetAddr = old.packetAddr; sc.dscty = old.dscty; sc.dataGroups = old.dataGroups; }
                            }
                        comps.push_back(sc);
                    }
                    s.components.swap(comps);
                }
            } else if (ext == 3 && !foreign) {         // packet-mode component (6.3.2): SCId → sub-channel, packet address, DSCTy
                size_t j = 0;
                while (j + 5 <= qn) {
                    const int  scid   = (q[j] << 4) | (q[j + 1] >> 4);
                    const bool caOrg  = (q[j + 1] & 0x01) != 0;
                    const bool dg     = (q[j + 2] & 0x80) != 0;
                    const int  dscty  = q[j + 2] & 0x3F;
                    const int  subch  = q[j + 3] >> 2;
                    const int  addr   = ((q[j + 3] & 0x03) << 8) | q[j + 4];
                    j += caOrg ? 7 : 5;
                    for (auto& kv : e.services)
                        for (auto& c : kv.second.components)
                            if (c.tmid == 3 && c.scid == scid) { c.subChId = subch; c.packetAddr = addr; c.dscty = dscty; c.dataGroups = dg; }
                }
            } else if (ext == 8 && !foreign) {         // service component global definition
                size_t j = 0;
                while (j + (pd ? 6u : 4u) <= qn) {
                    uint32_t sid;
                    if (pd) { sid = (uint32_t(q[j]) << 24) | (uint32_t(q[j+1]) << 16)
                                  | (uint32_t(q[j+2]) << 8) | q[j+3]; j += 4; }
                    else    { sid = (uint32_t(q[j]) << 8) | q[j + 1]; j += 2; }
                    const bool extFlag = (q[j] & 0x80) != 0;
                    const int  scids   = q[j] & 0x0F; ++j;
                    const bool longForm = (q[j] & 0x80) != 0;
                    int subCh = -1, scid = -1;
                    if (longForm) { if (j + 2 > qn) break; scid = ((q[j] & 0x0F) << 8) | q[j + 1]; j += 2; }
                    else          { subCh = q[j] & 0x3F; j += 1; }
                    if (extFlag) j += 1;                             // Rfa byte
                    auto it = e.services.find(sid);
                    if (it == e.services.end()) continue;            // 0/2 has not arrived yet
                    for (auto& c : it->second.components)
                        if ((subCh >= 0 && c.subChId == subCh) || (scid >= 0 && c.scid == scid)) c.scids = scids;
                }
            } else if (ext == 9 && qn >= 3) {          // country, LTO and international table
                const bool extFlag = (q[0] & 0x80) != 0;
                const int  lto     = q[0] & 0x3F;
                e.ltoHalfHours = (lto & 0x20) ? -int(lto & 0x1F) : int(lto & 0x1F);
                e.ecc = q[1];
                // q[2] = international table id
                size_t j = 3;
                while (extFlag && j + 2 <= qn) {
                    const int n   = q[j] >> 6;
                    const int ecc = q[j + 1];
                    j += 2;
                    for (int k = 0; k < n && j + 2 <= qn; ++k, j += 2) {
                        const uint32_t sid = (uint32_t(q[j]) << 8) | q[j + 1];
                        auto it = e.services.find(sid);
                        if (it != e.services.end()) it->second.ecc = ecc;
                    }
                }
            } else if (ext == 13 && !foreign) {        // user application information
                size_t j = 0;
                while (j + (pd ? 5u : 3u) <= qn) {
                    uint32_t sid;
                    if (pd) { sid = (uint32_t(q[j]) << 24) | (uint32_t(q[j+1]) << 16)
                                  | (uint32_t(q[j+2]) << 8) | q[j+3]; j += 4; }
                    else    { sid = (uint32_t(q[j]) << 8) | q[j + 1]; j += 2; }
                    const int scids = q[j] >> 4;
                    const int napps = q[j] & 0x0F; ++j;
                    std::vector<UserApp> apps;
                    bool ok = true;
                    for (int a = 0; a < napps && ok; ++a) {
                        if (j + 2 > qn) { ok = false; break; }
                        UserApp ua;
                        ua.type = uint16_t((q[j] << 3) | (q[j + 1] >> 5));
                        const size_t dlen = q[j + 1] & 0x1F;
                        j += 2;
                        if (j + dlen > qn) { ok = false; break; }
                        if (dlen >= 2) {                          // X-PAD data field present
                            ua.ca      = (q[j] & 0x80) != 0;
                            ua.xpadApp = q[j] & 0x1F;
                            ua.dscty   = q[j + 1] & 0x3F;
                        }
                        j += dlen;
                        apps.push_back(ua);
                    }
                    if (!ok) break;
                    auto it = e.services.find(sid);
                    if (it == e.services.end()) continue;
                    for (auto& c : it->second.components) {
                        /* ★ Bound by SCIdS when 0/8 has given it; otherwise SCIdS 0 is the primary
                         *  component by definition (6.3.5). */
                        const bool match = (c.scids >= 0) ? (c.scids == scids) : (scids == 0 && c.primary);
                        if (match) c.apps = apps;
                    }
                }
            } else if (ext == 17 && !oe) {             // programme type (8.1.5)
                /* ★★★ THE V2 RECORD IS FOUR BYTES AND THE S/D FLAG IS THE TOP BIT OF THE THIRD.
                 *  EN 300 401 V2.2.1 figure 41: SId(16), then S/D(1) Rfa1(1) Rfu1(2) Rfa2(6)
                 *  Rfu2(1) Int.code(5). ★ welle.io parses the V1 layout here instead — a variable
                 *  record with L_flag, CC_flag and a language byte — which is why the two readers
                 *  disagree and why this cites the figure: V1's fields were REMOVED, and a decoder
                 *  written from the older text walks a 4-byte record as 5. Ours was already right;
                 *  only the flag was being dropped on the floor.
                 *  ★ S/D 1 means the code "represents the current programme contents" — a DYNAMIC
                 *    PTy that follows the items within a programme. 0 is the overall genre of the
                 *    programme and does not change within it. Showing "Pop Music" as though it
                 *    were live when the station said it was the standing genre is a small lie the
                 *    flag exists to prevent. */
                size_t j = 0;
                while (j + 4 <= qn) {
                    const uint32_t sid = (uint32_t(q[j]) << 8) | q[j + 1];
                    const bool dynamic = (q[j + 2] & 0x80) != 0;
                    const int code = q[j + 3] & 0x1F;
                    j += 4;
                    auto it = e.services.find(sid);
                    if (it != e.services.end()) { it->second.pty = code; it->second.ptyDynamic = dynamic; }
                }
            }
            else if (ext == 6 && !cn) {                // service linking (8.1.15) — OE sets are about links, keep them
                size_t j = 0;
                while (j + 2 <= qn) {
                    const bool idList = (q[j] & 0x80) != 0;
                    const bool la  = (q[j] & 0x40) != 0;
                    const bool sh  = (q[j] & 0x20) != 0;
                    const bool ils = (q[j] & 0x10) != 0;
                    const uint16_t lsn = uint16_t(((q[j] & 0x0F) << 8) | q[j + 1]);
                    j += 2;
                    if (!idList) {                         // (de)activation of an existing set
                        for (auto& kv : e.links) if (kv.second.lsn == lsn) { kv.second.active = la; kv.second.hard = sh; }
                        continue;
                    }
                    if (j >= qn) break;
                    const int idlq = (q[j] >> 5) & 3;
                    const int n    = q[j] & 0x0F;
                    j += 1;
                    LinkSet spare; LinkSet* lp = ficSlot(e.links, (uint32_t(lsn) << 2) | uint32_t(idlq), kFicMaxLinks);
                    LinkSet& ls = lp ? *lp : spare;                  // ★ cap: parsed, then dropped
                    ls.lsn = lsn; ls.hard = sh; ls.active = la; ls.ils = ils; ls.idlq = idlq;
                    for (int k = 0; k < n; ++k) {
                        uint32_t id;
                        if (pd)       { if (j + 4 > qn) break; id = (uint32_t(q[j]) << 24) | (uint32_t(q[j+1]) << 16) | (uint32_t(q[j+2]) << 8) | q[j+3]; j += 4; }
                        else if (ils) { if (j + 3 > qn) break; id = (uint32_t(q[j]) << 16) | (uint32_t(q[j+1]) << 8) | q[j+2]; j += 3; }
                        else          { if (j + 2 > qn) break; id = (uint32_t(q[j]) << 8) | q[j+1]; j += 2; }
                        bool have = false;
                        for (uint32_t x : ls.ids) if (x == id) { have = true; break; }
                        if (!have && ls.ids.size() < kFicMaxLinkIds) ls.ids.push_back(id);   // a set may be split across FIGs: merge
                    }
                }
            } else if (ext == 21) {                    // frequency information (8.1.8); OE entries are other ensembles' frequencies
                if (qn >= 2) {
                    const size_t end = std::min(qn, size_t(2) + size_t(q[1] & 0x1F));
                    size_t j = 2;
                    while (j + 3 <= end) {
                        const uint16_t id = uint16_t((q[j] << 8) | q[j + 1]);
                        const int rm   = q[j + 2] >> 4;
                        const size_t flen = q[j + 2] & 0x07;
                        j += 3;
                        if (j + flen > end) break;
                        FreqInfo spare; FreqInfo* fp = ficSlot(e.freqInfo, (uint32_t(rm) << 16) | id, kFicMaxFreqInfo);
                        FreqInfo& fi = fp ? *fp : spare;             // ★ cap: parsed, then dropped
                        fi.id = id; fi.rm = rm;
                        auto add = [&fi](uint32_t hz) { for (uint32_t x : fi.hz) if (x == hz) return; if (fi.hz.size() < kFicMaxFreqs) fi.hz.push_back(hz); };
                        if (rm == 0) {                     // DAB: control(5) + freq a(19) in 16 kHz units
                            for (size_t k = 0; k + 3 <= flen; k += 3)
                                add(((uint32_t(q[j+k] & 0x07) << 16) | (uint32_t(q[j+k+1]) << 8) | q[j+k+2]) * 16000u);
                        } else if (rm == 8) {              // FM with RDS: 87.5 MHz + b x 100 kHz
                            for (size_t k = 0; k < flen; ++k) add(87500000u + uint32_t(q[j+k]) * 100000u);
                        }                                  // DRM / AMSS (0110, 1110): skipped by length
                        j += flen;
                    }
                }
            } else if (ext == 10 && qn >= 4) {         // date and time (8.1.3.1)
                /* Rfu(1) MJD(17) LSI(1) Rfa(1) UTC flag(1) then hours(5) minutes(6), and in the long
                 * form seconds(6) milliseconds(10). The same fields sit in the same top bits either way. */
                const uint32_t w = (uint32_t(q[0]) << 24) | (uint32_t(q[1]) << 16) | (uint32_t(q[2]) << 8) | q[3];
                const int pm = e.mjd, ph = e.utcHour, pmi = e.utcMin, ps = e.utcSec, pms = e.utcMilli;
                e.mjd     = int((w >> 14) & 0x1FFFF);
                e.utcHour = int((w >> 6) & 0x1F);
                e.utcMin  = int(w & 0x3F);
                const bool longF = ((w >> 11) & 1) && qn >= 6;
                e.utcSec  = longF ? int(q[4] >> 2) : 0;
                e.utcMilli = longF ? int(((q[4] & 0x03) << 8) | q[5]) : 0;
                if (pm >= 0 && (pm != e.mjd || ph != e.utcHour || pmi != e.utcMin || ps != e.utcSec || pms != e.utcMilli))
                    e.timeChangedAtMs = (double)std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::system_clock::now().time_since_epoch()).count();
            }
            /* ★★★ FIG 0/18 — ANNOUNCEMENT SUPPORT (8.1.6.1). Per service: SId, then the 16 ASu
             *  flags saying which of table 15's types it can carry, then a byte whose LOW FIVE
             *  bits are the cluster count (the top three are Rfa) and that many cluster ids.
             *  ★ The record is VARIABLE length. A fixed stride here walks off into the next
             *    record's SId and invents services that do not exist. */
            else if (ext == 18 && !oe) {
                size_t j = 0;
                while (j + 5 <= qn) {
                    const uint32_t sid = (uint32_t(q[j]) << 8) | q[j + 1];
                    const uint16_t asu = uint16_t((q[j + 2] << 8) | q[j + 3]);
                    const size_t   nc  = size_t(q[j + 4] & 0x1F);
                    j += 5;
                    if (j + nc > qn) break;                    // truncated record — take none of it
                    AnnouncementSupport spare; AnnouncementSupport* ap = ficSlot(e.announceSupport, sid, kFicMaxAnnounce);
                    AnnouncementSupport& a = ap ? *ap : spare;       // ★ cap: parsed, then dropped
                    a.asuFlags = asu;
                    a.clusters.assign(q + j, q + j + nc);
                    j += nc;
                }
            }
            /* ★★★ FIG 0/19 — ANNOUNCEMENT SWITCHING (8.1.6.2): an announcement is ON AIR NOW.
             *  Cluster id, the 16 ASw flags, then New(1) Region flag(1) SubChId(6); when the
             *  region flag is set a further byte carries the region, which we skip but must
             *  still STEP OVER.
             *  ★ Cluster id 0 is "not used" and 0xFF means the whole ensemble (8.1.6.2) — 0 is
             *    dropped so a padded record cannot raise a phantom announcement. */
            else if (ext == 19 && !oe) {
                size_t j = 0;
                while (j + 4 <= qn) {
                    const uint8_t  cluster = q[j];
                    const uint16_t asw     = uint16_t((q[j + 1] << 8) | q[j + 2]);
                    const bool     newf    = (q[j + 3] & 0x80) != 0;
                    const bool     region  = (q[j + 3] & 0x40) != 0;
                    const int      subCh   = q[j + 3] & 0x3F;
                    j += 4;
                    if (region) { if (j >= qn) break; j += 1; }
                    if (cluster == 0) continue;
                    if (asw == 0) { e.announceActive.erase(cluster); continue; }   // it has ended
                    AnnouncementSwitch& s = e.announceActive[cluster];
                    s.aswFlags = asw; s.subChId = subCh;
                    s.newFlag = newf; s.regional = region;
                    s.at = ficNowSec();
                }
            }
            // ★ everything else (0/3, 0/5, 0/14, 0/20-0/26) is skipped by length, as 5.2.2.0 says
        } else if (type == 1) {
            const uint8_t charset = uint8_t(p[0] >> 4);
            const int ext = p[0] & 0x07;
            /* Identifier field length by extension: 1/0 EId(2), 1/1 SId(2), 1/4 P/D+SCIdS(1) +
             * SId(2 or 4), 1/5 SId(4). Then 16 bytes of label and 2 of character flags. */
            if (ext == 0 && len >= 1 + 2 + 16) {
                e.eid   = uint16_t((p[1] << 8) | p[2]);
                e.label = labelFromBytes(p + 3, 16, charset);
                if (len >= 1 + 2 + 18) e.shortLabel = shortLabelFromBytes(p + 3, uint16_t((p[19] << 8) | p[20]), charset);
            } else if (ext == 1 && len >= 1 + 2 + 16) {
                const uint32_t sid = uint32_t((p[1] << 8) | p[2]);
                Service* sp = ficSlot(e.services, sid, kFicMaxServices);
                if (!sp) continue;                                   // ★ cap — see kFicMaxServices
                Service& s = *sp;
                s.sid   = sid;
                s.label = labelFromBytes(p + 3, 16, charset);
                if (len >= 1 + 2 + 18) s.shortLabel = shortLabelFromBytes(p + 3, uint16_t((p[19] << 8) | p[20]), charset);
            } else if (ext == 5 && len >= 1 + 4 + 16) {
                const uint32_t sid = (uint32_t(p[1]) << 24) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 8) | p[4];
                Service* sp = ficSlot(e.services, sid, kFicMaxServices);
                if (!sp) continue;                                   // ★ cap — see kFicMaxServices
                Service& s = *sp;
                s.sid = sid; s.isData = true;
                s.label = labelFromBytes(p + 5, 16, charset);
                if (len >= 1 + 4 + 18) s.shortLabel = shortLabelFromBytes(p + 5, uint16_t((p[21] << 8) | p[22]), charset);
            } else if (ext == 4 && len >= 1 + 1 + 2 + 16) {
                const bool pd    = (p[1] & 0x80) != 0;
                const int  scids = p[1] & 0x0F;
                const size_t sidLen = pd ? 4 : 2;
                if (len < int(1 + 1 + sidLen + 16)) { continue; }
                uint32_t sid = 0;
                for (size_t k = 0; k < sidLen; ++k) sid = (sid << 8) | p[2 + k];
                auto it = e.services.find(sid);
                if (it == e.services.end()) continue;
                const std::string lbl = labelFromBytes(p + 2 + sidLen, 16, charset);
                for (auto& c : it->second.components) if (c.scids == scids) c.label = lbl;
            }
        }
        // types 2 (extended labels), 5 (FIDC), 6 (CA) and unknown: skipped by length
    }
    return true;
}

}  // namespace vibedab
