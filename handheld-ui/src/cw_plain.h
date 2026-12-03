// cw_plain.h — THE PLAIN-ENGLISH READING of decoded CW (the CW box's EXPLAIN key), a line-for-line port of
// src/utils/cwVocab.ts plainEnglish / plainLine / plainWord / tokens, over the vocabulary GENERATED from that same file
// (cw_vocab.h — node handheld-ui/test/gen_cw_vocab.mjs). test/cw_plain_test.cpp holds it to plainEnglish's own output on
// ~2500 lines (run_cw_plain_test.sh). ★ Change the reading in cwVocab.ts, regenerate, re-run — never here alone.
//
// ★★ Stuart, 2026-10-29: "callsigns, names and numbers untouched, unknown/garbled text left as sent". Recognised codes
//    become their plain words; everything else is passed through exactly as decoded. On a line that reads as another
//    language, codes that are also ordinary words there stay as sent. A code repeated (CQ CQ CQ) is said once.
#pragma once
#include "cw_vocab.h"
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace cwplain {

inline const std::unordered_map<std::string, const CwVocabTerm*>& byCode() {
    static const auto m = [] {
        std::unordered_map<std::string, const CwVocabTerm*> r;
        for (const auto& t : kCwVocab) r.emplace(t.code, &t);   // ★ the generator already kept the first of each code
        return r;
    }();
    return m;
}
inline bool foreignWord(const std::string& w) {
    static const auto f = [] { std::unordered_set<std::string> s; for (auto* x : kCwForeignWords) s.insert(x); return s; }();
    static const auto e = [] { std::unordered_set<std::string> s; for (auto* x : kCwEnglishToo) s.insert(x); return s; }();
    return f.count(w) && !e.count(w);
}
inline bool readsAsOtherLanguage(const std::vector<std::string>& w) {
    int n = 0;
    for (auto& x : w) if (foreignWord(x)) n++;
    return n >= 2;
}
inline bool isProsignChar(const std::string& t) { return t == "=" || t == "+" || t == "("; }
/** JS /\s+/ — the whitespace a decoder line can hold. */
inline bool isSpace(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\v' || c == '\f'; }

/** Splits glued prosign characters off a word: "=OPIS" → "=", "OPIS"; "HW?+M0PKZ" → "HW?", "+", "M0PKZ".
 *  ★★ b101 a teleprinter (RTTY): words only — "(" "+" "=" are ITA2's own characters, never split off. */
inline std::vector<std::string> tokens(const std::string& line, bool teleprinter = false) {
    std::vector<std::string> out;
    std::string cur;
    auto endWord = [&] { if (!cur.empty()) { out.push_back(cur); cur.clear(); } };
    for (char ch : line) {
        if (isSpace(ch)) { endWord(); continue; }
        if (!teleprinter && (ch == '=' || ch == '+' || ch == '(')) { endWord(); out.push_back(std::string(1, ch)); }
        else cur += ch;
    }
    endWord();
    return out;
}

inline bool allDigits(const std::string& s) {
    if (s.empty()) return false;
    for (char c : s) if (c < '0' || c > '9') return false;
    return true;
}

/** JS looksLikeCallsign (cwVocab.ts): a prefix, a figure, a suffix — the longest '/' part; never a known code. */
inline bool looksLikeCallsign(const std::string& w) {
    std::vector<std::string> parts; std::string cur;
    for (char ch : w) { if (ch == '/') { parts.push_back(cur); cur.clear(); } else cur += (ch >= 'a' && ch <= 'z') ? (char)(ch - 32) : ch; }
    parts.push_back(cur);
    if (parts.size() > 3) return false;
    std::string best = parts[0];
    for (auto& p : parts) if (p.size() > best.size()) best = p;
    // /^(?:[A-Z]{1,2}|[A-Z][0-9]|[0-9][A-Z]{1,2})[0-9]{1,2}[A-Z]{1,4}$/ — tried at every prefix length
    auto up = [](char c) { return c >= 'A' && c <= 'Z'; };
    auto dg = [](char c) { return c >= '0' && c <= '9'; };
    auto rest = [&](size_t i) {   // [0-9]{1,2}[A-Z]{1,4}$
        size_t d = 0; while (i + d < best.size() && dg(best[i + d]) && d < 2) d++;
        for (size_t dd = 1; dd <= d; dd++) {
            size_t j = i + dd, l = 0;
            while (j + l < best.size() && up(best[j + l])) l++;
            if (l >= 1 && l <= 4 && j + l == best.size()) return true;
        }
        return false;
    };
    const size_t n = best.size();
    bool ok = false;
    if (n >= 1 && up(best[0]) && rest(1)) ok = true;
    if (!ok && n >= 2 && up(best[0]) && up(best[1]) && rest(2)) ok = true;
    if (!ok && n >= 2 && up(best[0]) && dg(best[1]) && rest(2)) ok = true;
    if (!ok && n >= 2 && dg(best[0]) && up(best[1]) && rest(2)) ok = true;
    if (!ok && n >= 3 && dg(best[0]) && up(best[1]) && up(best[2]) && rest(3)) ok = true;
    bool letter = false; for (char ch : best) if (up(ch)) letter = true;
    return ok && letter && !byCode().count(w);
}
inline bool textWord(const std::string& w) {
    static const auto s = [] { std::unordered_set<std::string> r; for (auto* x : kCwTextWords) r.insert(x); return r; }();
    return s.count(w) > 0;
}
/** ★★ b101 cwVocab.ts readsAsTeleprinterText: a teleprinter's (RTTY's) line is read only when it looks like text. */
inline bool readsAsTeleprinterText(const std::string& line) {
    std::vector<std::string> w; std::string cur;
    for (char ch : line) {
        if (isSpace(ch)) { if (!cur.empty()) { w.push_back(cur); cur.clear(); } }
        else cur += (ch >= 'a' && ch <= 'z') ? (char)(ch - 32) : ch;
    }
    if (!cur.empty()) w.push_back(cur);
    if (w.size() < 2) return false;
    int known = 0, strong = 0, junk = 0;
    for (const auto& x : w) {
        std::string b = x;
        while (!b.empty() && (b.back() == '?' || b.back() == '.' || b.back() == ',' || b.back() == '!' || b.back() == ':' || b.back() == ';')) b.pop_back();
        if (!b.empty() && (byCode().count(b) || looksLikeCallsign(b) || allDigits(b) || textWord(b))) { known++; if (b.size() >= 2) strong++; continue; }
        bool clean = !b.empty();
        for (char ch : b) if (!((ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '/')) clean = false;
        if (b.empty() || b.size() == 1 || b.size() > 12 || !clean) junk++;
    }
    return strong >= 2 && known * 2 >= (int)w.size() && junk * 4 <= (int)w.size();
}

inline std::string plainWord(const std::string& tok, const std::string* next, bool foreign, bool teleprinter = false) {
    const auto& m = byCode();
    if (teleprinter && isProsignChar(tok)) return tok;   // ★★ b101 ITA2's own "(" "+" "=" — never KN / AR / BT
    if (isProsignChar(tok)) {
        auto it = m.find(tok);
        if (it == m.end()) return tok;
        return std::string(it->second->plain) == "—" ? "—" : "(" + std::string(it->second->plain) + ")";
    }
    if (allDigits(tok) && tok != "73" && tok != "88" && tok != "72") return tok;   // ★ numbers untouched (599, 3560)
    const bool ask = tok.size() > 1 && tok.back() == '?';
    const std::string base = ask ? tok.substr(0, tok.size() - 1) : tok;
    auto it = m.find(base);
    if (it == m.end() || !*it->second->plain) return tok;
    const CwVocabTerm& t = *it->second;
    if (foreign && (t.ambiguous || t.kind == 'a' || t.kind == 't')) return tok;   // ★ only Q-codes, prosigns, 73 elsewhere
    if (base == "NR" && next && !next->empty() && (*next)[0] >= '0' && (*next)[0] <= '9') return "number";
    if (t.kind == 'p' && base[0] == '<') return "(" + std::string(t.plain) + ")";
    if (ask) return t.ask ? std::string(t.ask) : std::string(t.plain) + "?";
    return t.plain;
}

inline std::string plainLine(const std::string& line, bool teleprinter = false) {
    const std::vector<std::string> w = tokens(line, teleprinter);
    if (w.empty()) return line;
    const bool foreign = readsAsOtherLanguage(w);
    std::vector<std::string> out;
    std::string lastPlain;
    auto push = [&](const std::string& s, bool isPlain) {
        if (isPlain && s == lastPlain) return;   // ★ CQ CQ CQ → "calling anyone" once
        out.push_back(s);
        lastPlain = isPlain ? s : "";
    };
    for (size_t i = 0; i < w.size();) {
        bool matched = false;
        if (!foreign) {
            for (const auto& p : kCwPhrases) {
                const size_t n = (size_t)p.n;
                if (i + n > w.size()) continue;
                bool ok = true, q = false;
                for (size_t k = 0; k < n && ok; k++) {
                    const std::string& t = w[i + k];
                    if (t == p.words[k]) continue;
                    if (k == n - 1 && t == std::string(p.words[k]) + "?") { q = true; continue; }
                    ok = false;
                }
                if (ok) { push(std::string(p.plain) + (q ? "?" : ""), true); i += n; matched = true; break; }
            }
        }
        if (matched) continue;
        const std::string& tok = w[i];
        const std::string p = plainWord(tok, i + 1 < w.size() ? &w[i + 1] : nullptr, foreign, teleprinter);
        push(p, p != tok);   // ★ only a code said once — a callsign sent twice stays as sent
        i++;
    }
    std::string r;
    for (size_t k = 0; k < out.size(); k++) { if (k) r += ' '; r += out[k]; }
    return r;
}

}  // namespace cwplain

/** ★★ The plain-English reading of decoded CW, line by line (cwVocab.ts plainEnglish); teleprinter = RTTY's rules. */
inline std::string cwPlainEnglish(const std::string& text, bool teleprinter = false) {
    std::string r;
    size_t a = 0;
    for (;;) {
        const size_t b = text.find('\n', a);
        const std::string ln = text.substr(a, b == std::string::npos ? std::string::npos : b - a);
        // ★★ b101 RTTY (teleprinter): a line that does not read as text is left exactly as received
        r += teleprinter && !cwplain::readsAsTeleprinterText(ln) ? ln : cwplain::plainLine(ln, teleprinter);
        if (b == std::string::npos) break;
        r += '\n';
        a = b + 1;
    }
    return r;
}
/** ★★ b101 the two readings as plain function pointers (DecLog::Xform): CW / PSK, and RTTY's (a teleprinter's rules). */
inline std::string cwPlainEnglishCw(const std::string& text) { return cwPlainEnglish(text, false); }
inline std::string cwPlainEnglishRtty(const std::string& text) { return cwPlainEnglish(text, true); }
