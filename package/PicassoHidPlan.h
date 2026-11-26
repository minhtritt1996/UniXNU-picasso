// SPDX-License-Identifier: BSD-2-Clause-Patent
// Bounded gestures: one report per callback, with a release on timeout/error.
#pragma once
#include <stdint.h>

// NativeNovatekTouch publishes raw axes of 30480 x 20320 units; NativeHidInput
// normalizes those axes to the digitizer's 0..32767 HID range. Console UI
// automation is specified in panel pixels, so convert through the same full
// axis ratios (the legacy centered probes are exactly 15240/10160).
static inline int picasso_ui_touch_x(unsigned x) {
    if (x >= 1080) x = 1079;
    return (int)(x * 30480u / 1080u);
}
static inline int picasso_ui_touch_y(unsigned y) {
    if (y >= 2400) y = 2399;
    return (int)(y * 20320u / 2400u);
}

struct PicassoHidPlan {
    enum Action { Idle, Contact, Release };
    uint64_t due = 0, deadline = 0;
    unsigned limit = 0, sent = 0, frame = 0, expected = 0, gap = 60000;
    bool horizontal = false;
    unsigned step = 16, frames = 25;
    bool active = false, waiting = false, releasing = false, stopped = false;
    bool cartesian = false;
    int x1 = 15240, y1 = 1200, x2 = 15240, y2 = 1200;

    void stop() { stopped = true; limit = sent; }

    void arm(uint64_t now, unsigned count, uint32_t delayMs = 125000) {
        limit = count > 8 ? 8 : count;
        due = now + delayMs;
    }
    // One bounded point-to-point contact. Reports remain acknowledgement-paced;
    // duration is split across at most 125 frames (8/s or more for short taps).
    void armCartesian(uint64_t now, int ax1, int ay1, int ax2, int ay2, unsigned durationMs) {
        cartesian = true;
        x1 = ax1; y1 = ay1; x2 = ax2; y2 = ay2;
        if (durationMs < 1) durationMs = 1;
        if (durationMs > 2000) durationMs = 2000;
        frames = durationMs / 16;
        if (!frames) frames = 1;
        if (frames > 125) frames = 125;
        step = durationMs / frames;
        if (!step) step = 1;
        gap = 100;
        limit = 1;
        due = now + 20;
    }
    Action poll(uint64_t now, unsigned reports, bool ok, bool ready) {
        if (waiting) {
            if (reports == expected && ok) {
                waiting = false;
                if (releasing) { active = false; releasing = false; due = now + gap; return Idle; }
            } else if (reports == expected || now >= deadline || !ready) {
                if (releasing) { waiting = false; active = false; releasing = false; due = now + gap; return Idle; }
                releasing = true; expected = reports + 1; deadline = now + 200;
                return Release;
            } else return Idle;
        }
        if (stopped) {
            if (!active) return Idle;
            releasing = true; waiting = true; expected = reports + 1; deadline = now + 200;
            return Release;
        }
        if (!active) {
            if (!ready || !limit || sent >= limit || now < due) return Idle;
            active = true; frame = 0; ++sent;
        }
        if (now < due) return Idle;
        waiting = true; expected = reports + 1; deadline = now + 200;
        due = now + step;
        if (frame == frames) { releasing = true; return Release; }
        ++frame;
        return Contact;
    }
    int interpolate(int first, int last) const {
        if (!frames) return first;
        unsigned index = frame ? frame - 1 : 0;
        if (index >= frames) index = frames - 1;
        const unsigned divisor = frames > 1 ? frames - 1 : 1;
        return first + (int)(((int64_t)last - first) * (int)index / (int)divisor);
    }
    int y() const {
        if (cartesian) return interpolate(y1, y2);
        return horizontal ? 10160 : 20100 - (18900 * (int)(frame - 1)) / (int)(frames - 1);
    }
    // Requested page swipes travel the long axis, right to left.
    int x() const {
        if (cartesian) return interpolate(x1, x2);
        return horizontal ? 25400 - (20320 * (int)(frame - 1)) / (int)(frames - 1) : 15240;
    }
};
