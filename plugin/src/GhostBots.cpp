// Ghost targets as real bot cars.
//
// Safety rules (learned the hard way):
//  - Nothing is cached across ticks except identities (PRI / car addresses). Every player tick the
//    pool is re-validated against the server's PRI and car lists; anything gone simply drops out.
//  - A bot's car can be replaced (e.g. when its body changes), so slots are keyed by PRI and the
//    current car is looked up each tick. Any newly seen car gets collision off + hidden immediately.
//  - Bot removal is deferred out of physics hooks (except on plugin unload).
#include "pch.h"
#include "AerialGhostTrainer.h"
#include "bakkesmod/core/bot_loadout_structs.h"
#include "bakkesmod/utilities/LoadoutUtilities.h"

#include <algorithm>

using namespace agt;

namespace {
constexpr double kContactMargin = 15.0;  // uu added around both hitboxes; hide the bot before any contact
constexpr int kSpawnTimeoutTicks = 360;  // ~3 s at 120 Hz
constexpr int kMaintainEveryTicks = 120; // re-assert ghost settings / loadout once a second
constexpr int kLoadoutTries = 8;
const char* kGhostName = "Ghost";

template <class T>
bool contains(const std::vector<T>& v, const T& a) { return std::find(v.begin(), v.end(), a) != v.end(); }

bool loadoutData(CarWrapper& me, BotLoadoutData& out) {
    PriWrapper pri = me.GetPRI();
    if (pri.IsNull()) return false;
    std::optional<pluginsdk::Loadout> lo = LoadoutUtilities::GetLoadoutFromPri(pri, me.GetLoadoutTeamIndex());
    if (!lo) return false;
    out = BotLoadoutData{};
    out.team = (unsigned char)me.GetLoadoutTeamIndex();
    for (const auto& [slot, item] : lo->items) {
        if (item.product_id <= 0) continue;
        out.products[(int)slot] = item.product_id;
        for (const auto& a : item.attributes) {
            BotLoadoutData::Attribute ba{};
            if (a.type == pluginsdk::ItemAttribute::AttributeType::PAINT) ba.type = BotLoadoutData::Attribute::Type::PAINT;
            else if (a.type == pluginsdk::ItemAttribute::AttributeType::ESPORT) ba.type = BotLoadoutData::Attribute::Type::ESPORTWHEEL;
            else if (a.type == pluginsdk::ItemAttribute::AttributeType::SPECIALEDITION) ba.type = BotLoadoutData::Attribute::Type::SPECIALEDITION;
            else continue;  // custom user colours cannot be cloned through the bot API
            ba.value = a.value;
            out.product_attributes[(int)slot].push_back(ba);
        }
    }
    auto finish = [&](pluginsdk::Equipslot s) {
        auto it = lo->items.find(s);
        return it == lo->items.end() ? 0 : it->second.product_id;
    };
    out.team_finish_id = finish(pluginsdk::Equipslot::PAINTFINISH);
    out.custom_finish_id = finish(pluginsdk::Equipslot::CUSTOMFINISH);
    if (lo->paint_finish.team_paint) {
        out.team_color_id = lo->paint_finish.team_paint->team_color_id;
        out.custom_color_id = lo->paint_finish.team_paint->custom_color_id;
    }
    return true;
}
}  // namespace

void AerialGhostTrainer::SpawnGhostBots(CarWrapper& me) {
    ServerWrapper srv(me.GetGameEvent().memory_address);
    if (srv.IsNull()) {
        botsFailed_ = true;
        SetMessage("Ghost cars unavailable here; using wireframes.");
        return;
    }
    prePRIs_.clear();
    ArrayWrapper<PriWrapper> pris = srv.GetPRIs();
    for (int i = 0; i < pris.Count(); ++i) {
        PriWrapper p = pris.Get(i);
        if (!p.IsNull()) prePRIs_.push_back(p.memory_address);
    }
    int need = kBotPool - (int)bots_.size();
    for (int i = 0; i < need; ++i) srv.SpawnBot(me.GetLoadoutBody(), kGhostName);
    botsSpawning_ = need > 0;
    botWaitTicks_ = 0;
}

// SetBlockRigidBody2 is a no-op when the flag already reads 0, but body changes (loadout copy) and
// un-hiding rebuild the physics body with collision on. Toggling forces the update through.
void AerialGhostTrainer::ForceNoCollision(CarWrapper& c) {
    PrimitiveComponentWrapper cc = c.GetCollisionComponent();
    if (cc.IsNull()) return;
    cc.SetBlockRigidBody2(1);
    cc.SetBlockRigidBody2(0);
}

