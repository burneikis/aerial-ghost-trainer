# tko-airroll

Reverse engineering + clean recreation of "TKO's Freeplay Directional Analog Training"
(BakkesMod plugin ID 924, v2.3.3, author TKOLive / @AYOITSTKO). Original is closed source.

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
