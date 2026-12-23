#pragma once
#include <cstdlib>
#include <cstring>
// TEMPORARY: CS_OFF names the hooks to skip, one letter each
template<char C> inline bool csOff() { static const bool off = [] { const char* v = std::getenv("CS_OFF"); return v && std::strchr(v, C); }(); return off; }
