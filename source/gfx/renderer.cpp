#include "renderer.hpp"
#include "font.hpp"
#include "asset_ids.hpp"
#include "splash.h"
#include "sprites_all.h"
#include "sprites_bosses.h"
#include "nyar_art.hpp"
#include "skin_art.hpp"
#include "spawn_platform.hpp"
#include "deco_art.hpp"
#include "themed_stone.hpp"
#include "merchant_art.hpp"
#include "../data/biomes.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace Gfx {

Renderer g_renderer;

int skinIndexOf(const char* id) {
    for (int i = 0; i < SkinArt::SKIN_COUNT; i++) {
        if (std::strcmp(id, SkinArt::SKIN_IDS[i]) == 0) return i;
    }
    return -1;
}

int petIndexOf(const char* id) {
    for (int i = 0; i < SkinArt::PET_COUNT; i++) {
        if (std::strcmp(id, SkinArt::PETS[i].id) == 0) return i;
    }
    return -1;
}

namespace {

// Atlas layout (512x512 texels):
//   left half  : sprites_all cells (16x16, cell c at (c%16*16, c/16*16)), procedural 16x16 cells at their original cell numbers,
//                16x32 composites (y 240), 32x32 composites (y 272), procedural 32x32 sprites (y 448)
//   right half : Nyarlathotep body frames (y 0), his blobs (y 96) and the boss frames (y 128)
constexpr int AW = 512, AH = 512;
constexpr int RIM_CELL_BASE_ = 388; // hazard rim cells (edge masks 1..15), see Renderer::drawTopRim
constexpr int SPLASH_CELL_ = 426;   // rain splash frames 426..429 (renderer_sprites.cpp SPLASH_CELL)
constexpr int SOLID_CELL_ = 430;    // solid white block (renderer_sprites.cpp SOLID_CELL)
constexpr int STONE_X0 = 256, STONE_Y0 = 432; // floor-themed shrine (y 432) and altar (y 464) sprites, 16x32 cells for floors 1-7
constexpr int MERCHANT_X0 = 384, MERCHANT_Y0 = 432; // the 5 merchants, 16x32 cells (right half, beside the shrine/altar)
constexpr int DECO_X0 = 256, DECO_Y = 400; // floor decor props of floors 2-6 (16x16 cells, right half)
constexpr int PLATFORM_X0 = 256, PLATFORM_Y0 = 320, PLATFORM_DX = 60, PLATFORM_DY = 40; // spawn platforms of floors 2-6, 4 per row (right half, below the boss frames)

uint32_t kProcPal(int idx) {
    // Palette of the procedural sprites (the original sprite palette row 2)
    static const uint16_t pal[26] = {
        0, RGB15(6, 12, 24), RGB15(10, 26, 12), RGB15(18, 26, 31), RGB15(15, 12, 26), RGB15(23, 20, 31), RGB15(1, 0, 2), RGB15(8, 1, 13),
        RGB15(31, 9, 23), RGB15(13, 20, 2), RGB15(21, 31, 10), RGB15(31, 17, 3), RGB15(31, 28, 12), RGB15(31, 31, 31), RGB15(31, 8, 0),
        RGB15(31, 13, 6), RGB15(9, 4, 2), RGB15(31, 19, 3), RGB15(13, 30, 31), RGB15(21, 30, 31), RGB15(11, 19, 22), RGB15(28, 30, 31),
        RGB15(1, 9, 13), RGB15(31, 31, 31), RGB15(13, 30, 31), RGB15(3, 7, 7)
    };
    return texelFromRgb15(pal[idx]);
}

} // namespace

// Procedural 32x32 sprite slots (atlas row y = 448)
enum Proc32 { P32_SLASH_LARGE = 0, P32_METEOR, P32_TRAIL, P32_RING, P32_BLAZE, P32_ICE_FILL, P32_ICE_BORDER, P32_ICE_CRACK, P32_WARD_RIM, P32_WARD_FILL, P32_GLOW, P32_SUMMON_FILL, P32_SUMMON_RIM };

static inline int proc32X(int slot) { return (slot % 8) * 32; }
static inline int proc32Y(int slot) { return 448 + (slot / 8) * 32; }

