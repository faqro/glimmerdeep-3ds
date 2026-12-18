#pragma once
#include <3ds.h>
#include <citro2d.h>
#include <cstdint>
#include "../data/biomes.hpp"
#include "layout.hpp"
#include "tiles.hpp"

namespace Gfx {

// Room tile IDs (the logical 16x16 tiles of a room map; UI tiles live in the bottom screen tile layer)
enum RoomTile : uint16_t {
    RT_EMPTY = 0,
    RT_FLOOR_DARK = 1,
    RT_FLOOR_LIGHT = 2,
    RT_WALL_DARK = 3,
    RT_WALL_TOP = 4,
    RT_DOOR_OPEN = 5,
    RT_DOOR_LOCKED = 6,
    RT_PILLAR = 7,
    RT_HAZARD = 8,
    RT_SPIKE_IDLE = 9,
    RT_SPIKE_ACTIVE = 10,
    RT_CRATE = 11,
    RT_EXIT_PORTAL = 12,
    RT_SECRET_CRACK = 13,
    RT_GOAL_TILE = 14,
    RT_UI_PANEL = 15,
    RT_UI_SLOT = 16,
    RT_UI_SLOT_SEL = 17,
    RT_MAP_ROOM = 18,
    RT_MAP_CUR = 19,
    RT_MAP_BOSS = 20,
    RT_MAP_MERCHANT = 21,
    RT_MAP_TREASURE = 22,
    RT_MAP_HEAL = 23,
    RT_MAP_PUZZLE = 24,
    RT_MAP_CORRIDOR = 25,
    RT_MAP_UNVISITED = 26,
    RT_MAP_CORR_H = 27,
    RT_MAP_CORR_V = 28,
    // 9-slice box border tiles (normal + selected)
    RT_BOX_N_BASE = 32, // 8 edge/corner tiles: T, B, L, R, TL, TR, BL, BR
    RT_BOX_S_BASE = 40,
    RT_DOOR_OPEN_N = 64,
    RT_DOOR_OPEN_S = 68,
    RT_DOOR_OPEN_W = 72,
    RT_DOOR_OPEN_E = 76,
    RT_DOOR_LOCKED_H = 80,
    RT_DOOR_LOCKED_V = 84,
    RT_PILLAR_TALL = 88,
    RT_SECRET_CRACK_TALL = 92,
    RT_OBSTACLE = 96,        // puzzle/secret obstacle (pillar with accent centre)
    RT_OBSTACLE_TALL = 100,
    RT_BOSS_GATE = 104,      // sealed Level 7 boss gate in the hallway wall
    RT_BOSS_GATE_TALL = 108,
    RT_FLOOR_DARK_VEIN = 112, // Level 7 void-vein floors
    RT_FLOOR_LIGHT_VEIN = 116,
    RT_REINFORCED = 120,      // gray reinforced block: the sealed door of an anvil room
};

class Renderer {
public:
    bool init();
    void shutdown();
    // Title art on the top screen. `dim` darkens it like Phaser's 0.65 black overlay (the baked-in lettering stays bright).
    void setSplashMode(bool enabled);
    void setSplashDim(bool dim);
    void applyBiomePalette(const Data::BiomeDef& biome);
    void setBossGateColors(); // call after applyBiomePalette for rooms containing RT_BOSS_GATE tiles

    // Top screen position of the 256x192 canvas of the original layout, and its scale (sprites and splash art). The gameplay view
    // uses the whole screen (0, 0, 1.0); the menu draws its 256x192 art 1.25x larger.
    void setTopView(int ox, int oy, float scale);

    // Top screen room tilemap (logical 16x16 tiles). Rooms up to 48x48 tiles are supported.
    void clearRoomMap();
    void setRoomTile(int tx, int ty, RoomTile rt);
    void setCameraScroll(int camX, int camY);

    // Bottom screen UI tilemap (32x24 8x8 tiles inside the 256x192 canvas)
    void clearSubUi();
    void fillSubRect(int tx, int ty, int w, int h, RoomTile rt, uint8_t pal = 15);
    void setSubTile(int tx, int ty, uint16_t tile, uint8_t pal = 15);

