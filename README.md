# Glimmerdeep

16-bit top-down cozy dungeon roguelike for the Nintendo 3DS, built with devkitARM + libctru (citro2d / citro3d for rendering, NDSP for audio) in C++.

Port of [the original game built in Phaser](https://github.com/faqro/glimmerdeep), via its [Nintendo DS port](https://github.com/faqro/glimmerdeep-ds). Today's seeded floors are the same as the Phaser version's for the same date.

## Requirements

- [devkitPro](https://devkitpro.org/wiki/Getting_Started) with the `3ds-dev` group: devkitARM, libctru, citro2d, citro3d, `grit`, `smdhtool`, `3dsxtool` and `make`.
  - Windows: install with the devkitPro installer, then build from the devkitPro MSYS2 shell (`DEVKITPRO` and `DEVKITARM` are set there).
  - Linux / macOS: `dkp-pacman -S 3ds-dev`, then `export DEVKITPRO=/opt/devkitpro DEVKITARM=/opt/devkitpro/devkitARM`.
- To download the pre-built co-op networking library (once): network access, plus PowerShell (Windows) or curl and 	ar with xz support (Linux / macOS). Nothing needs CMake or a Wiistero build.
- An emulator or a 3DS with custom firmware to run the `.3dsx`: [Azahar](https://azahar-emu.org/) works well.

## Build

Co-op uses [Wiistero](https://github.com/faqro/wiistero) (release 0.27.0a10), a Trystero-compatible WebRTC client. The game links the **pre-built** 3ds-armv6k pack that
[faqro/wiistero-homebrew](https://github.com/faqro/wiistero-homebrew/releases/tag/v0.27.0a10) publishes for each release; it is not compiled here. Download it once; this unpacks the
headers, the static libraries and the wiistero.mk (link order and --wrap options, included by the Makefile) into `netlib/` and checks the archive against the SHA-256 pinned in the script.
See [WIISTERO_ISSUES.md](WIISTERO_ISSUES.md) for what was found in the library:

```powershell
powershell -File tools/fetch_wiistero.ps1       # add -Force to download again
```

On Linux / macOS use the equivalent shell script: ash tools/fetch_wiistero.sh (--force to download again). To move to another Wiistero release, change 	ag and
sha256 (the rchive.sha256 field of the release's wiistero-<version>-3ds-armv6k.pack.json) at the top of both scripts and run them again; they replace the contents of 
etlib/.
Then, from the project folder:

```sh
make -j8          # produces glimmerdeep.3dsx (+ glimmerdeep.smdh)
make clean        # remove build output
```

`make` stops with an explanation if `netlib/wiistero.mk` is missing (download Wiistero first). The generated sprites (`gfx/`), game data (`source/data/`), and audio (`romfs/`) are checked in, so you do not need Node.js or the Phaser project just to build the game. The sound effects, music and the CA bundle (`romfs/cacert.pem`, used to verify the signaling relays' TLS certificates) are packed into the `.3dsx` as RomFS.

## Run

- **Azahar:** open `glimmerdeep.3dsx`.
- **3DS:** copy `glimmerdeep.3dsx` to `sdmc:/3ds/` and start it from the Homebrew Launcher. Sound needs the DSP firmware dumped to `sdmc:/3ds/dspfirm.cdc` (for example with [DSP1](https://github.com/zoogie/DSP1)); without it the game runs silently. On a New 3DS the game runs at the full 804 MHz clock.

### Controls

Two control schemes are available. **AUTO** (the default) picks the one that fits your hardware:

- **Classic** on a New 3DS (right stick = C-Stick) and on a 3DS / 2DS with a Circle Pad Pro attached;
- **Retro** otherwise.

The Circle Pad Pro cannot be queried directly: while the scheme is AUTO the game switches to classic as soon as the pad's stick or ZL / ZR is used. You can pin either scheme at any time in **Settings > GAME > CONTROLS**; **Settings > KEYS** lists the buttons of the active scheme.

In both schemes the **D-Pad and the left stick (Circle Pad) move** the player, A confirms / interacts and START pauses.

**Classic** (twin-stick, like the Phaser version's TWIN-STICK layout)

| Button | Action |
| :-- | :-- |
| Left stick / D-Pad | Move |
| Right stick | Aim (the aim direction follows the stick) |
| ZR / X | Attack / use active item (hold to auto-fire) |
| A | Interact / confirm |
| B | Dodge |
| Y | Drop held item |
| L / R | Previous / next inventory slot |
| SELECT | Open the map |
| START | Pause |

**Retro** (the original handheld layout)

| Button | Action |
| :-- | :-- |
| D-Pad / Circle Pad | Move / navigate menus |
| L / R | Rotate aim counter-clockwise / clockwise |
| B | Attack / use active item (hold to auto-fire) |
| A | Interact / confirm |
| Y | Dodge |
| X | Next inventory slot |
| START | Pause |
| SELECT | Drop held item |

Menus use the D-Pad / Circle Pad, A to confirm and B to go back. The bottom screen is also a touch screen: pick an inventory slot, open the map, shop and menu buttons.

### Visual effects

The 3DS version draws the lighting and weather of the Phaser version that the DS could not: additive soft glows (lava / acid, lanterns, mushrooms, healing shrines and altars, the exit portal, Level 7 sconces, meteor blazes, the final boss's heart, and halos under loot and coloured enemy bullets), ambient fireflies / embers, Phaser-style rain with ground splashes and wind-gust streaks, and alpha-fading, shrinking particles. Glows use a smooth bilinear 64x64 texture drawn with additive blending; the pixel art itself stays nearest-neighbour.

**Settings > GAME > VISUAL FX** picks how much of this is drawn:

| Setting | Effects |
| :-- | :-- |
| AUTO (default) | HIGH in solo, MEDIUM in co-op, and lowered automatically if the frame rate drops below ~53 fps for a few seconds |
| HIGH | everything: all glows, 6 (18 in large rooms) fireflies, 34 / 42 rain streaks + splashes, full particle bursts |
| MEDIUM | hazard, prop, shrine and portal glows, half the fireflies, 24 / 30 rain streaks, 3/4 particles |
| LOW | hazard glows only, no fireflies (a few embers on Level 7), 14 / 18 rain streaks, no splashes, half the particles |

Pinning HIGH / MEDIUM / LOW turns the automatic frame-rate governor off. The choice is stored in `sdmc:/3ds/glimmerdeep/video.cfg` (`effects=auto|low|medium|high`).

### Saving

Settings, journal discoveries, run stats and the local leaderboard are saved automatically to `sdmc:/3ds/glimmerdeep/glimmerdeep.sav`.

### Daily seed

PLAY SOLO starts today's seeded run, exactly like the Phaser game. The date comes from the console's clock, so a wrong clock gives a different dungeon. The first run plays the tutorial.

### Co-op (cross-play with the browser version)

**CO-OP** on the main menu plays with up to four adventurers, on 3DS consoles and in the Phaser game's browser lobby at the same time. It speaks the Phaser version's
protocol (app id `glimmerdeep-roguelike-v4`, room `gd-<code>`, the same lobby / start / `pstate` / `rsync` / `wsync` / `attack` / `interact` messages, relay envelopes,
host migration) over [Wiistero](https://github.com/faqro/wiistero).

- **CREATE CO-OP** shows a 4-letter code; friends enter it under **JOIN CO-OP** (3DS keyboard) or in the browser's lobby. Everyone presses READY, the host presses START RUN.
- **NAME / SKIN / NET** set your name, your skin (one of the eight classic skins; the player sprite is drawn in it) and the signaling backend (Nostr or MQTT). The setting only chooses which backend goes first: if its relays are unreachable (3 s) or a joining client finds no host (10 s), the other backend is tried automatically, like the browser lobby, before the lobby reports a failure. The TRY MQTT/NOSTR button switches by hand.
- In a run: teammates are drawn in the same room; the earliest-joined player in a room simulates its enemies, the others follow and send their damage to that player (the Phaser rules). Loot,
  crates, shop purchases, healing pillars, floor changes (any living player takes the portal once all of them are in the boss room), downed players (who stay down on the next floor until revived), revives (Revive Totem, Necromancy Altar, pillars, healing shrines, boss
  defeat) and "everyone is down" game over are shared. Teammates' weapon attacks (swings, thrusts, whips and shots, including the syringe) are replayed visually from their `attack` events; the
  damage itself still arrives as `enemy_hit` messages. Teammates are drawn with the skin they picked (all classic and DLC skins) and their pet follows them, both exactly as in the browser (including the reacting cloth cape of the Raider and Emperor skins); a 3DS can only
  choose the classic skins and has no pet of its own. The art comes from `romfs/gfx/skins.dat` and `source/gfx/skin_art.hpp`, regenerated from the Phaser sources by `tools/export_assets.mjs`
  (`GD_SKINS_ONLY=1 node tools/export_assets.mjs` rewrites just those two files). Fist punches and the held Flamethrower / beam weapons are broadcast too (the latter as an `attack` pulse every 100 ms while the button is held). Hit
  flashes, Sluggish / burning tints and particles, and enemy status effects (slowed, burning, frozen, bubbled) are shown on every peer: players' come from their `pstate`, enemies' from optional
  `slowedMs` / `burningMs` / `frostSlowMs` / `windSlowMs` / `frozenMs` / `bubbledMs` fields on the `rsync` enemies and a `status` object on `enemy_hit`.
  Every shot a player fires (weapons, star bomb, fireworks, hit effects...) is listed in the `projectiles` field of their live `pstate`, so all peers draw all of them; the replayed `attack` events
  just make them appear sooner and are merged with the listed copies. Consumables and items with a visible effect (potions, blink, grapple, swap orb, chaos dice, decoy, meteors, Tiny Comet trail...)
  are sent as an `attack` event whose `weaponId` is the item id (optional `tx`, `ty`, `roll`); the other peers only show the effect. Items that move or afflict enemies (gravity jar, hourglass,
  swap orb, whip) send an `enemy_move` interact event so the room's simulator applies them. The simulator's `rsync` also carries an optional `fx` object (Clockwork Witch laser `w`, Everheart thorns /
  shockwaves / tether `h`, Nyarlathotep arm and beam `n`, slime puddles `sp`) and a per-enemy `tn` tint (attack wind-ups), so the other peers draw those attacks and are hurt by the beams, thorns and
  shockwaves they can see. Still simulator-only: the Nyarlathotep arm's grab / throw, the falling item rain and the summoning circle. Co-op runs are not recorded in the leaderboard or the run history.
- Settings are stored in `sdmc:/3ds/glimmerdeep/net.cfg` (plain `key=value`: `name`, `palette`, `backend`, `nostr_relays`, `mqtt_brokers`, `verify_tls`, `verbose_log`). The default relays are a subset of the
  Phaser version's lists. `net.log` in the same folder has the connection log; the console's wall clock does not need to be right (Wiistero learns the offset from the relays).
- The player identity is kept in `identity.key` next to it.

Not yet shared with the browser version: teammate name labels and HUD hearts, spectating after you are downed, chat sending (incoming chat shows as a toast), play-again, mirror / block puzzles and
boss attack patterns when the 3DS is not the room's simulator (the boss moves and its projectiles are synced, its attacks are decided by whoever simulates the room), and enemy AI that targets
teammates (enemies simulated by a 3DS chase the 3DS player). Co-op has only been run in the Azahar emulator; see [WIISTERO_ISSUES.md](WIISTERO_ISSUES.md) for what was found in the library.

#### Testing co-op without a browser

`tools/netpeer/` has local Nostr + MQTT relays and a Node.js stand-in for the Phaser game's `MultiplayerSystem` built on the unmodified `trystero` packages:

```sh
cd tools/netpeer && npm install
node relay.mjs                                    # ws://127.0.0.1:7447 (Nostr) and a printed MQTT URL
node phaser-peer.mjs --role host --code TEST --relay ws://127.0.0.1:7447 --auto-start
```

Put `nostr_relays=ws://127.0.0.1:7447` and (to open the join dialog automatically) `autojoin=TEST` into `net.cfg`; `autohost=1` starts hosting as soon as the CO-OP menu opens. The mock
accepts commands through a file named `mock.cmd` in the temp folder (`join`, `leave`, `hit`, `revive`, `drop`, `gameover`, `level 1`...).

## Project layout

```
Makefile        devkitARM / libctru build, grit conversion of gfx/, RomFS packing
source/         C++ game code
  core/         input (both control schemes), audio (NDSP), save, fixed-point math, seeded RNG
  data/         generated from the Phaser data (do not edit by hand)
  game/         floor generation, items, puzzles, shared types
  gfx/          citro2d renderer (sprite atlas, depth-sorted sprite queue, additive glows), tile layers for text and UI, font, fx (effects quality tiers)
  net/          co-op session over Wiistero: lobby, relay envelopes, heartbeat, host migration, net.cfg (Phaser-compatible wire format)
  scenes/       menu, journal, leaderboard, settings, game over, credits, gameplay
gfx/            sprite atlases and splash (generated PNG + .grit files)
romfs/          sound effects (sfx/) and streamed music (bgm/), generated WAVs
netlib/         the pre-built Wiistero pack (git-ignored, downloaded by tools/fetch_wiistero.ps1)
tools/          asset / data / audio generators, the parity checker, fetch_wiistero.ps1 / fetch_wiistero.sh, the co-op test peer (netpeer/) and wiistero-patterns/ (reusable
                host election / heartbeat / relay fallback code moved out of the Wiistero library; not used by the 3DS build, see its README)
WIISTERO_ISSUES.md  findings about the Wiistero library from this integration
```

The gameplay view uses the whole 400x240 top screen; the menus, journal, settings and other screens keep the original 256x192 layout centred on the 400x240 top screen and the 320x240 bottom screen.

## Regenerating assets and data

These scripts read the Phaser project, which they expect at `C:/Users/faraa/OneDrive/Desktop/glimmerdeep`, and write into this project. Edit the paths at the top of each script if they live elsewhere. They need Node.js 22+, and `ffmpeg` on `PATH` for the audio and splash steps.

```sh
node tools/export_data.mjs       # source/data/*.hpp from the Phaser data files
node tools/export_assets.mjs     # gfx/*.png, gfx/*.grit and source/gfx/asset_ids.hpp (runs PixelArtGenerator)
node tools/export_nyar_art.mjs   # source/gfx/nyar_art.hpp: Nyarlathotep's baked body frames and tentacle blobs
./tools/convert_audio.ps1        # romfs/sfx/*.wav, romfs/bgm/*.wav, tone samples (PowerShell)
```

After regenerating, run `make` again.

## Checking that the dungeon matches Phaser

```powershell
.\tools\parity\verify_parity.ps1                      # today + the next 6 days
.\tools\parity\verify_parity.ps1 2026-12-24 2027-01-01
```

This runs the Phaser generator and the game's generator for each day and floor and diffs every room (layout, enemies, loot, shops, puzzles, and so on). It needs Node.js, WSL and `g++`.

## Releases

`.github/workflows/release.yml` builds `glimmerdeep.3dsx` in the `devkitpro/devkitarm` container (Wiistero is the pre-built pack, downloaded by `tools/fetch_wiistero.sh`). It runs when a GitHub release is published, attaching the `.3dsx` to the release, or manually (`workflow_dispatch`) with the app uploaded as a workflow artifact.

**TURN relay for co-op.** To let players behind strict NATs connect, set the repository variable `TURN_CREDENTIALS_URL` (Settings > Secrets and variables > Actions > Variables) to the URL of the Phaser version's turn-credentials Worker (the value used for its `VITE_TURN_CREDENTIALS_URL`). The release workflow bakes only that URL into the build; the game fetches short-lived Cloudflare TURN credentials from it over HTTPS when co-op starts (`source/net/turn_credentials.cpp`) and adds them to the default STUN servers. If the variable is not set, or the Worker cannot be reached, co-op uses STUN only. For a local build, put `#define GD_TURN_CREDENTIALS_URL "https://your-worker.example/"` in `source/net/turn_config.hpp` (git-ignored).
