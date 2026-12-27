#pragma once
#include <cstdlib>
// Prototype switches (bit mask in WISH_EDP): A/B from one binary.
inline int edp() { static const int v = [] { const char* e = std::getenv("WISH_EDP"); return e ? std::atoi(e) : 0; }(); return v; }
#include <chrono>
#include <cstdio>
// EDT=1: print how long a panel refresh took (ms).
struct ed_timer {
  const char* name; const size_t* n; std::chrono::steady_clock::time_point t = std::chrono::steady_clock::now();
  ~ed_timer() { static const bool on = std::getenv("EDT"); if (on) std::fprintf(stderr, "EDT %s %.3f %zu\n", name,
    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count(), n ? *n : size_t{0}); }
};
