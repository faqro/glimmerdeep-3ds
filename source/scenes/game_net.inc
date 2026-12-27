// Co-op multiplayer of the game scene (included by game_scene.cpp).
//
// Wire-compatible with the Phaser version (GameScene.ts / MultiplayerSystem.ts) through Wiistero, see net/net.hpp:
//   pstate  every 45 ms     the local player (every peer)
//   rsync   every 45 ms     the enemies / enemy projectiles / lock state of the room, sent by the room's authority
//   wsync   every 250 ms    the whole floor (host only); a different `levelIndex` makes a client switch floors
//   attack / interact       discrete events (loot drop + pickup, crate, shop, pillar, enemy_hit, revive, game_over)
// Like the Phaser version there is no global authority: the room authority (the earliest joined player that is up in the room, the host
// first) simulates the room's enemies, the other peers only apply `rsync` and send `enemy_hit` for their own damage.

using NJson = Net::Json;

namespace {

// Capes and hair that trail a skin (CAPED_SKINS in the Phaser data/palettes.ts, systems/CapeSystem.ts). A skin has up to MAX_TRAILS of
// them, drawn in order (later over earlier, all behind the sprite). `widths` are the strip widths in sprite px top-down, `anchor` is the y
// offset from the sprite's centre where the chain hangs.
constexpr int MAX_TRAIL_STRIPS = 6, MAX_TRAILS = 2;
struct TrailStyle {
    uint32_t color, edge, trim, shade;
    int strips;
    int anchor;
    uint8_t widths[MAX_TRAIL_STRIPS];
};
constexpr TrailStyle TRAIL_RAIDER[] = { { 0xc2a173, 0x8f7048, 0x6b5233, 0xa8864f, 4, 3, { 10, 11, 12, 13 } } };
constexpr TrailStyle TRAIL_EMPEROR[] = { { 0xf8fafc, 0xcbd5e1, 0xfbbf24, 0xe2e8f0, 4, 3, { 10, 11, 12, 13 } } };
constexpr TrailStyle TRAIL_DEMONESS[] = { { 0x34304a, 0x34304a, 0x262235, 0x2b2840, 5, -4, { 10, 11, 11, 11, 11, 0 } } };

static int trailsFor(const std::string& skin, const TrailStyle*& out) {
    struct Entry { const char* id; const TrailStyle* t; int n; };
    static const Entry TABLE[] = {
        { "raider", TRAIL_RAIDER, 1 }, { "emperor", TRAIL_EMPEROR, 1 }, { "demoness", TRAIL_DEMONESS, 1 },
    };
    for (const Entry& e : TABLE) {
        if (skin == e.id) {
            out = e.t;
            return e.n;
        }
    }
    out = nullptr;
    return 0;
}

struct RemotePet {
    int idx = -1; // Gfx::SkinArt::PETS index (-1 = this player has none)
    bool active = false, flying = false, left = false;
    float x = 0, y = 0, z = 0, visY = 0; // visY: visual-only vertical offset (snake wriggle)
    int animMs = 0, hopMs = 0, hopCdMs = 0, frame = 0;
    // Cached BFS waypoint of the ground pets (repathed every 150 ms like the summoned skeletons)
    int pathMs = 0, wpX = 0, wpY = 0;
    float pathGoalX = 0, pathGoalY = 0;
    bool pathDirect = false;
};

struct RemotePlayer {
    std::string id, name, paletteId;
    int skin = -1; // Gfx::skinIndexOf(paletteId): the 3DS draws every Phaser skin, it just cannot pick the DLC ones
    const TrailStyle* trails = nullptr; // set for the skins with a cape / hair
    int trailCount = 0;
    bool trailLive = false;
    float trailX[MAX_TRAILS][MAX_TRAIL_STRIPS] = {}, trailY[MAX_TRAILS][MAX_TRAIL_STRIPS] = {};
    RemotePet pet;
    int gx = 0, gy = 0;
    float tx = 0, ty = 0, vx = 0, vy = 0; // last received position / velocity
    float x = 0, y = 0;                   // displayed (smoothed) position
    bool downed = false, dodging = false, flipX = false, placed = false;
    int hp = 16, maxHp = 16;
    int animState = 0; // 0 idle, 1 walk
    int downedTimerMs = 0;
    int hitFlashMs = 0;
    int burnFxMs = 0;
    int cometMs = 0, cometAccumMs = 0; // this player's Tiny Comet dash: a spark trail behind them while it runs
    bool sluggish = false, burning = false, acidBurning = false, giant = false, warded = false, chilled = false;
    bool eyeHeld = false;
    // Their held / timed weapon effects, replayed for show
    PrismBeam prism;              // Prism Wand charge + beam
    int laserMs = 0;              // Haunter's Eye: held while their attacks keep arriving
    int16_t laserAngle = 0, laserRange = 0;
    int echoMs = 0;               // Echo Dagger sonic waves
    int16_t echoX = 0, echoY = 0, echoAngle = 0;
    uint8_t nSkels = 0;           // Black Staff skeletons
    int16_t skTx[MAX_SKELETONS] = {}, skTy[MAX_SKELETONS] = {};
    float skX[MAX_SKELETONS] = {}, skY[MAX_SKELETONS] = {};
    bool skFlip[MAX_SKELETONS] = {};
    uint32_t tint = 0xFFFFFF;
    int64_t lastRecvMs = 0;
    NJson raw;
};

} // namespace

static std::map<std::string, RemotePlayer> s_remote;
static bool s_mp = false;
static uint32_t s_mpFloorSeed = 0;
static int s_mpPstateMs = 0, s_mpRsyncMs = 0, s_mpWsyncMs = 0;
static uint32_t s_netLootSerial = 0;
static int s_netTgtX[MAX_ROOM_ENEMIES], s_netTgtY[MAX_ROOM_ENEMIES];
static bool s_netTgtValid[MAX_ROOM_ENEMIES];
static int s_netSyncedHp[MAX_ROOM_ENEMIES];
static float s_netLastX = 0, s_netLastY = 0;
static bool s_netWasAuthority = true;
static bool s_mpEnding = false;
// Host side: the last state of players that dropped out, by uid, so they get their character back when they rejoin (e.g. after sleep)
static std::map<std::string, std::pair<int, NJson>> s_netDisconnected;
// Client side: the host's `start` arrived after a rejoin; the run is restarted from netUpdate, never from inside the network callback
static bool s_netRestartPending = false;
static bool s_netPortalRequested = false; // host: a teammate took the exit portal
static bool s_netRestartHasRestore = false;
static uint32_t s_netRestartSeed = 0;
static int s_netRestartLevel = 0;
static NJson s_netRestartPlayer;
static int s_netContactCdMs = 0;

static void netResetTargets() {
    for (auto& v : s_netTgtValid) v = false;
    for (auto& v : s_netSyncedHp) v = -1;
}

static void netUpdateRemoteSlashes(int dt);
static void netTickRemoteFx(RemotePlayer& rp, int dt);
static void netUpdateVisualProjectile(Projectile& pr, RoomData& r);
static bool netActive() { return s_mp && Net::g_net.mode != Net::Mode::solo; }
static int64_t netNowMs() { return (int64_t)osGetTime(); }
static float bradToRad(int a) { return (float)(a & (BRAD_FULL - 1)) * (6.2831853f / (float)BRAD_FULL); }
static int radToBrad(double r) {
    int a = (int)(r * ((double)BRAD_FULL / 6.283185307179586));
    return a & (BRAD_FULL - 1);
}
static const char* kNetStatusNames[(int)Data::StatusEffectId::COUNT] = { "moonblessed", "starlit", "featherlight", "warmth", "sparkling", "starward", "vitality",
                                                                          "giant", "burning", "poisoned", "sluggish", "fragile", "blinded", "acid_burning" };
static const char* kNetModifierNames[(int)Data::LevelModifierId::COUNT] = { "none", "lunar_bloom", "mischievous_spirits", "starfall",
                                                                              "enchanted_floors", "greedy_shadows", "sleepy_night", "wild_magic" };

static bool netIsRoomAuthority() {
    if (!netActive()) return true;
    if (s_player.downed) return false;
    if (Net::g_net.mode == Net::Mode::host) return true;
    for (const auto& lp : Net::g_net.players) {
        if (!lp.isHost) continue;
        auto it = s_remote.find(lp.peerId);
        if (it != s_remote.end() && !it->second.downed && it->second.gx == s_player.gx && it->second.gy == s_player.gy) return false;
    }
    const Net::LobbyPlayer* me = Net::g_net.self();
    int64_t bestJoined = me ? me->joinedAt : INT64_MAX;
    const std::string* best = &Net::g_net.localPeerId;
    for (const auto& kv : s_remote) {
        const RemotePlayer& rp = kv.second;
        if (rp.downed || rp.gx != s_player.gx || rp.gy != s_player.gy) continue;
        const Net::LobbyPlayer* lp = Net::g_net.findPlayer(kv.first);
        if (!lp) continue;
        if (lp->joinedAt < bestJoined || (lp->joinedAt == bestJoined && kv.first < *best)) {
            bestJoined = lp->joinedAt;
            best = &kv.first;
        }
    }
    return *best == Net::g_net.localPeerId;
}

static NJson netInteractBase(const char* kind, int gx, int gy) {
    NJson j = NJson::object();
    j.set("peerId", Net::g_net.localPeerId);
    j.set("gx", gx);
    j.set("gy", gy);
    j.set("kind", kind);
    return j;
}

static const char* netLootKindName(LootKind k) {
    switch (k) {
        case LootKind::shard: return "shard";
        case LootKind::item: return "item";
        case LootKind::heart: return "heart";
        case LootKind::chest: return "chest";
    }
    return "shard";
}

static RoomData* netRoomAt(int gx, int gy) {
    if (gx < 0 || gy < 0 || gx >= GRID_SIZE || gy >= GRID_SIZE) return nullptr;
    RoomData& r = s_floor.rooms[gy][gx];
    return r.exists ? &r : nullptr;
}

static EnemySpawn* netFindEnemy(RoomData& r, const std::string& uid) {
    for (int i = 0; i < r.enemyCount; i++) {
        if (uid == r.enemies[i].uid) return &r.enemies[i];
    }
    return nullptr;
}

static LootSpawn* netFindLoot(RoomData& r, const std::string& uid) {
    for (int i = 0; i < r.lootCount; i++) {
        if (uid == r.loot[i].uid) return &r.loot[i];
    }
    return nullptr;
}

// ---------------------------------------------------------------------------------------------
// Loot
// ---------------------------------------------------------------------------------------------
// Gives a freshly created loot entry its Phaser uid and tells the other peers about it (`drop`)
static void netTagLoot(RoomData& r, LootSpawn& l) {
    l.uid[0] = '\0';
    if (!netActive()) return;
    const char* pfx = l.kind == LootKind::shard ? "sh" : l.kind == LootKind::item ? "drop" : l.kind == LootKind::heart ? "ht" : "ch";
    std::snprintf(l.uid, sizeof(l.uid), "%s_%.4s_%u", pfx, Net::g_net.localPeerId.c_str(), (unsigned)++s_netLootSerial);
    Net::g_net.log("send drop %s kind=%s", l.uid, netLootKindName(l.kind));
    NJson j = netInteractBase("drop", r.gx, r.gy);
    j.set("targetId", l.uid);
    j.set("lootKind", netLootKindName(l.kind));
    if (l.itemId) j.set("itemId", l.itemId);
    j.set("amount", (int)l.amount);
    if (l.uses > 0) j.set("uses", (int)l.uses);
    j.set("x", (int)l.x);
    j.set("y", (int)l.y);
    Net::g_net.broadcastInteract(j);
}

// Items held by the other known players (from their last state broadcast)
static int netCountRemoteHeldItems() {
    int n = 0;
    for (const auto& kv : s_remote) {
        for (const NJson& it : kv.second.raw.get("inventory").items()) {
            if (!it.get("id").asString("").empty()) n++;
        }
    }
    return n;
}

static void netOnLootPickup(RoomData& r, const LootSpawn& l) {
    if (!netActive() || !l.uid[0]) return;
    Net::g_net.log("send pickup %s", l.uid);
    NJson j = netInteractBase("pickup", r.gx, r.gy);
    j.set("targetId", l.uid);
    Net::g_net.broadcastInteract(j);
}

static void netAddRemoteLoot(RoomData& r, const std::string& uid, LootKind kind, int x, int y, const std::string& itemId, int amount, int uses) {
    if (uid.empty() || netFindLoot(r, uid)) return;
    const char* itemPtr = nullptr;
    if (!itemId.empty()) {
        InventoryItem it = createItemInstance(itemId.c_str());
        if (it.empty()) return;
        itemPtr = it.id;
    }
    if (kind == LootKind::item && !itemPtr) return;
    int slot = -1;
    for (int i = 0; i < r.lootCount; i++) {
        if (r.loot[i].collected && r.loot[i].kind != LootKind::chest) { slot = i; break; }
    }
    if (slot < 0) {
        if (r.lootCount >= MAX_ROOM_LOOT) return;
        slot = r.lootCount++;
    }
    LootSpawn& l = r.loot[slot];
    l = LootSpawn{};
    l.kind = kind;
    l.x = (int16_t)x;
    l.y = (int16_t)y;
    l.itemId = itemPtr;
    l.amount = (int16_t)amount;
    l.uses = (int16_t)uses;
    std::snprintf(l.uid, sizeof(l.uid), "%s", uid.c_str());
}

static void netMarkLootCollected(RoomData& r, const std::string& uid) {
    if (uid.empty()) return;
    if (LootSpawn* l = netFindLoot(r, uid)) {
        l->collected = true;
        return;
    }
    // Phaser leaves a collected placeholder so a late `drop` of the same uid is ignored
    netAddRemoteLoot(r, uid, LootKind::shard, 0, 0, "", 0, 0);
    if (LootSpawn* l = netFindLoot(r, uid)) l->collected = true;
}

static void netOnCrateBroken(RoomData& r, int cx, int cy) {
    if (!netActive()) return;
    char key[16];
    std::snprintf(key, sizeof(key), "%d,%d", cx / TILE_SIZE, cy / TILE_SIZE);
    NJson j = netInteractBase("crate", r.gx, r.gy);
    j.set("targetId", key);
    Net::g_net.broadcastInteract(j);
}

static void netBreakCrateByKey(RoomData& r, const std::string& key) {
    int tx = 0, ty = 0;
    if (std::sscanf(key.c_str(), "%d,%d", &tx, &ty) != 2) return;
    int idx = crateIndexAt(r, tx, ty);
    if (idx < 0 || (r.brokenCratesMask & (1u << idx))) return;
    r.brokenCratesMask |= (uint16_t)(1u << idx);
    if (&r == &curRoom()) {
        spawnBurst(tx * TILE_SIZE + 8, ty * TILE_SIZE + 8, 0xb08968, 5);
        s_solidRoom = nullptr;
        buildRoomTilemap();
    }
}

static void netOnPuzzle(const RoomData& r, const char* part, int value) {
    if (!netActive()) return;
    NJson j = netInteractBase("puzzle", r.gx, r.gy);
    j.set("targetId", part);
    j.set("uses", value);
    Net::g_net.broadcastInteract(j);
}

static void netOnSecret(const RoomData& r, const char* what) {
    if (!netActive()) return;
    NJson j = netInteractBase("secret", r.gx, r.gy);
    j.set("targetId", what);
    Net::g_net.broadcastInteract(j);
}

// True when this peer times the gusts (the host); it tells the others that room gx, gy is gusting
static bool netHostGust(int gx, int gy) {
    if (Net::g_net.mode != Net::Mode::host) return false;
    Net::g_net.broadcastInteract(netInteractBase("gust", gx, gy));
    return true;
}

// A teammate's puzzle progress. Values are the full state, so a missed step is repaired by the next one.
static void netApplyPuzzle(RoomData& r, const std::string& part, int value) {
    if (r.puzzleSolved) return;
    PuzzleLayout& p = r.puzzle;
    const bool here = &r == &curRoom();
    if (part == "solved") {
        for (int i = 0; i < p.plateCount; i++) p.plates[i].activated = true;
        for (int i = 0; i < p.lightCount; i++) p.lights[i].lit = true;
        markPuzzleSolved(r, "A teammate solved the puzzle!");
    } else if (part == "plates") {
        for (int i = 0; i < p.plateCount; i++) p.plates[i].activated = (value >> (p.plates[i].order - 1)) & 1;
        if (here && value == 0) s_plateHeld = plateAt(p, toInt(s_player.xFx), toInt(s_player.yFx));
    } else if (part == "lights") {
        for (int i = 0; i < p.lightCount; i++) p.lights[i].lit = (value >> (p.lights[i].gy * 3 + p.lights[i].gx)) & 1;
    } else if (part == "simon" && p.simonLen > 0) {
        p.simonProgress = (uint8_t)clampInt(value, 0, p.simonLen - 1);
    } else if (part == "simon_play") {
        if (here) playSimonSequence(r);
        else p.simonProgress = 0;
    }
}

static void netOnShopBuy(RoomData& r, int idx) {
    if (!netActive()) return;
    NJson j = netInteractBase("buy", r.gx, r.gy);
    j.set("uses", idx);
    Net::g_net.broadcastInteract(j);
}

// This peer's player stepped on a spike trap: the others arm the same trap so they see it trigger (their own player takes the damage)
static void netOnSpikeArmed(int idx) {
    if (!netActive()) return;
    RoomData& r = curRoom();
    NJson j = netInteractBase("spike", r.gx, r.gy);
    char key[8];
    std::snprintf(key, sizeof(key), "%d", idx);
    j.set("targetId", key);
    Net::g_net.broadcastInteract(j);
}

