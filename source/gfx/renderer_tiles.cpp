// Top-screen room tile art, matching Phaser GameScene.loadRoom / draw25DWallTile / updateDoorVisuals pixel-for-pixel.
// Palette layout: 1 floorDark, 2 floorLight, 3 wallDark, 4 wallTop, 5 accent, 6 arrow yellow,
// 7 gate backing, 8 gate frame, 9 gate bar, 10 gate bar highlight, 11 gate crossbar,
// 12/13 secret-crack hint over wallTop/wallDark (boss-gate orange/centre in the Level 7 hallway),
// 14 obstacle accent (Level 7: void vein A), 15 (Level 7: void vein B), 16..20 reinforced anvil-door block (fixed grays).
// The tiles are painted into a 256x64 RGBA texture (16 cells of 16x16 per row) whenever the biome palette changes.
#include "renderer.hpp"
#include <cstdlib>

namespace Gfx {

namespace {

inline bool inRect(int x, int y, int rx, int ry, int rw, int rh) { return x >= rx && x < rx + rw && y >= ry && y < ry + rh; }

// Jagged crack of a secret-room wall (tile-local pixels); an accent glint trails it one pixel to the right (clamped to the tile)
constexpr uint8_t kCrack[][2] = {
    {8,0},{8,1},{8,2},{7,3},{8,3},{7,4},{8,4},{8,5},{9,5},{8,6},{9,6},{9,7},{10,7},{9,8},
    {8,9},{9,9},{7,10},{8,10},{7,11},{6,12},{7,12},{6,13},{5,14},{5,15},
    {6,4},{5,5},{4,5},{3,6},{2,6},{1,7},{0,7},
    {11,8},{12,8},{13,9},{14,10},{15,10},
    {6,10},{5,11},{4,11},{3,12},{2,13},{1,13},
    {10,5},{11,4},{12,4},{13,3},{14,3}
};

bool crackAt(int x, int y) {
    for (const auto& p : kCrack) if (p[0] == x && p[1] == y) return true;
    return false;
}

// Light rubble specks beside the crack
constexpr uint8_t kRubble[][2] = { {6,2},{10,12},{12,6},{3,9},{11,11},{5,3} };

bool rubbleAt(int x, int y) {
    for (const auto& p : kRubble) if (p[0] == x && p[1] == y) return true;
    return false;
}
// kind: 0 plain, 1 secret-crack hint, 2 obstacle accent centre, 3 sealed boss gate
uint8_t wallPix(int x, int y, int inset, int topH, int kind) {
    bool top = x >= inset && x < 16 - inset && y >= 1 && y < 1 + topH;
    uint8_t c = top ? 4 : 3;
    if (kind == 1) {
        if (crackAt(x, y)) c = 15;
        else if (crackAt(x - 1, y) || (x == 15 && crackAt(15, y))) c = top ? 12 : 13;
        else if (rubbleAt(x, y)) c = top ? 21 : 22;
    } else if (kind == 2) {
        if (inRect(x, y, 6, 4, 4, 4)) c = 14;
    } else if (kind == 3) {
        if (inRect(x, y, 4, 3, 8, 10)) c = 12;
        if (inRect(x, y, 6, 5, 4, 6)) c = 13;
    }
    return c;
}

// Open doorway: floorLight tile with the yellow arrow (triangle tip 4px out, shaft behind it). dir 0=N 1=S 2=W 3=E
uint8_t arrowPix(int x, int y, int dir) {
    int ux = x, uy = y;
    if (dir == 1) uy = 15 - y;
    else if (dir == 2) { ux = y; uy = x; }
    else if (dir == 3) { ux = y; uy = 15 - x; }
    int hw2 = 2 * (uy - 4) + 1; // twice the triangle half width at this row centre
    bool head = uy >= 4 && uy <= 7 && std::abs(2 * ux + 1 - 16) <= hw2;
    bool shaft = (ux == 7 || ux == 8) && uy >= 8 && uy <= 11;
    return (head || shaft) ? 6 : 2;
}

// Closed gate: dark backing, 1px frame, crossbar and four iron bars (horizontal gate for N/S doors)
uint8_t gatePix(int x, int y, bool horizontal) {
    int v = horizontal ? y : x; // across the gate
    uint8_t c = 7;
    if (v == 0 || v == 15) c = 8;
    if (v == 7 || v == 8) c = 11;
    if (horizontal) {
        if (y >= 2 && y <= 13) {
            int m = (x - 1) & 3, bar = (x - 1) >> 2;
            if (x >= 1 && x <= 14 && bar < 4 && m < 2) c = (m == 0) ? 10 : 9;
        }
    } else {
        if (x >= 2 && x <= 13) {
            int m = (y - 1) & 3, bar = (y - 1) >> 2;
            if (y >= 1 && y <= 14 && bar < 4 && m < 2) c = (m == 0) ? 10 : 9;
        }
    }
    return c;
}

uint8_t veinPix(int x, int y, uint8_t floorIdx) {
    if (inRect(x, y, 4, 6, 3, 1)) return 15;
    if (inRect(x, y, 3, 5, 6, 1) || inRect(x, y, 7, 6, 1, 5)) return 14;
    return floorIdx;
}

// Reinforced stone block of the door to an anvil room (palette 16..20: outline, body, light edge, cross bars, rivets)
uint8_t reinforcedPix(int x, int y) {
    uint8_t c = (x == 0 || x == 15 || y == 0 || y == 15) ? 16 : 17;
    if (c == 17) {
        if ((y == 1 && x >= 1 && x <= 14) || (x == 1 && y >= 1 && y <= 14)) c = 18;
        if (((x == 7 || x == 8) && y >= 1 && y <= 14) || ((y == 7 || y == 8) && x >= 1 && x <= 14)) c = 19;
        if (inRect(x, y, 3, 3, 2, 2) || inRect(x, y, 11, 3, 2, 2) || inRect(x, y, 3, 11, 2, 2) || inRect(x, y, 11, 11, 2, 2)) c = 20;
    }
    return c;
}

uint16_t mix15(uint16_t fg, uint16_t bg, int alpha256) {
    int fr = fg & 31, fgn = (fg >> 5) & 31, fb = (fg >> 10) & 31;
    int br = bg & 31, bgn = (bg >> 5) & 31, bb = (bg >> 10) & 31;
    int r = (fr * alpha256 + br * (256 - alpha256)) >> 8;
    int g = (fgn * alpha256 + bgn * (256 - alpha256)) >> 8;
    int b = (fb * alpha256 + bb * (256 - alpha256)) >> 8;
    return (uint16_t)RGB15(r, g, b);
}

// Room texture cell of every tile kind
enum Slot {
    S_FLOOR_DARK, S_FLOOR_LIGHT, S_WALL_DARK, S_WALL_TOP, S_PILLAR, S_SECRET, S_PILLAR_TALL, S_SECRET_TALL, S_OBSTACLE, S_OBSTACLE_TALL,
    S_GATE_BOSS, S_GATE_BOSS_TALL, S_VEIN_DARK, S_VEIN_LIGHT, S_ARROW_N, S_ARROW_S, S_ARROW_W, S_ARROW_E, S_GATE_H, S_GATE_V, S_REINFORCED, S_COUNT
};

uint8_t cellPix(int slot, int x, int y) {
    switch (slot) {
        case S_FLOOR_DARK: return 1;
        case S_FLOOR_LIGHT: return 2;
        case S_WALL_DARK: return wallPix(x, y, 1, 10, 0);
        case S_WALL_TOP: return wallPix(x, y, 1, 14, 0);
        case S_PILLAR: return wallPix(x, y, 2, 10, 0);
        case S_SECRET: return wallPix(x, y, 1, 10, 1);
        case S_PILLAR_TALL: return wallPix(x, y, 2, 14, 0);
        case S_SECRET_TALL: return wallPix(x, y, 1, 14, 1);
        case S_OBSTACLE: return wallPix(x, y, 2, 10, 2);
        case S_OBSTACLE_TALL: return wallPix(x, y, 2, 14, 2);
        case S_GATE_BOSS: return wallPix(x, y, 1, 10, 3);
        case S_GATE_BOSS_TALL: return wallPix(x, y, 1, 14, 3);
        case S_VEIN_DARK: return veinPix(x, y, 1);
        case S_VEIN_LIGHT: return veinPix(x, y, 2);
        case S_ARROW_N: return arrowPix(x, y, 0);
        case S_ARROW_S: return arrowPix(x, y, 1);
        case S_ARROW_W: return arrowPix(x, y, 2);
        case S_ARROW_E: return arrowPix(x, y, 3);
        case S_GATE_H: return gatePix(x, y, true);
        case S_REINFORCED: return reinforcedPix(x, y);
        default: return gatePix(x, y, false);
    }
}

} // namespace

void Renderer::resetRoomPalette() {
    roomPal_[0] = 0;
    roomPal_[1] = RGB15(3, 3, 6);
    roomPal_[2] = RGB15(5, 4, 8);
    roomPal_[3] = RGB15(6, 5, 10);
    roomPal_[4] = RGB15(10, 8, 16);
    roomPal_[5] = RGB15(28, 18, 24);
    roomPal_[6] = RGB15(31, 28, 12);  // 0xffe066 arrow
    roomPal_[7] = RGB15(2, 2, 6);     // gate backing (recomputed per biome)
    roomPal_[8] = RGB15(6, 8, 10);    // 0x334155
    roomPal_[9] = RGB15(8, 10, 13);   // 0x475569
    roomPal_[10] = RGB15(18, 20, 23); // 0x94a3b8
    roomPal_[11] = RGB15(12, 14, 17); // 0x64748b
    roomPal_[12] = RGB15(20, 14, 22);
    roomPal_[13] = RGB15(14, 10, 18);
    roomPal_[14] = RGB15(18, 12, 20);
    roomPal_[15] = RGB15(0, 0, 0);
    roomPal_[16] = RGB15(3, 5, 6);    // 0x1f2937 reinforced block outline
    roomPal_[17] = RGB15(13, 14, 16); // 0x6b7280 body
    roomPal_[18] = RGB15(19, 20, 21); // 0x9ca3af light edge
    roomPal_[19] = RGB15(6, 8, 10);   // 0x374151 cross bars
    roomPal_[20] = RGB15(26, 26, 27); // 0xd1d5db rivets
    roomPal_[21] = RGB15(15, 15, 18); // crack rubble over wallTop
    roomPal_[22] = RGB15(13, 13, 17); // crack rubble over wallDark
    roomDirty_ = true;
}

void Renderer::buildRoomTexture() {
    roomDirty_ = false;
    static uint32_t img[256 * 64];
    uint32_t colors[23];
    for (int i = 0; i < 23; i++) colors[i] = i ? texelFromRgb15(roomPal_[i]) : 0u;
    for (int s = 0; s < S_COUNT; s++)
        for (int y = 0; y < 16; y++)
            for (int x = 0; x < 16; x++) img[((s / 16) * 16 + y) * 256 + (s % 16) * 16 + x] = colors[cellPix(s, x, y)];
    uploadImage(roomTex_, img, 256, 64);
}

// Cell of a logical tile in the room texture, or -1 when the tile has no art of its own. `wall` tiles are drawn above actors
// that walk behind them, over a dark floor cell.
int Renderer::roomSlot(uint8_t rt, bool& wall) const {
    wall = false;
    switch (rt) {
        case RT_FLOOR_DARK: return S_FLOOR_DARK;
        case RT_FLOOR_LIGHT: return S_FLOOR_LIGHT;
        case RT_WALL_DARK: wall = true; return S_WALL_DARK;
        case RT_WALL_TOP: wall = true; return S_WALL_TOP;
        case RT_PILLAR: wall = true; return S_PILLAR;
        case RT_SECRET_CRACK: wall = true; return S_SECRET;
        case RT_PILLAR_TALL: wall = true; return S_PILLAR_TALL;
        case RT_SECRET_CRACK_TALL: wall = true; return S_SECRET_TALL;
        case RT_OBSTACLE: wall = true; return S_OBSTACLE;
        case RT_OBSTACLE_TALL: wall = true; return S_OBSTACLE_TALL;
        case RT_BOSS_GATE: wall = true; return S_GATE_BOSS;
        case RT_BOSS_GATE_TALL: wall = true; return S_GATE_BOSS_TALL;
        case RT_REINFORCED: wall = true; return S_REINFORCED;
        case RT_FLOOR_DARK_VEIN: return S_VEIN_DARK;
        case RT_FLOOR_LIGHT_VEIN: return S_VEIN_LIGHT;
        case RT_DOOR_OPEN_N: return S_ARROW_N;
        case RT_DOOR_OPEN_S: return S_ARROW_S;
        case RT_DOOR_OPEN_W: return S_ARROW_W;
        case RT_DOOR_OPEN_E: return S_ARROW_E;
        case RT_DOOR_LOCKED_H: wall = true; return S_GATE_H;
        case RT_DOOR_LOCKED_V: wall = true; return S_GATE_V;
        default: return -1;
    }
}

void Renderer::applyBiomePalette(const Data::BiomeDef& biome) {
    roomPal_[1] = biome.floorDark15;
    roomPal_[2] = biome.floorLight15;
    roomPal_[3] = biome.wallDark15;
    roomPal_[4] = biome.wallTop15;
    roomPal_[5] = biome.accent15;
    roomPal_[7] = mix15(RGB15(2, 1, 4), biome.floorLight15, 184); // 0x100d24 at alpha .72
    roomPal_[21] = mix15(RGB15(28, 29, 29), biome.wallTop15, 115);  // crack rubble: 0xe5e7eb at alpha .45
    roomPal_[22] = mix15(RGB15(28, 29, 29), biome.wallDark15, 115);
    roomPal_[12] = mix15(biome.accent15, biome.wallTop15, 153);    // crack glint: accent at alpha .6
    roomPal_[13] = mix15(biome.accent15, biome.wallDark15, 153);
    if (biome.level == 7) {
        roomPal_[14] = mix15(RGB15(2, 1, 4), biome.floorLight15, 217); // 0x140a26 at alpha .85
        roomPal_[15] = mix15(RGB15(0, 0, 0), biome.floorLight15, 230);  // 0x020105 at alpha .9
    } else {
        roomPal_[14] = mix15(biome.accent15, biome.wallTop15, 115);     // accent at alpha .45
        roomPal_[15] = mix15(RGB15(1, 1, 2), biome.wallDark15, 230);    // crack: 0x0b0917 at alpha .9
    }
    roomDirty_ = true;
}

void Renderer::setBossGateColors() {
    uint16_t orange = mix15(RGB15(31, 17, 3), roomPal_[4], 192); // 0xff8c1a at alpha .75
    roomPal_[12] = orange;
    roomPal_[13] = mix15(RGB15(1, 1, 2), orange, 230);           // 0x0b0917 at alpha .9
    roomDirty_ = true;
}

} // namespace Gfx
