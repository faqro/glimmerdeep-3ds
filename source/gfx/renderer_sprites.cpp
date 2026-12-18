// Sprite drawing primitives for the top and bottom screens. Every call queues one or more textured quads (position, size, rotation,
// tint, alpha); Renderer::endFrame sorts them by Phaser depth and draws them with citro2d.
#include "renderer.hpp"
#include "asset_ids.hpp"
#include "nyar_art.hpp"
#include "skin_art.hpp"
#include "../core/fixed.hpp"
#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace Gfx {

namespace {
constexpr int RIM_CELL_BASE = 388;           // 15 procedural hazard-rim cells (edge masks 1..15)
constexpr int SPLASH_CELL = 426;             // 4 rain-splash ellipse frames (cells 426..429)
constexpr int SOLID_CELL = 430;              // solid white 16x16 (flat rectangles)
constexpr float BRAD_TO_RAD = 6.28318530718f / 32768.0f;

uint32_t color32(uint32_t rgb24, int alpha) {
    if (rgb24 == 0) rgb24 = 0xFFFFFF;
    return C2D_Color32((rgb24 >> 16) & 255, (rgb24 >> 8) & 255, rgb24 & 255, (u8)alpha);
}
inline int proc32X(int slot) { return (slot % 8) * 32; }
inline int proc32Y(int slot) { return 448 + (slot / 8) * 32; }
enum Proc32 { P32_SLASH_LARGE = 0, P32_METEOR, P32_TRAIL, P32_RING, P32_BLAZE, P32_ICE_FILL, P32_ICE_BORDER, P32_ICE_CRACK, P32_WARD_RIM, P32_WARD_FILL, P32_GLOW, P32_SUMMON_FILL, P32_SUMMON_RIM };
constexpr float SUMMON_TEX_DIAM = 30.4f; // outer diameter of the summoning-circle disc / rim inside its 32x32 slot
} // namespace

Renderer::Cell Renderer::cell16(int c) const { return { (uint16_t)((c % 16) * 16), (uint16_t)((c / 16) * 16), 16, 16 }; }
Renderer::Cell Renderer::cell32(int slot) const { return { (uint16_t)proc32X(slot), (uint16_t)proc32Y(slot), 32, 32 }; }

Renderer::Cell Renderer::cellOf(int cell) const {
    if (cell < Assets::ENEMY_BASE) return { (uint16_t)((cell / 2) * 16), 240, 16, 32 };
    if (cell >= Assets::TALL_BASE && cell < Assets::TALL_BASE + Assets::TALL_COUNT * 2)
        return { (uint16_t)((6 + (cell - Assets::TALL_BASE) / 2) * 16), 240, 16, 32 };
    if (cell >= Assets::BIG_BASE && cell < Assets::BIG_BASE + Assets::BIG_COUNT * 4)
        return { (uint16_t)(((cell - Assets::BIG_BASE) / 4) * 32), 272, 32, 32 };
    return cell16(cell);
}

Renderer::Quad* Renderer::push(bool sub, const Cell& c, float cx, float cy, float w, float h, float rot, uint32_t tintRgb, int alpha, bool white,
                               bool flip, int depth, int prio) {
    Quad* q;
    if (sub) {
        if (subCount_ >= SUB_MAX) return nullptr;
        q = &subQuads_[subCount_++];
        cx += SUB_CANVAS_X;
        cy += SUB_CANVAS_Y;
    } else {
        if (count_ >= MAX_SPRITES) return nullptr;
        cx = topOx_ + cx * topScale_;
        cy = topOy_ + cy * topScale_;
        w *= topScale_;
        h *= topScale_;
        const float reach = std::max(w, h) * (rot != 0.0f ? 0.75f : 0.5f);
        if (cx + reach < 0 || cx - reach > TOP_W || cy + reach < 0 || cy - reach > TOP_H) return nullptr;
        q = &quads_[count_++];
    }
    q->x = cx;
    q->y = cy;
    q->w = w;
    q->h = h;
    q->rot = rot;
    q->color = color32(tintRgb, alpha);
    makeSubTex(q->sub, 512, 512, c.x, c.y, c.w, c.h);
    if (flip) std::swap(q->sub.left, q->sub.right);
    q->depth = depth;
    q->prio = (uint8_t)prio;
    q->white = white ? 1 : 0;
    q->add = 0;
    q->glow = 0;
    q->sheet = sheet_;
    return q;
}