void Renderer::paintProcedural(uint32_t* img) {
    auto px8 = [&](int cell, int px, int py, int col) {
        if (px < 0 || px >= 16 || py < 0 || py >= 16) return;
        img[((cell / 16) * 16 + py) * AW + (cell % 16) * 16 + px] = kProcPal(col);
    };
    auto px32 = [&](int slot, int px, int py, int col, uint32_t a = 255) {
        if (px < 0 || px >= 32 || py < 0 || py >= 32) return;
        uint32_t t = kProcPal(col);
        if (a != 255) t = (t & 0xFFFFFF00u) | a;
        img[(proc32Y(slot) + py) * AW + proc32X(slot) + px] = t;
    };
    const int WHITE = 13;

    for (int ry = 5; ry <= 10; ry++) { px8(352, 7, ry, 1); px8(352, 8, ry, 1); px8(353, 7, ry, 2); px8(353, 8, ry, 2); }
    for (int wx = 4; wx <= 11; wx++) px8(354, wx, 8, 3);
    for (int cy = 0; cy < 16; cy++) {
        for (int cx = 0; cx < 16; cx++) {
            int dx2 = (cx * 2 + 1) - 16, dy2 = (cy * 2 + 1) - 16;
            int d2 = dx2 * dx2 + dy2 * dy2;
            if (d2 <= 225) {
                px8(355, cx, cy, (d2 >= 144) ? 5 : 4);
                px8(356, cx, cy, (d2 >= 156) ? 8 : (d2 >= 72) ? 7 : 6);
            }
        }
    }
    auto fillDisk = [&](int cx0, int cy0, int r0, int col) {
        for (int py = 0; py < 16; py++)
            for (int px = 0; px < 16; px++) {
                int dx = px - cx0, dy = py - cy0;
                if (dx * dx + dy * dy <= r0 * r0) px8(357, px, py, col);
            }
    };
    fillDisk(8, 8, 5, 9); fillDisk(5, 9, 3, 9); fillDisk(11, 7, 3, 9); fillDisk(9, 11, 2, 9); fillDisk(6, 6, 2, 10); fillDisk(10, 9, 2, 10);
    for (int lx = 0; lx < 16; lx++) {
        px8(358, lx, 5, 11); px8(358, lx, 6, 12); px8(358, lx, 7, 13); px8(358, lx, 8, 13); px8(358, lx, 9, 12); px8(358, lx, 10, 11);
        px8(365, lx, 7, 13); px8(365, lx, 8, 13);
        for (int ly = 6; ly <= 9; ly++) px8(366, lx, ly, 13);
    }
    for (int py = 0; py < 16; py++) {
        for (int px = 0; px < 16; px++) {
            int dx = px - 8, dy = py - 8, d2 = dx * dx + dy * dy;
            if (d2 <= 30) px8(359, px, py, (d2 <= 6) ? 13 : (d2 <= 16) ? 12 : 11);
            if (d2 <= 56) {
                int col = (d2 > 38) ? 14 : (d2 > 22) ? 15 : 16;
                if ((px - 6) * (px - 6) + (py - 10) * (py - 10) <= 5) col = 12;
                px8(360, px, py, col);
                px8(362, px, py, (d2 >= 42) ? 12 : (d2 >= 20) ? 14 : 17);
                int bc = (d2 >= 42) ? 19 : 18;
                if ((px - 5) * (px - 5) + (py - 5) * (py - 5) <= 2) bc = 13;
                px8(363, px, py, bc);
                px8(364, px, py, WHITE);
            }
            if (d2 >= 36 && d2 <= 56) px8(361, px, py, 17);
        }
    }
    static constexpr int8_t kSplash[12][2] = { {4,0},{3,1},{2,2},{0,2},{-2,2},{-3,1},{-4,0},{-3,-1},{-2,-2},{0,-2},{2,-2},{3,-1} };
    for (const auto& p : kSplash) { px8(424, 8 + p[0], 8 + p[1], 1); px8(425, 8 + p[0], 8 + p[1], 2); }

    for (int py = 0; py < 32; py++) {
        for (int px = 0; px < 32; px++) {
            int dx = px - 16, dy = py - 16, d2 = dx * dx + dy * dy;
            if (d2 <= 225) px32(P32_SLASH_LARGE, px, py, WHITE);
            if (d2 <= 196) {
                int col = (d2 > 121) ? 14 : (d2 > 64) ? 15 : 16;
                if ((dx + 2) * (dx + 2) + (dy - 2) * (dy - 2) <= 16) col = 12;
                px32(P32_METEOR, px, py, col);
            }
            int rc = 0;
            if (d2 >= 196 && d2 <= 232) rc = 17;
            else if (d2 <= 100) rc = 6;
            else if (d2 < 196 && ((px + py) & 1) == 0) rc = 15;
            if (rc) px32(P32_RING, px, py, rc);
            if (d2 <= 232) px32(P32_BLAZE, px, py, (d2 >= 169) ? 12 : (d2 > 64) ? 14 : 17);
            if (d2 <= 15 * 15) px32(P32_GLOW, px, py, WHITE, d2 <= 6 * 6 ? 180 : (d2 <= 10 * 10 ? 110 : 40));
            if (d2 <= 13 * 13) px32(P32_WARD_FILL, px, py, 25);
            if (d2 <= 13 * 13 && d2 >= 12 * 12) px32(P32_WARD_RIM, px, py, 24);
            const float sd = ((px + 0.5f - 16.0f) * (px + 0.5f - 16.0f) + (py + 0.5f - 16.0f) * (py + 0.5f - 16.0f));
            if (sd <= 15.2f * 15.2f) px32(P32_SUMMON_FILL, px, py, WHITE);
            if (sd <= 15.2f * 15.2f && sd >= 12.8f * 12.8f) px32(P32_SUMMON_RIM, px, py, WHITE);
        }
    }
    for (int py = 2; py <= 30; py++) {
        int cx = 10 + ((py - 2) * 12) / 28;
        for (int px = 0; px < 32; px++) {
            int adx = std::abs(px - cx), col = 0;
            if (py >= 10 && adx <= 2) col = 12;
            else if (adx <= 4) col = 14;
            if (col) px32(P32_TRAIL, px, py, col);
        }
    }
    for (int py = 6; py <= 25; py++) {
        for (int px = 6; px <= 25; px++) {
            px32(P32_ICE_FILL, px, py, 20);
            if (px == 6 || px == 25 || py == 6 || py == 25) px32(P32_ICE_BORDER, px, py, 21);
        }
    }
    for (int k = 2; k <= 6; k++) { px32(P32_ICE_BORDER, 6 + k, 8, 23); px32(P32_ICE_BORDER, 8, 6 + k, 23); }
    for (int k = 0; k < 11; k++) {
        px32(P32_ICE_CRACK, 8 + (k * 8) / 10, 8 + (k * 7) / 10, 22);
        px32(P32_ICE_CRACK, 16 + (k * 7) / 10, 15 + (k * 9) / 10, 22);
        px32(P32_ICE_CRACK, 16 - (k * 3) / 10, 15 + (k * 8) / 10, 22);
    }
    for (int k = 0; k < 8; k++) px32(P32_ICE_CRACK, 9 + k, 8 + (k * 7) / 8, 23);

    // Solid white block (flat rectangles) and the four rain-splash ellipse frames, all tinted at draw time
    for (int py = 0; py < 16; py++)
        for (int px = 0; px < 16; px++) img[((SOLID_CELL_ / 16) * 16 + py) * AW + (SOLID_CELL_ % 16) * 16 + px] = 0xFFFFFFFFu;
    {
        static constexpr float kRx[4] = { 1.6f, 2.3f, 3.1f, 3.9f }, kRy[4] = { 0.9f, 1.2f, 1.6f, 2.0f };
        for (int f = 0; f < 4; f++) {
            const int cell = SPLASH_CELL_ + f;
            for (int py = 0; py < 16; py++)
                for (int px = 0; px < 16; px++) {
                    const float dx = (px + 0.5f - 8.0f) / kRx[f], dy = (py + 0.5f - 8.0f) / kRy[f];
                    const float d = dx * dx + dy * dy;
                    if (d >= 0.45f && d <= 1.55f) img[((cell / 16) * 16 + py) * AW + (cell % 16) * 16 + px] = 0xFFFFFFFFu;
                }
        }
    }

    // Start-room platforms: one 58x38 slab with stairs per floor 2-7, painted from the biome colours
    for (int lvl = 1; lvl <= 6; lvl++) {
        uint32_t slab[SPAWN_PLATFORM_W * SPAWN_PLATFORM_H];
        const Data::BiomeDef& b = Data::BIOMES[lvl];
        paintSpawnPlatform(slab, lvl, b.floorDark15, b.floorLight15, b.wallTop15, b.accent15);
        for (int py = 0; py < SPAWN_PLATFORM_H; py++)
            for (int px = 0; px < SPAWN_PLATFORM_W; px++)
                img[(PLATFORM_Y0 + ((lvl - 1) / 4) * PLATFORM_DY + py) * AW + PLATFORM_X0 + ((lvl - 1) % 4) * PLATFORM_DX + px] = slab[py * SPAWN_PLATFORM_W + px];
    }

    // Floor-themed mushroom replacements of floors 2-6: 16x16 cells with the 12x14 art centred like every other small sprite
    for (int lvl = 1; lvl <= 5; lvl++) {
        const DecoArt& a = DECO_ART[lvl - 1];
        for (int py = 0; py < DECO_H; py++)
            for (int px = 0; px < DECO_W; px++) {
                const int v = decoPixel(lvl, px, py);
                if (v) img[(DECO_Y + 1 + py) * AW + DECO_X0 + (lvl - 1) * 16 + 2 + px] = texelFromRgb24(a.colors[v - 1]);
            }
    }

    // Floor-themed shrine / altar: 16x20 art in a 16x32 cell (centred like the other tall objects)
    for (int kind = 0; kind < 2; kind++) {
        for (int lvl = 0; lvl < 7; lvl++) {
            ThemedStone st;
            const Data::BiomeDef& b = Data::BIOMES[lvl];
            paintThemedStone(st, kind == 1, b.floorDark15, b.floorLight15, b.wallTop15, b.accent15);
            for (int py = 0; py < STONE_H; py++)
                for (int px = 0; px < STONE_W; px++) {
                    const int v = st.px[py * STONE_W + px];
                    if (v) img[(STONE_Y0 + kind * 32 + 6 + py) * AW + STONE_X0 + lvl * 16 + px] = texelFromRgb24(st.pal[v - 1]);
                }
        }
    }

    // Merchants: 16x15 art in a 16x32 cell (centred like the other tall objects, 5 px down)
    for (int id = 0; id < MERCHANT_COUNT; id++)
        for (int py = 0; py < MERCHANT_H; py++)
            for (int px = 0; px < MERCHANT_W; px++) {
                const int v = merchantPixel(id, px, py);
                if (v) img[(MERCHANT_Y0 + 5 + py) * AW + MERCHANT_X0 + id * 16 + px] = texelFromRgb24(MERCHANT_ART[id].colors[v - 1]);
            }

    // Hazard crust rims (white; tinted at draw time)
    for (int mask = 1; mask < 16; mask++) {
        const int cell = RIM_CELL_BASE_ + mask - 1;
        auto put = [&](int px, int py) { img[((cell / 16) * 16 + py) * AW + (cell % 16) * 16 + px] = 0xFFFFFFFFu; };
        for (int k = 0; k < 16; k++) {
            if (mask & 1) put(k, 0);
            if (mask & 2) put(k, 15);
            if (mask & 4) put(0, k);
            if (mask & 8) put(15, k);
        }
    }
}