    // Sprite queue (reset by beginFrame, drawn and depth-sorted by endFrame)
    void beginFrame();
    int oamFree() const { return MAX_SPRITES - count_; } // unused sprite entries this frame
    void drawTopPlayer(int x, int y, int frame, bool flipX, bool hitFlash, bool giant = false, int skin = -1);
    // Co-op teammates' pets (visual only): `pet` indexes SkinArt::PETS, frame 0..2 (see tools/export_assets.mjs). `scale` is Phaser's setScale,
    // `ghost` the 0.86 alpha of the spectral pets; depth is Phaser depth x 1000.
    void drawTopPet(int x, int y, int pet, int frame, bool flipX, float scale, bool ghost, int depth, int prio);
    void drawTopEnemy(int x, int y, int spriteIdx, int frame, bool flipX = false, bool hitFlash = false);
    void drawTopBoss(int x, int y, int spriteIdx, int frame, bool flipX);
    void drawTopItem(int x, int y, int itemIconIdx, int16_t angle = 0, bool rotate = false, int scale256 = 256);
    // pal: 0 = none, 1 = white fill, 3 gold / 4 purple / 5 lime / 6 magenta / 12..15 rune tints (see palTint)
    void drawTopProj(int x, int y, int projIdx, int16_t angle = 0, bool rotate = false, uint8_t pal = 0, bool smallScale = false);
    void drawTopEnv(int x, int y, int envIdx);
    void drawTopEnvRot(int x, int y, int envIdx, int16_t angle);
    void drawTopEnvPal(int x, int y, int envIdx, uint8_t pal);
    void drawTopEnvBlend(int x, int y, int envIdx);              // 50% alpha (used shrine/altar 0.45 alpha)
    void drawTopHudIcon(int x, int y, int hudIdx);
    void drawTopWeather(int x, int y, int kind); // 0=rain, 1=acid, 2=wind
    void drawTopTremorCircle(int x, int y, int scale256);
    void drawTopBlackhole(int x, int y, int scale256);
    void drawTopSlimePuddle(int x, int y, bool fromEnemy);
    void drawTopLaserSeg(int x, int y, int16_t angle);
    void drawTopLaserFlare(int x, int y);
    void drawTopBeamLine(int x, int y, int16_t angle, uint32_t glowTint24);
    void drawTopMeteor(int x, int y);
    void drawTopMeteorTrail(int x, int y);
    void drawTopMeteorRing(int x, int y, int scale256);
    void drawTopMeteorBlaze(int x, int y, int scale256);
    void drawTopBubble(int x, int y, int scale256);
    void drawTopIceCube(int x, int y, bool boss, bool cracked);
    void drawTopWardRing(int x, int y);
    // Dark first-visit summoning circle on the floor: 2:1 ellipse of the given x radius (px) with a violet rim and inner ring; fade256 0..256.
    void drawTopSummonCircle(int x, int y, float radius, int fade256);
    // Floor effects of the boss entrances (flat colour, depth < 6000: under the actors). Ellipses are given by their full width / height in px.
    void drawTopFloorEllipse(float x, float y, float w, float h, uint32_t rgb24, int alpha, int depth = 5500);
    void drawTopFloorRing(float x, float y, float w, float h, float thick, uint32_t rgb24, int alpha, int depth = 5500);
    void drawTopFloorLine(float x0, float y0, float x1, float y1, float thick, uint32_t rgb24, int alpha, int depth = 5500);
    void drawTopSlashCircle(int x, int y, int scale256, uint8_t pal = 0, bool large32 = false, uint32_t tint24 = 0);
    void drawTopReticle(int x, int y);
    // Phaser spawnParticles sprite: particle_star (5x5) / particle_spark (3x3) in an exact 0xRRGGBB colour.
    void drawTopParticle(int x, int y, bool star, uint32_t rgb24, bool shrink = false);
    // ---- Exact-tint / transform sprite API (renderer_sprites.cpp). All x,y are the sprite CENTRE in screen px. ----
    // Multiplicative tint (0xRRGGBB, Phaser setTint default mode) applied to subsequent drawTopItem/Proj/Env/Player calls whose pal is 0.
    void setTint(uint32_t rgb24) { tintRgb_ = (rgb24 == 0xFFFFFF) ? 0 : rgb24; }
    void clearTint() { tintRgb_ = 0; }
    void setPlayerTintRgb(uint32_t rgb24) { playerTintRgb_ = rgb24; } // used by drawTopPlayer (0 = none)
    // Enemy/skeleton sprite with Phaser-style scale (256 = 1x), tint and white FILL hit flash.
    void drawTopEnemyFx(int x, int y, int spriteIdx, int frame, bool flipX, uint32_t tintRgb24, int scale256, bool hitFlashFill = false, int alpha = 255);
    // Boss (32x32): white FILL flash, multiplicative tint, scale (256 = 1x, up to 512 = 2x / 64px). scaleY256 0 = same as scale256.
    // cropTop256 < 256 shows only that top fraction of the sprite (rows rounded up); sinkCrop then drops it so the visible bottom edge stays
    // where the full sprite's bottom would be (the boss rising out of a pool).
    void drawTopBossFx(int x, int y, int spriteIdx, int frame, bool flipX, bool hitFlashFill = false, uint32_t tintRgb24 = 0, int scale256 = 256, int alpha = 255,
                       int cropTop256 = 256, bool sinkCrop = false, int scaleY256 = 0);
    // Additive soft glow (Phaser glow_soft: 64px radial gradient, ADD blend) at Phaser scale s -> scale256 = 512*s, alpha 0..255 (Phaser setAlpha x 255).
    // depth is Phaser depth x 1000; glows below 6000 sit on the floor (behind walls), the rest above everything but the HUD.
    void drawTopGlow(int x, int y, int scale256, uint32_t tintRgb24, int alpha = 255, int depth = 15000);
    // Flat coloured rectangle centred on (x, y), optionally rotated (brads) / additive: rain, wind streaks, sconces.
    // `prio` overrides the layer (0..3, see wallPrio) so an effect attached to an actor can walk behind walls with it; -1 = from depth.
    void drawTopSolid(float x, float y, float w, float h, uint32_t rgb24, int alpha, int depth, int16_t angle = 0, bool additive = false, int prio = -1);
    // Start-room stone slab of floors 2-6 (levelIndex 1..5); x,y = centre of its top face, the front face and steps hang below it
    void drawTopSpawnPlatform(int x, int y, int levelIndex);
    // Floor-themed replacement of the mushroom prop on floors 2-6 (levelIndex 1..5), same size and depth as the mushroom
    void drawTopDeco(int x, int y, int levelIndex);
    // Merchant 0..4 (Mimi, Bram, Odette, Gus, Pip); envIdx = obj_merchant (depth)
    void drawTopMerchant(int x, int y, int envIdx, int merchantId);
    // Floor-themed healing shrine / event altar (levelIndex 0..6, clamped); dim = used (50% blend)
    void drawTopStone(int x, int y, bool altar, int levelIndex, bool dim);
    // Rain splash ring, t256 = 0..255 over its life (4 pre-drawn ellipse sizes), same tint / alpha rules as above.
    void drawTopRainSplash(int x, int y, int t256, uint32_t rgb24, int alpha);
    // particle_star / particle_spark with alpha, scale (256 = 1x) and optional additive blending (fireflies, embers).
    void drawTopParticleEx(int x, int y, bool star, uint32_t rgb24, int alpha, int scale256, bool additive, int depth = 14000);
    // Fully general item/projectile/env-cell draw: rotation (brads, 0..32767 clockwise), non-uniform scale (256 = 1x),
    // flipX, Phaser-style origin (0..256 of the 16x16 cell; 128 = centre) so rotated weapon swings pivot like Phaser.
    struct SpriteFx {
        int16_t angle = 0;
        int scaleX = 256, scaleY = 256;
        bool flipX = false, fill = false, blend = false;
        uint32_t tint = 0;
        int originX = 128, originY = 128;
        int depth = -1; // Phaser depth x 1000 (sprites are sorted by it; -1 = per-call default)
        int alpha = 255; // 0..255, ignored by `blend` (fixed 50%)
    };
    void drawTopItemEx(int x, int y, int itemIconIdx, const SpriteFx& fx);
    void drawTopProjEx(int x, int y, int projIdx, const SpriteFx& fx);
    void drawTopEnvEx(int x, int y, int envIdx, const SpriteFx& fx);
    // Nyarlathotep's baked body (tools/export_nyar_art.mjs): four 32x32 sprites drawn at 2x around the boss centre, 6 animation frames.
    void drawTopNyarBody(int x, int y, int frame, bool hitFlash);
    // Small round sprites for his tentacles and arm: kind 0 = violet-dark halo, 1 = bright violet halo, 2 = orange arm tip, 3 = plain black.
    void drawTopNyarBlob(int x, int y, int kind, int scaleX256, bool hitFlash, int depth = 8900, bool blend = false, int scaleY256 = 0);
    // Hazard crust: 1px edge lines of a lava/acid tile (mask bits: 1 top, 2 bottom, 4 left, 8 right = edges NOT shared with another hazard tile).
    void drawTopRim(int x, int y, int edgeMask, bool acid);
    // Sprites with prio 2 are drawn behind the wall layer (used for y-sorting actors against walls like Phaser).
    int wallPrio(int screenX, int screenY, int halfW = 8, int up = 12, int down = 12) const;

