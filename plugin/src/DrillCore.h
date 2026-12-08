// Pure drill logic: math, target generation, judging, scoring, sound synthesis.
// No BakkesMod / Windows dependencies so it can be unit-tested on any platform.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace agt {

struct V3 {
    double x = 0, y = 0, z = 0;
    V3 operator+(const V3& o) const { return {x + o.x, y + o.y, z + o.z}; }
    V3 operator-(const V3& o) const { return {x - o.x, y - o.y, z - o.z}; }
    V3 operator*(double s) const { return {x * s, y * s, z * s}; }
    double dot(const V3& o) const { return x * o.x + y * o.y + z * o.z; }
    V3 cross(const V3& o) const { return {y * o.z - z * o.y, z * o.x - x * o.z, x * o.y - y * o.x}; }
    double length() const;
    V3 normalized() const;
};

// Unit quaternion (w, x, y, z), Hamilton product, rotates column vectors: v' = q v q*.
struct Q4 {
    double w = 1, x = 0, y = 0, z = 0;
    Q4 operator*(const Q4& o) const;
    Q4 conj() const { return {w, -x, -y, -z}; }
    Q4 normalized() const;
    V3 rotate(const V3& v) const;
    double dot(const Q4& o) const { return w * o.w + x * o.x + y * o.y + z * o.z; }

    static Q4 axisAngleDeg(const V3& axis, double deg);
    // Unreal Rotator (unreal units, 65536 per turn) -> quaternion using UE's FRotationMatrix.
    static Q4 fromRotator(int pitch, int yaw, int roll);
    // Inverse of fromRotator (unreal units).
    void toRotator(int& pitch, int& yaw, int& roll) const;
    // Rotation vector (axis * angle in radians) of this quaternion, shortest path.
    V3 rotationVector() const;
};

Q4 slerp(Q4 a, Q4 b, double t);

// xorshift32 RNG.
struct Rng {
    uint32_t s;
    explicit Rng(uint32_t seed) : s(seed ? seed : 0x544B4F31u) {}
    uint32_t next();
    double uniform();  // [0, 1]
};

enum class Difficulty : int { Easy = 0, Medium = 1, Hard = 2, Expert = 3 };
const char* difficultyName(int d);

struct DrillConfig {
    int difficulty = 1;
    uint32_t seed = 1;
    int targetCount = 128;
    double interval = 2.6;     // seconds between arrivals
    double travelTime = 3.5;   // seconds a ghost is in flight (and lead-in before first arrival)
    double angleRange = 150;   // +- degrees per randomised axis
    int axisCount = 2;         // number of randomised axes (1 = roll only)
    bool dynamic = true;       // adapt interval/travel time to hits and misses (see nextPace)
    bool noseOnly = false;     // judge only where the nose points (tornado mode: twist is not controllable)
    bool upwardOnly = false;   // ghost noses never point below the horizon (any heading, any roll)

    static DrillConfig forDifficulty(int difficulty, int targetCount, uint32_t seed);
};

constexpr int kSpotCount = 100000;

struct Spot {
    double ahead = 1200;   // D: distance ahead of the car along +X at spawn
    double lateral = 0;    // L: Y offset at spawn
    double vertical = 0;   // V: Z offset at spawn
};

enum class Tier : int { None = 0, Perfect = 1, Great = 2, Good = 3, Miss = 4 };
const char* tierName(Tier t);

struct Target {
    Q4 orientation;
    double arrival = 0;   // drill-clock seconds
    double travel = 3.5;  // seconds in flight before arrival (spawns at arrival - travel)
    int spotIndex = 0;    // 1..kSpotCount
    Spot spot;
    bool judged = false;
    Tier tier = Tier::None;
    int points = 0;
    double e0 = 180, e1 = 180, e2 = 180;
};

std::vector<int> sampleSpotIndices(uint32_t seed, int count);
Spot spotFromIndex(int index);
Q4 randomOrientation(Rng& rng, const DrillConfig& cfg);
std::vector<Target> buildTargets(const DrillConfig& cfg);

// Ghost world position (relative to drill center) at time `now` for a target.
// Returns false if the ghost is not in flight (not yet spawned or already arrived).
bool ghostOffset(const Target& t, double now, V3& out);