void Renderer::buildAtlas() {
    uint32_t* img = static_cast<uint32_t*>(std::calloc((size_t)AW * AH, 4));
    if (!img) return;
    const uint8_t* tiles = reinterpret_cast<const uint8_t*>(sprites_allTiles);
    const int cellCount = sprites_allTilesLen / 256;
    auto cellPix = [&](int cell, int x, int y) -> uint32_t {
        const uint8_t idx = tiles[cell * 256 + ((y >> 3) * 2 + (x >> 3)) * 64 + (y & 7) * 8 + (x & 7)];
        return idx ? texelFromRgb15(sprites_allPal[idx]) : 0u;
    };
    auto copyCell = [&](int cell, int dx, int dy) {
        for (int y = 0; y < 16; y++)
            for (int x = 0; x < 16; x++) img[(dy + y) * AW + dx + x] = cellPix(cell, x, y);
    };
    for (int c = 0; c < cellCount; c++) copyCell(c, (c % 16) * 16, (c / 16) * 16);
    // 16x32 composites: six player frames, then the tall env objects
    for (int s = 0; s < 6 + Assets::TALL_COUNT; s++) {
        const int top = s < 6 ? s * 2 : Assets::TALL_BASE + (s - 6) * 2;
        copyCell(top, s * 16, 240);
        copyCell(top + 1, s * 16, 256);
    }
    // 32x32 composites (TL, TR, BL, BR)
    for (int i = 0; i < Assets::BIG_COUNT; i++) {
        const int base = Assets::BIG_BASE + i * 4;
        for (int k = 0; k < 4; k++) copyCell(base + k, i * 32 + (k & 1) * 16, 272 + (k >> 1) * 16);
    }
    paintProcedural(img);

    // Nyarlathotep: 8bpp, 32x32 quadrants stored as 8x8 tiles, value v -> PAL[v - 1]
    auto nyarPix = [&](const uint8_t* src, int w, int x, int y) -> uint32_t {
        const uint8_t v = src[((y >> 3) * (w >> 3) + (x >> 3)) * 64 + (y & 7) * 8 + (x & 7)];
        return v ? texelFromRgb15(NyarArt::PAL[v - 1]) : 0u;
    };
    for (int f = 0; f < NyarArt::FRAMES; f++)
        for (int q = 0; q < 4; q++) {
            const int s = f * 4 + q;
            for (int y = 0; y < 32; y++)
                for (int x = 0; x < 32; x++)
                    img[(s / 8 * 32 + y) * AW + 256 + (s % 8) * 32 + x] = nyarPix(NyarArt::BODY + f * 4096 + q * 1024, 32, x, y);
        }
    for (int k = 0; k < 4; k++)
        for (int y = 0; y < 16; y++)
            for (int x = 0; x < 16; x++) img[(96 + y) * AW + 256 + k * 16 + x] = nyarPix(NyarArt::BLOB + k * 256, 16, x, y);
    // Boss frames: 32x32 15-bit bitmaps, bit 15 = opaque
    const uint16_t* bmp = reinterpret_cast<const uint16_t*>(sprites_bossesBitmap);
    for (int f = 0; f < Assets::BOSS_COUNT * 2; f++)
        for (int y = 0; y < 32; y++)
            for (int x = 0; x < 32; x++) {
                const uint16_t c = bmp[(f * 32 + y) * 32 + x];
                img[(128 + (f / 4) * 32 + y) * AW + 256 + (f % 4) * 32 + x] = (c & 0x8000) ? texelFromRgb15(c) : 0u;
            }

    createTexture(atlas_, AW, AH);
    uploadImage(atlas_, img, AW, AH);
    for (int i = 0; i < AW * AH; i++) {
        if (img[i] & 0xFF) img[i] |= 0xFFFFFF00u;
    }
    createTexture(atlasWhite_, AW, AH);
    uploadImage(atlasWhite_, img, AW, AH);
    std::free(img);
}

