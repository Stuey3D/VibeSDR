// VibeSDR V12 — JS8 group names: the values just above the 28-bit standard-callsign range (2026-12-02).
//
// ★ PROTOCOL DATA, not code. These are the group addresses JS8 stations put on the air; their order is their
//  value: entry k (1-based) is sent as 262,177,560 + k in a 28-bit call field. Source: the JS8Call user guide's
//  group list (Jordan Sherer KN4CRD, public documentation) and what JS8 stations are heard transmitting; the
//  order was confirmed by packing every name through today's VibeSDR build as a black box (test-js8).
//  Entry 1 is the "incomplete call" marker a station sends in place of a call it could not hold.
#pragma once

namespace vibe {
namespace js8 {

inline constexpr const char* kGroupNames[] = {
    "<....>",
    "@ALLCALL", "@JS8NET",
    "@DX/NA", "@DX/SA", "@DX/EU", "@DX/AS", "@DX/AF", "@DX/OC", "@DX/AN",
    "@REGION/1", "@REGION/2", "@REGION/3",
    "@GROUP/0", "@GROUP/1", "@GROUP/2", "@GROUP/3", "@GROUP/4",
    "@GROUP/5", "@GROUP/6", "@GROUP/7", "@GROUP/8", "@GROUP/9",
    "@COMMAND", "@CONTROL", "@NET", "@NTS",
    "@RESERVE/0", "@RESERVE/1", "@RESERVE/2", "@RESERVE/3", "@RESERVE/4",
    "@APRSIS", "@RAGCHEW", "@JS8", "@EMCOMM", "@ARES", "@MARS", "@AMRRON", "@RACES", "@RAYNET",
    "@RADAR", "@SKYWARN", "@CQ", "@HB", "@QSO", "@QSOPARTY", "@CONTEST", "@FIELDDAY",
    "@SOTA", "@IOTA", "@POTA", "@QRP", "@QRO",
};
inline constexpr int kGroupCount = (int)(sizeof kGroupNames / sizeof kGroupNames[0]);
static_assert(kGroupCount == 54, "JS8 group list: 54 names");

} // namespace js8
} // namespace vibe
