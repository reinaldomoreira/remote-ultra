#pragma once
#include <cstdlib>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>
#include <QDebug>
// TEMPORARY: CS_OFF names the hooks to skip, one letter each
template<char C> inline bool csOff() { static const bool off = [] { const char* v = std::getenv("CS_OFF"); return v && std::strchr(v, C); }(); return off; }
inline std::vector<std::pair<int64_t, int64_t>> csEnqueued; // pts, enqueue time; decoder thread, read after it ended
inline void csNote(const char* what) { qInfo("CSNOTE %lld %s", (long long)std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(), what); }
