// Sampling profiler (Windows; no-op elsewhere). See profiler.cpp.
#pragma once

namespace sh::profiler
{
    void Start(double seconds);     // 0 = until Toggle()
    void Toggle();                  // F10
    void StartFromEnv();            // SH_PROFILE=<seconds>[,<delay>]
}
