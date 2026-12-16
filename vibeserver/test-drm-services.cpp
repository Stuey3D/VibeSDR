// test-drm-services.cpp — ★★ 12-16 A DRM SIGNAL WITH TWO PROGRAMMES (Stuart: "do DRM stations send multiple services at the
// same time? if so do we have a switcher to change programmes?"). The test transmitter's second audio service (drm_tx.h
// TxConfig::second) through the receiver and the report (vibe_drm_report.h):
//   1. both streams arrive byte-exact, each its own (the second's counter carries 0x80);
//   2. every service's FAC is kept (facSvc) — not only the last one the FAC described;
//   3. the report lists both services ("services", "svc") and names the one PLAYING — label, language, service id —
//      steady from report to report (it used to follow whichever service the last FAC described, and flickered);
//   4. the text message follows the service listened to (listenService) — two services' pieces never mix;
//   5. a one-programme signal's report carries no "services" (the box exactly as before).
#include "decoders/drm/drm_receiver.h"
#include "decoders/drm/drm_tx.h"
#include "vibe_drm_report.h"
#include <cstdio>
#include <string>

using namespace vibedrm;

static int fails = 0, checks = 0;
#define CHECK(cond, ...) do { ++checks; if (!(cond)) { ++fails; std::printf("   FAIL: "); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

static bool has(const std::string& j, const std::string& k) { return j.find(k) != std::string::npos; }

struct Run { int64_t good[2] = {0, 0}, bad = 0; std::string text; RxStatus st; std::vector<std::string> reports; };

static Run run(bool second, int listen, int superFrames, int playing) {
    TxConfig c; c.second = second; c.mode = Mode::B; c.so = 3;
    Transmitter tx(c);
    int kmin, kmax; carrierRange(c.mode, c.so, kmin, kmax);
    Channel ch(1, 30, 120.0, 5.0, (kmax - kmin + 1) * double(kFs) / modeInfo(c.mode).tu, 11);
    Receiver rx; rx.listenService = listen;
    Run r;
    rx.onLogicalFrame = [&](const LogicalFrame& lf) {
        if (lf.bytes.size() < 8) { ++r.bad; return; }
        const int s = lf.stream;
        std::vector<uint8_t> b(lf.bytes.begin(), lf.bytes.end() - 4);   // without the text piece
        const bool mark = (b[0] & 0x80) != 0;
        if (s == 1) b[0] &= 0x7f;
        const int64_t n = (int64_t(b[0]) << 24) | (b[1] << 16) | (b[2] << 8) | b[3];
        const auto ref = testPayload(n, b.size());
        if (s >= 0 && s < 2 && (s == 1) == mark && ref == b) ++r.good[s]; else ++r.bad;
    };
    rx.onSuperFrame = [&] {
        vibe::DrmReportExtras x; x.playing = playing;
        if (rx.status().locked) r.reports.push_back(vibe::drmReportJson(rx.status(), x));
    };
    for (int sf = 0; sf < superFrames; ++sf) { const auto y = ch.run(tx.superFrame()); rx.feed(y.data(), int(y.size()), 24000); }
    r.st = rx.status(); r.text = r.st.text;
    return r;
}

int main() {
    std::printf("── two programmes, listening to the first (the default)\n");
    {
        Run r = run(true, -1, 40, -1);
        CHECK(r.st.locked, "not locked");
        CHECK(r.good[0] > 50 && r.good[1] > 50 && r.bad == 0, "streams: %lld / %lld good, %lld bad", (long long)r.good[0], (long long)r.good[1], (long long)r.bad);
        CHECK(r.st.facSeen == 3, "FAC services seen %d (want both)", r.st.facSeen);
        CHECK(r.st.facSvc[0].serviceId == 0xABCDEF && r.st.facSvc[1].serviceId == 0x123456, "service ids %06X / %06X",
              unsigned(r.st.facSvc[0].serviceId), unsigned(r.st.facSvc[1].serviceId));
        CHECK(r.st.sdc.svc[0].label == "VIBE TEST" && r.st.sdc.svc[1].label == "VIBE TWO", "labels '%s' / '%s'",
              r.st.sdc.svc[0].label.c_str(), r.st.sdc.svc[1].label.c_str());
        CHECK(r.text == "Hello from the VibeSDR DRM test transmitter", "text '%s'", r.text.c_str());
        // the last 10 reports: every one names programme 1 and lists both
        int steady = 0, n = 0;
        for (size_t i = r.reports.size() > 10 ? r.reports.size() - 10 : 0; i < r.reports.size(); ++i, ++n) {
            const std::string& j = r.reports[i];
            if (has(j, "\"label\":\"VIBE TEST\"") && has(j, "\"serviceId\":\"ABCDEF\"") && has(j, "\"language\":\"English\"")
                && has(j, "\"svc\":0") && has(j, "{\"i\":0,\"audio\":true,\"label\":\"VIBE TEST\",\"lang\":\"English\",\"id\":\"ABCDEF\"}")
                && has(j, "{\"i\":1,\"audio\":true,\"label\":\"VIBE TWO\",\"lang\":\"French\",\"id\":\"123456\"}")) ++steady;
        }
        CHECK(n == 10 && steady == 10, "%d of %d reports name the playing programme and list both", steady, n);
        if (!r.reports.empty()) std::printf("   last report: %.400s…\n", r.reports.back().c_str());
    }
    std::printf("── two programmes, listening to the second\n");
    {
        Run r = run(true, 1, 40, 1);
        CHECK(r.st.locked, "not locked");
        CHECK(r.text == "Second programme", "text '%s' (want the second service's)", r.text.c_str());
        const std::string j = r.reports.empty() ? "" : r.reports.back();
        CHECK(has(j, "\"label\":\"VIBE TWO\"") && has(j, "\"serviceId\":\"123456\"") && has(j, "\"language\":\"French\"") && has(j, "\"svc\":1"),
              "report: %.300s", j.c_str());
    }
    std::printf("── one programme: no list\n");
    {
        Run r = run(false, -1, 30, -1);
        CHECK(r.st.locked, "not locked");
        CHECK(r.good[0] > 50 && r.good[1] == 0 && r.bad == 0, "stream: %lld good, %lld bad", (long long)r.good[0], (long long)r.bad);
        const std::string j = r.reports.empty() ? "" : r.reports.back();
        CHECK(!j.empty() && !has(j, "\"services\"") && !has(j, "\"svc\"") && has(j, "\"label\":\"VIBE TEST\""), "report: %.300s", j.c_str());
    }
    std::printf("%s: %d checks, %d failed\n", fails ? "FAIL" : "PASS", checks, fails);
    return fails ? 1 : 0;
}