// Tints of the extra sprite palettes the game code selects by number
uint32_t Renderer::palTint(uint8_t pal, bool& white) const {
    white = false;
    switch (pal) {
        case 1: white = true; return 0xFFFFFF;
        case 3: return 0xFFC83C; // gold
        case 4: return 0xC08CFF; // purple
        case 5: return 0xA8FF50; // lime
        case 6: return 0xFF47B6; // magenta
        case 12: return 0xFF5D8F; // puzzle rune tints
        case 13: return 0x66FFD9;
        case 14: return 0xFFE066;
        case 15: return 0xC084FC;
        default: return 0;
    }
}

bool Renderer::isWallAt(int tx, int ty) const {
    if (tx < 0 || ty < 0 || tx >= ROOM_MAX || ty >= ROOM_MAX) return false;
    uint8_t t = roomTiles_[ty * ROOM_MAX + tx];
    return t == RT_WALL_DARK || t == RT_WALL_TOP || t == RT_PILLAR || t == RT_SECRET_CRACK || t == RT_PILLAR_TALL ||
           t == RT_SECRET_CRACK_TALL || t == RT_OBSTACLE || t == RT_OBSTACLE_TALL || t == RT_BOSS_GATE || t == RT_BOSS_GATE_TALL || t == RT_REINFORCED ||
           t == RT_DOOR_LOCKED_H || t == RT_DOOR_LOCKED_V;
}

// Phaser draws wall rows at depth 6 + (ty*16+12)/1000 and the player at 6 + (y+6)/1000: an actor whose y is above
// (ty*16+6) of an overlapping wall tile walks behind that wall.
int Renderer::wallPrio(int screenX, int screenY, int halfW, int up, int down) const {
    int wx = screenX + camX_, wy = screenY + camY_;
    int tx0 = (wx - halfW) >> 4, tx1 = (wx + halfW - 1) >> 4;
    int ty0 = (wy - up) >> 4, ty1 = (wy + down - 1) >> 4;
    for (int ty = ty0; ty <= ty1; ty++) {
        if (wy >= ty * 16 + 6) continue;
        for (int tx = tx0; tx <= tx1; tx++) {
            if (isWallAt(tx, ty)) return 2;
        }
    }
    return 1;
}

int Renderer::envDepth(int cell, int screenY) const {
    static int sSpike[3], sLava[6], sPlate[5], sProp[2], sPuzzle[6], sShield, sCrate, sPush, sPillar[2], sInit = 0;
    if (!sInit) {
        sInit = 1;
        const char* spikes[3] = {"obj_spike_idle", "obj_spike_mid", "obj_spike_active"};
        const char* lava[6] = {"tile_lava_0", "tile_lava_1", "tile_lava_2", "tile_acid_0", "tile_acid_1", "tile_acid_2"};
        const char* plates[5] = {"obj_plate", "obj_plate_lit", "obj_block_goal", "obj_block_goal_lit", "obj_reset_rune"};
        const char* props[2] = {"prop_lantern", "prop_mushroom"};
        const char* puz[6] = {"obj_emitter", "obj_beam_target", "obj_beam_target_lit", "obj_mirror_slash", "obj_mirror_backslash", "obj_portal"};
        for (int i = 0; i < 3; i++) sSpike[i] = Assets::findEnvSprite(spikes[i]);
        for (int i = 0; i < 6; i++) sLava[i] = Assets::findEnvSprite(lava[i]);
        for (int i = 0; i < 5; i++) sPlate[i] = Assets::findEnvSprite(plates[i]);
        for (int i = 0; i < 2; i++) sProp[i] = Assets::findEnvSprite(props[i]);
        for (int i = 0; i < 6; i++) sPuzzle[i] = Assets::findEnvSprite(puz[i]);
        sShield = Assets::findEnvSprite("obj_crystal_shield");
        sCrate = Assets::findEnvSprite("obj_crate");
        sPush = Assets::findEnvSprite("obj_push_block");
        sPillar[0] = Assets::findEnvSprite("prop_pillar");
        sPillar[1] = Assets::findEnvSprite("prop_pillar_broken");
    }
    for (int i = 0; i < 3; i++) if (cell == sSpike[i]) return 2000;
    for (int i = 0; i < 6; i++) if (cell == sLava[i]) return 2000;
    for (int i = 0; i < 5; i++) if (cell == sPlate[i]) return 3000;
    for (int i = 0; i < 2; i++) if (cell == sProp[i]) return 4000;
    for (int i = 0; i < 6; i++) if (cell == sPuzzle[i]) return 5000;
    if (cell == sShield) return 10000;
    // y-sorted against the player (Phaser: 6 + (y + 4) / 1000)
    if (cell == sCrate || cell == sPush || cell == sPillar[0] || cell == sPillar[1]) return 6000 + screenY + camY_ + 4;
    return 6000; // chests, NPCs, shrine, altar
}