void Renderer::buildSkinSheets() {
    skinsLoaded_ = false;
    FILE* f = std::fopen("romfs:/gfx/skins.dat", "rb");
    if (!f) return;
    constexpr int TW = 512, TH = 512, SKIN_W = 96, SKIN_H = 24, PET_W = 48, PET_H = 16, PET_Y = 240;
    static_assert(((SkinArt::SKIN_COUNT + 4) / 5) * SKIN_H <= PET_Y && PET_Y + ((SkinArt::PET_COUNT + 9) / 10) * PET_H <= TH, "skin / pet sheets overflow the skin texture");
    uint32_t* img = static_cast<uint32_t*>(std::calloc((size_t)TW * TH, 4));
    uint8_t head[6];
    bool ok = img && std::fread(head, 1, 6, f) == 6 && std::memcmp(head, "GSKN", 4) == 0 && head[4] == SkinArt::SKIN_COUNT && head[5] == SkinArt::PET_COUNT;
    for (int s = 0; ok && s < SkinArt::SKIN_COUNT + SkinArt::PET_COUNT; s++) {
        const bool pet = s >= SkinArt::SKIN_COUNT;
        const int w = pet ? PET_W : SKIN_W, h = pet ? PET_H : SKIN_H;
        const int n = pet ? s - SkinArt::SKIN_COUNT : s;
        const int dx = pet ? (n % 10) * PET_W : (n % 5) * SKIN_W, dy = pet ? PET_Y + (n / 10) * PET_H : (n / 5) * SKIN_H;
        uint8_t colours;
        uint8_t rgba[255 * 4];
        static uint8_t idx[SKIN_W * SKIN_H];
        ok = std::fread(&colours, 1, 1, f) == 1 && std::fread(rgba, 4, colours, f) == colours && std::fread(idx, 1, (size_t)w * h, f) == (size_t)w * h;
        if (!ok) break;
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                const uint8_t k = idx[y * w + x];
                if (k == 0 || k > colours) continue;
                const uint8_t* c = &rgba[(k - 1) * 4];
                img[(dy + y) * TW + dx + x] = texel(c[0], c[1], c[2], c[3]);
            }
    }
    std::fclose(f);
    if (ok && createTexture(skinTex_, TW, TH)) {
        uploadImage(skinTex_, img, TW, TH);
        for (int i = 0; i < TW * TH; i++) {
            if (img[i] & 0xFF) img[i] |= 0xFFFFFF00u;
        }
        skinsLoaded_ = createTexture(skinWhite_, TW, TH);
        if (skinsLoaded_) uploadImage(skinWhite_, img, TW, TH);
    }
    std::free(img);
}

