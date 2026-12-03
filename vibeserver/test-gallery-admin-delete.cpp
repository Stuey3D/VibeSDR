// test-gallery-admin-delete.cpp — ★★★ b101 THE OWNER'S GALLERY CLEAN-UP, the store's half (vibe_gallery.h Store::remove and
// Store::matching; the HTTP half — admin only, the landing page — is scripts/test-server-gallery-delete.mjs).
//
// Mac Ha (Discord 12-03): "delete unwanted/bad Meteor images, without affecting whoever is listening or the background
// decoding". What this pins:
//   · ONE item removed: its file gone, ONE {"x":name} line appended, the list / counts / bytes follow — and ANOTHER Store on
//     the same folder (another radio's process, the front door) lists exactly the same at once.
//   · A NAME IS ONLY LOOKED UP: "../config.json", "index.jsonl", a dot file, a path, a file in the folder that is not in the
//     index — none is touched (the file next door still there).
//   · A BATCH: many names in one call → ONE append to the index for the lot (a Pi's SD card), not one per item.
//   · COMPANIONS: a METEOR picture's map outline ("geo") and pass record ("hl") go with the LAST picture that names them,
//     never while another of the pass's pictures still does.
//   · THE FILTERED VIEW ("DELETE ALL SHOWN") = listJson's view: kind, radio, since, quality bits, and `until` (an item saved
//     after the owner read the count is never swept up). Its count and bytes agree with the list's total.
//   · Compaction still happens after a big removal; writers that held an item open see "gone" and start again.
#include "vibe_gallery.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <sys/stat.h>

using namespace vibe;
static int fails = 0;
static void ok(bool c, const std::string& what) { std::printf("  [%s] %s\n", c ? "PASS" : "FAIL", what.c_str()); if (!c) fails++; }
static std::string tmpDir(const char* tag) {
    char t[256]; std::snprintf(t, sizeof t, "%s/galdel-%s-XXXXXX", std::getenv("TMPDIR") ? std::getenv("TMPDIR") : "/tmp", tag);
    return mkdtemp(t) ? std::string(t) : std::string("/tmp");
}
static void rmTree(const std::string& d) { std::string c = "rm -rf '" + d + "'"; if (std::system(c.c_str())) {} }
static long num(const std::string& j, const std::string& k) {
    const size_t p = j.find("\"" + k + "\":"); return p == std::string::npos ? -1L : std::atol(j.c_str() + p + k.size() + 3);
}
static bool exists(const std::string& p) { struct stat st{}; return ::stat(p.c_str(), &st) == 0; }
static uint64_t fileSize(const std::string& p) { struct stat st{}; return ::stat(p.c_str(), &st) == 0 ? (uint64_t)st.st_size : 0; }
static std::string slurp(const std::string& p) { std::ifstream f(p); std::stringstream b; b << f.rdbuf(); return b.str(); }
static size_t countOf(const std::string& s, const std::string& n) { size_t c = 0; for (size_t at = 0; (at = s.find(n, at)) != std::string::npos; at += n.size()) c++; return c; }
static gallery::Meta meta(const char* kind, int i, int64_t t0 = 1792700000) {
    gallery::Meta m; m.kind = kind; m.origin = "background"; m.freqHz = 137900000; m.mode = "lrpt"; m.decoder = kind;
    m.utc = t0 + i; m.title = std::string(kind) + " " + std::to_string(i); return m;
}

