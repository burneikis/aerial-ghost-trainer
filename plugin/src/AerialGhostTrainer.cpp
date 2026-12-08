#include "pch.h"
#include "AerialGhostTrainer.h"

#include <windows.h>
#include <mmsystem.h>

#include <algorithm>
#include <cmath>
#include <ctime>
#include <filesystem>
#include <fstream>

BAKKESMOD_PLUGIN(AerialGhostTrainer, "Aerial Ghost Trainer", AGT_VERSION, PLUGINTYPE_FREEPLAY)

std::shared_ptr<CVarManagerWrapper> _globalCvarManager;

using namespace agt;

namespace {
constexpr float kCamBack = 650.f, kCamUp = 210.f;
constexpr int kAlignTicks = 30;  // ~0.25 s at 120 Hz

int snapRunLength(int v) {
    for (int ok : {32, 64, 128, 256})
        if (v == ok) return v;
    return 128;
}
}  // namespace

// ============================================================ lifecycle

void AerialGhostTrainer::onLoad() {
    _globalCvarManager = cvarManager;

    cvarManager->registerCvar("agt_difficulty", "1", "Ghost drill difficulty: 0 Easy, 1 Medium, 2 Hard, 3 Expert",
                              true, true, 0, true, 3)
        .bindTo(difficulty_);
    auto rl = cvarManager->registerCvar("agt_run_length", "128", "Ghost targets per run: 32, 64, 128 or 256", true,
                                        true, 32, true, 256);
    rl.bindTo(runLength_);
    rl.addOnValueChanged([](std::string, CVarWrapper cv) {
        int v = cv.getIntValue();
        if (snapRunLength(v) != v) cv.setValue(snapRunLength(v));
    });
    cvarManager->registerCvar("agt_volume", "0.4", "Judgement sound volume (0-1)", true, true, 0, true, 1)
        .bindTo(volume_);
    cvarManager->registerCvar("agt_pin_camera", "1", "Pin the camera behind the drill center while practising", true,
                              true, 0, true, 1)
        .bindTo(pinCamera_);
    cvarManager->registerCvar("agt_hint_time", "1.2",
                              "Seconds before arrival to show the target outline on your car (0 = off)", true, true, 0,
                              true, 10)
        .bindTo(hintTime_);
    cvarManager->registerCvar("agt_show_stick", "1", "Show the suggested-input stick panel", true, true, 0, true, 1)
        .bindTo(showStick_);
    cvarManager->registerCvar("agt_ghost_style", "0", "Ghost look: 0 bot cars, 1 hitbox wireframes, 2 both", true, true,
                              0, true, 2)
        .bindTo(ghostStyle_);
    cvarManager->registerCvar("agt_mute_ghosts", "1", "Deactivate ghost bot car effects (engine/boost FX)", true, true,
                              0, true, 1)
        .bindTo(muteGhosts_);
    cvarManager->registerCvar("agt_air_roll_mode", "0",
                              "Suggested input air roll: 0 directional both ways, 1 left only, 2 right only, 3 free air "
                              "roll, 4 tornado spin holding air roll left, 5 tornado spin holding air roll right, 6 tornado "
                              "left with right half of the stick only, 7 tornado right with left half only",
                              true, true, 0, true, 7)
        .bindTo(airRollMode_);
    cvarManager->registerCvar("agt_stick_invert_y", "0", "Flip the stick panel vertically", true, true, 0, true, 1)
        .bindTo(invertStickY_);
    cvarManager->registerCvar("agt_dynamic", "1",
                              "Dynamic timing: ghosts come faster after hits and slower after misses", true, true, 0,
                              true, 1)
        .bindTo(dynamic_);
    cvarManager->registerCvar("agt_upward_only", "0",
                              "Ghost noses only point level or upward (any heading, any roll)", true, true, 0, true, 1)
        .bindTo(upwardOnly_);

    cvarManager->registerNotifier("agt_start", [this](std::vector<std::string>) { Start(); },
                                  "Start or restart the ghost drill", PERMISSION_ALL);
    cvarManager->registerNotifier("agt_restart", [this](std::vector<std::string>) { Start(); },
                                  "Restart the ghost drill with new positions", PERMISSION_ALL);
    cvarManager->registerNotifier("agt_stop", [this](std::vector<std::string>) { Stop(true, "Practice stopped. Your car has been restored."); },
                                  "Stop the drill and restore your car", PERMISSION_ALL);
    cvarManager->registerNotifier("agt_pause", [this](std::vector<std::string>) { TogglePause(); },
                                  "Pause / resume the drill", PERMISSION_ALL);
    cvarManager->registerNotifier("agt_status", [this](std::vector<std::string>) { LogStatus(); },
                                  "Log the drill status", PERMISSION_ALL);

    gameWrapper->HookEventWithCaller<CarWrapper>(
        "Function TAGame.Car_TA.SetVehicleInput",
        [this](CarWrapper car, void* params, std::string) { OnVehicleInput(car, params); });

    for (const char* fn : {"Function Engine.Camera.DoUpdateCamera", "Function Engine.Camera.UpdateCamera",
                           "Function ProjectX.Camera_X.UpdateCamera", "Function ProjectX.Camera_X.ClampPOV",
                           "Function TAGame.Camera_TA.UpdateSwivel"}) {
        gameWrapper->HookEventWithCallerPost<ActorWrapper>(fn, [this](ActorWrapper, void*, std::string) {
            OnCameraUpdate();
        });
    }

    gameWrapper->RegisterDrawable([this](CanvasWrapper canvas) { Render(canvas); });
    LOG("Aerial Ghost Trainer " AGT_VERSION " loaded. Open offline Free Play and run agt_start.");
}

