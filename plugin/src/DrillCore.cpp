#include "DrillCore.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <random>
#include <unordered_map>

namespace agt {

namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr double kDeg = kPi / 180.0;
constexpr double kUnrToRad = 2.0 * kPi / 65536.0;

double clamp01(double v) { return v < 0 ? 0 : (v > 1 ? 1 : v); }
double smoothstep(double x) { return x * x * (3.0 - 2.0 * x); }
double safeAcosDeg(double c) { return std::acos(std::clamp(c, -1.0, 1.0)) / kDeg; }

uint32_t mix32(uint32_t v) {
    v = (v ^ (v >> 16)) * 0x7feb352du;
    v = (v ^ (v >> 15)) * 0x846ca68bu;
    return v ^ (v >> 16);
}
}  // namespace

// ---------------------------------------------------------------- vectors / quats

double V3::length() const { return std::sqrt(dot(*this)); }

V3 V3::normalized() const {
    double l = length();
    return l > 1e-12 ? *this * (1.0 / l) : V3{};
}

Q4 Q4::operator*(const Q4& o) const {
    return {w * o.w - x * o.x - y * o.y - z * o.z,
            w * o.x + x * o.w + y * o.z - z * o.y,
            w * o.y - x * o.z + y * o.w + z * o.x,
            w * o.z + x * o.y - y * o.x + z * o.w};
}

Q4 Q4::normalized() const {
    double l = std::sqrt(w * w + x * x + y * y + z * z);
    if (l < 1e-12) return {};
    return {w / l, x / l, y / l, z / l};
}

V3 Q4::rotate(const V3& v) const {
    // v' = v + 2w(u x v) + 2u x (u x v)
    V3 u{x, y, z};
    V3 t = u.cross(v) * 2.0;
    return v + t * w + u.cross(t);
}

Q4 Q4::axisAngleDeg(const V3& axis, double deg) {
    V3 a = axis.normalized();
    double h = deg * kDeg * 0.5, s = std::sin(h);
    return {std::cos(h), a.x * s, a.y * s, a.z * s};
}

Q4 Q4::fromRotator(int pitch, int yaw, int roll) {
    const double sp = std::sin(pitch * kUnrToRad), cp = std::cos(pitch * kUnrToRad);
    const double sy = std::sin(yaw * kUnrToRad), cy = std::cos(yaw * kUnrToRad);
    const double sr = std::sin(roll * kUnrToRad), cr = std::cos(roll * kUnrToRad);
    // Columns = world-space local axes (UE FRotationMatrix rows).
    const V3 X{cp * cy, cp * sy, sp};
    const V3 Y{sr * sp * cy - cr * sy, sr * sp * sy + cr * cy, -sr * cp};
    const V3 Z{-(cr * sp * cy + sr * sy), cy * sr - cr * sp * sy, cr * cp};
    const double m00 = X.x, m10 = X.y, m20 = X.z;
    const double m01 = Y.x, m11 = Y.y, m21 = Y.z;
    const double m02 = Z.x, m12 = Z.y, m22 = Z.z;
    Q4 q;
    double tr = m00 + m11 + m22;
    if (tr > 0) {
        double s = std::sqrt(tr + 1.0) * 2;
        q = {0.25 * s, (m21 - m12) / s, (m02 - m20) / s, (m10 - m01) / s};
    } else if (m00 > m11 && m00 > m22) {
        double s = std::sqrt(1.0 + m00 - m11 - m22) * 2;
        q = {(m21 - m12) / s, 0.25 * s, (m01 + m10) / s, (m02 + m20) / s};
    } else if (m11 > m22) {
        double s = std::sqrt(1.0 + m11 - m00 - m22) * 2;
        q = {(m02 - m20) / s, (m01 + m10) / s, 0.25 * s, (m12 + m21) / s};
    } else {
        double s = std::sqrt(1.0 + m22 - m00 - m11) * 2;
        q = {(m10 - m01) / s, (m02 + m20) / s, (m12 + m21) / s, 0.25 * s};
    }
    return q.normalized();
}

