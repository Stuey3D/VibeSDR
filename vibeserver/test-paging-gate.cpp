// test-paging-gate.cpp — WHERE PAGING MAY RUN (vibe_paging_gate.h, DecoderHost::pagingProcess). V12, 2026-11-16, for the R36S.
//
// ★★★ WHAT IS PINNED (b104, Stuart 12-13: paging comes to VibeServers by the owner's choice "Paging decoder: Off / Admin
//     only / Everybody"; before that it was local hardware only):
//   • the rule, every combination: the own-device way in (own device, not serving, a USB radio, a loopback socket); the
//     owner (a password set AND this session proved it); Off = nobody, Admin only = the owner, Everybody = all; ★ a
//     non-admin socket can never start it unless the owner chose Everybody; never VFO B; the refusals do not name paging;
//   • per-listener silence: one pipeline → every stream; a per-listener radio → only the paging listener's;
//   • a server host on Admin only: the owner's signed-in socket gets the pages, a guest mirroring the same host is sent not
//     one frame (no page, no state, no status), nothing to the gallery; on Everybody the guest gets the pages, text and all;
//   • the handheld's radio process: pages reach its own socket — NOTHING to the gallery, the host's log, or another host;
//   • the speaker: silence while a paging receiver runs, the person's own level the moment it stops — never changed;
//   • ★★★ RECORDINGS (Stuart, 2026-11-16: "nobody can record and decode again later"): what leaves the engine
//     (pagingAudioOut — every audio stream, int16 and the float VFO streams) is silence while a real receiver runs, so a
//     recording made of it is silence from its start when PAGE was already on, silence from the moment PAGE starts in the
//     middle of one, and the ordinary audio again, sample for sample, once PAGE stops; raw IQ out is refused meanwhile.
// ★ Silent; deterministic; no real paging traffic anywhere.
#include "vibe_decoder_host.h"
#include "vibe_paging_gate.h"
#include "benchsynth/flex_synth.h"

#include <atomic>
#include <cmath>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace vibe;
static int fails = 0;
static void ok(bool c, const std::string& w) { std::printf("  [%s] %s\n", c ? "PASS" : "FAIL", w.c_str()); if (!c) fails++; }

struct Peer : DecoderPeer {
    std::mutex m;
    std::vector<std::vector<uint8_t>> bin;
    std::vector<std::string> txt;
    bool open() const override { return true; }
    void binary(const uint8_t* d, size_t n) override { std::lock_guard<std::mutex> lk(m); bin.emplace_back(d, d + n); }
    void text(const std::string& s) override { std::lock_guard<std::mutex> lk(m); txt.push_back(s); }
    std::string lines() {
        std::lock_guard<std::mutex> lk(m); std::string o;
        for (auto& f : bin) if (f.size() >= 13 && f[0] == 0x01) {
            const uint32_t len = (uint32_t(f[9]) << 24) | (uint32_t(f[10]) << 16) | (uint32_t(f[11]) << 8) | f[12];
            if (13 + len == f.size()) o.append((const char*)f.data() + 13, len);
        }
        return o;
    }
    size_t frames() { std::lock_guard<std::mutex> lk(m); return bin.size() + txt.size(); }
};

static std::vector<std::complex<float>> flexIq() {
    std::vector<flexsyn::TxPage> pages(2);
    pages[0].cap = 123456; pages[0].kind = "alpha"; pages[0].text = "GATE TEST PAGE ONE";
    pages[1].cap = 234567; pages[1].kind = "alpha"; pages[1].text = "GATE TEST PAGE TWO";
    std::vector<flexsyn::Sym> sy;
    for (int f = 0; f < 4; ++f) { auto fr = flexsyn::frame(1600, 2, 1, 10 + f, f == 0 ? pages : std::vector<flexsyn::TxPage>{}); sy.insert(sy.end(), fr.begin(), fr.end()); }
    return flexsyn::fmIq(sy, 31250, 0, false, 24.0, 21, 16000);
}

