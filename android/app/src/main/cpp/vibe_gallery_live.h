// vibe_gallery_live.h — ★★ b101 LIVE NOW: the gallery's items WHILE they are being received (Stuart, 2026-12-04).
//
// ★★★ WHAT STUART ASKED FOR: a LIVE NOW row at the top of the gallery — every item being decoded right now, by background
//     decoding and by listeners' decoders alike ("WEFAX · Bangkok HSW64 · drawing, line 412", "NAVTEX · Istanbul ·
//     receiving", an SSTV picture filling in) — and TAP TO WATCH IT: the chart drawing line by line, the text arriving, the
//     status and SNR strips, the "Auto Interference Removal" strip where the decoder has the canceller. A late joiner sees
//     everything received so far first, then the rest live; when it finishes the live view becomes the saved item.
//
// ── Where it comes from: a TEE beside the gallery's own tap, never a second decoder ─────────────────────────────────
//   Every decoder's gallery copy is made by ONE factory (vibe_bgdecode.h makeGalleryTap — background decoding's VFOs and a
//   listener's decoder alike). For the kinds that build up over time (WEFAX, SSTV, NAVTEX) it is wrapped in a LiveTap
//   (tee()), which forwards every call to the gallery's tap unchanged and keeps the LIVE copy here. No extra decoding, no
//   change to what is saved. A kind that is instant (a DSC call, a spot) or a day log is not live: nothing to watch.
//   ★ Only where the gallery keeps the item (the gallery on; a listener's decodes kept — the factory is not asked otherwise):
//     LIVE NOW is the gallery's front row, and its end is a gallery item.
//   ★ The live item learns the NAME it was saved under from the store itself: Store::add reports every item added on the
//     calling thread to whoever is listening there (vibe_gallery.h addedNames) — the tee listens around its forwarded call,
//     on the decoder's own thread, so the chart the gallery's tap just wrote is the one this item becomes.
//
// ── What a viewer is sent (one WebSocket per viewer — GET /vibeserver/gallery/live/ws?id=…) ────────────────────────────
//   text  {"t":"hello","id","kind","title","w","ch","rows","strip","started","origin","state"}   first, once
//   text  {"t":"text","at":N,"s":"…"}         NAVTEX: the characters from offset N (a late joiner gets at:0, all of it)
//   bin   [0x01][u32 row0][u32 rows][PNG]      a strip of the picture, drawn at row0 (replaces what was there)
//   text  {"t":"status","phase","snr","lines","mode","cleanup":{on,active,note}}   on change, at most once a round
//   text  {"t":"done","name","title"}  — saved: the client opens the saved item in place · {"t":"ended"} — not kept
//   text  {"t":"full","n","max"} — the owner's limit is reached (then the socket closes) · {"t":"gone"} — no such item
//
// ── ★★★ THE COSTS (Stuart's standing rules) ──────────────────────────────────────────────────────────────────────────
//   · NO EXTRA DECODER CPU. The decoder thread does a memcpy of each line under a short lock, and — WEFAX only — one PNG of
//     a 32-line strip when the chart moves past it (~2 ms on a Pi 2, every 16 s). Nothing else; never a socket.
//   · ONE ENCODING FOR EVERY VIEWER. A strip's PNG is made once per change and shared (Item::stripPng — one encoder at a
//     time per item, cached by version); every viewer is sent the same bytes. With nobody watching, nothing is encoded
//     except the WEFAX seal above (which keeps a chart's live copy compressed: ~1/3 the raw size, not 5 MB a chart).
//   · A SLOW VIEWER NEVER HOLDS ANYTHING UP. Each viewer's thread brings ITS cursor up to date (catchUp) at most every
//     ½ s, within a byte budget, and only while its socket's outbox is under kBacklog — a viewer that falls behind simply
//     skips rounds, and the next one sends the LATEST version of each changed strip (coalesced: a strip redrawn five
//     times is sent once). Bounded per viewer whatever the link does; the decoder thread never waits on a viewer.
//   · NO RADIO. A viewer takes no listener slot, cannot tune, is not counted as a listener anywhere public.
//
// ── The owner's limit, "like the map" (ServerConfig::galleryLiveViewers; vibe_airsea_viewers.h's pattern) ─────────────
//   "Live gallery viewers" — how many may watch at once, across the whole server (0 = no limit, kHardMax still; 10 by
//   default). Counted MACHINE-WIDE with the decoder slots' trick (vibe_decoder_host.h FileSlots): viewer i holds
//   <dir>/gallery-live-<i>.lock under an exclusive flock for as long as its socket is open, so every radio process on the
//   box counts every other's viewers, and a crashed one's lock is released by the kernel. A viewer refused is told
//   {"t":"full"} — the client says "Live view full — try again shortly" and the saved items stay browsable.
#pragma once
#include "vibe_decoder_host.h"
#include "vibe_gallery.h"
#include "vibe_navtex_stations.h"
#include "vibe_png.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <vector>

#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

namespace vibe {
namespace galive {

static constexpr uint32_t kStripWefax = 32;      ///< rows a WEFAX strip holds (16 s at 120 LPM)
static constexpr uint32_t kStripSstv = 16;
static constexpr uint32_t kWideMax = 1024;       ///< a WEFAX line wider than this is halved for the live view
static constexpr uint32_t kMaxLines = 3000;      ///< as the gallery's picture tap: past it, a new item
static constexpr uint32_t kChartLines = 600;     ///< a listener's WEFAX with no start tone / phasing is listed from here
static constexpr size_t   kTextMax = 32768;      ///< a NAVTEX live text past this stops growing (a message is ≤ a few KB)
static constexpr int64_t  kListedIdleMs = 120000; ///< nothing new for 2 minutes: not shown in LIVE NOW (it may still save)
static constexpr int64_t  kDoneKeepMs = 120000;  ///< a finished item still answers "done" (a viewer opening it late)
static constexpr int64_t  kStaleMs = 30 * 60000; ///< an open item with nothing new for 30 min is forgotten
static constexpr int64_t  kNavIdleMs = 75000;    ///< NAVTEX: no text for 75 s — the message is over, saved or not
static constexpr int64_t  kNavSaveWaitMs = 90000; ///< …and the gallery's save of it is waited for this long
static constexpr size_t   kMaxItems = 64;        ///< bounded whatever the decoders do
static constexpr int      kDefaultMax = 10;      ///< the owner's limit by default
static constexpr int      kHardMax = 200;        ///< "no limit" still means at most this many
static constexpr size_t   kRoundBytes = 192 * 1024;   ///< what one viewer round may add to its socket
static constexpr size_t   kBacklog = 384 * 1024;      ///< a viewer's outbox past this skips rounds (coalesced)

inline int64_t nowMs() { return gallery::nowUtcMs(); }

enum class State { Open, Done, Ended };

/** One live item: a picture (WEFAX, SSTV) or a text (NAVTEX). Written by its LiveTap on the decoder's thread, read by the
 *  viewers' threads; every field under `m` (short holds only — a memcpy, never an encode or a socket). */
class Item {
public:
    /** ★ A strip's 4-row group — what a viewer who is keeping up is sent (2 s of WEFAX, ~1 s of SSTV), never the whole
     *  growing strip again: the live cost is the new rows, not the strip re-sent every round. */
    struct Sub { uint64_t ver = 0, pngVer = 0; std::shared_ptr<const std::string> png; };
    struct Strip {
        uint32_t row0 = 0, rows = 0;               ///< rows [row0, row0 + rows) are held
        std::vector<uint8_t> raw;                  ///< w × rows × ch (empty once a WEFAX strip is sealed)
        std::shared_ptr<const std::string> png;    ///< the shared encoding of version pngVer (the whole strip)
        uint64_t ver = 0, pngVer = 0;
        bool sealed = false;
        std::vector<Sub> subs;                     ///< per kSubRows group (their encodings let go when sealed)
    };
    static constexpr uint32_t kSubRows = 4;