void Q4::toRotator(int& pitch, int& yaw, int& roll) const {
    V3 f = rotate({1, 0, 0}), r = rotate({0, 1, 0}), u = rotate({0, 0, 1});
    double p = std::atan2(f.z, std::hypot(f.x, f.y));
    double yw = std::atan2(f.y, f.x);
    double rl = std::atan2(-r.z, u.z);
    pitch = (int)std::lround(p / kUnrToRad);
    yaw = (int)std::lround(yw / kUnrToRad);
    roll = (int)std::lround(rl / kUnrToRad);
}

V3 Q4::rotationVector() const {
    Q4 q = normalized();
    if (q.w < 0) q = {-q.w, -q.x, -q.y, -q.z};
    V3 v{q.x, q.y, q.z};
    double s = v.length();
    if (s < 1e-12) return {};
    double angle = 2.0 * std::atan2(s, q.w);
    return v * (angle / s);
}

InputHint suggestInput(const Q4& car, const Q4& target, bool allowNegRoll, bool allowPosRoll, bool freeRoll,
                       int prevRoll) {
    const double full = 0.9;  // radians of remaining rotation that maps to full stick
    auto cl = [](double v) { return std::clamp(v, -1.0, 1.0); };
    V3 rv = (car.conj() * target).rotationVector();
    if (freeRoll) return {cl(rv.x / full), cl(rv.y / full), cl(rv.z / full)};

    // Try "hold air roll in direction d for angle phi, then fix the rest with pitch/yaw". Holding the
    // button and steering happen together, so the time is roughly the larger of the two; roll left
    // over after releasing is expensive (pitch/yaw alone cannot twist the car quickly).
    const double kPY = 1.3, kResidualRoll = 5.0, kStick = 0.35;  // stay with the current choice
    double bestCost = 1e18;
    int bestDir = 0;
    V3 bestRv = rv;
    auto consider = [&](int dir, double phi, const V3& res) {
        double py = std::hypot(res.y, res.z) * kPY;
        double cost = std::max(phi, py) + 0.3 * std::min(phi, py) + kResidualRoll * std::fabs(res.x);
        if (dir == prevRoll) cost -= kStick;
        if (cost < bestCost) { bestCost = cost; bestDir = dir; bestRv = res; }
    };
    consider(0, 0, rv);
    for (int dir : {-1, 1}) {
        if ((dir < 0 && !allowNegRoll) || (dir > 0 && !allowPosRoll)) continue;
        for (int deg = 4; deg < 360; deg += 4) {
            Q4 roll = Q4::axisAngleDeg({1, 0, 0}, dir * deg);
            V3 res = roll.rotate(((car * roll).conj() * target).rotationVector());  // back to the car frame
            consider(dir, deg * kDeg, res);
        }
    }
    return {(double)bestDir, cl(bestRv.y / full), cl(bestRv.z / full)};
}

// ---------------------------------------------------------------- air control / tornado planner

namespace {
// RocketSim: CAR_AIR_CONTROL_TORQUE (pitch 130, yaw 95, roll 400), damping (30, 20, 50),
// scaled by CAR_TORQUE_SCALE = 2 pi / 65536 * 1000. Pitch/yaw damping fades with stick deflection.
constexpr double kTorqueScale = 2 * kPi / 65536 * 1000;
const V3 kAirTorque{400 * kTorqueScale, 130 * kTorqueScale, 95 * kTorqueScale};
const V3 kAirDamping{50 * kTorqueScale, 30 * kTorqueScale, 20 * kTorqueScale};
}  // namespace

Q4 fromRotationVector(const V3& v) {
    double a = v.length();
    if (a < 1e-12) return {1, v.x * 0.5, v.y * 0.5, v.z * 0.5};
    double h = a * 0.5, k = std::sin(h) / a;
    return {std::cos(h), v.x * k, v.y * k, v.z * k};
}

double angleBetweenDeg(const Q4& a, const Q4& b) {
    double d = std::fabs(a.normalized().dot(b.normalized()));
    return 2.0 * std::acos(std::min(1.0, d)) / kDeg;
}