// Push-block ids are "b<i>" (or "sb<i>" in secret rooms), tile coordinates in x / y: the same wire format as the Phaser build
static void netBlockId(const RoomData& r, int idx, char* out, size_t cap) {
    std::snprintf(out, cap, "%s%d", r.type == RoomType::secret ? "sb" : "b", idx);
}

static void netOnBlockMoved(int idx, int ntx, int nty) {
    if (!netActive()) return;
    RoomData& r = curRoom();
    NJson j = netInteractBase("block", r.gx, r.gy);
    char key[8];
    netBlockId(r, idx, key, sizeof(key));
    j.set("targetId", key);
    j.set("x", ntx);
    j.set("y", nty);
    Net::g_net.broadcastInteract(j);
}

static void netOnBlocksReset() {
    if (!netActive()) return;
    RoomData& r = curRoom();
    Net::g_net.broadcastInteract(netInteractBase("block_reset", r.gx, r.gy));
}

// ---------------------------------------------------------------------------------------------
// Local player -> pstate
// ---------------------------------------------------------------------------------------------
static const char* netRarityName(Data::Rarity r) {
    switch (r) {
        case Data::Rarity::common: return "common";
        case Data::Rarity::uncommon: return "uncommon";
        case Data::Rarity::rare: return "rare";
        case Data::Rarity::super_rare: return "super_rare";
        default: return "secret";
    }
}

static NJson netItemJson(const InventoryItem& it, int slot) {
    if (it.empty()) return NJson();
    NJson j = NJson::object();
    char inst[40];
    std::snprintf(inst, sizeof(inst), "%s_3ds_%d", it.id, slot);
    j.set("instanceId", inst);
    j.set("id", it.id);
    j.set("name", it.name ? it.name : it.id);
    j.set("category", it.category == ItemCategory::weapon ? "weapon" : it.category == ItemCategory::consumable ? "consumable" : "artifact");
    j.set("rarity", netRarityName(it.rarity));
    j.set("description", it.description ? it.description : "");
    j.set("uses", (int)it.uses);
    j.set("maxUses", (int)it.maxUses);
    j.set("iconKey", it.iconKey ? it.iconKey : "");
    return j;
}

static uint32_t netHashStr(const std::string& s) {
    uint32_t h = 2166136261u;
    for (char c : s) h = (h ^ (uint8_t)c) * 16777619u;
    return h ? h : 1;
}

// Colour of the sprite palettes the renderer tints shots with (Renderer::palTint), as a Phaser tint
static uint32_t netPalColor(uint8_t pal) {
    switch (pal) {
        case 3: return 0xFFC83C;
        case 4: return 0xC08CFF;
        case 5: return 0xA8FF50;
        case 6: return 0xFF47B6;
        case 12: return 0xFF5D8F;
        case 13: return 0x66FFD9;
        case 14: return 0xFFE066;
        case 15: return 0xC084FC;
        default: return 0xFFFFFF;
    }
}

// This player's own shots (every origin: weapons, items), listed in the live pstate so teammates can draw all of them
// The art a shot uses, as the Phaser texture key (some are item icons, stored past the projectile cells)
static int16_t netShotSprite(const std::string& key) {
    const int cell = key.rfind("item_", 0) == 0 ? Assets::findItemIconScan(key) : Assets::findProjSpriteScan(key);
    return (int16_t)(cell - Assets::PROJ_BASE);
}

static void netPutShotLook(NJson& o, const Projectile& pr) {
    const char* tex = "proj_orb";
    if (pr.isBomb) tex = "item_star_bomb";
    else if (pr.projSpriteIdx >= 0 && pr.projSpriteIdx < Gfx::SkinArt::PROJ_KEY_COUNT) tex = Gfx::SkinArt::PROJ_KEYS[pr.projSpriteIdx];
    else if (pr.projSpriteIdx == netShotSprite("item_dream_reaper")) tex = "item_dream_reaper";
    else if (pr.projSpriteIdx == netShotSprite("item_syringe")) tex = "item_syringe";
    o.set("textureKey", tex);
    if (pr.scale256 != 256) o.set("scale", (double)pr.scale256 / 256.0);
    const double spin = pr.boomerang ? 1.1 : (pr.starShatter || pr.isBomb) ? 0.6 : pr.spinQ / 1000.0; // Phaser deg/ms
    if (spin != 0) o.set("spinSpeed", spin);
    if (pr.rotToVel) o.set("rotateToVelocity", true);
}

static void netOrientShot(Projectile& pr, int dtMs) {
    const int spin = pr.spinQ ? pr.spinQ : pr.boomerang ? 1100 : 0; // a locally replayed boomerang carries no spinQ
    if (spin) pr.angle = (int16_t)(pr.angle + (int)((int64_t)spin * dtMs * BRAD_FULL / 360000));
    else if (pr.rotToVel && (pr.vxFx || pr.vyFx)) pr.angle = fxAtan2(pr.vyFx, pr.vxFx);
}

static NJson netBuildOwnShots() {
    NJson shots = NJson::array();
    int n = 0;
    for (auto& pr : s_projs) {
        if (!pr.active || !pr.fromPlayer || pr.visualOnly || pr.netSynced || n >= 24) continue;
        if (!pr.netId) pr.netId = ++s_netProjSerial;
        char uid[32];
        std::snprintf(uid, sizeof(uid), "%.4s_%u", Net::g_net.localPeerId.c_str(), (unsigned)pr.netId);
        NJson o = NJson::object();
        o.set("uid", uid);
        o.set("gx", (int)s_player.gx);
        o.set("gy", (int)s_player.gy);
        o.set("x", toInt(pr.xFx));
        o.set("y", toInt(pr.yFx));
        o.set("vx", (int)((int64_t)pr.vxFx * 60 / FX_ONE));
        o.set("vy", (int)((int64_t)pr.vyFx * 60 / FX_ONE));
        o.set("color", (int)(pr.tint24 ? pr.tint24 : netPalColor(pr.pal)));
        o.set("fromPlayer", true);
        o.set("ownerId", Net::g_net.localPeerId);
        o.set("damage", std::max(1, (int)pr.damage / 4));
        netPutShotLook(o, pr);
        if (pr.isBomb) o.set("starBomb", true);
        shots.push(o);
        n++;
    }
    return shots;
}

static NJson netBuildPlayerState(float vx, float vy, bool withShots = false) {
    NJson j = NJson::object();
    j.set("id", Net::g_net.localPeerId);
    j.set("name", Net::g_net.localName);
    j.set("paletteId", Net::g_net.localPaletteId);
    j.set("petId", NJson());
    j.set("gx", (int)s_player.gx);
    j.set("gy", (int)s_player.gy);
    const double px = (double)s_player.xFx / FX_ONE, py = (double)s_player.yFx / FX_ONE;
    j.set("x", std::round(px * 10.0) / 10.0);
    j.set("y", std::round(py * 10.0) / 10.0);
    j.set("vx", (int)std::lround(vx));
    j.set("vy", (int)std::lround(vy));
    j.set("aimAngle", std::round((double)bradToRad(s_player.aimAngle) * 1000.0) / 1000.0);
    j.set("hp", (int)s_player.hp);
    j.set("maxHp", (int)s_player.maxHp);
    j.set("shield", (int)s_player.shield);
    j.set("stamina", (double)s_player.stamina / 100.0);
    j.set("maxStamina", (double)s_player.maxStamina / 100.0);
    j.set("shards", (int)s_player.shards);
    j.set("downed", s_player.downed);
    j.set("downedTimerMs", s_player.downed ? 20000 : 0);
    j.set("dodging", s_player.dodgeMs > 0);
    j.set("activeSlot", (int)s_player.activeSlot);
    NJson inv = NJson::array();
    for (int i = 0; i < MAX_INV_SLOTS; i++) inv.push(netItemJson(s_player.inventory[i], i));
    j.set("inventory", inv);
    NJson st = NJson::array();
    for (int i = 0; i < (int)Data::StatusEffectId::COUNT; i++) {
        const ActiveStatus& a = s_player.statuses[i];
        if (a.remainingMs <= 0) continue;
        NJson s = NJson::object();
        s.set("id", kNetStatusNames[i]);
        s.set("remainingMs", (int)a.remainingMs);
        s.set("isPositive", a.isPositive);
        st.push(s);
    }
    j.set("statusEffects", st);
    if (s_playerWindSlowMs > 0) j.set("chilled", true);
    j.set("inExitReady", false);
    const bool moving = vx * vx + vy * vy > 25.0f;
    j.set("animState", s_player.downed ? "downed" : s_player.dodgeMs > 0 ? "dodge" : moving ? "walk" : "idle");
    j.set("flipX", s_player.flipX);
    if (withShots) {
        j.set("projectiles", netBuildOwnShots());
        NJson skels = NJson::array(); // flat x, y pairs
        for (const auto& sk : s_skeletons) {
            if (!sk.active) continue;
            skels.push(toInt(sk.xFx));
            skels.push(toInt(sk.yFx));
        }
        j.set("skeletons", skels);
    }
    return j;
}

static void netUpdateVisualProjectile(Projectile& pr, RoomData& r);
static void netApplyPeerProjectiles(const std::string& peer, int gx, int gy, const NJson& list);

static void netApplyPlayerState(const NJson& st, const std::string& peer) {
    const Net::LobbyPlayer* lp = Net::g_net.findPlayer(peer);
    if (!lp || peer == Net::g_net.localPeerId) return;
    RemotePlayer& rp = s_remote[peer];
    rp.id = peer;
    rp.name = lp->name;
    rp.paletteId = lp->paletteId;
    rp.tint = Net::paletteTint(lp->paletteId);
    rp.skin = Gfx::skinIndexOf(lp->paletteId.c_str());
    const TrailStyle* prevTrails = rp.trails;
    rp.trailCount = trailsFor(lp->paletteId, rp.trails);
    if (rp.trails != prevTrails) rp.trailLive = false;
    // Pets are only ever shown, never chosen, on the 3DS
    const std::string petId = st.get("petId").asString("");
    const int petIdx = petId.empty() ? -1 : Gfx::petIndexOf(petId.c_str());
    if (petIdx != rp.pet.idx) {
        rp.pet = RemotePet{};
        rp.pet.idx = petIdx;
    }
    const int gx = (int)st.get("gx").asInt(0), gy = (int)st.get("gy").asInt(0);
    if (gx != rp.gx || gy != rp.gy) {
        rp.nSkels = 0;
        rp.laserMs = rp.echoMs = 0;
        rp.prism.active = false;
    }
    rp.gx = gx;
    rp.gy = gy;
    rp.tx = (float)st.get("x").asNumber(88);
    rp.ty = (float)st.get("y").asNumber(88);
    rp.vx = (float)st.get("vx").asNumber(0);
    rp.vy = (float)st.get("vy").asNumber(0);
    const bool wasDowned = rp.downed;
    rp.downed = st.get("downed").asBool(false);
    rp.dodging = st.get("dodging").asBool(false);
    rp.flipX = st.get("flipX").asBool(false);
    const int prevHp = rp.hp;
    rp.hp = (int)st.get("hp").asInt(16);
    if (rp.placed && !wasDowned && rp.hp < prevHp) rp.hitFlashMs = 120;
    rp.maxHp = (int)st.get("maxHp").asInt(16);
    rp.sluggish = rp.burning = rp.acidBurning = rp.giant = rp.warded = false;
    rp.chilled = st.get("chilled").asBool(false);
    for (const NJson& s : st.get("statusEffects").items()) {
        if (s.get("remainingMs").asNumber(0) <= 0) continue;
        const std::string sid = s.get("id").asString("");
        if (sid == "sluggish") rp.sluggish = true;
        else if (sid == "burning") { rp.burning = true; rp.acidBurning = false; }
        else if (sid == "acid_burning") { rp.acidBurning = true; rp.burning = false; }
        else if (sid == "giant") rp.giant = true;
        else if (sid == "starward") rp.warded = true;
    }
    if (st.has("skeletons")) {
        const auto& sk = st.get("skeletons").items();
        const int n = std::min((int)sk.size() / 2, MAX_SKELETONS);
        for (int i = 0; i < n; i++) {
            rp.skTx[i] = (int16_t)sk[i * 2].asInt(0);
            rp.skTy[i] = (int16_t)sk[i * 2 + 1].asInt(0);
            if (i >= rp.nSkels) {
                rp.skX[i] = rp.skTx[i];
                rp.skY[i] = rp.skTy[i];
            }
        }
        rp.nSkels = (uint8_t)n;
    } else if (rp.gx != s_player.gx || rp.gy != s_player.gy) {
        rp.nSkels = 0;
    }
    rp.downedTimerMs = (int)st.get("downedTimerMs").asInt(0);
    rp.eyeHeld = false;
    {
        const int activeSlot = (int)st.get("activeSlot").asInt(0);
        int slotIdx = 0;
        for (const NJson& it : st.get("inventory").items()) {
            if (slotIdx++ == activeSlot) rp.eyeHeld = it.get("id").asString("") == "wandering_eye";
        }
    }
    rp.animState = st.get("animState").asString("idle") == "walk" ? 1 : 0;
    rp.lastRecvMs = netNowMs();
    if (!rp.placed) {
        rp.x = rp.tx;
        rp.y = rp.ty;
        rp.placed = true;
    }
    // The relayed copy of this state in wsync must not carry the (stale) shot list
    NJson raw = NJson::object();
    for (const auto& m : st.members()) {
        if (m.first != "projectiles") raw.set(m.first, m.second);
    }
    rp.raw = raw;
    if (st.has("projectiles")) netApplyPeerProjectiles(peer, rp.gx, rp.gy, st.get("projectiles"));
}

// ---------------------------------------------------------------------------------------------
// Enemies: hits from non-authority peers, damage redirect, rsync out / in
// ---------------------------------------------------------------------------------------------
// Remaining status durations travel next to an enemy's position (rsync) and next to a follower's hit (enemy_hit). Receivers only ever extend them.
static bool netPutEnemyStatus(NJson& o, const EnemySpawn& e) {
    bool any = false;
    auto put = [&](const char* key, int ms) {
        if (ms <= 0) return;
        o.set(key, ms);
        any = true;
    };
    put("slowedMs", e.slowMs);
    put("burningMs", e.burnMs);
    put("frostSlowMs", e.frostSlowMs);
    put("windSlowMs", e.windSlowMs);
    put("frozenMs", e.frozenMs);
    put("bubbledMs", e.bubbledMs);
    put("timeFrozenMs", e.timeFrozenMs);
    return any;
}

static void netApplyEnemyStatus(EnemySpawn& e, const NJson& s) {
    auto extend = [&](const char* key, int16_t& field) {
        const int v = (int)std::min<int64_t>(s.get(key).asInt(0), 32000);
        if (v > field) field = (int16_t)v;
    };
    extend("slowedMs", e.slowMs);
    extend("burningMs", e.burnMs);
    extend("frostSlowMs", e.frostSlowMs);
    extend("windSlowMs", e.windSlowMs);
    if (e.isBoss) return;
    const int16_t frozenBefore = e.frozenMs;
    extend("frozenMs", e.frozenMs);
    if (e.frozenMs > frozenBefore) e.iceHits = 0;
    extend("bubbledMs", e.bubbledMs);
    extend("timeFrozenMs", e.timeFrozenMs);
}

// A non-simulating peer moved / afflicted an enemy with an item (gravity jar, hourglass, swap orb, whip): the room's simulator applies it
static void netEnemyMove(RoomData& r, EnemySpawn& e, int x, int y) {
    if (!netActive() || !e.uid[0] || netIsRoomAuthority()) return;
    NJson j = netInteractBase("enemy_move", r.gx, r.gy);
    j.set("targetId", e.uid);
    if (x >= 0) j.set("x", x);
    if (y >= 0) j.set("y", y);
    NJson status = NJson::object();
    if (netPutEnemyStatus(status, e)) j.set("status", status);
    Net::g_net.broadcastInteract(j);
}

// A peer that does not simulate the room never lowers enemy HP itself: it shows the hit and asks the room authority to apply the damage.
static bool netRedirectEnemyDamage(RoomData& r, EnemySpawn& e, int dmgQ4, int knockAng) {
    if (!netActive() || !e.uid[0] || netIsRoomAuthority()) return false;
    s_runHurtEnemy = true;
    e.hitFlashMs = 120;
    e.netHitGuardMs = 600;
    g_audio.playSfx(SfxId::hit);
    spawnBurst(e.x, e.y, 0xf49ac1, 4);
    Net::g_net.log("send enemy_hit %s dmg=%d", e.uid, dmgQ4);
    NJson j = netInteractBase("enemy_hit", r.gx, r.gy);
    j.set("targetId", e.uid);
    j.set("uses", (double)dmgQ4 / 4.0);
    // Phaser's `x` is the knockback angle in radians
    if (knockAng >= 0) j.set("x", std::round((double)bradToRad(knockAng) * 1000.0) / 1000.0);
    NJson status = NJson::object();
    if (netPutEnemyStatus(status, e)) j.set("status", status);
    Net::g_net.broadcastInteract(j);
    return true;
}

