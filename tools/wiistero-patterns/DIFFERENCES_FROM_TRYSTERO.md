# Game-specific code that does not belong in Wiistero

Personal reference, as of commit `b3293e3`. Wiistero should be a Trystero-compatible networking library that any
Wii / 3DS / desktop game can use. This lists the code, docs and tests in the repo that exist because of **Glimmerdeep's**
needs (or the Phaser game it mirrors), and where each piece should go instead. It is based on a grep for
`glimmerdeep|phaser` plus a read of the pattern code, so treat it as a checklist, not a guarantee of completeness.

Nothing here is in `src/`: the compiled library is clean. The problem is the public header, example, docs and tests.

## 1. Should move out (clearly game-specific)

### 1.1 `include/wiistero/patterns/patterns.hpp` (whole file)

The header's own first lines say it "mirrors the patterns Glimmerdeep implements on top of Trystero". It is header-only,
so it can be lifted out without touching the library.

| Class | What it encodes | Why it is game logic, not networking-library logic |
| --- | --- | --- |
| `HostElection` | Host = earliest joined / lowest peer id | A host/client model is a game design choice. Trystero is a full mesh with no host. The "Phaser-compatible `joinedAt` order" rule is Glimmerdeep's protocol. |
| `PeerHeartbeat` | Ping every 3 s, 2.5 s timeout, "stale" after 12 s | The numbers are tuned for that game's feel. The library already reports departures (`onPeerLeave`) and `Room::ping` is public, so a game can build this in a few lines. |
| `RelayFallback` | App-level envelope `{id, ttl, from, to, type, data}` forwarded through direct peers, ttl 3 | This is Glimmerdeep's own wire format on a shared `"relay"` action. It is **not** Trystero's `scale()`. A Phaser peer only understands it if it runs the same code, so Wiistero cannot present it as a protocol feature. |
| `ResilientRoom` | Nostr <-> MQTT failover on `relay-failed`, rejoin and re-run `setup` | Policy (when to give up on a backend, in what order, how often) belongs to the app. It also changes the shared `Client`'s strategy and relay URLs behind your back. |

It is pulled in by the umbrella header `include/wiistero/wiistero.hpp` (line 12), so every consumer compiles it and sees
the names whether or not they want them.

**Where it should go:** the Glimmerdeep repos (the 3DS and Phaser ones, so the two stay in step), or at most a separate
optional repo / CMake target such as `wiistero-patterns` that games opt into. Either way, remove the include from
`wiistero.hpp`.

### 1.2 `examples/game-multiplayer/main.cpp`

Written as "a game-style example mirroring how Glimmerdeep uses Trystero": `lobby` / `pstate` actions, `gd-` room codes,
heartbeat, host election, failover. It is built by default (`examples/CMakeLists.txt` lines 23 to 24).

**Where it should go:** the game repo. If a game-loop example is still wanted here, replace it with a small generic one
(a state broadcast action plus an `update()` loop) that does not use the pattern classes.

### 1.3 `docs/glimmerdeep.md`

A whole documentation page about one game. Linked from `README.md` (line 76) and `docs/3ds.md` (line 114). It also
carries guidance that is generic and should survive elsewhere: how to switch backends on one `Client` (see 3.2).

**Where it should go:** the game's own docs. Move the generic "switching backends on one Client" paragraph into
`docs/3ds.md` or a normal API doc, and drop the README bullet about the "patterns Glimmerdeep builds on Trystero".

### 1.4 Unit tests for the patterns (`tests/unit/test_api.cpp`)

`host_election_is_deterministic`, `relay_fallback_forwards_through_direct_peers` and `heartbeat_detects_stale_peers`
(lines 15 to 103) test code that should not be in the library. They move with the patterns.

## 2. Should be neutralised (names and comments that leak the game into generic places)

| Where | What | Fix |
| --- | --- | --- |
| `include/wiistero/config.hpp` line 113 | `trickleIce` comment: "Glimmerdeep uses false" | Say what the option does; drop the game name. |
| `docs/protocol/sdp-ice.md` line 9 | "`trickleIce: false`, used by Glimmerdeep" | Same. |
| `include/wiistero/patterns/patterns.hpp` header comment | Mentions Glimmerdeep | Goes away with 1.1. |
| `tests/interop/run-interop.mjs` line 18, `tests/hardware/run-hardware.mjs` line 197 | Scenario named "non-trickle (glimmerdeep config)" | Rename to "non-trickle". It is a generic configuration. |
| `tests/fixtures/generate.mjs` lines 31 and 72 (and the generated `trystero-0.27.0.json`) | App ids `glimmerdeep-roguelike-v1`, `glimmerdeep-phonepad-v1`, room `gd-AB12` used as test vectors | Harmless (they are only strings), but swap to neutral ids and regenerate the fixtures so the repo carries no game names. Regenerate with the script, do not hand-edit the golden file. |
| `README.md` lines 5 and 42 | "A Phaser game using the unmodified `trystero` ..." | Fine as a compatibility target, but "a browser app using Trystero" is more general. |

## 3. Borderline: generic in principle, but shaped by one game

These are my recommendations, not certainties.

### 3.1 Default `ice.dtlsRole = DtlsRole::Client`

The fix itself is a library fix (mbedTLS cannot be the DTLS server for current Chrome), so it belongs here. The *default*,
though, is a deviation from the standard (`actpass` offers) that every consumer inherits, found by one game against one
browser. Keep it, since it fixes a real interop failure for anyone talking to browsers, but Firefox and Safari are an
open risk and the evidence lives in the game's repo. A real-browser test in this repo would settle it.

### 3.2 `Client::setStrategy(strategy, relayUrls)`, `setRelayUrls()`, `reconnectWithStrategy(room, strategy[, relayUrls])`

* `setStrategy(strategy, urls)` and `setRelayUrls()`: **keep**. They close a real API gap (strategy and relay URLs could
  only change together) and any app mixing Nostr and MQTT needs them.
* `reconnectWithStrategy()`: **debatable**. It exists to serve the failover pattern ("leave and rejoin on the other
  backend") from 1.1 and is three lines on top of `setStrategy` + `joinRoom`. If the patterns move out, it can move
  with them or stay as a convenience.

### 3.3 Console-tuned `ResourceLimits` defaults and thread settings

`maxMessageBytes` 1 MiB, `maxPeers` 8, 256 KiB 3DS thread stacks and so on are sensible library defaults for consoles.
They are not game-specific; I list them only because they were chosen with a small-RAM target in mind.

## 4. Suggested order of work

1. Move `patterns.hpp`, its tests, `examples/game-multiplayer` and `docs/glimmerdeep.md` into the game repo (or a
   separate optional repo). Remove the include from `wiistero.hpp`, the example from `examples/CMakeLists.txt`, the
   README bullet and the `docs/3ds.md` link. This breaks anyone including `wiistero/patterns/patterns.hpp`.
2. Decide whether `reconnectWithStrategy()` stays.
3. Neutralise the names and comments in section 2 and regenerate the fixtures.
4. Keep the generic backend-switching explanation in `docs/3ds.md`, written without the game name.