void airStep(AirState& s, const V3& in, const V3& sgn, double dt) {
    V3& w = s.w;
    w.x += (kAirTorque.x * in.x - kAirDamping.x * w.x) * dt;
    w.y += (kAirTorque.y * in.y - kAirDamping.y * (1 - std::fabs(in.y)) * w.y) * dt;
    w.z += (kAirTorque.z * in.z - kAirDamping.z * (1 - std::fabs(in.z)) * w.z) * dt;
    double m = w.length();
    if (m > kMaxAngSpeed) w = w * (kMaxAngSpeed / m);
    s.q = (s.q * fromRotationVector({sgn.x * w.x * dt, sgn.y * w.y * dt, sgn.z * w.z * dt})).normalized();
}

V3 coastRotation(const V3& w) {
    return {w.x / kAirDamping.x, w.y / kAirDamping.y, w.z / kAirDamping.z};
}

void noseSteer(const AirState& s, const V3& fT, const V3& sgn, double& pitch, double& yaw, int stickHalf) {
    const double kP = 5.0, kD = 2.0, kMaxSwing = 2.5;  // tuned in sim: 30-150 deg turns settle in ~1 s
    V3 f = s.q.rotate({1, 0, 0});
    V3 axis = f.cross(fT);
    double sn = axis.length(), ang = std::atan2(sn, f.dot(fT));
    double wantP = 0, wantY = 0;  // desired swing rate (input space)
    if (sn > 1e-9) {
        V3 b = s.q.conj().rotate(axis * (ang / sn));  // nose error as a local rotation vector
        wantP = kP * sgn.y * b.y;
        wantY = kP * sgn.z * b.z;
        double m = std::hypot(wantP, wantY);
        if (m > kMaxSwing) { wantP *= kMaxSwing / m; wantY *= kMaxSwing / m; }
    } else if (ang > 1.0) {  // exactly backwards: any direction works
        wantP = kMaxSwing;
    }
    pitch = (wantP - s.w.y) * kD;
    yaw = (wantY - s.w.z) * kD;
    if (stickHalf * yaw < 0) yaw = 0;  // forbidden side: keep only the up/down part
    double r = std::hypot(pitch, yaw);
    if (r > 1.0) { pitch /= r; yaw /= r; }
}

TornadoPlan planTornado(const AirState& now, const Q4& target, double timeLeft, double roll, const V3& sgn,
                        const TornadoPlan* previous, int stickHalf) {
    TornadoPlan plan;
    const double dt = 1.0 / 60.0, maxHorizon = 4.0, kFirst = 0.2;
    const int N = std::max(1, (int)std::ceil(std::clamp(timeLeft, 0.0, maxHorizon) / dt));
    const int K = std::min(N, (int)std::lround(kFirst / dt));
    plan.horizon = N * dt;
    plan.valid = true;

    const V3 fT = target.rotate({1, 0, 0});
    auto pointErr = [&](const Q4& q) { return safeAcosDeg(q.rotate({1, 0, 0}).dot(fT)); };
    // Cost: nose error at arrival (a few degrees count as equal) + time spent not facing the target
    // (degree-seconds, so facing it early matters) + small stick usage / change penalties.
    const double kOk = 6.0, kFloor = 4.0, kEarly = 1.5, kStickUse = 1.0, kSwitchCost = 1.5;

    struct Result { double cost, err, aligned; };
    auto simulate = [&](double p, double y) {  // hold (p, y) for K steps, then steer
        AirState st = now;
        double acc = 0, aligned = pointErr(now.q) <= 10 ? 0.0 : -1.0;
        for (int i = 0; i < N; ++i) {
            double sp = p, sy = y;
            if (i >= K) noseSteer(st, fT, sgn, sp, sy, stickHalf);
            airStep(st, {roll, sp, sy}, sgn, dt);
            double e = pointErr(st.q);
            acc += std::max(0.0, e - kOk);
            if (aligned < 0 && e <= 10) aligned = (i + 1) * dt;
        }
        double err = pointErr(st.q);
        double cost = std::max(err, kFloor) + kEarly * acc * dt + kStickUse * std::hypot(p, y) * K * dt;
        if (previous && previous->valid) cost += kSwitchCost * std::hypot(p - previous->pitch, y - previous->yaw);
        return Result{cost, err, aligned};
    };

    double sp, sy;
    noseSteer(now, fT, sgn, sp, sy, stickHalf);
    if (std::hypot(sp, sy) < 0.12) sp = sy = 0;  // tiny corrections: just hold neutral
    struct Option { double p, y; };
    std::vector<Option> options{{sp, sy}, {0, 0}};
    if (previous && previous->valid && stickHalf * previous->yaw >= 0) options.push_back({previous->pitch, previous->yaw});
    double best = 1e18;
    for (const Option& o : options) {
        Result r = simulate(o.p, o.y);
        if (r.cost < best) {
            best = r.cost;
            plan.pitch = o.p;
            plan.yaw = o.y;
            plan.error = r.err;
            plan.alignedIn = r.aligned;
        }
    }
    return plan;
}

