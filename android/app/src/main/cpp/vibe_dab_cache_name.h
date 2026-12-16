#pragma once
/* ★★ 12-16 THE CAROUSEL CACHE'S FILE NAMES — an MOT object's name as a file on disk, and back.
 *
 *  Stuart, 12-16: "we should be caching the images of multiplexes like 7D". 7D (NNDAB, E1:C1F6) sends 21 of 21 files —
 *  its SI and 20 logos — but the cache held only `SI`: its logos are named `logos/c0a7_32x32.png`, and the old rule
 *  (letters, digits, . _ - only) refused the '/', so every logo was skipped on save without a word. 12B's flat
 *  `siC22100.png` passed, which is why the BBC's logos were cached and NNDAB's never were: after every retune or restart
 *  they had to come off the air again (the list fell back to slides, RadioDNS, or a name search).
 *
 *  On disk '/' is written '~' (never a legal character in an object name here), so the cache stays one flat folder —
 *  nothing is ever created outside it. Every '/'-separated part must be non-empty, start with no '.', and use only the
 *  old characters: no "..", no absolute path, no hidden file, no empty segment. */
#include <cctype>
#include <string>

namespace vibe { namespace dabcache {

/** An MOT object name the cache will hold (the name as the carousel gives it). */
inline bool safeObjName(const std::string& n) {
    if (n.empty() || n.size() > 120) return false;
    size_t seg = 0;   // length of the current segment
    for (size_t i = 0; i < n.size(); ++i) {
        const char c = n[i];
        if (c == '/') { if (seg == 0) return false; seg = 0; continue; }
        if (seg == 0 && c == '.') return false;
        if (!(isalnum((unsigned char)c) || c == '.' || c == '_' || c == '-')) return false;
        ++seg;
    }
    return seg > 0;   // no trailing '/'
}
/** The file the object is kept in ('/' → '~'). Only for names safeObjName accepts. */
inline std::string diskName(const std::string& n) { std::string s = n; for (char& c : s) if (c == '/') c = '~'; return s; }
/** The object a cache file holds ('~' → '/'); check the result with safeObjName. */
inline std::string objName(const std::string& file) { std::string s = file; for (char& c : s) if (c == '~') c = '/'; return s; }

}}  // namespace vibe::dabcache
