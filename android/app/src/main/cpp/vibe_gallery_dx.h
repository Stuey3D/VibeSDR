// vibe_gallery_dx.h — ★★ b101 HOW FAR AWAY THE TRANSMITTER WAS: a gallery item's DX distance (Stuart 12-04: "add a DX
// button, that would be great" — the RX888 background-decodes Tokyo JMH, Guangzhou XSQ, Bangkok HSW64 and Boston NMF among
// dozens of everyday Pinneberg / Northwood charts, and Tokyo was missed in the list).
//
// ★ ONE RULE, two moments: Store writes `"dx":<km>` into an item's index line when it is saved (from the server's own
//   position, the receiver locator), and an index line WITHOUT it (an older build's item) is given one when the table is
//   read — from its title, which already names the station. A kind is measured only where ONE transmitter is known:
//     · WEFAX  — the station in the title ("WEFAX · Tokyo JMH 7795.0 kHz · …", vibe_wefax_stations.h label()), else the one
//                station whose centre is the dial + 1.9 kHz. Two stations on one frequency ("New Orleans NMG / Valparaíso
//                CBV") = not measured: the title cannot say which.
//     · NAVTEX — the station the title names ("B · Oostende, Belgium 🇧🇪 · …", navtex::labelOf), looked up by its letter,
//                its band (from the dial) and its name; an "A or B?" pair, a text-named station the table lacks, or
//                "Station G" = not measured.
//     ✗ NDB — LEFT OUT (Stuart 12-04): an NDB card's "furthest" is one beacon among dozens, often a doubtful ID (the
//                RX888's cards said 9,477 and 15,148 km); it would crowd the DX list. ndbFurthest() stays for reference only.
//   Everything else (FT8 summaries span a hundred stations; RTTY / SITOR runs name no station) = 0, "not measured": the
//   clients' DX key leaves it out, and a server whose gallery holds no measured item at all draws no DX key.
// ★ Pure: no I/O. 0 = not measured (a real 0 km does not occur at DX thresholds of 1,000 km and up).
#pragma once
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>

#include "vibe_navtex_stations.h"
#include "vibe_wefax_stations.h"

namespace vibe {
namespace gallerydx {

/** Great-circle distance, km (haversine, mean Earth radius 6371 km). */
inline double km(double la1, double lo1, double la2, double lo2) {
    const double r = 3.14159265358979323846 / 180.0;
    const double a = std::pow(std::sin((la2 - la1) * r / 2), 2)
                   + std::cos(la1 * r) * std::cos(la2 * r) * std::pow(std::sin((lo2 - lo1) * r / 2), 2);
    return 2 * 6371.0 * std::asin(std::fmin(1.0, std::sqrt(a)));
}
inline bool placeOk(double la, double lo) {
    return std::isfinite(la) && std::isfinite(lo) && std::fabs(la) <= 90 && std::fabs(lo) <= 180 && !(la == 0 && lo == 0);
}
/** km → the table's whole km, 1 … 65535 (0 = not measured). */
inline int whole(double d) {
    if (!std::isfinite(d) || d < 0.5) return 0;
    return (int)std::lround(std::fmin(d, 65535.0));
}

/** The WEFAX station a chart came from: the one its title names, else the one on this dial; nullptr = cannot say. */
inline const wefaxst::Station* wefaxStation(const std::string& title, double dialHz) {
    const wefaxst::Station* hit = nullptr;
    int n = 0;
    for (const auto& s : wefaxst::stations()) {
        // ★ as label() writes it: "Tokyo JMH"; a station whose call sign changes by frequency by its name alone
        const std::string a = std::strchr(s.call, '/') ? std::string(s.name) : std::string(s.name) + " " + s.call;
        if (title.find(a) != std::string::npos) { hit = &s; ++n; }
    }
    if (n == 1) return hit;
    if (n > 1) return nullptr;   // "New Orleans NMG / Valparaíso CBV 17146.4 kHz": either
    if (!(dialHz > 0)) return nullptr;
    const auto on = wefaxst::stationsOn(dialHz + wefaxst::kToneHz);
    return on.size() == 1 ? on[0] : nullptr;
}

/** The NAVTEX station a message's title names (navtex::labelOf's shape), on the band its dial is in; nullptr = none. */
inline const navtex::Station* navtexStation(const std::string& title, double dialHz) {
    std::string t = title;
    static const std::string kDot = " \xc2\xb7 ";
    if (t.rfind("Start lost" + kDot, 0) == 0) t = t.substr(10 + kDot.size());
    if (t.size() < 5 || t[0] < 'A' || t[0] > 'Z' || t.compare(1, kDot.size(), kDot) != 0) return nullptr;
    const char b1 = t[0];
    std::string rest = t.substr(1 + kDot.size());
    const std::string sus = "Suspected ";
    if (rest.rfind(sus, 0) == 0) rest = rest.substr(sus.size());
    const size_t seg = rest.find(kDot);
    if (seg != std::string::npos) rest = rest.substr(0, seg);
    const size_t comma = rest.find(", ");
    if (comma == std::string::npos) return nullptr;    // "Station G", "Ayora 🇪🇨 or La Paloma 🇺🇾?"
    const std::string name = rest.substr(0, comma);
    const double band = navtex::bandKhz(dialHz);
    if (!band) return nullptr;
    size_t n = 0;
    const navtex::Station* t0 = navtex::stations(n);
    for (size_t i = 0; i < n; i++)
        if (t0[i].b1 == b1 && std::fabs(t0[i].khz - band) < 0.5 && name == t0[i].name) return &t0[i];
    return nullptr;
}

/** An NDB card's "furthest KER 412 km" → 412; 0 = none said. ★ NOT used by dxKm (NDB is left out of DX, Stuart 12-04). */
inline int ndbFurthest(const std::string& title) {
    const size_t p = title.find("furthest ");
    if (p == std::string::npos) return 0;
    size_t i = p + 9;
    while (i < title.size() && title[i] != ' ') ++i;                       // the ident
    if (i >= title.size()) return 0;
    char* e = nullptr;
    const double d = std::strtod(title.c_str() + i + 1, &e);
    if (!e || std::string(e).rfind(" km", 0) != 0) return 0;
    return whole(d);
}

/** ★ THE ONE RULE: an item's DX distance in km (0 = not measured) from its kind, dial, title and the receiver's place. */
inline int dxKm(const std::string& kind, double dialHz, const std::string& title, double homeLat, double homeLon) {
    if (!placeOk(homeLat, homeLon)) return 0;
    if (kind == "wefax") {
        const wefaxst::Station* s = wefaxStation(title, dialHz);
        return s ? whole(km(homeLat, homeLon, s->lat, s->lon)) : 0;
    }
    if (kind == "navtex") {
        const navtex::Station* s = navtexStation(title, dialHz);
        return s ? whole(km(homeLat, homeLon, s->lat, s->lon)) : 0;
    }
    return 0;
}

} // namespace gallerydx
} // namespace vibe