static void netApplyEnemyHit(const NJson& ev) {
    const int gx = (int)ev.get("gx").asInt(-1), gy = (int)ev.get("gy").asInt(-1);
    RoomData* r = netRoomAt(gx, gy);
    if (!r) return;
    const std::string uid = ev.get("targetId").asString("");
    const int dmgQ4 = std::max(1, (int)std::lround(ev.get("uses").asNumber(1) * 4.0));
    EnemySpawn* e = netFindEnemy(*r, uid);
    Net::g_net.log("enemy_hit %s dmg=%d found=%d auth=%d", uid.c_str(), dmgQ4, e ? e->alive : -1, (int)netIsRoomAuthority());
    if (!e || !e->alive) return;
    if (gx == s_player.gx && gy == s_player.gy) {
        if (netIsRoomAuthority()) {
            netApplyEnemyStatus(*e, ev.get("status"));
            const double angle = ev.get("x").asNumber(10); // builds before this sent a pixel position: ignore those
            damageEnemy(*r, *e, dmgQ4, (int16_t)(std::fabs(angle) <= 6.3 ? radToBrad(angle) : -1));
        }
    } else if (Net::g_net.mode == Net::Mode::host) {
        e->hp = (int16_t)(e->hp - dmgQ4);
        if (e->hp > 0) return;
        e->hp = 0;
        e->alive = false;
        const auto* def = Data::findEnemy(e->defId);
        int baseShard = def ? def->shardDrop : 2;
        int shardAmount = (baseShard > 0) ? scaleShardAmount(baseShard + (s_floor.modifier == Data::LevelModifierId::greedy_shadows ? 1 : 0)) : 0;
        if (shardAmount > 0) enemyAddLoot(*r, LootKind::shard, e->x, e->y, nullptr, shardAmount);
        bool any = false;
        for (int i = 0; i < r->enemyCount; i++) any = any || r->enemies[i].alive;
        if (!any) {
            r->cleared = true;
            if (!(s_floor.levelIndex == 6 && r->type == RoomType::boss)) r->doorsLocked = false;
        }
    }
}

// What only the room's simulator draws of the enemies' attacks (the Phaser GameScene `fx` of rsync): boss beams / arm / thorns / shockwaves, slime puddles
static NJson netBuildBossFx(const RoomData& r) {
    NJson fx = NJson::object();
    const EnemySpawn* boss = nullptr;
    for (int i = 0; i < r.enemyCount; i++) {
        if (r.enemies[i].alive && r.enemies[i].isBoss) { boss = &r.enemies[i]; break; }
    }
    const int bi = boss ? bossIndexOf(*boss) : -1;
    const BossRt& b = s_bs;
    auto rad = [](int a) { return std::round((double)bradToRad(a) * 1000.0) / 1000.0; };
    if (bi == 4 && b.witchState != BBeam::idle) {
        NJson w = NJson::object();
        w.set("s", b.witchState == BBeam::telegraph ? 1 : 2);
        w.set("a", rad((int)(int16_t)(b.witchAngQ8 >> 8)));
        w.set("ex", b.witchEndX);
        w.set("ey", b.witchEndY);
        fx.set("w", w);
    } else if (bi == 5) {
        NJson th = NJson::array(), pu = NJson::array();
        for (const auto& t : b.thorns) {
            if (!t.active) continue;
            NJson o = NJson::array();
            o.push(NJson((int)t.x));
            o.push(NJson((int)t.y));
            o.push(NJson((int)t.timerMs));
            o.push(NJson(t.erupted ? 1 : 0));
            th.push(o);
        }
        for (const auto& p : b.pulses) {
            if (!p.active) continue;
            NJson o = NJson::array();
            o.push(NJson((int)p.x));
            o.push(NJson((int)p.y));
            o.push(NJson((int)(p.radQ8 >> 8)));
            pu.push(o);
        }
        if (th.size() > 0 || pu.size() > 0 || b.tetherMs > 0) {
            NJson h = NJson::object();
            h.set("th", th);
            h.set("pu", pu);
            h.set("te", b.tetherMs > 0 ? 1 : 0);
            h.set("tx", toInt(s_player.xFx));
            h.set("ty", toInt(s_player.yFx));
            fx.set("h", h);
        }
    } else if (bi == 6 && (b.armState != BArm::idle || b.beamState != BBeam::idle)) {
        NJson n = NJson::object();
        n.set("as", (int)b.armState);
        n.set("aa", rad((int)b.armAng));
        n.set("al", b.armLenQ8 >> 8);
        n.set("bs", (int)b.beamState);
        n.set("ba", rad((int)(int16_t)(b.beamAngQ8 >> 8)));
        n.set("ex", b.beamEndX);
        n.set("ey", b.beamEndY);
        fx.set("n", n);
    }
    NJson sp = NJson::array();
    for (const auto& s : s_slimeSplatters) {
        if (!s.active) continue;
        NJson o = NJson::array();
        o.push(NJson((int)s.x));
        o.push(NJson((int)s.y));
        o.push(NJson(s.fromEnemy ? 1 : 0));
        o.push(NJson((int)s.lifeMs));
        sp.push(o);
    }
    if (sp.size() > 0) fx.set("sp", sp);
    return fx;
}

static NJson netBuildRoomSync(RoomData& r) {
    NJson j = NJson::object();
    j.set("gx", (int)r.gx);
    j.set("gy", (int)r.gy);
    j.set("cleared", r.cleared);
    j.set("doorsLocked", r.doorsLocked);
    j.set("bossDefeated", r.bossDefeated);
    NJson en = NJson::array();
    for (int i = 0; i < r.enemyCount; i++) {
        const EnemySpawn& e = r.enemies[i];
        if (!e.alive || !e.uid[0]) continue;
        NJson o = NJson::object();
        o.set("uid", e.uid);
        o.set("x", toInt(e.xFx));
        o.set("y", toInt(e.yFx));
        o.set("vx", (int)(e.velXQ / FX_ONE));
        o.set("vy", (int)(e.velYQ / FX_ONE));
        o.set("hp", (double)e.hp / 4.0);
        o.set("alive", true);
        netPutEnemyStatus(o, e);
        if (!e.isBoss) {
            const auto* tdef = Data::findEnemy(e.defId);
            const uint32_t tn = enemyTintFor(e, tdef ? (int)(tdef - &Data::ENEMIES[0]) : -1);
            if (tn) o.set("tn", (int)tn);
        }
        en.push(o);
    }
    j.set("enemies", en);
    NJson pj = NJson::array();
    int n = 0;
    for (const auto& pr : s_projs) {
        if (!pr.active || pr.fromPlayer || pr.netSynced || n >= 24) continue;
        NJson o = NJson::object();
        char uid[32];
        std::snprintf(uid, sizeof(uid), "%.4s_%u", Net::g_net.localPeerId.c_str(), (unsigned)pr.netId);
        o.set("uid", uid);
        o.set("gx", (int)r.gx);
        o.set("gy", (int)r.gy);
        o.set("x", toInt(pr.xFx));
        o.set("y", toInt(pr.yFx));
        o.set("vx", (int)((int64_t)pr.vxFx * 60 / FX_ONE));
        o.set("vy", (int)((int64_t)pr.vyFx * 60 / FX_ONE));
        o.set("color", (int)(pr.tint24 ? pr.tint24 : 0xffffff));
        o.set("fromPlayer", false);
        o.set("ownerId", "enemy");
        o.set("damage", (int)pr.damage);
        if (pr.burns) o.set("burns", true);
        if (pr.scale256 != 256) o.set("scale", (double)pr.scale256 / 256.0);
        pj.push(o);
        n++;
    }
    j.set("projectiles", pj);
    NJson fx = netBuildBossFx(r);
    if (fx.size() > 0) j.set("fx", fx);
    return j;
}

// The Scan lookup, not the memoised find: that one caches by string address, which a received std::string reuses
static int16_t netProjSpr(const std::string& tex) { return (int16_t)(Assets::findProjSpriteScan(tex) - Assets::PROJ_BASE); }

static void netApplyProjectiles(RoomData& r, const NJson& list) {
    uint32_t seen[24];
    int nSeen = 0;
    for (const NJson& sp : list.items()) {
        if (sp.get("fromPlayer").asBool(false)) continue;
        if ((int)sp.get("gx").asInt(r.gx) != r.gx || (int)sp.get("gy").asInt(r.gy) != r.gy) continue;
        if (sp.get("ownerId").asString("") == Net::g_net.localPeerId) continue;
        const std::string uid = sp.get("uid").asString("");
        uint32_t id = 2166136261u;
        for (char c : uid) id = (id ^ (uint8_t)c) * 16777619u;
        if (nSeen < 24) seen[nSeen++] = id;
        const int x = (int)sp.get("x").asInt(0), y = (int)sp.get("y").asInt(0);
        const int vx = (int)sp.get("vx").asInt(0), vy = (int)sp.get("vy").asInt(0);
        Projectile* found = nullptr;
        for (auto& pr : s_projs) {
            if (pr.active && pr.netSynced && pr.netId == id) { found = &pr; break; }
        }
        if (!found) {
            for (auto& pr : s_projs) {
                if (pr.active) continue;
                pr = Projectile{};
                pr.active = true;
                pr.fromPlayer = false;
                pr.netSynced = true;
                pr.netId = id;
                pr.xFx = toFx(x);
                pr.yFx = toFx(y);
                pr.damage = (int16_t)std::max(1, (int)std::lround(sp.get("damage").asNumber(1)));
                pr.burns = sp.get("burns").asBool(false);
                pr.tint24 = (uint32_t)sp.get("color").asInt(0xffffff);
                const std::string tex = sp.get("textureKey").asString("proj_orb");
                pr.projSpriteIdx = netProjSpr(tex);
                pr.scale256 = (int16_t)std::lround(sp.get("scale").asNumber(1.0) * 256.0);
                pr.rotToVel = sp.get("rotateToVelocity").asBool(false);
                found = &pr;
                break;
            }
            if (found) g_audio.playSfx(SfxId::enemy_shoot);
        }
        if (!found) continue;
        found->netTxFx = toFx(x);
        found->netTyFx = toFx(y);
        found->vxFx = (fx32)(((int64_t)vx * FX_ONE) / 60);
        found->vyFx = (fx32)(((int64_t)vy * FX_ONE) / 60);
        found->lifeMs = 400;
    }
    for (auto& pr : s_projs) {
        if (!pr.active || !pr.netSynced) continue;
        bool listed = false;
        for (int i = 0; i < nSeen; i++) listed = listed || seen[i] == pr.netId;
        if (!listed) pr.active = false;
    }
}

static void netApplyEnemyList(RoomData& r, const NJson& list, bool current, bool detectHits = false) {
    for (int i = 0; i < r.enemyCount; i++) {
        EnemySpawn& e = r.enemies[i];
        // Away from its room a boss is only listed once someone has fought it, and its defeat arrives as bossDefeated
        const bool awayBoss = e.isBoss && !current;
        if (!e.alive && !awayBoss) continue;
        const NJson* es = nullptr;
        for (const NJson& cand : list.items()) {
            if (cand.get("uid").asString() == e.uid) { es = &cand; break; }
        }
        if (!es || !es->get("alive").asBool(true) || es->get("hp").asNumber(1) <= 0) {
            if (awayBoss) continue;
            if (current) spawnBurst(toInt(e.xFx), toInt(e.yFx), 0xffe066, 6);
            e.alive = false;
            e.hp = 0;
            continue;
        }
        const int16_t newHp = (int16_t)std::lround(es->get("hp").asNumber(e.hp / 4.0) * 4.0);
        if (e.isBoss) {
            e.alive = true;
            r.bossFought = true;
        }
        if (detectHits && current) {
            // Compared with the last hp an rsync announced (the slower wsync may have restored an older value in between)
            if (newHp < (s_netSyncedHp[i] >= 0 ? s_netSyncedHp[i] : e.hp)) {
                e.hitFlashMs = 120;
                // The hit this peer dealt itself already played its sound and particles
                if (e.netHitGuardMs <= 0) {
                    g_audio.playSfx(SfxId::hit);
                    spawnBurst(e.x, e.y, 0xf49ac1, 4);
                }
            }
            s_netSyncedHp[i] = newHp;
        }
        e.hp = newHp;
        e.netTint = (uint32_t)es->get("tn").asInt(0);
        netApplyEnemyStatus(e, *es);
        const int x = (int)es->get("x").asInt(e.x), y = (int)es->get("y").asInt(e.y);
        if (current) {
            s_netTgtX[i] = x;
            s_netTgtY[i] = y;
            s_netTgtValid[i] = true;
        } else {
            if (std::abs(x - e.x) > 2 || std::abs(y - e.y) > 2) r.engaged = true;
            e.x = (int16_t)x;
            e.y = (int16_t)y;
            e.xFx = toFx(x);
            e.yFx = toFx(y);
        }
    }
}

static int64_t s_netBossFxAtMs = 0;
static int s_netBossHitCdMs = 0;

static void netClearBossFx() {
    BossRt& b = s_bs;
    b.witchState = BBeam::idle;
    for (auto& t : b.thorns) t.active = false;
    for (auto& p : b.pulses) p.active = false;
    b.tetherMs = 0;
    b.armState = BArm::idle;
    b.armLenQ8 = 0;
    b.beamState = BBeam::idle;
}

// The boss attacks / slime puddles the simulating peer reported: this peer only draws them (bossDrawEffects) and is hurt by them
static void netApplyBossFx(const NJson& fx) {
    BossRt& b = s_bs;
    s_netBossFxAtMs = netNowMs();
    const BThorn oldT[8] = { b.thorns[0], b.thorns[1], b.thorns[2], b.thorns[3], b.thorns[4], b.thorns[5], b.thorns[6], b.thorns[7] };
    const BPulse oldP[4] = { b.pulses[0], b.pulses[1], b.pulses[2], b.pulses[3] };
    netClearBossFx();
    if (fx.has("w")) {
        const NJson& w = fx.get("w");
        b.witchState = w.get("s").asInt(1) == 1 ? BBeam::telegraph : BBeam::sweeping;
        b.witchAngQ8 = (int32_t)(int16_t)radToBrad(w.get("a").asNumber(0)) << 8;
        b.witchEndX = (int)w.get("ex").asInt(0);
        b.witchEndY = (int)w.get("ey").asInt(0);
    }
    if (fx.has("h")) {
        const NJson& h = fx.get("h");
        int n = 0;
        for (const NJson& t : h.get("th").items()) {
            if (n >= 8) break;
            BThorn& th = b.thorns[n++];
            th.active = true;
            th.x = (int16_t)t.at(0).asInt(0);
            th.y = (int16_t)t.at(1).asInt(0);
            th.timerMs = (int16_t)t.at(2).asInt(0);
            th.erupted = t.at(3).asInt(0) != 0;
            th.hit = false;
            for (const auto& o : oldT) {
                if (o.active && o.x == th.x && o.y == th.y) th.hit = o.hit;
            }
        }
        n = 0;
        for (const NJson& p : h.get("pu").items()) {
            if (n >= 4) break;
            BPulse& pu = b.pulses[n++];
            pu.active = true;
            pu.x = (int16_t)p.at(0).asInt(0);
            pu.y = (int16_t)p.at(1).asInt(0);
            pu.radQ8 = (int32_t)(p.at(2).asNumber(0) * 256.0);
            pu.hit = false;
            for (const auto& o : oldP) {
                if (o.active && o.x == pu.x && o.y == pu.y) pu.hit = o.hit;
            }
        }
        b.tetherMs = h.get("te").asInt(0) ? 1 : 0;
        s_netTetherX = (int)h.get("tx").asInt(0);
        s_netTetherY = (int)h.get("ty").asInt(0);
    }
    if (fx.has("n")) {
        const NJson& n = fx.get("n");
        b.armState = (BArm)std::max<int64_t>(0, std::min<int64_t>(3, n.get("as").asInt(0)));
        b.armAng = (int16_t)radToBrad(n.get("aa").asNumber(0));
        b.armLenQ8 = (int)(n.get("al").asNumber(0) * 256.0);
        b.beamState = (BBeam)std::max<int64_t>(0, std::min<int64_t>(2, n.get("bs").asInt(0)));
        b.beamAngQ8 = (int32_t)(int16_t)radToBrad(n.get("ba").asNumber(0)) << 8;
        b.beamEndX = (int)n.get("ex").asInt(0);
        b.beamEndY = (int)n.get("ey").asInt(0);
    }
    for (const NJson& sp : fx.get("sp").items()) {
        const int x = (int)sp.at(0).asInt(0), y = (int)sp.at(1).asInt(0);
        const bool fromEnemy = sp.at(2).asInt(0) != 0;
        bool known = false;
        for (const auto& s : s_slimeSplatters) {
            known = known || (s.active && s.fromEnemy == fromEnemy && std::abs(s.x - x) < 4 && std::abs(s.y - y) < 4);
        }
        if (known) continue;
        spawnSlimeSplatter(x, y, fromEnemy);
        for (auto& s : s_slimeSplatters) {
            if (s.active && s.fromEnemy == fromEnemy && std::abs(s.x - x) < 4 && std::abs(s.y - y) < 4) s.lifeMs = (int16_t)sp.at(3).asInt(s.lifeMs);
        }
    }
}

