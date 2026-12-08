// Ghost targets as real bot cars.
//
// Safety rules (learned the hard way):
//  - Bot pointers are only trusted after being re-validated against the server's car list in the
//    current player tick; destroyed bots (goal reset, freeplay reset) simply drop out of the pool.
//  - Collision is disabled (SetBlockRigidBody2(0)) the moment a bot is adopted, and it is parked
//    hidden away from the ball, so its AI never gets a chance to touch anything.
#include "pch.h"
#include "AerialGhostTrainer.h"

#include <algorithm>

using namespace agt;

namespace {
constexpr int kSpawnTimeoutTicks = 360;   // ~3 s at 120 Hz
constexpr int kReblockEveryTicks = 120;   // re-assert no-collision once a second
const char* kGhostName = "Ghost";

bool contains(const std::vector<uintptr_t>& v, uintptr_t a) { return std::find(v.begin(), v.end(), a) != v.end(); }
}  // namespace

void AerialGhostTrainer::SpawnGhostBots(CarWrapper& me) {
    ServerWrapper srv(me.GetGameEvent().memory_address);
    if (srv.IsNull()) {
        botsFailed_ = true;
        SetMessage("Ghost cars unavailable here; using wireframes.");
        return;
    }
    preSpawnCars_.clear();
    ArrayWrapper<CarWrapper> cars = srv.GetCars();
    for (int i = 0; i < cars.Count(); ++i) {
        CarWrapper c = cars.Get(i);
        if (!c.IsNull()) preSpawnCars_.push_back(c.memory_address);
    }
    int need = kBotPool - (int)botPool_.size();
    for (int i = 0; i < need; ++i) srv.SpawnBot(me.GetLoadoutBody(), kGhostName);
    botsSpawning_ = need > 0;
    botWaitTicks_ = 0;
}

void AerialGhostTrainer::RefreshGhostBots(CarWrapper& me) {
    if (botPool_.empty() && !botsSpawning_) return;
    ServerWrapper srv(me.GetGameEvent().memory_address);
    if (srv.IsNull()) {
        botPool_.clear();
        botsSpawning_ = false;
        return;
    }
    std::vector<uintptr_t> alive;
    std::vector<uintptr_t> adopted;
    ArrayWrapper<CarWrapper> cars = srv.GetCars();
    bool reblock = ++botBlockTicks_ >= kReblockEveryTicks;
    if (reblock) botBlockTicks_ = 0;
    for (int i = 0; i < cars.Count(); ++i) {
        CarWrapper c = cars.Get(i);
        if (c.IsNull() || c.memory_address == me.memory_address) continue;
        uintptr_t a = c.memory_address;
        bool ours = contains(botPool_, a);
        bool fresh = !ours && botsSpawning_ && !contains(preSpawnCars_, a) &&
                     (int)(botPool_.size() + adopted.size()) < kBotPool;
        if (!ours && !fresh) continue;
        if (fresh || reblock) {
            PrimitiveComponentWrapper cc = c.GetCollisionComponent();
            if (!cc.IsNull()) cc.SetBlockRigidBody2(0);
        }
        if (fresh) {
            c.SetHidden2(1);
            c.SetLocation(Vector{center_.X - 3000.f, center_.Y, center_.Z});
            c.SetVelocity(Vector{0.f, 0.f, 0.f});
            adopted.push_back(a);
        } else {
            alive.push_back(a);
        }
    }
    // keep pool order stable (slot index = position in pool)
    std::vector<uintptr_t> pool;
    for (uintptr_t a : botPool_)
        if (contains(alive, a)) pool.push_back(a);
    for (uintptr_t a : adopted) pool.push_back(a);
    bool lost = pool.size() < botPool_.size();
    botPool_ = std::move(pool);

    if (botsSpawning_) {
        if ((int)botPool_.size() >= kBotPool) {
            botsSpawning_ = false;
        } else if (++botWaitTicks_ > kSpawnTimeoutTicks) {
            botsSpawning_ = false;
            if (botPool_.empty()) {
                botsFailed_ = true;
                SetMessage("Ghost cars did not spawn; using wireframes.");
            }
        }
    }
    if (lost && botPool_.empty() && !botsSpawning_ && BotsWanted() && !botsFailed_) {
        botsFailed_ = true;
        SetMessage("Ghost cars were removed by the game; using wireframes. Restart to respawn them.");
    }
}

bool AerialGhostTrainer::GhostBotTick(CarWrapper& car, ControllerInput* in) {
    auto it = std::find(botPool_.begin(), botPool_.end(), car.memory_address);
    if (it == botPool_.end()) return false;
    const size_t slot = (size_t)(it - botPool_.begin());

    *in = ControllerInput{};
    car.SetVelocity(Vector{0.f, 0.f, 0.f});
    car.SetAngularVelocity(Vector{0.f, 0.f, 0.f}, false);

    if (state_ == State::Running && BotsWanted() && !botsFailed_) {
        const size_t n = botPool_.size();
        for (size_t i = nextJudge_; i < std::min(nextJudge_ + 6, targets_.size()); ++i) {
            if (i % n != slot) continue;
            V3 off;
            if (!ghostOffset(targets_[i], cfg_.travelTime, clock_, off)) continue;
            int p, y, r;
            targets_[i].orientation.toRotator(p, y, r);
            car.SetHidden2(0);
            car.SetLocation(Vector{center_.X + (float)off.x, center_.Y + (float)off.y, center_.Z + (float)off.z});
            car.SetRotation(Rotator{p, y, r});
            return true;
        }
    }
    // parked: hidden, behind the camera, away from the ball
    car.SetHidden2(1);
    car.SetLocation(Vector{center_.X - 3000.f, center_.Y, center_.Z});
    car.SetRotation(Rotator{0, 0, 0});
    return true;
}

void AerialGhostTrainer::RemoveGhostBots() {
    botsSpawning_ = false;
    if (botPool_.empty()) return;
    std::vector<uintptr_t> addrs = std::move(botPool_);
    botPool_.clear();  // nothing drives these bots from now on

    auto remove = [this, addrs]() {
        CarWrapper me = gameWrapper->GetLocalCar();
        if (me.IsNull()) return;
        ServerWrapper srv(me.GetGameEvent().memory_address);
        if (srv.IsNull()) return;
        std::vector<AIControllerWrapper> toRemove;
        ArrayWrapper<CarWrapper> cars = srv.GetCars();  // re-validate: only cars that still exist
        for (int i = 0; i < cars.Count(); ++i) {
            CarWrapper c = cars.Get(i);
            if (c.IsNull() || !contains(addrs, c.memory_address)) continue;
            AIControllerWrapper ai = c.GetAIController();
            if (!ai.IsNull()) toRemove.push_back(ai);
        }
        for (auto& ai : toRemove) srv.RemovePlayer(ai);
    };
    // Never destroy actors from inside another car's physics hook; defer to the next game-thread slot.
    // On unload the plugin code is about to disappear, so do it now.
    if (unloading_) remove();
    else gameWrapper->Execute([remove](GameWrapper*) { remove(); });
}
