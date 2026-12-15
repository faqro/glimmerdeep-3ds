#include "scenes.hpp"
#include "scene_ui.hpp"
#include "../core/input.hpp"
#include "../core/audio.hpp"
#include "../core/rng.hpp"
#include "../core/username.hpp"
#include "../gfx/font.hpp"
#include "../gfx/renderer.hpp"
#include "../net/net.hpp"
#include <3ds.h>
#include <cstdio>
#include <cstring>
#include <string>

using Net::g_net;

// ---- CO-OP menu ----
namespace {

constexpr int ROW_HOST = 0, ROW_JOIN = 1, ROW_NAME = 2, ROW_SKIN = 3, ROW_NET = 4, ROW_BACK = 5, ROW_COUNT = 6;
constexpr int BTN_TX = 3, BTN_W = 26, BTN_TY0 = 1, BTN_STEP = 3;
int s_focus = 0;
char s_status[64] = "";
bool s_autoDone = false;

const char* const CODE_CHARS = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";

void label(int row, char* out, size_t n) {
    auto& st = g_net.settings();
    switch (row) {
        case ROW_HOST: std::snprintf(out, n, "CREATE CO-OP"); break;
        case ROW_JOIN: std::snprintf(out, n, "JOIN CO-OP"); break;
        case ROW_NAME: std::snprintf(out, n, "NAME: %s", st.name.c_str()); break;
        case ROW_SKIN: std::snprintf(out, n, "SKIN: %s", st.paletteId.c_str()); break;
        case ROW_NET: std::snprintf(out, n, "NET: %s", st.backend == Net::Backend::mqtt ? "MQTT" : "NOSTR"); break;
        default: std::snprintf(out, n, "BACK"); break;
    }
}

void redraw() {
    Gfx::clearText(false);
    Gfx::clearText(true);
    Gfx::g_renderer.clearSubUi();
    Gfx::drawTextCentered(false, 4, "CO-OP", Gfx::COL_PINK);
    Gfx::drawTextCentered(false, 7, "Play with up to 4 adventurers", Gfx::COL_WHITE);
    Gfx::drawTextCentered(false, 9, "on the 3DS or in the browser", Gfx::COL_WHITE);
    Gfx::drawTextCentered(false, 12, "CREATE shows a 4-letter code;", Gfx::COL_GRAY);
    Gfx::drawTextCentered(false, 14, "friends type it under JOIN.", Gfx::COL_GRAY);
    Gfx::drawTextCentered(false, 17, "Needs an internet connection.", Gfx::COL_GRAY);
    if (s_status[0]) Gfx::drawTextCentered(false, 20, s_status, Gfx::COL_ROSE);
    for (int i = 0; i < ROW_COUNT; i++) {
        char buf[40];
        label(i, buf, sizeof(buf));
        SceneUi::drawButton(BTN_TX, BTN_TY0 + i * BTN_STEP, BTN_W, buf, i == s_focus);
    }
}

void goBack() {
    g_audio.playSfx(SfxId::hit);
    g_scenes.start(SceneId::menu);
}

void doHost() {
    s_status[0] = '\0';
    g_net.hostGame();
    if (!g_net.connectionError.empty()) {
        std::snprintf(s_status, sizeof(s_status), "%.40s", g_net.connectionError.c_str());
        g_net.disconnect();
        redraw();
        return;
    }
    g_scenes.start(SceneId::lobby);
}

void doJoin(const char* presetCode) {
    s_status[0] = '\0';
    char code[8] = {};
    if (presetCode && presetCode[0]) {
        std::snprintf(code, sizeof(code), "%s", presetCode);
    } else if (!SceneUi::textInput("Invite code (4 letters)", "", 4, code, sizeof(code), CODE_CHARS) || !Net::Session::validInviteCode(code)) {
        std::snprintf(s_status, sizeof(s_status), "Enter a 4-letter code");
        redraw();
        return;
    }
    g_net.joinGame(code);
    if (!g_net.connectionError.empty()) {
        std::snprintf(s_status, sizeof(s_status), "%.40s", g_net.connectionError.c_str());
        g_net.disconnect();
        redraw();
        return;
    }
    g_scenes.start(SceneId::lobby);
}

void activate(int row) {
    g_audio.playSfx(SfxId::pickup);
    auto& st = g_net.settings();
    switch (row) {
        case ROW_HOST: doHost(); break;
        case ROW_JOIN: doJoin(nullptr); break;
        case ROW_NAME: {
            char buf[16];
            if (SceneUi::textInput("Your name", st.name.c_str(), 12, buf, sizeof(buf))) {
                st.name = sanitizeUsername(buf);
                g_net.saveSettings();
            }
            redraw();
            break;
        }
        case ROW_SKIN:
            st.paletteId = Net::paletteId(Net::paletteIndex(st.paletteId) + 1);
            g_net.saveSettings();
            redraw();
            break;
        case ROW_NET:
            st.backend = st.backend == Net::Backend::mqtt ? Net::Backend::nostr : Net::Backend::mqtt;
            g_net.saveSettings();
            redraw();
            break;
        default: goBack(); break;
    }
}

} // namespace