    void drawSubItemIcon(int x, int y, int itemIconIdx);
    int topOamUsed() const { return count_; }
    // Fade to black on both screens: 0 = none .. 16 = black
    void setFade(int level0to16) { fade_ = level0to16 < 0 ? 0 : (level0to16 > 16 ? 16 : level0to16); }
    void endFrame();

private:
    static constexpr int MAX_SPRITES = 1500;
    static constexpr int SUB_MAX = 128;
    static constexpr int ROOM_MAX = 48;

    struct Quad {
        float x, y, w, h, rot; // centre, size, clockwise rotation in radians
        uint32_t color;        // multiplied with the texel, alpha included
        Tex3DS_SubTexture sub;
        int32_t depth;
        uint8_t prio;          // 0 front .. 3 back
        uint8_t white;         // 1 = draw from the white silhouette atlas (flat colours)
        uint8_t add;           // 1 = additive blending (SRC_ALPHA, ONE)
        uint8_t glow;          // 1 = sample the 64x64 linear-filtered glow texture instead of the atlas
        uint8_t sheet;         // 1 = sample the co-op skin / pet sheet instead of the atlas
    };
    // Pixel rectangle of a sprite in the atlas
    struct Cell { uint16_t x, y; uint8_t w, h; };

    uint32_t tintRgb_ = 0;
    uint32_t playerTintRgb_ = 0;
    int camX_ = 0, camY_ = 0;
    int topOx_ = TOP_CANVAS_X, topOy_ = TOP_CANVAS_Y;
    float topScale_ = 1.0f;
    int fade_ = 0;
    int count_ = 0;
    int subCount_ = 0;
    bool splash_ = false;
    bool splashDim_ = false;
    bool splashDirty_ = true;
    bool roomDirty_ = true;