int main() {
    std::printf("test-gallery-admin-delete — the owner's clean-up: one, a batch, companions, the filtered view\n");

    // ── 1. one item ─────────────────────────────────────────────────────────────────────────────────────────────────
    {
        std::printf("── one item: file gone, one tombstone, every process's list follows ──\n");
        gallery::Store s; const std::string d = tmpDir("one"); s.setDir(d);
        gallery::Store other; other.setDir(d);   // ★ another radio's process (or the front door)
        std::vector<std::string> n;
        for (int i = 0; i < 5; i++) n.push_back(s.add(meta("lrpt", i), "png", std::string(1000, 'p')));
        ok(num(other.listJson("", 25, 0), "total") == 5, "the other process sees 5 to begin with");
        const uint64_t before = fileSize(d + "/index.jsonl");
        const auto r = s.remove({ n[2] });
        ok(r.removed == 1 && r.missing == 0 && r.refused == 0 && r.bytes == 1000 && r.names.size() == 1 && r.names[0] == n[2] && r.kinds[0] == "lrpt",
           "removed 1, 1,000 bytes, named, kind lrpt");
        ok(!exists(d + "/" + n[2]) && exists(d + "/" + n[1]) && exists(d + "/" + n[3]), "★ its file is gone; its neighbours stay");
        const std::string idx = slurp(d + "/index.jsonl");
        ok(countOf(idx, "{\"x\":\"" + n[2] + "\"}") == 1 && fileSize(d + "/index.jsonl") == before + n[2].size() + 9,
           "★ ONE {\"x\":…} line appended — eviction's own road");
        const std::string j = s.listJson("", 25, 0), jo = other.listJson("", 25, 0);
        ok(num(j, "total") == 4 && j.find(n[2]) == std::string::npos, "the list: 4, the item absent");
        ok(jo == j, "★ the OTHER process lists exactly the same, at once (it read the appended tail)");
        ok(s.remove({ n[2] }).missing == 1 && s.remove({ n[2] }).removed == 0, "removing it again: missing, nothing done");
        rmTree(d);
    }

    // ── 2. only ever looked up ──────────────────────────────────────────────────────────────────────────────────────
    {
        std::printf("── a name is only ever looked up: paths, dot files, the index, strays ──\n");
        const std::string root = tmpDir("trav"); const std::string d = root + "/gallery";
        gallery::Store s; s.setDir(d);
        const std::string keep = s.add(meta("lrpt", 1), "png", "PNG");
        { std::ofstream(root + "/config.json") << "{\"adminPass\":\"x\"}"; std::ofstream(d + "/stray.png") << "not indexed"; std::ofstream(d + "/.hidden") << "h"; }
        const auto r = s.remove({ "../config.json", "index.jsonl", ".lock", ".hidden", "/etc/passwd", "a/b.png", "..", "", "stray.png", "x\\y" });
        ok(r.removed == 0 && r.companions == 0 && r.names.empty(), "★ nothing removed");
        ok(r.refused == 9 && r.missing == 1, "9 refused by the safe alphabet, 1 (stray.png — safe, but not in the index) missing: "
           + std::to_string(r.refused) + " / " + std::to_string(r.missing));
        ok(exists(root + "/config.json") && exists(d + "/index.jsonl") && exists(d + "/stray.png") && exists(d + "/.hidden") && exists(d + "/" + keep),
           "★ config.json, the index, the stray file, the dot file and the item all still there");
        ok(slurp(d + "/index.jsonl").find("\"x\"") == std::string::npos, "no tombstone written");
        rmTree(root);
    }

    // ── 3. a batch: one index write ─────────────────────────────────────────────────────────────────────────────────
    {
        std::printf("── a batch of 500: one append to the index for the lot ──\n");
        gallery::Store s; const std::string d = tmpDir("batch"); s.setDir(d);
        std::vector<std::string> all;
        for (int i = 0; i < 600; i++) all.push_back(s.add(meta(i % 2 ? "wefax" : "lrpt", i), "png", std::string(100, 'w')));
        std::vector<std::string> some(all.begin(), all.begin() + 500);
        const unsigned long reads = s.fullReads();
        const auto r = s.remove(some);
        ok(r.removed == 500 && r.bytes == 50000, "500 removed, 50,000 bytes");
        ok(num(s.listJson("", 25, 0), "total") == 100 && s.itemCount() == 100, "100 left");
        // ★ the table followed the append without reading the whole index again (one write by us, the tail known)
        ok(s.fullReads() == reads || s.compactions() > 0, "★ no whole-index re-read for our own append (or it compacted)");
        size_t gone = 0; for (auto& n : some) if (!exists(d + "/" + n)) gone++;
        ok(gone == 500, "all 500 files gone");
        // ★ big removal → the dead lines pass the reserve → compacted (index ≈ live lines only)
        ok(s.compactions() > 0 && slurp(d + "/index.jsonl").find("\"x\"") == std::string::npos,
           "★ compacted after the big removal: the index holds only the 100 live lines (" + std::to_string(s.compactions()) + ")");
        gallery::Store fresh; fresh.setDir(d);
        ok(fresh.listJson("", 200, 0) == s.listJson("", 200, 0), "a fresh Store reads the same 100");
        rmTree(d);
    }

    // ── 4. companions ───────────────────────────────────────────────────────────────────────────────────────────────
    {
        std::printf("── a METEOR pass: its outline and pass record go with its LAST picture ──\n");
        gallery::Store s; const std::string d = tmpDir("comp"); s.setDir(d);
        gallery::Meta g = meta("lrptgeo", 0); const std::string geo = s.add(g, "json", "{\"outline\":1}");
        gallery::Meta h = meta("sathealth", 0); const std::string hl = s.add(h, "json", "{\"record\":1}");
        gallery::Meta a = meta("lrpt", 1); a.geo = geo; a.hl = hl; const std::string pa = s.add(a, "png", std::string(500, 'a'));
        gallery::Meta b = meta("lrpt", 2); b.geo = geo; b.hl = hl; const std::string pb = s.add(b, "png", std::string(500, 'b'));
        auto r = s.remove({ pa });
        ok(r.removed == 1 && r.companions == 0 && exists(d + "/" + geo) && exists(d + "/" + hl), "★ one of two pictures: the outline and record STAY (the other names them)");
        r = s.remove({ pb });
        ok(r.removed == 1 && r.companions == 2 && !exists(d + "/" + geo) && !exists(d + "/" + hl), "★ the last picture: outline and record go with it");
        ok(s.itemCount() == 0 && r.bytes == 500 + 13 + 12, "nothing left; bytes count the companions too (" + std::to_string((unsigned long long)r.bytes) + ")");
        rmTree(d);
    }

    // ── 5. the filtered view ────────────────────────────────────────────────────────────────────────────────────────
    {
        std::printf("── DELETE ALL SHOWN = the list's own view (kind, since, quality, until) ──\n");
        gallery::Store s; const std::string d = tmpDir("filter"); s.setDir(d);
        const int64_t now = gallery::nowUtc();
        for (int i = 0; i < 10; i++) s.add(meta("lrpt", i, now - 3 * 86400), "png", "old");        // 3 days ago
        for (int i = 0; i < 6; i++) s.add(meta("lrpt", i, now - 3600), "png", "new");              // an hour ago
        for (int i = 0; i < 4; i++) { gallery::Meta m = meta("lrpt", 10 + i, now - 3600); m.partial = true; s.add(m, "png", "part"); }
        for (int i = 0; i < 7; i++) s.add(meta("wefax", i, now - 3600), "png", "wefax");
        gallery::Meta geo = meta("lrptgeo", 0, now - 3600); s.add(geo, "json", "{}");             // a data item: hidden under ALL
        size_t total = 0; uint64_t bytes = 0;
        s.matching("lrpt", "", 0, 0, 0, now, 0, &total, &bytes);
        ok(total == 20 && (long)total == num(s.listJson("lrpt", 25, 0), "total") && bytes == 10 * 3 + 6 * 3 + 4 * 4, "METEOR: 20, as the list's total; bytes agree");
        s.matching("lrpt", "", 86400, 0, 0, now, 0, &total);
        ok(total == 10 && (long)total == num(s.listJson("lrpt", 25, 0, "", 86400), "total"), "METEOR, last 24 h: 10");
        s.matching("lrpt", "", 86400, 0, gallery::Store::kPartial, now, 0, &total);
        ok(total == 6 && (long)total == num(s.listJson("lrpt", 25, 0, "", 86400, 0, gallery::Store::kPartial), "total"), "…complete only: 6");
        s.matching("", "", 0, 0, 0, now, 0, &total);
        ok(total == 27 && (long)total == num(s.listJson("", 25, 0), "total"), "ALL: 27 — the outline (data) is not in ALL's view");
        s.matching("lrpt", "", 0, 0, 0, now - 2 * 86400, 0, &total);
        ok(total == 10, "★ until two days ago: only the 10 old ones (anything newer than the count is never swept)");
        // sweep the partial METEOR pictures of the last day, in chunks
        size_t removed = 0;
        for (;;) {
            const auto names = s.matching("lrpt", "", 86400, gallery::Store::kPartial, 0, now, 3);
            if (names.empty()) break;
            removed += s.remove(names).removed;
        }
        ok(removed == 4, "★ chunked sweep of the partial pictures: 4 removed");
        s.matching("lrpt", "", 0, 0, 0, now, 0, &total);
        ok(total == 16 && num(s.listJson("wefax", 25, 0), "total") == 7, "16 METEOR and all 7 WEFAX left");
        // an item saved after the count (until fixed before it) survives a sweep
        const int64_t until = now;
        s.add(meta("wefax", 99, now + 120), "png", "late");
        for (;;) { const auto names = s.matching("wefax", "", 0, 0, 0, until, 250); if (names.empty()) break; s.remove(names); }
        const std::string w = s.listJson("wefax", 25, 0);
        ok(num(w, "total") == 1 && w.find("\"wefax 99\"") != std::string::npos, "★ the WEFAX saved after the count is still there");
        rmTree(d);
    }

    // ── 6. a writer holding an item open ────────────────────────────────────────────────────────────────────────────
    {
        std::printf("── an open run removed: its writer is told it is gone, as when the folder is emptied ──\n");
        gallery::Store s; const std::string d = tmpDir("open"); s.setDir(d);
        const std::string run = s.create(meta("rtty", 0), "txt", "RYRYRY\n");
        ok(s.append(run, "more\n"), "the run appends");
        ok(s.remove({ run }).removed == 1, "removed while open");
        ok(!s.append(run, "after\n") && !exists(d + "/" + run), "★ append now says false (the writer starts a new one); no file brought back");
        rmTree(d);
    }

    std::printf(fails ? "\n%d FAILED\n" : "\nall passed\n", fails);
    return fails ? 1 : 0;
}