Q4 slerp(Q4 a, Q4 b, double t) {
    double d = a.dot(b);
    if (d < 0) { b = {-b.w, -b.x, -b.y, -b.z}; d = -d; }
    if (d > 0.9999999999) {
        return Q4{a.w + (b.w - a.w) * t, a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t,
                  a.z + (b.z - a.z) * t}.normalized();
    }
    double th = std::acos(std::clamp(d, -1.0, 1.0)), s = std::sin(th);
    double ka = std::sin((1 - t) * th) / s, kb = std::sin(t * th) / s;
    return Q4{a.w * ka + b.w * kb, a.x * ka + b.x * kb, a.y * ka + b.y * kb, a.z * ka + b.z * kb}
        .normalized();
}

// ---------------------------------------------------------------- rng / config

uint32_t Rng::next() {
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return s;
}

double Rng::uniform() { return next() / 4294967295.0; }

const char* difficultyName(int d) {
    switch (d) {
        case 0: return "Easy";
        case 1: return "Medium";
        case 2: return "Hard";
        case 3: return "Expert";
        default: return "Custom";
    }
}

DrillConfig DrillConfig::forDifficulty(int difficulty, int targetCount, uint32_t seed) {
    DrillConfig c;
    c.difficulty = std::clamp(difficulty, 0, 3);
    c.seed = seed;
    c.targetCount = targetCount;
    struct Row { double interval, travel, range; int axes; };
    static const Row rows[4] = {
        {3.5, 5.0, 45, 1},    // Easy: roll only
        {2.6, 3.5, 150, 2},   // Medium
        {2.05, 2.5, 180, 3},  // Hard
        {1.3, 2.0, 180, 3},   // Expert
    };
    const Row& r = rows[c.difficulty];
    c.interval = r.interval;
    c.travelTime = r.travel;
    c.angleRange = r.range;
    c.axisCount = r.axes;
    return c;
}

// ---------------------------------------------------------------- targets

std::vector<int> sampleSpotIndices(uint32_t seed, int count) {
    count = std::clamp(count, 0, kSpotCount);
    uint32_t h = mix32(seed ^ 0x53504154u);  // "SPAT"
    if (h == 0) h = 0x746b6f32u;
    std::unordered_map<int, int> swapped;
    auto get = [&](int i) { auto it = swapped.find(i); return it == swapped.end() ? i : it->second; };
    std::vector<int> out;
    out.reserve(count);
    for (int k = 0; k < count; ++k) {
        h ^= h << 13; h ^= h >> 17; h ^= h << 5;
        int last = kSpotCount - 1 - k;
        int j = (int)(h % (uint32_t)(kSpotCount - k));
        int val = get(j);
        swapped[j] = get(last);
        swapped.erase(last);  // index `last` leaves the pool (also fine when j == last)
        out.push_back(val + 1);
    }
    return out;
}