    uint8_t roomTiles_[ROOM_MAX * ROOM_MAX];
    uint16_t roomPal_[23];

    C3D_RenderTarget* topTarget_ = nullptr;
    C3D_RenderTarget* botTarget_ = nullptr;
    C3D_Tex atlas_{}, atlasWhite_{}, roomTex_{}, splashTex_{}, glowTex_{};
    // Skins and pets of the other co-op players (romfs:/gfx/skins.dat): 512x512, skin sheets of 96x24 five per row from y 0 (up to y 240 = 10 rows, 50 skins), pet sheets of 48x16 ten per row from y 240
    C3D_Tex skinTex_{}, skinWhite_{};
    bool skinsLoaded_ = false;
    uint8_t sheet_ = 0; // set around an emit call to draw from the skin / pet sheet
    bool blendAdd_ = false;
    uint8_t splashIdx_[256 * 256];
    uint16_t splashPal_[256];

    Quad* quads_ = nullptr;
    Quad* subQuads_ = nullptr;
    uint64_t* order_ = nullptr;

    void buildAtlas();
    void paintProcedural(uint32_t* img);
    void buildSplash();
    void buildGlow();
    void buildSkinSheets();
    void setBlend(bool additive);
    void resetBlend();
    void rebuildSplashTexture();
    void buildRoomTexture();
    void resetRoomPalette();
    int roomSlot(uint8_t rt, bool& wall) const;
    void buildProceduralRoomTiles(uint16_t* gfx, uint16_t* pal);

    Cell cell16(int c) const;
    Cell cell32(int slot) const;
    Cell cellOf(int cell) const;
    Quad* push(bool sub, const Cell& c, float cx, float cy, float w, float h, float rot, uint32_t tintRgb, int alpha, bool white, bool flip,
               int depth, int prio);
    void emitCell(int x, int y, const Cell& c, const SpriteFx& fx, uint32_t tint, bool white, int prio);
    void emitProc(int x, int y, const Cell& c, float scale, float rot, uint32_t tint, int alpha, int depth, int prio, bool flip = false);
    uint32_t palTint(uint8_t pal, bool& white) const;
    int envDepth(int cell, int screenY) const;
    bool isWallAt(int tx, int ty) const;
    void drawQuad(const Quad& q);
    void drawRoomLayer(bool walls);
    void flushSprites(int firstPrio, int lastPrio);
};
extern Renderer g_renderer;

// Index of a Phaser skin / pet id in the co-op skin sheets (-1 when unknown, e.g. "none" or a skin newer than this build)
int skinIndexOf(const char* id);
int petIndexOf(const char* id);

} // namespace Gfx