void AerialGhostTrainer::onUnload() {
    unloading_ = true;
    Stop(true, "Plugin unloaded.");
    PlaySoundA(nullptr, nullptr, 0);
}

void AerialGhostTrainer::SetImGuiContext(uintptr_t ctx) {
    ImGui::SetCurrentContext(reinterpret_cast<ImGuiContext*>(ctx));
}

// ============================================================ helpers

bool AerialGhostTrainer::InFreeplay() const {
    // Any offline session with a local car: normal Free Play, custom training, or workshop/custom
    // maps (which BakkesMod does not report as Free Play or even as a game). Never online/replays.
    if (gameWrapper->IsInOnlineGame() || gameWrapper->IsInReplay()) return false;
    if (!gameWrapper->GetOnlineGame().IsNull()) return false;
    return !gameWrapper->GetLocalCar().IsNull();
}

bool AerialGhostTrainer::RocketLeagueFocused() const {
    HWND fg = GetForegroundWindow();
    if (!fg) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    return pid == GetCurrentProcessId();
}

bool AerialGhostTrainer::IsPausedNow() const {
    return gameWrapper->IsPaused() || gameWrapper->IsCursorVisible() != 0 || !RocketLeagueFocused();
}

bool AerialGhostTrainer::BallCamOn() {
    // PRI::bUsingSecondaryCamera does not track ball cam reliably; the active camera state does.
    CameraWrapper cam = gameWrapper->GetCamera();
    return !cam.IsNull() && cam.GetCameraState().find("BallCam") != std::string::npos;
}

void AerialGhostTrainer::SetBallCam(bool on) {
    PlayerControllerWrapper pc = gameWrapper->GetPlayerController();
    if (!pc.IsNull()) pc.SetUsingSecondaryCamera(on ? 1 : 0);
}

void AerialGhostTrainer::SetMessage(const std::string& msg) {
    message_ = msg;
    messageAt_ = Clock::now();
    LOG("[AGT] " + msg);
}

std::string AerialGhostTrainer::SessionLabel() const {
    return std::string(difficultyName(cfg_.difficulty)) + (cfg_.dynamic ? " dynamic" : "") +
           (cfg_.noseOnly ? " nose-only" : "") + (cfg_.upwardOnly ? " upward" : "");
}