Spot spotFromIndex(int index) {
    if (index < 1 || index > kSpotCount) return {};
    uint32_t i0 = (uint32_t)(index - 1);
    auto r = [&](uint32_t salt) { return mix32(i0 ^ salt) / 4294967295.0; };
    int ix = i0 % 50, iy = (i0 / 50) % 50, iz = i0 / 2500;
    Spot s;
    s.ahead = (ix + 0.2 + 0.6 * r(0x786f6666u)) * 14.0 + 900.0;     // 903..1597
    s.lateral = (iy + 0.2 + 0.6 * r(0x796f6666u)) * 18.0 - 450.0;   // -441..441
    s.vertical = (iz + 0.2 + 0.6 * r(0x7a6f6666u)) * 13.0 - 260.0;  // -252..252
    return s;
}

static Q4 randomOrientationAnyNose(Rng& rng, const DrillConfig& cfg) {
    int perm[3] = {0, 1, 2};
    std::swap(perm[2], perm[rng.next() % 3]);
    std::swap(perm[1], perm[rng.next() & 1]);
    double angle[3] = {0, 0, 0};
    if (cfg.axisCount <= 1) {
        angle[0] = (2 * rng.uniform() - 1) * cfg.angleRange;  // roll about the nose only
    } else {
        for (int k = 0; k < std::min(cfg.axisCount, 3); ++k)
            angle[perm[k]] = (2 * rng.uniform() - 1) * cfg.angleRange;
    }
    Q4 q = Q4::axisAngleDeg({1, 0, 0}, angle[0]) *
           (Q4::axisAngleDeg({0, 1, 0}, angle[1]) * Q4::axisAngleDeg({0, 0, 1}, angle[2]));
    return q.normalized();
}

Q4 randomOrientation(Rng& rng, const DrillConfig& cfg) {
    Q4 q = randomOrientationAnyNose(rng, cfg);
    // Redraw (about half get rejected) so the allowed orientations keep their natural spread.
    for (int tries = 0; cfg.upwardOnly && q.rotate({1, 0, 0}).z < 0; ++tries) {
        if (tries >= 64) return Q4::axisAngleDeg({1, 0, 0}, (2 * rng.uniform() - 1) * cfg.angleRange);
        q = randomOrientationAnyNose(rng, cfg);
    }
    return q;
}

std::vector<Target> buildTargets(const DrillConfig& cfg) {
    Rng rng(cfg.seed);
    std::vector<int> spots = sampleSpotIndices(cfg.seed, cfg.targetCount);
    std::vector<Target> out(cfg.targetCount);
    for (int i = 0; i < cfg.targetCount; ++i) {
        Target& t = out[i];
        t.orientation = randomOrientation(rng, cfg);
        t.arrival = i * cfg.interval + cfg.travelTime;
        t.travel = cfg.travelTime;
        t.spotIndex = spots[i];
        t.spot = spotFromIndex(t.spotIndex);
    }
    return out;
}

bool ghostOffset(const Target& t, double now, V3& out) {
    if (t.travel <= 0 || now < t.arrival - t.travel || now >= t.arrival) return false;
    double s = clamp01((t.arrival - now) / t.travel);  // 1 at spawn, 0 at arrival
    double e = (3.0 - 2.0 * s) * s * s;
    out = {t.spot.ahead * s, t.spot.lateral * e, t.spot.vertical * e};
    return true;
}

// ---------------------------------------------------------------- dynamic timing

double nextPace(double pace, Tier tier) {
    if (tier == Tier::None) return pace;
    return std::clamp(pace * (tier == Tier::Miss ? 1.10 : 0.95), kPaceMin, kPaceMax);
}

void reschedule(std::vector<Target>& targets, const DrillConfig& cfg, double pace, double now) {
    size_t i = 0;
    while (i < targets.size() && targets[i].arrival - targets[i].travel <= now) ++i;  // spawned already
    double prev = i > 0 ? targets[i - 1].arrival : now;
    for (; i < targets.size(); ++i) {
        Target& t = targets[i];
        t.travel = cfg.travelTime * pace;
        t.arrival = std::max(prev + cfg.interval * pace, now + t.travel);
        prev = t.arrival;
    }
}

