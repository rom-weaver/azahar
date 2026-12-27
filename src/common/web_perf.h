// Copyright 2026 Citra Emulator Project / Azahar Emulator Project
// Licensed under GPLv2 or any later version
// Refer to the misc/licenses/gplv2.txt file included.

#pragma once

#if defined(__EMSCRIPTEN__)

#include <emscripten/emscripten.h>
#include "common/common_types.h"

namespace Common::WebPerf {

/// Totals since the page loaded, for the speed line that the EmulatorJS build prints. Only the
/// emulation thread uses them.
struct Totals {
    double gpu_ms{};
    double audio_ms{};
    double shader_ms{}; // Shaders built while drawing also count in gpu_ms
    u64 shaders{};
    u64 draws{};
    u64 cpu_vertices{}; // Vertices of draws that ran on the CPU
    u64 decoded_blocks{};
};
inline Totals totals;

/// Adds the time that a scope takes to a total. Reading the clock is slow in a browser, so this
/// MUST only be used for work that happens a few times per frame.
class Scope {
public:
    explicit Scope(double& total_) : total{total_}, start{emscripten_get_now()} {}
    ~Scope() {
        total += emscripten_get_now() - start;
    }

    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;

private:
    double& total;
    double start;
};

} // namespace Common::WebPerf

#define WEB_PERF_SCOPE(field)                                                                      \
    const Common::WebPerf::Scope web_perf_scope {                                                  \
        Common::WebPerf::totals.field                                                              \
    }
#define WEB_PERF_ADD(field, amount) (Common::WebPerf::totals.field += (amount))

#else

#define WEB_PERF_SCOPE(field) static_cast<void>(0)
#define WEB_PERF_ADD(field, amount) static_cast<void>(0)

#endif