// General sprite: Phaser-style scale / rotation / origin / tint / blend
void Renderer::emitCell(int x, int y, const Cell& c, const SpriteFx& fx, uint32_t tint, bool white, int prio) {
    // The player drops to priority 2 to walk behind wall tiles; floor-level sprites (spikes, lava, plates: depth < 6000) must share
    // that priority or they would draw over the player.
    if (prio == 1 && fx.depth >= 0 && fx.depth < 6000) prio = 2;
    float sx = fx.scaleX / 256.0f, sy = fx.scaleY / 256.0f;
    bool flip = fx.flipX;
    if (sx < 0) { sx = -sx; flip = !flip; }
    sy = std::fabs(sy);
    const float w = c.w * sx, h = c.h * sy;
    const float ang = fx.angle * BRAD_TO_RAD;
    float cx = (float)x, cy = (float)y;
    if (fx.originX != 128 || fx.originY != 128) {
        // Phaser positions the sprite by its origin point; shift to the sprite centre (rotated by the sprite angle)
        const float ox = (128 - fx.originX) / 256.0f * w, oy = (128 - fx.originY) / 256.0f * h;
        const float co = std::cos(ang), si = std::sin(ang);
        cx += ox * co - oy * si;
        cy += ox * si + oy * co;
    }
    push(false, c, cx, cy, w, h, ang, tint, fx.blend ? 128 : fx.alpha, white, flip, fx.depth >= 0 ? fx.depth : 4000, prio);
}

void Renderer::emitProc(int x, int y, const Cell& c, float scale, float rot, uint32_t tint, int alpha, int depth, int prio, bool flip) {
    push(false, c, (float)x, (float)y, c.w * scale, c.h * scale, rot, tint, alpha, false, flip, depth, prio);
}

void Renderer::drawTopItemEx(int x, int y, int itemIconIdx, const SpriteFx& fxIn) {
    SpriteFx fx = fxIn;
    // weapon swings/effects are depth 12, dropped loot depth 6
    if (fx.depth < 0) fx.depth = (fx.angle != 0 || fx.scaleX != 256 || fx.scaleY != 256) ? 12000 : 6000;
    emitCell(x, y, cellOf(itemIconIdx), fx, fx.fill ? 0xFFFFFF : (fx.tint ? fx.tint : tintRgb_), fx.fill, 1);
}

void Renderer::drawTopProjEx(int x, int y, int projIdx, const SpriteFx& fxIn) {
    SpriteFx fx = fxIn;
    if (fx.depth < 0) fx.depth = 11000;
    emitCell(x, y, cellOf(Assets::PROJ_BASE + projIdx), fx, fx.fill ? 0xFFFFFF : (fx.tint ? fx.tint : tintRgb_), fx.fill, 1);
}

