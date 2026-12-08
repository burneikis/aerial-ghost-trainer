#pragma once
#include "pch.h"
#include "DrillCore.h"

#include <chrono>
#include <mutex>

#ifndef AGT_VERSION  // CI passes the git tag via build.sh
#define AGT_VERSION "1.0.0"
#endif

class AerialGhostTrainer : public BakkesMod::Plugin::BakkesModPlugin,
                           public BakkesMod::Plugin::PluginSettingsWindow {
public:
    void onLoad() override;
    void onUnload() override;

    // PluginSettingsWindow (render thread)
    void RenderSettings() override;
    std::string GetPluginName() override { return "Aerial Ghost Trainer"; }
    void SetImGuiContext(uintptr_t ctx) override;

private:
    enum class State { Idle, Aligning, Running, Complete };
    using Clock = std::chrono::steady_clock;

    // ---- commands (game thread)
    void Start();
    void Stop(bool restore, const std::string& reason);
    void TogglePause();
    void LogStatus();

    // ---- hooks (game thread)
    void OnVehicleInput(CarWrapper car, void* params);
    void OnCameraUpdate();
    void Render(CanvasWrapper canvas);

    // ---- helpers
    void JudgeDue(double prevT, const agt::Q4& prevQ, double curT, const agt::Q4& curQ);
    void Judge(agt::Target& t, const agt::Q4& carQ);
    void PlayTierSound(agt::Tier tier);
    void RebuildSounds();
    void WriteSessionRow(const char* outcome);
    void SetMessage(const std::string& msg);
    void PublishSnapshot();
    bool RocketLeagueFocused() const;
    bool InFreeplay() const;
    bool IsPausedNow() const;
    void LearnInputSigns(const ControllerInput& in, const agt::Q4& q, double dt);
    agt::V3 InputSigns() const;  // input -> local rotation sign per axis (roll, pitch, yaw)
    bool TornadoMode() const { return *airRollMode_ >= 4; }
    double TornadoRoll() const { return *airRollMode_ == 5 || *airRollMode_ == 7 ? 1.0 : -1.0; }  // left = -1
    int TornadoStickHalf() const { return *airRollMode_ == 6 ? 1 : *airRollMode_ == 7 ? -1 : 0; }  // +1 right half
    void UpdateTornadoPlan();
    bool BallCamOn();
    void SetBallCam(bool on);

    // Ghost bot cars (GhostBots.cpp)
    bool BotsWanted() const { return *ghostStyle_ != 1; }
    bool WireframesWanted() const { return *ghostStyle_ != 0 || botsFailed_; }
    void SpawnGhostBots(CarWrapper& me);
    void RefreshGhostBots(CarWrapper& me);  // validate pool + adopt newly spawned bots (player tick)
    void PrepareGhostCar(CarWrapper& c);
    void ForceNoCollision(CarWrapper& c);    // no collision, no nameplate, no AI, muted FX
    bool GhostBotTick(CarWrapper& car, ControllerInput* in);  // swallow a ghost bot's own input tick
    void DriveGhostBots();
    bool GhostTouchesCar(const agt::Target& t) const;  // would this ghost's hitbox touch the player's now?
    agt::V3 hitboxHalf_{59.0, 42.1, 18.1};   // player's hitbox (Octane fallback), refreshed each tick
    agt::V3 hitboxOffset_{13.9, 0.0, 20.8};  // position all ghosts (player tick, after RefreshGhostBots)
    void RemoveGhostBots();

    struct GhostBot {
        uintptr_t pri = 0;          // stable identity
        uintptr_t car = 0;          // current car (re-resolved every player tick, 0 if none)
        uintptr_t preparedCar = 0;  // car that already got collision off etc.
        bool loadoutDone = false;
        int loadoutTries = 0;
        bool visible = false;
    };
    static constexpr int kBotPool = 3;
    std::vector<GhostBot> bots_;
    std::vector<uintptr_t> prePRIs_;  // PRIs that existed before we spawned
    bool botsSpawning_ = false;
    bool botsFailed_ = false;
    bool unloading_ = false;
    int botWaitTicks_ = 0;
    int botMaintainTicks_ = 0;

    // HUD pieces (Hud.cpp)
    void DrawHud(CanvasWrapper& c);
    void DrawWorld(CanvasWrapper& c);
    void DrawStickPanel(CanvasWrapper& c, float x, float y, float s);
    void DrawTornadoGuide(CanvasWrapper& c, const void* projector, const agt::V3& ctr, float u);

    // ---- cvars
    std::shared_ptr<int> difficulty_ = std::make_shared<int>(1);
    std::shared_ptr<int> runLength_ = std::make_shared<int>(128);
    std::shared_ptr<float> volume_ = std::make_shared<float>(0.4f);
    std::shared_ptr<bool> pinCamera_ = std::make_shared<bool>(true);
    std::shared_ptr<float> hintTime_ = std::make_shared<float>(1.2f);
    std::shared_ptr<bool> showStick_ = std::make_shared<bool>(true);
    std::shared_ptr<int> airRollMode_ = std::make_shared<int>(0);  // 0 DAR both, 1 left only, 2 right only, 3 free,
    // 4 tornado (air roll left always held), 5 tornado (air roll right always held),
    // 6 tornado left + right half of the stick only, 7 tornado right + left half only
    std::shared_ptr<bool> invertStickY_ = std::make_shared<bool>(false);
    std::shared_ptr<bool> muteGhosts_ = std::make_shared<bool>(true);
    std::shared_ptr<int> ghostStyle_ = std::make_shared<int>(0);  // 0 bot cars, 1 wireframes, 2 both
    std::shared_ptr<bool> dynamic_ = std::make_shared<bool>(true);  // adaptive timing
    std::shared_ptr<bool> upwardOnly_ = std::make_shared<bool>(false);  // ghost noses level or above
    std::string SessionLabel() const;  // "Medium" or "Medium dynamic"

    // ---- session state (game thread only)
    State state_ = State::Idle;
    bool userPaused_ = false;
    bool pausedNow_ = false;
    agt::DrillConfig cfg_;
    std::vector<agt::Target> targets_;
    size_t nextJudge_ = 0;
    agt::Stats stats_;
    uint32_t lastSeed_ = 0;
    double clock_ = 0;
    double pace_ = 1.0;  // dynamic timing scale (1 = difficulty's base timing, < 1 = faster)
    int lastPhysFrame_ = -1;
    int alignTicks_ = 0;
    int hitches_ = 0;
    bool haveSample_ = false;
    double sampleT_ = 0;
    agt::Q4 sampleQ_;
    agt::Q4 carQ_;  // latest car orientation
    bool rowWritten_ = false;

    uintptr_t carAddr_ = 0;
    Vector savedLoc_, savedVel_, savedAngVel_;
    Rotator savedRot_;
    bool savedBallCam_ = false;
    Vector center_{0.f, 0.f, 700.f};

    // input for the suggested-stick panel
    float inPitch_ = 0, inYaw_ = 0, inRoll_ = 0;
    bool inAirRoll_ = false;
    // Learned sign of (input -> local rotation) for roll, pitch, yaw. Seeded with the UE-derived mapping
    // (roll +1 = roll right = local -x, pitch +1 = nose up = local -y, yaw +1 = turn right = local +z).
    double signCorr_[3] = {-0.05, -0.05, 0.05};
    agt::V3 omegaLocal_;            // measured angular velocity, local rotation space (rad/s)
    agt::TornadoPlan tornado_;      // latest tornado-spin plan (game thread)
    int tornadoTick_ = 0;
    size_t tornadoTarget_ = (size_t)-1;  // target index the plan is for
    int prevHintRoll_ = 0;  // last suggested directional roll (local sign), for hysteresis
    bool haveLearnQ_ = false;
    agt::Q4 learnPrevQ_;

    // judgement popup
    agt::Tier lastTier_ = agt::Tier::None;
    int lastPoints_ = 0;
    int lastCombo_ = 0;
    Clock::time_point lastJudgeAt_{};

    std::string message_;
    Clock::time_point messageAt_{};

    float baseGlyphH_ = 0;

    // sounds
    std::vector<uint8_t> sounds_[5];
    float soundsVolume_ = -1;

    // ---- snapshot for the settings window (render thread)
    struct Snapshot {
        bool active = false, running = false, paused = false, complete = false;
        std::string status;
        agt::Stats stats;
        int total = 0;
        bool dynamic = false;
        double pace = 1.0;
        bool haveLast = false;
        agt::Stats last;
        std::string lastDifficulty;
    };
    std::mutex snapMutex_;
    Snapshot snap_;
    agt::Stats lastSession_;
    std::string lastSessionDifficulty_;
    bool haveLastSession_ = false;
};