// Boss beams, thorns and shockwaves also hurt the peers that only draw them (the simulator only checks its own player)
static void netBossFxDamage(const RoomData& r, int dt) {
    if (s_netBossHitCdMs > 0) s_netBossHitCdMs -= dt;
    if (s_player.downed) return;
    const EnemySpawn* boss = nullptr;
    for (int i = 0; i < r.enemyCount; i++) {
        if (r.enemies[i].alive && r.enemies[i].isBoss) { boss = &r.enemies[i]; break; }
    }
    if (!boss) return;
    const auto* bd = Data::findBoss(boss->defId);
    const int dmg = bd ? bossDamageOf(*bd) : 2;
    const BossRt& b = s_bs;
    const float px = (float)toInt(s_player.xFx), py = (float)toInt(s_player.yFx);
    auto segDist = [&](float x0, float y0, float x1, float y1) {
        const float dx = x1 - x0, dy = y1 - y0, l2 = dx * dx + dy * dy;
        const float t = l2 > 0 ? std::min(1.0f, std::max(0.0f, ((px - x0) * dx + (py - y0) * dy) / l2)) : 0.0f;
        return std::hypot(px - (x0 + t * dx), py - (y0 + t * dy));
    };
    const int bi = bossIndexOf(*boss);
    if (bi == 4 && b.witchState == BBeam::sweeping && s_netBossHitCdMs <= 0 && segDist((float)boss->x, (float)boss->y, (float)b.witchEndX, (float)b.witchEndY) < 9) {
        s_netBossHitCdMs = 450;
        damagePlayer(dmg);
    }
    if (bi == 6 && b.beamState == BBeam::sweeping && s_netBossHitCdMs <= 0 && segDist((float)boss->x, (float)boss->y, (float)b.beamEndX, (float)b.beamEndY) < 9) {
        s_netBossHitCdMs = 450;
        const auto& held = s_player.inventory[s_player.activeSlot];
        const bool deflect = hasStatus(s_player, StatusId::starward) || hasArtifact(s_player, "disco_prism") >= 0 ||
                             (!held.empty() && (std::string_view(held.id) == "starcleaver" || std::string_view(held.id) == "astral_greatsword"));
        if (deflect) g_audio.playSfx(SfxId::swing);
        else damagePlayer(2);
    }
    if (bi == 5) {
        BossRt& mb = s_bs;
        for (auto& th : mb.thorns) {
            if (th.active && th.erupted && !th.hit && std::hypot(px - th.x, py - th.y) <= 14) {
                th.hit = true;
                damagePlayer(dmg);
            }
        }
        for (auto& p : mb.pulses) {
            if (p.active && !p.hit && s_player.dodgeMs <= 0 && std::fabs(std::hypot(px - p.x, py - p.y) - (float)(p.radQ8 >> 8)) < 6) {
                p.hit = true;
                damagePlayer(std::max(1, dmg - 1));
            }
        }
    }
}

// Everything the room authority publishes about a room, applied by the other peers
static void netApplyRoomState(RoomData& r, const NJson& s) {
    const bool current = (&r == &curRoom());
    const bool prevLocked = r.doorsLocked;
    const bool prevBoss = r.bossDefeated;
    r.cleared = s.get("cleared").asBool(r.cleared);
    r.doorsLocked = (s_floor.levelIndex == 6 && r.type == RoomType::boss) ? true : s.get("doorsLocked").asBool(r.doorsLocked);
    if (s.has("bossDefeated")) r.bossDefeated = s.get("bossDefeated").asBool(false);
    if (syncAnvilDoors()) {
        s_solidRoom = nullptr;
        buildRoomTilemap();
        redrawSubScreen();
    }
    netApplyEnemyList(r, s.get("enemies"), current, true);
    if (current) {
        if (s.has("projectiles")) netApplyProjectiles(r, s.get("projectiles"));
        netApplyBossFx(s.get("fx"));
        if (prevLocked != r.doorsLocked) {
            if (prevLocked && !r.doorsLocked) g_audio.playSfx(SfxId::unlock);
            s_solidRoom = nullptr;
            buildRoomTilemap();
            redrawSubScreen();
        }
        if (!prevBoss && r.bossDefeated) {
            if (s_floor.levelIndex == 6 && r.type == RoomType::boss) {
                for (int i = 0; i < r.enemyCount; i++) {
                    EnemySpawn& m = r.enemies[i];
                    if (!m.alive) continue;
                    if (!m.isBoss) spawnBurst(m.x, m.y, 0xff8c1a, 5);
                    m.alive = false;
                    m.hp = 0;
                }
                for (auto& ch : s_bs.chunks) ch.active = false;
            }
            if (r.type == RoomType::boss) g_audio.playSfx(SfxId::boss_dead);
            g_audio.stopBossLaughLoop();
            g_audio.setMusicTrack(s_floor.levelIndex == 6 ? MusicTrack::darkcave : MusicTrack::normal);
            redrawSubScreen();
        }
    }
}

// Non-authority peers do not run the enemy AI: they glide the enemies to the last published position and only check contact damage.
static int netUpdateFollowerEnemies(RoomData& r, int dt) {
    int alive = 0;
    s_eTimeMs += (uint32_t)dt; // drives the enemies' walk frames
    const int px = toInt(s_player.xFx), py = toInt(s_player.yFx);
    if (s_netContactCdMs > 0) s_netContactCdMs -= dt;
    for (int i = 0; i < r.enemyCount; i++) {
        EnemySpawn& e = r.enemies[i];
        if (!e.alive) continue;
        alive++;
        if (enemyTickSpawnIn(e, dt)) continue; // this peer's own spawn-in: no gliding, no contact damage
        if (e.hitFlashMs > 0) e.hitFlashMs = (int16_t)std::max(0, e.hitFlashMs - dt);
        if (e.netHitGuardMs > 0) e.netHitGuardMs = (int16_t)std::max(0, e.netHitGuardMs - dt);
        // Status timers follow the last published values (the burning particles come from wUpdateTimers)
        if (e.burnMs > 0) e.burnMs = (int16_t)std::max(0, e.burnMs - dt);
        if (e.windSlowMs > 0) e.windSlowMs = (int16_t)std::max(0, e.windSlowMs - dt);
        if (e.frostSlowMs > 0) e.frostSlowMs = (int16_t)std::max(0, e.frostSlowMs - dt);
        if (e.frozenMs > 0) {
            e.frozenMs = (int16_t)std::max(0, e.frozenMs - dt);
            if (e.frozenMs <= 0) enemyShatterIce(e);
        }
        if (e.bubbledMs > 0) {
            e.bubbledMs = (int16_t)std::max(0, e.bubbledMs - dt);
            if (e.bubbledMs <= 0) enemyPopBubble(e);
        }
        if (e.timeFrozenMs > 0) e.timeFrozenMs = (int16_t)std::max(0, e.timeFrozenMs - dt);
        if (!s_netTgtValid[i]) {
            s_netTgtX[i] = toInt(e.xFx);
            s_netTgtY[i] = toInt(e.yFx);
        }
        const int tx = s_netTgtX[i], ty = s_netTgtY[i];
        const int dx = tx - toInt(e.xFx), dy = ty - toInt(e.yFx);
        if (std::abs(dx) > 48 || std::abs(dy) > 48) {
            e.xFx = toFx(tx);
            e.yFx = toFx(ty);
        } else {
            e.xFx += (fx32)(((int64_t)(toFx(tx) - e.xFx) * 3) / 10);
            e.yFx += (fx32)(((int64_t)(toFx(ty) - e.yFx) * 3) / 10);
        }
        if (dx != 0) e.flipX = dx < 0;
        if (e.slowMs > 0) {
            e.slowMs = (int16_t)std::max(0, e.slowMs - dt);
            if (e.slowMs <= 0) {
                e.slowFxMs = 0;
            } else if (dx != 0 || dy != 0) {
                e.slowFxMs += dt;
                if (e.slowFxMs >= 140) {
                    e.slowFxMs = 0;
                    spawnSlimeDropParticle(e.x, e.y);
                }
            }
        }
        e.x = (int16_t)toInt(e.xFx);
        e.y = (int16_t)toInt(e.yFx);
        const auto* def = Data::findEnemy(e.defId);
        if (!def || e.isBoss || s_player.downed || e.frozenMs > 0 || e.bubbledMs > 0 || e.timeFrozenMs > 0 || std::string_view(e.defId) == "tutorial_dummy") continue;
        if (iDistSq(e.x - px, e.y - py) < 12 * 12 && s_netContactCdMs <= 0 && !hasStatus(s_player, StatusId::giant)) {
            s_netContactCdMs = 400;
            damagePlayer(enemyDamageOf(*def));
        }
    }
    if (netNowMs() - s_netBossFxAtMs > 500) netClearBossFx();
    netBossFxDamage(r, dt);
    return alive;
}

// Projectile owned by another peer's simulation (rsync): extrapolate towards the last reported position and only test the local player
static void netUpdateSyncedProjectile(Projectile& pr, int dt) {
    const fx32 vx = warpVel(pr.vxFx), vy = warpVel(pr.vyFx);
    pr.xFx += vx;
    pr.yFx += vy;
    pr.xFx += (pr.netTxFx - pr.xFx) / 6;
    pr.yFx += (pr.netTyFx - pr.yFx) / 6;
    pr.netTxFx += vx;
    pr.netTyFx += vy;
    const int px = toInt(pr.xFx), py = toInt(pr.yFx);
    if (s_player.downed) return;
    if (iDistSq(toInt(s_player.xFx) - px, toInt(s_player.yFx) - py) < 10 * 10) {
        pr.active = false;
        damagePlayer(pr.damage, false, true);
    }
}

// ---------------------------------------------------------------------------------------------
// Downed players / revives / game over
// ---------------------------------------------------------------------------------------------
// The co-op syringe: heals the first teammate it reaches (their game applies the heal)
static bool netSyringeHit(const Projectile& pr, int healAmount) {
    const int px = toInt(pr.xFx), py = toInt(pr.yFx);
    for (const auto& kv : s_remote) {
        const RemotePlayer& rp = kv.second;
        if (rp.downed || rp.gx != s_player.gx || rp.gy != s_player.gy || iDistSq((int)rp.x - px, (int)rp.y - py) >= 14 * 14) continue;
        NJson j = netInteractBase("heal", s_player.gx, s_player.gy);
        j.set("targetId", kv.first);
        j.set("amount", healAmount);
        Net::g_net.broadcastInteract(j);
        g_audio.playSfx(SfxId::heal);
        spawnBurst((int)rp.x, (int)rp.y, 0x66ffd9, 10);
        char msg[48];
        std::snprintf(msg, sizeof(msg), "Healed %.16s (+%d HP)!", rp.name.c_str(), healAmount);
        showToast(msg, Gfx::COL_MINT);
        return true;
    }
    return false;
}

// The syringe is only thrown when a living teammate shares the room; otherwise it heals its user
static bool netAllyInRoom() {
    if (!netActive()) return false;
    for (const auto& kv : s_remote) {
        if (!kv.second.downed && kv.second.gx == s_player.gx && kv.second.gy == s_player.gy) return true;
    }
    return false;
}

static bool netAnyAllyUp() {
    for (const auto& kv : s_remote) {
        if (!kv.second.downed) return true;
    }
    return false;
}

static void netEndRun(bool victory, bool announce) {
    if (s_mpEnding) return;
    s_mpEnding = true;
    s_runEnding = true;
    if (announce) {
        NJson j = netInteractBase("game_over", s_player.gx, s_player.gy);
        if (victory) j.set("itemId", "credits");
        Net::g_net.broadcastInteract(j);
    }
    g_audio.stopAllGameplayLoops();
    RunResult res{ victory, victory ? 7 : s_floor.levelIndex + 1, s_player.kills, s_player.runElapsedMs, (int)s_totalShards };
    res.levelsCompleted = victory ? 7 : s_floor.levelIndex;
    res.roomsCompleted = s_roomsCompletedPrior + countCompletedRooms(s_floor);
    g_scenes.finishMultiplayerRun(res);
}

static void netDropAllHeldItems() {
    int n = 0;
    for (int i = 0; i < MAX_INV_SLOTS; i++) {
        InventoryItem& it = s_player.inventory[i];
        if (it.empty()) continue;
        const int ox = (n % 2 == 0 ? -1 : 1) * (8 + 4 * n);
        spawnPersistentFloorItem(it.id, toInt(s_player.xFx) + ox, toInt(s_player.yFx) + 10, it.uses);
        it.clear();
        n++;
    }
    redrawSubScreen();
}

// Returns true when the player went down instead of dying (co-op): the run ends only once every player is down
static bool netOnLocalZeroHp() {
    if (!netActive()) return false;
    s_player.hp = 0;
    s_player.hpQuarter = 0;
    // A downed player stops being the room authority, so leaving to spectate would no longer save the room
    if (netIsRoomAuthority()) saveRoomEnemyPositions(curRoom());
    s_player.downed = true;
    s_player.dodgeMs = 0;
    s_player.invulnMs = 0;
    if (!netAnyAllyUp()) {
        netEndRun(false, true);
        return true;
    }
    netDropAllHeldItems();
    g_audio.playSfx(SfxId::player_hurt);
    showToast("You are downed! Wait for a revive!", Gfx::COL_ROSE);
    redrawSubScreen();
    return true;
}

static void netReviveSelf(int hp) {
    s_player.downed = false;
    s_player.hp = (int16_t)std::max(1, std::min((int)s_player.maxHp, hp));
    s_player.hpQuarter = 0;
    s_player.invulnMs = 1500;
    g_audio.playSfx(SfxId::heal);
    spawnBurst(toInt(s_player.xFx), toInt(s_player.yFx), 0x66ffd9, 12);
    showToast("Revived!", Gfx::COL_MINT);
    redrawSubScreen();
}

static RemotePlayer* netLongestDownedAlly() {
    RemotePlayer* best = nullptr;
    for (auto& kv : s_remote) {
        if (kv.second.downed && (!best || kv.second.downedTimerMs < best->downedTimerMs)) best = &kv.second;
    }
    return best;
}

// Revives the ally who has been down the longest (item / pillar / shrine). `all`: Necromancy Altar. Returns false when nobody is down.
static bool netReviveAlly(const char* itemId, int amountHp, bool all) {
    if (!netActive()) return false;
    RemotePlayer* t = netLongestDownedAlly();
    if (!t) return false;
    NJson j = netInteractBase("revive", all ? s_player.gx : t->gx, all ? s_player.gy : t->gy);
    j.set("targetId", all ? std::string("all") : t->id);
    if (amountHp > 0) j.set("amount", amountHp);
    j.set("itemId", itemId);
    Net::g_net.broadcastInteract(j);
    if (all) {
        for (auto& kv : s_remote) kv.second.downed = false;
    } else {
        t->downed = false;
    }
    g_audio.playSfx(SfxId::heal);
    return true;
}

static void netReviveLongestDownedOnBossDefeat() {
    if (!netActive()) return;
    if (s_player.downed) {
        netReviveSelf(std::max(1, s_player.maxHp / 2));
        return;
    }
    RemotePlayer* t = netLongestDownedAlly();
    if (!t) return;
    netReviveAlly("boss_revive", std::max(1, t->maxHp / 2), false);
    showToast("A teammate was ripped from the earth!", Gfx::COL_MINT);
}

// ---------------------------------------------------------------------------------------------
// Events from the other peers
// ---------------------------------------------------------------------------------------------
static void netHandleInteract(const NJson& ev, const std::string& from) {
    (void)from;
    const std::string kind = ev.get("kind").asString("");
    const int gx = (int)ev.get("gx").asInt(-1), gy = (int)ev.get("gy").asInt(-1);
    const std::string target = ev.get("targetId").asString("");
    Net::g_net.log("recv interact %s target=%s room=%d,%d", kind.c_str(), target.c_str(), gx, gy);
    RoomData* r = netRoomAt(gx, gy);
    if (kind == "revive") {
        if ((target == Net::g_net.localPeerId || target == "all") && s_player.downed) netReviveSelf((int)ev.get("amount").asInt(4));
    } else if (kind == "heal") {
        if (target == Net::g_net.localPeerId && !s_player.downed) {
            healHp((int)ev.get("amount").asInt(3));
            g_audio.playSfx(SfxId::heal);
        }
    } else if (kind == "drop" && r) {
        const std::string lk = ev.get("lootKind").asString("item");
        LootKind k = lk == "shard" ? LootKind::shard : lk == "heart" ? LootKind::heart : lk == "chest" ? LootKind::chest : LootKind::item;
        netAddRemoteLoot(*r, target, k, (int)ev.get("x").asInt(88), (int)ev.get("y").asInt(88), ev.get("itemId").asString(""),
                         (int)ev.get("amount").asInt(1), (int)ev.get("uses").asInt(0));
    } else if (kind == "pickup" && r) {
        netMarkLootCollected(*r, target);
    } else if (kind == "pillar_use" && r) {
        const int idx = (int)ev.get("uses").asInt(-1);
        if (idx >= 0 && idx < r->healingPillarCount) {
            r->healingPillars[idx].used = true;
            if (r == &curRoom()) buildRoomTilemap();
        }
    } else if (kind == "portal") {
        // Acted on in netUpdate: the floor must not change from inside the network callback
        if (Net::g_net.mode == Net::Mode::host && r && r->type == RoomType::boss && r->bossDefeated) s_netPortalRequested = true;
    } else if (kind == "anvil_use" && r) {
        r->anvilUsed = true;
    } else if (kind == "buy" && r) {
        const int idx = (int)ev.get("uses").asInt(-1);
        if (idx >= 0 && idx < 3) r->shopStock[idx].sold = true;
        if (r == &curRoom()) redrawSubScreen();
    } else if (kind == "crate" && r) {
        netBreakCrateByKey(*r, target);
    } else if (kind == "spike" && r) {
        const int idx = std::atoi(target.c_str());
        if (r == &curRoom() && idx >= 0 && idx < s_wSpikeCount && s_wSpikes[idx].state == 0) {
            s_wSpikes[idx].state = 1;
            s_wSpikes[idx].standMs = 500;
        }
    } else if (kind == "block" && r) {
        // "b1" / "sb1" -> block index 1
        size_t d = target.find_first_of("0123456789");
        const int idx = d == std::string::npos ? -1 : std::atoi(target.c_str() + d);
        PuzzleLayout& pz = r->puzzle;
        if (idx >= 0 && idx < pz.blockCount && ev.has("x") && ev.has("y")) {
            PuzzleBlock& b = pz.blocks[idx];
            if (r == &curRoom()) s_blockAnim[idx] = { (int16_t)(b.tx * 16 + 8), (int16_t)(b.ty * 16 + 8), 110 };
            b.tx = (int8_t)ev.get("x").asInt(b.tx);
            b.ty = (int8_t)ev.get("y").asInt(b.ty);
            if (r == &curRoom()) checkBlockPuzzleSolved(*r);
        }
    } else if (kind == "puzzle" && r) {
        netApplyPuzzle(*r, target, (int)ev.get("uses").asInt(0));
    } else if (kind == "secret" && r) {
        if (target == "found") {
            r->visited = true;
        } else if (!r->secretRevealed) {
            r->secretRevealed = true;
            if (r == &curRoom()) {
                s_solidRoom = nullptr;
                buildRoomTilemap();
                g_audio.playSfx(SfxId::unlock);
                showToast("Secret passage opened!", Gfx::COL_YELLOW);
            }
        }
        redrawSubScreen();
    } else if (kind == "gust") {
        if (s_floor.levelIndex == 1 && r == &curRoom()) worldApplyWindGust();
    } else if (kind == "block_reset" && r) {
        for (int i = 0; i < r->puzzle.blockCount; i++) {
            r->puzzle.blocks[i].tx = r->puzzle.blocks[i].initialTx;
            r->puzzle.blocks[i].ty = r->puzzle.blocks[i].initialTy;
            s_blockAnim[i].ms = 0;
        }
    } else if (kind == "enemy_hit") {
        netApplyEnemyHit(ev);
    } else if (kind == "enemy_move" && r) {
        if (r == &curRoom() && netIsRoomAuthority()) {
            if (EnemySpawn* e = netFindEnemy(*r, target)) {
                if (e->alive) {
                    if (ev.has("x") && ev.has("y")) {
                        placeEnemy(*e, clampInt((int)ev.get("x").asInt(e->x), 20, std::max(20, r->widthTiles * TILE_SIZE - 20)),
                                   clampInt((int)ev.get("y").asInt(e->y), 20, std::max(20, r->heightTiles * TILE_SIZE - 20)));
                    }
                    netApplyEnemyStatus(*e, ev.get("status"));
                }
            }
        }
    } else if (kind == "game_over") {
        netEndRun(ev.get("itemId").asString("") == "credits", false);
    }
}