    // ── identity (set before the item is published; never changed) ──
    std::string id, kind, origin, profile;
    double freqHz = 0;
    int64_t startedMs = 0;
    bool image = false;
    uint32_t srcW = 0, w = 0, ch = 1, stripRows = kStripWefax, hintH = 0;
    bool keepRaw = false;   ///< SSTV: every strip kept raw (small; redraws replace rows) · WEFAX: sealed strips drop it

    // ── called by the tap (decoder thread) ──
    void setTitle(const std::string& t) { std::lock_guard<std::mutex> lk(m); if (t != title_) { title_ = t; bump_(); } }
    std::string title() const { std::lock_guard<std::mutex> lk(m); return title_; }
    void setListed() { std::lock_guard<std::mutex> lk(m); if (!listed_) { listed_ = true; bump_(); } }
    /** Nothing more will arrive (NAVTEX's NNNN, its end lost): out of LIVE NOW while the gallery's save is awaited. */
    void setOver() { std::lock_guard<std::mutex> lk(m); if (!over_) { over_ = true; bump_(); } }
    bool over() const { std::lock_guard<std::mutex> lk(m); return over_; }
    bool listed() const { std::lock_guard<std::mutex> lk(m); return listed_; }

    /** One picture row (the decoder's own line: srcW px × ch). Returns the strips the chart has moved past (WEFAX), for the
     *  caller to seal() outside the lock. */
    std::vector<size_t> putRow(uint32_t row, const uint8_t* px, uint32_t pxW) {
        std::vector<size_t> seal;
        if (!image || pxW != srcW || w == 0) return seal;
        std::lock_guard<std::mutex> lk(m);
        if (state_ != State::Open) return seal;
        const size_t k = row / stripRows;
        if (k > 4096) return seal;
        if (strips_.size() <= k) {
            const size_t was = strips_.size();
            strips_.resize(k + 1);
            for (size_t i = was; i <= k; ++i) strips_[i].row0 = (uint32_t)(i * stripRows);
        }
        Strip& s = strips_[k];
        if (s.sealed && !keepRaw) { ++late_; return seal; }   // ★ a row re-sent into a strip already sealed: the saved chart has it
        const uint32_t r = row - s.row0;
        const size_t rowB = (size_t)w * ch;
        if (s.raw.size() < (size_t)(r + 1) * rowB) s.raw.resize((size_t)(r + 1) * rowB, ch == 1 ? 255 : 0);
        uint8_t* dst = s.raw.data() + (size_t)r * rowB;
        if (w == srcW) std::memcpy(dst, px, rowB);
        else for (uint32_t x = 0; x < w; ++x)   // ★ halved: the mean of each pair (grey only — WEFAX)
            dst[x] = (uint8_t)(((unsigned)px[2 * x] + (unsigned)px[std::min<uint32_t>(2 * x + 1, srcW - 1)] + 1) / 2);
        if (r + 1 > s.rows) s.rows = r + 1;
        { const size_t j = r / kSubRows; if (s.subs.size() <= j) s.subs.resize(j + 1); ++s.subs[j].ver; }
        ++s.ver; ++lines_;
        if (row + 1 > maxRow_) maxRow_ = row + 1;
        lastMs_ = nowMs(); bump_();
        if (!keepRaw) for (size_t i = sealedTo_; i < k; ++i) if (!strips_[i].sealed && strips_[i].rows) seal.push_back(i);
        if (!keepRaw && k > sealedTo_) sealedTo_ = k;
        return seal;
    }
    /** A strip the chart has moved past: encoded once, its raw rows let go (WEFAX). Called OUTSIDE the lock. */
    void seal(size_t k) {
        std::vector<uint8_t> raw; uint32_t rows = 0; uint64_t v = 0;
        { std::lock_guard<std::mutex> lk(m);
          if (k >= strips_.size() || strips_[k].sealed) return;
          raw = strips_[k].raw; rows = strips_[k].rows; v = strips_[k].ver; }
        auto png = std::make_shared<const std::string>(rows ? png::encode((int)w, (int)rows, (int)ch, raw.data()) : std::string());
        std::lock_guard<std::mutex> lk(m);
        if (k >= strips_.size()) return;
        Strip& s = strips_[k];
        if (s.ver == v) { s.png = png; s.pngVer = v; }
        s.sealed = true;
        if (s.png && s.pngVer == s.ver) { s.raw.clear(); s.raw.shrink_to_fit(); for (auto& u : s.subs) u.png.reset(); }
    }
    void addText(const std::string& t) {
        std::lock_guard<std::mutex> lk(m);
        if (state_ != State::Open || t.empty()) return;
        if (text_.size() >= kTextMax) return;
        text_ += t.substr(0, kTextMax - text_.size());
        lastMs_ = nowMs(); bump_();
    }
    void setPhase(const std::string& p) { std::lock_guard<std::mutex> lk(m); if (p != phase_) { phase_ = p; ++statusVer_; bump_(); } }
    void setMode(const std::string& p) { std::lock_guard<std::mutex> lk(m); if (p != mode_) { mode_ = p; ++statusVer_; bump_(); } }
    /** The SNR (dB) — smoothed, published at most once a second. */
    void noteSnr(double db) {
        if (!std::isfinite(db)) return;
        std::lock_guard<std::mutex> lk(m);
        // ★★ (Stuart 12-04: "SNR −35 dB" live on an Athens chart the gallery then called about 0) the saved item's figure is a
        //    POWER average over the whole capture (vibe_capture_quality.h: Σsignal / Σnoise), so the live one is too — a few
        //    lines at the −47 dB floor no longer drag it down; it converges on what the gallery will show.
        snrLin_ += std::pow(10.0, std::min(db, 60.0) / 10.0); ++snrN_;
        snrAvg_ = 10.0 * std::log10(snrLin_ / (double)snrN_);
        const int64_t now = nowMs();
        if (now - snrAt_ >= 1000 && (!std::isfinite(snr_) || std::fabs(snrAvg_ - snr_) >= 0.5)) { snr_ = snrAvg_; snrAt_ = now; ++statusVer_; bump_(); }
    }
    /** The running average behind the published figure (tests). */
    double snrAvgNow() const { std::lock_guard<std::mutex> lk(m); return snrAvg_; }
    /** The decoder's clean-up status ({"type":"decoder_note","on","active","note"} — the radar canceller), when it has one. */
    void setCleanup(bool on, bool active, const std::string& note) {
        std::lock_guard<std::mutex> lk(m);
        const std::string j = std::string("{\"on\":") + (on ? "true" : "false") + ",\"active\":" + (active ? "true" : "false")
                            + ",\"note\":\"" + gallery::jsonEsc(gallery::printable(note, 80)) + "\"}";
        if (j != cleanup_) { cleanup_ = j; ++statusVer_; bump_(); }
    }
    /** It was saved as `name` — the live view becomes that item. */
    void done(const std::string& name, const std::string& savedTitle) {
        std::lock_guard<std::mutex> lk(m);
        if (state_ != State::Open) return;
        state_ = State::Done; saved_ = name; savedTitle_ = savedTitle; endMs_ = nowMs(); bump_();
        dropRaw_();
    }
    /** It stopped and the gallery did not keep it (too short, static, cut off before it was a picture). */
    void ended() {
        std::lock_guard<std::mutex> lk(m);
        if (state_ != State::Open) return;
        state_ = State::Ended; endMs_ = nowMs(); bump_();
        dropRaw_(); strips_.clear(); text_.clear();
    }

