#include "scenes.hpp"
#include "scene_ui.hpp"
#include "../core/input.hpp"
#include "../core/audio.hpp"
#include "../core/save.hpp"
#include "../gfx/fx.hpp"
#include "../core/rng.hpp"
#include "../gfx/font.hpp"
#include "../gfx/renderer.hpp"
#include <3ds.h>
#include <algorithm>
#include <cstdio>
#include <cstring>

namespace {

enum Tab { TAB_GAME = 0, TAB_AUDIO = 1, TAB_KEYS = 2 };
enum FocusArea { FOCUS_TABS, FOCUS_LIST, FOCUS_BACK };

const char* const TAB_LABELS[3] = { "GAME", "AUDIO", "KEYS" };
constexpr int TAB_TX[3] = { 1, 11, 21 };
constexpr int TAB_W = 10;
constexpr int TAB_TY = 2;
constexpr int LIST_TY = 6; // eight rows at two tiles each end just above the buttons; longer lists scroll
constexpr int LIST_VISIBLE = 8;
constexpr int BTN_TY = 21;
constexpr int BACK_TX = 2, CREDITS_TX = 18, BTN_W = 12;

struct Row {
    const char* label;
    void (*getValue)(char* out, int n);
    void (*onChange)(int dir);
};

int s_tab = TAB_GAME;
int s_focus = FOCUS_LIST;
int s_tabFocus = 0;
int s_listFocus = 0;
int s_listScroll = 0;
int s_bottomFocus = 0; // 0: BACK, 1: CREDITS
bool s_creditsOpen = false;

GameSettings& cfg() { return g_save.settings(); }

void commit() {
    g_audio.applySettings();
    g_save.markDirty(); // written by SceneManager::start() when the scene is left: a slider repeat must not block on SD / EEPROM writes
}

void onOff(char* out, int n, bool v) { std::snprintf(out, n, "%s", v ? "ON" : "OFF"); }

// ---- GAME tab ----
void valShake(char* o, int n) { onOff(o, n, cfg().screenShake); }
void chgShake(int) { g_audio.playSfx(SfxId::swing); cfg().screenShake = !cfg().screenShake; commit(); }
void valHints(char* o, int n) { onOff(o, n, cfg().showControlHints); }
void chgHints(int) { g_audio.playSfx(SfxId::swing); cfg().showControlHints = !cfg().showControlHints; commit(); }
void valSpeedrun(char* o, int n) { onOff(o, n, cfg().speedrunCounter); }
void chgSpeedrun(int) { g_audio.playSfx(SfxId::swing); cfg().speedrunCounter = !cfg().speedrunCounter; commit(); }
void valReplay(char* o, int n) { std::snprintf(o, n, "START >"); }
void chgReplay(int) {
    g_audio.playSfx(SfxId::pickup);
    g_scenes.setDifficulty(Difficulty::normal);
    g_scenes.startNewRun(true, getDailySeed(0), true);
}
void valAutoAim(char* o, int n) { onOff(o, n, cfg().autoFaceMove); }
void chgAutoAim(int) { g_audio.playSfx(SfxId::swing); cfg().autoFaceMove = !cfg().autoFaceMove; commit(); }
void valAimAssist(char* o, int n) { onOff(o, n, g_save.autoAim()); }
void chgAimAssist(int) { g_audio.playSfx(SfxId::swing); g_save.setAutoAim(!g_save.autoAim()); commit(); }
// OFF > IMMORTAL > TESTER > I+T. Takes effect on the next run; any cheat disables the local leaderboard / best-time records.
void valCheats(char* o, int n) {
    static const char* const NAMES[4] = { "OFF", "IMMORTAL", "TESTER", "I+T" };
    std::snprintf(o, n, "< %s >", NAMES[(int)cfg().cheatMode & 3]);
}
void chgCheats(int dir) {
    g_audio.playSfx(SfxId::swing);
    cfg().cheatMode = static_cast<CheatMode>(((int)cfg().cheatMode + (dir < 0 ? 3 : 1)) % 4);
    commit();
}

// AUTO follows the hardware (classic on a New 3DS or with a Circle Pad Pro, retro otherwise); RETRO / CLASSIC pin a scheme
void valScheme(char* o, int n) {
    const ControlScheme s = cfg().controlScheme;
    if (s == ControlScheme::automatic) std::snprintf(o, n, "< AUTO: %s >", g_input.classic() ? "CLASSIC" : "RETRO");
    else std::snprintf(o, n, "< %s >", s == ControlScheme::classic ? "CLASSIC" : "RETRO");
}
void chgScheme(int dir) {
    g_audio.playSfx(SfxId::swing);
    int v = (int)cfg().controlScheme + (dir < 0 ? 2 : 1);
    cfg().controlScheme = static_cast<ControlScheme>(v % 3);
    commit();
}

// Lights, ambient particles and weather: AUTO = HIGH in solo, MEDIUM in co-op, lowered further if the frame rate drops (gfx/fx.hpp)
void valFx(char* o, int n) { Fx::settingLabel(o, n); }
void chgFx(int dir) { g_audio.playSfx(SfxId::swing); Fx::cycleSetting(dir); }

const Row GAME_ROWS[] = {
    { "SCREEN SHAKE", valShake, chgShake },
    { "VISUAL FX", valFx, chgFx },
    { "CONTROLS", valScheme, chgScheme },
    { "CONTROL HINTS", valHints, chgHints },
    { "SPEEDRUN COUNTER", valSpeedrun, chgSpeedrun },
    { "REPLAY TUTORIAL", valReplay, chgReplay },
    { "AUTO-AIM ON MOVE", valAutoAim, chgAutoAim },
    { "AUTO AIM", valAimAssist, chgAimAssist },
    { "CHEATS", valCheats, chgCheats },
};

// ---- AUDIO tab ----
int stepVolume(int cur, int dir) {
    int next = cur + dir * 20;
    if (next > 100) return 0;
    if (next < 0) return 100;
    return next;
}
void valMaster(char* o, int n) { std::snprintf(o, n, "%s", cfg().muted ? "MUTED" : "ON"); }
void chgMaster(int) {
    cfg().muted = !cfg().muted;
    commit();
    if (!cfg().muted) g_audio.playSfx(SfxId::pickup);
}
void valMusic(char* o, int n) { std::snprintf(o, n, "< %d%% >", (int)cfg().musicVolume); }
void chgMusic(int dir) {
    g_audio.playSfx(SfxId::swing);
    cfg().musicVolume = (uint8_t)stepVolume(cfg().musicVolume, dir);
    commit();
}
void valSfx(char* o, int n) { std::snprintf(o, n, "< %d%% >", (int)cfg().sfxVolume); }
void chgSfx(int dir) {
    cfg().sfxVolume = (uint8_t)stepVolume(cfg().sfxVolume, dir);
    commit();
    g_audio.playSfx(SfxId::pickup);
}
void valTest(char* o, int n) { std::snprintf(o, n, "[PLAY]"); }
void chgTest(int) { g_audio.playSfx(SfxId::unlock); }

const Row AUDIO_ROWS[] = {
    { "MASTER AUDIO", valMaster, chgMaster },
    { "MUSIC VOLUME", valMusic, chgMusic },
    { "SFX VOLUME", valSfx, chgSfx },
    { "TEST SOUND", valTest, chgTest },
};

// KEYS tab: button -> action of the two control schemes
struct KeyRow { const char* button; const char* action; };
const KeyRow RETRO_KEYS[] = {
    { "D-PAD / L-STICK", "MOVE" },
    { "L / R", "AIM" },
    { "B", "ATTACK" },
    { "A", "INTERACT" },
    { "Y", "DODGE" },
    { "X", "NEXT SLOT" },
    { "START", "PAUSE" },
    { "SELECT", "DROP" },
};
const KeyRow CLASSIC_KEYS[] = {
    { "L-STICK / D-PAD", "MOVE" },
    { "R-STICK", "AIM" },
    { "ZR / X", "ATTACK" },
    { "A", "INTERACT" },
    { "B", "DODGE" },
    { "Y", "DROP" },
    { "L / R", "SLOT" },
    { "SELECT / START", "MAP / PAUSE" },
};

const char* const CREDIT_LINES = "Written by Faraaz Jan|Developed by Faraaz Jan|Created using devkitARM||"
                                 "Music licensed from MOJI, NearTheAtmosphere, and David Renda||"
                                 "Audio licensed from Vsessa, SolarPhasing, jeckkech, and Electrobuz";

const Row* rows() { return s_tab == TAB_GAME ? GAME_ROWS : AUDIO_ROWS; }
int rowCount() {
    if (s_tab == TAB_GAME) return (int)(sizeof(GAME_ROWS) / sizeof(GAME_ROWS[0]));
    if (s_tab == TAB_AUDIO) return (int)(sizeof(AUDIO_ROWS) / sizeof(AUDIO_ROWS[0]));
    return 0;
}

void drawCreditsTop() {
    Gfx::clearText(false);
    Gfx::drawTextCentered(false, 3, "GLIMMERDEEP", Gfx::COL_PINK);
    char line[64];
    int y = 6;
    const char* p = CREDIT_LINES;
    while (*p) {
        int n = 0;
        while (p[n] && p[n] != '|') n++;
        if (n > 0) {
            std::memcpy(line, p, (size_t)n);
            line[n] = '\0';
            y += SceneUi::drawWrapped(false, 1, y, 30, 3, line, Gfx::COL_WHITE, true);
        } else {
            y += 1;
        }
        p += n;
        if (*p == '|') p++;
    }
}

void redraw() {
    Gfx::clearText(false);
    Gfx::clearText(true);
    Gfx::g_renderer.clearRoomMap();
    Gfx::g_renderer.clearSubUi();

    if (s_creditsOpen) {
        drawCreditsTop();
        SceneUi::drawButton(11, 10, 10, "CLOSE", true);
        return;
    }

    Gfx::drawTextCentered(false, 4, "SETTINGS", Gfx::COL_PINK);
    Gfx::drawTextCentered(false, 8, "D-Pad / Stick: Change", Gfx::COL_GRAY);
    Gfx::drawTextCentered(false, 10, "L/R: Tab", Gfx::COL_GRAY);
    Gfx::drawTextCentered(false, 12, "A: Select | B: Back", Gfx::COL_GRAY);
    if (s_tab == TAB_AUDIO) {
        for (int i = 0; i < 4; i++) {
            if (g_audio.diagLine(i)[0]) Gfx::drawTextCentered(false, 15 + i, g_audio.diagLine(i), Gfx::COL_GRAY);
        }
    }
    Gfx::drawText(true, 1, 0, "SETTINGS", Gfx::COL_PINK);
    for (int t = 0; t < 3; t++) {
        bool selected = (t == s_tab);
        bool focused = (s_focus == FOCUS_TABS && t == s_tabFocus);
        Gfx::g_renderer.fillSubRect(TAB_TX[t], TAB_TY, TAB_W, 3, (selected || focused) ? Gfx::RT_UI_SLOT_SEL : Gfx::RT_UI_SLOT);
        int len = (int)std::strlen(TAB_LABELS[t]);
        Gfx::drawText(true, TAB_TX[t] + (TAB_W - len) / 2, TAB_TY + 1, TAB_LABELS[t],
                      focused ? Gfx::COL_YELLOW : (selected ? Gfx::COL_PINK : Gfx::COL_WHITE));
    }

    const char* section = s_tab == TAB_GAME ? "GAME OPTIONS" : (s_tab == TAB_AUDIO ? "AUDIO SETTINGS" : (g_input.classic() ? "CONTROLS: CLASSIC" : "CONTROLS: RETRO"));
    if (s_tab == TAB_KEYS) Gfx::drawTextCentered(true, 5, section, Gfx::COL_YELLOW); // the list tabs have no room for a heading above their eight rows

    if (s_tab == TAB_KEYS) {
        const bool classic = g_input.classic();
        const KeyRow* keys = classic ? CLASSIC_KEYS : RETRO_KEYS;
        const int keyCount = classic ? (int)(sizeof(CLASSIC_KEYS) / sizeof(CLASSIC_KEYS[0])) : (int)(sizeof(RETRO_KEYS) / sizeof(RETRO_KEYS[0]));
        for (int i = 0; i < keyCount; i++) {
            Gfx::drawText(true, 2, 6 + i * 2, keys[i].button, Gfx::COL_CYAN);
            SceneUi::drawTextRight(true, 29, 6 + i * 2, keys[i].action, Gfx::COL_WHITE);
        }
    } else {
        if (s_listFocus < s_listScroll) s_listScroll = s_listFocus;
        if (s_listFocus >= s_listScroll + LIST_VISIBLE) s_listScroll = s_listFocus - LIST_VISIBLE + 1;
        if (s_listScroll < 0 || rowCount() <= LIST_VISIBLE) s_listScroll = 0;
        const int shown = std::min(rowCount() - s_listScroll, LIST_VISIBLE);
        for (int v = 0; v < shown; v++) {
            const int i = s_listScroll + v;
            bool focused = (s_focus == FOCUS_LIST && i == s_listFocus);
            int ty = LIST_TY + v * 2;
            if (focused) Gfx::g_renderer.fillSubRect(0, ty, 32, 1, Gfx::RT_UI_PANEL, 15);
            char val[24];
            rows()[i].getValue(val, sizeof(val));
            Gfx::drawText(true, 1, ty, focused ? ">" : " ", Gfx::COL_YELLOW);
            Gfx::drawText(true, 3, ty, rows()[i].label, focused ? Gfx::COL_YELLOW : Gfx::COL_WHITE);
            SceneUi::drawTextRight(true, 30, ty, val, Gfx::COL_MINT);
        }
    }

    bool backFocus = (s_focus == FOCUS_BACK && s_bottomFocus == 0);
    bool creditsFocus = (s_focus == FOCUS_BACK && s_bottomFocus == 1);
    SceneUi::drawButton(BACK_TX, BTN_TY, BTN_W, "BACK", backFocus);
    SceneUi::drawButton(CREDITS_TX, BTN_TY, BTN_W, "CREDITS", creditsFocus);
}

void selectTab(int t) {
    if (s_tab == t) return;
    g_audio.playSfx(SfxId::swing);
    s_tab = t;
    s_tabFocus = t;
    s_listFocus = 0;
    s_focus = (t == TAB_KEYS) ? FOCUS_TABS : FOCUS_LIST;
    redraw();
}

void goBack() {
    g_audio.playSfx(SfxId::hit);
    g_scenes.start(SceneId::menu);
}

void openCredits() {
    g_audio.playSfx(SfxId::pickup);
    s_creditsOpen = true;
    redraw();
}

void closeCredits() {
    g_audio.playSfx(SfxId::hit);
    s_creditsOpen = false;
    redraw();
}

void changeRow(int dir) {
    if (rowCount() == 0) return;
    rows()[s_listFocus].onChange(dir);
    if (g_scenes.current() != SceneId::settings) return; // REPLAY TUTORIAL already switched scenes; redrawing would wipe the game's screens
    redraw();
}

void navigate(int dir) { // 0 up, 1 down, 2 left, 3 right
    if (s_focus == FOCUS_TABS) {
        if (dir == 2 || dir == 3) {
            g_audio.playSfx(SfxId::swing);
            s_tabFocus = (s_tabFocus + (dir == 2 ? 2 : 1)) % 3;
            s_tab = s_tabFocus;
            s_listFocus = 0;
        } else if (dir == 1) {
            g_audio.playSfx(SfxId::swing);
            s_focus = (s_tab == TAB_KEYS) ? FOCUS_BACK : FOCUS_LIST;
        } else {
            g_audio.playSfx(SfxId::swing);
            s_focus = FOCUS_BACK;
        }
    } else if (s_focus == FOCUS_LIST) {
        if (dir == 2 || dir == 3) {
            changeRow(dir == 2 ? -1 : 1);
            return;
        }
        g_audio.playSfx(SfxId::swing);
        if (dir == 0) {
            if (s_listFocus > 0) s_listFocus--;
            else s_focus = FOCUS_TABS;
        } else {
            if (s_listFocus + 1 < rowCount()) s_listFocus++;
            else s_focus = FOCUS_BACK;
        }
    } else {
        g_audio.playSfx(SfxId::swing);
        if (dir == 2 || dir == 3) s_bottomFocus = s_bottomFocus == 0 ? 1 : 0;
        else if (dir == 0) s_focus = (s_tab == TAB_KEYS) ? FOCUS_TABS : FOCUS_LIST;
        else s_focus = FOCUS_TABS;
    }
    redraw();
}

} // namespace