void Renderer::buildSplash() {
    const uint8_t* tiles = reinterpret_cast<const uint8_t*>(splashTiles);
    std::memset(splashIdx_, 0, sizeof(splashIdx_));
    for (int ty = 0; ty < 32; ty++) {
        for (int tx = 0; tx < 32; tx++) {
            const uint16_t e = splashMap[ty * 32 + tx];
            const uint8_t* t = tiles + (e & 0x3FF) * 64;
            for (int y = 0; y < 8; y++)
                for (int x = 0; x < 8; x++) {
                    const int sx = (e & 0x400) ? 7 - x : x, sy = (e & 0x800) ? 7 - y : y;
                    splashIdx_[(ty * 8 + y) * 256 + tx * 8 + x] = t[sy * 8 + sx];
                }
        }
    }
    std::memcpy(splashPal_, splashPal, sizeof(splashPal_));
    createTexture(splashTex_, 256, 256);
    C3D_TexSetFilter(&splashTex_, GPU_NEAREST, GPU_NEAREST); // the 1.25x scale must not smear the pixel art
    splashDirty_ = true;
}

// Phaser glow_soft: 64x64 radial gradient, white, alpha 0.85 inside r = 2 falling to 0.35 at 45% of the way to r = 32 and to 0 at r = 32.
// Sampled bilinearly (unlike the pixel art) so it stays a smooth light.
void Renderer::buildGlow() {
    static uint32_t img[64 * 64];
    for (int y = 0; y < 64; y++) {
        for (int x = 0; x < 64; x++) {
            const float dx = x + 0.5f - 32.0f, dy = y + 0.5f - 32.0f;
            const float t = std::min(1.0f, std::max(0.0f, (std::sqrt(dx * dx + dy * dy) - 2.0f) / 30.0f));
            const float a = t < 0.45f ? 0.85f - 0.5f * (t / 0.45f) : 0.35f * (1.0f - (t - 0.45f) / 0.55f);
            img[y * 64 + x] = 0xFFFFFF00u | (uint32_t)(a * 255.0f + 0.5f);
        }
    }
    createTexture(glowTex_, 64, 64);
    C3D_TexSetFilter(&glowTex_, GPU_LINEAR, GPU_LINEAR);
    uploadImage(glowTex_, img, 64, 64);
}

