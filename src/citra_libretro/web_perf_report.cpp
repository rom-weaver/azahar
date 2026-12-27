// Copyright 2026 Citra Emulator Project / Azahar Emulator Project
// Licensed under GPLv2 or any later version
// Refer to the misc/licenses/gplv2.txt file included.

#include <algorithm>
#include <emscripten/emscripten.h>
#include "citra_libretro/web_perf_report.h"
#include "common/settings.h"
#include "common/web_perf.h"
#include "core/core.h"
#include "core/core_timing.h"

// clang-format off
EM_JS(void, web_perf_print, (double speed, double fps, double cpu, double gpu, double audio,
                             double slowest, double shaders, double shader_ms, double draws,
                             double cpu_vertices, double decoded_blocks, int scale), {
    let renderer = Module.webPerfRenderer;
    if (!renderer) {
        const info = typeof GLctx != 'undefined' && GLctx && GLctx.getExtension('WEBGL_debug_renderer_info');
        renderer = Module.webPerfRenderer = info ? GLctx.getParameter(info.UNMASKED_RENDERER_WEBGL) : 'unknown';
    }
    console.log(`[azahar-perf] speed ${Math.round(speed * 100)}% (${fps.toFixed(1)} fps), `
        + `busy ms/frame CPU ${cpu.toFixed(1)} GPU ${gpu.toFixed(1)} audio ${audio.toFixed(1)}, `
        + `slowest frame ${Math.round(slowest)} ms, ${shaders} shaders ${Math.round(shader_ms)} ms, `
        + `per frame ${Math.round(draws)} draws ${Math.round(cpu_vertices)} CPU vertices `
        + `${Math.round(decoded_blocks)} decoded blocks, heap ${HEAPU8.length / 1048576} MiB, `
        + `resolution ${scale}x, renderer ${renderer}, cores ${navigator.hardwareConcurrency}`);
});
// clang-format on

namespace LibRetro {

namespace {

constexpr double PERIOD_MS = 5000;

/// A longer gap between two frames is a pause or a hidden tab, not a slow frame
constexpr double PAUSE_MS = 2000;

struct Period {
    double start{};
    double emulated_ms{};
    double last_frame{};
    double busy_ms{};
    double slowest_ms{};
    u32 frames{};
    Common::WebPerf::Totals totals{};
};
Period period;

double EmulatedMs() {
    const auto time = Core::System::GetInstance().CoreTiming().GetGlobalTimeUs();
    return static_cast<double>(time.count()) / 1000.0;
}

void StartPeriod(double now) {
    period = {
        .start = now,
        .emulated_ms = EmulatedMs(),
        .last_frame = now,
        .totals = Common::WebPerf::totals,
    };
}

} // namespace

WebPerfFrame::WebPerfFrame() : start{emscripten_get_now()} {
    if (period.start == 0 || start - period.last_frame > PAUSE_MS) {
        StartPeriod(start);
        return;
    }
    period.slowest_ms = std::max(period.slowest_ms, start - period.last_frame);
    period.last_frame = start;
    const double wall_ms = start - period.start;
    if (wall_ms < PERIOD_MS || period.frames == 0) {
        return;
    }

    const auto& now = Common::WebPerf::totals;
    const auto& then = period.totals;
    const double frames = period.frames;
    const double gpu = (now.gpu_ms - then.gpu_ms) / frames;
    const double audio = (now.audio_ms - then.audio_ms) / frames;
    web_perf_print((EmulatedMs() - period.emulated_ms) / wall_ms, frames * 1000 / wall_ms,
                   period.busy_ms / frames - gpu - audio, gpu, audio, period.slowest_ms,
                   static_cast<double>(now.shaders - then.shaders), now.shader_ms - then.shader_ms,
                   static_cast<double>(now.draws - then.draws) / frames,
                   static_cast<double>(now.cpu_vertices - then.cpu_vertices) / frames,
                   static_cast<double>(now.decoded_blocks - then.decoded_blocks) / frames,
                   static_cast<int>(Settings::values.resolution_factor.GetValue()));
    StartPeriod(start);
}

WebPerfFrame::~WebPerfFrame() {
    period.busy_ms += emscripten_get_now() - start;
    ++period.frames;
}

} // namespace LibRetro
