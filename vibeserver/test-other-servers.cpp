// ★★★ "OTHER SERVERS I HOST" (vibe_other_servers.h; Stuart 12-20) — the list is cleaned once, the same way, for the config, the
// published field and the directory publisher; it round-trips through config.json; an older config has none.
// (The clients' copies of the rule and of the type list: scripts/test_other_servers.ts.)
#include "vibeserver_config.h"
#include "vibe_other_servers.h"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <unistd.h>

static int failures = 0, passes = 0;
static void ok(bool cond, const std::string& what) {
    std::printf("  %s %s\n", cond ? "\033[32mok\033[0m  " : "\033[31mFAIL\033[0m", what.c_str());
    if (cond) passes++; else failures++;
}

int main() {
    using namespace vibe::otherservers;
    const std::string good = R"([{"type":"ubersdr","url":"https://radio.example.org/","desc":"0-30MHz RX888"}])";
    ok(normalise(good) == good, "a good list is kept as it is");
    ok(normalise("").empty() && normalise("junk").empty() && normalise("{}").empty() && normalise("[]").empty(), "nothing, junk and an empty list are none");
    ok(field("").empty() && field(good) == ",\"otherServers\":" + good, "published as a list, or not at all");
    for (const char* bad : { "javascript:alert(1)", "JavaScript:x", "radio.example.org", "https://", "https:///x", "http://a b", "https://a'b", "https://a<b", "ftp://a", "" })
        ok(safeUrl(bad).empty(), std::string("refused: ") + bad);
    ok(safeUrl("  HTTP://radio.example.org:8073 ") == "HTTP://radio.example.org:8073", "trimmed; the scheme's case does not matter");
    ok(safeUrl("https://" + std::string(300, 'a')).empty(), "a link over 300 characters is refused");
    ok(parse(R"([{"type":"ubersdr","url":"nope"},{"type":"kiwi","url":"http://k.example:8073"}])").size() == 1, "a bad row is dropped and the rest stay");
    ok(parse(R"([{"type":"brandnew","url":"http://k.example"}])").at(0).type == "other", "an unknown type is \"other\", not lost");
    { std::string many = "["; for (int i = 0; i < 40; ++i) many += std::string(i ? "," : "") + R"({"type":"owrx","url":"http://a.example"})"; ok(parse(many + "]").size() == kMax, "at most 12"); }
    { std::string d; for (int i = 0; i < 100; ++i) d += "\xc3\xa9"; ok(cleanDesc(d).size() == 2 * kMaxDesc, "a description is cut at 80 characters, never inside one"); }
    const std::string tricky = normalise(R"([{"type":"kiwi","url":"http://k.example","desc":"a ] \"otherServers\":[ \\ b\nc"}])");
    ok(normalise(tricky) == tricky && !tricky.empty(), "quotes, backslashes and brackets in a description survive");
    ok(fieldFromIdent("{\"name\":\"x\"" + field(tricky) + ",\"radios\":[1]}") == field(tricky), "the directory publisher copies exactly that list");
    ok(fieldFromIdent("{\"name\":\"\\\"otherServers\\\":[\"}").empty() && fieldFromIdent("{\"otherServers\":[{").empty(), "…is not fooled by a name, or by a cut-off answer");

    char tmpl[] = "/tmp/vs-osXXXXXX";
    const char* dir = mkdtemp(tmpl); if (!dir) return 1;
    const std::string path = std::string(dir) + "/config.json";
    setenv("VIBESERVER_CONFIG", path.c_str(), 1);
    std::string err;
    { std::ofstream f(path); f << R"({"configured":true,"name":"old"})"; }
    { vsconfig::ServerConfig c; vsconfig::loadServer(path, c, err); ok(c.otherServers.empty(), "an older config has none");
      c.otherServers = tricky; ok(vsconfig::saveServer(path, c, err), "saved"); }
    { vsconfig::ServerConfig c; vsconfig::loadServer(path, c, err); ok(c.otherServers == tricky, "…and read back the same"); }
    unlink(path.c_str()); rmdir(dir);
    std::printf("\n%d passed, %d failed\n", passes, failures);
    return failures ? 1 : 0;
}
