// probe.cpp — what a KNOWN message looks like in the audio: probe AUDIO.f32 T0 < lines "slotUTC hz dt message" (offline tool)
// Per line: the best start / Hz, symbols right, and per eighth of the message: symbols right, Hz offset.
#include <cstdio>
#include <cmath>
#include <complex>
#include <string>
#include <vector>
#include <cstring>
extern "C" {
#include "ft8/message.h"
#include "ft8/encode.h"
#include "ft8/constants.h"
}
typedef std::complex<double> C;
int main(int argc, char** argv) {
    FILE* f = std::fopen(argv[1], "rb"); const double t0 = std::atof(argv[2]); const int R = 12000, N = 1920;
    std::vector<float> slot(17 * R); char line[256];
    while (std::fgets(line, sizeof line, stdin)) {
        double s, hz, dt; int at = 0; if (std::sscanf(line, "%lf %lf %lf %n", &s, &hz, &dt, &at) < 3) continue;
        std::string m = line + at; while (!m.empty() && (m.back() == '\n' || m.back() == ' ')) m.pop_back();
        ftx_message_t msg; if (ftx_message_encode(&msg, nullptr, m.c_str()) != FTX_MESSAGE_RC_OK) { std::printf("?? %s\n", m.c_str()); continue; }
        uint8_t tone[79]; ft8_encode(msg.payload, tone);
        const long i0 = std::lround((s - t0 - 1) * R); std::fill(slot.begin(), slot.end(), 0.f);
        std::fseek(f, std::max(0L, i0) * 4, SEEK_SET); if (std::fread(slot.data(), 4, slot.size(), f) < 1000) continue;
        auto corr = [&](int st, double fr, int k, int t) { C a = 0; const double w = -2 * M_PI * (fr + t * 6.25) / R; const int b = st + k * N; if (b < 0 || b + N > (int)slot.size()) return C(0);
            C r = std::polar(1.0, w * b), q = std::polar(1.0, w); for (int j = 0; j < N; j++) { a += (double)slot[b + j] * r; r *= q; } return a; };
        double be = -1, bf = 0; int bs = 0; const int s0 = (int)((1 + 0.5 + dt) * R);
        for (int ds = -2880; ds <= 2880; ds += 240) for (double df = -4; df <= 4; df += 1) { double e = 0; for (int k = 0; k < 79; k += 2) e += std::norm(corr(s0 + ds, hz + df, k, tone[k])); if (e > be) { be = e; bf = hz + df; bs = s0 + ds; } }
        const double f1 = bf; const int s1 = bs; be = -1;
        for (int ds = -240; ds <= 240; ds += 60) for (double df = -1; df <= 1; df += 0.25) { double e = 0; for (int k = 0; k < 79; k++) e += std::norm(corr(s1 + ds, f1 + df, k, tone[k])); if (e > be) { be = e; bf = f1 + df; bs = s1 + ds; } }
        int ok = 0, ok8[8] = {}, n8[8] = {}; double off[8];
        for (int k = 0; k < 79; k++) { int b = 0; double bp = -1; for (int t = 0; t < 8; t++) { const double p = std::norm(corr(bs, bf, k, t)); if (p > bp) { bp = p; b = t; } } ok += b == tone[k]; ok8[k / 10] += b == tone[k]; n8[k / 10]++; }
        for (int q = 0; q < 8; q++) { double bb = -1; for (double df = -6; df <= 6; df += 0.5) { double e = 0; for (int k = q * 10; k < std::min(79, q * 10 + 10); k++) e += std::norm(corr(bs, bf + df, k, tone[k])); if (e > bb) { bb = e; off[q] = df; } } }
        std::printf("%-24s hz %.2f dt %+.2f right %2d/79 |", m.c_str(), bf, bs / (double)R - 1.5, ok);
        for (int q = 0; q < 8; q++) std::printf(" %2d", ok8[q]); std::printf(" | Hz"); for (int q = 0; q < 8; q++) std::printf(" %+.1f", off[q]); std::printf("\n");
    }
}
