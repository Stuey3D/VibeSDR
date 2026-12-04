// vibe_mains_grid.h — ★★ b101 ELECTRIC NOTCH's starting grid: 50 or 60 Hz for a place (Stuart 12-04: "put a 50/60 option in").
//
// The listener's 50 | 60 choice starts at the SERVER's region until they pick one — the hum a station carries is the
// grid where it was made, so the choice stays theirs; this is only the likelier first guess. From the server's location
// (its locator), coarse boxes for the 60 Hz grids; everywhere else, and with no location, 50.
//   · the Americas, except the southern cone (Argentina, Chile, Uruguay, Paraguay, Bolivia are 50);
//   · South Korea, Taiwan, the Philippines, Saudi Arabia (and its Gulf coast);
//   · Japan WEST of the Fuji line (~138.5° E: Nagoya, Osaka, Kyushu are 60; Tokyo, Tohoku, Hokkaido 50).
// A guess at a border is harmless: the listener picks the other with one press, and the notch does nothing on the
// wrong grid (test-mains-notch).
#pragma once
#include <cmath>

namespace vibe {

inline int mainsGridAt(double lat, double lon, bool valid) {
    if (!valid || !std::isfinite(lat) || !std::isfinite(lon)) return 50;
    // the Americas (Greenland is Danish: 50)
    if (lon >= -170.0 && lon <= -30.0 && !(lat > 59.0 && lon > -75.0)) {
        if (lat < -34.0) return 50;                                                // Argentina, Chile
        if (lat < -22.0 && lon < -58.0) return 50;                                 // …their north, Paraguay's west
        if (lat < -30.0 && lon < -53.5) return 50;                                 // Uruguay
        if (lat < -9.5 && lat >= -22.9 && lon < -57.5 && lon > -69.7) return 50;   // Bolivia
        return 60;
    }
    if (lat > 33.0 && lat < 38.7 && lon > 124.5 && lon < 131.0) return 60;   // South Korea
    if (lat > 21.8 && lat < 25.4 && lon > 119.9 && lon < 122.1) return 60;   // Taiwan
    if (lat > 4.5 && lat < 21.2 && lon > 116.8 && lon < 126.7) return 60;    // the Philippines
    if (lat > 16.3 && lat < 32.2 && lon > 34.5 && lon < 55.7 && !(lat > 22.0 && lon > 51.5)) return 60;   // Saudi Arabia
    if (lat > 30.0 && lat < 41.6 && lon > 129.0 && lon < 138.5) return 60;   // Japan west of the Fuji line
    return 50;
}

} // namespace vibe
