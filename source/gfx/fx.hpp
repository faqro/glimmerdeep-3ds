#pragma once
// Visual effects quality: how many of the Phaser version's lights, ambient particles and weather the 3DS draws.
//
// The effect budget is picked per tier. AUTO (default) uses HIGH in solo play and MEDIUM in co-op (the network stack and the extra
// players cost frame time), and a frame-time governor steps it down when the game stops running at 60 fps. Pinning LOW / MEDIUM /
// HIGH in Settings turns the governor off.
#include <cstdint>

namespace Fx {

enum class Setting : uint8_t { automatic = 0, low, medium, high };
enum Tier : int { LOW = 0, MEDIUM = 1, HIGH = 2 };

void load();                           // reads sdmc:/3ds/glimmerdeep/video.cfg
Setting setting();
void cycleSetting(int dir);            // AUTO > LOW > MEDIUM > HIGH, saved immediately
void settingLabel(char* out, int n);   // "AUTO: HIGH", "LOW", ...

void startRun(int coopPlayers);        // 0 / 1 = solo; resets the governor
void frameTick();                      // once per gameplay frame

int tier();                            // effective tier right now

// Budgets derived from the tier
int rainDrops(bool acid);              // streaks of the level-1 / acid rain (level-1 rain is half of Phaser's old 34; acid 42)
int rainSplashes();                    // simultaneous ground splashes (Phaser: unlimited)
int windStreaks();                     // streaks of a wind gust (Phaser 24)
int fireflies(bool bigRoom, bool level7); // ambient motes per room (Phaser 6, 18 in big rooms)
int particles(int phaserCount);        // scales a Phaser particle burst (the DS always halved it)
bool propGlows();                      // lanterns, mushrooms, shrines, portal
bool lootGlows();                      // drops and enemy bullets
bool bulletGlows();

} // namespace Fx
