// Bottom screen UI tiles (panels, boxes, map cells): painted into the UI tile layer's 4bpp bank, palette 15.
#include "renderer.hpp"
#include <cstdlib>

namespace Gfx {

// Helper to write a solid 8x8 4bpp tile (16 halfwords = 32 bytes)
static void writeSolidTile4(uint16_t* dst, int tileIdx, uint8_t c) {
    uint16_t word = (uint16_t)((c << 12) | (c << 8) | (c << 4) | c);
    uint16_t* p = dst + tileIdx * 16;
    for (int i = 0; i < 16; i++) p[i] = word;
}

static void writeCheckerTile4(uint16_t* dst, int tileIdx, uint8_t c1, uint8_t c2) {
    uint16_t* p = dst + tileIdx * 16;
    for (int y = 0; y < 8; y++) {
        for (int x = 0; x < 2; x++) {
            uint8_t p0 = ((x * 4 + 0 + y) & 1) ? c1 : c2;
            uint8_t p1 = ((x * 4 + 1 + y) & 1) ? c1 : c2;
            uint8_t p2 = ((x * 4 + 2 + y) & 1) ? c1 : c2;
            uint8_t p3 = ((x * 4 + 3 + y) & 1) ? c1 : c2;
            p[y * 2 + x] = (uint16_t)((p3 << 12) | (p2 << 8) | (p1 << 4) | p0);
        }
    }
}

static void writeBorderTile4(uint16_t* dst, int tileIdx, uint8_t fill, uint8_t border) {
    uint16_t* p = dst + tileIdx * 16;
    for (int y = 0; y < 8; y++) {
        for (int x = 0; x < 2; x++) {
            auto pix = [&](int px) -> uint8_t {
                return (y == 0 || y == 7 || px == 0 || px == 7) ? border : fill;
            };
            p[y * 2 + x] = (uint16_t)((pix(x * 4 + 3) << 12) | (pix(x * 4 + 2) << 8) | (pix(x * 4 + 1) << 4) | pix(x * 4 + 0));
        }
    }
}

static void writeBoxSlice4(uint16_t* dst, int tileIdx, uint8_t fill, uint8_t border, bool t, bool b, bool l, bool r) {
    uint16_t* p = dst + tileIdx * 16;
    for (int y = 0; y < 8; y++) {
        for (int x = 0; x < 2; x++) {
            auto pix = [&](int px) -> uint8_t {
                if ((t && y == 0) || (b && y == 7) || (l && px == 0) || (r && px == 7)) return border;
                return fill;
            };
            p[y * 2 + x] = (uint16_t)((pix(x * 4 + 3) << 12) | (pix(x * 4 + 2) << 8) | (pix(x * 4 + 1) << 4) | pix(x * 4 + 0));
        }
    }
}

static void writeCorrTile4(uint16_t* dst, int tileIdx, uint8_t bg, uint8_t line, bool horiz) {
    uint16_t* p = dst + tileIdx * 16;
    for (int y = 0; y < 8; y++) {
        for (int x = 0; x < 2; x++) {
            auto pix = [&](int px) -> uint8_t {
                if (horiz) return (y == 3 || y == 4) ? line : bg;
                return (px == 3 || px == 4) ? line : bg;
            };
            p[y * 2 + x] = (uint16_t)((pix(x * 4 + 3) << 12) | (pix(x * 4 + 2) << 8) | (pix(x * 4 + 1) << 4) | pix(x * 4 + 0));
        }
    }
}

// Helper to write a 16x16 2.5D block (four 8x8 4bpp tiles: TL, TR, BL, BR),
// matching draw25DWallTile() in Phaser GameScene.ts.
static void write25DBlock4(uint16_t* dst, int baseTileIdx, uint8_t darkCol, uint8_t topCol, int insetX, int topH, bool cracked = false, uint8_t crackCol = 15, uint8_t glowCol = 5) {
    // 4 tiles: 0=TL (0..7,0..7), 1=TR (8..15,0..7), 2=BL (0..7,8..15), 3=BR (8..15,8..15)
    for (int q = 0; q < 4; q++) {
        int qx = (q & 1) * 8;
        int qy = (q >> 1) * 8;
        uint16_t* p = dst + (baseTileIdx + q) * 16;
        for (int y = 0; y < 8; y++) {
            int gy = qy + y;
            for (int x = 0; x < 2; x++) {
                auto pix = [&](int lx) -> uint8_t {
                    int gx = qx + lx;
                    if (cracked) {
                        if ((gx == gy && gx >= 3 && gx <= 12) || (gx + gy == 15 && gx >= 4 && gx <= 11)) {
                            return (gx & 1) ? crackCol : glowCol;
                        }
                    }
                    bool inTop = (gx >= insetX && gx < 16 - insetX && gy >= 1 && gy < 1 + topH);
                    return inTop ? topCol : darkCol;
                };
                p[y * 2 + x] = (uint16_t)((pix(x * 4 + 3) << 12) | (pix(x * 4 + 2) << 8) | (pix(x * 4 + 1) << 4) | pix(x * 4 + 0));
            }
        }
    }
}

// Writes a 16x16 (4 x 8x8 tiles) floor tile with a yellow arrow pointing out (0=N, 1=S, 2=W, 3=E)
static void writeDoorArrow4(uint16_t* gfx, int baseTile, int dir) {
    for (int sub = 0; sub < 4; sub++) {
        uint16_t* p = gfx + (baseTile + sub) * 16;
        int ox = (sub & 1) * 8;
        int oy = (sub >> 1) * 8;
        for (int y = 0; y < 8; y++) {
            for (int x = 0; x < 2; x++) {
                auto pix = [&](int pxLocal) -> uint16_t {
                    int gx = ox + pxLocal;
                    int gy = oy + y;
                    // Rotate into canonical "North/Up" coordinates (ux, uy)
                    int ux = gx, uy = gy;
                    if (dir == 1) { ux = gx; uy = 15 - gy; }       // South
                    else if (dir == 2) { ux = gy; uy = gx; }       // West
                    else if (dir == 3) { ux = gy; uy = 15 - gx; }  // East
                    bool inHead = (uy >= 3 && uy <= 7 && std::abs(ux - 8) <= (uy - 3));
                    bool inShaft = (uy >= 8 && uy <= 12 && (ux == 7 || ux == 8));
                    if (inHead || inShaft) return 13; // Yellow arrow
                    return 1; // Floor dark
                };
                p[y * 2 + x] = (uint16_t)((pix(x * 4 + 3) << 12) | (pix(x * 4 + 2) << 8) | (pix(x * 4 + 1) << 4) | pix(x * 4 + 0));
            }
        }
    }
}

// Writes a 16x16 (4 x 8x8 tiles) metal iron gate (horizontal for N/S doors, vertical for W/E doors)
static void writeDoorGate4(uint16_t* gfx, int baseTile, bool horizontal) {
    for (int sub = 0; sub < 4; sub++) {
        uint16_t* p = gfx + (baseTile + sub) * 16;
        int ox = (sub & 1) * 8;
        int oy = (sub >> 1) * 8;
        for (int y = 0; y < 8; y++) {
            for (int x = 0; x < 2; x++) {
                auto pix = [&](int pxLocal) -> uint16_t {
                    int gx = ox + pxLocal;
                    int gy = oy + y;
                    if (gx == 0 || gx == 15 || gy == 0 || gy == 15) return 12; // Iron frame
                    int u = horizontal ? gx : gy;
                    int v = horizontal ? gy : gx;
                    // Crossbar through middle
                    if (v == 7 || v == 8) return (v == 7) ? 9 : 12;
                    // 4 iron bars at u = 2..3, 6..7, 9..10, 13..14
                    if (v >= 2 && v <= 13) {
                        if (u == 2 || u == 6 || u == 9 || u == 13) return 14; // Highlight
                        if (u == 3 || u == 7 || u == 10 || u == 14) return 9; // Steel bar
                    }
                    return 15; // Dark iron backing
                };
                p[y * 2 + x] = (uint16_t)((pix(x * 4 + 3) << 12) | (pix(x * 4 + 2) << 8) | (pix(x * 4 + 1) << 4) | pix(x * 4 + 0));
            }
        }
    }
}

void Renderer::buildProceduralRoomTiles(uint16_t* gfx, uint16_t* pal) {
    // Palette 15 indices:
    // 0: transparent, 1: floorDark, 2: floorLight, 3: wallDark, 4: wallTop,
    // 5: accent, 6: doorOpen, 7: doorLocked, 8: hazard, 9: spike, 10: crate,
    // 11: uiDark, 12: uiBorder, 13: uiSel, 14: white, 15: black
    pal[15 * 16 + 0] = 0;
    pal[15 * 16 + 1] = RGB15(3, 3, 6);
    pal[15 * 16 + 2] = RGB15(5, 4, 8);
    pal[15 * 16 + 3] = RGB15(6, 5, 10);
    pal[15 * 16 + 4] = RGB15(10, 8, 16);
    pal[15 * 16 + 5] = RGB15(28, 18, 24);
    pal[15 * 16 + 6] = RGB15(12, 31, 26);
    pal[15 * 16 + 7] = RGB15(30, 8, 12);
    pal[15 * 16 + 8] = RGB15(26, 10, 4);
    pal[15 * 16 + 9] = RGB15(20, 20, 24);
    pal[15 * 16 + 10] = RGB15(18, 12, 6);
    pal[15 * 16 + 11] = RGB15(3, 2, 7);
    pal[15 * 16 + 12] = RGB15(12, 10, 20);
    pal[15 * 16 + 13] = RGB15(31, 27, 10);
    pal[15 * 16 + 14] = RGB15(31, 31, 31);
    pal[15 * 16 + 15] = RGB15(1, 1, 3);

    writeSolidTile4(gfx, RT_EMPTY, 0);
    writeSolidTile4(gfx, RT_FLOOR_DARK, 1);
    writeSolidTile4(gfx, RT_FLOOR_LIGHT, 2);
    // 2.5D walls & pillars (4 tiles per 16x16 block starting at tile index 48, 52, 56, 60)
    write25DBlock4(gfx, 48, 3, 4, 1, 10);                  // RT_WALL_DARK (hasBelow=false: 10px top, 5px front)
    write25DBlock4(gfx, 52, 3, 4, 1, 14);                  // RT_WALL_TOP  (hasBelow=true: 14px top)
    write25DBlock4(gfx, 56, 3, 4, 2, 10);                  // RT_PILLAR    (insetX=2, 10px top, 5px front)
    write25DBlock4(gfx, 60, 3, 4, 1, 10, true, 15, 5);      // RT_SECRET_CRACK
    writeDoorArrow4(gfx, 64, 0);                           // RT_DOOR_OPEN_N
    writeDoorArrow4(gfx, 68, 1);                           // RT_DOOR_OPEN_S
    writeDoorArrow4(gfx, 72, 2);                           // RT_DOOR_OPEN_W
    writeDoorArrow4(gfx, 76, 3);                           // RT_DOOR_OPEN_E
    writeDoorGate4(gfx, 80, true);                         // RT_DOOR_LOCKED_H
    writeDoorGate4(gfx, 84, false);                        // RT_DOOR_LOCKED_V
    writeBorderTile4(gfx, RT_DOOR_OPEN, 1, 13);
    writeBorderTile4(gfx, RT_DOOR_LOCKED, 15, 9);
    writeCheckerTile4(gfx, RT_HAZARD, 8, 5);
    writeCheckerTile4(gfx, RT_SPIKE_IDLE, 1, 9);
    writeCheckerTile4(gfx, RT_SPIKE_ACTIVE, 9, 14);
    writeBorderTile4(gfx, RT_CRATE, 10, 15);
    writeCheckerTile4(gfx, RT_EXIT_PORTAL, 6, 5);
    writeBorderTile4(gfx, RT_GOAL_TILE, 2, 6);
    writeSolidTile4(gfx, RT_UI_PANEL, 11);
    writeBorderTile4(gfx, RT_UI_SLOT, 11, 12);
    writeBorderTile4(gfx, RT_UI_SLOT_SEL, 11, 13);
    writeBorderTile4(gfx, RT_MAP_ROOM, 12, 15);
    writeBorderTile4(gfx, RT_MAP_CUR, 6, 14);
    writeBorderTile4(gfx, RT_MAP_BOSS, 7, 14);
    writeBorderTile4(gfx, RT_MAP_MERCHANT, 13, 15);
    writeBorderTile4(gfx, RT_MAP_TREASURE, 13, 14);
    writeBorderTile4(gfx, RT_MAP_HEAL, 5, 14);
    writeBorderTile4(gfx, RT_MAP_PUZZLE, 6, 12);
    writeSolidTile4(gfx, RT_MAP_CORRIDOR, 12);
    writeBorderTile4(gfx, RT_MAP_UNVISITED, 11, 12);
    writeCorrTile4(gfx, RT_MAP_CORR_H, 11, 14, true);
    writeCorrTile4(gfx, RT_MAP_CORR_V, 11, 14, false);

    // 9-slice box edges (0:T, 1:B, 2:L, 3:R, 4:TL, 5:TR, 6:BL, 7:BR)
    auto buildBoxSet = [&](int base, uint8_t border) {
        writeBoxSlice4(gfx, base + 0, 11, border, true,  false, false, false);
        writeBoxSlice4(gfx, base + 1, 11, border, false, true,  false, false);
        writeBoxSlice4(gfx, base + 2, 11, border, false, false, true,  false);
        writeBoxSlice4(gfx, base + 3, 11, border, false, false, false, true);
        writeBoxSlice4(gfx, base + 4, 11, border, true,  false, true,  false);
        writeBoxSlice4(gfx, base + 5, 11, border, true,  false, false, true);
        writeBoxSlice4(gfx, base + 6, 11, border, false, true,  true,  false);
        writeBoxSlice4(gfx, base + 7, 11, border, false, true,  false, true);
    };
    buildBoxSet(RT_BOX_N_BASE, 12);
    buildBoxSet(RT_BOX_S_BASE, 13);
}

} // namespace Gfx