// Additive blending (Phaser BlendModes.ADD = SRC_ALPHA, ONE) for glows; everything else uses citro2d's normal alpha blend.
void Renderer::setBlend(bool additive) {
    if (additive == blendAdd_) return;
    C2D_Flush();
    if (additive) C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE, GPU_SRC_ALPHA, GPU_ONE);
    else C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA);
    blendAdd_ = additive;
}

void Renderer::resetBlend() {
    blendAdd_ = true;
    setBlend(false);
}

void Renderer::rebuildSplashTexture() {
    splashDirty_ = false;
    uint32_t colors[256];
    for (int i = 0; i < 256; i++) {
        uint16_t c = splashPal[i];
        if (splashDim_ && i < 16) {
            const int r = c & 31, g = (c >> 5) & 31, b = (c >> 10) & 31;
            // Phaser draws a 0.65 alpha black rectangle over the splash; the baked-in lettering stays bright
            if (r >= 29 && g >= 29 && b >= 29) { /* keep */ }
            else c = RGB15(r * 35 / 100, g * 35 / 100, b * 35 / 100);
        }
        splashPal_[i] = c;
        colors[i] = texelFromRgb15(c);
    }
    static uint32_t img[256 * 256];
    for (int i = 0; i < 256 * 256; i++) img[i] = colors[splashIdx_[i]];
    uploadImage(splashTex_, img, 256, 256);
}

bool Renderer::init() {
    gfxSet3D(false);
    C3D_Init(C3D_DEFAULT_CMDBUF_SIZE);
    if (!C2D_Init(C2D_DEFAULT_MAX_OBJECTS)) return false;
    C2D_Prepare();
    C2D_SetTintMode(C2D_TintMult);
    topTarget_ = C2D_CreateScreenTarget(GFX_TOP, GFX_LEFT);
    botTarget_ = C2D_CreateScreenTarget(GFX_BOTTOM, GFX_LEFT);
    if (!topTarget_ || !botTarget_) return false;

    quads_ = static_cast<Quad*>(std::calloc(MAX_SPRITES, sizeof(Quad)));
    subQuads_ = static_cast<Quad*>(std::calloc(SUB_MAX, sizeof(Quad)));
    order_ = static_cast<uint64_t*>(std::calloc(MAX_SPRITES, sizeof(uint64_t)));
    if (!quads_ || !subQuads_ || !order_) return false;

    if (!initTileLayers()) return false;
    initFont();
    buildProceduralRoomTiles(g_subUi.gfx(), g_subPal);
    std::memset(roomTiles_, 0, sizeof(roomTiles_));
    resetRoomPalette();
    createTexture(roomTex_, 256, 64);
    buildAtlas();
    buildSkinSheets();
    buildSplash();
    buildGlow();
    return true;
}