void AerialGhostTrainer::LogStatus() {
    const char* st = state_ == State::Idle ? "idle" : state_ == State::Aligning ? "aligning"
                   : state_ == State::Running ? (pausedNow_ ? "paused" : "running") : "complete";
    char buf[256];
    std::snprintf(buf, sizeof buf, "[AGT] %s, %s, %d/%d judged, score %llu, accuracy %.1f%%, best combo %d, speed %.0f%%",
                  st, SessionLabel().c_str(), stats_.judged, (int)targets_.size(), (unsigned long long)stats_.score,
                  stats_.accuracy(), stats_.bestCombo, 100.0 / pace_);
    LOG(buf);
    ServerWrapper sw = gameWrapper->GetGameEventAsServer();
    LOG(std::string("[AGT] IsInFreeplay=") + std::to_string(gameWrapper->IsInFreeplay()) +
        " IsInOnlineGame=" + std::to_string(gameWrapper->IsInOnlineGame()) +
        " IsInGame=" + std::to_string(gameWrapper->IsInGame()) +
        " server=" + std::to_string(!sw.IsNull()) +
        " localCar=" + std::to_string(!gameWrapper->GetLocalCar().IsNull()) +
        " signCorr=" + std::to_string(signCorr_[0]) + "," + std::to_string(signCorr_[1]) + "," +
        std::to_string(signCorr_[2]) + " airRollMode=" + std::to_string(*airRollMode_));
    std::string b = "[AGT] bots=" + std::to_string(bots_.size()) + " spawning=" + std::to_string(botsSpawning_) +
                    " failed=" + std::to_string(botsFailed_) + " style=" + std::to_string(*ghostStyle_);
    for (auto& g : bots_)
        b += " {car=" + std::to_string(g.car != 0) + " body=" + std::to_string(g.loadoutDone) + "/" +
             std::to_string(g.loadoutTries) + "}";
    CarWrapper me = gameWrapper->GetLocalCar();
    if (!me.IsNull()) {
        ServerWrapper srv(me.GetGameEvent().memory_address);
        if (!srv.IsNull()) {
            b += " srvCars=" + std::to_string(srv.GetCars().Count()) + " srvPRIs=" + std::to_string(srv.GetPRIs().Count());
            ArrayWrapper<PriWrapper> pris = srv.GetPRIs();
            for (int i = 0; i < pris.Count(); ++i) {
                PriWrapper p = pris.Get(i);
                if (!p.IsNull()) b += " [bBot=" + std::to_string(p.GetbBot()) + "]";
            }
        }
    }
    LOG(b);
}

// ============================================================ commands

void AerialGhostTrainer::Start() {
    if (!InFreeplay()) {
        SetMessage("Open offline Free Play (or an offline custom map) to start.");
        return;
    }
    CarWrapper car = gameWrapper->GetLocalCar();
    if (car.IsNull()) {
        SetMessage("Wait for your Free Play car to spawn, then try again.");
        return;
    }
    if (state_ == State::Idle || car.memory_address != carAddr_) {
        carAddr_ = car.memory_address;
        savedLoc_ = car.GetLocation();
        savedRot_ = car.GetRotation();
        savedVel_ = car.GetVelocity();
        savedAngVel_ = car.GetAngularVelocity();
        savedBallCam_ = BallCamOn();
        if (savedBallCam_ && *pinCamera_) {
            SetBallCam(false);
            LOG("[AGT] Ball cam turned off for practice; it comes back when you stop.");
        }
    } else if (state_ == State::Running && !rowWritten_ && stats_.judged > 0) {
        WriteSessionRow("stopped");
    }

    lastSeed_ = makeSeed(lastSeed_);
    cfg_ = DrillConfig::forDifficulty(*difficulty_, snapRunLength(*runLength_), lastSeed_);
    cfg_.dynamic = *dynamic_;
    cfg_.noseOnly = TornadoMode();
    cfg_.upwardOnly = *upwardOnly_;
    targets_ = buildTargets(cfg_);
    pace_ = 1.0;
    nextJudge_ = 0;
    tornado_ = TornadoPlan{};
    tornadoTarget_ = (size_t)-1;
    stats_ = Stats{};
    clock_ = 0;
    lastPhysFrame_ = -1;
    alignTicks_ = 0;
    hitches_ = 0;
    haveSample_ = false;
    rowWritten_ = false;
    userPaused_ = false;
    lastTier_ = Tier::None;
    botsFailed_ = false;
    if (BotsWanted()) {
        if ((int)bots_.size() < kBotPool && !botsSpawning_) SpawnGhostBots(car);
    } else {
        RemoveGhostBots();
    }
    state_ = State::Aligning;
    SetMessage(std::string("Starting ") + SessionLabel() + ", " +
               std::to_string(cfg_.targetCount) + " ghosts (seed " + std::to_string(cfg_.seed) + ").");
}

