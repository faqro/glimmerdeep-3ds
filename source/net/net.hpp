#pragma once
// Peer-to-peer co-op over Wiistero (a Trystero 0.27.0 compatible client), wire-compatible with the Phaser version's
// MultiplayerSystem.ts: same appId, room naming ("gd-" + invite code), action names and JSON payloads, so a 3DS can host or join
// a room together with browsers.
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>
#include "lite_feed.hpp"
#include "wiistero/wiistero.hpp"

namespace Net {

using Json = wiistero::Json;

enum class Mode : uint8_t { solo = 0, host, client };
enum class Backend : uint8_t { nostr = 0, mqtt };

inline constexpr int MAX_PLAYERS = 4;

struct LobbyPlayer {
    std::string peerId;
    std::string uid;
    std::string name;
    std::string paletteId;
    bool ready = false;
    bool isHost = false;
    int64_t joinedAt = 0; // ms since the epoch, 0 for the original host (earliest joiner becomes host after a migration)
    Lite::Caps caps;
};

// Skins (PLAYER_PALETTES in the Phaser data/palettes.ts)
int paletteCount();
const char* paletteId(int i);
int paletteIndex(const std::string& id);
// Multiplicative sprite tint (0xRRGGBB) that approximates a skin on the 3DS's single player sprite; 0xFFFFFF for unknown ids
uint32_t paletteTint(const std::string& id);

// Persistent multiplayer settings (sdmc:/3ds/glimmerdeep/net.cfg)
struct Settings {
    std::string name = "3DS";
    std::string paletteId = "lavender";
    Backend backend = Backend::nostr;
    std::string nostrRelays; // space separated wss:// URLs; empty = built-in subset of the Phaser version's list
    std::string mqttBrokers;
    bool verifyTls = true;
    bool verboseLog = false;
    // Test aids (net.cfg): start hosting / joining as soon as the CO-OP menu opens
    bool autoHost = false;
    std::string autoJoin;
};

class Session {
public:
    Mode mode = Mode::solo;
    Backend backend = Backend::nostr;
    std::string inviteCode;
    std::string localPeerId = "local";
    std::string localUid;
    std::string localName = "3DS";
    std::string localPaletteId = "lavender";
    int64_t localJoinedAt = 0;
    std::vector<LobbyPlayer> players; // insertion ordered, like the Phaser Map
    std::string connectionError;

    // ---- life cycle ----
    Settings& settings() { return settings_; }
    void loadSettings();
    void saveSettings();
    // Brings the network stack and Wiistero up (first use only; later calls return the first result). Returns false with lastError().
    bool ensureStarted();
    const std::string& lastError() const { return lastError_; }
    void hostGame();
    void joinGame(const std::string& code);
    void switchBackend(Backend b); // lobby: rejoin the same code over the other signaling backend (not saved to net.cfg)
    void disconnect();            // leaves the room and returns to solo; keeps the library running
    void shutdown();
    void update();                // call once per frame: pumps Wiistero (all callbacks below run here)
    bool inRoom() const { return room_ != nullptr; }
    // True after the console woke from sleep until the room is rejoined (a co-op run: the host's start message, the lobby: the host's info)
    bool rejoining() const { return rejoining_; }
    bool runActive = false; // set by the scenes: a co-op run is under way (true) or the lobby is open (false)

    // ---- roster ----
    LobbyPlayer* findPlayer(const std::string& peerId);
    LobbyPlayer* self() { return findPlayer(localPeerId); }
    bool isHost() const { return mode == Mode::host; }
    bool hasDirectPeers() const;
    bool isDirectPeer(const std::string& id) const { return directPeers_.count(id) != 0; }
    int relayCount() const { return relaysUp_; }
    static std::string newInviteCode();
    static bool validInviteCode(const std::string& code);

    // ---- sending (all no-ops outside a room) ----
    void broadcastLobbySelf(bool ready);
    void broadcastStart(uint32_t seed, int levelIndex);
    void sendStartToPeer(const std::string& peer, uint32_t seed, int levelIndex, const Json* restorePlayer);
    void broadcastPlayerState(const Json& state);
    void broadcastWorldSync(const Json& sync);
    void broadcastRoomSync(const Json& sync);
    void broadcastAttack(const Json& ev);
    void broadcastInteract(const Json& ev);
    void broadcastPlayAgain();
    void broadcastChat(const std::string& text);

