// vibe_rs41_service.h — V12 RS41 radiosondes: the SONDES whole-radio mode's bands, the service thread, the sonde table
// and the JSON the clients draw (docs/v12/RS41.md). The receiver is vibe_rs41_rx.h.
//
// ★★★ OFF THE DSP THREAD, AND IT DROPS RATHER THAN WAITS (Network > Audio > Spectrum > Decoders): feed() copies and
//     returns; more than half a second queued loses the OLDEST block and counts it.
// ★★★ ONE ROW PER SONDE, by serial — never by frequency (two sondes can share a channel in turn; one sonde keeps its
//     serial whatever the channel). A row exists only once a frame proved it (Reed–Solomon + the status block's CRC +
//     a plausible serial). Bounded: 64 rows, 400 track points each.
// ★★★ NEVER A GUESSED PTU: the temperature appears only once all 51 calibration subframes are in; until then the row
//     says how many ("calibration 17 of 51"). ★ b101 humidity (+ dew point) and, on an RS41-SGP, pressure the same way
//     (vibe_rs41.h humidity / pressureHpa — UNVERIFIED ON AIR, RS41.md).
#pragma once
#include "vibe_rs41_rx.h"
#include "vibe_rs41_calstore.h"   // ★★★ b101 the calibration fragments survive a restart
#include "vibe_map_ceiling.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <cstdio>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "vibe_thread.h"

namespace vibers41 {

// ── The bands ───────────────────────────────────────────────────────────────────────────────────────────────────────
/** 400–406 MHz is wider than an RTL's capture, so three 2 MHz bands (the tune keys step them, ISM's pattern) and — on a
 *  radio already running ≥ 6.7 MS/s — the whole allocation at once. Each centre is 5 kHz off the 10 kHz raster sondes
 *  use, so the DC remnant sits between channels. A capture narrower than a band covers its middle (`Receiver::lo/hi`
 *  say what). */
struct Band {
    const char* id;
    const char* name;
    double centreHz, loHz, hiHz;
    double minRateHz;            ///< the capture this band needs to be offered
};
inline const std::vector<Band>& bands() {
    static const std::vector<Band> v = {
        { "lo",  "400\xe2\x80\x93" "402 MHz", 401.005e6, 400.0e6, 402.0e6, 0.9e6 },
        { "mid", "402\xe2\x80\x93" "404 MHz", 403.005e6, 402.0e6, 404.0e6, 0.9e6 },
        { "hi",  "404\xe2\x80\x93" "406 MHz", 405.005e6, 404.0e6, 406.0e6, 0.9e6 },
        { "all", "400\xe2\x80\x93" "406 MHz", 403.005e6, 400.0e6, 406.0e6, 6.7e6 },
    };
    return v;
}
inline const Band* bandById(const std::string& id) { for (const auto& b : bands()) if (id == b.id) return &b; return nullptr; }

inline std::string jsonEsc(const std::string& s) {
    std::string o;
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += char(c); }
        else if (c < 0x20 || c == 0x7F) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); o += b; }
        else o += char(c);
    }
    return o;
}

// ── The sonde table ─────────────────────────────────────────────────────────────────────────────────────────────────
struct TrackPt { float lat, lon, alt; double t; };
struct SondeRow {
    std::string serial;
    const char* kind = "RS41";      ///< ★ V12 the row's key is (kind, serial): a DFM and an M10 never share a row
    std::string model;
    int calN = -1, calOf = -1;      ///< non-RS41: the type's own calibration progress (calOf 0 = no temperature)
    double hz = 0, first = 0, last = 0;
    int frames = 0, frameNo = -1, rsFixed = 0;
    double lat = NAN, lon = NAN, alt = NAN, vE = NAN, vN = NAN, vU = NAN, posAt = -1, maxAlt = NAN;
    int sats = 0;
    double snr = 0, battery = NAN, gpsUnix = 0;
    bool encrypted = false;
    Calibration cal;
    double temp = NAN, tempAt = -1;
    double rh = NAN, pres = NAN, dew = NAN;   ///< ★ b101 %RH, hPa (RS41-SGP only), °C — all from the last PTU block
    int pcbT = -999;                ///< ★ b101 the PCB reference area's temperature, °C (the sonde's inside)
    int flags = -1;                 ///< ★ b101 the status bit field (Frame::statusFlags): bit 0 flight mode, bit 1 descending
    uint32_t ptuc[12] = {0};        ///< ★ b101 the last PTU block's raw counts (the report's "ptuc": settles the PTU on air)
    bool ptucOk = false;
    std::vector<TrackPt> track;
};