void AerialGhostTrainer::Stop(bool restore, const std::string& reason) {
    if (state_ == State::Idle) return;
    RemoveGhostBots();
    if (state_ == State::Running && !rowWritten_ && stats_.judged > 0) WriteSessionRow("stopped");
    if (stats_.judged > 0) {
        lastSession_ = stats_;
        lastSessionDifficulty_ = SessionLabel();
        haveLastSession_ = true;
    }
    if (restore && InFreeplay()) {
        CarWrapper car = gameWrapper->GetLocalCar();
        if (!car.IsNull() && car.memory_address == carAddr_) {
            car.SetLocation(savedLoc_);
            car.SetRotation(savedRot_);
            car.SetVelocity(savedVel_);
            car.SetAngularVelocity(savedAngVel_, false);
        }
        if (savedBallCam_ && !BallCamOn()) {
            SetBallCam(true);
            LOG("[AGT] Ball cam restored.");
        }
    }
    state_ = State::Idle;
    userPaused_ = false;
    carAddr_ = 0;
    SetMessage(reason);
}

void AerialGhostTrainer::TogglePause() {
    if (state_ == State::Idle) return;
    userPaused_ = !userPaused_;
    SetMessage(userPaused_ ? "Practice paused." : "Practice resumed.");
}

// ============================================================ game tick

void AerialGhostTrainer::OnVehicleInput(CarWrapper car, void* params) {
    if (car.IsNull() || !params) return;
    if (GhostBotTick(car, static_cast<ControllerInput*>(params))) return;
    if (state_ == State::Idle) return;
    if (car.memory_address != carAddr_) {
        CarWrapper local = gameWrapper->GetLocalCar();
        if (local.IsNull() || local.memory_address != carAddr_)
            Stop(false, "Practice stopped because the Free Play car changed.");
        return;  // some other car (e.g. a bot)
    }
    if (!InFreeplay()) {
        Stop(false, "Practice stopped: left the offline session.");
        return;
    }

    auto* in = static_cast<ControllerInput*>(params);
    RefreshGhostBots(car);
    struct DriveAtEnd { AerialGhostTrainer* t; ~DriveAtEnd() { if (t->state_ != State::Idle) t->DriveGhostBots(); } } driveAtEnd{this};
    pausedNow_ = userPaused_ || IsPausedNow();

    // Physics clock
    double dt = 0;
    EngineTAWrapper engine = gameWrapper->GetEngine();
    if (!engine.IsNull()) {
        int frame = engine.GetPhysicsFrame();
        float rate = engine.GetPhysicsFramerate();
        if (rate <= 1.f) rate = 120.f;
        if (lastPhysFrame_ >= 0) {
            dt = (frame - lastPhysFrame_) / (double)rate;
            if (dt < 0 || dt > 0.1) { ++hitches_; dt = 1.0 / rate; }
        }
        lastPhysFrame_ = frame;
    } else {
        dt = 1.0 / 120.0;
    }

    // Hold the car at the drill center; only aerial rotation input stays live.
    in->Throttle = 0;
    in->Steer = 0;
    in->DodgeForward = 0;
    in->DodgeStrafe = 0;
    in->Jump = 0;
    in->ActivateBoost = 0;
    in->HoldingBoost = 0;
    in->Jumped = 0;
    car.SetLocation(center_);
    car.SetVelocity(Vector{0.f, 0.f, 0.f});

    // Ball cam fights the pinned camera; keep it off while practising (restored on stop).
    if (*pinCamera_ && BallCamOn()) SetBallCam(false);

    Rotator r = car.GetRotation();
    carQ_ = Q4::fromRotator(r.Pitch, r.Yaw, r.Roll);
    {
        Vector ext = car.GetLocalCollisionExtent(), off = car.GetLocalCollisionOffset();
        if (ext.X > 5 && ext.Y > 5 && ext.Z > 5 && ext.X < 500) {
            hitboxHalf_ = {ext.X, ext.Y, ext.Z};
            hitboxOffset_ = {off.X, off.Y, off.Z};
        }
    }

    if (state_ == State::Aligning || pausedNow_) {
        in->Pitch = in->Yaw = in->Roll = 0;
        in->Handbrake = 0;
        car.SetAngularVelocity(Vector{0.f, 0.f, 0.f}, false);
        haveLearnQ_ = false;
        if (state_ == State::Aligning) {
            car.SetRotation(Rotator{0, 0, 0});
            bool botsReady = !BotsWanted() || botsFailed_ || !botsSpawning_;
            if (dt > 0 && ++alignTicks_ >= kAlignTicks && botsReady) {
                state_ = State::Running;
                clock_ = 0;
                haveSample_ = false;
                SetMessage("Ghost drill running. Match each ghost as it reaches your car.");
            }
        }
        return;
    }

    inPitch_ = in->Pitch;
    inYaw_ = in->Yaw;
    inRoll_ = in->Roll;
    inAirRoll_ = in->Handbrake != 0;
    LearnInputSigns(*in, carQ_, dt);


    if (state_ != State::Running || dt <= 0) return;

    if (haveSample_) JudgeDue(sampleT_, sampleQ_, clock_, carQ_);
    else JudgeDue(clock_, carQ_, clock_, carQ_);
    haveSample_ = true;
    sampleT_ = clock_;
    sampleQ_ = carQ_;
    clock_ += dt;
    if (TornadoMode() && *showStick_ && ++tornadoTick_ % 2 == 0) UpdateTornadoPlan();

    if (nextJudge_ >= targets_.size()) {
        state_ = State::Complete;
        WriteSessionRow("complete");
        lastSession_ = stats_;
        lastSessionDifficulty_ = SessionLabel();
        haveLastSession_ = true;
        char buf[160];
        std::snprintf(buf, sizeof buf, "Run complete: score %llu, accuracy %.1f%%. Restart for new positions.",
                      (unsigned long long)stats_.score, stats_.accuracy());
        SetMessage(buf);
    }
}