/** A block of the channel's audio as the engine would send it: a 1 kHz tone, never silent. */
static std::vector<int16_t> toneBlock(int frames, int ch, int& phase) {
    std::vector<int16_t> b((size_t)frames * ch);
    for (int i = 0; i < frames; ++i, ++phase) {
        const int16_t v = (int16_t)std::lround(12000.0 * std::sin(2.0 * 3.14159265358979 * 1000.0 * phase / 48000.0));
        for (int c = 0; c < ch; ++c) b[(size_t)i * ch + c] = v;
    }
    return b;
}
/** One block through the engine's exit rule (what local_sdr_shim.cpp's senders do), appended to `rec` — the recorder. */
static void sendBlock(std::vector<int16_t>& rec, const std::vector<int16_t>& blk) {
    std::vector<int16_t> z;
    const int16_t* out = pagingAudioOut(blk.data(), blk.size(), DecoderHost::pagingRunning().load(), z);
    rec.insert(rec.end(), out, out + blk.size());
}
static bool allZero(const std::vector<int16_t>& v, size_t a, size_t b) { for (size_t i = a; i < b; ++i) if (v[i]) return false; return true; }
static bool sameAs(const std::vector<int16_t>& v, size_t at, const std::vector<int16_t>& ref) {
    for (size_t i = 0; i < ref.size(); ++i) if (v[at + i] != ref[i]) return false;
    return true;
}