void Renderer::shutdown() {
    C2D_Fini();
    C3D_Fini();
}

void Renderer::setTopView(int ox, int oy, float scale) {
    topOx_ = ox;
    topOy_ = oy;
    topScale_ = scale;
}

void Renderer::setSplashMode(bool enabled) {
    if (enabled == splash_) return;
    splash_ = enabled;
    if (enabled) {
        splashDirty_ = true;
        setTopView((TOP_W - DS_W * 5 / 4) / 2, 0, 1.25f); // the 256x192 art scaled to the 240 px screen height
    } else {
        splashDim_ = false;
        initFont();
        buildProceduralRoomTiles(g_subUi.gfx(), g_subPal);
        roomDirty_ = true;
        setTopView(TOP_CANVAS_X, TOP_CANVAS_Y, 1.0f); // non-gameplay scenes use the centred 256x192 layout
    }
}

void Renderer::setSplashDim(bool dim) {
    splashDim_ = dim;
    splashDirty_ = true;
    if (dim) {
        const uint16_t c = splashPal[0];
        const int r = c & 31, g = (c >> 5) & 31, b = (c >> 10) & 31;
        g_topPal[0] = RGB15(r * 35 / 100, g * 35 / 100, b * 35 / 100);
    }
}

void Renderer::clearRoomMap() {
    std::memset(roomTiles_, 0, sizeof(roomTiles_));
}

void Renderer::setRoomTile(int tx, int ty, RoomTile rt) {
    if (tx < 0 || tx >= ROOM_MAX || ty < 0 || ty >= ROOM_MAX) return;
    roomTiles_[ty * ROOM_MAX + tx] = (uint8_t)rt;
}

void Renderer::setCameraScroll(int camX, int camY) {
    camX_ = camX;
    camY_ = camY;
}

void Renderer::clearSubUi() {
    std::memset(g_subUi.map(), 0, (size_t)(DS_W / 8) * (DS_H / 8) * 2);
}

void Renderer::setSubTile(int tx, int ty, uint16_t tile, uint8_t pal) {
    if (tx < 0 || tx >= DS_W / 8 || ty < 0 || ty >= DS_H / 8) return;
    g_subUi.map()[ty * (DS_W / 8) + tx] = tile | TILE_PALETTE(pal);
}

void Renderer::fillSubRect(int tx, int ty, int w, int h, RoomTile rt, uint8_t pal) {
    if (rt == RT_UI_SLOT || rt == RT_UI_SLOT_SEL) {
        int base = (rt == RT_UI_SLOT_SEL) ? RT_BOX_S_BASE : RT_BOX_N_BASE;
        for (int y = 0; y < h; y++) {
            for (int x = 0; x < w; x++) {
                bool top = (y == 0), bot = (y == h - 1);
                bool left = (x == 0), right = (x == w - 1);
                uint16_t tile = RT_UI_PANEL;
                if (top && left) tile = (uint16_t)(base + 4);
                else if (top && right) tile = (uint16_t)(base + 5);
                else if (bot && left) tile = (uint16_t)(base + 6);
                else if (bot && right) tile = (uint16_t)(base + 7);
                else if (top) tile = (uint16_t)(base + 0);
                else if (bot) tile = (uint16_t)(base + 1);
                else if (left) tile = (uint16_t)(base + 2);
                else if (right) tile = (uint16_t)(base + 3);
                setSubTile(tx + x, ty + y, tile, pal);
            }
        }
        return;
    }
    for (int y = ty; y < ty + h; y++)
        for (int x = tx; x < tx + w; x++) setSubTile(x, y, (uint16_t)rt, pal);
}

void Renderer::beginFrame() {
    count_ = 0;
    subCount_ = 0;
}

// ---- Frame submission ----

void Renderer::drawQuad(const Quad& q) {
    setBlend(q.add != 0);
    C2D_Image img = { q.glow ? &glowTex_ : (q.sheet ? (q.white ? &skinWhite_ : &skinTex_) : (q.white ? &atlasWhite_ : &atlas_)), &q.sub };
    C2D_DrawParams p = { { q.x, q.y, q.w, q.h }, { q.w * 0.5f, q.h * 0.5f }, 0.0f, q.rot };
    C2D_ImageTint tint;
    C2D_PlainImageTint(&tint, q.color, 1.0f);
    C2D_DrawImage(img, &p, &tint);
}

