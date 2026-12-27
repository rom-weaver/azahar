// Copyright 2026 Citra Emulator Project / Azahar Emulator Project
// Licensed under GPLv2 or any later version
// Refer to the misc/licenses/gplv2.txt file included.

#pragma once

namespace LibRetro {

/// Measures one call of retro_run, and prints a speed line on the console every few seconds
class WebPerfFrame {
public:
    WebPerfFrame();
    ~WebPerfFrame();

    WebPerfFrame(const WebPerfFrame&) = delete;
    WebPerfFrame& operator=(const WebPerfFrame&) = delete;

private:
    double start;
};

} // namespace LibRetro
