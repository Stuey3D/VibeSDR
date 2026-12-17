// VibeSDR — the meter core's AUTO SQUELCH hook: VFO A's AutoSquelch + VFO B's SqlAutoTrack (auto_squelch.h), fed by
// MeterCore (meter_core.cpp, where SDRScreen ran them: A L10970–11059, B L11119–11125), and the SENDS they make.
//
// ★★ THE SENDS STAY IN JS. The threshold goes to the server through the client the JS owns (A: sqlApplyRef(meterBk,
//   null | decide) — each backend's own sender and units; B: client.setSquelchVfo('B', want)), so the hook QUEUES them as
//   events, in order, and tells JS once per batch (the notifier — iOS VibeSpecSocket.mm emits "vibeSpecSocket"
//   {id: -1, type: 'sqlSend'}); JS drains with __vibeSqlSendsDrain() and applies each. Only a CHANGE is queued (the JS's
//   own rules: A on gate/threshold change, B when `want` differs from abNow.squelchB), so this is a trickle.
// ★ Threading: stepA / stepB run on the socket thread UNDER THE METER HUB's MUTEX — nothing here calls back into
//   meterHub(). The queue has its own mutex; the notifier is called with the hub mutex held, so it must only post
//   (dispatch / emit), never call into the meter. Resets come from JS (__vibeAutoSqlReset) and take the hub mutex.
#pragma once
#include <cstdint>
#include <mutex>
#include <vector>

#include "auto_squelch.h"
#include "meter_core.h"

extern "C" {
/** "Sends are waiting" — at most one call per batch (the queue went from empty to non-empty). Any thread; must not block. */
typedef void (*vibe_sql_send_notify_fn)(void);
void vibe_autosql_set_notifier(vibe_sql_send_notify_fn fn);
}

namespace vibespec {

struct SqlSendEvent {
    char vfo = 'A';          // 'A' | 'B'
    uint8_t backend = kBkVibe;   // A: the meter's backend (meterBk) — the sender to use; B: always the VibeServer's
    bool open = false;       // A: true = sqlApply(meterBk, null) — the hang holds the gate open
    double db = 0;           // A: decide (unrounded) when !open · B: `want` (VS_SQL_OFF = held open by the hang)
};
/** meterBk's name as SDRScreen spells it (sigMeterModel.ts MeterBackend). */
const char* backendName(uint8_t bk);

class AutoSqlHookImpl final : public AutoSqlHook {
public:
    double stepA(const AutoSqlIn& in) override;
    void stepB(const AutoSqlIn& in) override;
    double shownB() const override { return b_.shown; }
    /** setSquelchAuto(true) (SDRScreen L13144) / setSquelchAutoB(true) (L4744). Caller holds the hub mutex. */
    void resetA() { a_.reset(); }
    void resetB() { b_.reset(); }
    AutoSquelch& a() { return a_; }
    SqlAutoTrack& b() { return b_; }
private:
    AutoSquelch a_;
    SqlAutoTrack b_;
};

/** The process-wide hook (installed into meterHub().core by installAutoSqlHook). */
AutoSqlHookImpl& autoSqlHook();
/** Install the hook into the meter core (takes the hub mutex; idempotent). */
void installAutoSqlHook();
/** Reset 'A' or 'B' (takes the hub mutex). */
void autoSqlReset(char vfo);
/** Queue one send (and notify if the queue was empty). */
void sqlSendPush(const SqlSendEvent& e);
/** Take everything queued, oldest first. */
void sqlSendsDrain(std::vector<SqlSendEvent>& out);

}  // namespace vibespec