// Dynamic timing. pace scales the difficulty's interval and travel time (1 = base, < 1 = faster).
// A hit (any tier but Miss) speeds up, a miss slows down; settles around a ~65% hit rate.
constexpr double kPaceMin = 0.4, kPaceMax = 2.0;
double nextPace(double pace, Tier tier);
// Re-time every target that has not spawned yet at `now` for the given pace. Ghosts already in
// flight keep their schedule, so nothing on screen jumps.
void reschedule(std::vector<Target>& targets, const DrillConfig& cfg, double pace, double now);

// Oriented box (car hitbox) overlap test (separating axis theorem).
// origin = car origin, offset = local hitbox centre offset, half = half extents; margin inflates both.
bool hitboxesOverlap(const V3& originA, const Q4& qA, const V3& originB, const Q4& qB, const V3& offset,
                     const V3& half, double margin);

// Suggested stick input to turn `car` into `target`, in local rotation space (positive = positive
// component of the local rotation vector: x roll, y pitch, z yaw). Callers map signs to controller input.
// Directional air roll: roll is -1, 0 or +1 (button held or not) and only the allowed directions are
// used; it searches how far to roll (the long way round if needed) and aims pitch/yaw at what is left.
// Free air roll: proportional roll on all three axes.
struct InputHint {
    double roll = 0, pitch = 0, yaw = 0;  // [-1, 1]
};
InputHint suggestInput(const Q4& car, const Q4& target, bool allowNegRoll, bool allowPosRoll, bool freeRoll,
                       int prevRoll = 0);

// ---- Air control model (RocketSim constants), for the tornado-spin planner.
// Everything is in "input space": component i of an angular velocity is the rate the car turns
// about its roll / pitch / yaw axis in the direction a positive input of that axis would turn it.
// sgn maps input space to the local rotation-vector space used by Q4 (local = sgn * input).
struct AirState {
    Q4 q;
    V3 w;  // angular velocity (roll, pitch, yaw), rad/s, input space
};
constexpr double kMaxAngSpeed = 5.5;
// One physics tick of air control with stick input (roll, pitch, yaw).
void airStep(AirState& s, const V3& input, const V3& sgn, double dt);
// Rotation the car still makes after all input is released (until damping stops it), input space.
V3 coastRotation(const V3& w);
Q4 fromRotationVector(const V3& v);
double angleBetweenDeg(const Q4& a, const Q4& b);

// Tornado spin guidance: air roll is held the whole time (roll input fixed at -1 or +1). Only the nose
// direction matters (which way up you are is not controllable while rolling): a plain roll spins
// around the nose without moving it, so the stick is only needed to swing the nose onto the target
// and to stop the swing there. noseSteer is a PD steering law that does exactly that; planTornado
// compares the options for the next moment (steer, neutral, keep the previous advice), each followed
// by steering, and prefers neutral / no change when they are about as good.
// stickHalf restricts the stick: 0 anywhere, +1 right half only (yaw >= 0), -1 left half only (yaw <= 0).
// The roll keeps turning the car, so a direction on the forbidden side comes round to the allowed one.
void noseSteer(const AirState& s, const V3& noseTarget, const V3& sgn, double& pitch, double& yaw, int stickHalf = 0);
struct TornadoPlan {
    bool valid = false;
    double pitch = 0, yaw = 0;  // stick to hold now (input space), exactly 0,0 = neutral
    double error = 180;         // predicted nose degrees off the target's at arrival
    double alignedIn = -1;      // seconds until the nose is within 10 degrees (-1 = not in time)
    double horizon = 0;         // seconds until arrival (capped)
    bool neutralNow() const { return pitch == 0 && yaw == 0; }
};
TornadoPlan planTornado(const AirState& now, const Q4& target, double timeLeft, double roll, const V3& sgn,
                        const TornadoPlan* previous = nullptr, int stickHalf = 0);

struct Errors { double pointing, twist, total; };  // degrees
Errors orientationErrors(const Q4& car, const Q4& target);
Errors noseOnly(Errors e);  // drop the twist: total = pointing
Tier tierFor(const Errors& e);
double quality(const Errors& e);
int pointsFor(double q);

struct Stats {
    uint64_t score = 0;
    int judged = 0;
    double qualitySum = 0;
    int combo = 0, bestCombo = 0;
    int perfect = 0, great = 0, good = 0, miss = 0;
    double accuracy() const { return judged ? 100.0 * qualitySum / judged : 0.0; }
    void add(Tier tier, double q, int pts);
};

// 16-bit mono 48 kHz WAV (complete RIFF file in memory) for a judgement tier.
std::vector<uint8_t> synthTierSound(Tier tier, double volume);

uint32_t makeSeed(uint32_t previous);

}  // namespace agt