    // ── read by the registry and the viewers ──
    State state() const { std::lock_guard<std::mutex> lk(m); return state_; }
    std::string savedName() const { std::lock_guard<std::mutex> lk(m); return saved_; }
    uint64_t version() const { return ver_.load(std::memory_order_relaxed); }
    uint32_t lines() const { std::lock_guard<std::mutex> lk(m); return lines_; }
    uint32_t maxRow() const { std::lock_guard<std::mutex> lk(m); return maxRow_; }
    size_t textSize() const { std::lock_guard<std::mutex> lk(m); return text_.size(); }
    int64_t lastMs() const { std::lock_guard<std::mutex> lk(m); return lastMs_; }
    int64_t endMs() const { std::lock_guard<std::mutex> lk(m); return endMs_; }
    size_t lateRows() const { std::lock_guard<std::mutex> lk(m); return late_; }
    /** Bytes held for this item (raw rows + encoded strips + text) — the tests' bound, the admin's curiosity. */
    size_t heldBytes() const {
        std::lock_guard<std::mutex> lk(m);
        size_t n = text_.size();
        for (const auto& s : strips_) n += s.raw.capacity() + (s.png ? s.png->size() : 0);
        return n;
    }
    /** "drawing, line 412" · "Scottie 1 · line 120 of 256" · "receiving · 312 characters" */
    std::string progressWords() const {
        std::lock_guard<std::mutex> lk(m);
        if (!image) return "receiving \xc2\xb7 " + std::to_string(text_.size()) + " characters";
        if (kind == "sstv") return (mode_.empty() ? std::string() : mode_ + " \xc2\xb7 ") + "line " + std::to_string(maxRow_)
                                 + (hintH ? " of " + std::to_string(hintH) : std::string());
        return "drawing, line " + std::to_string(maxRow_);
    }
    /** The LIVE NOW row's JSON. */
    std::string rowJson(const std::string& via, int64_t now) const {
        const std::string prog = progressWords();
        std::lock_guard<std::mutex> lk(m);
        char b[96];
        std::snprintf(b, sizeof b, ",\"hz\":%.0f,\"started\":%lld,\"idle\":%lld", freqHz, (long long)(startedMs / 1000),
                      (long long)std::max<int64_t>(0, (now - lastMs_) / 1000));
        return "{\"id\":\"" + id + "\",\"kind\":\"" + kind + "\",\"title\":\"" + gallery::jsonEsc(title_) + "\",\"progress\":\""
             + gallery::jsonEsc(prog) + "\",\"o\":\"" + origin + "\",\"p\":\"" + gallery::jsonEsc(profile) + "\",\"lines\":"
             + std::to_string(image ? maxRow_ : (uint32_t)text_.size()) + b + ",\"via\":\"" + gallery::jsonEsc(via) + "\"}";
    }

    /** ── A viewer's place in this item: what it has been sent. ── */
    struct Cursor {
        bool hello = false, finished = false;
        std::vector<uint64_t> stripVer;   ///< per strip: the version it was fully up to date at (0 = never)
        std::vector<std::vector<uint64_t>> subVer;   ///< per strip, per 4-row group: the version last sent
        size_t textAt = 0;
        uint64_t statusVer = 0;
        uint64_t seen = ~0ull;            ///< the item's version at the last round (unchanged → nothing to do)
    };
    struct Msg { bool binary = false; std::string data; std::shared_ptr<const std::string> png; uint32_t row0 = 0, rows = 0; };