static void netChangeFloor(int levelIndex, uint32_t seed) {
    s_floorSerial++;
    s_roomsCompletedPrior += countCompletedRooms(s_floor);
    const int players = std::max(1, (int)Net::g_net.players.size());
    generateFloor(s_floor, levelIndex, seed, players);
    s_mpFloorSeed = seed;
    s_l7GateToastShown = false;
    bossOnNewFloor();
    for (auto& kv : s_remote) kv.second.placed = false;
    s_initialSpawnPending = true;
    if (levelIndex == 6) enterRoomPx(s_floor.startGx, s_floor.startGy, 64, 72);
    else enterRoom(s_floor.startGx, s_floor.startGy, 5, 5);
    initFloorWeather();
    showFloorToast();
}

static void netApplyWorldSync(const NJson& sync) {
    const int level = (int)sync.get("levelIndex").asInt(s_floor.levelIndex);
    if (level != s_floor.levelIndex) {
        netChangeFloor(level, (uint32_t)sync.get("floorSeed").asInt(s_mpFloorSeed));
        return;
    }
    RoomData& cur = curRoom();
    const bool authHere = netIsRoomAuthority();
    for (const NJson& rs : sync.get("roomStates").items()) {
        RoomData* r = netRoomAt((int)rs.get("gx").asInt(-1), (int)rs.get("gy").asInt(-1));
        if (!r) continue;
        const bool current = (r == &cur);
        const bool selfAuth = current && authHere;
        const bool prevLocked = r->doorsLocked, prevSecret = r->secretRevealed, prevBoss = r->bossDefeated;
        r->visited = r->visited || rs.get("visited").asBool(false);
        r->secretRevealed = r->secretRevealed || rs.get("secretRevealed").asBool(false);
        r->puzzleSolved = r->puzzleSolved || rs.get("puzzleSolved").asBool(false);
        r->anvilUsed = r->anvilUsed || rs.get("anvilUsed").asBool(false);
        if (!selfAuth) {
            r->cleared = rs.get("cleared").asBool(r->cleared);
            r->doorsLocked = (s_floor.levelIndex == 6 && r->type == RoomType::boss) ? true : rs.get("doorsLocked").asBool(r->doorsLocked);
            r->bossDefeated = rs.get("bossDefeated").asBool(r->bossDefeated);
        }
        for (const NJson& ck : rs.get("brokenCrates").items()) netBreakCrateByKey(*r, ck.asString());
        const NJson& sold = rs.get("shopSold");
        for (size_t i = 0; i < sold.size() && i < 3; i++) {
            if (sold.at(i).asBool(false)) r->shopStock[i].sold = true;
        }
        if (!selfAuth) {
            const NJson& en = rs.get("enemies");
            netApplyEnemyList(*r, en, current);
        }
        for (const NJson& ls : rs.get("loot").items()) {
            const std::string uid = ls.get("uid").asString("");
            LootSpawn* l = netFindLoot(*r, uid);
            if (l) {
                if (ls.get("collected").asBool(false)) l->collected = true;
            } else if (!ls.get("collected").asBool(false)) {
                const std::string lk = ls.get("kind").asString("item");
                LootKind k = lk == "shard" ? LootKind::shard : lk == "heart" ? LootKind::heart : lk == "chest" ? LootKind::chest : LootKind::item;
                netAddRemoteLoot(*r, uid, k, (int)ls.get("x").asInt(88), (int)ls.get("y").asInt(88), ls.get("itemId").asString(""),
                                 (int)ls.get("amount").asInt(1), (int)ls.get("uses").asInt(0));
            } else {
                netMarkLootCollected(*r, uid);
            }
        }
        if (current && (prevLocked != r->doorsLocked || prevSecret != r->secretRevealed)) {
            if (prevLocked && !r->doorsLocked) g_audio.playSfx(SfxId::unlock);
            s_solidRoom = nullptr;
            buildRoomTilemap();
            redrawSubScreen();
        }
        if (current && r->type == RoomType::boss && !prevBoss && r->bossDefeated) {
            g_audio.playSfx(SfxId::boss_dead);
            g_audio.stopBossLaughLoop();
            g_audio.setMusicTrack(s_floor.levelIndex == 6 ? MusicTrack::darkcave : MusicTrack::normal);
            redrawSubScreen();
        }
    }
    if (syncAnvilDoors()) {
        s_solidRoom = nullptr;
        buildRoomTilemap();
    }
    if (sync.has("projectiles") && (int)sync.get("hostGx").asInt(-1) == cur.gx && (int)sync.get("hostGy").asInt(-1) == cur.gy)
        netApplyProjectiles(cur, sync.get("projectiles"));
    redrawSubScreen();
}

static NJson netBuildWorldSync() {
    NJson j = NJson::object();
    j.set("levelIndex", s_floor.levelIndex);
    j.set("floorSeed", (int64_t)s_mpFloorSeed);
    j.set("modifier", kNetModifierNames[(int)s_floor.modifier]);
    j.set("hostGx", (int)s_player.gx);
    j.set("hostGy", (int)s_player.gy);
    NJson players = NJson::array();
    players.push(netBuildPlayerState(0, 0));
    for (const auto& kv : s_remote) players.push(kv.second.raw);
    j.set("players", players);
    NJson rooms = NJson::array();
    for (int y = 0; y < GRID_SIZE; y++) {
        for (int x = 0; x < GRID_SIZE; x++) {
            RoomData& r = s_floor.rooms[y][x];
            // Rooms only a teammate has fought in are sent too, or everyone else would meet their enemies fresh
            if (!r.exists || (!r.visited && !r.engaged && !r.bossFought)) continue;
            NJson o = NJson::object();
            o.set("gx", x);
            o.set("gy", y);
            o.set("visited", r.visited);
            o.set("cleared", r.cleared);
            o.set("doorsLocked", r.doorsLocked);
            o.set("secretRevealed", r.secretRevealed);
            o.set("bossDefeated", r.bossDefeated);
            o.set("puzzleSolved", r.puzzleSolved);
            o.set("anvilUsed", r.anvilUsed);
            NJson crates = NJson::array();
            forEachRoomCrate(r, [&](int i, int tx, int ty) {
                if (r.brokenCratesMask & (1u << i)) {
                    char key[16];
                    std::snprintf(key, sizeof(key), "%d,%d", tx, ty);
                    crates.push(NJson(key));
                }
                return false;
            });
            o.set("brokenCrates", crates);
            if (r.type == RoomType::merchant) {
                NJson sold = NJson::array();
                for (int i = 0; i < 3; i++) sold.push(NJson((bool)r.shopStock[i].sold));
                o.set("shopSold", sold);
            }
            NJson en = NJson::array();
            for (int i = 0; i < r.enemyCount; i++) {
                const EnemySpawn& e = r.enemies[i];
                if (!r.enemies[i].uid[0]) continue;
                if (e.isBoss && (!r.bossFought || !e.alive)) continue; // an untouched boss would pass for a fought one
                NJson eo = NJson::object();
                eo.set("uid", e.uid);
                eo.set("x", e.alive ? toInt(e.xFx) : (int)e.x);
                eo.set("y", e.alive ? toInt(e.yFx) : (int)e.y);
                eo.set("hp", (double)e.hp / 4.0);
                eo.set("alive", e.alive);
                en.push(eo);
            }
            o.set("enemies", en);
            NJson loot = NJson::array();
            for (int i = 0; i < r.lootCount; i++) {
                const LootSpawn& l = r.loot[i];
                if (!l.uid[0]) continue;
                NJson lo = NJson::object();
                lo.set("uid", l.uid);
                lo.set("kind", netLootKindName(l.kind));
                lo.set("x", (int)l.x);
                lo.set("y", (int)l.y);
                if (l.itemId) lo.set("itemId", l.itemId);
                if (l.uses > 0) lo.set("uses", (int)l.uses);
                lo.set("amount", (int)l.amount);
                lo.set("collected", l.collected);
                loot.push(lo);
            }
            o.set("loot", loot);
            rooms.push(o);
        }
    }
    j.set("roomStates", rooms);
    return j;
}

// ---------------------------------------------------------------------------------------------
// Per frame
// ---------------------------------------------------------------------------------------------
static void gameSceneEnterImpl(bool tutorial, uint32_t seed, int levelIndex, bool multiplayer);

// A character as the host saved it (or as this peer broadcast it) onto the local player
static void netRestorePlayerStats(const NJson& st, PlayerState& p) {
    p.maxHp = (int16_t)clampInt((int)st.get("maxHp").asInt(p.maxHp), 1, 2000);
    p.hp = (int16_t)clampInt((int)st.get("hp").asInt(p.hp), 0, p.maxHp);
    if (st.get("downed").asBool(false)) p.hp = (int16_t)std::max((int)p.hp, p.maxHp / 2);
    p.downed = false;
    p.shield = (int16_t)clampInt((int)st.get("shield").asInt(p.shield), 0, 2000);
    p.maxStamina = (int16_t)clampInt((int)std::lround(st.get("maxStamina").asNumber(p.maxStamina / 100.0) * 100.0), 100, 3000);
    p.stamina = (int16_t)clampInt((int)std::lround(st.get("stamina").asNumber(p.stamina / 100.0) * 100.0), 0, p.maxStamina);
    p.shards = (int16_t)clampInt((int)st.get("shards").asInt(p.shards), 0, 32000);
    p.activeSlot = (int8_t)clampInt((int)st.get("activeSlot").asInt(0), 0, MAX_INV_SLOTS - 1);
    int slot = 0;
    for (const NJson& it : st.get("inventory").items()) {
        if (slot >= MAX_INV_SLOTS) break;
        InventoryItem item = createItemInstance(it.get("id").asString("").c_str());
        if (!item.empty()) item.uses = (int16_t)clampInt((int)it.get("uses").asInt(item.uses), 0, item.maxUses);
        p.inventory[slot++] = item;
    }
    while (slot < MAX_INV_SLOTS) p.inventory[slot++] = InventoryItem{};
    for (auto& s : p.statuses) s.remainingMs = 0;
    p.statusOrderCount = 0;
    for (const NJson& se : st.get("statusEffects").items()) {
        const std::string id = se.get("id").asString("");
        const int ms = (int)se.get("remainingMs").asInt(0);
        if (ms <= 0) continue;
        for (int i = 0; i < (int)Data::StatusEffectId::COUNT; i++) {
            if (id == kNetStatusNames[i]) addStatus(p, (Data::StatusEffectId)i, ms);
        }
    }
}

// Back in the room after the console slept: continue the run on the host's floor with this peer's own character (the host's saved copy when it has one)
static void netRestartAfterRejoin() {
    const PlayerState keep = s_player;
    const int prevLevel = s_floor.levelIndex;
    const uint32_t runStartFrame = s_runStartFrame, totalShards = s_totalShards;
    const int roomsPrior = s_roomsCompletedPrior;
    const bool bought = s_runBought, hurt = s_runHurtEnemy, healed = s_runHealed, skipped = s_runSkippedRoom;
    gameSceneEnterImpl(false, s_netRestartSeed, s_netRestartLevel, true);
    s_runStartFrame = runStartFrame;
    s_totalShards = totalShards;
    s_roomsCompletedPrior = roomsPrior;
    s_runBought = bought;
    s_runHurtEnemy = hurt;
    s_runHealed = healed;
    s_runSkippedRoom = skipped;
    s_player = keep;
    int gx = keep.gx, gy = keep.gy, x = toInt(keep.xFx), y = toInt(keep.yFx);
    bool placed = s_netRestartLevel == prevLevel;
    if (s_netRestartHasRestore) {
        netRestorePlayerStats(s_netRestartPlayer, s_player);
        gx = (int)s_netRestartPlayer.get("gx").asInt(gx);
        gy = (int)s_netRestartPlayer.get("gy").asInt(gy);
        x = (int)s_netRestartPlayer.get("x").asNumber(x);
        y = (int)s_netRestartPlayer.get("y").asNumber(y);
        placed = true;
    }
    s_netRestartHasRestore = false;
    s_netRestartPlayer = NJson();
    s_prevShards = s_player.shards;
    if (placed && gx >= 0 && gx < GRID_SIZE && gy >= 0 && gy < GRID_SIZE && s_floor.rooms[gy][gx].exists) enterRoomPx(gx, gy, x, y);
    else if (s_floor.levelIndex == 6) enterRoomPx(s_floor.startGx, s_floor.startGy, 64, 72);
    else enterRoom(s_floor.startGx, s_floor.startGy, 5, 5);
    showToast("Reconnected to run!", Gfx::COL_MINT);
}

static void netSetupCallbacks() {
    auto& n = Net::g_net;
    n.runActive = true;
    n.onChatMessage = [](const std::string& sender, const std::string& text) {
        char msg[96];
        std::snprintf(msg, sizeof(msg), "%.14s: %.60s", sender.c_str(), text.c_str());
        showToast(msg, Gfx::COL_SKY);
    };
    n.onLobbyUpdate = nullptr;
    n.onGameStart = [](uint32_t seed, int levelIndex, const NJson* restore) {
        if (!Net::g_net.rejoining()) return;
        s_netRestartPending = true;
        s_netRestartSeed = seed;
        s_netRestartLevel = levelIndex;
        s_netRestartHasRestore = restore != nullptr;
        if (restore) s_netRestartPlayer = *restore;
    };
    n.onRejoin = [](bool failed) {
        if (failed) showToast("Reconnect failed - leave and rejoin", Gfx::COL_ROSE);
        else showToast("Reconnecting...", Gfx::COL_YELLOW);
    };
    n.onPlayAgain = nullptr;
    n.onRemotePlayerState = [](const NJson& st, const std::string& peer) { netApplyPlayerState(st, peer); };
    n.onWorldSync = [](const NJson& sync) { netApplyWorldSync(sync); };
    n.onRoomSync = [](const NJson& sync, const std::string&) {
        static int cnt = 0;
        if (++cnt % 200 == 1) Net::g_net.log("recv rsync #%d room=%d,%d enemies=%d projs=%d", cnt, (int)sync.get("gx").asInt(-1), (int)sync.get("gy").asInt(-1), (int)sync.get("enemies").size(), (int)sync.get("projectiles").size());
        RoomData* r = netRoomAt((int)sync.get("gx").asInt(-1), (int)sync.get("gy").asInt(-1));
        if (!r) return;
        if (r == &curRoom() && netIsRoomAuthority()) return;
        netApplyRoomState(*r, sync);
    };
    n.onRemoteAttack = [](const NJson& ev, const std::string& peer) { netReplayRemoteAttack(ev, peer); };
    n.onRemoteInteract = [](const NJson& ev, const std::string& from) { netHandleInteract(ev, from); };
    n.onPeerJoined = [](const std::string& peerId, const Net::LobbyPlayer& info) {
        if (Net::g_net.mode != Net::Mode::host) {
            char msg[64];
            std::snprintf(msg, sizeof(msg), "%.16s joined!", info.name.c_str());
            showToast(msg, Gfx::COL_MINT);
            return;
        }
        // A player coming back (same uid) gets the saved copy of their character; a stale entry of the old connection works as well
        const NJson* restore = nullptr;
        auto saved = s_netDisconnected.find(info.uid);
        if (!info.uid.empty() && saved != s_netDisconnected.end() && saved->second.first == s_floor.levelIndex) restore = &saved->second.second;
        else if (!info.uid.empty()) {
            for (const auto& lp : Net::g_net.players) {
                auto old = s_remote.find(lp.peerId);
                if (lp.uid == info.uid && lp.peerId != peerId && old != s_remote.end() && old->second.raw.isObject()) restore = &old->second.raw;
            }
        }
        char msg[64];
        std::snprintf(msg, sizeof(msg), "%.16s %s!", info.name.c_str(), restore ? "reconnected" : "joined");
        showToast(msg, Gfx::COL_MINT);
        Net::g_net.sendStartToPeer(peerId, s_mpFloorSeed, s_floor.levelIndex, restore);
        if (saved != s_netDisconnected.end()) s_netDisconnected.erase(saved);
    };
    n.onPeerLeft = [](const std::string& peerId, const Net::LobbyPlayer* leaving) {
        auto rp = s_remote.find(peerId);
        if (rp != s_remote.end() && leaving && !leaving->uid.empty() && rp->second.raw.isObject()) {
            bool rejoined = false;
            for (const auto& lp : Net::g_net.players) rejoined = rejoined || (lp.uid == leaving->uid && lp.peerId != peerId);
            if (!rejoined) {
                if (s_netDisconnected.size() >= 8) s_netDisconnected.clear();
                s_netDisconnected[leaving->uid] = { s_floor.levelIndex, rp->second.raw };
            }
        }
        s_remote.erase(peerId);
        char msg[64];
        std::snprintf(msg, sizeof(msg), "%.16s disconnected", leaving ? leaving->name.c_str() : "A player");
        showToast(msg, Gfx::COL_ROSE);
    };
    n.onHostMigrated = [](const std::string&, bool local) {
        s_mpWsyncMs = 250;
        showToast(local ? "Host disconnected! You are now Host" : "Host migrated", Gfx::COL_YELLOW);
    };
    n.onConnectionError = [](const std::string& m) { showToast(m.c_str(), Gfx::COL_ROSE); };
}