// ---------------------------------------------------------------- hitbox overlap

bool hitboxesOverlap(const V3& originA, const Q4& qA, const V3& originB, const Q4& qB, const V3& offset,
                     const V3& halfIn, double margin) {
    const V3 half{halfIn.x + margin, halfIn.y + margin, halfIn.z + margin};
    const V3 ca = originA + qA.rotate(offset), cb = originB + qB.rotate(offset);
    const V3 a[3] = {qA.rotate({1, 0, 0}), qA.rotate({0, 1, 0}), qA.rotate({0, 0, 1})};
    const V3 b[3] = {qB.rotate({1, 0, 0}), qB.rotate({0, 1, 0}), qB.rotate({0, 0, 1})};
    const double h[3] = {half.x, half.y, half.z};
    const V3 d = cb - ca;
    auto separated = [&](const V3& axisIn) {
        double len = axisIn.length();
        if (len < 1e-9) return false;  // degenerate cross product (parallel edges)
        V3 axis = axisIn * (1.0 / len);
        double ra = 0, rb = 0;
        for (int i = 0; i < 3; ++i) {
            ra += h[i] * std::fabs(a[i].dot(axis));
            rb += h[i] * std::fabs(b[i].dot(axis));
        }
        return std::fabs(d.dot(axis)) > ra + rb;
    };
    for (int i = 0; i < 3; ++i)
        if (separated(a[i]) || separated(b[i])) return false;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            if (separated(a[i].cross(b[j]))) return false;
    return true;
}

// ---------------------------------------------------------------- judging

Errors orientationErrors(const Q4& carIn, const Q4& targetIn) {
    Q4 a = carIn.normalized(), b = targetIn.normalized();
    Errors e{180, 180, 180};
    V3 fa = a.rotate({1, 0, 0}), fb = b.rotate({1, 0, 0});
    e.pointing = safeAcosDeg(fa.dot(fb));

    auto twistWith = [&](const V3& ref) -> double {
        V3 ua = a.rotate(ref), ub = b.rotate(ref);
        V3 pa = ua - fb * ua.dot(fb), pb = ub - fb * ub.dot(fb);
        if (pa.length() < 1e-9 || pb.length() < 1e-9) return -1;
        return safeAcosDeg(pa.normalized().dot(pb.normalized()));
    };
    double tw = twistWith({0, 0, 1});
    if (tw < 0) tw = twistWith({0, 1, 0});
    e.twist = tw < 0 ? 180 : tw;

    if (a.dot(b) < 0) b = {-b.w, -b.x, -b.y, -b.z};
    Q4 d{a.w - b.w, a.x - b.x, a.y - b.y, a.z - b.z}, s{a.w + b.w, a.x + b.x, a.y + b.y, a.z + b.z};
    double nd = std::sqrt(d.dot(d)), ns = std::sqrt(s.dot(s));
    e.total = 4.0 * std::atan2(nd, ns) / kDeg;
    return e;
}

Errors noseOnly(Errors e) {
    e.twist = 0;
    e.total = e.pointing;
    return e;
}

Tier tierFor(const Errors& in) {
    if (!std::isfinite(in.pointing) || !std::isfinite(in.twist) || !std::isfinite(in.total))
        return Tier::Miss;
    double p = std::round(in.pointing), t = std::round(in.twist), a = std::round(in.total);
    if (p <= 7 && t <= 12 && a <= 12) return Tier::Perfect;
    if (p <= 16 && t <= 30 && a <= 30) return Tier::Great;
    if (p <= 38) return Tier::Good;
    return Tier::Miss;
}

double quality(const Errors& e) {
    if (!std::isfinite(e.pointing) || !std::isfinite(e.twist)) return 0;
    double twist = smoothstep(clamp01(1.0 - e.twist / 110.0));
    double point = smoothstep(clamp01(1.0 - e.pointing / 60.0));
    double gate = smoothstep(clamp01(1.0 - e.pointing / 80.0));
    return (0.62 * twist * point + 0.38) * gate;
}

