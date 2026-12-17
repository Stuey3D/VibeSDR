// Test-only: reads scripts/parity_trackers_dump.ts's little-endian records (its Writer class) — test_auto_squelch.cpp,
// test_binaural_tracker.cpp. Not part of any app build.
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

struct ParityReader {
    std::vector<uint8_t> d; size_t p = 0; bool bad = false;
    bool open(const char* path) {
        FILE* f = std::fopen(path, "rb");
        if (!f) return false;
        std::fseek(f, 0, SEEK_END); long n = std::ftell(f); std::fseek(f, 0, SEEK_SET);
        d.resize((size_t)n);
        const bool ok = std::fread(d.data(), 1, d.size(), f) == d.size();
        std::fclose(f);
        return ok;
    }
    bool more() const { return p < d.size() && !bad; }
    bool need(size_t n) { if (p + n > d.size()) { bad = true; return false; } return true; }
    uint8_t u8() { if (!need(1)) return 0; return d[p++]; }
    uint32_t u32() { if (!need(4)) return 0; uint32_t v; std::memcpy(&v, &d[p], 4); p += 4; return v; }
    double f64() { if (!need(8)) return 0; double v; std::memcpy(&v, &d[p], 8); p += 8; return v; }
    bool b() { return u8() != 0; }
    std::string str() { const uint32_t n = u32(); if (!need(n)) return {}; std::string s((const char*)&d[p], n); p += n; return s; }
    void f32s(std::vector<float>& out) { const uint32_t n = u32(); if (!need((size_t)n * 4)) return; out.resize(n); std::memcpy(out.data(), &d[p], (size_t)n * 4); p += (size_t)n * 4; }
};

/** Bit-identical doubles (NaN matches NaN; -0 is not +0). */
inline bool sameBits(double a, double b) {
    if (a != a && b != b) return true;
    uint64_t x, y; std::memcpy(&x, &a, 8); std::memcpy(&y, &b, 8);
    return x == y;
}