void coopSceneEnter() {
    g_net.disconnect();
    g_audio.setMusicTrack(MusicTrack::menu);
    SceneUi::setBackdrop(RGB15(1, 1, 4), RGB15(1, 1, 4));
    s_focus = 0;
    s_status[0] = '\0';
    Gfx::g_renderer.clearRoomMap();
    redraw();
}

void coopSceneUpdate() {
    auto& st = g_net.settings();
    if (!s_autoDone && (st.autoHost || !st.autoJoin.empty())) {
        s_autoDone = true; // test aid from net.cfg: skip the menu
        if (st.autoHost) { doHost(); return; }
        const std::string code = st.autoJoin;
        doJoin(code.c_str());
        return;
    }
    if (g_input.down & KEY_UP) {
        s_focus = (s_focus + ROW_COUNT - 1) % ROW_COUNT;
        g_audio.playSfx(SfxId::swing);
        redraw();
    } else if (g_input.down & KEY_DOWN) {
        s_focus = (s_focus + 1) % ROW_COUNT;
        g_audio.playSfx(SfxId::swing);
        redraw();
    } else if (g_input.down & (KEY_LEFT | KEY_RIGHT)) {
        if (s_focus == ROW_SKIN) {
            st.paletteId = Net::paletteId(Net::paletteIndex(st.paletteId) + ((g_input.down & KEY_LEFT) ? -1 : 1));
            g_net.saveSettings();
            g_audio.playSfx(SfxId::swing);
            redraw();
        } else if (s_focus == ROW_NET) {
            activate(ROW_NET);
        }
    } else if (g_input.interactDown()) {
        activate(s_focus);
        return;
    } else if (g_input.backDown()) {
        goBack();
        return;
    }
    for (int i = 0; i < ROW_COUNT; i++) {
        if (SceneUi::touchInTiles(BTN_TX, BTN_TY0 + i * BTN_STEP, BTN_W, 3)) {
            s_focus = i;
            activate(i);
            return;
        }
    }
}

void coopSceneRender() {
    Gfx::g_renderer.beginFrame();
    const int skin = Gfx::skinIndexOf(g_net.settings().paletteId.c_str());
    Gfx::g_renderer.setPlayerTintRgb(skin >= 0 ? 0 : Net::paletteTint(g_net.settings().paletteId));
    Gfx::g_renderer.drawTopPlayer(128, 20, ((int)(osGetTime() / 380)) & 1, false, false, false, skin);
    Gfx::g_renderer.setPlayerTintRgb(0);
    Gfx::g_renderer.endFrame();
}

