// ★★ V12 beta98 MAPS AND GALLERY ON THE LANDING SCREEN AND THE DIRECTORY — ONE RULE, every writer of it (Stuart 11-28:
// "sharing and maps need an option for showing the gallery and map buttons on the landing screen, and I am thinking of
// adding a direct link in the directory too"; then simplified to ONE setting with a second "Where?").
//
// The owner's setting (ServerConfig::landingLinks / landingLinksWhere; the Setup page's SHARING & MAPS → "Show maps and
// gallery on the landing screen and directory?", the app's Server mode card of the same name):
//
//   landingLinks       "off" · "maps" (Maps only) · "maps+gallery" (Maps and gallery)      — default "maps+gallery"
//   landingLinksWhere  "landing" (Landing screen only) · "landing+directory" (… and VibeSDR.net directory) — default "landing"
//
// becomes four flags the server publishes — vibeserver.json, the front door's /vibeserver/radios, hwinfo, and the directory
// listing (directory.cpp / VibeTunnel.kt copy the two dir* ones):
//
//   landingMaps / landingGallery  the landing screen draws the MAPS (AIR & SEA MAP viewer) / GALLERY button
//   dirMaps / dirGallery          the VibeSDR.net directory links straight to them (only for "landing+directory")
//
// ★★ "Maps and gallery" still needs the gallery PUBLIC ("Everyone may see the gallery", DECODERS → Gallery storage): a
//    private gallery is never offered, and the setting then shows the maps only (the Setup page says so beside it).
// ★ Each also needs something to show (the server's cheap answer, cached a minute), so a button or a directory link never
//   opens an empty viewer. The landing pages still ask their own offer (galleryOffer / airSeaOffer) for the caption.
// ★ Gallery without maps cannot be chosen: the maps draw from what the gallery and the decoders hold.
// ★★★ A WHOLE-SERVER PIN BLOCKS EVERYTHING (Stuart 11-28): no directory links at all (dirMaps / dirGallery false while the
//     server's PIN is set), no keys on the landing until the PIN is given (the clients: landingPinLocked), and the viewers'
//     reads refuse without it (vsServerPinHttpOk). landingMaps / landingGallery still say what there is, for a page that
//     HAS the PIN. A PER-RADIO PIN only guards that radio: the viewers take no radio, so it changes nothing here.
#pragma once

#include <string>

namespace vibe { namespace landingview {

enum class What { Off, Maps, MapsGallery };

struct Opts { What what = What::MapsGallery; bool directory = false; };
struct Shown { bool landingMaps = false, landingGallery = false, dirMaps = false, dirGallery = false; };

/** The stored words → the setting; anything unknown is the default (today's behaviour: both on the landing). */
inline What whatOf(const std::string& s) {
    if (s == "off") return What::Off;
    if (s == "maps") return What::Maps;
    return What::MapsGallery;
}
inline const char* whatWord(What w) { return w == What::Off ? "off" : w == What::Maps ? "maps" : "maps+gallery"; }
inline bool directoryOf(const std::string& s) { return s == "landing+directory"; }
inline const char* whereWord(bool dir) { return dir ? "landing+directory" : "landing"; }
/** Normalised for storage: unknown words become the defaults. */
inline std::string normWhat(const std::string& s) { return whatWord(whatOf(s)); }
inline std::string normWhere(const std::string& s) { return whereWord(directoryOf(s)); }

/** What the server publishes. `galleryPublic` = "Everyone may see the gallery" and a gallery is kept (a folder);
 *  `galleryHas` / `mapsHas` = there is something in each. */
inline Shown shown(const Opts& o, bool galleryPublic, bool galleryHas, bool mapsHas, bool serverPin = false) {
    Shown s;
    s.landingMaps = o.what != What::Off && mapsHas;
    s.landingGallery = o.what == What::MapsGallery && galleryPublic && galleryHas;
    s.dirMaps = o.directory && !serverPin && s.landingMaps;
    s.dirGallery = o.directory && !serverPin && s.landingGallery;
    return s;
}
/** `,"landingMaps":…,"landingGallery":…,"dirMaps":…,"dirGallery":…,"landingPin":…` — always all five (absent = an older
 *  server). ★★★ landingPin = the WHOLE SERVER's PIN is set (never a radio's own): the landing hides its map and gallery
 *  keys until it is given. A client must not infer it from /vibeserver/auth, which also answers "required" for a radio's
 *  own PIN on that radio's process. */
inline std::string json(const Shown& s, bool serverPin = false) {
    auto b = [](bool v) { return v ? "true" : "false"; };
    return std::string(",\"landingMaps\":") + b(s.landingMaps) + ",\"landingGallery\":" + b(s.landingGallery)
         + ",\"dirMaps\":" + b(s.dirMaps) + ",\"dirGallery\":" + b(s.dirGallery) + ",\"landingPin\":" + b(serverPin);
}

}}  // namespace vibe::landingview