void AerialGhostTrainer::PrepareGhostCar(CarWrapper& c) {
    ForceNoCollision(c);  // never physically touch the player or the ball
    PrimitiveComponentWrapper plate = c.GetNameplateMeshComponent();
    if (!plate.IsNull()) plate.SetHiddenGame(1);
    AIControllerWrapper ai = c.GetAIController();
    if (!ai.IsNull()) ai.DoNothing();
    if (*muteGhosts_) {
        FXActorWrapper fx = c.GetFXActor();
        if (!fx.IsNull()) fx.Deactivate2();
    }
}

void AerialGhostTrainer::RefreshGhostBots(CarWrapper& me) {
    if (bots_.empty() && !botsSpawning_) return;
    ServerWrapper srv(me.GetGameEvent().memory_address);
    if (srv.IsNull()) {
        bots_.clear();
        botsSpawning_ = false;
        return;
    }

    // 1) PRIs that still exist (+ adopt new bot PRIs while spawning)
    std::vector<uintptr_t> alivePRIs;
    ArrayWrapper<PriWrapper> pris = srv.GetPRIs();
    for (int i = 0; i < pris.Count(); ++i) {
        PriWrapper p = pris.Get(i);
        if (p.IsNull()) continue;
        uintptr_t a = p.memory_address;
        alivePRIs.push_back(a);
        bool known = std::any_of(bots_.begin(), bots_.end(), [&](const GhostBot& b) { return b.pri == a; });
        if (!known && botsSpawning_ && (int)bots_.size() < kBotPool && !contains(prePRIs_, a) && p.GetbBot())
            { GhostBot nb; nb.pri = a; bots_.push_back(nb); }
    }
    bool lost = false;
    bots_.erase(std::remove_if(bots_.begin(), bots_.end(),
                               [&](const GhostBot& b) {
                                   bool gone = !contains(alivePRIs, b.pri);
                                   lost |= gone;
                                   return gone;
                               }),
                bots_.end());

    // 2) current car for each bot PRI
    for (GhostBot& b : bots_) b.car = 0;
    bool maintain = ++botMaintainTicks_ >= kMaintainEveryTicks;
    if (maintain) botMaintainTicks_ = 0;
    BotLoadoutData lod;
    bool haveLod = false;
    ArrayWrapper<CarWrapper> cars = srv.GetCars();
    for (int i = 0; i < cars.Count(); ++i) {
        CarWrapper c = cars.Get(i);
        if (c.IsNull() || c.memory_address == me.memory_address) continue;
        PriWrapper p = c.GetPRI();
        if (p.IsNull()) continue;
        for (GhostBot& b : bots_) {
            if (b.pri != p.memory_address) continue;
            b.car = c.memory_address;
            bool newCar = b.car != b.preparedCar;
            if (newCar || maintain) PrepareGhostCar(c);
            if (newCar) {
                c.SetHidden2(1);
                c.SetLocation(Vector{center_.X - 3000.f, center_.Y, center_.Z});
                c.SetVelocity(Vector{0.f, 0.f, 0.f});
                b.preparedCar = b.car;
            }
            // copy the player's loadout until the body matches
            if (!b.loadoutDone && (newCar || maintain)) {
                if (c.GetLoadoutBody() == me.GetLoadoutBody() && b.loadoutTries > 0) {
                    b.loadoutDone = true;
                } else if (b.loadoutTries < kLoadoutTries) {
                    if (!haveLod) haveLod = loadoutData(me, lod);
                    if (haveLod) gameWrapper->SetBotLoadout(p, lod);
                    ++b.loadoutTries;
                } else {
                    b.loadoutDone = true;
                    LOG("[AGT] A ghost car could not be given your car body.");
                }
            }
        }
    }

    if (botsSpawning_) {
        if ((int)bots_.size() >= kBotPool) {
            botsSpawning_ = false;
        } else if (++botWaitTicks_ > kSpawnTimeoutTicks) {
            botsSpawning_ = false;
            if (bots_.empty()) {
                botsFailed_ = true;
                SetMessage("Ghost cars did not spawn; using wireframes.");
            }
        }
    }
    if (lost && bots_.empty() && !botsSpawning_ && BotsWanted() && !botsFailed_) {
        botsFailed_ = true;
        SetMessage("Ghost cars were removed by the game; using wireframes. Restart to respawn them.");
    }
}