void Renderer::drawTopEnvEx(int x, int y, int envIdx, const SpriteFx& fxIn) {
    SpriteFx fx = fxIn;
    if (fx.depth < 0) fx.depth = envDepth(envIdx, y);
    emitCell(x, y, cellOf(envIdx), fx, fx.fill ? 0xFFFFFF : (fx.tint ? fx.tint : tintRgb_), fx.fill, 1);
}

void Renderer::drawTopPlayer(int x, int y, int frame, bool flipX, bool hitFlash, bool giant, int skin) {
    SpriteFx fx;
    fx.flipX = flipX;
    fx.depth = 6000 + y + camY_ + 6;
    if (giant) fx.scaleX = fx.scaleY = 474; // Phaser setScale(1.85)
    if (skin >= 0 && skinsLoaded_ && skin < SkinArt::SKIN_COUNT) {
        // The skin's own 16x24 frame replaces the lavender base sprite (the sheet holds the real Phaser art, no tint needed)
        const Cell c = { (uint16_t)((skin % 5) * 96 + (frame % 6) * 16), (uint16_t)((skin / 5) * 24), 16, 24 };
        sheet_ = 1;
        emitCell(x, y, c, fx, hitFlash ? 0xFFFFFF : playerTintRgb_, hitFlash, wallPrio(x, y));
        sheet_ = 0;
        return;
    }
    emitCell(x, y, cellOf(Assets::PLAYER_BASE + (frame % 6) * 2), fx, hitFlash ? 0xFFFFFF : playerTintRgb_, hitFlash, wallPrio(x, y));
}

void Renderer::drawTopPet(int x, int y, int pet, int frame, bool flipX, float scale, bool ghost, int depth, int prio) {
    if (!skinsLoaded_ || pet < 0 || pet >= SkinArt::PET_COUNT) return;
    const Cell c = { (uint16_t)((pet % 10) * 48 + (frame % 3) * 16), (uint16_t)(240 + (pet / 10) * 16), 16, 16 };
    sheet_ = 1;
    emitProc(x, y, c, scale, 0.0f, 0, ghost ? 219 : 255, depth, prio, flipX);
    sheet_ = 0;
}

void Renderer::drawTopEnemy(int x, int y, int spriteIdx, int frame, bool flipX, bool hitFlash) {
    drawTopEnemyFx(x, y, spriteIdx, frame, flipX, tintRgb_, 256, hitFlash);
}

void Renderer::drawTopEnemyFx(int x, int y, int spriteIdx, int frame, bool flipX, uint32_t tintRgb24, int scale256, bool hitFlashFill, int alpha) {
    SpriteFx fx;
    fx.flipX = flipX;
    fx.scaleX = fx.scaleY = scale256;
    fx.alpha = alpha;
    fx.depth = 9000;
    emitCell(x, y, cell16(spriteIdx + (frame & 1)), fx, hitFlashFill ? 0xFFFFFF : tintRgb24, hitFlashFill, 1);
}

void Renderer::drawTopBoss(int x, int y, int spriteIdx, int frame, bool flipX) {
    drawTopBossFx(x, y, spriteIdx, frame, flipX, false);
}

void Renderer::drawTopBossFx(int x, int y, int spriteIdx, int frame, bool flipX, bool hitFlashFill, uint32_t tintRgb24, int scale256, int alpha,
                             int cropTop256, bool sinkCrop, int scaleY256) {
    const int cell = spriteIdx + (frame & 1);
    Cell c = { (uint16_t)(256 + (cell % 4) * 32), (uint16_t)(128 + (cell / 4) * 32), 32, 32 };
    SpriteFx fx;
    fx.flipX = flipX;
    fx.scaleX = scale256;
    fx.scaleY = scaleY256 ? scaleY256 : scale256;
    fx.alpha = alpha;
    fx.depth = 9000;
    if (cropTop256 < 256) {
        const int rows = std::min(32, (std::max(0, cropTop256) * 32 + 255) / 256);
        if (rows <= 0) return;
        const float sy = fx.scaleY / 256.0f;
        c.h = (uint8_t)rows;
        // the visible rows keep the sprite's top edge; with sinkCrop the sprite is dropped by the hidden rows so the bottom edge stays put
        y += (int)std::lround((sinkCrop ? 1.0f : -1.0f) * sy * (16.0f - rows * 0.5f));
    }
    emitCell(x, y, c, fx, hitFlashFill ? 0xFFFFFF : tintRgb24, hitFlashFill, 1);
}

