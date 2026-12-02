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

struct RemotePlayer {
    std::string id, name, paletteId;
    int gx = 0, gy = 0;
    float tx = 0, ty = 0, vx = 0, vy = 0; // last received position / velocity
    float x = 0, y = 0;                   // displayed (smoothed) position
    bool downed = false, dodging = false, flipX = false, placed = false;
    int hp = 16, maxHp = 16;
    int animState = 0; // 0 idle, 1 walk
    int downedTimerMs = 0;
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
static float s_netLastX = 0, s_netLastY = 0;
static bool s_netWasAuthority = true;
static bool s_mpEnding = false;
static int s_netContactCdMs = 0;

static void netResetTargets() {
    for (auto& v : s_netTgtValid) v = false;
}

static void netUpdateRemoteSlashes(int dt);
static bool netActive() { return s_mp && Net::g_net.mode != Net::Mode::solo; }
static int64_t netNowMs() { return (int64_t)osGetTime(); }
static float bradToRad(int a) { return (float)(a & (BRAD_FULL - 1)) * (6.2831853f / (float)BRAD_FULL); }
static int radToBrad(double r) {
    int a = (int)(r * ((double)BRAD_FULL / 6.283185307179586));
    return a & (BRAD_FULL - 1);
}
static const char* kNetStatusNames[(int)Data::StatusEffectId::COUNT] = { "moonblessed", "starlit", "featherlight", "warmth", "sparkling", "starward", "vitality",
                                                                          "giant", "burning", "poisoned", "sluggish", "fragile", "blinded" };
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

static void netOnShopBuy(RoomData& r, int idx) {
    if (!netActive()) return;
    NJson j = netInteractBase("buy", r.gx, r.gy);
    j.set("uses", idx);
    Net::g_net.broadcastInteract(j);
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

static NJson netBuildPlayerState(float vx, float vy) {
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
    j.set("inExitReady", false);
    const bool moving = vx * vx + vy * vy > 25.0f;
    j.set("animState", s_player.downed ? "downed" : s_player.dodgeMs > 0 ? "dodge" : moving ? "walk" : "idle");
    j.set("flipX", s_player.flipX);
    return j;
}

static void netApplyPlayerState(const NJson& st, const std::string& peer) {
    const Net::LobbyPlayer* lp = Net::g_net.findPlayer(peer);
    if (!lp || peer == Net::g_net.localPeerId) return;
    RemotePlayer& rp = s_remote[peer];
    rp.id = peer;
    rp.name = lp->name;
    rp.paletteId = lp->paletteId;
    rp.tint = Net::paletteTint(lp->paletteId);
    rp.gx = (int)st.get("gx").asInt(0);
    rp.gy = (int)st.get("gy").asInt(0);
    rp.tx = (float)st.get("x").asNumber(88);
    rp.ty = (float)st.get("y").asNumber(88);
    rp.vx = (float)st.get("vx").asNumber(0);
    rp.vy = (float)st.get("vy").asNumber(0);
    rp.downed = st.get("downed").asBool(false);
    rp.dodging = st.get("dodging").asBool(false);
    rp.flipX = st.get("flipX").asBool(false);
    rp.hp = (int)st.get("hp").asInt(16);
    rp.maxHp = (int)st.get("maxHp").asInt(16);
    rp.downedTimerMs = (int)st.get("downedTimerMs").asInt(0);
    rp.animState = st.get("animState").asString("idle") == "walk" ? 1 : 0;
    rp.lastRecvMs = netNowMs();
    if (!rp.placed) {
        rp.x = rp.tx;
        rp.y = rp.ty;
        rp.placed = true;
    }
    rp.raw = st;
}

// ---------------------------------------------------------------------------------------------
// Enemies: hits from non-authority peers, damage redirect, rsync out / in
// ---------------------------------------------------------------------------------------------
// A peer that does not simulate the room never lowers enemy HP itself: it shows the hit and asks the room authority to apply the damage.
static bool netRedirectEnemyDamage(RoomData& r, EnemySpawn& e, int dmgQ4) {
    if (!netActive() || !e.uid[0] || netIsRoomAuthority()) return false;
    s_runHurtEnemy = true;
    e.hitFlashMs = 120;
    g_audio.playSfx(SfxId::hit);
    spawnBurst(e.x, e.y, 0xf49ac1, 4);
    Net::g_net.log("send enemy_hit %s dmg=%d", e.uid, dmgQ4);
    NJson j = netInteractBase("enemy_hit", r.gx, r.gy);
    j.set("targetId", e.uid);
    j.set("uses", (double)dmgQ4 / 4.0);
    j.set("x", toInt(s_player.xFx));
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
        if (netIsRoomAuthority()) damageEnemy(*r, *e, dmgQ4);
    } else if (Net::g_net.mode == Net::Mode::host) {
        e->hp = (int16_t)(e->hp - dmgQ4);
        if (e->hp > 0) return;
        e->hp = 0;
        e->alive = false;
        const auto* def = Data::findEnemy(e->defId);
        enemyAddLoot(*r, LootKind::shard, e->x, e->y, nullptr, (def ? def->shardDrop : 2) + (s_floor.modifier == Data::LevelModifierId::greedy_shadows ? 1 : 0));
        bool any = false;
        for (int i = 0; i < r->enemyCount; i++) any = any || r->enemies[i].alive;
        if (!any) {
            r->cleared = true;
            r->doorsLocked = false;
        }
    }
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
    return j;
}

static void netApplyProjectiles(RoomData& r, const NJson& list) {
    uint32_t seen[24];
    int nSeen = 0;
    for (const NJson& sp : list.items()) {
        if (sp.get("fromPlayer").asBool(false)) continue;
        if ((int)sp.get("gx").asInt(r.gx) != r.gx || (int)sp.get("gy").asInt(r.gy) != r.gy) continue;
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
                pr.projSpriteIdx = projSpr(tex.c_str());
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

static void netApplyEnemyList(RoomData& r, const NJson& list, bool current) {
    for (int i = 0; i < r.enemyCount; i++) {
        EnemySpawn& e = r.enemies[i];
        if (!e.alive) continue;
        const NJson* es = nullptr;
        for (const NJson& cand : list.items()) {
            if (cand.get("uid").asString() == e.uid) { es = &cand; break; }
        }
        if (!es || !es->get("alive").asBool(true) || es->get("hp").asNumber(1) <= 0) {
            if (current) spawnBurst(toInt(e.xFx), toInt(e.yFx), 0xffe066, 6);
            e.alive = false;
            e.hp = 0;
            continue;
        }
        e.hp = (int16_t)std::lround(es->get("hp").asNumber(e.hp / 4.0) * 4.0);
        const int x = (int)es->get("x").asInt(e.x), y = (int)es->get("y").asInt(e.y);
        if (current) {
            s_netTgtX[i] = x;
            s_netTgtY[i] = y;
            s_netTgtValid[i] = true;
        } else {
            e.x = (int16_t)x;
            e.y = (int16_t)y;
            e.xFx = toFx(x);
            e.yFx = toFx(y);
        }
    }
}

// Everything the room authority publishes about a room, applied by the other peers
static void netApplyRoomState(RoomData& r, const NJson& s) {
    const bool current = (&r == &curRoom());
    const bool prevLocked = r.doorsLocked;
    const bool prevBoss = r.bossDefeated;
    r.cleared = s.get("cleared").asBool(r.cleared);
    r.doorsLocked = s.get("doorsLocked").asBool(r.doorsLocked);
    if (s.has("bossDefeated")) r.bossDefeated = s.get("bossDefeated").asBool(false);
    netApplyEnemyList(r, s.get("enemies"), current);
    if (current) {
        if (s.has("projectiles")) netApplyProjectiles(r, s.get("projectiles"));
        if (prevLocked != r.doorsLocked) {
            if (prevLocked && !r.doorsLocked) g_audio.playSfx(SfxId::unlock);
            s_solidRoom = nullptr;
            buildRoomTilemap();
            redrawSubScreen();
        }
        if (!prevBoss && r.bossDefeated) {
            g_audio.stopBossLaughLoop();
            g_audio.setMusicTrack(s_floor.levelIndex == 6 ? MusicTrack::darkcave : MusicTrack::normal);
            redrawSubScreen();
        }
    }
}

// Non-authority peers do not run the enemy AI: they glide the enemies to the last published position and only check contact damage.
static int netUpdateFollowerEnemies(RoomData& r, int dt) {
    int alive = 0;
    const int px = toInt(s_player.xFx), py = toInt(s_player.yFx);
    if (s_netContactCdMs > 0) s_netContactCdMs -= dt;
    for (int i = 0; i < r.enemyCount; i++) {
        EnemySpawn& e = r.enemies[i];
        if (!e.alive) continue;
        alive++;
        if (e.hitFlashMs > 0) e.hitFlashMs = (int16_t)std::max(0, e.hitFlashMs - dt);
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
        e.x = (int16_t)toInt(e.xFx);
        e.y = (int16_t)toInt(e.yFx);
        const auto* def = Data::findEnemy(e.defId);
        if (!def || e.isBoss || s_player.downed || std::string_view(e.defId) == "tutorial_dummy") continue;
        if (iDistSq(e.x - px, e.y - py) < 12 * 12 && s_netContactCdMs <= 0 && !hasStatus(s_player, StatusId::giant)) {
            s_netContactCdMs = 400;
            damagePlayer(enemyDamageOf(*def));
        }
    }
    return alive;
}

// Projectile owned by another peer's simulation (rsync): extrapolate towards the last reported position and only test the local player
static void netUpdateSyncedProjectile(Projectile& pr, int dt) {
    pr.xFx += pr.vxFx;
    pr.yFx += pr.vyFx;
    pr.xFx += (pr.netTxFx - pr.xFx) / 6;
    pr.yFx += (pr.netTyFx - pr.yFx) / 6;
    pr.netTxFx += pr.vxFx;
    pr.netTyFx += pr.vyFx;
    const int px = toInt(pr.xFx), py = toInt(pr.yFx);
    if (s_player.downed) return;
    if (iDistSq(toInt(s_player.xFx) - px, toInt(s_player.yFx) - py) < 10 * 10) {
        if (pr.burns) enemyAddPlayerStatus(Data::StatusEffectId::burning, 3000);
        pr.active = false;
        damagePlayer(pr.damage);
    }
}

// ---------------------------------------------------------------------------------------------
// Downed players / revives / game over
// ---------------------------------------------------------------------------------------------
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
    } else if (kind == "buy" && r) {
        const int idx = (int)ev.get("uses").asInt(-1);
        if (idx >= 0 && idx < 3) r->shopStock[idx].sold = true;
        if (r == &curRoom()) redrawSubScreen();
    } else if (kind == "crate" && r) {
        netBreakCrateByKey(*r, target);
    } else if (kind == "enemy_hit") {
        netApplyEnemyHit(ev);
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
    if (s_player.downed) {
        s_player.downed = false;
        s_player.hp = (int16_t)std::max(1, s_player.maxHp / 2);
    }
    for (auto& kv : s_remote) kv.second.placed = false;
    if (levelIndex == 6) enterRoomPx(s_floor.startGx, s_floor.startGy, 36, 72);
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
        const bool prevLocked = r->doorsLocked, prevSecret = r->secretRevealed;
        r->visited = r->visited || rs.get("visited").asBool(false);
        r->secretRevealed = r->secretRevealed || rs.get("secretRevealed").asBool(false);
        r->puzzleSolved = r->puzzleSolved || rs.get("puzzleSolved").asBool(false);
        if (!selfAuth) {
            r->cleared = rs.get("cleared").asBool(r->cleared);
            r->doorsLocked = rs.get("doorsLocked").asBool(r->doorsLocked);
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
    }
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
            if (!r.exists || !r.visited) continue;
            NJson o = NJson::object();
            o.set("gx", x);
            o.set("gy", y);
            o.set("visited", true);
            o.set("cleared", r.cleared);
            o.set("doorsLocked", r.doorsLocked);
            o.set("secretRevealed", r.secretRevealed);
            o.set("bossDefeated", r.bossDefeated);
            o.set("puzzleSolved", r.puzzleSolved);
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
static void netSetupCallbacks() {
    auto& n = Net::g_net;
    n.onChatMessage = [](const std::string& sender, const std::string& text) {
        char msg[96];
        std::snprintf(msg, sizeof(msg), "%.14s: %.60s", sender.c_str(), text.c_str());
        showToast(msg, Gfx::COL_SKY);
    };
    n.onLobbyUpdate = nullptr;
    n.onGameStart = nullptr;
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
        char msg[64];
        std::snprintf(msg, sizeof(msg), "%.16s joined!", info.name.c_str());
        showToast(msg, Gfx::COL_MINT);
        if (Net::g_net.mode == Net::Mode::host) Net::g_net.sendStartToPeer(peerId, s_mpFloorSeed, s_floor.levelIndex, nullptr);
    };
    n.onPeerLeft = [](const std::string& peerId, const Net::LobbyPlayer* leaving) {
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

static void netUpdate(int dt) {
    if (!netActive()) return;
    netUpdateRemoteSlashes(dt);
    for (auto it = s_remote.begin(); it != s_remote.end();) {
        if (!Net::g_net.findPlayer(it->first)) it = s_remote.erase(it);
        else ++it;
    }
    const int64_t now = netNowMs();
    for (auto& kv : s_remote) {
        RemotePlayer& rp = kv.second;
        const float lead = std::min(0.08f, std::max(0.0f, (float)(now - rp.lastRecvMs) / 1000.0f));
        const float px = rp.tx + rp.vx * lead, py = rp.ty + rp.vy * lead;
        const float dist = std::hypot(rp.x - px, rp.y - py);
        if (dist > 48.0f) {
            rp.x = px;
            rp.y = py;
        } else if (dist > 0.15f) {
            const float f = 1.0f - std::exp(-(float)dt * 0.022f);
            rp.x += (px - rp.x) * f;
            rp.y += (py - rp.y) * f;
        }
    }

    const bool auth = netIsRoomAuthority();
    if (auth && !s_netWasAuthority) {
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
        Net::g_net.broadcastPlayerState(netBuildPlayerState(vx, vy));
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
        pt.lifeMs -= dt;
        if (pt.lifeMs <= 0) { pt.active = false; continue; }
        pt.xFx += pt.vxFx;
        pt.yFx += pt.vyFx;
    }
    if (!netAnyAllyUp()) {
        netEndRun(false, true);
        return true;
    }
    RoomData& r = curRoom();
    for (auto& pr : s_projs) {
        if (pr.active && pr.netSynced) netUpdateSyncedProjectile(pr, dt);
    }
    (void)r;
    return true;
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
        Gfx::g_renderer.setPlayerTintRgb(rp.tint == 0xFFFFFF ? 0 : rp.tint);
        Gfx::g_renderer.drawTopPlayer((int)std::lround(rp.x) - camX, (int)std::lround(rp.y) - camY, frame, rp.flipX, false, false);
    }
    Gfx::g_renderer.setPlayerTintRgb(restoreTint);
}

static void netBroadcastAttack() {
    if (!netActive()) return;
    const InventoryItem& it = s_player.inventory[s_player.activeSlot];
    if (it.empty() || it.category != ItemCategory::weapon) return;
    NJson j = NJson::object();
    j.set("peerId", Net::g_net.localPeerId);
    j.set("gx", (int)s_player.gx);
    j.set("gy", (int)s_player.gy);
    j.set("x", toInt(s_player.xFx));
    j.set("y", toInt(s_player.yFx));
    j.set("angle", std::round((double)bradToRad(s_player.aimAngle) * 1000.0) / 1000.0);
    j.set("weaponId", it.id);
    Net::g_net.broadcastAttack(j);
}

// Only the host takes the exit portal, and only once every teammate that is still up stands in the boss room
static bool netHostMayAdvance() {
    if (!netActive()) return true;
    if (Net::g_net.mode != Net::Mode::host) {
        showToast("Waiting for host at portal...", Gfx::COL_MINT);
        return false;
    }
    for (const auto& kv : s_remote) {
        const RemotePlayer& rp = kv.second;
        if (!rp.downed && (rp.gx != s_floor.bossGx || rp.gy != s_floor.bossGy)) {
            showToast("Waiting for teammates in Boss Room!", Gfx::COL_YELLOW);
            return false;
        }
    }
    return true;
}

static void netOnPillarUse(RoomData& r, int idx) {
    if (!netActive()) return;
    NJson j = netInteractBase("pillar_use", r.gx, r.gy);
    j.set("uses", idx);
    Net::g_net.broadcastInteract(j);
}

// ---------------------------------------------------------------------------------------------
// A teammate's attack (Phaser spawnWeaponAttack with isLocal = false): the swing / shot is replayed for show, the damage is theirs
// ---------------------------------------------------------------------------------------------
struct RemoteSlash {
    SlashFx fx;
    int x = 0, y = 0;
    std::string peer;
    bool active = false;
};
static constexpr int MAX_REMOTE_SLASHES = 6;
static RemoteSlash s_remoteSlashes[MAX_REMOTE_SLASHES];

static void netAddRemoteSlash(const SlashFx& fx, int x, int y, const std::string& peer) {
    RemoteSlash* slot = &s_remoteSlashes[0];
    for (auto& s : s_remoteSlashes) {
        if (!s.active) { slot = &s; break; }
        if (s.fx.timerMs < slot->fx.timerMs) slot = &s;
    }
    slot->fx = fx;
    slot->x = x;
    slot->y = y;
    slot->peer = peer;
    slot->active = true;
}

static void netUpdateRemoteSlashes(int dt) {
    for (auto& s : s_remoteSlashes) {
        if (!s.active) continue;
        s.fx.timerMs -= dt;
        if (s.fx.timerMs <= 0) s.active = false;
    }
}

static void netRenderRemoteSlashes(int camX, int camY) {
    for (const auto& s : s_remoteSlashes) {
        if (!s.active) continue;
        int x = s.x, y = s.y;
        auto it = s_remote.find(s.peer);
        if (it != s_remote.end()) { x = (int)std::lround(it->second.x); y = (int)std::lround(it->second.y); }
        renderSlashFx(s.fx, x - camX, y - camY);
    }
}

// Visual-only shots fly straight and vanish on walls / after their life; they never hit enemies or the local player
static void netUpdateVisualProjectile(Projectile& pr, RoomData& r) {
    if (pr.boomerang && !pr.returning && pr.lifeMs <= 600) { // boomerangs turn around halfway
        pr.returning = true;
        pr.vxFx = -pr.vxFx;
        pr.vyFx = -pr.vyFx;
    }
    pr.xFx += pr.vxFx;
    pr.yFx += pr.vyFx;
    const int px = toInt(pr.xFx), py = toInt(pr.yFx);
    if (px < 0 || py < 0 || isTileSolid(r, px / TILE_SIZE, py / TILE_SIZE)) {
        spawnBurst(px, py, pr.tint24 ? pr.tint24 : 0xffffff, 2);
        pr.active = false;
    }
}

static void netReplayRemoteAttack(const NJson& ev, const std::string& peer) {
    if ((int)ev.get("gx").asInt(-1) != s_player.gx || (int)ev.get("gy").asInt(-1) != s_player.gy) return;
    RoomData& r = curRoom();
    const int x = (int)ev.get("x").asInt(88), y = (int)ev.get("y").asInt(88);
    const int16_t ang = (int16_t)radToBrad(ev.get("angle").asNumber(0));
    const std::string id = ev.get("weaponId").asString("");
    const fx32 c = fxCos(ang), s = fxSin(ang);

    s_netVisualProj = true;
    struct Reset { ~Reset() { s_netVisualProj = false; } } reset;

    if (id == "syringe_shot") {
        g_audio.playSfx(SfxId::shoot);
        wNewProj(toFx(x), toFx(y), ang, 240, 0, 1400, wProjSpr("proj_orb"), 0x66ffd9);
        return;
    }
    const Data::WeaponDef* w = Data::findWeapon(id.c_str());
    if (!w) return;
    const WStyle st = w->style;
    const std::string_view wid(w->id);
    const uint32_t color = wColor24(w->color15);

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
        f.range = pierce ? wRayReach(r, x, y, c, s, w->range, 4) : w->range;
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
        return;
    }

    if (wid == "frost_needle") {
        g_audio.playSfx(SfxId::stab);
        const int reach = wRayReach(r, x, y, c, s, 32, 4);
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
        const int len = wRayReach(r, x, y, c, s, w->range, 4);
        wSpawnBolt(x, y, x + toInt(c * len), y + toInt(s * len));
        spawnBurst(x + toInt(c * len), y + toInt(s * len), 0x6ef3ff, 5);
        return;
    }
    if (st == WStyle::necromancy_staff) { g_audio.playSfx(SfxId::necromancy); return; }
    if (st == WStyle::prism_bounce) { g_audio.playSfx(SfxId::laser_powerup); return; }
    if (st == WStyle::flamethrower || st == WStyle::beam_prism) return;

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