/** ★ b101 Whether a row's PTU may be shown: not an RS41 still on the ground (no fix ever, START PHASE) — json() says why. */
inline bool ptuShown(const SondeRow& r) {
    if (std::strcmp(r.kind, "RS41")) return true;
    return r.posAt >= 0 || (r.flags >= 0 && (r.flags & 1));
}
class Tracker {
public:
    static constexpr size_t kMaxTrack = 400;
    /** ★★ beta98-2 (Stuart 11-29) sondes at once: the box's RAM share at ≈ 16 KB a sonde (a full kMaxTrack track), never
     *  fewer than the old 64 — 128 at 256 MB, 512 at 1 GB, at most 1 024. */
    static size_t maxRows() { return vibe::mapceil::rows(16384, 64, 1024); }
    void add(const Frame& f, double now) {
        std::lock_guard<std::mutex> lk(m_);
        ++frames_;
        SondeRow* r = nullptr;
        for (auto& x : rows_) if (x.serial == f.serial && !std::strcmp(x.kind, f.kind)) { r = &x; break; }
        if (!r) {
            if (rows_.size() >= maxRows()) {
                auto old = std::min_element(rows_.begin(), rows_.end(), [](const SondeRow& a, const SondeRow& b) { return a.last < b.last; });
                rows_.erase(old);
            }
            rows_.emplace_back();
            r = &rows_.back();
            r->serial = f.serial; r->kind = f.kind; r->first = now;
            // ★★★ b101 an RS41 heard before (this run, or before a restart / an update): its calibration carries on
            if (store_ && !std::strcmp(f.kind, "RS41")) store_->seed(f.serial, r->cal);
        }
        r->last = now; ++r->frames; r->frameNo = f.frameNo; r->hz = f.hz; r->snr = f.snrDb; r->rsFixed = f.rsFixed;
        if (std::isfinite(f.batteryV)) r->battery = f.batteryV;
        r->encrypted = r->encrypted || f.encrypted;
        if (!f.model.empty()) r->model = f.model;
        if (f.calIndex >= 0) {
            r->cal.add(f.calIndex, f.cal);
            // ★★★ b101 kept by serial (a proven frame only — the receiver hands nothing else over); written at most once a minute
            if (store_ && !std::strcmp(f.kind, "RS41")) store_->note(f.serial, f.calIndex, f.cal, now);
        }
        if (f.statusFlags >= 0) r->flags = f.statusFlags;
        if (f.pcbTempC > -100 && f.pcbTempC < 100) r->pcbT = f.pcbTempC;
        if (!std::strcmp(f.kind, "RS41")) { const std::string tn = r->cal.typeName(); if (!tn.empty()) r->model = tn; }   // ★ b101 the sonde's own type
        if (f.ptuOk && !std::strcmp(f.kind, "RS41")) { std::memcpy(r->ptuc, f.meas, sizeof r->ptuc); r->ptucOk = true; }
        if (f.timeOk) r->gpsUnix = gpsToUnix(f.gpsWeek, f.towMs);
        if (f.unixTime > 0) r->gpsUnix = f.unixTime;
        if (std::strcmp(f.kind, "RS41")) {
            // ★ another type: its decoder judged the calibration; the temperature only beside a complete one
            r->calN = f.calN; r->calOf = f.calOf;
            if (std::isfinite(f.tempC) && f.calOf > 0 && f.calN >= f.calOf) { r->temp = f.tempC; r->tempAt = now; }
        } else if (f.ptuOk) {
            const double t = temperature(r->cal, f.meas);
            if (std::isfinite(t)) { r->temp = t; r->tempAt = now; }
            // ★ b101 humidity, pressure, dew point — each only from THIS frame's counts (a stale one is never kept beside a
            //   fresh temperature): the sensor's pressure on an RS41-SGP, else the standard atmosphere at the GPS height
            r->pres = pressureHpa(r->cal, f.meas, f.pSensorC);
            const double h = f.posOk ? f.alt : r->alt;
            const double pForRh = std::isfinite(r->pres) ? r->pres : isaPressureHpa(h);
            r->rh = std::isfinite(t) ? humidity(r->cal, f.meas, t, humiditySensorTemperature(r->cal, f.meas), pForRh) : NAN;
            r->dew = std::isfinite(r->rh) ? dewPointC(t, r->rh) : NAN;
        }
        if (f.posOk) {
            r->lat = f.lat; r->lon = f.lon; r->alt = f.alt; r->vE = f.vE; r->vN = f.vN; r->vU = f.vU; r->sats = f.sats; r->posAt = now;
            if (!std::isfinite(r->maxAlt) || f.alt > r->maxAlt) r->maxAlt = f.alt;
            // ★ a track point every 10 s, or on a 30 m move / 50 m climb; halved (every other point) when full
            bool put = r->track.empty();
            if (!put) {
                const TrackPt& p = r->track.back();
                const double dn = (f.lat - p.lat) * 111320.0, de = (f.lon - p.lon) * 111320.0 * std::cos(f.lat * M_PI / 180);
                put = now - p.t >= 10 || std::hypot(dn, de) > 30 || std::fabs(f.alt - p.alt) > 50;
            }
            if (put) {
                if (r->track.size() >= kMaxTrack) {
                    std::vector<TrackPt> h;
                    for (size_t i = 0; i < r->track.size(); i += 2) h.push_back(r->track[i]);
                    r->track.swap(h);
                }
                r->track.push_back({ float(f.lat), float(f.lon), float(f.alt), now });
            }
        }
    }
    void clear() { std::lock_guard<std::mutex> lk(m_); rows_.clear(); frames_ = 0; }
    /** ★★★ b101 where RS41 calibration fragments are kept across restarts (vibe_rs41_calstore.h); null = this table only
     *  (tests, the benchmark — never the server's file). */
    void setCalStore(CalStore* s) { std::lock_guard<std::mutex> lk(m_); store_ = s; }
    CalStore* calStore() { std::lock_guard<std::mutex> lk(m_); return store_; }
    uint64_t frames() { std::lock_guard<std::mutex> lk(m_); return frames_; }
    size_t size() { std::lock_guard<std::mutex> lk(m_); return rows_.size(); }
    /** ★★ V12 beta94 THE COMMUNITY MAP (vibe_community.h): the sondes with a position, heard within `maxAge` s, newest first,
     *  as compact rows — [serial, type, lat, lon, alt m, climb m/s, last heard (UTC s), max alt m, temp °C|null, [[lat,lon]…]] — the
     *  track thinned to ≤ `maxPts` points (first and last kept), 4 decimals. Comma-joined ELEMENTS, no brackets. */
    /** ★★★ beta96 maps2 the gallery's day card (vibe_posgal.h): each sonde with a position heard within `maxAge` s — its
     *  serial, type, last position, altitude, the highest it reached and its frequency. At most `maxRows`, newest first. */
    struct HeardSonde { std::string serial, type; double lat = NAN, lon = NAN, alt = NAN, maxAlt = NAN, hz = 0, first = 0, last = 0, snr = NAN; };   // ★ beta96 snr
    std::vector<HeardSonde> heardSondes(double now, double maxAge, size_t maxRows) {
        std::lock_guard<std::mutex> lk(m_);
        std::vector<HeardSonde> out;
        for (const auto& r : rows_) {
            if (now - r.last > maxAge || !std::isfinite(r.lat) || !std::isfinite(r.lon) || r.serial.empty()) continue;
            HeardSonde h;
            h.serial = r.serial; h.type = r.model.empty() ? std::string(r.kind) : r.model;
            h.lat = r.lat; h.lon = r.lon; h.alt = r.alt; h.maxAlt = r.maxAlt; h.hz = r.hz; h.first = r.first; h.last = r.last; h.snr = r.snr;
            out.push_back(std::move(h));
        }
        std::sort(out.begin(), out.end(), [](const HeardSonde& a, const HeardSonde& b) { return a.last > b.last; });
        if (out.size() > maxRows) out.resize(maxRows);
        return out;
    }
    std::string communityRows(double now, double maxAge, size_t maxRows, size_t maxPts) {
        std::lock_guard<std::mutex> lk(m_);
        std::vector<const SondeRow*> v;
        for (const auto& r : rows_) if (now - r.last <= maxAge && std::isfinite(r.lat) && std::isfinite(r.lon)) v.push_back(&r);
        std::sort(v.begin(), v.end(), [](const SondeRow* a, const SondeRow* b) { return a->last > b->last; });
        std::string o;
        char b[320];
        auto f = [](double x, const char* fmt) { char t[32]; if (!std::isfinite(x)) return std::string("null"); std::snprintf(t, sizeof t, fmt, x); return std::string(t); };
        for (size_t i = 0; i < v.size() && i < maxRows; ++i) {
            const SondeRow* r = v[i];
            std::snprintf(b, sizeof b, "%s[\"%s\",\"%s\",%.4f,%.4f,%s,%s,%.0f,%s,%s,[", i ? "," : "", jsonEsc(r->serial).c_str(),
                          jsonEsc(r->model.empty() ? std::string(r->kind) : r->model).c_str(), r->lat, r->lon, f(r->alt, "%.0f").c_str(), f(r->vU, "%.1f").c_str(),
                          r->last, f(r->maxAlt, "%.0f").c_str(), f(ptuShown(*r) ? r->temp : NAN, "%.1f").c_str());
            o += b;
            const size_t n = r->track.size(), step = n > maxPts && maxPts > 1 ? (n + maxPts - 2) / (maxPts - 1) : 1;
            bool first = true;
            for (size_t k = 0; k < n; k += step) {
                const size_t j = (k + step >= n) ? n - 1 : k;
                std::snprintf(b, sizeof b, "%s[%.4f,%.4f]", first ? "" : ",", r->track[j].lat, r->track[j].lon); o += b; first = false;
                if (j == n - 1) break;
            }
            o += "]]";
        }
        return o;
    }
    /** `"frames":N,"sondes":[…]` (no braces) — heard within `maxAge` s, the newest first; each track ≤ `maxPts` points. */
    std::string json(double now, double maxAge = 3 * 3600, size_t maxPts = 120) {
        std::lock_guard<std::mutex> lk(m_);
        std::vector<const SondeRow*> v;
        for (const auto& r : rows_) if (now - r.last <= maxAge) v.push_back(&r);
        std::sort(v.begin(), v.end(), [](const SondeRow* a, const SondeRow* b) { return a->last > b->last; });
        char b[512];
        std::snprintf(b, sizeof b, "\"frames\":%llu,\"snrv\":2,\"sondes\":[", (unsigned long long)frames_);   // ★ beta96 snrv 2: "snr" = S/N in the scan box (before: the eye figure)
        std::string o = b;
        bool first = true;
        for (const SondeRow* r : v) {
            o += first ? "{" : ",{"; first = false;
            const bool rs = !std::strcmp(r->kind, "RS41");
            const int calN = rs ? r->cal.count() : std::max(0, r->calN), calOf = rs ? kCalSubframes : std::max(0, r->calOf);
            std::snprintf(b, sizeof b, "\"serial\":\"%s\",\"kind\":\"%s\",\"hz\":%.0f,\"age\":%.1f,\"n\":%d,\"frame\":%d,\"snr\":%.1f,\"cal\":%d,\"calOf\":%d",
                          jsonEsc(r->serial).c_str(), r->kind, r->hz, now - r->last, r->frames, r->frameNo, r->snr, calN, calOf);
            o += b;
            if (!r->model.empty()) { o += ",\"model\":\""; o += jsonEsc(r->model); o += "\""; }
            const double tx = r->cal.txHz();
            if (tx > 0) { std::snprintf(b, sizeof b, ",\"txHz\":%.0f", tx); o += b; }
            if (r->encrypted) o += ",\"enc\":true";
            if (std::isfinite(r->battery)) { std::snprintf(b, sizeof b, ",\"batt\":%.1f", r->battery); o += b; }
            if (r->gpsUnix > 0) { std::snprintf(b, sizeof b, ",\"gpsTime\":%.0f", r->gpsUnix); o += b; }
            if (r->posAt >= 0) {
                const double spd = std::hypot(r->vE, r->vN);
                double hd = std::atan2(r->vE, r->vN) * 180 / M_PI; if (hd < 0) hd += 360;
                std::snprintf(b, sizeof b, ",\"lat\":%.5f,\"lon\":%.5f,\"alt\":%.0f,\"climb\":%.1f,\"speed\":%.1f,\"heading\":%.0f,\"sats\":%d,\"posAge\":%.1f,\"maxAlt\":%.0f",
                              r->lat, r->lon, r->alt, r->vU, spd, hd, r->sats, now - r->posAt, r->maxAlt);
                o += b;
            }
            /* ★★ b101 THE PTU IS HELD ON THE GROUND (Stuart's Sony 12-02 00:26: two RS41s with no GPS fix, one for over an
             *  hour, read −70.6 °C on a +5 °C night). An RS41 that has never had a fix and says it is in its START PHASE
             *  (status bit 0 clear) is before launch, and what it measures then was not trustworthy on air: nothing is
             *  shown until it has a fix or says it is flying — "ptuHeld" tells the clients why. */
            const bool flying = r->flags >= 0 && (r->flags & 1);
            const bool held = !ptuShown(*r);
            if (rs && r->flags >= 0) o += flying ? ",\"flight\":true" : ",\"flight\":false";
            // ★ b101 the inside temperature (status 0x10) and the burst-kill timer / countdown (calibration 0x316 / 0x320)
            if (rs && r->pcbT > -100) { std::snprintf(b, sizeof b, ",\"intT\":%d", r->pcbT); o += b; }
            if (rs && r->cal.killTimerS() > 0) { std::snprintf(b, sizeof b, ",\"killTimer\":%d", r->cal.killTimerS()); o += b; }
            if (rs && r->cal.killCountdownS() >= 0) { std::snprintf(b, sizeof b, ",\"killIn\":%d", r->cal.killCountdownS()); o += b; }
            if (held && r->cal.complete()) o += ",\"ptuHeld\":true";
            if (!held && r->tempAt >= 0 && (rs ? r->cal.complete() : (calOf > 0 && calN >= calOf))) { std::snprintf(b, sizeof b, ",\"temp\":%.1f", r->temp); o += b; }
            // ★ b101 humidity / dew point / pressure (RS41 only, complete calibration only — the functions return NAN otherwise)
            if (!held && rs && std::isfinite(r->rh)) { std::snprintf(b, sizeof b, ",\"rh\":%.1f", r->rh); o += b; }
            if (!held && rs && std::isfinite(r->dew)) { std::snprintf(b, sizeof b, ",\"dew\":%.1f", r->dew); o += b; }
            if (!held && rs && std::isfinite(r->pres)) { std::snprintf(b, sizeof b, ",\"pres\":%.1f", r->pres); o += b; }
            // ★ b101 the raw counts (air T + refs, humidity + refs, humidity sensor T + refs, pressure + refs): what checks
            //   the PTU against a reference on air. ~80 bytes a sonde, only beside a whole calibration.
            if (rs && r->ptucOk && r->cal.complete()) {
                o += ",\"ptuc\":[";
                for (int k = 0; k < 12; ++k) { std::snprintf(b, sizeof b, "%s%u", k ? "," : "", r->ptuc[k]); o += b; }
                o += "]";
            }
            if (!r->track.empty()) {
                o += ",\"track\":[";
                const size_t n = r->track.size(), step = (n + maxPts - 1) / std::max<size_t>(1, maxPts);
                bool f2 = true;
                for (size_t i = 0; i < n; i += step) {
                    const size_t j = (i + step >= n) ? n - 1 : i;   // ★ the last point is always the newest
                    std::snprintf(b, sizeof b, "%s[%.5f,%.5f,%.0f]", f2 ? "" : ",", r->track[j].lat, r->track[j].lon, r->track[j].alt);
                    o += b; f2 = false;
                    if (j == n - 1) break;
                }
                o += "]";
            }
            o += "}";
        }
        o += "]";
        return o;
    }
private:
    std::mutex m_;
    std::vector<SondeRow> rows_;
    uint64_t frames_ = 0;
    CalStore* store_ = nullptr;
};