// ---- Lobby ----
namespace {

constexpr int LBTN_TX = 7, LBTN_W = 18, LACT_TY = 7, LBACK_TY = 11, LNET_TY = 15;
bool s_ready = false;
bool s_dirty = true;
int s_ageMs = 0;
int s_phaseStartMs = 0;
constexpr int LOBBY_BACKEND_WINDOW_MS = 10000;
bool s_triedAlt = false;
bool s_timedOut = false;
Net::Backend s_initialBackend = Net::Backend::nostr;
char s_notice[48] = "";
int s_noticeMs = 0;

bool allReady() {
    if (g_net.players.empty()) return false;
    for (const auto& p : g_net.players) {
        if (!p.ready) return false;
    }
    return true;
}

void redrawLobbyBottom() {
    Gfx::clearText(true);
    Gfx::g_renderer.clearSubUi();
    Gfx::drawTextCentered(true, 2, "CO-OP LOBBY", Gfx::COL_PINK);
    if (g_net.mode == Net::Mode::host) {
        SceneUi::drawButton(LBTN_TX, LACT_TY, LBTN_W, "START RUN", allReady());
    } else {
        SceneUi::drawButton(LBTN_TX, LACT_TY, LBTN_W, s_ready ? "UNREADY" : "READY", true);
    }
    SceneUi::drawButton(LBTN_TX, LBACK_TY, LBTN_W, "BACK", false);
    if (g_net.mode == Net::Mode::client && g_net.players.size() <= 1) {
        char buf[24];
        std::snprintf(buf, sizeof(buf), "TRY %s", g_net.backend == Net::Backend::nostr ? "MQTT" : "NOSTR");
        SceneUi::drawButton(LBTN_TX, LNET_TY, LBTN_W, buf, false);
    }
}

void redrawLobbyTop() {
    Gfx::clearText(false);
    Gfx::drawTextCentered(false, 1, "CO-OP LOBBY", Gfx::COL_PINK);
    char buf[48];
    std::snprintf(buf, sizeof(buf), "CODE: %s", g_net.inviteCode.c_str());
    Gfx::drawTextCentered(false, 3, buf, Gfx::COL_YELLOW);
    int row = 6;
    for (const auto& p : g_net.players) {
        std::snprintf(buf, sizeof(buf), "%.12s%s", p.name.c_str(), p.isHost ? " [HOST]" : "");
        Gfx::drawText(false, 5, row, buf, Gfx::COL_WHITE);
        SceneUi::drawTextRight(false, 30, row, p.ready ? "READY" : "WAIT...", p.ready ? Gfx::COL_MINT : Gfx::COL_PINK);
        row += 3;
    }
    const int n = (int)g_net.players.size();
    if (g_net.rejoining()) {
        Gfx::drawTextCentered(false, 18, "Reconnecting to party...", Gfx::COL_YELLOW);
    } else if (!g_net.connectionError.empty() && n <= 1) {
        Gfx::drawTextCentered(false, 18, g_net.connectionError.substr(0, 31).c_str(), Gfx::COL_ROSE);
    } else if (g_net.mode == Net::Mode::host) {
        if (allReady()) std::snprintf(buf, sizeof(buf), "%d/4 Adventurers Ready", n);
        else std::snprintf(buf, sizeof(buf), "Waiting for all players to ready up...");
        Gfx::drawTextCentered(false, 18, buf, Gfx::COL_PURPLE);
    } else if (n <= 1) {
        if (s_timedOut) std::snprintf(buf, sizeof(buf), "No host found - check code/NET");
        else std::snprintf(buf, sizeof(buf), "Connecting to party (%s)...", g_net.backend == Net::Backend::mqtt ? "MQTT" : "NOSTR");
        Gfx::drawTextCentered(false, 18, buf, s_timedOut ? Gfx::COL_YELLOW : Gfx::COL_PURPLE);
    } else {
        std::snprintf(buf, sizeof(buf), "Connected (%d/4) - Waiting for host...", n);
        Gfx::drawTextCentered(false, 18, buf, Gfx::COL_PURPLE);
    }
    std::snprintf(buf, sizeof(buf), "%s  relays up: %d", g_net.backend == Net::Backend::mqtt ? "MQTT" : "NOSTR", g_net.relayCount());
    Gfx::drawTextCentered(false, 20, buf, Gfx::COL_GRAY);
    if (s_notice[0]) Gfx::drawTextCentered(false, 22, s_notice, Gfx::COL_YELLOW);
}

void notice(const char* text) {
    std::snprintf(s_notice, sizeof(s_notice), "%s", text);
    s_noticeMs = 2500;
    s_dirty = true;
}

void leaveLobby() {
    g_audio.playSfx(SfxId::hit);
    g_net.disconnect();
    g_scenes.start(SceneId::coop);
}

void mainAction() {
    if (g_net.mode == Net::Mode::host) {
        if (!allReady()) return;
        g_audio.playSfx(SfxId::unlock);
        const uint32_t seed = getDailySeed(0);
        g_net.broadcastStart(seed, 0);
        g_scenes.startMultiplayerRun(seed, 0);
        return;
    }
    s_ready = !s_ready;
    g_audio.playSfx(SfxId::pickup);
    g_net.broadcastLobbySelf(s_ready);
    s_dirty = true;
}

void tryOtherBackend() {
    g_audio.playSfx(SfxId::pickup);
    s_timedOut = false;
    g_net.switchBackend(g_net.backend == Net::Backend::nostr ? Net::Backend::mqtt : Net::Backend::nostr);
    g_net.broadcastLobbySelf(s_ready);
    s_dirty = true;
}

} // namespace