void Renderer::drawTopNyarBody(int x, int y, int frame, bool hitFlash) {
    // Each frame is 4 quadrants of 32x32 that cover 64x64 world px at 2x, centred 32 px from the boss centre
    const int f = frame % NyarArt::FRAMES;
    SpriteFx fx;
    fx.scaleX = fx.scaleY = 512;
    fx.depth = 9000;
    for (int q = 0; q < 4; q++) {
        const int s = f * 4 + q;
        const Cell c = { (uint16_t)(256 + (s % 8) * 32), (uint16_t)((s / 8) * 32), 32, 32 };
        emitCell(x + ((q & 1) ? 32 : -32), y + ((q & 2) ? 32 : -32), c, fx, hitFlash ? 0xFFFFFF : 0, hitFlash, 1);
    }
}

void Renderer::drawTopNyarBlob(int x, int y, int kind, int scaleX256, bool hitFlash, int depth, bool blend, int scaleY256) {
    SpriteFx fx;
    fx.scaleX = scaleX256;
    fx.scaleY = scaleY256 ? scaleY256 : scaleX256;
    fx.depth = depth;
    fx.blend = blend;
    const Cell c = { (uint16_t)(256 + (kind & 3) * 16), 96, 16, 16 };
    emitCell(x, y, c, fx, hitFlash ? 0xFFFFFF : 0, hitFlash, 1);
}

void Renderer::drawTopGlow(int x, int y, int scale256, uint32_t tintRgb24, int alpha, int depth) {
    if (alpha <= 0) return;
    const float size = 64.0f * (float)std::max(16, scale256) / 512.0f;
    Quad* q = push(false, { 0, 0, 1, 1 }, (float)x, (float)y, size, size, 0.0f, tintRgb24, std::min(alpha, 255), false, false, depth, depth < 6000 ? 2 : 1);
    if (!q) return;
    makeSubTex(q->sub, 64, 64, 0, 0, 64, 64);
    q->glow = 1;
    q->add = 1;
}

void Renderer::drawTopSolid(float x, float y, float w, float h, uint32_t rgb24, int alpha, int depth, int16_t angle, bool additive, int prio) {
    if (alpha <= 0) return;
    Quad* q = push(false, cell16(SOLID_CELL), x, y, w, h, angle * BRAD_TO_RAD, rgb24, std::min(alpha, 255), false, false, depth,
                   prio >= 0 ? prio : (depth < 6000 ? 2 : 1));
    if (q) q->add = additive ? 1 : 0;
}

void Renderer::drawTopSpawnPlatform(int x, int y, int levelIndex) {
    if (levelIndex < 1 || levelIndex > 6) return;
    const Cell c = { (uint16_t)(256 + ((levelIndex - 1) % 4) * 60), (uint16_t)(320 + ((levelIndex - 1) / 4) * 40), 58, 38 };
    push(false, c, (float)x, (float)(y + 8), 58.0f, 38.0f, 0.0f, 0xFFFFFF, 255, false, false, 1000, 2); // Phaser depth 1: right above the floor tiles
}

void Renderer::drawTopStone(int x, int y, bool altar, int levelIndex, bool dim) {
    SpriteFx fx;
    fx.blend = dim;
    fx.depth = 6000;
    const int lvl = std::max(0, std::min(levelIndex, 6));
    emitCell(x, y, Cell{ (uint16_t)(256 + lvl * 16), (uint16_t)(432 + (altar ? 32 : 0)), 16, 32 }, fx, tintRgb_, false, 1);
}

