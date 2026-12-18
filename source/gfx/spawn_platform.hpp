#pragma once
#include "texture.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace Gfx {

// Crumbling stone slab the player spawns on (floors 2-6): 58x38 texels: a 34x32 slab (22px top face, 10px front face) drawn 12 px from the left, with three steps down its front and both sides.
// Mirrors PixelArtGenerator.drawSpawnPlatform pixel for pixel, including its LCG, so every port draws the same slab.
constexpr int SPAWN_PLATFORM_W = 58, SPAWN_PLATFORM_H = 38;

inline void paintSpawnPlatform(uint32_t* out, int levelIndex, uint16_t floorDark15, uint16_t floorLight15, uint16_t wallTop15, uint16_t accent15) {
    if (levelIndex == 6) wallTop15 = (uint16_t)(11 | (9 << 5) | (17 << 10)); // floor 7's wall colour is nearly black: use the lifted 0x5a4a8a for every slab colour
    constexpr int CW = SPAWN_PLATFORM_W, CH = SPAWN_PLATFORM_H, OX = 12, W = 34, H = 32, TOP_H = 22; // W x H = slab body drawn at x = OX, CW x CH = canvas incl. the steps
    struct Rgb { int r, g, b; };
    auto hex = [](uint16_t c) { return Rgb{ ((c & 31) << 3) | ((c & 31) >> 2), (((c >> 5) & 31) << 3) | (((c >> 5) & 31) >> 2), (((c >> 10) & 31) << 3) | (((c >> 10) & 31) >> 2) }; };
    auto toTexel = [](int r, int g, int b) { return texel((uint32_t)r, (uint32_t)g, (uint32_t)b, 255); };
    auto shade = [&](uint16_t c, double f) {
        const Rgb v = hex(c);
        auto cl = [&](int x) { return std::max(0, std::min(255, (int)std::lround(x * f))); };
        return toTexel(cl(v.r), cl(v.g), cl(v.b));
    };
    auto mix = [&](uint16_t a, uint16_t b, double t) {
        const Rgb x = hex(a), y = hex(b);
        return toTexel((int)std::lround(x.r + (y.r - x.r) * t), (int)std::lround(x.g + (y.g - x.g) * t), (int)std::lround(x.b + (y.b - x.b) * t));
    };
    uint32_t seed = 0x51abu + (uint32_t)levelIndex * 7919u;
    auto rnd = [&]() -> double {
        seed = seed * 1664525u + 1013904223u;
        return seed / 4294967296.0;
    };
    for (int i = 0; i < CW * CH; i++) out[i] = 0;
    auto rect = [&](int x, int y, int w, int h, uint32_t c) {
        for (int yy = std::max(0, y); yy < std::min(CH, y + h); yy++)
            for (int xx = std::max(0, x + OX); xx < std::min(CW, x + OX + w); xx++) out[yy * CW + xx] = c;
    };
    auto chip = [&](int x, int y, int w, int h) { rect(x, y, w, h, 0u); };

    const uint32_t outline = shade(floorDark15, 0.55);
    const uint32_t topBase = mix(wallTop15, floorLight15, 0.25);
    const uint32_t topHi = shade(wallTop15, 1.35);
    const uint32_t topLo = shade(wallTop15, 0.8);
    const uint32_t frontBase = shade(wallTop15, 0.55);
    const uint32_t frontLo = shade(wallTop15, 0.38);
    const uint32_t crack = shade(wallTop15, 0.6);
    const uint32_t moss = mix(wallTop15, accent15, 0.35);

    rect(0, 0, W, H, outline);
    rect(1, 1, W - 2, TOP_H - 1, topBase);
    rect(1, TOP_H, W - 2, H - TOP_H - 1, frontBase);

    rect(1, 1, W - 2, 1, topHi);
    rect(1, 1, 1, TOP_H - 1, topHi);
    for (int sy : { 8, 15 }) rect(1, sy, W - 2, 1, topLo);
    struct Seam { int y; int xs[3]; int n; };
    const Seam seams[3] = { { 1, { 12, 24, 0 }, 2 }, { 9, { 7, 19, 28 }, 3 }, { 16, { 13, 23, 0 }, 2 } };
    for (const Seam& s : seams)
        for (int k = 0; k < s.n; k++) rect(s.xs[k], s.y, 1, s.y == 1 ? 7 : s.y == 9 ? 6 : 5, topLo);
    for (int i = 0; i < 40; i++) {
        const int x = 2 + (int)(rnd() * (W - 4));
        const int y = 2 + (int)(rnd() * (TOP_H - 3));
        rect(x, y, 1, 1, rnd() < 0.5 ? topHi : topLo);
    }

    rect(1, TOP_H, W - 2, 1, shade(wallTop15, 0.9));
    rect(1, H - 4, W - 2, 3, frontLo);
    for (int sx : { 10, 22 }) rect(sx, TOP_H + 1, 1, H - TOP_H - 5, frontLo);
    rect(1, TOP_H + 4, W - 2, 1, frontLo);
    for (int i = 0; i < 16; i++) {
        const int x = 2 + (int)(rnd() * (W - 4));
        const int y = TOP_H + 1 + (int)(rnd() * (H - TOP_H - 3));
        rect(x, y, 1, 1, rnd() < 0.5 ? frontLo : shade(wallTop15, 0.7));
    }

    for (int c = 0; c < 3; c++) {
        int x = 4 + (int)(rnd() * (W - 8));
        int y = 2 + (int)(rnd() * 4);
        const int len = 8 + (int)(rnd() * 8);
        for (int i = 0; i < len && y < TOP_H + 4; i++) {
            rect(x, y, 1, 1, crack);
            y += 1;
            if (rnd() < 0.5) x += rnd() < 0.5 ? -1 : 1;
            if (x < 2 || x > W - 3) break;
        }
    }

    for (int i = 0; i < 7; i++) {
        const int x = 2 + (int)(rnd() * (W - 4));
        const int y = 2 + (int)(rnd() * (H - 5));
        rect(x, y, 1 + (rnd() < 0.4 ? 1 : 0), 1, moss);
    }

    chip(0, 0, 3, 2);
    chip(0, 0, 1, 4);
    chip(W - 4, 0, 4, 2);
    chip(W - 1, 0, 1, 5);
    chip(0, H - 3, 4, 3);
    chip(W - 5, H - 2, 5, 2);
    chip(W - 2, H - 5, 2, 5);
    for (int i = 0; i < 6; i++) {
        const int x = 4 + (int)(rnd() * (W - 8));
        const int y = H - 1 - (rnd() < 0.5 ? 1 : 0);
        const int w = 1 + (int)(rnd() * 2);
        chip(x, y, w, 2);
    }
    for (int i = 0; i < 4; i++) {
        const int x = 3 + (int)(rnd() * (W - 6));
        rect(x, 0, 1, 1, outline);
        chip(x + 1, 0, 1, 1);
    }
    for (int i = 0; i < 3; i++) {
        const int w = 12 + i * 4;
        const int x = (W - w) / 2;
        const int y = TOP_H + i * 5;
        rect(x - 1, y, w + 2, i == 2 ? 6 : 5, outline);
        rect(x, y, w, 2, topBase);
        rect(x, y + 2, w, 3, frontBase);
        rect(x, y + 4, w, 1, frontLo);
    }
    for (int side = 0; side < 2; side++) {
        for (int i = 0; i < 3; i++) {
            const int x = side == 0 ? -4 * (i + 1) : W + 4 * i;
            const int y = TOP_H + 3 + i * 2;
            const int h = H - y;
            rect(x - (side == 0 ? 1 : 0), y - 1, 5, h + 1, outline);
            rect(x, y, 4, 2, topBase);
            rect(x, y + 2, 4, h - 2, frontBase);
            rect(x, H - 1, 4, 1, frontLo);
        }
    }
}

} // namespace Gfx