// ── The service ─────────────────────────────────────────────────────────────────────────────────────────────────────
class Service {
public:
    Service() = default;
    ~Service() { stop(); }
    void start(const Band& b, double hwHz, double rateHz, int maxChannels = 6) {
        stop();
        rate_ = rateHz;
        rx_.reset(new Receiver(rateHz, hwHz, b.loHz, b.hiHz, maxChannels));
        { std::lock_guard<std::mutex> lk(mtx_); queue_.clear(); queued_ = 0; dropped_ = 0; run_ = true; health_ = Health(); clipN_ = clipSeen_ = 0; winStart_ = 0; chans_.clear(); }
        lo_ = rx_->lo(); hi_ = rx_->hi();
        worker_ = std::thread([this] { vibeDecoderThread("vibe-rs41"); loop_(); });   // ★ decoder priority (vibe_thread.h)
    }
    void stop() {
        { std::lock_guard<std::mutex> lk(mtx_); run_ = false; }
        cv_.notify_all();
        if (worker_.joinable()) worker_.join();
        rx_.reset();
        // ★★★ b101 SONDES off, or the server stopping (an update): the calibration fragments not yet written go now
        if (CalStore* cs = tr_.calStore()) cs->flush(now_());
    }
    bool running() { std::lock_guard<std::mutex> lk(mtx_); return run_; }
    /** From the DSP thread: copy and return. Over half a second queued (at most 2 M samples), the OLDEST block goes. */
    void feed(const cf32* iq, size_t n) {
        {
            std::lock_guard<std::mutex> lk(mtx_);
            if (!run_) return;
            queue_.emplace_back(iq, iq + n);
            queued_ += n;
            const size_t cap = std::min<size_t>(size_t(rate_ * 0.5), 2u << 20);
            while (queued_ > cap && queue_.size() > 1) { queued_ -= queue_.front().size(); queue_.pop_front(); ++dropped_; }
        }
        cv_.notify_one();
    }
    uint64_t dropped() { std::lock_guard<std::mutex> lk(mtx_); return dropped_; }
    size_t queued() { std::lock_guard<std::mutex> lk(mtx_); return queued_ + (busy_ ? 1 : 0); }
    Tracker& tracker() { return tr_; }
    double coverLo() const { return lo_; }
    double coverHi() const { return hi_; }
    struct Health { double clipFrac = 0; uint64_t msgs = 0; bool valid = false; };
    Health health() { std::lock_guard<std::mutex> lk(mtx_); return health_; }
    /** The channels being demodulated now (the scan's candidates), for the list's "listening on" line. */
    std::vector<Receiver::ChanInfo> channels() { std::lock_guard<std::mutex> lk(mtx_); return chans_; }

