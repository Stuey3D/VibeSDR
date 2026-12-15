// vibe_hfdl_stations.h — V12 HFDL ground stations: DATA, not code (2026-12-02, docs/v12/CLEAN-FINAL.md).
//
// ★ SOURCES.
//   • ID → name: the airframes.io public ground-station API, https://api.airframes.io/hfdl/ground-stations
//     (fetched 2026-12-02). The short name is the site's town as that API gives it. IDs 1–17 are protocol facts;
//     ID 12 is out of service (no name: it shows as its number).
//   • Position: the public coordinates of each site's town, rounded to 0.1° (display only, never used for maths).
//     The authoritative positions and the complete frequency lists are the network's own system table (HFNPDU 0xD0);
//     none has been captured yet. The frequency table in use (v52, or a newer one learnt from the air) and the squitter
//     that names its version live in vibe_hfdl_systable.h (hfdl-systable 12-13).
//   • Active frequencies (kHz, USB dial; the carrier is 1440 Hz above — ITU-R M.1458): what the airframes.io API
//     listed as active on the fetch date — a SNAPSHOT that changes through the day, kept for information only.
#pragma once

namespace vibehfdl {

struct GroundStation {
    int id;
    const char* name;       ///< short display name ("" = show the number)
    const char* place;      ///< the site in full
    double lat, lon;        ///< ° (approximate, display only)
    int active[4];          ///< airframes.io "active" kHz on 2026-12-02, 0-terminated (a snapshot)
};

inline constexpr GroundStation kGroundStations[] = {
    {  1, "San Francisco", "San Francisco, California, USA",  37.4, -122.4, { 21934, 17919, 0 } },
    {  2, "Molokai",       "Molokai, Hawaii, USA",            21.2, -157.2, { 8936, 6565, 5514, 0 } },
    {  3, "Reykjavik",     "Reykjavik, Iceland",              64.1,  -21.9, { 11184, 8977, 0 } },
    {  4, "Riverhead",     "Riverhead, New York, USA",        40.9,  -72.6, { 13276, 8912, 0 } },
    {  5, "Auckland",      "Auckland, New Zealand",          -37.0,  174.8, { 13351, 10084, 0 } },
    {  6, "Hat Yai",       "Hat Yai, Thailand",                6.9,  100.4, { 13270, 5655, 0 } },
    {  7, "Shannon",       "Shannon, Ireland",                52.7,   -8.9, { 8942, 0 } },
    {  8, "Johannesburg",  "Johannesburg, South Africa",     -26.1,   28.1, { 21949, 13321, 0 } },
    {  9, "Barrow",        "Barrow (Utqiagvik), Alaska, USA", 71.3, -156.8, { 5544, 0 } },
    { 10, "Muan",          "Muan, South Korea",               35.0,  126.4, { 10060, 5502, 0 } },
    { 11, "Albrook",       "Albrook, Panama",                  9.0,  -79.6, { 10063, 0 } },
    { 12, "",              "(no longer in service)",           0.0,    0.0, { 0 } },
    { 13, "Santa Cruz",    "Santa Cruz, Bolivia",            -17.7,  -63.1, { 21997, 13315, 0 } },
    { 14, "Krasnoyarsk",   "Krasnoyarsk, Russia",             56.2,   92.5, { 5622, 0 } },
    { 15, "Al Muharraq",   "Al Muharraq, Bahrain",            26.3,   50.6, { 17967, 13312, 0 } },
    { 16, "Agana",         "Agana, Guam",                     13.5,  144.8, { 21928, 11306, 8927, 0 } },
    { 17, "Canarias",      "Gran Canaria, Canary Islands, Spain", 27.9, -15.4, { 21955, 17928, 0 } },
};

} // namespace vibehfdl