bool AerialGhostTrainer::GhostBotTick(CarWrapper& car, ControllerInput* in) {
    // If a ghost's AI still ticks, give it no input; positioning happens in DriveGhostBots.
    for (const GhostBot& b : bots_)
        if (b.car == car.memory_address) {
            *in = ControllerInput{};
            return true;
        }
    return false;
}

bool AerialGhostTrainer::GhostTouchesCar(const Target& t) const {
    V3 off;
    if (!ghostOffset(t, cfg_.travelTime, clock_, off)) return false;
    V3 c{center_.X, center_.Y, center_.Z};
    return hitboxesOverlap(c, carQ_, c + off, t.orientation, hitboxOffset_, hitboxHalf_, kContactMargin);
}

// Called from the player's tick, right after RefreshGhostBots validated every bot car this tick.
void AerialGhostTrainer::DriveGhostBots() {
    const size_t n = bots_.size();
    for (size_t slot = 0; slot < n; ++slot) {
        if (!bots_[slot].car) continue;
        CarWrapper car(bots_[slot].car);
        car.SetVelocity(Vector{0.f, 0.f, 0.f});
        car.SetAngularVelocity(Vector{0.f, 0.f, 0.f}, false);
        bool placed = false;
        if (state_ == State::Running && BotsWanted() && !botsFailed_) {
            for (size_t i = nextJudge_; i < std::min(nextJudge_ + 6, targets_.size()) && !placed; ++i) {
                if (i % n != slot) continue;
                V3 off;
                if (!ghostOffset(targets_[i], cfg_.travelTime, clock_, off)) continue;
                if (GhostTouchesCar(targets_[i])) continue;  // about to touch: wireframe takes over
                int p, y, r;
                targets_[i].orientation.toRotator(p, y, r);
                car.SetHidden2(0);
                // Un-hiding re-enables the actor's collision, so turn rigid-body blocking off again
                // every tick the ghost is visible (before this physics step runs).
                if (!bots_[slot].visible) ForceNoCollision(car);
                bots_[slot].visible = true;
                car.SetLocation(Vector{center_.X + (float)off.x, center_.Y + (float)off.y, center_.Z + (float)off.z});
                car.SetRotation(Rotator{p, y, r});
                placed = true;
            }
        }
        if (!placed) {  // parked: hidden, behind the camera, away from the ball
            bots_[slot].visible = false;
            car.SetHidden2(1);
            car.SetLocation(Vector{center_.X - 3000.f, center_.Y, center_.Z});
            car.SetRotation(Rotator{0, 0, 0});
        }
    }
}

void AerialGhostTrainer::RemoveGhostBots() {
    botsSpawning_ = false;
    if (bots_.empty()) return;
    std::vector<uintptr_t> pris;
    for (const GhostBot& b : bots_) pris.push_back(b.pri);
    bots_.clear();  // nothing drives these bots from now on

    auto remove = [this, pris]() {
        CarWrapper me = gameWrapper->GetLocalCar();
        if (me.IsNull()) return;
        ServerWrapper srv(me.GetGameEvent().memory_address);
        if (srv.IsNull()) return;
        // re-validate: only touch PRIs / cars that still exist right now
        std::vector<uintptr_t> handled;
        std::vector<AIControllerWrapper> controllers;
        ArrayWrapper<CarWrapper> cars = srv.GetCars();
        for (int i = 0; i < cars.Count(); ++i) {
            CarWrapper c = cars.Get(i);
            if (c.IsNull()) continue;
            PriWrapper p = c.GetPRI();
            if (p.IsNull() || !contains(pris, p.memory_address)) continue;
            AIControllerWrapper ai = c.GetAIController();
            if (!ai.IsNull()) {
                controllers.push_back(ai);
                handled.push_back(p.memory_address);
            }
        }
        std::vector<PriWrapper> orphanPRIs;
        ArrayWrapper<PriWrapper> all = srv.GetPRIs();
        for (int i = 0; i < all.Count(); ++i) {
            PriWrapper p = all.Get(i);
            if (!p.IsNull() && contains(pris, p.memory_address) && !contains(handled, p.memory_address))
                orphanPRIs.push_back(p);
        }
        for (auto& ai : controllers) srv.RemovePlayer(ai);
        for (auto& p : orphanPRIs) srv.RemovePRI(p);
    };
    // Never destroy actors from inside another car's physics hook; defer to the next game-thread slot.
    // On unload the plugin code is about to disappear, so do it now.
    if (unloading_) remove();
    else gameWrapper->Execute([remove](GameWrapper*) { remove(); });
}