void settingsSceneEnter() {
    s_tab = TAB_GAME;
    s_tabFocus = 0;
    s_focus = FOCUS_LIST;
    s_listFocus = 0;
    s_listScroll = 0;
    s_bottomFocus = 0;
    s_creditsOpen = false;
    SceneUi::setBackdrop(RGB15(1, 1, 4), RGB15(1, 1, 4));
    redraw();
}

void settingsSceneUpdate() {
    if (s_creditsOpen) {
        if (g_input.interactDown() || g_input.backDown() || SceneUi::touchInTiles(11, 10, 10, 3)) closeCredits();
        return;
    }

    if (g_input.down & KEY_L) { selectTab((s_tab + 2) % 3); return; }
    if (g_input.down & KEY_R) { selectTab((s_tab + 1) % 3); return; }
    if (g_input.down & KEY_UP) { navigate(0); return; }
    if (g_input.down & KEY_DOWN) { navigate(1); return; }
    if (g_input.down & KEY_LEFT) { navigate(2); return; }
    if (g_input.down & KEY_RIGHT) { navigate(3); return; }
    if (g_input.backDown()) { goBack(); return; }
    if (g_input.interactDown()) {
        if (s_focus == FOCUS_TABS) selectTab(s_tabFocus);
        else if (s_focus == FOCUS_LIST) changeRow(1);
        else if (s_bottomFocus == 1) openCredits();
        else goBack();
        return;
    }

    for (int t = 0; t < 3; t++) {
        if (SceneUi::touchInTiles(TAB_TX[t], TAB_TY, TAB_W, 3)) { selectTab(t); return; }
    }
    const int shownRows = std::min(rowCount() - s_listScroll, LIST_VISIBLE);
    for (int v = 0; v < shownRows; v++) {
        if (SceneUi::touchInTiles(0, LIST_TY + v * 2, 32, 2)) {
            s_focus = FOCUS_LIST;
            s_listFocus = s_listScroll + v;
            changeRow(1);
            return;
        }
    }
    if (SceneUi::touchInTiles(BACK_TX, BTN_TY, BTN_W, 3)) { goBack(); return; }
    if (SceneUi::touchInTiles(CREDITS_TX, BTN_TY, BTN_W, 3)) { openCredits(); return; }
}

void settingsSceneRender() {
    Gfx::g_renderer.beginFrame();
    Gfx::g_renderer.endFrame();
}