    /** ★★ Bring one viewer up to date — the messages to send, within `budget` bytes (the rest next round). The first round
     *  of a late joiner is the SNAPSHOT: hello, every strip / all the text so far, the status; later rounds are the deltas.
     *  Encodings are shared (stripPng); nothing here touches a socket. */
    std::vector<Msg> catchUp(Cursor& c, size_t budget) {
        std::vector<Msg> out;
        if (c.finished) return out;
        const uint64_t v = version();
        if (c.hello && v == c.seen) return out;
        size_t used = 0;
        if (!c.hello) {
            std::lock_guard<std::mutex> lk(m);
            char b[160];
            std::snprintf(b, sizeof b, ",\"w\":%u,\"ch\":%u,\"rows\":%u,\"h\":%u,\"strip\":%u,\"hz\":%.0f,\"started\":%lld", w, ch, maxRow_, hintH,
                          stripRows, freqHz, (long long)(startedMs / 1000));
            out.push_back({ false, "{\"t\":\"hello\",\"id\":\"" + id + "\",\"kind\":\"" + kind + "\",\"title\":\"" + gallery::jsonEsc(title_)
                                   + "\",\"o\":\"" + origin + "\",\"image\":" + (image ? "true" : "false") + b + "}", nullptr });
            c.hello = true;
        }
        bool more = false;
        if (image) {
            const int64_t now = nowMs();
            size_t n;
            { std::lock_guard<std::mutex> lk(m); n = strips_.size(); }
            if (c.stripVer.size() < n) { c.stripVer.resize(n, 0); c.subVer.resize(n); }
            for (size_t k = 0; k < n; ++k) {
                uint64_t sv; uint32_t row0, rows; bool sealed, quiet; std::vector<uint64_t> subs;
                { std::lock_guard<std::mutex> lk(m);
                  if (k >= strips_.size()) break;   // ★ ended meanwhile (its strips let go)
                  const Strip& st = strips_[k];
                  sv = st.ver; row0 = st.row0; rows = st.rows; sealed = st.sealed;
                  quiet = state_ != State::Open || now - lastMs_ > 3000;
                  if (sv == 0 || sv == c.stripVer[k]) continue;
                  subs.reserve(st.subs.size()); for (const auto& u : st.subs) subs.push_back(u.ver); }
                if (used >= budget) { more = true; break; }
                auto& sent = c.subVer[k];
                if (sent.size() < subs.size()) sent.resize(subs.size(), 0);
                // ★ the 4-row groups this viewer lacks; the last, part-filled group only once the strip is sealed or quiet
                std::vector<size_t> miss;
                for (size_t j = 0; j < subs.size(); ++j) {
                    const bool full = rows >= (uint32_t)((j + 1) * kSubRows);
                    if (subs[j] && subs[j] != sent[j] && (full || sealed || quiet)) miss.push_back(j);
                }
                const bool allFull = rows >= stripRows || sealed || quiet;
                if (miss.empty()) { if (allFull) c.stripVer[k] = sv; continue; }
                // ★ a late joiner (or a viewer far behind): the whole strip at once — the shared encoding, one message
                if (sealed || miss.size() >= 3) {
                    uint32_t prow = 0;
                    auto p = stripPng(k, sv, &prow);
                    if (p && !p->empty()) {
                        used += p->size() + 9;
                        Msg mm; mm.binary = true; mm.png = p; mm.row0 = row0; mm.rows = prow ? prow : rows;
                        out.push_back(std::move(mm));
                        for (size_t j = 0; j < subs.size(); ++j) sent[j] = subs[j];
                        if (allFull) c.stripVer[k] = sv;
                        continue;
                    }
                }
                for (size_t j : miss) {
                    uint32_t prow = 0;
                    auto p = subPng(k, j, subs[j], &prow);
                    if (!p || p->empty()) continue;
                    used += p->size() + 9;
                    Msg mm; mm.binary = true; mm.png = p; mm.row0 = row0 + (uint32_t)(j * kSubRows); mm.rows = prow;
                    out.push_back(std::move(mm));
                    sent[j] = subs[j];
                }
                bool all = allFull;
                for (size_t j = 0; j < subs.size() && all; ++j) if (subs[j] != sent[j]) all = false;
                if (all) c.stripVer[k] = sv;
            }
        } else {
            std::lock_guard<std::mutex> lk(m);
            if (text_.size() > c.textAt) {
                const size_t take = std::min(text_.size() - c.textAt, budget);
                out.push_back({ false, "{\"t\":\"text\",\"at\":" + std::to_string(c.textAt) + ",\"s\":\""
                                       + gallery::jsonEsc(text_.substr(c.textAt, take)) + "\"}", nullptr });
                c.textAt += take; used += take;
                if (c.textAt < text_.size()) more = true;
            }
        }
        {
            std::lock_guard<std::mutex> lk(m);
            if (statusVer_ != c.statusVer) {
                char b[64];
                if (std::isfinite(snr_)) std::snprintf(b, sizeof b, ",\"snr\":%.1f", snr_); else b[0] = 0;
                out.push_back({ false, "{\"t\":\"status\",\"phase\":\"" + gallery::jsonEsc(phase_) + "\",\"mode\":\"" + gallery::jsonEsc(mode_)
                                       + "\",\"lines\":" + std::to_string(image ? maxRow_ : (uint32_t)text_.size()) + b
                                       + (cleanup_.empty() ? std::string() : ",\"cleanup\":" + cleanup_) + "}", nullptr });
                c.statusVer = statusVer_;
            }
            if (!more && state_ != State::Open) {
                if (state_ == State::Done)
                    out.push_back({ false, "{\"t\":\"done\",\"name\":\"" + gallery::jsonEsc(saved_) + "\",\"title\":\"" + gallery::jsonEsc(savedTitle_) + "\"}", nullptr });
                else out.push_back({ false, "{\"t\":\"ended\"}", nullptr });
                c.finished = true;
            }
        }
        if (!more) c.seen = v;
        return out;
    }
    /** ★★ Strip k's PNG at version `want` — encoded ONCE whoever asks (one encoder at a time per item; the decoder thread
     *  never takes `enc_`). `rowsOut`: the rows that encoding holds. Null when there is nothing (yet). */
    std::shared_ptr<const std::string> stripPng(size_t k, uint64_t want, uint32_t* rowsOut = nullptr) {
        std::lock_guard<std::mutex> el(enc_);
        std::vector<uint8_t> raw; uint32_t rows = 0; uint64_t v = 0;
        {
            std::lock_guard<std::mutex> lk(m);
            if (k >= strips_.size()) return nullptr;
            const Strip& s = strips_[k];
            if (s.png && s.pngVer >= want) { if (rowsOut) *rowsOut = s.rows; return s.png; }
            if (s.raw.empty()) { if (rowsOut) *rowsOut = s.rows; return s.png; }   // ★ sealed meanwhile: what it has
            raw = s.raw; rows = s.rows; v = s.ver;
        }
        auto p = std::make_shared<const std::string>(png::encode((int)w, (int)rows, (int)ch, raw.data()));
        ++encodes_;
        std::lock_guard<std::mutex> lk(m);
        if (k >= strips_.size()) return p;   // ★ ended meanwhile
        Strip& s = strips_[k];
        if (!s.png || s.pngVer < v) { s.png = p; s.pngVer = v; }
        if (rowsOut) *rowsOut = rows;
        return p;
    }
    /** ★★ 4-row group j of strip k at version `want` — encoded ONCE whoever asks (as stripPng). Null when its rows are gone
     *  (a sealed WEFAX strip: the caller sends the whole strip instead). */
    std::shared_ptr<const std::string> subPng(size_t k, size_t j, uint64_t want, uint32_t* rowsOut = nullptr) {
        std::lock_guard<std::mutex> el(enc_);
        std::vector<uint8_t> raw; uint32_t rows = 0; uint64_t v = 0;
        {
            std::lock_guard<std::mutex> lk(m);
            if (k >= strips_.size() || j >= strips_[k].subs.size()) return nullptr;
            const Strip& s = strips_[k];
            const Sub& u = s.subs[j];
            const uint32_t r0 = (uint32_t)(j * kSubRows);
            rows = s.rows > r0 ? std::min<uint32_t>(kSubRows, s.rows - r0) : 0;
            if (u.png && u.pngVer >= want) { if (rowsOut) *rowsOut = rows; return u.png; }
            const size_t rowB = (size_t)w * ch;
            if (!rows || s.raw.size() < (size_t)(r0 + rows) * rowB) return nullptr;
            raw.assign(s.raw.begin() + (size_t)r0 * rowB, s.raw.begin() + (size_t)(r0 + rows) * rowB);
            v = u.ver;
        }
        auto p = std::make_shared<const std::string>(png::encode((int)w, (int)rows, (int)ch, raw.data()));
        ++encodes_;
        std::lock_guard<std::mutex> lk(m);
        if (k < strips_.size() && j < strips_[k].subs.size()) {
            Sub& u = strips_[k].subs[j];
            if (!strips_[k].sealed && (!u.png || u.pngVer < v)) { u.png = p; u.pngVer = v; }
        }
        if (rowsOut) *rowsOut = rows;
        return p;
    }
    /** PNG encodings made for viewers (the tests: shared, not one per viewer). */
    size_t encodes() const { return encodes_.load(); }

private:
    void bump_() { ver_.fetch_add(1, std::memory_order_relaxed); }
    void dropRaw_() {   // ★ a finished item keeps only what a viewer still needs (its encodings, or nothing)
        for (auto& s : strips_) if (s.png && s.pngVer == s.ver) { s.raw.clear(); s.raw.shrink_to_fit(); }
    }
    mutable std::mutex m;
    std::mutex enc_;
    std::atomic<uint64_t> ver_{1};
    std::atomic<size_t> encodes_{0};
    std::string title_, text_, phase_, mode_, cleanup_, saved_, savedTitle_;
    std::vector<Strip> strips_;
    size_t sealedTo_ = 0, late_ = 0;
    uint32_t lines_ = 0, maxRow_ = 0;
    double snr_ = NAN, snrAvg_ = NAN, snrLin_ = 0; uint64_t snrN_ = 0; int64_t snrAt_ = 0;
    uint64_t statusVer_ = 1;
    State state_ = State::Open;
    bool listed_ = false, over_ = false;
    int64_t lastMs_ = 0, endMs_ = 0;
};
using ItemPtr = std::shared_ptr<Item>;

/** THIS process's live items. */
class Registry {
public:
    /** A new item (null = too many already). */
    ItemPtr open(const std::string& kind, const gallery::Meta& meta, bool image) {
        const int64_t now = nowMs();
        auto it = std::make_shared<Item>();
        it->kind = kind; it->origin = meta.origin == "background" ? "background" : "live"; it->profile = meta.profile;
        it->freqHz = meta.freqHz; it->startedMs = now; it->image = image;
        std::lock_guard<std::mutex> lk(m_);
        prune_(now);
        if (items_.size() >= kMaxItems) return nullptr;
        it->id = newId_();
        while (items_.count(it->id)) it->id = newId_();
        items_[it->id] = it;
        return it;
    }
    ItemPtr find(const std::string& id) {
        std::lock_guard<std::mutex> lk(m_);
        auto f = items_.find(id);
        return f == items_.end() ? nullptr : f->second;
    }
    /** Shown in LIVE NOW: open, listed, something new in the last kListedIdleMs. */
    static bool shown(const Item& it, int64_t now) { return it.state() == State::Open && it.listed() && !it.over() && now - it.lastMs() < kListedIdleMs; }
    /** The rows, as JSON objects joined by commas (no brackets) — `via` is this process's path prefix ("/r/<id>" behind a
     *  front door, "" on a one-process server). */
    std::string rowsJson(const std::string& via, int64_t now, size_t* count = nullptr) {
        std::vector<ItemPtr> v;
        { std::lock_guard<std::mutex> lk(m_); prune_(now); for (auto& kv : items_) v.push_back(kv.second); }
        std::sort(v.begin(), v.end(), [](const ItemPtr& a, const ItemPtr& b) { return a->startedMs > b->startedMs; });
        std::string o; size_t n = 0;
        for (auto& it : v) if (shown(*it, now)) { if (n++) o += ","; o += it->rowJson(via, now); }
        if (count) *count = n;
        return o;
    }
    size_t shownCount(int64_t now) {
        std::lock_guard<std::mutex> lk(m_);
        prune_(now);
        size_t n = 0;
        for (auto& kv : items_) if (shown(*kv.second, now)) ++n;
        return n;
    }
    size_t size() { std::lock_guard<std::mutex> lk(m_); return items_.size(); }
    void prune(int64_t now) { std::lock_guard<std::mutex> lk(m_); prune_(now); }
    void reset() { std::lock_guard<std::mutex> lk(m_); items_.clear(); }
private:
    void prune_(int64_t now) {
        for (auto it = items_.begin(); it != items_.end();) {
            const Item& i = *it->second;
            const State s = i.state();
            const bool gone = (s != State::Open && now - i.endMs() > kDoneKeepMs) || (s == State::Open && now - i.lastMs() > kStaleMs && now - i.startedMs > kStaleMs);
            if (gone) it = items_.erase(it); else ++it;
        }
    }
    std::string newId_() {
        static const char* hx = "0123456789abcdef";
        std::string s(12, '0');
        for (auto& ch : s) ch = hx[rng_() & 15];
        return s;
    }
    std::mutex m_;
    std::map<std::string, ItemPtr> items_;
    std::mt19937_64 rng_{ std::random_device{}() };
};
inline Registry& registry() { static Registry r; return r; }

/** ★ "Is LIVE NOW on here at all?" — the process's switch (the owner's gallery rules decide whether a tap is made; this is
 *  the capability: false only in a test that wants the tee gone). */
inline std::atomic<bool>& enabled() { static std::atomic<bool> on{true}; return on; }

/** True for the kinds that build up over time and are worth watching. */
inline bool liveKind(const std::string& k) { return k == "wefax" || k == "sstv" || k == "navtex"; }

// ── The tee ──────────────────────────────────────────────────────────────────────────────────────────────────────────
/** ★★ Forwards EVERYTHING to the gallery's own tap (unchanged — what is saved is exactly as before) and keeps the live copy.
 *  The calls the gallery's tap makes on this thread are listened to (gallery::addedNames), so a picture or a message the
 *  tap saves is matched to the live item it was. */
class LiveTap : public DecoderTap {
public:
    LiveTap(DecoderTapPtr inner, gallery::Meta meta, Registry& reg = registry())
        : inner_(std::move(inner)), meta_(std::move(meta)), reg_(reg) {
        sstv_ = meta_.kind == "sstv"; navtex_ = meta_.kind == "navtex"; listener_ = meta_.origin != "background";
    }
    ~LiveTap() override { finish(true); }