void Renderer::drawTopMerchant(int x, int y, int envIdx, int merchantId) {
    SpriteFx fx;
    fx.depth = envDepth(envIdx, y);
    const int id = std::max(0, std::min(merchantId, 4));
    emitCell(x, y, Cell{ (uint16_t)(384 + id * 16), 432, 16, 32 }, fx, tintRgb_, false, 1);
}

void Renderer::drawTopDeco(int x, int y, int levelIndex) {
    if (levelIndex < 1 || levelIndex > 5) return;
    SpriteFx fx;
    fx.depth = 4000;
    emitCell(x, y, Cell{ (uint16_t)(256 + (levelIndex - 1) * 16), 400, 16, 16 }, fx, tintRgb_, false, 1);
}

void Renderer::drawTopRainSplash(int x, int y, int t256, uint32_t rgb24, int alpha) {
    if (alpha <= 0) return;
    const int f = std::min(3, std::max(0, t256 * 4 / 256));
    push(false, cell16(SPLASH_CELL + f), (float)x, (float)y, 16.0f, 16.0f, 0.0f, rgb24, std::min(alpha, 255), false, false, 18000, 1);
}

void Renderer::drawTopParticleEx(int x, int y, bool star, uint32_t rgb24, int alpha, int scale256, bool additive, int depth) {
    if (alpha <= 0) return;
    static int sSpark = -1, sStar = -1;
    if (sSpark < 0) { sSpark = Assets::findProjSprite("particle_spark"); sStar = Assets::findProjSprite("particle_star"); }
    const float sc = scale256 / 256.0f;
    Quad* q = push(false, cell16(star ? sStar : sSpark), (float)x, (float)y, 16.0f * sc, 16.0f * sc, 0.0f, rgb24, std::min(alpha, 255), true, false, depth, 1);
    if (q) q->add = additive ? 1 : 0;
}

void Renderer::drawTopItem(int x, int y, int itemIconIdx, int16_t angle, bool rotate, int scale256) {
    SpriteFx fx;
    fx.angle = rotate ? angle : 0;
    fx.scaleX = fx.scaleY = scale256;
    drawTopItemEx(x, y, itemIconIdx, fx);
}

void Renderer::drawTopProj(int x, int y, int projIdx, int16_t angle, bool rotate, uint8_t pal, bool smallScale) {
    SpriteFx fx;
    fx.angle = rotate ? angle : 0;
    fx.depth = 11000;
    if (smallScale) fx.scaleX = fx.scaleY = 166; // Phaser setScale(0.65)
    bool white = false;
    uint32_t tint = pal ? palTint(pal, white) : tintRgb_;
    emitCell(x, y, cellOf(Assets::PROJ_BASE + projIdx), fx, tint, white, 1);
}

void Renderer::drawTopEnv(int x, int y, int envIdx) {
    drawTopEnvEx(x, y, envIdx, SpriteFx());
}

void Renderer::drawTopEnvRot(int x, int y, int envIdx, int16_t angle) {
    SpriteFx fx;
    fx.angle = angle;
    drawTopEnvEx(x, y, envIdx, fx);
}

void Renderer::drawTopEnvPal(int x, int y, int envIdx, uint8_t pal) {
    SpriteFx fx;
    fx.depth = envDepth(envIdx, y);
    bool white = false;
    const uint32_t tint = palTint(pal, white);
    emitCell(x, y, cellOf(envIdx), fx, tint, white, 1);
}

void Renderer::drawTopEnvBlend(int x, int y, int envIdx) {
    SpriteFx fx;
    fx.blend = true;
    drawTopEnvEx(x, y, envIdx, fx);
}

void Renderer::drawTopRim(int x, int y, int edgeMask, bool acid) {
    if (edgeMask <= 0 || edgeMask > 15) return;
    emitProc(x, y, cell16(RIM_CELL_BASE + edgeMask - 1), 1.0f, 0.0f, acid ? 0x0b2b14 : 0x2b1008, 217, 3000, 1); // Phaser crust colour (alpha 0.85)
}

void Renderer::drawTopHudIcon(int x, int y, int hudIdx) {
    emitProc(x + 8, y + 8, cellOf(Assets::HUD_BASE + hudIdx), 1.0f, 0.0f, 0, 255, 20000, 0);
}

