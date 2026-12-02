// wf_bright_settings_test — the handheld settings file's one-time waterfall brightness migration (src/utils/wfBright.ts):
// the old untouched 0 → 5, 7 stays 7, absent → 5, a marked 0 stays 0, and it runs once (save writes the marker).
//   c++ -std=c++17 -Isrc test/wf_bright_settings_test.cpp -o /tmp/t && /tmp/t "$(mktemp -d)"
#include "../src/settings.h"
#include <cstdio>
#include <cstdlib>
int main(int, char** argv) {
  setenv("HOME", argv[1], 1);
  const char* cases[][2] = {{"{\"wfBrightness\":0}", "5"}, {"{\"wfBrightness\":7}", "7"}, {"{\"step\":100}", "5"},
                            {"{\"wfBrightness\":0,\"wfBrightV\":2}", "0"}};
  int fail = 0;
  for (auto& c : cases) {
    FILE* f = std::fopen(hh::Settings::path().c_str(), "w"); std::fputs(c[0], f); std::fclose(f);
    hh::Settings s; s.load();
    bool ok = s.wfBrightness == std::atof(c[1]);
    // runs once: save writes the marker, a user's later 0 stays 0
    s.save(); hh::Settings t; t.load(); ok = ok && t.wfBrightness == s.wfBrightness;
    t.wfBrightness = 0; t.save(); hh::Settings u; u.load(); ok = ok && u.wfBrightness == 0;
    std::printf("%s %s -> %g\n", ok ? "ok  " : "FAIL", c[0], s.wfBrightness); fail += !ok;
  }
  return fail;
}