    void text(const std::string& t) override {
        std::lock_guard<std::mutex> lk(m_);
        std::vector<std::string> added;
        fwd_(added, [&] { if (inner_) inner_->text(t); });
        if (navtex_) navText_(t, added);
        else claim_(added);
    }
    void frame(const uint8_t* d, size_t n) override {
        std::lock_guard<std::mutex> lk(m_);
        std::vector<std::string> added;
        fwd_(added, [&] { if (inner_) inner_->frame(d, n); });
        if (n < 1) { claim_(added); return; }
        if (navtex_) navFrame_(d, n, added);
        else if (sstv_) sstvFrame_(d, n, added);
        else wefaxFrame_(d, n, added);
    }
    void tick() override {
        std::lock_guard<std::mutex> lk(m_);
        std::vector<std::string> added;
        fwd_(added, [&] { if (inner_) inner_->tick(); });
        if (navtex_) navTick_(added); else claim_(added);
    }
    void finish(bool interrupted) override {
        std::lock_guard<std::mutex> lk(m_);
        if (finished_) return;
        finished_ = true;
        std::vector<std::string> added;
        fwd_(added, [&] { if (inner_) inner_->finish(interrupted); });
        if (navtex_) {
            if (cur_) { awaiting_.push_back({ cur_, nowMs() }); cur_.reset(); }
            for (const auto& nm : added) { if (awaiting_.empty()) break; awaiting_.front().it->done(nm, std::string()); awaiting_.pop_front(); }
            for (auto& a : awaiting_) a.it->ended();
            awaiting_.clear();
        } else close_(added);
    }
    void capture(const capq::Tick& t) override {
        if (inner_) inner_->capture(t);
        if (!t.haveSnr || !(t.sig > 0) || !(t.noise > 0)) return;
        std::lock_guard<std::mutex> lk(m_);
        if (cur_) cur_->noteSnr(10.0 * std::log10(t.sig / t.noise));
    }
    /** ★★ b101 the decoder's status texts (DecoderTap::status) — its clean-up strip, when it has one. */
    void status(const std::string& s) override {
        if (inner_) inner_->status(s);
        if (s.find("\"type\":\"decoder_note\"") == std::string::npos) return;
        const bool on = s.find("\"on\":false") == std::string::npos, active = s.find("\"active\":true") != std::string::npos;
        std::string note;
        { const size_t p = s.find("\"note\":\"");
          if (p != std::string::npos) { const size_t e = s.find('"', p + 8); if (e != std::string::npos) note = s.substr(p + 8, e - p - 8); } }
        std::lock_guard<std::mutex> lk(m_);
        cleanOn_ = on; cleanActive_ = active; cleanNote_ = note; cleanHave_ = true;
        if (cur_) cur_->setCleanup(on, active, note);
    }
    // ── the rest, forwarded as they are ──
    void spot(const std::string& a, const std::string& b, const std::string& c, int d, double e) override { if (inner_) inner_->spot(a, b, c, d, e); }
    void cwSpot(const std::string& a, double b, float c, float d, const std::string& e) override { if (inner_) inner_->cwSpot(a, b, c, d, e); }
    void station(const vibestation::Heard& h) override { if (inner_) inner_->station(h); }
    void dscCall(const dsc::Call& c, const std::string& l, const std::string& j, bool r) override { if (inner_) inner_->dscCall(c, l, j, r); }
    void picture(const std::string& n, const std::string& p, int w, int h, bool part) override { if (inner_) inner_->picture(n, p, w, h, part); }
    void outline(const std::string& j, const std::string& w) override { if (inner_) inner_->outline(j, w); }
    void passHealth(const std::string& j, const std::string& s, bool f) override { if (inner_) inner_->passHealth(j, s, f); }
    void satTlm(const vibefc::Decoded& d, const vibefc::TlmCtx& c) override { if (inner_) inner_->satTlm(d, c); }
    size_t savedCount() const override { return inner_ ? inner_->savedCount() : 0; }
    void pictureTimes(const std::vector<double>& u, int r) override { if (inner_) inner_->pictureTimes(u, r); }