void AerialGhostTrainer::LearnInputSigns(const ControllerInput& in, const Q4& q, double dt) {
    if (haveLearnQ_) {
        V3 d = (learnPrevQ_.conj() * q).rotationVector();  // local-frame rotation this tick
        if (dt > 0) omegaLocal_ = d * (1.0 / dt);
        // Only learn while an axis is actually pushed, and never decay: the mapping is fixed by the game,
        // and decaying toward 0 used to drop back to the default sign whenever an axis sat idle.
        auto learn = [&](double& acc, float input, double rot) {
            if (std::fabs(input) > 0.2f) acc = std::clamp(acc + input * rot, -2.0, 2.0);
        };
        learn(signCorr_[0], in.Roll, d.x);
        learn(signCorr_[1], in.Pitch, d.y);
        learn(signCorr_[2], in.Yaw, d.z);
    }
    learnPrevQ_ = q;
    haveLearnQ_ = true;
}

V3 AerialGhostTrainer::InputSigns() const {
    return {signCorr_[0] < 0 ? -1.0 : 1.0, signCorr_[1] < 0 ? -1.0 : 1.0, signCorr_[2] < 0 ? -1.0 : 1.0};
}

void AerialGhostTrainer::UpdateTornadoPlan() {
    if (nextJudge_ >= targets_.size()) { tornado_.valid = false; return; }
    const Target& t = targets_[nextJudge_];
    const V3 sg = InputSigns();
    AirState now{carQ_, {sg.x * omegaLocal_.x, sg.y * omegaLocal_.y, sg.z * omegaLocal_.z}};
    TornadoPlan prev = tornadoTarget_ == nextJudge_ ? tornado_ : TornadoPlan{};
    tornado_ = planTornado(now, t.orientation, t.arrival - clock_, TornadoRoll(), sg, &prev, TornadoStickHalf());
    tornadoTarget_ = nextJudge_;
}

void AerialGhostTrainer::JudgeDue(double prevT, const Q4& prevQ, double curT, const Q4& curQ) {
    while (nextJudge_ < targets_.size() && targets_[nextJudge_].arrival <= curT) {
        Target& t = targets_[nextJudge_];
        double span = curT - prevT;
        double f = span > 1e-9 ? std::clamp((t.arrival - prevT) / span, 0.0, 1.0) : 1.0;
        Judge(t, slerp(prevQ, curQ, f));
        ++nextJudge_;
    }
}

