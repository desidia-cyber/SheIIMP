// coop_wire.h -- the pure, engine-free half of the wire codec, so it can be unit
// tested without the game (tests\test_coop_wire.cpp).  The wire is a hand-rolled
// JSON subset: one object per line, numbers written with %d/%.Nf.
#pragma once

#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <string>

namespace coop {
namespace wire {

// skip %s* ':' %s* ; returns the position of the value.
inline bool SkipToValue(const std::string& line, size_t pos, size_t* value) {
    while (pos < line.size() && (unsigned char)line[pos] <= ' ') ++pos;
    if (pos >= line.size() || line[pos] != ':') return false;
    ++pos;
    while (pos < line.size() && (unsigned char)line[pos] <= ' ') ++pos;
    if (value) *value = pos;
    return true;
}

// Position of the '"' that closes the string opened at `open`, or npos.
inline size_t StringEnd(const std::string& line, size_t open) {
    for (size_t j = open + 1; j < line.size(); ++j) {
        if (line[j] == '\\') { ++j; continue; }
        if (line[j] == '"') return j;
    }
    return std::string::npos;
}

// '"<key>"' used as a KEY -> position just past it.  The occurrence nearest the
// top level wins (a nested object or a string value that happens to hold the same
// text no longer shadows the real member).  If the string walk finds nothing --
// e.g. an unescaped quote upstream threw it off -- the old plain first-occurrence
// search is the fallback, so this never finds less than it used to.
inline bool FindKey(const std::string& line, const char* key, size_t* after) {
    if (!key) return false;
    const std::string pat = std::string("\"") + key + "\"";
    if (line.find(pat) == std::string::npos) return false;

    int depth = 0, bestDepth = 0;
    size_t best = std::string::npos;
    for (size_t i = 0; i < line.size(); ++i) {
        const char c = line[i];
        if (c == '{' || c == '[') { ++depth; continue; }
        if (c == '}' || c == ']') { --depth; continue; }
        if (c != '"') continue;
        if (line.compare(i, pat.size(), pat) == 0 && SkipToValue(line, i + pat.size(), nullptr)) {
            if (best == std::string::npos || depth < bestDepth) {
                best = i;
                bestDepth = depth;
                if (depth <= 1) break;
            }
        }
        const size_t end = StringEnd(line, i);
        if (end == std::string::npos) break;
        i = end;
    }
    if (best == std::string::npos) best = line.find(pat);
    if (after) *after = best + pat.size();
    return true;
}

// The "[...]" value of `key`, brackets included.  False when the value is not an
// array (it used to grab whatever array came next).
inline bool Section(const std::string& line, const char* key, std::string* out) {
    if (out) out->clear();
    size_t pos = 0, start = 0;
    if (!FindKey(line, key, &pos) || !SkipToValue(line, pos, &start)) return false;
    if (start >= line.size() || line[start] != '[') return false;
    int depth = 0;
    for (size_t j = start; j < line.size(); ++j) {
        const char c = line[j];
        if (c == '[') {
            ++depth;
        } else if (c == ']') {
            --depth;
            if (depth == 0) {
                if (out) *out = line.substr(start, j - start + 1);
                return true;
            }
        }
    }
    return false;
}

inline bool IsNumChar(char c) {
    return (c >= '0' && c <= '9') || c == '-' || c == '+' || c == '.' || c == 'e' || c == 'E';
}

inline bool KvNum(const std::string& line, const char* key, double* out) {
    size_t pos = 0, val = 0;
    if (!FindKey(line, key, &pos) || !SkipToValue(line, pos, &val)) return false;
    size_t end = val;
    while (end < line.size() && IsNumChar(line[end])) ++end;
    if (end == val) return false;                 // `"x":` with no number
    const std::string num = line.substr(val, end - val);
    char* stop = nullptr;
    const double v = std::strtod(num.c_str(), &stop);
    if (stop == num.c_str()) return false;        // tonumber() -> nil (e.g. a lone "-")
    if (!std::isfinite(v)) return false;          // "1e999"
    if (out) *out = v;
    return true;
}

inline bool KvStr(const std::string& line, const char* key, std::string* out) {
    if (out) out->clear();
    size_t pos = 0, val = 0;
    if (!FindKey(line, key, &pos) || !SkipToValue(line, pos, &val)) return false;
    if (val >= line.size() || line[val] != '"') return false;
    const size_t close = line.find('"', val + 1);
    if (close == std::string::npos) return false;
    if (out) *out = line.substr(val + 1, close - val - 1);
    return true;
}

// A sender whose float went bad prints "nan", "inf" or "-nan(ind)", and every
// reader's strtod would take it straight into an actor transform or a health bar.
// Each such NUMBER token (outside strings) becomes 0.  Returns how many.
inline int SanitizeNonFinite(std::string& line) {
    if (line.find("nan") == std::string::npos && line.find("inf") == std::string::npos) return 0;
    int replaced = 0;
    char prev = 0;   // last non-blank character outside strings
    for (size_t i = 0; i < line.size(); ++i) {
        const char c = line[i];
        if (c == '"') {
            const size_t end = StringEnd(line, i);
            if (end == std::string::npos) break;
            i = end;
            prev = '"';
            continue;
        }
        if ((unsigned char)c <= ' ') continue;
        if (prev == '[' || prev == ',' || prev == ':') {
            size_t j = i;
            if (line[j] == '-' || line[j] == '+') ++j;
            const bool bad = line.compare(j, 3, "nan") == 0 || line.compare(j, 3, "inf") == 0;
            if (bad) {
                size_t end = line.find_first_of(",]}", j);
                if (end == std::string::npos) end = line.size();
                line.replace(i, end - i, "0");
                ++replaced;
                prev = '0';
                continue;
            }
        }
        prev = c;
    }
    return replaced;
}

}  // namespace wire
}  // namespace coop