    /** The gallery's own tap (tests). */
    DecoderTapPtr inner() const { return inner_; }
    /** The item being received now (tests). */
    ItemPtr current() { std::lock_guard<std::mutex> lk(m_); return cur_; }

private:
    struct Waiting { ItemPtr it; int64_t since = 0; };
    template <class F> void fwd_(std::vector<std::string>& added, F&& f) {
        std::vector<std::string>*& slot = gallery::addedNames();
        std::vector<std::string>* prev = slot;
        slot = &added;
        std::shared_ptr<gallery::LateNames>*& lslot = gallery::lateNames();   // ★★★ b102 …and saves handed off this thread
        std::shared_ptr<gallery::LateNames>* lprev = lslot;
        lslot = &late_;
        postedBefore_ = late_->postedNow();
        f();
        postedAfter_ = late_->postedNow();
        lslot = lprev;
        slot = prev;
    }
    /** A name the gallery's tap saved outside any boundary we saw: it was the current picture. */
    void claim_(const std::vector<std::string>& added) { if (!added.empty() && cur_) close_(added); }
    void close_(const std::vector<std::string>& added) {
        if (!cur_) return;
        if (!added.empty()) cur_->done(added.back(), cur_->title());
        else if (postedAfter_ > postedBefore_) {
            // ★★★ b102 LATE NAMES: the tap handed this picture's save to the finisher during this call — not "not kept"
            //     until that save says so (vibe_gallery.h). The view keeps the picture, saying it is being saved.
            ItemPtr it = cur_;
            it->setPhase("saving");
            const std::string title = it->title();
            late_->await(postedAfter_, [it, title](const std::string& nm) { if (nm.empty()) it->ended(); else it->done(nm, title); });
            postedBefore_ = postedAfter_;   // ★ one save, one item
        } else cur_->ended();
        cur_.reset();
    }
    std::string freqWords_() const { return gallery::freqText(meta_.freqHz); }
    ItemPtr openImage_(uint32_t srcW, uint32_t chans, uint32_t hint) {
        ItemPtr it = reg_.open(meta_.kind, meta_, true);
        if (!it) return nullptr;
        it->srcW = srcW; it->ch = chans; it->hintH = hint;
        it->w = (!sstv_ && srcW > kWideMax) ? (srcW + 1) / 2 : srcW;
        it->stripRows = sstv_ ? kStripSstv : kStripWefax;
        it->keepRaw = sstv_;
        it->setTitle(sstv_ ? "SSTV \xc2\xb7 " + freqWords_()
                           : meta_.station.empty() ? "WEFAX \xc2\xb7 " + freqWords_() : "WEFAX \xc2\xb7 " + meta_.station);
        if (cleanHave_) it->setCleanup(cleanOn_, cleanActive_, cleanNote_);
        return it;
    }
    void put_(uint32_t row, const uint8_t* px, uint32_t w) {
        if (!cur_) return;
        for (size_t k : cur_->putRow(row, px, w)) cur_->seal(k);   // ★ WEFAX: the strip left behind, compressed (decoder thread, ~2 ms / 16 s)
        lines_++;
        if (!cur_->listed() && (marked_ || lines_ >= kChartLines)) cur_->setListed();
    }