    /** {"type":"sondes", band, bandName, hz, lo, hi, dropped, chans:[…], frames, sondes:[…]} */
    std::string report(const Band& b, double now) {
        char h[256];
        std::snprintf(h, sizeof h, "{\"type\":\"sondes\",\"band\":\"%s\",\"bandName\":\"%s\",\"hz\":%.0f,\"lo\":%.0f,\"hi\":%.0f,\"dropped\":%llu,\"chans\":[",
                      b.id, b.name, b.centreHz, lo_, hi_, (unsigned long long)dropped());
        std::string o = h;
        bool first = true;
        for (const auto& c : channels()) {
            std::snprintf(h, sizeof h, "%s{\"hz\":%.0f,\"db\":%.1f,\"n\":%d%s%s%s}", first ? "" : ",", c.hz, c.levelDb, c.frames,
                          c.kind ? ",\"kind\":\"" : "", c.kind ? c.kind : "", c.kind ? "\"" : "");
            o += h; first = false;
        }
        o += "],";
        o += tr_.json(now);
        o += "}";
        return o;
    }

private:
    static double now_() { return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count(); }
    void loop_() {
        std::unique_lock<std::mutex> lk(mtx_);
        while (run_) {
            cv_.wait_for(lk, std::chrono::milliseconds(250), [this] { return !run_ || !queue_.empty(); });
            while (run_ && !queue_.empty()) {
                std::vector<cf32> b = std::move(queue_.front());
                queue_.pop_front();
                queued_ -= b.size();
                busy_ = true;
                lk.unlock();
                size_t clip = 0, seen = 0;
                for (size_t i = 0; i < b.size(); i += 4, ++seen) if (std::fabs(b[i].real()) > 0.93f || std::fabs(b[i].imag()) > 0.93f) ++clip;
                const double t = now_();
                rx_->feed(b.data(), b.size(), [&](const Frame& f) { tr_.add(f, t); ++msgs_; });
                if (CalStore* cs = tr_.calStore()) cs->flushIfDue(t);   // ★★★ b101 at most a write a minute (+ a set completing)
                std::vector<Receiver::ChanInfo> ch = rx_->channels();
                lk.lock();
                chans_.swap(ch);
                busy_ = false;
                clipN_ += clip; clipSeen_ += seen;
                if (t - winStart_ >= 1.0) {
                    if (winStart_ > 0) { health_.clipFrac = clipSeen_ ? double(clipN_) / double(clipSeen_) : 0; health_.msgs = msgs_.load(); health_.valid = true; }
                    winStart_ = t; clipN_ = clipSeen_ = 0;
                }
            }
        }
    }
    Tracker tr_;
    std::unique_ptr<Receiver> rx_;
    double rate_ = 0, lo_ = 0, hi_ = 0;
    std::mutex mtx_;
    std::condition_variable cv_;
    std::deque<std::vector<cf32>> queue_;
    size_t queued_ = 0;
    uint64_t dropped_ = 0, clipN_ = 0, clipSeen_ = 0;
    double winStart_ = 0;
    Health health_;
    bool run_ = false, busy_ = false;
    std::atomic<uint64_t> msgs_{0};
    std::thread worker_;
    std::vector<Receiver::ChanInfo> chans_;
};

}  // namespace vibers41