void Renderer::drawTopReticle(int x, int y) {
    // Phaser: small gold circle (0xffe066, r=2) with a dark outline
    emitProc(x, y, cellOf(Assets::PROJ_BASE + 1), 1.0f, 0.0f, 0xffe066, 255, 15000, 0);
}

void Renderer::drawTopParticle(int x, int y, bool star, uint32_t rgb24, bool shrink) {
    drawTopParticleEx(x, y, star, rgb24, 255, shrink ? 166 : 256, false);
}

void Renderer::drawTopWeather(int x, int y, int kind) {
    emitProc(x, y, cell16(352 + kind), 1.0f, 0.0f, 0, 128, 14000, 1);
}

void Renderer::drawTopTremorCircle(int x, int y, int scale256) {
    if (scale256 <= 0) return;
    emitProc(x, y, cell16(355), scale256 / 256.0f, 0.0f, 0, 128, 14000, 1);
}

void Renderer::drawTopBlackhole(int x, int y, int scale256) {
    if (scale256 <= 0) return;
    emitProc(x, y, cell16(356), std::max(0.25f, scale256 / 256.0f), 0.0f, 0, 255, 14000, 1);
}

void Renderer::drawTopSlimePuddle(int x, int y, bool fromEnemy) {
    emitProc(x, y, cell16(357), fromEnemy ? 1.6f : 2.0f, 0.0f, 0, 128, 14000, 1); // ~32px diameter for the player
}

void Renderer::drawTopLaserSeg(int x, int y, int16_t angle) {
    emitProc(x, y, cell16(358), 1.0f, angle * BRAD_TO_RAD, 0, 255, 14000, 1);
}

void Renderer::drawTopBeamLine(int x, int y, int16_t angle, uint32_t glowTint24) {
    emitProc(x, y, cell16(366), 1.0f, angle * BRAD_TO_RAD, glowTint24 ? glowTint24 : 0xFFE066, 128, 5000, 2);
    emitProc(x, y, cell16(365), 1.0f, angle * BRAD_TO_RAD, 0, 255, 5001, 2);
}

void Renderer::drawTopLaserFlare(int x, int y) {
    emitProc(x, y, cell16(359), 1.0f, 0.0f, 0, 255, 14000, 1);
}

void Renderer::drawTopMeteor(int x, int y) {
    emitProc(x, y, cell32(P32_METEOR), 1.0f, 0.0f, 0, 255, 14000, 0);
}

void Renderer::drawTopMeteorTrail(int x, int y) {
    emitProc(x - 8, y - 21, cell32(P32_TRAIL), 256.0f / 175.0f, 0.0f, 0, 128, 14000, 0); // ~1.46x (~41px tall diagonal streak)
}

void Renderer::drawTopMeteorRing(int x, int y, int scale256) {
    if (scale256 <= 0) return;
    emitProc(x, y, cell32(P32_RING), std::max(0.25f, scale256 / 256.0f), 0.0f, 0, 128, 14000, 1);
}

void Renderer::drawTopMeteorBlaze(int x, int y, int scale256) {
    if (scale256 <= 0) return;
    emitProc(x, y, cell32(P32_BLAZE), std::max(0.25f, scale256 / 256.0f), 0.0f, 0, 128, 14000, 1);
}

void Renderer::drawTopBubble(int x, int y, int scale256) {
    if (scale256 <= 0) return;
    emitProc(x, y, cell16(363), std::max(0.25f, scale256 / 256.0f), 0.0f, 0, 128, 8500, 0); // behind the trapped enemy / bullet
}

void Renderer::drawTopIceCube(int x, int y, bool boss, bool cracked) {
    const float sc = boss ? 1.5f : 1.0f; // 30px box = 20px x1.5
    emitProc(x, y, cell32(P32_ICE_FILL), sc, 0.0f, 0, 128, 8000, 1);
    emitProc(x, y, cell32(P32_ICE_BORDER), sc, 0.0f, 0, 255, 8001, 1);
    if (cracked) emitProc(x, y, cell32(P32_ICE_CRACK), sc, 0.0f, 0, 255, 8002, 1);
}