    // ── WEFAX: 0x02 start · 0x01 line(u32 ln, u32 w, px) · 0x03 stop · 0x04 phase ──
    void wefaxFrame_(const uint8_t* d, size_t n, const std::vector<std::string>& added) {
        auto u32 = [&](size_t o) { return (uint32_t)d[o] << 24 | (uint32_t)d[o + 1] << 16 | (uint32_t)d[o + 2] << 8 | d[o + 3]; };
        const uint8_t op = d[0];
        if (op == 0x02 && n == 1) {
            close_(added);
            // ★ a background chart begins only on the decoder's word; a listener's start tone is a real one too
            marked_ = true; pending_ = true; lines_ = 0;
            return;
        }
        if (op == 0x03 && n == 1) { close_(added); pending_ = false; if (cur_) cur_->setPhase("stop tone"); return; }
        if (op == 0x04 && n == 2) {
            // ★★★ b101 5: a background chart paused on a fade, waiting for it to return (decoders/radiofax.cpp)
            static const char* words[] = { "standing by", "start tone", "phasing", "receiving chart", "stop tone", "faded \xe2\x80\x94 waiting" };
            if (d[1] == 1 || d[1] == 2) { marked_ = true; if (cur_) cur_->setListed(); }
            lastPhase_ = d[1] < 6 ? words[d[1]] : "receiving";
            if (cur_) cur_->setPhase(lastPhase_);
            claim_(added);
            return;
        }
        if (op == 0x01 && n >= 9) {
            const uint32_t ln = u32(1), w = u32(5);
            if (w == 0 || w > 4096 || n < 9 + (size_t)w) { claim_(added); return; }
            if (!added.empty()) close_(added);   // ★ the gallery's tap split a long chart (kMaxLines) — the rest is a new one
            if (cur_ && w != cur_->srcW) { close_({}); }
            if (!cur_) {
                cur_ = openImage_(w, 1, 0);
                if (!cur_) return;
                if (!pending_ && !listener_) marked_ = false;
                if (!pending_ && listener_) marked_ = lastPhase_ == "start tone" || lastPhase_ == "phasing";
                pending_ = false; lines_ = 0;
                if (!lastPhase_.empty()) cur_->setPhase(lastPhase_);
                if (marked_) cur_->setListed();
            }
            put_(ln >= kMaxLines ? ln % kMaxLines : ln, d + 9, w);
            return;
        }
        claim_(added);
    }
    // ── SSTV: 0x07 start(u32 w, u32 h) · 0x01 line(u32 y, u32 w, rgb) · 0x02 mode · 0x03 status · 0x05 complete ──
    void sstvFrame_(const uint8_t* d, size_t n, const std::vector<std::string>& added) {
        auto u32 = [&](size_t o) { return (uint32_t)d[o] << 24 | (uint32_t)d[o + 1] << 16 | (uint32_t)d[o + 2] << 8 | d[o + 3]; };
        const uint8_t op = d[0];
        if (op == 0x07 && n >= 9) {
            close_(added);
            const uint32_t w = u32(1), h = u32(5);
            if (w == 0 || w > 2048 || h == 0 || h > 2000) return;
            cur_ = openImage_(w, 3, h);
            if (cur_) { marked_ = true; cur_->setListed(); if (!mode_.empty()) cur_->setMode(mode_); cur_->setPhase("receiving"); }
            return;
        }
        if (op == 0x02 && n >= 3) {
            const size_t l = ((size_t)d[1] << 8) | d[2];
            if (n >= 3 + l) { mode_ = gallery::printable(std::string((const char*)d + 3, l), 40); if (cur_) { cur_->setMode(mode_); cur_->setTitle("SSTV \xc2\xb7 " + mode_ + " \xc2\xb7 " + freqWords_()); } }
            claim_(added); return;
        }
        if (op == 0x03 && n >= 4) {
            const size_t l = ((size_t)d[2] << 8) | d[3];
            if (n >= 4 + l && cur_) cur_->setPhase(gallery::printable(std::string((const char*)d + 4, l), 60));
            claim_(added); return;
        }
        if (op == 0x05) { close_(added); return; }
        if (op == 0x01 && n >= 9) {
            if (!added.empty()) close_(added);
            const uint32_t y = u32(1), w = u32(5);
            if (!cur_ || w != cur_->srcW || y >= std::max<uint32_t>(cur_->hintH, 1) || n < 9 + (size_t)w * 3) return;
            put_(y, d + 9, w);
            return;
        }
        claim_(added);
    }
    // ── NAVTEX: the text between ZCZC and NNNN; 0x03 lock state; 0x08 an SNR slice ──
    void navText_(const std::string& t, const std::vector<std::string>& added) {
        const int64_t now = nowMs();
        // ★ names the gallery's tap saved on this call (its held messages, written ~2 s after their NNNN): oldest first
        for (const auto& nm : added) if (!awaiting_.empty()) { awaiting_.front().it->done(nm, std::string()); awaiting_.pop_front(); }
        // ★ ZCZC / NNNN may straddle two chunks: the last 3 characters seen are carried over (already given to an item, or
        //   to none) — a match may start in them, but only characters from `off` on are new.
        const std::string scan = tail_ + t;
        const size_t off = tail_.size();
        size_t pos = off;
        auto from3 = [](size_t p) { return p >= 3 ? p - 3 : 0; };
        while (pos < scan.size()) {
            bool fresh = false;
            if (!cur_) {
                const size_t z = scan.find("ZCZC", from3(pos));
                if (z == std::string::npos) break;
                cur_ = reg_.open("navtex", meta_, false);
                if (!cur_) break;
                cur_->setTitle("NAVTEX \xc2\xb7 " + freqWords_());
                cur_->setPhase(locked_ ? "receiving" : "receiving (no lock)");
                if (cleanHave_) cur_->setCleanup(cleanOn_, cleanActive_, cleanNote_);
                cur_->setListed();
                header_.clear(); named_ = false;
                pos = z; fresh = true;
            }
            const size_t at = fresh ? pos + 4 : from3(pos);
            const size_t nn = scan.find("NNNN", at), z2 = scan.find("ZCZC", at);
            size_t end = scan.size();
            bool over = false, complete = false;
            if (z2 != std::string::npos && (nn == std::string::npos || z2 < nn)) { end = std::max(z2, pos); over = true; }   // ★ a new start with no NNNN: its end was lost
            else if (nn != std::string::npos) { end = nn + 4; over = true; complete = true; }
            if (end > pos) { const std::string add = scan.substr(pos, end - pos); cur_->addText(add); if (!named_) nameFrom_(add); }
            lastText_ = now;
            if (!over) break;
            if (complete) cur_->setPhase("message complete");
            cur_->setOver();
            awaiting_.push_back({ cur_, now }); cur_.reset();
            pos = end;
        }
        tail_ = scan.size() > 3 ? scan.substr(scan.size() - 3) : scan;
    }
    /** "ZCZC EA12" → the station, named by the rule every client uses (vibe_navtex_stations.h). */
    void nameFrom_(const std::string& s) {
        if (!cur_ || named_) return;
        header_ = (header_ + s).substr(0, 24);
        const size_t z = header_.find("ZCZC");
        if (z == std::string::npos) return;
        size_t i = z + 4;
        while (i < header_.size() && header_[i] == ' ') ++i;
        if (i + 4 > header_.size()) { if (header_.size() >= 24) named_ = true; return; }
        const std::string id = header_.substr(i, 4);
        named_ = true;
        if (id[0] < 'A' || id[0] > 'Z') return;
        const navtex::Resolution r = navtex::resolveAll(id[0], meta_.freqHz, meta_.lat, meta_.lon, std::string(), (double)gallery::nowUtc(), id);
        if (r.stations.size() == 1 || !r.textName.empty()) cur_->setTitle("NAVTEX \xc2\xb7 " + navtex::labelOf(id[0], r));
        else cur_->setTitle("NAVTEX \xc2\xb7 Station " + std::string(1, id[0]) + " \xc2\xb7 " + freqWords_());
    }
    void navFrame_(const uint8_t* d, size_t n, const std::vector<std::string>& added) {
        for (const auto& nm : added) if (!awaiting_.empty()) { awaiting_.front().it->done(nm, std::string()); awaiting_.pop_front(); }
        if (d[0] == 0x03 && n >= 2) { locked_ = d[1] >= 3; if (cur_) cur_->setPhase(locked_ ? "receiving" : "receiving (no lock)"); }
        else if (d[0] == 0x08 && n >= 5 && cur_) {
            auto i16 = [&](size_t o) { return (int16_t)(uint16_t)(d[o] << 8 | d[o + 1]); };
            cur_->noteSnr(i16(1) / 10.0 - i16(3) / 10.0);
        }
    }
    void navTick_(const std::vector<std::string>& added) {
        const int64_t now = nowMs();
        for (const auto& nm : added) if (!awaiting_.empty()) { awaiting_.front().it->done(nm, std::string()); awaiting_.pop_front(); }
        if (cur_ && now - lastText_ > kNavIdleMs) { cur_->setOver(); awaiting_.push_back({ cur_, now }); cur_.reset(); }
        while (!awaiting_.empty() && now - awaiting_.front().since > kNavSaveWaitMs) { awaiting_.front().it->ended(); awaiting_.pop_front(); }
    }