int pointsFor(double q) { return (int)std::lround(300.0 * clamp01(q)); }

const char* tierName(Tier t) {
    switch (t) {
        case Tier::Perfect: return "PERFECT!";
        case Tier::Great: return "GREAT!";
        case Tier::Good: return "GOOD";
        case Tier::Miss: return "MISS";
        default: return "";
    }
}

void Stats::add(Tier tier, double q, int pts) {
    ++judged;
    qualitySum += q;
    score += (uint64_t)std::max(pts, 0);
    switch (tier) {
        case Tier::Perfect: ++perfect; break;
        case Tier::Great: ++great; break;
        case Tier::Good: ++good; break;
        default: ++miss; break;
    }
    if (tier == Tier::Miss) {
        combo = 0;
    } else {
        ++combo;
        bestCombo = std::max(bestCombo, combo);
    }
}

// ---------------------------------------------------------------- sound

std::vector<uint8_t> synthTierSound(Tier tier, double volume) {
    struct Note { double freq, start, dur; };
    std::vector<Note> notes;
    double length = 0.2, gain = 0.6;
    switch (tier) {
        case Tier::Perfect: notes = {{880.0, 0, 0.10}, {1108.73, 0.07, 0.10}, {1318.51, 0.14, 0.10}}; length = 0.24; break;
        case Tier::Great: notes = {{783.99, 0, 0.11}, {987.77, 0.07, 0.11}}; length = 0.18; break;
        case Tier::Good: notes = {{659.26, 0, 0.13}}; length = 0.13; break;
        default: notes = {{391.995, 0, 0.12}, {293.66, 0.08, 0.12}}; length = 0.20; gain = 0.36; break;
    }
    const int rate = 48000;
    const int n = (int)(length * rate);
    std::vector<double> buf(n, 0.0);
    for (int i = 0; i < n; ++i) {
        double t = (double)i / rate;
        for (const Note& nt : notes) {
            double f = (t - nt.start) / nt.dur;
            if (f < 0 || f >= 1) continue;
            double w = 2 * kPi * nt.freq * (t - nt.start);
            double env = std::exp(-2.5 * f) * std::pow(std::sin(kPi * f), 2);
            buf[i] += (std::sin(w) + 0.22 * std::sin(2 * w) + 0.08 * std::sin(3 * w)) * env;
        }
    }
    double peak = 0;
    for (double v : buf) peak = std::max(peak, std::fabs(v));
    double scale = peak > 0 ? std::clamp(volume, 0.0, 1.0) * gain * 32767.0 / peak : 0;

    const uint32_t dataBytes = (uint32_t)n * 2;
    std::vector<uint8_t> wav(44 + dataBytes);
    auto put32 = [&](size_t off, uint32_t v) { std::memcpy(&wav[off], &v, 4); };
    auto put16 = [&](size_t off, uint16_t v) { std::memcpy(&wav[off], &v, 2); };
    std::memcpy(&wav[0], "RIFF", 4);
    put32(4, 36 + dataBytes);
    std::memcpy(&wav[8], "WAVEfmt ", 8);
    put32(16, 16);
    put16(20, 1);         // PCM
    put16(22, 1);         // mono
    put32(24, rate);
    put32(28, rate * 2);  // byte rate
    put16(32, 2);         // block align
    put16(34, 16);        // bits
    std::memcpy(&wav[36], "data", 4);
    put32(40, dataBytes);
    for (int i = 0; i < n; ++i) {
        int16_t s = (int16_t)std::clamp(std::lround(buf[i] * scale), -32766L, 32766L);
        std::memcpy(&wav[44 + i * 2], &s, 2);
    }
    return wav;
}

uint32_t makeSeed(uint32_t previous) {
    std::random_device rd;
    uint64_t ns = (uint64_t)std::chrono::high_resolution_clock::now().time_since_epoch().count();
    uint32_t s = rd() ^ (uint32_t)ns;
    if (s == 0 || s == previous) s = previous + 1;
    if (s == 0) s = 1;
    return s;
}

}  // namespace agt