void AerialGhostTrainer::Judge(Target& t, const Q4& carQ) {
    Errors e = orientationErrors(carQ, t.orientation);
    if (cfg_.noseOnly) e = noseOnly(e);
    t.e0 = e.pointing;
    t.e1 = e.twist;
    t.e2 = e.total;
    t.tier = tierFor(e);
    double q = quality(e);
    t.points = pointsFor(q);
    t.judged = true;
    stats_.add(t.tier, q, t.points);
    lastTier_ = t.tier;
    lastPoints_ = t.points;
    lastCombo_ = stats_.combo;
    lastJudgeAt_ = Clock::now();
    PlayTierSound(t.tier);
    if (cfg_.dynamic) {
        pace_ = nextPace(pace_, t.tier);
        reschedule(targets_, cfg_, pace_, clock_);
    }
}

// ============================================================ camera

void AerialGhostTrainer::OnCameraUpdate() {
    if (state_ == State::Idle || !*pinCamera_) return;
    CameraWrapper cam = gameWrapper->GetCamera();
    if (cam.IsNull()) return;

    const Vector loc{center_.X - kCamBack, center_.Y, center_.Z + kCamUp};
    const double pitchRad = std::atan2(-kCamUp, kCamBack);
    const Rotator rot{(int)std::lround(pitchRad * 32768.0 / 3.14159265358979), 0, 0};
    const float fov = 90.f;

    // The rendered view comes from the camera's cached POV, which the game fills from its own
    // car-following view during UpdateCamera. Overwrite it directly so we always win.
    cam.SetPOV(POV{loc, rot, fov});
    cam.SetCurrentSwivel(Rotator{0, 0, 0});

    ActorWrapper camActor = cam.GetCameraAsActor();
    if (!camActor.IsNull()) {
        camActor.SetLocation(loc);
        camActor.SetRotation(rot);
    }
    ViewTarget vt = cam.GetViewTarget();
    vt.POV.location = loc;
    vt.POV.rotation = rot;
    vt.POV.FOV = fov;
    cam.SetViewTarget(vt);
    ViewTarget pvt = cam.GetPendingViewTarget();
    pvt.POV.location = loc;
    pvt.POV.rotation = rot;
    pvt.POV.FOV = fov;
    cam.SetPendingViewTarget(pvt);
}

// ============================================================ sound

void AerialGhostTrainer::RebuildSounds() {
    PlaySoundA(nullptr, nullptr, 0);  // stop anything referencing the old buffers
    for (int i = 1; i <= 4; ++i) sounds_[i] = synthTierSound((Tier)i, *volume_);
    soundsVolume_ = *volume_;
}

