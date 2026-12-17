// ★★★ 12-17 THE AIR STOPPED TAKING LISTENERS: a connection whose PEER went first (recv EOF, a failed send,
//     POLLHUP) set open_=false WITHOUT closing its descriptor, and close()/closeAfterFlush()/~Socket() all
//     returned early on !open_ — so the fd was never closed. 162 such fds hit the 256 limit; the radio then
//     could not adopt handed-over connections or reach the directory. Every case below must free the fd.
//  g++ -std=c++17 -O2 test_net_shim_close.cpp net_shim.cpp -o /tmp/t && /tmp/t
#include "net_shim.h"
#include <cstdio>
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>
static int fails = 0, passes = 0;
static bool fdOpen(int fd) { return ::fcntl(fd, F_GETFD) != -1; }
static void check(const char* what, bool ok) { std::printf("  %-58s %s\n", what, ok ? "ok" : "FAIL"); ok ? ++passes : ++fails; }
template <class F> static void caseRun(const char* what, F endIt) {
    int sv[2]; ::socketpair(AF_UNIX, SOCK_STREAM, 0, sv);
    const int fd = sv[0];
    { auto s = std::make_shared<net::Socket>(fd); endIt(*s, sv[1]); }
    check(what, !fdOpen(fd));
    if (fdOpen(sv[1])) ::close(sv[1]);
}
int main() {
    std::printf("net_shim close after the peer went first\n");
    caseRun("peer closes, recv sees EOF, destructor", [](net::Socket& s, int p) {
        ::close(p); uint8_t b[16]; s.recv(b, sizeof b, false, 100); });
    caseRun("peer closes, recv EOF, then close()", [](net::Socket& s, int p) {
        ::close(p); uint8_t b[16]; s.recv(b, sizeof b, false, 100); s.close(); });
    caseRun("peer closes, recv EOF, then closeAfterFlush()", [](net::Socket& s, int p) {
        ::close(p); uint8_t b[16]; s.recv(b, sizeof b, false, 100); s.closeAfterFlush(); });
    caseRun("peer closes, send fails, destructor", [](net::Socket& s, int p) {
        ::close(p); uint8_t b[65536] = {0}; for (int i = 0; i < 8; i++) s.send(b, sizeof b); });
    caseRun("ordinary close() while open", [](net::Socket& s, int) { s.close(); });
    caseRun("ordinary closeAfterFlush() while open", [](net::Socket& s, int) { s.closeAfterFlush(); });
    caseRun("nothing at all — destructor", [](net::Socket&, int) {});
    // releaseFd() hands the descriptor away: our copy goes, and a second close must not touch a reused number.
    { int sv[2]; ::socketpair(AF_UNIX, SOCK_STREAM, 0, sv);
      auto s = std::make_shared<net::Socket>(sv[0]); s->releaseFd();
      int again = ::dup(sv[1]);                        // likely reuses sv[0]'s number
      s->close(); s.reset();
      check("releaseFd() then close(): a reused fd number survives", fdOpen(again));
      ::close(again); ::close(sv[1]); }
    std::printf("  net_shim close: %d passed, %d failed\n", passes, fails);
    return fails ? 1 : 0;
}