void Renderer::drawRoomLayer(bool walls) {
    const int tx0 = std::max(0, camX_ >> 4), tx1 = std::min(ROOM_MAX - 1, (camX_ + TOP_W - 1) >> 4);
    const int ty0 = std::max(0, camY_ >> 4), ty1 = std::min(ROOM_MAX - 1, (camY_ + TOP_H - 1) >> 4);
    C2D_ImageTint tint;
    C2D_PlainImageTint(&tint, 0xFFFFFFFFu, 1.0f);
    for (int ty = ty0; ty <= ty1; ty++) {
        for (int tx = tx0; tx <= tx1; tx++) {
            bool wall = false;
            const int slot = roomSlot(roomTiles_[ty * ROOM_MAX + tx], wall);
            if (slot < 0) continue;
            const int use = walls ? (wall ? slot : -1) : (wall ? 0 : slot);
            if (use < 0) continue;
            Tex3DS_SubTexture st;
            makeSubTex(st, 256, 64, (use % 16) * 16, (use / 16) * 16, 16, 16);
            C2D_Image img = { &roomTex_, &st };
            C2D_DrawImageAt(img, (float)(tx * 16 - camX_), (float)(ty * 16 - camY_), 0.0f, &tint, 1.0f, 1.0f);
        }
    }
}

void Renderer::flushSprites(int firstPrio, int lastPrio) {
    // order_ holds (3 - prio) << 32 | depth << 16 | index, sorted; entries of prio in [lastPrio, firstPrio] are drawn back to front
    for (int i = 0; i < count_; i++) {
        const uint64_t k = order_[i];
        const int prio = 3 - (int)(k >> 32);
        if (prio > firstPrio || prio < lastPrio) continue;
        drawQuad(quads_[k & 0xFFFF]);
    }
    setBlend(false);
}

void Renderer::endFrame() {
    C3D_FrameBegin(C3D_FRAME_SYNCDRAW);

    g_topText.update();
    g_subText.update();
    g_subUi.update();
    if (roomDirty_) buildRoomTexture();
    if (splash_ && splashDirty_) rebuildSplashTexture();

    for (int i = 0; i < count_; i++) {
        const Quad& q = quads_[i];
        order_[i] = ((uint64_t)(3 - q.prio) << 32) | ((uint64_t)std::min<int32_t>(std::max<int32_t>(q.depth, 0), 0xFFFF) << 16) | (uint64_t)i;
    }
    std::sort(order_, order_ + count_);

    // Top screen
    C2D_TargetClear(topTarget_, C2D_Color32((g_topPal[0] & 31) * 255 / 31, ((g_topPal[0] >> 5) & 31) * 255 / 31, ((g_topPal[0] >> 10) & 31) * 255 / 31, 255));
    C2D_SceneBegin(topTarget_);
    resetBlend();
    if (splash_) {
        Tex3DS_SubTexture st;
        makeSubTex(st, 256, 256, 0, 0, DS_W, DS_H);
        C2D_Image img = { &splashTex_, &st };
        C2D_DrawImageAt(img, (float)topOx_, (float)topOy_, 0.0f, nullptr, topScale_, topScale_);
    } else {
        drawRoomLayer(false);
    }
    flushSprites(3, 2);
    if (!splash_) drawRoomLayer(true);
    flushSprites(1, 1);
    g_topText.draw(0, 0);
    flushSprites(0, 0);
    if (fade_ > 0) C2D_DrawRectSolid(0, 0, 0, TOP_W, TOP_H, C2D_Color32(0, 0, 0, fade_ * 255 / 16));

    // Bottom screen
    C2D_TargetClear(botTarget_, C2D_Color32((g_subPal[0] & 31) * 255 / 31, ((g_subPal[0] >> 5) & 31) * 255 / 31, ((g_subPal[0] >> 10) & 31) * 255 / 31, 255));
    C2D_SceneBegin(botTarget_);
    resetBlend();
    g_subUi.draw(SUB_CANVAS_X, SUB_CANVAS_Y);
    for (int i = 0; i < subCount_; i++) drawQuad(subQuads_[i]);
    g_subText.draw(SUB_CANVAS_X, SUB_CANVAS_Y);

    C3D_FrameEnd(0);
}

} // namespace Gfx