// ---------------------------------------------------------------------------------------------
// Teammates' pets (visual only): Phaser GameScene.updateSinglePet; the ground pets follow the skeletons' BFS waypoints (skWaypoint)
// ---------------------------------------------------------------------------------------------
static bool netPetOverFloor(const RoomData& r, float x, float y) {
    const int W = r.widthTiles * TILE_SIZE, H = r.heightTiles * TILE_SIZE;
    if (x < 18 || x > W - 18 || y < 18 || y > H - 18) return false;
    return !wSolidMargin(r, (int)x, (int)y, 9);
}

static void netPetMove(RemotePet& p, float tx, float ty, float step) {
    const float dx = tx - p.x, dy = ty - p.y, d = std::hypot(dx, dy);
    if (d < 0.001f) return;
    if (std::fabs(dx / d) > 0.15f) p.left = dx < 0;
    const float k = std::min(step, d) / d;
    p.x += dx * k;
    p.y += dy * k;
}

// Next point of the path to (goalX, goalY): the goal itself on a clear line, else the BFS waypoint
static void netPetWaypoint(const RoomData& r, RemotePet& p, int dtMs, float goalX, float goalY, float& wx, float& wy) {
    p.pathMs -= dtMs;
    const bool reached = !p.pathDirect && std::hypot(p.wpX - p.x, p.wpY - p.y) < 2.0f;
    if (p.pathMs <= 0 || reached || std::fabs(p.pathGoalX - goalX) > 12 || std::fabs(p.pathGoalY - goalY) > 12) {
        p.pathMs = 150;
        p.pathGoalX = goalX;
        p.pathGoalY = goalY;
        int ox, oy;
        p.pathDirect = skWaypoint(r, (int)p.x, (int)p.y, (int)goalX, (int)goalY, ox, oy);
        p.wpX = ox;
        p.wpY = oy;
    }
    wx = p.pathDirect ? goalX : (float)p.wpX;
    wy = p.pathDirect ? goalY : (float)p.wpY;
}

static void netUpdatePet(const RoomData& r, RemotePlayer& owner, int dtMs, float timeMs) {
    RemotePet& p = owner.pet;
    const Gfx::SkinArt::PetDef& def = Gfx::SkinArt::PETS[p.idx];
    using PS = Gfx::SkinArt::PetStyle;
    const float W = (float)(r.widthTiles * TILE_SIZE), H = (float)(r.heightTiles * TILE_SIZE);
    auto clampf = [](float v, float lo, float hi) { return std::min(hi, std::max(lo, v)); };
    if (!p.active) {
        p.active = true;
        p.x = clampf(owner.x - 14, 22, std::max(22.0f, W - 22));
        p.y = clampf(owner.y + 6, 22, std::max(22.0f, H - 22));
        p.z = def.style == PS::float_ ? 5.0f : 0.0f;
    }
    const float dt = (float)dtMs / 1000.0f;
    const float targetX = clampf(owner.x + (owner.flipX ? 16 : -16), 22, std::max(22.0f, W - 22));
    const float targetY = clampf(owner.y + 6, 22, std::max(22.0f, H - 22));
    const bool ground = def.style == PS::cat || def.style == PS::dog || def.style == PS::hop || def.style == PS::crawl || def.style == PS::slither;
    float safeX = targetX, safeY = targetY;
    bool hasSafe = true;
    if (ground && !netPetOverFloor(r, safeX, safeY)) {
        if (netPetOverFloor(r, owner.x, owner.y)) {
            safeX = owner.x;
            safeY = owner.y;
        } else {
            hasSafe = false;
        }
    }
    // Pets never teleport to a distant owner; they are placed beside the owner on room entry or respawn.
    const float dist = std::hypot(p.x - safeX, p.y - safeY);
    const float speed = (float)def.speed;
    int frame = 0;
    p.visY = 0;
    if (def.style == PS::bird) {
        const bool shouldFly = !netPetOverFloor(r, p.x, p.y) || dist > 26 || (p.flying && dist > 9);
        p.flying = shouldFly;
        if (shouldFly) {
            const float targetZ = 7 + std::sin(timeMs * 0.009f) * 1.6f;
            p.z += (targetZ - p.z) * std::min(1.0f, dt * 10);
            if (dist > 3) netPetMove(p, targetX, targetY, std::min(dist, std::min(speed, 44 + dist * 1.7f) * dt));
            p.animMs += dtMs;
            frame = (p.animMs / 110) % 2 == 0 ? 1 : 2;
        } else {
            p.z += (0 - p.z) * std::min(1.0f, dt * 12);
            if (p.z < 0.3f) p.z = 0;
        }
    } else if (def.style == PS::float_) {
        p.z = 5 + std::sin(timeMs * 0.005f + p.x * 0.05f) * 2;
        if (dist > 8) netPetMove(p, targetX, targetY, std::min(dist, std::min(speed, 34 + dist * 1.4f) * dt));
        p.animMs += dtMs;
        frame = (p.animMs / 220) % 3;
    } else if (def.style == PS::hop) {
        if (p.hopMs > 0) {
            p.hopMs = std::max(0, p.hopMs - dtMs);
            const float progress = 1.0f - (float)p.hopMs / 260.0f;
            p.z = std::sin(progress * 3.14159265f) * 6;
            if (hasSafe) {
                float wx, wy;
                netPetWaypoint(r, p, dtMs, safeX, safeY, wx, wy);
                if (std::hypot(wx - p.x, wy - p.y) > 2) netPetMove(p, wx, wy, speed * dt);
            }
            frame = progress < 0.75f ? 1 : 2;
        } else {
            p.z = 0;
            p.hopCdMs = std::max(0, p.hopCdMs - dtMs);
            if (dist > 14 && p.hopCdMs <= 0) {
                p.hopMs = 260;
                p.hopCdMs = 170;
            }
        }
    } else {
        const bool cat = def.style == PS::cat, crawl = def.style == PS::crawl, slither = def.style == PS::slither;
        if (dist > 10 && hasSafe) {
            float wx, wy;
            netPetWaypoint(r, p, dtMs, safeX, safeY, wx, wy);
            if (std::hypot(wx - p.x, wy - p.y) > 1) netPetMove(p, wx, wy, (crawl ? speed : std::min(speed, 32 + dist * 1.6f)) * dt);
            p.animMs += dtMs;
            if (slither) {
                frame = (p.animMs / 170) % 3;
                p.z = 0;
                p.visY = std::sin(timeMs * 0.014f) * 1.2f;
            } else {
                frame = (p.animMs / (cat ? 120 : crawl ? 700 : 155)) % 2 == 0 ? 1 : 2;
                p.z = crawl ? 0.0f : std::fabs(std::sin(timeMs * (cat ? 0.016f : 0.012f))) * 1.4f;
            }
        } else {
            p.z = 0;
        }
    }
    p.frame = frame;
}

// Phaser CapeSystem.step: chains of strips hung from the shoulders (or the head, for hair), each easing towards the one above it
// (frame-rate independent)
static void netStepCape(RemotePlayer& rp, int dt) {
    if (!rp.trails || rp.gx != s_player.gx || rp.gy != s_player.gy) {
        rp.trailLive = false;
        return;
    }
    const float s = rp.giant && !rp.downed ? 474.0f / 256.0f : 1.0f; // the sprite's scale (Phaser setScale(1.85) when giant)
    const float ax = rp.x;
    bool reset = !rp.trailLive;
    for (int t = 0; t < rp.trailCount && !reset; t++) {
        const float ay = rp.y + (float)rp.trails[t].anchor * s;
        reset = std::hypot(rp.trailX[t][0] - ax, rp.trailY[t][0] - ay) > 28.0f;
    }
    const float k = 1.0f - std::exp(-(float)std::min(64, dt) * 0.036f);
    for (int t = 0; t < rp.trailCount; t++) {
        const int strips = rp.trails[t].strips;
        float* cx = rp.trailX[t];
        float* cy = rp.trailY[t];
        const float ay = rp.y + (float)rp.trails[t].anchor * s;
        const float seg = (rp.trails[t].anchor > 0 ? 1.25f : 2.0f) * s; // capes hang shorter than hair
        if (reset) {
            for (int i = 0; i < strips; i++) {
                cx[i] = ax;
                cy[i] = ay + (float)i * seg;
            }
        }
        cx[0] = ax;
        cy[0] = ay;
        for (int i = 1; i < strips; i++) {
            const float px = cx[i - 1], py = cy[i - 1];
            float x = cx[i] + (px - cx[i]) * k;
            float y = cy[i] + (py + seg - cy[i]) * k;
            cx[i] = std::min(px + 5.0f * s, std::max(px - 5.0f * s, x));
            cy[i] = std::min(py + 1.7f * seg, std::max(py + 0.5f * seg, y));
        }
    }
    rp.trailLive = true;
}

static void netUpdate(int dt) {
    if (s_netRestartPending) {
        s_netRestartPending = false;
        if (netActive()) netRestartAfterRejoin();
        return;
    }
    if (!netActive()) {
        s_netFollowerView = false;
        return;
    }
    if (s_netPortalRequested) {
        s_netPortalRequested = false;
        const RoomData& boss = s_floor.rooms[s_floor.bossGy][s_floor.bossGx];
        if (!s_mpEnding && boss.bossDefeated && netLivingPlayersIn(s_floor.bossGx, s_floor.bossGy)) {
            g_audio.playSfx(SfxId::unlock);
            advanceFloor();
            return;
        }
    }
    netUpdateRemoteSlashes(dt);
    for (auto& cb : s_netCbSteps) {
        if (!cb.active) continue;
        if (cb.lifeMs > 0) {
            if ((cb.lifeMs -= dt) <= 0) cb.active = false;
        } else if ((cb.delayMs -= dt) <= 0) {
            cb.lifeMs = 280;
        }
    }
    for (auto it = s_remote.begin(); it != s_remote.end();) {
        if (!Net::g_net.findPlayer(it->first)) it = s_remote.erase(it);
        else ++it;
    }
    const int64_t now = netNowMs();
    for (auto& kv : s_remote) {
        RemotePlayer& rp = kv.second;
        if (rp.hitFlashMs > 0) rp.hitFlashMs = std::max(0, rp.hitFlashMs - dt);
        if ((rp.burning || rp.acidBurning) && !rp.downed && rp.gx == s_player.gx && rp.gy == s_player.gy) {
            rp.burnFxMs += dt;
            if (rp.burnFxMs >= 85) {
                rp.burnFxMs = 0;
                spawnFireParticles((int)std::lround(rp.x), (int)std::lround(rp.y), 2, rp.acidBurning);
            }
        } else {
            rp.burnFxMs = 0;
        }
        if (rp.cometMs > 0) {
            rp.cometMs -= dt;
            rp.cometAccumMs += dt;
            while (rp.cometAccumMs >= 20) {
                rp.cometAccumMs -= 20;
                if (rp.gx != s_player.gx || rp.gy != s_player.gy) continue;
                for (auto& cn : s_cometNodes) {
                    if (cn.active) continue;
                    // hitMask all set: the trail of a teammate's comet is only shown
                    cn = { true, (int16_t)std::lround(rp.x), (int16_t)std::lround(rp.y), 1100, 0xFFFFFFFFu };
                    break;
                }
            }
        }
        const float lead = std::min(0.08f, std::max(0.0f, (float)(now - rp.lastRecvMs) / 1000.0f));
        const float px = rp.tx + rp.vx * lead, py = rp.ty + rp.vy * lead;
        const float dist = std::hypot(rp.x - px, rp.y - py);
        if (dist > 48.0f) {
            rp.x = px;
            rp.y = py;
            rp.pet.active = false; // the owner jumped (respawn): the pet is placed beside them again
        } else if (dist > 0.15f) {
            const float f = 1.0f - std::exp(-(float)dt * 0.022f);
            rp.x += (px - rp.x) * f;
            rp.y += (py - rp.y) * f;
        }
        netStepCape(rp, dt);
        if (rp.gx == s_player.gx && rp.gy == s_player.gy) netTickRemoteFx(rp, dt);
        if (rp.pet.idx >= 0 && rp.placed && rp.gx == s_player.gx && rp.gy == s_player.gy) netUpdatePet(curRoom(), rp, dt, (float)now);
        else rp.pet.active = false;
    }

    const bool auth = netIsRoomAuthority();
    s_netFollowerView = !auth;
    if (auth && !s_netWasAuthority) {
        netClearBossFx();
        for (auto& pr : s_projs) {
            if (pr.active && pr.netSynced) pr.active = false;
        }
    }
    if (!auth && s_netWasAuthority) netResetTargets();
    s_netWasAuthority = auth;

    s_mpPstateMs += dt;
    if (s_mpPstateMs >= 45) {
        const float dtSec = (float)s_mpPstateMs / 1000.0f;
        s_mpPstateMs = 0;
        const float x = (float)s_player.xFx / FX_ONE, y = (float)s_player.yFx / FX_ONE;
        float vx = (x - s_netLastX) / dtSec, vy = (y - s_netLastY) / dtSec;
        if (std::fabs(vx) > 400 || std::fabs(vy) > 400) vx = vy = 0; // room change / teleport
        s_netLastX = x;
        s_netLastY = y;
        Net::g_net.broadcastPlayerState(netBuildPlayerState(vx, vy, true));
        if (auth) Net::g_net.broadcastRoomSync(netBuildRoomSync(curRoom()));
    }
    s_mpWsyncMs += dt;
    if (s_mpWsyncMs >= 250 && Net::g_net.mode == Net::Mode::host) {
        s_mpWsyncMs = 0;
        Net::g_net.broadcastWorldSync(netBuildWorldSync());
    }
}

// Runs instead of the normal frame while the local player is downed. Returns true when the frame is consumed.
static bool netDownedFrame(int dt) {
    if (!netActive() || !s_player.downed) return false;
    if (s_toastMs > 0) s_toastMs -= dt;
    if (s_playerHitFlashMs > 0) s_playerHitFlashMs -= dt;
    for (auto& pt : s_parts) {
        if (!pt.active) continue;
        pt.lifeMs -= warpDt(dt);
        if (pt.lifeMs <= 0) { pt.active = false; continue; }
        pt.xFx += warpVel(pt.vxFx);
        pt.yFx += warpVel(pt.vyFx);
    }
    if (!netAnyAllyUp()) {
        netEndRun(false, true);
        return true;
    }
    RoomData& r = curRoom();
    // Everything already in flight keeps playing, and the room's enemies keep following the authority
    worldUpdateWeather(warpDt(dt)); // a downed host still times everyone's gusts
    wUpdateTimers(r);
    if (s_timeWarpMs > 0) s_timeWarpMs = std::max(0, s_timeWarpMs - dt);
    const int pdt = warpDt(dt);
    for (auto& pr : s_projs) {
        if (!pr.active) continue;
        pr.lifeMs -= pdt;
        if (pr.lifeMs <= 0) { pr.active = false; continue; }
        if (pr.visualOnly) netUpdateVisualProjectile(pr, r);
        else if (pr.netSynced) netUpdateSyncedProjectile(pr, pdt);
        else pr.active = false; // simulated by this peer while it was still up
    }
    netUpdateFollowerEnemies(r, pdt);
    return true;
}

// The trails are drawn just behind the player sprite (same layer, one depth step lower, later trails over earlier ones through the draw
// order): outlines of every strip first, then the strips
static void netDrawCape(const RemotePlayer& rp, int camX, int camY, int64_t nowMs) {
    const float s = rp.giant && !rp.downed ? 474.0f / 256.0f : 1.0f;
    const float sway = (float)std::sin((double)nowMs * 0.006) * 0.5f * s;
    const int sx = (int)std::lround(rp.x) - camX, sy = (int)std::lround(rp.y) - camY;
    const int depth = 6000 + sy + camY + 6 - 1;
    const int prio = Gfx::g_renderer.wallPrio(sx, sy);
    auto rect = [&](int x, int y, int w, int hh, uint32_t rgb) {
        Gfx::g_renderer.drawTopSolid((float)(x - camX) + (float)w * 0.5f, (float)(y - camY) + (float)hh * 0.5f, (float)w, (float)hh, rgb, 255, depth, 0, false, prio);
    };
    for (int t = 0; t < rp.trailCount; t++) {
        const TrailStyle& st = rp.trails[t];
        const int n = st.strips;
        const int h = (int)std::ceil((st.anchor > 0 ? 1.25f : 2.0f) * s * 1.5f);
        int rx[MAX_TRAIL_STRIPS], ry[MAX_TRAIL_STRIPS], rw[MAX_TRAIL_STRIPS];
        for (int i = 0; i < n; i++) {
            rw[i] = (int)std::floor((float)st.widths[i] * s + 0.5f);
            rx[i] = (int)std::floor(rp.trailX[t][i] + sway * ((float)i / (float)(n - 1)) - (float)st.widths[i] * s * 0.5f + 0.5f);
            ry[i] = (int)std::floor(rp.trailY[t][i] + 0.5f);
        }
        for (int i = 0; i < n; i++) rect(rx[i] - 1, ry[i], rw[i] + 2, h, 0x100d24);
        for (int i = 0; i < n; i++) {
            const bool last = i == n - 1;
            rect(rx[i], ry[i], rw[i], h, last ? st.trim : st.color);
            if (!last) rect(rx[i] + (int)std::floor((float)rw[i] * 0.5f + 0.5f) - 1, ry[i], 2, h, st.shade);
            rect(rx[i], ry[i], 1, h, st.edge);
            rect(rx[i] + rw[i] - 1, ry[i], 1, h, st.edge);
        }
    }
}