    DecoderTapPtr inner_;
    gallery::Meta meta_;
    Registry& reg_;
    std::mutex m_;
    ItemPtr cur_;
    bool sstv_ = false, navtex_ = false, listener_ = false, finished_ = false;
    bool marked_ = false, pending_ = false;
    uint32_t lines_ = 0;
    std::string lastPhase_, mode_;
    bool cleanHave_ = false, cleanOn_ = false, cleanActive_ = false; std::string cleanNote_;
    // NAVTEX
    std::deque<Waiting> awaiting_;
    std::shared_ptr<gallery::LateNames> late_ = std::make_shared<gallery::LateNames>();   // ★★★ b102 saves made off-thread
    uint64_t postedBefore_ = 0, postedAfter_ = 0;
    std::string tail_, header_;
    bool named_ = false, locked_ = false;
    int64_t lastText_ = 0;
};

/** ★★ THE HOOK (vibe_bgdecode.h makeGalleryTap): the gallery's tap for a live kind, wrapped; anything else as it was. */
inline DecoderTapPtr tee(DecoderTapPtr inner, const gallery::Meta& meta) {
    if (!inner || !liveKind(meta.kind) || !enabled().load(std::memory_order_relaxed)) return inner;
    return std::make_shared<LiveTap>(std::move(inner), meta);
}

// ── The owner's limit, machine-wide ──────────────────────────────────────────────────────────────────────────────────
/** Viewer i holds <dir>/gallery-live-<i>.lock (exclusive flock) while its socket is open — every process on the box sees
 *  every other's (the decoder slots' trick, vibe_decoder_host.h FileSlots). No directory: counted in this process. */
class Gate {
public:
    void setDir(const std::string& d) { std::lock_guard<std::mutex> lk(m_); if (held_.empty() && local_ == 0) dir_ = d; }
    /** The owner's figure: 0 = no limit (kHardMax still), clamped to 0 … 1000. */
    void setMax(int n) { max_.store(std::max(0, std::min(1000, n))); }
    int max() const { return max_.load(); }
    int effective() const { const int m = max(); return m <= 0 ? kHardMax : std::min(m, kHardMax); }
    /** A viewer opens: its token, or -1 = full. `owner`: the admin — never refused (counted while a slot is free; else
     *  let in uncounted). */
    int claim(bool owner = false) {
        const int lim = owner ? kHardMax : effective();
        std::lock_guard<std::mutex> lk(m_);
        if (dir_.empty()) {
            if (local_ >= lim) return owner ? kOwnerToken : -1;
            ++local_; return kLocalToken;
        }
        if (inUseLocked_() >= lim) return owner ? kOwnerToken : -1;
        for (int i = 0; i < kHardMax; ++i) {
            const std::string p = path_(i);
            const int fd = ::open(p.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
            if (fd < 0) { dir_.clear(); if (local_ >= lim) return owner ? kOwnerToken : -1; ++local_; return kLocalToken; }
            if (::flock(fd, LOCK_EX | LOCK_NB) == 0) { held_.push_back(fd); return fd; }
            ::close(fd);
        }
        return owner ? kOwnerToken : -1;
    }
    void release(int token) {
        if (token < 0 || token == kOwnerToken) return;
        std::lock_guard<std::mutex> lk(m_);
        if (token == kLocalToken) { if (local_ > 0) --local_; return; }
        auto it = std::find(held_.begin(), held_.end(), token);
        if (it == held_.end()) return;
        held_.erase(it);
        ::flock(token, LOCK_UN); ::close(token);
    }
    /** Watching now, across the box. */
    int inUse() const { std::lock_guard<std::mutex> lk(m_); return inUseLocked_(); }
    void reset() { std::lock_guard<std::mutex> lk(m_); for (int fd : held_) ::close(fd); held_.clear(); local_ = 0; }
    static constexpr int kOwnerToken = (1 << 30) + 1;
private:
    int inUseLocked_() const {
        if (dir_.empty()) return local_;
        int n = 0;
        for (int i = 0; i < kHardMax; ++i) {
            const int fd = ::open(path_(i).c_str(), O_RDWR | O_CLOEXEC);
            if (fd < 0) break;   // ★ claims take the lowest free index, so the files run 0 … k without a gap
            if (::flock(fd, LOCK_EX | LOCK_NB) == 0) ::flock(fd, LOCK_UN); else ++n;
            ::close(fd);
        }
        return n + local_;
    }
    std::string path_(int i) const { return dir_ + "/gallery-live-" + std::to_string(i) + ".lock"; }
    static constexpr int kLocalToken = 1 << 30;
    mutable std::mutex m_;
    std::string dir_;
    std::atomic<int> max_{kDefaultMax};
    std::vector<int> held_;
    int local_ = 0;
};
inline Gate& gate() { static Gate g; return g; }

/** The binary strip message: [0x01][u32 row0][u32 rows][PNG]. */
inline std::string stripFrame(const Item::Msg& mm) {
    std::string o;
    o.reserve(9 + (mm.png ? mm.png->size() : 0));
    o += (char)0x01;
    for (uint32_t v : { mm.row0, mm.rows }) { o += (char)(v >> 24); o += (char)(v >> 16); o += (char)(v >> 8); o += (char)v; }
    if (mm.png) o += *mm.png;
    return o;
}

}  // namespace galive
}  // namespace vibe
