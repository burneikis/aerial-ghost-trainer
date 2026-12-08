# Aerial Ghost Trainer

A BakkesMod plugin for Rocket League that trains aerial car control in offline Free Play.
Ghost cars fly past your car one after another; match each ghost's orientation in time and get
judged Perfect / Great / Good / Miss.

It is an independent reimplementation inspired by TKO's closed-source
"Freeplay Directional Analog Training" plugin (BakkesMod plugin 924, by
[TKOLive](https://twitter.com/AYOITSTKO)). The original's behaviour was studied to recreate the
drill. No code, assets or promo from the original are included: the HUD is drawn with canvas
primitives and the sounds are synthesized. All credit for the drill idea goes to TKO.

![A ghost car flying in during a run](docs/drill-bots.jpg)

## Screenshots
The ghost bot hides just before it would touch your car, and its wireframe takes over at contact:

![Bot ghost handing off to its wireframe](docs/ghost-handoff.jpg)

Wireframe style (`agt_ghost_style 1`), with the dashed target outline on your car:

![Wireframe ghosts](docs/drill-wireframes.jpg)

## Install
1. Download `AerialGhostTrainer.dll` from the [latest release](../../releases/latest).
2. Copy it into `<BakkesMod folder>/bakkesmod/plugins/` (BakkesMod window: File > Open BakkesMod folder).
3. In the F6 console run `plugin load aerialghosttrainer`. To autoload, add the same line to
   `bakkesmod/cfg/plugins.cfg`.
4. Open offline Free Play and run `agt_start` (or use the settings window in F2 > Plugins).

## Commands
`agt_start`, `agt_restart`, `agt_pause`, `agt_stop`, `agt_status`

## Settings (cvars)
| Cvar | Meaning |
|---|---|
| `agt_difficulty` | 0-3 |
| `agt_run_length` | ghosts per run: 32 / 64 / 128 / 256 |
| `agt_dynamic` | default 1: hits make ghosts 5% faster, misses 10% slower (40%..200% of base time, settles near a 65% hit rate). 0 = fixed timings |
| `agt_upward_only` | ghost noses point level or above, like a real aerial |
| `agt_show_stick` | suggested input panel: your stick vs the suggested stick + air roll button |
| `agt_stick_invert_y` | flip the stick panel vertically |
| `agt_air_roll_mode` | suggestion mode, see below |
| `agt_ghost_style` | 0 bot cars, 1 hitbox wireframes, 2 both |
| `agt_mute_ghosts` | turn off ghost engine/boost effects |
| `agt_volume` | sound volume |
| `agt_pin_camera` | pin the camera during a run |
| `agt_hint_time` | how early the target outline appears on your car (0 = off) |

Air roll modes (`agt_air_roll_mode`):
- 0 directional air roll both ways, 1 left only, 2 right only (rolls the long way round instead
  of suggesting the other button), 3 free air roll (analog roll).
- 4/5 tornado spin: air roll left/right held the whole time; only the nose direction is judged.
  A planner (RocketSim air-control model) tells you where to push or to hold the stick neutral,
  drawn as a ring around your car.
- 6/7 tornado with half stick: air roll left uses only the right half of the stick (7: right roll,
  left half); the roll brings the nose round to the usable side.

Session history is written to `bakkesmod/data/AerialGhostTrainer/sessions.csv`, labelled with the
variant (e.g. `Medium dynamic upward nose-only`).

## Differences from TKO's plugin (v2.3.3)
Base drill (timings, spawn spots, judging, scoring, sounds) behaves the same; the rest is opt-in.
- No memory patching. Ghost collision is disabled with SDK calls (`SetBlockRigidBody2(0)`), and a
  ghost bot is hidden (wireframe shown instead) while its hitbox would overlap yours.
- Commands/cvars are named `agt_*`.
- Added: dynamic timing, suggested input panel, air roll / tornado modes, upward-only ghosts,
  ghost styles, and settings for previously fixed values.
- Robust Free Play detection, ball cam handled via camera state, bots re-validated every tick,
  all commands usable over RCON.

## Building
The plugin is cross-compiled on Linux with clang-cl + lld-link against the MSVC CRT / Windows SDK
fetched by [xwin](https://github.com/Jake-Shadle/xwin). Releases are built by GitHub Actions
(`.github/workflows/release.yml`) on every `v*` tag.

```sh
git clone --recursive <this repo>     # or: git submodule update --init
cargo install xwin                    # or download a release binary
xwin --accept-license --arch x86_64 --sdk-version 10.0.22621 splat --output tools/xwin  # accepts the Microsoft license
plugin/build.sh                       # -> plugin/build/AerialGhostTrainer.dll
plugin/build.sh test                  # native unit tests for the drill logic
```

Needs `clang-cl`, `lld-link` (LLVM) and `python3`. `XWIN=<dir>` overrides the xwin location,
`AGT_VERSION=x.y.z` overrides the version string.

Layout:
- `plugin/src/DrillCore.*` pure drill logic and math (unit tested)
- `plugin/src/AerialGhostTrainer.*` hooks, car hold, camera pin, commands, settings window
- `plugin/src/GhostBots.cpp` bot pool: spawn, re-validate every tick, drive, deferred removal
- `plugin/src/Hud.cpp` canvas HUD + outlines
- `plugin/tools/rcon.py` send console commands to the running game over BakkesMod RCON (dev tool)
- `third_party/` BakkesMod SDK and plugin template (ImGui) as git submodules

## Release
```sh
git tag v1.1.0 && git push origin v1.1.0
```
The workflow runs the unit tests, builds the DLL with the tag as version and attaches it to a
GitHub release.

## License
MIT, see [LICENSE](LICENSE). Not affiliated with Psyonix, Epic Games, BakkesMod or TKO.