int main() {
    std::printf("── the rule (vibe_paging_gate.h, b104: the device's own app, or a server by its owner's choice) ──\n");
    {
        // ★ the own-device way in: own device, not serving, a USB radio, a loopback socket — one of 16
        int localYes = 0;
        for (int b = 0; b < 16; ++b) if (pagingGateLocal(b & 1, b & 2, b & 4, b & 8)) { ++localYes; ok((b & 1) && !(b & 2) && (b & 4) && (b & 8), "the one own-device case"); }
        ok(localYes == 1, "own device: exactly 1 of 16 (" + std::to_string(localYes) + ")");
        ok(!pagingGateLocal(true, true, true, true), "own device but SERVING (a LAN / tunnel / proxy client can exist): not this way");
        // ★ the owner: an admin password set AND this socket proved it
        ok(pagingGateOwner(true, true) && !pagingGateOwner(false, true) && !pagingGateOwner(true, false), "the owner: a password set AND this session proved it");
        // ★ the server's choice: Off / Admin only / Everybody
        ok(!pagingGateServer(0, true) && !pagingGateServer(0, false), "Off: nobody — not even the signed-in owner");
        ok(pagingGateServer(1, true) && !pagingGateServer(1, false), "Admin only: the signed-in owner, nobody else");
        ok(pagingGateServer(2, true) && pagingGateServer(2, false), "Everybody: every listener");
        // ★★★ a non-admin can never start it unless the owner chose Everybody — every combination
        int nonAdminYes = 0;
        for (int reach = 0; reach <= 2; ++reach) for (int pw = 0; pw < 2; ++pw) for (int b = 0; b < 2; ++b) for (int e = 0; e < 2; ++e) {
            const bool owner = pagingGateOwner(pw, false);   // a socket that proved nothing
            const bool can = pagingGateAttach(e, false, pagingGateServer(reach, owner), b);
            if (can) { ++nonAdminYes; ok(reach == 2 && e && !b, "a non-admin starts it only on Everybody, engine able, VFO A"); }
        }
        ok(nonAdminYes == 2, "★ a non-admin socket: never, except Everybody (" + std::to_string(nonAdminYes) + " of 24 — the two password cases)");
        ok(!pagingGateOffer(true, false, pagingGateServer(1, pagingGateOwner(true, false))), "Admin only: no key for a listener who is not signed in");
        ok(!pagingGateEngine(true, false) && !pagingGateEngine(false, true) && pagingGateEngine(true, true), "the engine: built AND a radio whose IQ we demodulate");
        ok(!pagingGateAttach(true, true, true, true), "never on VFO B");
        // ★ the words: nothing names paging to anybody it is not offered to
        const std::string r0 = pagingRefusalText(false), r1 = pagingRefusalText(true), iq = pagingIqOutRefusalPlain();
        ok(r0.find("aging") == std::string::npos && r0.find("PAGE") == std::string::npos && iq.find("PAGE") == std::string::npos && iq.find("aging") == std::string::npos,
           "the refusal and the plain IQ refusal do not name paging: \"" + r0 + "\" / \"" + iq + "\"");
        ok(r1.find("VFO A") != std::string::npos, "VFO B's refusal (to someone PAGE is offered to) says VFO A");
    }
    std::printf("── per-listener silence (pagingSilencesFor) ──\n");
    ok(!pagingSilencesFor(0, false, true) && !pagingSilencesFor(0, true, true), "nothing pages: nothing silent");
    ok(pagingSilencesFor(1, false, false), "one pipeline (shared dial / one listener): every stream silent while PAGE runs");
    ok(pagingSilencesFor(1, true, true) && !pagingSilencesFor(1, true, false), "per-listener radio: only the paging listener's own streams");

    std::printf("── the speaker (pagingSpeakerLevel) ──\n");
    ok(pagingSpeakerLevel(0.8f, 1) == 0.0f, "paging running: silence, whatever the level");
    ok(pagingSpeakerLevel(0.8f, 0) == 0.8f, "paging stopped: the person's own level, unchanged");
    ok(pagingSpeakerLevel(0.0f, 0) == 0.0f, "muted before: still muted after");

    std::printf("── what leaves the engine (pagingAudioOut, pagingAllowsIqOut) ──\n");
    {
        std::vector<int16_t> z; std::vector<float> zf;
        const int16_t a[4] = {100, -200, 300, -400};
        const float f[3] = {0.5f, -0.25f, 0.125f};
        ok(pagingAudioOut(a, 4, 0, z) == a, "no paging: the block itself, untouched");
        const int16_t* o = pagingAudioOut(a, 4, 1, z);
        ok(o != a && o[0] == 0 && o[3] == 0 && z.size() == 4, "paging running: as many samples, all silence");
        const float* of = pagingAudioOut(f, 3, 2, zf);
        ok(of != f && of[0] == 0.0f && of[2] == 0.0f, "…the float streams (a VFO's own recording stream) too");
        ok(pagingAllowsIqOut(0) && !pagingAllowsIqOut(1), "raw IQ out: allowed with no receiver, refused while one runs");
        ok(std::string(pagingIqOutRefusal()).find("while PAGE runs") != std::string::npos, "…and the refusal says why");
    }

    std::printf("── b104 a server, Admin only: every frame to the owner's signed-in sockets ALONE ──\n");
    ok(DecoderHost::pagingBuilt() && DecoderHost::pagingProcess().load(), "built in, and every process may host it (who starts it is the shim's gate)");
    {
        struct Priv : Peer { bool admin; explicit Priv(bool a) : admin(a) {} bool privileged() const override { return admin; } };
        auto owner = std::make_shared<Priv>(true), guest = std::make_shared<Priv>(false);
        std::atomic<int> taps{0};
        DecoderHost::Env env; env.dialHz = [] { return 153.0e6; };
        env.tap = [&](const std::string&, const std::string&) { taps++; return DecoderTapPtr(); };
        env.pagingReach = [] { return 1; };   // ★ Admin only
        DecoderHost h(env, "server");
        h.addPeer(owner); h.addPeer(guest);   // ★ the guest is a mirror of the same host (a shared dial)
        ok(h.start("paging", "{\"type\":\"audio_extension_attach\",\"extension_name\":\"paging\",\"mode\":\"auto\"}") == DecoderHost::Start::Ok, "start on a server host: Ok (the shim has checked the owner)");
        const auto iq = flexIq();
        for (int rep = 0; rep < 2; ++rep)
            for (size_t i = 0; i < iq.size(); i += 625) { h.feedChannelIq(iq.data() + i, (int)std::min<size_t>(625, iq.size() - i), 31250); std::this_thread::sleep_for(std::chrono::microseconds(300)); }
        std::string got;
        for (int i = 0; i < 100 && (got = owner->lines()).find("GATE TEST PAGE TWO") == std::string::npos; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(50));
        ok(got.find("GATE TEST PAGE ONE") != std::string::npos && got.find("GATE TEST PAGE TWO") != std::string::npos, "the owner: both pages, text and all");
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        bool guestTrace = false;
        { std::lock_guard<std::mutex> lk(guest->m); guestTrace = !guest->bin.empty(); for (auto& t : guest->txt) if (t.find("paging") != std::string::npos) guestTrace = true; }
        ok(!guestTrace, "★ the guest on the same host: not one frame — no page, no state, no paging_status");
        ok(taps.load() == 0, "never the gallery");
        h.stop();
    }
    {
        struct Priv : Peer { bool admin; explicit Priv(bool a) : admin(a) {} bool privileged() const override { return admin; } };
        auto owner = std::make_shared<Priv>(true), guest = std::make_shared<Priv>(false);
        DecoderHost::Env env; env.dialHz = [] { return 153.0e6; };
        env.pagingReach = [] { return 2; };   // ★ Everybody
        DecoderHost h(env, "server");
        h.addPeer(owner); h.addPeer(guest);
        h.start("paging", "{\"type\":\"audio_extension_attach\",\"extension_name\":\"paging\",\"mode\":\"auto\"}");
        const auto iq = flexIq();
        for (int rep = 0; rep < 2; ++rep)
            for (size_t i = 0; i < iq.size(); i += 625) { h.feedChannelIq(iq.data() + i, (int)std::min<size_t>(625, iq.size() - i), 31250); std::this_thread::sleep_for(std::chrono::microseconds(300)); }
        std::string got;
        for (int i = 0; i < 100 && (got = guest->lines()).find("GATE TEST PAGE TWO") == std::string::npos; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(50));
        ok(got.find("GATE TEST PAGE ONE") != std::string::npos && got.find("GATE TEST PAGE TWO") != std::string::npos, "Everybody: a listener who is not the owner sees the pages, text and all");
        h.stop();
    }

    std::printf("── the handheld's radio process: pages reach its own socket, nothing else ──\n");
    {
        auto peer = std::make_shared<Peer>(), other = std::make_shared<Peer>();
        std::atomic<int> taps{0};
        std::mutex lm; std::string logs;
        DecoderHost::Env env; env.dialHz = [] { return 153.0e6; };
        env.tap = [&](const std::string&, const std::string&) { taps++; return DecoderTapPtr(); };
        env.log = [&](const std::string& s) { std::lock_guard<std::mutex> lk(lm); logs += s + "\n"; };
        DecoderHost h(env, "handheld"), h2(env, "someone-else");
        h.addPeer(peer); h2.addPeer(other);
        const auto r = h.start("paging", "{\"type\":\"audio_extension_attach\",\"extension_name\":\"paging\",\"mode\":\"auto\"}");
        ok(r == DecoderHost::Start::Ok, "start(\"paging\") in the handheld's process: Ok");
        ok(h.wantsChannelIq() && DecoderHost::pagingRunning().load() == 1, "it wants the channel IQ; one receiver running (the speaker's silence)");
        const auto iq = flexIq();
        for (int rep = 0; rep < 2; ++rep)
            for (size_t i = 0; i < iq.size(); i += 625) { h.feedChannelIq(iq.data() + i, (int)std::min<size_t>(625, iq.size() - i), 31250); std::this_thread::sleep_for(std::chrono::microseconds(300)); }
        std::string got;
        for (int i = 0; i < 100 && (got = peer->lines()).find("GATE TEST PAGE TWO") == std::string::npos; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(50));
        ok(got.find("[FLEX 1600/2 \xc2\xb7 0123456 \xc2\xb7 A] GATE TEST PAGE ONE") != std::string::npos, "page one reached the paging socket: " + got.substr(0, got.find('\n')));
        ok(got.find("GATE TEST PAGE TWO") != std::string::npos, "page two too");
        ok(taps.load() == 0, "the gallery was never asked (no tap for paging)");
        { std::lock_guard<std::mutex> lk(lm); ok(logs.find("GATE TEST") == std::string::npos && logs.find("0123456") == std::string::npos, "the host's log has no page text or capcode"); }
        ok(other->frames() == 0, "a socket on another host got nothing");
        h.stop();
        ok(!h.wantsChannelIq() && DecoderHost::pagingRunning().load() == 0, "stopped: no receiver running — the speaker's own level is back");
        ok(pagingSpeakerLevel(0.6f, DecoderHost::pagingRunning().load()) == 0.6f, "…the level the person had");
    }
    std::printf("── a recording while PAGE runs is silence (a real receiver started and stopped) ──\n");
    {
        const char* attach = "{\"type\":\"audio_extension_attach\",\"extension_name\":\"paging\",\"mode\":\"auto\"}";
        DecoderHost::Env env; env.dialHz = [] { return 153.0e6; };
        const int kB = 960, ch = 2;   // 20 ms blocks of stereo, as the engine sends
        // 1. PAGE already on when REC is pressed: the whole recording is silence
        {
            DecoderHost h(env, "handheld"); h.addPeer(std::make_shared<Peer>());
            ok(h.start("paging", attach) == DecoderHost::Start::Ok, "PAGE on");
            std::vector<int16_t> rec; int ph = 0;
            for (int b = 0; b < 50; ++b) sendBlock(rec, toneBlock(kB, ch, ph));
            ok(rec.size() == (size_t)50 * kB * ch && allZero(rec, 0, rec.size()), "REC started with PAGE on: 1 s recorded, every sample silent");
            h.stop();
        }
        // 2. PAGE starts in the middle of a recording, then stops: tone · silence · the tone again, exactly
        {
            DecoderHost h(env, "handheld"); h.addPeer(std::make_shared<Peer>());
            std::vector<int16_t> rec; int ph = 0;
            for (int b = 0; b < 25; ++b) sendBlock(rec, toneBlock(kB, ch, ph));
            const size_t before = rec.size();
            ok(!allZero(rec, 0, before), "before PAGE: the channel's audio is recorded");
            ok(h.start("paging", attach) == DecoderHost::Start::Ok, "PAGE started mid-recording");
            for (int b = 0; b < 25; ++b) sendBlock(rec, toneBlock(kB, ch, ph));
            const size_t during = rec.size();
            ok(allZero(rec, before, during), "while PAGE runs: the rest of the recording is silence (" + std::to_string((during - before) / ch) + " frames)");
            h.stop();
            ok(DecoderHost::pagingRunning().load() == 0, "PAGE stopped");
            std::vector<std::vector<int16_t>> after;
            for (int b = 0; b < 25; ++b) { after.push_back(toneBlock(kB, ch, ph)); sendBlock(rec, after.back()); }
            bool same = true; size_t at = during;
            for (auto& blk : after) { same = same && sameAs(rec, at, blk); at += blk.size(); }
            ok(same && rec.size() == (size_t)75 * kB * ch, "after PAGE: the ordinary audio again, sample for sample, the recording unbroken");
        }
        // 3. raw IQ out follows the same counter
        {
            DecoderHost h(env, "handheld"); h.addPeer(std::make_shared<Peer>());
            ok(pagingAllowsIqOut(DecoderHost::pagingRunning().load()), "no PAGE: raw IQ out may run");
            h.start("paging", attach);
            ok(!pagingAllowsIqOut(DecoderHost::pagingRunning().load()), "PAGE on: raw IQ out refused (and not a sample queued)");
            h.stop();
            ok(pagingAllowsIqOut(DecoderHost::pagingRunning().load()), "PAGE off: raw IQ out may run again");
        }
    }
    std::printf("\n%s (%d failed)\n", fails ? "FAILED" : "ALL PASS", fails);
    return fails ? 1 : 0;
}
