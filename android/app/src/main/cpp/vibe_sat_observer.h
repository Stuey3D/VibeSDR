// vibe_sat_observer.h — ★★ beta94 WHERE THE SATELLITE ENGINE'S SKY IS COMPUTED FROM (tester Mac Ha, Stuart 11-25).
//
// Two sources, one rule:
//   OWNER  — the server's published location (LocalSdrShim::setLocationJson: the setup page's locator, the app's home or
//            moving place). It is what listeners are told; it always wins.
//   DEVICE — Local Hardware only: the phone's own position (its GPS, or a town / locator the user entered in the app),
//            snapped to its grid-square centre by the app. It goes to the satellite engine and NOWHERE ELSE — not
//            /location, not vibeserver.json, not the directory, not the DAB receiver position or the ITU region.
//            It fills in only while the owner has none.
//
// Pure (no engine, no locks) so test-sat-observer can prove the precedence without the whole shim. The shim holds one
// under its own mutex and applies each Apply to satEngine().
#pragma once

namespace vibe { namespace sat {

class ObserverSource {
public:
    /** What the engine's observer should become after a change: nothing, set (lat, lon), or cleared. */
    struct Apply { enum Kind { None, Set, Clear } kind = None; double lat = 0, lon = 0; };

    /** The owner's published location changed (have = false: the owner has none now). */
    Apply owner(bool have, double lat, double lon, bool keepSky = true) {
        const bool had = ownerHave_;
        ownerHave_ = have; oLat_ = lat; oLon_ = lon;
        if (have) { fromDevice_ = false; return set(lat, lon); }
        // ★ No owner position any more: the device's fills in where there is one. Otherwise the engine keeps what it had
        //   (the behaviour before beta94 — an owner turning location off never cleared the sky).
        if (deviceHave_) { fromDevice_ = true; return set(dLat_, dLon_); }
        // ★★ b101 …except where the LISTENER gives the position (VibeServer Simple, keepSky = false): an owner who empties
        //    "Server location" must hand the sky to the listener's prompt, not leave their old place in it.
        if (!keepSky && had) { Apply a; a.kind = Apply::Clear; return a; }
        return Apply();
    }
    /** The phone's own position (Local Hardware) changed (have = false: CLEAR, no position on this phone). */
    Apply device(bool have, double lat, double lon) {
        deviceHave_ = have; dLat_ = lat; dLon_ = lon;
        if (ownerHave_) return Apply();   // ★ the owner's location rules; the phone's never replaces it
        if (have) { fromDevice_ = true; return set(lat, lon); }
        if (fromDevice_) { fromDevice_ = false; Apply a; a.kind = Apply::Clear; return a; }
        return Apply();
    }
    bool ownerSet() const { return ownerHave_; }
    bool deviceInUse() const { return fromDevice_; }

private:
    static Apply set(double lat, double lon) { Apply a; a.kind = Apply::Set; a.lat = lat; a.lon = lon; return a; }
    bool ownerHave_ = false, deviceHave_ = false, fromDevice_ = false;
    double oLat_ = 0, oLon_ = 0, dLat_ = 0, dLon_ = 0;
};

/* ★★ b101 VIBESERVER SIMPLE — THE LISTENER PLACES THE SKY (Stuart 12-01: "in simple mode we should allow satellite mode
 *  however the client needs to supply the location and obtain the passes"). A Simple server runs none of the owner's
 *  location (VibeServerBoot.effective keeps only Simple's own keys), so its sky had no observer and SATELLITE was hidden.
 *  There, and ONLY there, the one listener on the home network gives their position (`{"type":"sat","op":"place"}`) and
 *  it goes in through the DEVICE source above — the satellite engine and nowhere else; the server still computes every
 *  pass and Doppler from its own orbit data.
 *   · Only a LAN-only server (VibeServer Simple: lanOnly, one listener, never listed) — on any other server a listener
 *     must never move the owner's sky. Never the R36S (no satellites there at all).
 *   · Only while the OWNER has no location: theirs always wins (ObserverSource), and with one set nothing is asked.
 *   · The listener leaving KEEPS it: a one-listener home server's next visitor is almost always the same person, and the
 *     page sends its own again on every connect anyway. It is never written to disk (a restart forgets it). */
inline bool clientPlaces(bool lanOnly, bool handheld, bool ownerLocated) { return lanOnly && !handheld && !ownerLocated; }

/** A listener's position, checked and snapped to the centre of its 4-character Maidenhead square (2° × 1° — privacy: the
 *  server never holds a listener's position finer than that; a square's centre shifts AOS / LOS by a few seconds at most).
 *  `grid` gets the square ("IO92"). false = not a position on Earth (or 0,0 — the "no fix" every GPS stack reports). */
inline bool snapToSquare(double lat, double lon, double& sLat, double& sLon, char grid[5]) {
    if (!(lat == lat && lon == lon) || lat < -90 || lat > 90 || lon < -180 || lon > 180 || (lat == 0.0 && lon == 0.0)) return false;
    double x = lon + 180.0, y = lat + 90.0;
    if (x >= 360.0) x = 359.999999;   // ★ the poles and the antimeridian fall in the last square, not past it
    if (y >= 180.0) y = 179.999999;
    const int fx = (int)(x / 20.0), fy = (int)(y / 10.0);
    const int sx = (int)((x - fx * 20.0) / 2.0), sy = (int)(y - fy * 10.0);
    grid[0] = (char)('A' + fx); grid[1] = (char)('A' + fy); grid[2] = (char)('0' + sx); grid[3] = (char)('0' + sy); grid[4] = 0;
    sLon = fx * 20.0 + sx * 2.0 + 1.0 - 180.0;
    sLat = fy * 10.0 + sy + 0.5 - 90.0;
    return true;
}

}}  // namespace vibe::sat
