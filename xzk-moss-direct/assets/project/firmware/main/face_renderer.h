#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include "original_faces.h"

namespace RobotFace {
enum class Mode { Idle, Search, Happy, Listening, Thinking, Speaking, Error };
using Frame = std::array<uint8_t, 128 * 64 / 8>;

inline void Pixel(Frame& frame, int x, int y, bool on = true) {
    if (x < 0 || x >= 128 || y < 0 || y >= 64) return;
    auto& value = frame[x + (y / 8) * 128];
    uint8_t bit = 1u << (y % 8);
    if (on) value |= bit; else value &= ~bit;
}
inline void Line(Frame& frame, int x0, int y0, int x1, int y1) {
    int dx = std::abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    int dy = -std::abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int error = dx + dy;
    for (;;) {
        Pixel(frame, x0, y0);
        if (x0 == x1 && y0 == y1) break;
        int twice = 2 * error;
        if (twice >= dy) { error += dy; x0 += sx; }
        if (twice <= dx) { error += dx; y0 += sy; }
    }
}
inline void Ellipse(Frame& frame, int cx, int cy, int rx, int ry, bool fill) {
    for (int y = -ry; y <= ry; ++y) for (int x = -rx; x <= rx; ++x) {
        int value = x*x*ry*ry + y*y*rx*rx;
        int outer = rx*rx*ry*ry;
        int ix = std::max(1, rx-1), iy = std::max(1, ry-1);
        bool inner = x*x*iy*iy + y*y*ix*ix < ix*ix*iy*iy;
        if (value <= outer && (fill || !inner)) Pixel(frame, cx+x, cy+y);
    }
}
inline bool SourcePixel(const uint8_t* bitmap, int width, int x, int y) {
    return bitmap[y * ((width+7)/8) + x/8] & (0x80u >> (x%8));
}
inline void Bitmap(Frame& frame, const uint8_t* bitmap, int width, int height, int x, int y) {
    for (int sy=0; sy<height; ++sy) for (int sx=0; sx<width; ++sx)
        if (SourcePixel(bitmap, width, sx, sy)) Pixel(frame, x+sx, y+sy);
}
inline Frame Render(Mode mode, unsigned phase = 0, bool happy = false) {
    Frame frame{};
    using namespace FaceBitmaps;
    if (mode == Mode::Happy) {
        Bitmap(frame, PET_BITMAP, PET_WIDTH, PET_HEIGHT, PET_X, PET_Y);
        return frame;
    }
    if (mode == Mode::Search) {
        Bitmap(frame, SEARCH_BITMAP, SEARCH_WIDTH, SEARCH_HEIGHT, SEARCH_X, SEARCH_Y);
        return frame;
    }
    if (mode == Mode::Error) {
        for (int x : {41, 87}) {
            Line(frame,x-8,22,x+8,38); Line(frame,x+8,22,x-8,38);
            Line(frame,x-8,23,x+8,39); Line(frame,x+8,23,x-8,39);
        }
        Line(frame,57,49,64,46); Line(frame,64,46,71,49);
        return frame;
    }
    if(mode == Mode::Speaking && happy) {
        Bitmap(frame, PET_BITMAP, PET_WIDTH, PET_HEIGHT, PET_X, PET_Y);
    } else {
        Bitmap(frame, DEFAULT_BITMAP, DEFAULT_WIDTH, DEFAULT_HEIGHT, DEFAULT_X, DEFAULT_Y);
    }
    if (mode == Mode::Idle || (mode == Mode::Speaking && phase%4 == 0)) return frame;
    // Reuse the original solid rounded eyes. Only new expressions change their pose.
    if (mode == Mode::Listening || mode == Mode::Thinking) {
        for (int y=9; y<44; ++y) for (int x=20; x<108; ++x) Pixel(frame,x,y,false);
        for (int sy=0; sy<29; ++sy) for (int sx=0; sx<DEFAULT_WIDTH; ++sx) {
            if (!SourcePixel(DEFAULT_BITMAP,DEFAULT_WIDTH,sx,sy)) continue;
            int shift = mode == Mode::Thinking ? (sx<36 ? -3 : -1) : -1;
            Pixel(frame,DEFAULT_X+sx,DEFAULT_Y+sy+shift);
            if (mode == Mode::Listening) Pixel(frame,DEFAULT_X+sx,DEFAULT_Y+sy+shift+2);
        }
    }
    for (int y=43; y<55; ++y) for (int x=48; x<80; ++x) Pixel(frame,x,y,false);
    if (mode == Mode::Listening) {
        Ellipse(frame,64,47,3,2,true);
    } else if (mode == Mode::Thinking) {
        Line(frame,61,48,69,46); Line(frame,61,49,69,47);
    } else {
        int opening = phase%4 == 2 ? 5 : 3;
        Ellipse(frame,64,48,7,opening,false);
    }
    return frame;
}
} // namespace RobotFace