void lobbySceneEnter() {
    SceneUi::setBackdrop(RGB15(1, 1, 4), RGB15(1, 1, 4));
    Gfx::g_renderer.clearRoomMap();
    s_ready = g_net.mode == Net::Mode::host;
    s_dirty = true;
    s_ageMs = 0;
    s_phaseStartMs = 0;
    s_triedAlt = false;
    s_timedOut = false;
    s_notice[0] = '\0';
    s_initialBackend = g_net.backend;
    g_net.runActive = false;
    g_net.onLobbyUpdate = [] { s_dirty = true; };
    g_net.onConnectionError = [](const std::string&) { s_dirty = true; };
    g_net.onRejoin = [](bool failed) {
        s_ready = false;
        s_dirty = true;
        if (failed) s_timedOut = true;
        notice(failed ? "COULD NOT RECONNECT" : "RECONNECTING...");
    };    g_net.onHostMigrated = [](const std::string&, bool isLocalNewHost) {
        if (isLocalNewHost) s_ready = true;
        notice(isLocalNewHost ? "HOST LEFT - YOU ARE NOW HOST!" : "HOST MIGRATED");
    };
    g_net.onGameStart = [](uint32_t seed, int levelIndex, const Net::Json*) {
        g_audio.playSfx(SfxId::unlock);
        g_scenes.startMultiplayerRun(seed, levelIndex);
    };
    g_net.broadcastLobbySelf(s_ready);
}

void lobbySceneUpdate() {
    s_ageMs += 17;
    if (s_noticeMs > 0 && (s_noticeMs -= 17) <= 0) {
        s_notice[0] = '\0';
        s_dirty = true;
    }
    if (g_net.players.size() <= 1 && !g_net.rejoining()) {
        // Like the Phaser lobby, both signaling backends get a turn: a backend whose relays all fail is dropped after 3 s, otherwise a client
        // that finds no host within 10 s tries the other one for 10 s, then returns to the configured backend and reports the failure
        const bool failedEarly = !g_net.connectionError.empty() && g_net.relayCount() == 0 && s_ageMs - s_phaseStartMs > 3000;
        const bool isClient = g_net.mode == Net::Mode::client;
        const bool windowOver = isClient && s_ageMs - s_phaseStartMs > LOBBY_BACKEND_WINDOW_MS;
        if (!s_triedAlt && (failedEarly || windowOver) && !g_net.hasDirectPeers()) {
            s_triedAlt = true;
            s_phaseStartMs = s_ageMs;
            g_net.switchBackend(s_initialBackend == Net::Backend::nostr ? Net::Backend::mqtt : Net::Backend::nostr);
            g_net.broadcastLobbySelf(s_ready);
            notice(g_net.backend == Net::Backend::mqtt ? "TRYING MQTT..." : "TRYING NOSTR...");
        } else if (s_triedAlt && !s_timedOut && (failedEarly || windowOver)) {
            if (isClient && !g_net.hasDirectPeers() && g_net.backend != s_initialBackend) {
                g_net.switchBackend(s_initialBackend);
                g_net.broadcastLobbySelf(s_ready);
            }
            s_timedOut = true;
            s_dirty = true;
        }
    }

    if (g_input.interactDown()) mainAction();
    else if (g_input.backDown()) { leaveLobby(); return; }
    if (SceneUi::touchInTiles(LBTN_TX, LACT_TY, LBTN_W, 3)) mainAction();
    else if (SceneUi::touchInTiles(LBTN_TX, LBACK_TY, LBTN_W, 3)) { leaveLobby(); return; }
    else if (g_net.mode == Net::Mode::client && g_net.players.size() <= 1 && SceneUi::touchInTiles(LBTN_TX, LNET_TY, LBTN_W, 3)) tryOtherBackend();

    if (s_dirty) {
        s_dirty = false;
        redrawLobbyTop();
        redrawLobbyBottom();
    }
}

void lobbySceneRender() {
    Gfx::g_renderer.beginFrame();
    int row = 6;
    for (const auto& p : g_net.players) {
        const int skin = Gfx::skinIndexOf(p.paletteId.c_str());
        Gfx::g_renderer.setPlayerTintRgb(skin >= 0 ? 0 : Net::paletteTint(p.paletteId));
        Gfx::g_renderer.drawTopPlayer(8 * 3 + 4, row * 8 + 8, ((int)(osGetTime() / 380)) & 1, false, false, false, skin);
        row += 3;
    }
    Gfx::g_renderer.setPlayerTintRgb(0);
    Gfx::g_renderer.endFrame();
}