    // ---- events (set by the active scene; cleared by disconnect()) ----
    std::function<void()> onLobbyUpdate;
    std::function<void(uint32_t seed, int levelIndex, const Json* restorePlayer)> onGameStart;
    std::function<void(const Json& state, const std::string& fromPeer)> onRemotePlayerState;
    std::function<void(const Json& sync)> onWorldSync;
    std::function<void(const Json& sync, const std::string& fromPeer)> onRoomSync;
    std::function<void(const Json& ev, const std::string& fromPeer)> onRemoteAttack;
    std::function<void(const Json& ev, const std::string& fromPeer)> onRemoteInteract;
    std::function<void(const std::string& peerId, const LobbyPlayer& info)> onPeerJoined;
    std::function<void(const std::string& peerId, const LobbyPlayer* leaving)> onPeerLeft;
    std::function<void(const std::string& newHostPeerId, bool isLocalNewHost)> onHostMigrated;
    std::function<void()> onPlayAgain;
    std::function<void(const std::string& sender, const std::string& text)> onChatMessage;
    std::function<void(const std::string& message)> onConnectionError;
    // A rejoin after sleep started (failed == false) or was given up (failed == true)
    std::function<void(bool failed)> onRejoin;

    // ---- diagnostics ----
    void log(const char* fmt, ...) __attribute__((format(printf, 2, 3)));
    const std::vector<std::string>& logLines() const { return logLines_; }

private:
    enum Channel { CH_LOBBY, CH_START, CH_PSTATE, CH_WSYNC, CH_RSYNC, CH_ATTACK, CH_INTERACT, CH_PLAYAGAIN, CH_CHAT, CH_PEER_LEFT, CH_COUNT };
    static const char* channelName(int ch);

    Settings settings_;
    // One Wiistero client for the whole run; Client::setStrategy(strategy, urls) points it at Nostr or MQTT before each join.
    bool started_ = false;
    bool startFailed_ = false;
    wiistero::WiisteroConfig makeConfig(Backend b) const;
    void connectRoomAnyBackend(const std::string& code, bool isHost);
    std::string lastError_;
    std::unique_ptr<wiistero::Client> client_;
    std::shared_ptr<wiistero::Room> room_;
    wiistero::Action act_[CH_COUNT];
    wiistero::Action relayAct_;
    std::vector<wiistero::Unsubscribe> unsubs_;
    std::set<std::string> directPeers_;
    std::map<std::string, int64_t> lastSeen_; // peerId -> local ms
    std::set<std::string> seenRelay_;
    std::vector<std::string> seenRelayOrder_;
    int relaySeq_ = 0;
    int relaysUp_ = 0;
    int64_t nextHeartbeatMs_ = 0;
    Lite::Sender lite_; // paces what lite peers (the DS) get from us
    Lite::Caps localCaps() const;
    void announceLinks();
    void sendFeed(int ch, const Json& data);
    std::vector<std::string> logLines_;
    FILE* logFile_ = nullptr;
    bool rejoining_ = false;
    bool rejoinHost_ = false;   // we were the host: host the room again if nobody else took it over
    bool rejoinAsHost_ = false;
    std::string rejoinCode_;
    int64_t rejoinNextTryMs_ = 0;
    int64_t rejoinGiveUpMs_ = 0;
    int64_t rejoinStartWaitMs_ = 0;

    void connectRoom(const std::string& code, bool isHost);
    void setupRoom();
    int64_t nowMs() const;
    int64_t epochMs() const;
    Json lobbyJson(const LobbyPlayer& p) const;
    static LobbyPlayer lobbyFrom(const Json& j, const std::string& peerId);
    void sendChannel(int ch, const Json& data, const std::string& target, bool alwaysRelayBroadcast);
    void sendRelay(int ch, const Json& data, const std::string& to, const std::string& from, const std::string& excludePeer,
                   bool directCopy = false);
    void sendRelayPeerLeft(const std::string& leftId, const std::string& excludePeer);
    bool markSeenRelay(const std::string& id);
    void dispatch(int ch, const Json& data, const std::string& fromPeer, bool viaRelay);
    void handleLobby(const Json& info, const std::string& fromPeer);
    void handleRelay(const Json& env, const std::string& ctxPeer);
    void handlePeerJoin(const std::string& peerId);
    void handlePeerLeaveRoom(const std::string& peerId);
    void handlePeerLeave(const std::string& peerId);
    void syncRosterFromHost(const Json& lobbyPlayers);
    void heartbeat();
    void clearCallbacks();
    void teardownRoom();
    void dropConnection();
    void handleWake();
    void updateRejoin();
    void failRejoin();
    std::vector<std::string> relayUrls(Backend b) const;
    void reportError(const std::string& msg);
};

extern Session g_net;

} // namespace Net
