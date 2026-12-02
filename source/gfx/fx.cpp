#include "fx.hpp"
#include <3ds.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <sys/stat.h>

namespace Fx {

namespace {

constexpr const char* CFG_PATH = "sdmc:/3ds/glimmerdeep/video.cfg";

Setting s_setting = Setting::automatic;
int s_players = 0;
int s_penalty = 0; // governor: tiers taken away from AUTO

// Governor: 120-frame windows. Two slow windows in a row (a single hitch such as an SD write must not count) cost a tier, and a
// tier is only given back after 6 clean windows and at least a minute since the last drop.
int s_frames = 0;
uint64_t s_windowStart = 0;
int s_slowWindows = 0, s_goodWindows = 0;
uint64_t s_lockUntil = 0;

int baseTier() {
    switch (s_setting) {
        case Setting::low: return LOW;
        case Setting::medium: return MEDIUM;
        case Setting::high: return HIGH;
        default: return s_players > 1 ? MEDIUM : HIGH;
    }
}

void save() {
    mkdir("sdmc:/3ds", 0777);
    mkdir("sdmc:/3ds/glimmerdeep", 0777);
    if (FILE* f = std::fopen(CFG_PATH, "wb")) {
        static const char* const names[4] = { "auto", "low", "medium", "high" };
        std::fprintf(f, "effects=%s\n", names[(int)s_setting]);
        std::fclose(f);
    }
}

} // namespace

void load() {
    FILE* f = std::fopen(CFG_PATH, "rb");
    if (!f) return;
    char line[64];
    while (std::fgets(line, sizeof(line), f)) {
        if (std::strncmp(line, "effects=", 8) != 0) continue;
        if (std::strncmp(line + 8, "low", 3) == 0) s_setting = Setting::low;
        else if (std::strncmp(line + 8, "medium", 6) == 0) s_setting = Setting::medium;
        else if (std::strncmp(line + 8, "high", 4) == 0) s_setting = Setting::high;
        else s_setting = Setting::automatic;
    }
    std::fclose(f);
}

Setting setting() { return s_setting; }

void cycleSetting(int dir) {
    s_setting = static_cast<Setting>(((int)s_setting + (dir < 0 ? 3 : 1)) % 4);
    s_penalty = 0;
    save();
}

void settingLabel(char* out, int n) {
    static const char* const tiers[3] = { "LOW", "MEDIUM", "HIGH" };
    if (s_setting == Setting::automatic) std::snprintf(out, n, "< AUTO: %s >", tiers[tier()]);
    else std::snprintf(out, n, "< %s >", tiers[(int)s_setting - 1]);
}

void startRun(int coopPlayers) {
    s_players = coopPlayers;
    s_penalty = 0;
    s_frames = 0;
    s_slowWindows = s_goodWindows = 0;
    s_lockUntil = 0;
    s_windowStart = osGetTime();
}

void frameTick() {
    if (s_setting != Setting::automatic) return;
    if (++s_frames < 120) return;
    s_frames = 0;
    const uint64_t now = osGetTime();
    const uint64_t dur = now - s_windowStart;
    s_windowStart = now;
    if (dur > 2250) { // under ~53 fps
        s_goodWindows = 0;
        if (++s_slowWindows >= 2 && s_penalty < 2) {
            s_penalty++;
            s_slowWindows = 0;
            s_lockUntil = now + 60000;
        }
    } else {
        s_slowWindows = 0;
        if (dur < 2120 && ++s_goodWindows >= 6 && s_penalty > 0 && now >= s_lockUntil) {
            s_penalty--;
            s_goodWindows = 0;
            s_lockUntil = now + 60000;
        }
    }
}

int tier() { return std::max(0, baseTier() - s_penalty); }

int rainDrops(bool acid) {
    static const int normal[3] = { 14, 24, 34 }, acidic[3] = { 18, 30, 42 };
    return (acid ? acidic : normal)[tier()];
}
int rainSplashes() {
    static const int n[3] = { 0, 6, 14 };
    return n[tier()];
}
int windStreaks() {
    static const int n[3] = { 10, 16, 24 };
    return n[tier()];
}
int fireflies(bool bigRoom, bool level7) {
    const int full = bigRoom ? 18 : 6;
    switch (tier()) {
        case HIGH: return full;
        case MEDIUM: return full / 2;
        default: return level7 ? std::min(3, full) : 0;
    }
}
int particles(int phaserCount) {
    switch (tier()) {
        case HIGH: return std::max(1, phaserCount);
        case MEDIUM: return std::max(1, (phaserCount * 3 + 2) / 4);
        default: return std::max(1, phaserCount / 2);
    }
}
bool propGlows() { return tier() >= MEDIUM; }
bool lootGlows() { return tier() >= HIGH; }
bool bulletGlows() { return tier() >= HIGH; }

} // namespace Fx