void Renderer::drawTopWardRing(int x, int y) {
    emitProc(x, y, cell32(P32_WARD_FILL), 1.0f, 0.0f, 0, 128, 5000, 2); // fill under the player, rim over it
    emitProc(x, y, cell32(P32_WARD_RIM), 1.0f, 0.0f, 0, 255, 11000, 1);
}

void Renderer::drawTopSummonCircle(int x, int y, float radius, int fade256) {
    if (radius < 0.5f || fade256 <= 0) return;
    const float w = radius * 2.0f * 32.0f / SUMMON_TEX_DIAM, h = w * 0.5f; // flat 2:1 floor ellipse (depth < 6000: under the actors)
    const int f = std::min(fade256, 256);
    push(false, cell32(P32_SUMMON_FILL), (float)x, (float)y, w, h, 0.0f, 0x05030c, (217 * f) >> 8, false, false, 5500, 2);
    push(false, cell32(P32_SUMMON_RIM), (float)x, (float)y, w, h, 0.0f, 0x8b5cf6, (255 * f) >> 8, false, false, 5501, 2);
    push(false, cell32(P32_SUMMON_RIM), (float)x, (float)y, w * 0.6f, h * 0.6f, 0.0f, 0x6c5bb3, (230 * f) >> 8, false, false, 5502, 2);
}

void Renderer::drawTopFloorEllipse(float x, float y, float w, float h, uint32_t rgb24, int alpha, int depth) {
    if (alpha <= 0 || w < 1.0f || h < 0.5f) return;
    const float k = 32.0f / SUMMON_TEX_DIAM;
    push(false, cell32(P32_SUMMON_FILL), x, y, w * k, h * k, 0.0f, rgb24, std::min(alpha, 255), false, false, depth, 2);
}

// Elliptical outline built from short flat segments so the line width stays exact at any size
void Renderer::drawTopFloorRing(float x, float y, float w, float h, float thick, uint32_t rgb24, int alpha, int depth) {
    if (alpha <= 0 || w < 2.0f) return;
    const float rx = w * 0.5f, ry = h * 0.5f;
    const int n = std::max(10, std::min(28, (int)(w * 0.4f)));
    for (int i = 0; i < n; i++) {
        const float a0 = 6.28318530718f * i / n, a1 = 6.28318530718f * (i + 1) / n;
        drawTopFloorLine(x + std::cos(a0) * rx, y + std::sin(a0) * ry, x + std::cos(a1) * rx, y + std::sin(a1) * ry, thick, rgb24, alpha, depth);
    }
}

void Renderer::drawTopFloorLine(float x0, float y0, float x1, float y1, float thick, uint32_t rgb24, int alpha, int depth) {
    if (alpha <= 0) return;
    const float dx = x1 - x0, dy = y1 - y0;
    const float len = std::sqrt(dx * dx + dy * dy) + thick * 0.5f; // overlap the joints
    push(false, cell16(SOLID_CELL), (x0 + x1) * 0.5f, (y0 + y1) * 0.5f, len, thick, std::atan2(dy, dx), rgb24, std::min(alpha, 255), false, false, depth, 2);
}

void Renderer::drawTopSlashCircle(int x, int y, int scale256, uint8_t pal, bool large32, uint32_t tint24) {
    if (scale256 <= 0) return;
    bool white = false;
    uint32_t tint = tint24 ? tint24 : palTint(pal, white);
    if (white) tint = 0;
    emitProc(x, y, large32 ? cell32(P32_SLASH_LARGE) : cell16(364), scale256 / 256.0f, 0.0f, tint, 128, 14000, 1);
}

void Renderer::drawSubItemIcon(int x, int y, int itemIconIdx) {
    push(true, cell16(itemIconIdx), (float)x + 8, (float)y + 8, 16, 16, 0.0f, 0, 255, false, false, 0, 1);
}

} // namespace Gfx