void AerialGhostTrainer::PlayTierSound(Tier tier) {
    int i = (int)tier;
    if (i < 1 || i > 4 || *volume_ <= 0.001f) return;
    if (soundsVolume_ != *volume_) RebuildSounds();
    PlaySoundA(reinterpret_cast<LPCSTR>(sounds_[i].data()), nullptr, SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
}

// ============================================================ files

void AerialGhostTrainer::WriteSessionRow(const char* outcome) {
    rowWritten_ = true;
    try {
        std::filesystem::path dir = gameWrapper->GetDataFolder() / "AerialGhostTrainer";
        std::filesystem::create_directories(dir);
        std::filesystem::path file = dir / "sessions.csv";
        bool header = !std::filesystem::exists(file) || std::filesystem::file_size(file) == 0;
        std::ofstream out(file, std::ios::app);
        if (!out) throw std::runtime_error("open failed");
        if (header)
            out << "utc,outcome,difficulty,seed,targets,judged,score,accuracy_percent,best_combo,perfect,great,good,"
                   "miss,hitches\n";
        std::time_t now = std::time(nullptr);
        std::tm tm{};
        gmtime_s(&tm, &now);
        char ts[32];
        std::strftime(ts, sizeof ts, "%Y-%m-%dT%H:%M:%SZ", &tm);
        char acc[32];
        std::snprintf(acc, sizeof acc, "%.2f", stats_.accuracy());
        out << ts << ',' << outcome << ',' << SessionLabel() << ',' << cfg_.seed << ','
            << cfg_.targetCount << ',' << stats_.judged << ',' << stats_.score << ',' << acc << ','
            << stats_.bestCombo << ',' << stats_.perfect << ',' << stats_.great << ',' << stats_.good << ','
            << stats_.miss << ',' << hitches_ << '\n';
    } catch (...) {
        LOG("[AGT] Could not save this session's history.");
    }
}

// ============================================================ render entry (game thread)

void AerialGhostTrainer::Render(CanvasWrapper canvas) {
    if (state_ != State::Idle && !InFreeplay()) Stop(false, "Practice stopped: left the offline session.");
    PublishSnapshot();
    if (state_ == State::Idle) return;
    DrawWorld(canvas);
    DrawHud(canvas);
}

void AerialGhostTrainer::PublishSnapshot() {
    std::lock_guard<std::mutex> lock(snapMutex_);
    snap_.active = state_ != State::Idle;
    snap_.running = state_ == State::Running;
    snap_.paused = pausedNow_ && snap_.active;
    snap_.complete = state_ == State::Complete;
    snap_.status = message_;
    snap_.stats = stats_;
    snap_.total = (int)targets_.size();
    snap_.dynamic = cfg_.dynamic;
    snap_.pace = pace_;
    snap_.haveLast = haveLastSession_;
    snap_.last = lastSession_;
    snap_.lastDifficulty = lastSessionDifficulty_;
}

// ============================================================ settings window (render thread)

void AerialGhostTrainer::RenderSettings() {
    Snapshot s;
    {
        std::lock_guard<std::mutex> lock(snapMutex_);
        s = snap_;
    }
    ImGui::TextUnformatted("Aerial ghost practice  /  offline Free Play  /  v" AGT_VERSION);
    ImGui::TextUnformatted("Hold still at the field center and match each ghost's angle when it reaches you.");
    ImGui::Separator();

    static const char* diffs[] = {"Easy (roll only)", "Medium", "Hard", "Expert"};
    int d = std::clamp(*difficulty_, 0, 3);
    if (ImGui::Combo("Difficulty", &d, diffs, 4)) {
        int v = d;
        gameWrapper->Execute([this, v](GameWrapper*) { cvarManager->getCvar("agt_difficulty").setValue(v); });
    }
    static const int lengths[] = {32, 64, 128, 256};
    static const char* lengthNames[] = {"32", "64", "128", "256"};
    int li = 2;
    for (int i = 0; i < 4; ++i)
        if (lengths[i] == *runLength_) li = i;
    if (ImGui::Combo("Targets per run", &li, lengthNames, 4)) {
        int v = lengths[li];
        gameWrapper->Execute([this, v](GameWrapper*) { cvarManager->getCvar("agt_run_length").setValue(v); });
    }
    static const char* styles[] = {"Bot cars", "Hitbox wireframes", "Both"};
    int gs = std::clamp(*ghostStyle_, 0, 2);
    if (ImGui::Combo("Ghost look", &gs, styles, 3)) {
        int v = gs;
        gameWrapper->Execute([this, v](GameWrapper*) { cvarManager->getCvar("agt_ghost_style").setValue(v); });
    }
    bool dyn = *dynamic_;
    if (ImGui::Checkbox("Dynamic timing", &dyn))
        gameWrapper->Execute([this, dyn](GameWrapper*) { cvarManager->getCvar("agt_dynamic").setValue(dyn); });
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Starts at the difficulty's timing. Each hit brings ghosts 5%% faster,\n"
                          "each miss 10%% slower (range %.0f%% to %.0f%% speed).", 100.0 / kPaceMax, 100.0 / kPaceMin);
    bool up = *upwardOnly_;
    if (ImGui::Checkbox("Upward ghosts only", &up))
        gameWrapper->Execute([this, up](GameWrapper*) { cvarManager->getCvar("agt_upward_only").setValue(up); });
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Ghost noses point level or above, never below the horizon,\n"
                          "like a real aerial. Heading and roll stay random.");
    ImGui::TextDisabled("New settings apply at restart.");

    float vol = *volume_;
    if (ImGui::SliderFloat("Sound volume", &vol, 0.f, 1.f, "%.2f"))
        gameWrapper->Execute([this, vol](GameWrapper*) { cvarManager->getCvar("agt_volume").setValue(vol); });
    float hint = *hintTime_;
    if (ImGui::SliderFloat("Target outline lead (s)", &hint, 0.f, 5.f, "%.1f"))
        gameWrapper->Execute([this, hint](GameWrapper*) { cvarManager->getCvar("agt_hint_time").setValue(hint); });
    bool pin = *pinCamera_;
    if (ImGui::Checkbox("Pin practice camera", &pin))
        gameWrapper->Execute([this, pin](GameWrapper*) { cvarManager->getCvar("agt_pin_camera").setValue(pin); });

    ImGui::Separator();
    ImGui::TextUnformatted("Suggested input");
    bool stick = *showStick_;
    if (ImGui::Checkbox("Show suggested input panel", &stick))
        gameWrapper->Execute([this, stick](GameWrapper*) { cvarManager->getCvar("agt_show_stick").setValue(stick); });
    static const char* rollModes[] = {"Directional air roll, both directions", "Air roll left only",
                                      "Air roll right only", "Free air roll (analog)",
                                      "Tornado spin: always hold air roll left",
                                      "Tornado spin: always hold air roll right",
                                      "Tornado spin: air roll left, right half of stick",
                                      "Tornado spin: air roll right, left half of stick"};
    int rm = std::clamp(*airRollMode_, 0, 7);
    if (ImGui::Combo("Air roll", &rm, rollModes, 8)) {
        int v = rm;
        gameWrapper->Execute([this, v](GameWrapper*) { cvarManager->getCvar("agt_air_roll_mode").setValue(v); });
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Directional: the panel tells you which air roll button to hold (or to let go)\n"
                          "and where to point the stick while rolling. Left/right only never suggests\n"
                          "the other button; it rolls the long way round instead.\n"
                          "Free: proportional roll for free air roll players.\n"
                          "Tornado spin: keep air roll held the whole time. A plain roll spins around\n"
                          "your nose without moving it, so the stick is only for swinging the nose onto\n"
                          "the ghost's and stopping it there. The ring around your car shows where to\n"
                          "push right now (or STICK NEUTRAL). Only the nose direction is judged.\n"
                          "Half-stick modes only use up, down and the side opposite your roll\n"
                          "(and anything in between); the roll brings the nose round to that side.");
    bool inv = *invertStickY_;
    if (ImGui::Checkbox("Flip stick Y", &inv))
        gameWrapper->Execute([this, inv](GameWrapper*) { cvarManager->getCvar("agt_stick_invert_y").setValue(inv); });

    ImGui::Separator();
    if (ImGui::Button(s.active ? "Restart practice" : "Start practice"))
        gameWrapper->Execute([this](GameWrapper*) { Start(); });
    ImGui::SameLine();
    if (ImGui::Button("Pause / Resume")) gameWrapper->Execute([this](GameWrapper*) { TogglePause(); });
    ImGui::SameLine();
    if (ImGui::Button("Stop & restore car"))
        gameWrapper->Execute([this](GameWrapper*) { Stop(true, "Practice stopped. Your car has been restored."); });
    ImGui::TextDisabled("The drill pauses while this menu is open. Close it to play.");

    if (!s.status.empty()) ImGui::TextWrapped("%s", s.status.c_str());
    if (s.active) {
        ImGui::Text("Score %llu  |  Accuracy %.1f%%  |  Combo %d (best %d)  |  %d / %d",
                    (unsigned long long)s.stats.score, s.stats.accuracy(), s.stats.combo, s.stats.bestCombo,
                    s.stats.judged, s.total);
        if (s.dynamic) ImGui::Text("Dynamic speed %.0f%%", 100.0 / s.pace);
    }
    if (s.haveLast) {
        ImGui::Separator();
        ImGui::Text("Last session (%s)", s.lastDifficulty.c_str());
        ImGui::Text("Score %llu  |  Accuracy %.1f%%  |  Best combo %d", (unsigned long long)s.last.score,
                    s.last.accuracy(), s.last.bestCombo);
        ImGui::Text("Perfect %d  |  Great %d  |  Good %d  |  Miss %d", s.last.perfect, s.last.great, s.last.good,
                    s.last.miss);
    }
}
