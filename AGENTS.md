# AGENTS.md - tko-airroll

Clean-room BakkesMod plugin "Aerial Ghost Trainer" (`plugin/`), recreated from the closed-source
TKO plugin (`original/`, RE notes in `re/SPEC.md`). Rocket League runs on Linux via Proton.

## Layout
- `plugin/src/DrillCore.*` pure logic (no SDK). Put new math/logic here and unit test it.
- `plugin/src/AerialGhostTrainer.*` hooks, car hold, camera, commands, settings UI
- `plugin/src/GhostBots.cpp` bot ghosts; `plugin/src/Hud.cpp` canvas HUD + wireframes
- `plugin/tools/rcon.py` send console commands to the running game
- `re/decompiled.c` Ghidra output of the original; `tools/` portable Ghidra, JDK, xwin (MSVC CRT/SDK)
- Public repo: `original/`, `re/`, `tools/` are gitignored (local only, never commit). `third_party/` are submodules.
- Release: push a `v*` tag; `.github/workflows/release.yml` builds the DLL (version from tag) and publishes it.

## Build / test / deploy
- `plugin/build.sh` (clang-cl + lld-link + xwin, /MT). `plugin/build.sh test` = native unit tests.
- BakkesMod dir: `~/.local/share/Steam/steamapps/compatdata/252950/pfx/drive_c/users/steamuser/AppData/Roaming/bakkesmod/bakkesmod`
- Deploy while the game runs: `cp` to `plugins/.agt.tmp` then `mv -f` over `AerialGhostTrainer.dll`
  (new inode; never overwrite a mapped DLL in place), then
  `tools/rcon.py "plugin unload aerialghosttrainer" "plugin load aerialghosttrainer"`.
- Autoload line is in `cfg/plugins.cfg`.

## Live testing loop (works well)
- `tools/rcon.py "cmd" ...` then read `bakkesmod/bakkesmod.log` (prefix plugin logs `[AGT]`).
- RCON only runs allowlisted commands: add to `data/rcon_commands.cfg`, then send `rcon_refresh_allowed`.
  NEVER `plugin reload rconplugin` (its socket thread outlives the DLL -> game crash).
- Commands registered with `PERMISSION_FREEPLAY` silently fail via RCON; use `PERMISSION_ALL` and check state in code.
- Verify visuals with `grim -s 0.5 out.png` (sway) and crop the RL screen with PIL; take bursts for motion.
- For physics questions add a temporary measurement (log per-tick deltas) instead of guessing; remove it after.
- Ask the user before risky in-game experiments; they are often playing.

## Crash triage
- RL crash logs: `.../pfx/drive_c/users/steamuser/Documents/My Games/Rocket League/TAGame/Logs/Launch.log` (+ `.dmp`).
  Frames list module names; addresses are truncated. Assume 64K-aligned base, relink with
  `lld-link ... /MAP:x.map` from the same objs and resolve RVAs.
- Both crashes so far were ours: reloading rconplugin, and touching a bot pointer after the game deleted it.

## SDK / game facts learned (RL v261031, BakkesMod API 95)
- `IsInFreeplay/IsInGame/GetGameEventAsServer` can all be false in real Free Play. Use
  `GetLocalCar()` + `!IsInOnlineGame() && !IsInReplay()`; get the server via `ServerWrapper(car.GetGameEvent().memory_address)`.
- Ball cam: PRI `bUsingSecondaryCamera` is unreliable; use `camera.GetCameraState()` contains "BallCam";
  toggle with `PlayerController.SetUsingSecondaryCamera(0/1)`.
- Camera pin: in post-hooks of camera update functions, set `CameraWrapper::SetPOV` (the rendered cache)
  plus ViewTarget/PendingViewTarget POV and camera actor loc/rot.
- Bots: `ServerWrapper::SpawnBot` works even when `CanSpawnBots()` is 0. Body needs
  `GameWrapper::SetBotLoadout` from `LoadoutUtilities::GetLoadoutFromPri`. Identify bots by PRI
  (cars get replaced), re-validate against `GetPRIs()/GetCars()` every tick, never cache wrappers.
- `AIControllerWrapper::DoNothing()` stops the bot's own `SetVehicleInput` ticks; drive bots from the player's tick.
- Nameplate: `car.GetNameplateMeshComponent().SetHiddenGame(1)`.
- Collision: `PrimitiveComponent::SetBlockRigidBody2(0)` stops static push-out but NOT car-vs-car
  contact of a moving ghost (RL vehicle collision group; original patched Bullet memory). Current
  solution: hide the bot when its hitbox (+15uu margin) would overlap the player's (`hitboxesOverlap`)
  and show the wireframe instead. Re-measure if you touch this.
- Spawning bots makes Free Play behave like a match (goals trigger replays/kickoff); keep bots away from the ball.
- Destroy actors (RemovePlayer/RemovePRI) outside physics hooks (`gameWrapper->Execute`), except in onUnload.
- `SetVehicleInput` pre-hook (caller CarWrapper, params = `ControllerInput*`) is the per-physics-tick entry point.
- Input -> local rotation (`Q4::rotationVector` of conj(prev)*cur): roll +1 = local -x, pitch +1 = local -y,
  yaw +1 = local +z (UE-derived, matches observed `signCorr`). Air roll left = Roll -1. Still learned at runtime.
- Air control model in `DrillCore` (`airStep`) uses RocketSim constants (torque 400/130/95, damping 50/30/20
  x 2pi/65536*1000, pitch/yaw damping x (1-|input|), |w| <= 5.5). Not yet verified in game against the drill car.

## Reverse engineering
- Headless Ghidra: `tools/ghidra_12.2_PUBLIC/support/analyzeHeadless $PWD/tools/ghproj tko -process TKOAirRollPractice.dll -noanalysis -scriptPath tools/scripts -postScript DumpAll.java out.c`
- `strings` on the original's mangled imports is the fastest way to see which SDK calls it relies on.
- Do not copy the original's code/assets/promo; reimplement behaviour.
