// VibeSDR — the meter core's AUTO SQUELCH hook (auto_squelch_hook.h).
#include "auto_squelch_hook.h"

#include <atomic>
#include <cmath>
#include <cstring>
#include <string_view>

namespace vibespec {

namespace {
std::mutex gQMx;
std::vector<SqlSendEvent> gQ;
std::atomic<vibe_sql_send_notify_fn> gNotify{nullptr};

SqlChannel chanOf(const MeterChan& c) {
    return SqlChannel{c.frequency, std::string_view(c.mode, strnlen(c.mode, sizeof c.mode)), c.lo, c.hi};
}
}  // namespace

const char* backendName(uint8_t bk) {
    switch (bk) {
        case kBkVibe: return "vibe";
        case kBkKiwi: return "kiwi";
        case kBkOwrx: return "owrx";
        case kBkIcom: return "icom";
        case kBkUber: return "ubersdr";
        default: return "vibe";
    }
}

void sqlSendPush(const SqlSendEvent& e) {
    bool wasEmpty;
    { std::lock_guard<std::mutex> lk(gQMx); wasEmpty = gQ.empty(); gQ.push_back(e); }
    if (wasEmpty) if (const vibe_sql_send_notify_fn f = gNotify.load(std::memory_order_acquire)) f();
}

void sqlSendsDrain(std::vector<SqlSendEvent>& out) {
    out.clear();
    std::lock_guard<std::mutex> lk(gQMx);
    out.swap(gQ);
}

// SDRScreen L10970–11059: the tracker on A's channel; the core has chosen the slot and its excess geometry (L10981–10992).
double AutoSqlHookImpl::stepA(const AutoSqlIn& in) {
    const AutoSquelchOut o = a_.stepResolved(in.chan, chanOf(in.chanSlot), in.bins, in.bins ? (size_t)in.n : 0,
                                             in.excessCenterHz, in.excessBwHz, in.sqlSnr, in.margin, in.nowMs);
    if (!o.ran) return NAN;
    if (o.send != SqlSend::None) {   // L11058 sqlApplyRef.current?.(meterBk, gateOpen ? null : decide)
        SqlSendEvent e;
        e.vfo = 'A'; e.backend = in.backend; e.open = o.send == SqlSend::Open; e.db = e.open ? 0 : o.sendDb;
        sqlSendPush(e);
    }
    return o.decide;
}

// SDRScreen L11119–11125: sqlBTrack.tick(chB, bKey, bEx, margin, now, S_BAR_TOP_DB − vg); sent when it differs from B's.
void AutoSqlHookImpl::stepB(const AutoSqlIn& in) {
    const double bEx = channelExcessDb(in.bins, in.bins ? (size_t)in.n : 0, in.excessCenterHz, in.excessBwHz,
                                       in.chanSlot.frequency, in.chanSlot.lo, in.chanSlot.hi);
    double want = 0;
    if (!b_.tick(in.chan, chanOf(in.chanSlot), bEx, in.margin, in.nowMs, in.topRaw, NAN, want)) return;
    if (!(want == in.vsSquelchB)) {   // want !== abNow.squelchB (NaN = undefined: always differs)
        SqlSendEvent e;
        e.vfo = 'B'; e.backend = kBkVibe; e.open = false; e.db = want;
        sqlSendPush(e);
    }
}

AutoSqlHookImpl& autoSqlHook() { static AutoSqlHookImpl h; return h; }

void installAutoSqlHook() {
    MeterHub& h = meterHub();
    std::lock_guard<std::mutex> lk(h.mx);
    h.core.setAutoSqlHook(&autoSqlHook());
}

void autoSqlReset(char vfo) {
    MeterHub& h = meterHub();
    std::lock_guard<std::mutex> lk(h.mx);
    if (vfo == 'B') autoSqlHook().resetB(); else autoSqlHook().resetA();
}

}  // namespace vibespec

extern "C" void vibe_autosql_set_notifier(vibe_sql_send_notify_fn fn) { vibespec::gNotify.store(fn, std::memory_order_release); }