// The Flames skin's fire (systems/FlameSystem.ts): nine tongues behind the player rising past the head, four small licks over the body.
// layer 0 = back (one depth step behind the sprite), 1 = front (one in front, alpha 0.9)
static void netDrawFlames(const RemotePlayer& rp, int camX, int camY, int64_t nowMs, int layer) {
    static constexpr float BACK_X[9] = { -8, -6, -4, -2, 0, 2, 4, 6, 8 }, BACK_H[9] = { 8, 11, 14, 17, 18, 17, 14, 11, 8 };
    static constexpr float FRONT_X[4] = { -6, -3, 3, 6 }, FRONT_H[4] = { 5, 7, 7, 5 };
    static constexpr uint32_t BACK_COL[3] = { 0xdc2626, 0xf97316, 0xfbbf24 }, FRONT_COL[3] = { 0xf97316, 0xfbbf24, 0xfff7c2 };
    const float s = rp.giant && !rp.downed ? 474.0f / 256.0f : 1.0f;
    const double t = (double)nowMs;
    const int cx = (int)std::lround(rp.x) - camX, cy = (int)std::lround(rp.y) - camY;
    const int depth = 6000 + cy + camY + 6 + (layer ? 1 : -1);
    const int alpha = layer ? 230 : 255;
    const int prio = Gfx::g_renderer.wallPrio(cx, cy);
    auto jsRound = [](float v) { return (int)std::floor(v + 0.5f); };
    auto tongue = [&](float x, float baseY, float h, float widthScale, const uint32_t* cols) {
        const int px = std::max(1, jsRound(widthScale));
        auto bar = [&](int w, float from, float to, uint32_t color) {
            const int bw = w * px, bh = std::max(1, jsRound(to - from));
            const int rx = jsRound(x - (float)bw * 0.5f), ry = jsRound(baseY - to);
            Gfx::g_renderer.drawTopSolid((float)rx + (float)bw * 0.5f, (float)ry + (float)bh * 0.5f, (float)bw, (float)bh, color, alpha, depth, 0, false, prio);
        };
        bar(3, 0, h * 0.55f, cols[0]);
        bar(2, h * 0.55f, h * 0.82f, cols[0]);
        bar(1, h * 0.82f, h, cols[0]);
        bar(2, 0, h * 0.4f, cols[1]);
        bar(1, h * 0.4f, h * 0.65f, cols[1]);
        bar(1, 0, h * 0.28f, cols[2]);
    };
    if (layer == 0) {
        for (int i = 0; i < 9; i++) {
            const double phase = i * 1.7;
            const double flick = std::sin(t * 0.011 + phase) * 0.6 + std::sin(t * 0.0173 + phase * 1.3) * 0.4;
            const float h = std::max(4.0f, BACK_H[i] + (float)flick * 4.0f);
            const float sway = (float)(std::sin(t * 0.008 + phase) * 1.3);
            tongue((float)cx + (BACK_X[i] + sway) * s, (float)cy + 7.0f * s, h * s, s, BACK_COL);
        }
    } else {
        for (int i = 0; i < 4; i++) {
            const double phase = 3 + i * 2.3;
            const double flick = std::sin(t * 0.014 + phase) * 0.6 + std::sin(t * 0.021 + phase * 1.1) * 0.4;
            const float h = std::max(2.0f, FRONT_H[i] + (float)flick * 3.0f);
            tongue((float)cx + FRONT_X[i] * s, (float)cy + 9.0f * s, h * s, s * 0.7f, FRONT_COL);
        }
    }
}

static void netDrawRemotePlayers(int camX, int camY, uint32_t restoreTint) {
    if (!netActive()) return;
    const int64_t now = netNowMs();
    for (auto& kv : s_remote) {
        const RemotePlayer& rp = kv.second;
        if (rp.gx != s_player.gx || rp.gy != s_player.gy) continue;
        int frame;
        if (rp.downed) frame = 5;
        else if (rp.dodging) frame = 4;
        else if (rp.animState == 1) frame = (now / 160) % 2 == 0 ? 2 : 3;
        else frame = (int)((now / 380) % 2);
        const bool useSkin = rp.skin >= 0;
        static const int FLAMES_SKIN = Gfx::skinIndexOf("flames");
        const bool flames = useSkin && rp.skin == FLAMES_SKIN && !rp.downed;
        if (rp.trails && rp.trailLive && !rp.downed && useSkin) netDrawCape(rp, camX, camY, (int64_t)s_fxClockMs);
        if (flames) netDrawFlames(rp, camX, camY, (int64_t)s_fxClockMs, 0);
        // Same status colours, in the same order, as the local player's; otherwise the player's own tint
        const uint32_t statusTint = rp.downed ? 0 : rp.acidBurning ? 0xc3f58a : rp.burning ? 0xffbe85 : rp.chilled ? 0x7dd3fc : rp.sluggish ? 0x55ff88 : 0;
        Gfx::g_renderer.setPlayerTintRgb(statusTint ? statusTint : (useSkin || rp.tint == 0xFFFFFF ? 0 : rp.tint));
        Gfx::g_renderer.drawTopPlayer((int)std::lround(rp.x) - camX, (int)std::lround(rp.y) - camY, frame, rp.flipX, rp.hitFlashMs > 0, rp.giant && !rp.downed, rp.skin);
                if (flames) netDrawFlames(rp, camX, camY, (int64_t)s_fxClockMs, 1);
        if (rp.warded && !rp.downed) Gfx::g_renderer.drawTopWardRing((int)std::lround(rp.x) - camX, (int)std::lround(rp.y) - camY);
    }
    Gfx::g_renderer.setPlayerTintRgb(restoreTint);

    for (auto& kv : s_remote) {
        const RemotePlayer& rp = kv.second;
        if (!rp.pet.active || rp.gx != s_player.gx || rp.gy != s_player.gy) continue;
        const RemotePet& p = rp.pet;
        const Gfx::SkinArt::PetDef& def = Gfx::SkinArt::PETS[p.idx];
        const int sx = (int)std::lround(p.x) - camX, sy = (int)std::lround(p.y - p.z + p.visY) - camY;
        // Phaser's 9x4 ellipse shadow (scaled by the pet and by how high it is), as three stacked bars
        const float sh = std::max(0.55f, 1.0f - p.z * 0.045f) * def.scale;
        const int gx = (int)std::lround(p.x) - camX, gy = (int)std::lround(p.y + 5) - camY;
        Gfx::g_renderer.drawTopSolid(gx, gy, 9 * sh, 2 * sh, 0x0b0917, 115, 8000);
        Gfx::g_renderer.drawTopSolid(gx, gy - (int)std::lround(1.5f * sh), 5.4f * sh, 1 * sh, 0x0b0917, 115, 8000);
        Gfx::g_renderer.drawTopSolid(gx, gy + (int)std::lround(1.5f * sh), 5.4f * sh, 1 * sh, 0x0b0917, 115, 8000);
        Gfx::g_renderer.drawTopPet(sx, sy, p.idx, p.frame, p.left, def.scale, def.ghost, p.z > 3 ? 11000 : 6000 + (int)p.y + 4, Gfx::g_renderer.wallPrio(sx, sy));
    }
}

static void netRenderRemoteEyeTrails(int camX, int camY) {
    if (curRoom().isTutorial) return;
    for (const auto& kv : s_remote) {
        const RemotePlayer& rp = kv.second;
        if (!rp.eyeHeld || rp.downed || !rp.placed || rp.gx != s_player.gx || rp.gy != s_player.gy) continue;
        worldRenderEyeTrailFrom((int)std::lround(rp.x), (int)std::lround(rp.y), rp.gx, rp.gy, camX, camY);
    }
}

static void netBroadcastAttack() {
    if (!netActive()) return;
    const InventoryItem& it = s_player.inventory[s_player.activeSlot];
    const bool fists = it.empty() || (it.category == ItemCategory::artifact && std::string_view(it.id) != "wandering_eye");
    if (!fists && it.category != ItemCategory::weapon) return;
    NJson j = NJson::object();
    j.set("peerId", Net::g_net.localPeerId);
    j.set("gx", (int)s_player.gx);
    j.set("gy", (int)s_player.gy);
    j.set("x", toInt(s_player.xFx));
    j.set("y", toInt(s_player.yFx));
    j.set("angle", std::round((double)bradToRad(s_player.aimAngle) * 1000.0) / 1000.0);
    j.set("weaponId", fists ? "unarmed" : it.id);
    Net::g_net.broadcastAttack(j);
}

// Hold-to-fire weapons (flamethrower, beam) have no discrete shot: the others get a short pulse every 100ms while the button is held
static int s_netHeldMs = 0;
static void netBroadcastHeldAttack(int dt) {
    if (!netActive()) return;
    s_netHeldMs += dt;
    if (s_netHeldMs < 100) return;
    s_netHeldMs = 0;
    netBroadcastAttack();
}

// Only the host takes the exit portal, and only once every teammate that is still up stands in the boss room
// Downed players aren't waited for
static bool netLivingPlayersIn(int gx, int gy) {
    if (!s_player.downed && (s_player.gx != gx || s_player.gy != gy)) return false;
    for (const auto& kv : s_remote) {
        const RemotePlayer& rp = kv.second;
        if (!rp.downed && (rp.gx != gx || rp.gy != gy)) return false;
    }
    return true;
}

// Anyone alive can take the exit portal once every living player is in the boss room; the host is the one that changes the floor
static bool netMayAdvance() {
    if (!netActive()) return true;
    const RoomData& r = curRoom();
    if (!netLivingPlayersIn(r.gx, r.gy)) {
        showToast("Waiting for teammates in Boss Room!", Gfx::COL_YELLOW);
        return false;
    }
    if (Net::g_net.mode == Net::Mode::host) return true;
    Net::g_net.broadcastInteract(netInteractBase("portal", r.gx, r.gy));
    return false;
}

static void netOnPillarUse(RoomData& r, int idx) {
    if (!netActive()) return;
    NJson j = netInteractBase("pillar_use", r.gx, r.gy);
    j.set("uses", idx);
    Net::g_net.broadcastInteract(j);
}

static void netOnAnvilUse(RoomData& r) {
    if (!netActive()) return;
    Net::g_net.broadcastInteract(netInteractBase("anvil_use", r.gx, r.gy));
}

// ---------------------------------------------------------------------------------------------
// A teammate's attack (Phaser spawnWeaponAttack with isLocal = false): the swing / shot is replayed for show, the damage is theirs
// ---------------------------------------------------------------------------------------------
struct RemoteSlash {
    SlashFx fx;
    int x = 0, y = 0;
    int delayMs = 0;
    std::string peer;
    bool active = false;
};
static constexpr int MAX_REMOTE_SLASHES = 6;
static RemoteSlash s_remoteSlashes[MAX_REMOTE_SLASHES];

static void netAddRemoteSlash(const SlashFx& fx, int x, int y, const std::string& peer, int delayMs = 0) {
    RemoteSlash* slot = &s_remoteSlashes[0];
    for (auto& s : s_remoteSlashes) {
        if (!s.active) { slot = &s; break; }
        if (s.fx.timerMs < slot->fx.timerMs) slot = &s;
    }
    slot->fx = fx;
    slot->x = x;
    slot->y = y;
    slot->delayMs = delayMs;
    slot->peer = peer;
    slot->active = true;
}

static void netUpdateRemoteSlashes(int dt) {
    for (auto& s : s_remoteSlashes) {
        if (!s.active) continue;
        if (s.delayMs > 0) { s.delayMs -= dt; continue; }
        s.fx.timerMs -= dt;
        if (s.fx.timerMs <= 0) s.active = false;
    }
}

static void netRenderRemoteSlashes(int camX, int camY) {
    for (const auto& s : s_remoteSlashes) {
        if (!s.active || s.delayMs > 0) continue;
        int x = s.x, y = s.y;
        auto it = s_remote.find(s.peer);
        if (it != s_remote.end()) { x = (int)std::lround(it->second.x); y = (int)std::lround(it->second.y); }
        renderSlashFx(s.fx, x - camX, y - camY);
    }
}

// Where a teammate's Haunter's Eye beam stops: the first wall or enemy
static void netBeamEnd(const RoomData& r, const RemotePlayer& rp, int& ex, int& ey) {
    const int px = (int)std::lround(rp.x), py = (int)std::lround(rp.y);
    const fx32 c = fxCos(rp.laserAngle), s = fxSin(rp.laserAngle);
    for (int d = 8; d <= rp.laserRange; d += 4) {
        ex = px + toInt(c * d);
        ey = py + toInt(s * d);
        if (wWallMargin(r, ex, ey, 0)) return;
        for (int i = 0; i < r.enemyCount; i++) {
            const auto& e = r.enemies[i];
            const int rad = e.isBoss ? 14 : 9;
            if (e.alive && iDistSq(e.x - ex, e.y - ey) < rad * rad) return;
        }
    }
}

static void netRenderRemoteFx(int camX, int camY) {
    if (!netActive()) return;
    for (const auto& cb : s_netCbSteps) wDrawTremorStep(cb, camX, camY);
    const RoomData& r = curRoom();
    int skBase = -1;
    for (const auto& kv : s_remote) {
        const RemotePlayer& rp = kv.second;
        if (rp.gx != s_player.gx || rp.gy != s_player.gy) continue;
        const int px = (int)std::lround(rp.x), py = (int)std::lround(rp.y);
        for (int i = 0; i < rp.nSkels; i++) {
            const int x = (int)rp.skX[i] - camX, y = (int)rp.skY[i] - camY;
            if (skBase < 0) skBase = Assets::findEnemySprite("ally_skeleton");
            Gfx::g_renderer.drawTopEnemy(x, y, skBase, (s_frame >> 4) & 1, rp.skFlip[i], false);
        }
        if (rp.laserMs > 0 && !rp.downed) {
            int ex = px, ey = py;
            netBeamEnd(r, rp, ex, ey);
            wDrawLaser(px - camX, py - camY, ex - camX, ey - camY);
        }
        if (rp.prism.active) wDrawPrism(rp.prism, px, py, camX, camY);
        if (rp.echoMs > 0) wDrawEchoWaves(rp.echoX - camX, rp.echoY - camY, rp.echoAngle, 660 - rp.echoMs);
    }
}

// Advances a teammate's weapon effects and skeletons
static void netTickRemoteFx(RemotePlayer& rp, int dt) {
    const float k = 1.0f - std::exp(-(float)dt * 0.022f);
    for (int i = 0; i < rp.nSkels; i++) {
        const float dx = rp.skTx[i] - rp.skX[i];
        if (std::fabs(dx) > 1.0f) rp.skFlip[i] = dx < 0;
        rp.skX[i] += dx * k;
        rp.skY[i] += (rp.skTy[i] - rp.skY[i]) * k;
    }
    if (rp.laserMs > 0) rp.laserMs -= dt;
    if (rp.echoMs > 0) rp.echoMs -= dt;
    PrismBeam& b = rp.prism;
    if (!b.active) return;
    if (b.chargeMs > 0) {
        b.chargeMs -= dt;
        return;
    }
    if ((b.activeMs -= dt) <= 0) b.active = false;
}

// Visual-only shots fly straight and vanish on walls / after their life (bouncing off them when they bounce, bombs blow up); they never
// hit enemies or the local player. Shots listed by their owner (netSynced) follow the owner's reported position instead.
static void netUpdateVisualProjectile(Projectile& pr, RoomData& r) {
    if (pr.netSynced) {
        const fx32 vx = warpVel(pr.vxFx), vy = warpVel(pr.vyFx);
        pr.xFx += vx;
        pr.yFx += vy;
        pr.xFx += (pr.netTxFx - pr.xFx) / 6;
        pr.yFx += (pr.netTyFx - pr.yFx) / 6;
        pr.netTxFx += vx;
        pr.netTyFx += vy;
        netOrientShot(pr, warpDt(frameDtMs()));
        return;
    }
    netOrientShot(pr, warpDt(frameDtMs()));
    if (pr.boomerang && !pr.returning && pr.lifeMs <= 600) { // boomerangs turn around halfway
        pr.returning = true;
        pr.vxFx = -pr.vxFx;
        pr.vyFx = -pr.vyFx;
    }
    auto solidAt = [&](int x, int y) { return x < 0 || y < 0 || isTileSolid(r, x / TILE_SIZE, y / TILE_SIZE); };
    const fx32 nx = pr.xFx + warpVel(pr.vxFx), ny = pr.yFx + warpVel(pr.vyFx);
    if (!solidAt(toInt(nx), toInt(ny))) {
        pr.xFx = nx;
        pr.yFx = ny;
        return;
    }
    if (pr.isBomb) {
        triggerStarBomb(toInt(pr.xFx), toInt(pr.yFx), true);
        pr.active = false;
    } else if (pr.bounces > 0) {
        pr.bounces--;
        const bool bx = solidAt(toInt(nx), toInt(pr.yFx)), by = solidAt(toInt(pr.xFx), toInt(ny));
        if (bx || !by) pr.vxFx = -pr.vxFx;
        if (by || !bx) pr.vyFx = -pr.vyFx;
    } else {
        spawnBurst(toInt(nx), toInt(ny), pr.tint24 ? pr.tint24 : 0xffffff, 2);
        pr.active = false;
    }
}

