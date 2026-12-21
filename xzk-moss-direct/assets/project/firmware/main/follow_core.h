#pragma once
#include <algorithm>
#include <cstdint>

// Original two-sensor tracking and bounded search, independent of audio / Wi-Fi.
// Call once per sample. Durations use unsigned differences across clock wrap.
namespace follow {
struct Sensor {
    bool raw = false, stable = false;
    uint32_t changed = 0;
    bool update(uint32_t now, bool active) {
        if (active != raw) { raw = active; changed = now; }
        if (now - changed >= 40) stable = raw;
        return stable;
    }
};

class Head {
    Sensor left, right;
    bool armed = false, enabled = false;
    enum Mode { Idle, Tracking, Vertical, Horizontal } mode = Idle;
    int pan = 90, tilt = 90, aim_pan = 90, aim_tilt = 90;
    int base = 90, offset = 0, direction = 1;
    uint32_t last_step = 0, last_seen = 0, last_search = 0, last_tilt = 0, interval = 0;

    void search(uint32_t now) {
        if (now - last_search < 60) return;
        last_search = now;
        offset += direction;
        const int range = mode == Vertical ? 12 : 15;
        if (mode == Vertical) aim_tilt = std::clamp(base + offset, 60, 99);
        else aim_pan = std::clamp(base + offset, 30, 150);
        if (offset == range) direction = -1;
        if (offset != -range) return;
        if (mode == Vertical) {
            mode = Horizontal;
            base = aim_pan; offset = 0; direction = 1;
        } else {
            mode = Idle; aim_pan = aim_tilt = 90;
        }
    }

public:
    int horizontal() const { return pan; }
    int vertical() const { return tilt; }
    // now = ms since this task started. Return true only when PWM must change.
    bool tick(uint32_t now, bool raw_left, bool raw_right, uint32_t random) {
        const bool l = left.update(now, raw_left), r = right.update(now, raw_right);
        if (!armed && now >= 3000 && !l && !r && !raw_left && !raw_right) armed = true;
        if (!armed || (!enabled && !l && !r) || now - last_step < 20) return false;
        last_step = now;
        if (l || r) {
            if (mode != Tracking || now - last_tilt >= interval) {
                // Keep the paper shell's downward travel within +9 degrees.
                aim_tilt = mode != Tracking ? 98 + random % 2 : 90 + random % 10;
                interval = 1200 + (random >> 8) % 1601;
                last_tilt = now;
            }
            mode = Tracking; last_seen = now;
            aim_pan = std::clamp(pan + (int(l) - int(r)) * 2, 30, 150);
        } else if (mode == Tracking && now - last_seen >= 150) {
            mode = Vertical; base = aim_tilt; offset = 0; direction = 1;
            last_search = now;
        } else if (mode == Vertical || mode == Horizontal) {
            search(now);
        }
        const bool change = !enabled || pan != aim_pan || tilt != aim_tilt;
        enabled = true;
        pan += std::clamp(aim_pan - pan, -2, 2);
        tilt += std::clamp(aim_tilt - tilt, -2, 2);
        return change;
    }
};

inline uint32_t duty(int degrees) {
    return static_cast<uint32_t>((500.0f + degrees * 2000.0f / 180.0f) * 16383.0f / 20000.0f);
}
}
