# tko-airroll

Reverse engineering + clean recreation of "TKO's Freeplay Directional Analog Training"
(BakkesMod plugin ID 924, v2.3.3, author TKOLive / @AYOITSTKO). Original is closed source.

## Changes / Additions
How the recreation (`plugin/`, Aerial Ghost Trainer) differs from TKO v2.3.3. Base drill (timings,
spawn spots, judging, scoring, sounds) is unchanged; everything below is opt-in or a cleanup.

Removed / replaced
- No self-promo (creator code / Twitch strings) and no copied code or assets (HUD is drawn with
  canvas primitives, sounds are synthesized).
- No memory patching: ghost collision is disabled with SDK calls (`SetBlockRigidBody2(0)`), and a
  ghost bot is hidden (wireframe shown instead) while its hitbox would overlap yours, instead of
  patching Bullet's collision mask.
- Commands/cvars renamed `tkoar_*` -> `agt_*`. Original only had difficulty and run length cvars.

Added
- **Dynamic timing** (`agt_dynamic`, default on): hits make ghosts 5% faster, misses 10% slower
  (40%..200% of base time). `agt_dynamic 0` = original fixed timings.
- **Suggested input panel** (`agt_show_stick`): the stick circle from the older build in TKO's demo
  video (not in v2.3.3). Shows your stick vs the suggested stick + air roll button.
  Drawn like the physical stick by default; `agt_stick_invert_y 1` flips it.
- **Air roll modes** (`agt_air_roll_mode`) for the suggestion:
  - 0 directional air roll both ways, 1 left only, 2 right only (rolls the long way round instead
    of suggesting the other button), 3 free air roll (analog roll).
  - 4/5 **tornado spin**: air roll left/right held the whole time; only the nose direction is judged.
    A planner (RocketSim air-control model) tells you where to push or to hold the stick neutral,
    drawn as a ring around your car.
  - 6/7 tornado with **half stick**: air roll left uses only the right half of the stick (7: right
    roll, left half); the roll brings the nose round to the usable side.
- **Upward ghosts only** (`agt_upward_only`): ghost noses point level or above, like a real aerial.
- **Ghost style** (`agt_ghost_style`): bot cars, hitbox wireframes, or both. `agt_mute_ghosts`
  turns off ghost engine/boost effects.
- Settings for things that were fixed: `agt_volume`, `agt_pin_camera`, `agt_hint_time` (how early
  the target outline appears on your car, 0 = off).
- Session labels in `sessions.csv` include the variant, e.g. `Medium dynamic upward nose-only`.
- Robustness: Free Play detection that works when `IsInFreeplay` is false, ball cam handled via
  camera state, bots re-validated every tick (game may delete them), all commands usable over RCON.

## Layout
- `original/` downloaded zip + `TKOAirRollPractice.dll`
  (SHA256 3b618f5f2ecfe35072d39ccb37536c87dc36d6d7ee88b148d3b8deaaddcc0d5a)
- `re/decompiled.c` Ghidra decompile of all 862 functions
- `re/video/` demo video from the tweet + frames
- `tools/` portable Ghidra 12.2 + Temurin JDK 25 (not system-installed)
  - re-run: `tools/ghidra_12.2_PUBLIC/support/analyzeHeadless $PWD/tools/ghproj tko -process TKOAirRollPractice.dll -noanalysis -scriptPath tools/scripts -postScript DumpAll.java $PWD/re/out.c`

## Findings so far
- Imports: BakkesMod pluginsdk, MSVC CRT, KERNEL32 (files, VirtualQuery), USER32
  (foreground window check), WINMM (waveOut sounds). No network, no process/code injection APIs.
- Files written (all under BakkesMod data folder): `tkoairroll.cfg`, `tkoairroll-ghost.cfg`,
  `sessions.csv`, `hud-font-v22.png`, `hud-panels-v1.png` (atomic write via .tmp + MoveFileExW).
- Embedded assets: 2 PNG atlases (font 1024x1024, panels 2048x1024), WAV sounds, Ubuntu font.
- Ghosts are real bot cars spawned via `ServerWrapper` bot API with your loadout copied
  (`SetBotLoadout`). Their collision is disabled by directly patching the Bullet physics
  collision mask in game memory (FUN_180031250/31390/31840). Heavily guarded with
  VirtualQuery checks; only touches the ghost bots' own physics bodies.
- Cvars/commands: `tkoar_start|pause|restart|stop|status`, `tkoar_difficulty` (0-3),
  `tkoar_run_length` (32/64/128/256).
- Contains self-promo strings (creator code TKO333, Twitch @TKOLive).

## Recreation: `plugin/` (Aerial Ghost Trainer)
Clean-room rewrite from `re/SPEC.md`. Ghosts are bot cars by default (`agt_ghost_style` 0), with
hitbox wireframes (1) or both (2) as options. Bot collision is disabled with the SDK call
`PrimitiveComponent::SetBlockRigidBody2(0)` (tested in game: no pushes), so no memory patching. No promo. Same timings, spawn spots, judging, scoring and synthesized sounds as v2.3.3,
plus the "suggested input" stick panel from the older build in the video.

- `src/DrillCore.*` pure logic (unit tested: `./build.sh test`)
- `src/AerialGhostTrainer.*` hooks, car hold, camera pin, commands, settings window
- `src/Hud.cpp` canvas HUD + outlines
- `src/GhostBots.cpp` bot pool: spawn, re-validate every tick, drive, deferred removal
- `tools/rcon.py` send console commands to the running game (BakkesMod RCON, port 9002)
- Build: `plugin/build.sh` -> `plugin/build/AerialGhostTrainer.dll` (clang-cl + lld-link + xwin in `tools/xwin`)

Install: copy the DLL into `<BakkesMod>/bakkesmod/plugins/`, then in the F6 console
`plugin load aerialghosttrainer` (add the same line to `bakkesmod/cfg/plugins.cfg` to autoload).
Commands: `agt_start`, `agt_restart`, `agt_pause`, `agt_stop`, `agt_status`.
Cvars: `agt_difficulty` 0-3, `agt_run_length` 32/64/128/256, `agt_volume`, `agt_pin_camera`,
`agt_hint_time`, `agt_ghost_style`, `agt_show_stick`, `agt_stick_invert_y`, `agt_dynamic` (default 1).

Dynamic timing (default on, `agt_dynamic 0` for the original fixed timings): the run starts at the
difficulty's interval/travel time, then every hit (Perfect/Great/Good) makes ghosts 5% faster and
every miss 10% slower (40%..200% of base time, settles near a 65% hit rate). Only ghosts that have
not spawned yet are re-timed, so nothing in flight jumps. Current speed shows on the HUD status line;
sessions.csv logs the difficulty as e.g. `Medium dynamic`. History: `bakkesmod/data/AerialGhostTrainer/sessions.csv`.
