# Wiistero application patterns (moved out of the library)

These are the application-level patterns Glimmerdeep builds on top of Trystero rooms. They are Glimmerdeep's own protocol, not part
of Trystero's, so they used to sit in the Wiistero library (`wiistero/patterns/patterns.hpp`, the `game-multiplayer` example, the
`docs/glimmerdeep.md` page and three unit tests) and were moved here when Wiistero became a game-neutral library (v0.27.0a3).

**The 3DS game does not use this code.** `source/net/net.cpp` implements the same behaviors directly, and that is what runs on the
console. This folder keeps the reusable, unit-tested versions (for example for a second game, or to keep the Phaser game and the 3DS
game in step); it is not part of the 3DS build.

| Pattern | Class here | Where the 3DS game does it |
| --- | --- | --- |
| Host election / migration | `HostElection` | The host is the player with the earliest `joinedAt` (Phaser's rule), ties by peer id: `Session::handlePeerLeave` and the roster code in `net.cpp`. `joinedAt` comes from `wiistero::unixTime()`, which includes the relay clock correction. |
| Heartbeat / stale detection | `PeerHeartbeat` | Ping every 3 s (`HEARTBEAT_INTERVAL_MS`), a peer silent for more than 12 s (`PEER_STALE_TIMEOUT_MS`) is dropped: `Session::heartbeat`. |
| Mesh with relay fallback | `RelayFallback` | Envelope `{id, ttl, from, to, type, data}` on a shared `"relay"` action, ttl 3, de-duplicated by `id`: `Session::sendRelay` / `handleRelay`. It is the Phaser game's wire format, not Trystero's. |
| Signaling backend failover | `ResilientRoom` | The co-op lobby (`source/scenes/coop_scene.cpp`) and `Session::connectRoomAnyBackend` / `switchBackend` switch Nostr <-> MQTT on one `wiistero::Client` with `Client::setStrategy(strategy, relayUrls)`. |

## Building and running the tests (desktop)

```sh
cmake -S tools/wiistero-patterns -B build-patterns      # add -DWIISTERO_DIR=<path to a Wiistero checkout> to use a local one
cmake --build build-patterns
ctest --test-dir build-patterns --output-on-failure
```

Without `WIISTERO_DIR` the Wiistero release `v0.27.0a4` is fetched and built for the desktop (the 3DS pack in `netlib/` is a different build and is not used here).
The tests (`test_patterns.cpp`) are the three that lived in the Wiistero repo:
`host_election_is_deterministic`, `relay_fallback_forwards_through_direct_peers` and `heartbeat_detects_stale_peers`.
`example_main.cpp` is the old `game_multiplayer` example (`patterns_example --app my-game --room gd-AB12 [--strategy nostr|mqtt]`).

## Interoperability

All of this travels over ordinary Trystero actions (`makeAction`), so a Wiistero peer and a Trystero peer (browser or Node) running the same
pattern interoperate without changes to either library.