// The shots a teammate listed in their live pstate (all of their projectiles, whatever made them). They replace the copies replayed from
// the teammate's attack events, which are adopted (nearest shot of that teammate) so nothing is drawn twice.
static void netApplyPeerProjectiles(const std::string& peer, int gx, int gy, const NJson& list) {
    const uint32_t owner = netHashStr(peer);
    const bool inRoom = gx == s_player.gx && gy == s_player.gy;
    uint32_t seen[24];
    int nSeen = 0;
    if (inRoom) {
        for (const NJson& sp : list.items()) {
            if (nSeen >= 24) break;
            if ((int)sp.get("gx").asInt(gx) != gx || (int)sp.get("gy").asInt(gy) != gy) continue;
            const uint32_t id = netHashStr(sp.get("uid").asString(""));
            seen[nSeen++] = id;
            const int x = (int)sp.get("x").asInt(0), y = (int)sp.get("y").asInt(0);
            const int vx = (int)sp.get("vx").asInt(0), vy = (int)sp.get("vy").asInt(0);
            Projectile* found = nullptr;
            for (auto& pr : s_projs) {
                if (pr.active && pr.visualOnly && pr.netSynced && pr.netOwner == owner && pr.netId == id) { found = &pr; break; }
            }
            if (!found) {
                int best = 72 * 72;
                for (auto& pr : s_projs) {
                    if (!pr.active || !pr.visualOnly || pr.netSynced || pr.netOwner != owner) continue;
                    const int d = iDistSq(toInt(pr.xFx) - x, toInt(pr.yFx) - y);
                    if (d < best) { best = d; found = &pr; }
                }
                if (found) {
                    found->netSynced = true;
                    found->netId = id;
                }
            }
            if (!found) {
                for (auto& pr : s_projs) {
                    if (pr.active) continue;
                    pr = Projectile{};
                    pr.active = true;
                    pr.fromPlayer = true;
                    pr.visualOnly = true;
                    pr.netSynced = true;
                    pr.netId = id;
                    pr.netOwner = owner;
                    pr.xFx = toFx(x);
                    pr.yFx = toFx(y);
                    pr.damage = 0;
                    pr.isBomb = sp.get("starBomb").asBool(false);
                    const uint32_t color = (uint32_t)sp.get("color").asInt(0xffffff);
                    pr.tint24 = color == 0xffffff ? 0 : color;
                    pr.projSpriteIdx = netShotSprite(sp.get("textureKey").asString("proj_orb"));
                    pr.scale256 = (int16_t)std::lround(sp.get("scale").asNumber(1.0) * 256.0);
                    pr.spinQ = (int16_t)std::lround(sp.get("spinSpeed").asNumber(0) * 1000.0);
                    pr.rotToVel = sp.get("rotateToVelocity").asBool(false);
                    found = &pr;
                    break;
                }
            }
            if (!found) continue;
            found->netTxFx = toFx(x);
            found->netTyFx = toFx(y);
            found->vxFx = (fx32)(((int64_t)vx * FX_ONE) / 60);
            found->vyFx = (fx32)(((int64_t)vy * FX_ONE) / 60);
            found->lifeMs = 400;
        }
    }
    for (auto& pr : s_projs) {
        if (!pr.active || !pr.visualOnly || !pr.netSynced || pr.netOwner != owner) continue;
        bool listed = false;
        for (int i = 0; i < nSeen; i++) listed = listed || seen[i] == pr.netId;
        if (listed) continue;
        if (pr.isBomb && inRoom) triggerStarBomb(toInt(pr.xFx), toInt(pr.yFx), true);
        pr.active = false;
    }
}

static void netBroadcastItemFx(const char* itemId, int x, int y, int tx, int ty, int roll) {
    if (!netActive()) return;
    NJson j = NJson::object();
    j.set("peerId", Net::g_net.localPeerId);
    j.set("gx", (int)s_player.gx);
    j.set("gy", (int)s_player.gy);
    j.set("x", x >= 0 ? x : toInt(s_player.xFx));
    j.set("y", y >= 0 ? y : toInt(s_player.yFx));
    j.set("angle", std::round((double)bradToRad(s_player.aimAngle) * 1000.0) / 1000.0);
    j.set("weaponId", itemId);
    if (tx >= 0) j.set("tx", tx);
    if (ty >= 0) j.set("ty", ty);
    if (roll >= 0) j.set("roll", roll);
    Net::g_net.broadcastAttack(j);
}

// A teammate used a consumable / item: show its visible effect (their own game applies the gameplay effect). False for ids that are not item effects.
static bool netReplayItemFx(const NJson& ev, const std::string& id, int x, int y, const std::string& peer) {
    const int tx = (int)ev.get("tx").asInt(x), ty = (int)ev.get("ty").asInt(y);
    const bool hasT = ev.has("tx") && ev.has("ty");
    const int roll = (int)ev.get("roll").asInt(-1);
    auto ring = [&](int ms, int r0, int r1) {
        s_chaosRingMs = ms;
        s_chaosRingMaxMs = ms;
        s_chaosRingX = x;
        s_chaosRingY = y;
        s_chaosRingStartR = r0;
        s_chaosRingEndR = r1;
    };
    if (id == "heartdew_potion") { sfxHeal(); itemBurst(x, y, 0xff5d8f, 8); }
    else if (id == "fairy_dust") { sfxHeal(); itemBurst(x, y, 0x66ffd9, 6); }
    else if (id == "moonmilk") { sfxPickup(); itemBurst(x, y, 0x70f8ff, 6); }
    else if (id == "starlight_brew") { sfxHeal(); itemBurst(x, y, 0x6ef3ff, 10); }
    else if (id == "starlight_flask") { sfxHeal(); itemBurst(x, y, 0xffe066, 14); }
    else if (id == "firebreathing") { sfxHeal(); itemBurst(x, y, 0xff7a1a, 12); }
    else if (id == "everheart_elixir") { sfxHeal(); itemBurst(x, y, 0xff75c3, 12); }
    else if (id == "titan_shroom") { sfxUnlock(); itemBurst(x, y, 0xff9f1c, 14); }
    else if (id == "lucky_backpack") { sfxUnlock(); itemBurst(x, y, 0xffe066, 12); }
    else if (id == "gravity_jar") { sfxUnlock(); itemBurst(x, y, 0x7c3aed, 16); }
    else if (id == "pocket_watch") { s_timeWarpMs = 5000; sfxUnlock(); itemBurst(x, y, 0xffd275, 12); }
    else if (id == "chrono_hourglass") {
        sfxUnlock();
        RoomData& r = curRoom();
        for (int i = 0; i < r.enemyCount; i++) {
            if (r.enemies[i].alive) itemBurst(r.enemies[i].x, r.enemies[i].y, 0x6ef3ff, 6);
        }
    } else if (id == "blink_scroll") {
        sfxPickup();
        itemBurst(x, y, 0xc084fc, 10);
        if (hasT) itemBurst(tx, ty, 0x6ef3ff, 12);
    } else if (id == "swap_orb") {
        sfxPickup();
        itemBurst(x, y, 0xf49ac1, 10);
        if (hasT) itemBurst(tx, ty, 0x6ef3ff, 10);
    } else if (id == "grappling_hook") {
        if (!hasT) return true;
        s_grappleLineMs = 140;
        s_grappleX1 = x; s_grappleY1 = y;
        s_grappleX2 = tx; s_grappleY2 = ty;
        if (roll == 1) itemBurst(tx, ty, 0xcbd5e1, 6);
        g_audio.playSfx(SfxId::grapple_hit);
    } else if (id == "meteor_whistle") {
        for (auto& m : s_meteors) {
            if (m.active) continue;
            m = { true, 0, 260, 0, (int16_t)x, (int16_t)y, true };
            break;
        }
    } else if (id == "decoy_plush") {
        for (int i = 0; i < MAX_DECOYS; i++) {
            if (s_decoys[i].active) continue;
            s_decoys[i] = { true, (int16_t)x, (int16_t)y, 2600, true };
            s_decoyAgeMs[i] = 0;
            break;
        }
        sfxPickup();
    } else if (id == "chaos_dice") {
        s_chaosDiceMs = 420;
        s_chaosDiceX = x;
        s_chaosDiceY = y;
        if (roll == 0) { ring(320, 10, 72); itemBurst(x, y, 0x66ffd9, 10); sfxHeal(); }
        else if (roll == 1) { ring(240, 6, 26); itemBurst(x, y, 0xffe066, 8); sfxShoot(); }
        else if (roll == 2) { ring(340, 8, 30); itemBurst(x, y, 0xff75c3, 12); itemBurst(x, y, 0xffe066, 6); sfxHeal(); }
        else if (roll == 3 && hasT) {
            s_chaosBoltX = tx; s_chaosBoltY = ty;
            s_chaosBoltMs = 240;
            itemBurst(tx, ty, 0x6ef3ff, 14);
            g_audio.playSfx(SfxId::explosion);
        }
    } else if (id == "tiny_comet") {
        auto it = s_remote.find(peer);
        if (it != s_remote.end()) { it->second.cometMs = 240; it->second.cometAccumMs = 20; }
    } else {
        return false;
    }
    return true;
}

static void netReplayRemoteAttack(const NJson& ev, const std::string& peer) {
    if ((int)ev.get("gx").asInt(-1) != s_player.gx || (int)ev.get("gy").asInt(-1) != s_player.gy) return;
    RoomData& r = curRoom();
    const int x = (int)ev.get("x").asInt(88), y = (int)ev.get("y").asInt(88);
    const int16_t ang = (int16_t)radToBrad(ev.get("angle").asNumber(0));
    const std::string id = ev.get("weaponId").asString("");
    const fx32 c = fxCos(ang), s = fxSin(ang);

    if (netReplayItemFx(ev, id, x, y, peer)) return;

    s_netVisualProj = true;
    s_netReplayOwner = netHashStr(peer);
    struct Reset { ~Reset() { s_netVisualProj = false; s_netReplayOwner = 0; } } reset;

    if (id == "syringe_shot") {
        g_audio.playSfx(SfxId::shoot);
        wNewProj(toFx(x), toFx(y), ang, 240, 0, 1400, wProjSpr("proj_orb"), 0x66ffd9);
        return;
    }
    if (id == "unarmed") {
        g_audio.playSfx(SfxId::slash);
        SlashFx f;
        f.angle = ang;
        f.timerMs = 150;
        f.range = 26;
        f.color = 0xffffff;
        netAddRemoteSlash(f, x, y, ev.get("peerId").asString(peer));
        return;
    }
    const Data::WeaponDef* w = Data::findWeapon(id.c_str());
    if (!w) return;
    const WStyle st = w->style;
    const std::string_view wid(w->id);
    const uint32_t color = wColor24(w->color15);

    if (st == WStyle::lance_charge) {
        g_audio.playSfx(SfxId::stab);
        g_audio.playSfx(SfxId::dodge);
        spawnBurst(x, y, 0xc4a1ff, 8);
        SlashFx f;
        f.angle = ang;
        f.timerMs = 240;
        f.lance = true;
        netAddRemoteSlash(f, x, y, ev.get("peerId").asString(peer));
        return;
    }
    if (st == WStyle::flamethrower) {
        const int reach = wWallRayReach(r, x, y, c, s, w->range, 4);
        for (int i = 0; i < 5; i++) {
            const int16_t a = (int16_t)(ang + wpRandRange(-1830, 1830)); // +/-0.2 rad
            const int travel = std::max(12, (reach * wpRandRange(75, 100)) / 100);
            wSpawnFlame(x + toInt(fxCos(a) * 8), y + toInt(fxSin(a) * 8), x + toInt(fxCos(a) * travel), y + toInt(fxSin(a) * travel),
                        wpRandRange(200, 310), (uint8_t)(i & 1), kFireColors[wpRand() & 3]);
        }
        return;
    }
    if (st == WStyle::beam_prism) { // held: keep the beam up while their attacks keep coming
        auto it = s_remote.find(peer);
        if (it == s_remote.end()) return;
        RemotePlayer& rp = it->second;
        if (rp.laserMs <= 0) g_audio.playSfx(SfxId::laser_powerup);
        rp.laserMs = 300; // held attacks are repeated every 100 ms
        rp.laserAngle = ang;
        rp.laserRange = (int16_t)w->range;
        return;
    }
    const bool melee = st == WStyle::melee_arc || st == WStyle::heavy_slam || st == WStyle::heavy_sword || st == WStyle::echo_blade ||
                       st == WStyle::whip_pull || st == WStyle::spin_flail || st == WStyle::honey_slam || st == WStyle::frost_blade ||
                       st == WStyle::venom_blade || st == WStyle::lightning_horn;
    if (melee) {
        const bool isFork = wid == "shadow_fork", isRapier = wid == "sun_rapier", isGlaive = wid == "crystal_glaive";
        const bool pierce = isFork || isRapier || isGlaive;
        const bool whip = st == WStyle::whip_pull;
        const bool astral = wid == "astral_greatsword";
        const bool swipe = wid == "crescent_katana" || wid == "vine_scythe" || wid == "frost_fang" || astral;
        const bool axe = wid == "obsidian_axe";
        if (whip) g_audio.playSfx(SfxId::whip);
        else if (pierce || st == WStyle::echo_blade) g_audio.playSfx(SfxId::stab);
        else if (st == WStyle::lightning_horn) g_audio.playSfx(SfxId::lightning);
        else if (st == WStyle::heavy_slam || st == WStyle::honey_slam) g_audio.playSfx(SfxId::heavy_slam);
        else g_audio.playSfx(SfxId::slash);

        SlashFx f;
        f.angle = ang;
        f.timerMs = axe ? 220 : (swipe ? (astral ? 145 : 105) : ((whip || pierce) ? 180 : (st == WStyle::heavy_sword ? 220 : 150)));
        f.range = pierce ? wWallRayReach(r, x, y, c, s, w->range, 4) : w->range;
        f.is360 = st == WStyle::spin_flail;
        f.whip = whip;
        f.thrust = pierce;
        f.axe = axe;
        f.icon = (swipe || pierce || axe) ? w->iconKey : nullptr;
        f.color = color;
        if (pierce) f.thrustSpr = wProjSpr(isFork ? "proj_void_bolt" : (isGlaive ? "proj_shard" : "particle_spark"));
        else if (whip) f.thrustSpr = wProjSpr("proj_spore");
        netAddRemoteSlash(f, x, y, ev.get("peerId").asString(peer));
        if (st == WStyle::lightning_horn) {
            wSpawnBolt(x, y, x + toInt(c * 40), y + toInt(s * 40));
        }
        if (wid == "cloudbreaker") {
            triggerShake(110, 2);
            for (auto& cb : s_netCbSteps) cb.active = false;
            wCloudbreakerLayout(r, x, y, ang, s_netCbSteps, MAX_NET_CB_STEPS);
        }
        auto it = s_remote.find(peer);
        if (st == WStyle::echo_blade && it != s_remote.end()) { // sonic waves, then a second ghost swing
            RemotePlayer& rp = it->second;
            rp.echoMs = 660;
            rp.echoX = (int16_t)x;
            rp.echoY = (int16_t)y;
            rp.echoAngle = ang;
            SlashFx echo;
            echo.angle = ang;
            echo.timerMs = 140;
            echo.range = std::min(64, std::max(18, (int)w->range));
            echo.color = 0xc084fc;
            netAddRemoteSlash(echo, x, y, peer, 220);
        }
        return;
    }

    if (wid == "frost_needle") {
        g_audio.playSfx(SfxId::stab);
        const int reach = wWallRayReach(r, x, y, c, s, 32, 4);
        SlashFx f;
        f.angle = ang; f.timerMs = 180; f.range = reach; f.thrust = true; f.icon = w->iconKey; f.color = color;
        f.thrustSpr = wProjSpr("proj_needle");
        netAddRemoteSlash(f, x, y, ev.get("peerId").asString(peer));
        const int tip = std::max(8, std::min(reach, 20) - 2);
        wNewProj(toFx(x + toInt(c * tip)), toFx(y + toInt(s * tip)), ang, w->projectileSpeed ? w->projectileSpeed : 220, 0, 1600, wProjSpr("proj_orb"), 0xe0f2fe);
        return;
    }
    if (wid == "thunder_rod") {
        g_audio.playSfx(SfxId::lightning);
        const int len = wWallRayReach(r, x, y, c, s, w->range, 4);
        wSpawnBolt(x, y, x + toInt(c * len), y + toInt(s * len));
        spawnBurst(x + toInt(c * len), y + toInt(s * len), 0x6ef3ff, 5);
        return;
    }
    if (st == WStyle::necromancy_staff) { g_audio.playSfx(SfxId::necromancy); return; } // skeletons come in their pstate
    if (st == WStyle::prism_bounce) {
        g_audio.playSfx(SfxId::laser_powerup);
        auto it = s_remote.find(peer);
        if (it != s_remote.end()) it->second.prism = { true, 500, 250, ang, (int16_t)w->range, 0, 0, 0 };
        return;
    }

    // Every other weapon fires projectiles: reuse the local firing code from the teammate's position and aim
    const fx32 sx = s_player.xFx, sy = s_player.yFx;
    const int16_t sa = s_player.aimAngle;
    s_player.xFx = toFx(x);
    s_player.yFx = toFx(y);
    s_player.aimAngle = ang;
    wFireRanged(*w, 0, r);
    s_player.xFx = sx;
    s_player.yFx = sy;
    s_player.aimAngle = sa;
}
