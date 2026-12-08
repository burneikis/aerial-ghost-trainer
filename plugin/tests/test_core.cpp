#include <chrono>
// Native unit tests for DrillCore (build: see build.sh test)
#include "../src/DrillCore.h"

#include <cmath>
#include <cstdio>
#include <set>

using namespace agt;

static int failures = 0;
#define CHECK(cond)                                                     \
    do {                                                                \
        if (!(cond)) { std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); ++failures; } \
    } while (0)
static bool near(double a, double b, double eps = 1e-6) { return std::fabs(a - b) <= eps; }

int main() {
    // Rotator round-trip and axis conventions (UE: yaw 16384 = facing +Y, pitch 16384 = nose up)
    {
        Q4 q = Q4::fromRotator(0, 16384, 0);
        V3 f = q.rotate({1, 0, 0});
        CHECK(near(f.x, 0, 1e-6) && near(f.y, 1, 1e-6));
        q = Q4::fromRotator(4000, 0, 0);
        CHECK(q.rotate({1, 0, 0}).z > 0.3);
        for (int p : {-12000, -100, 0, 3000, 15000})
            for (int y : {-30000, -5, 0, 9000, 32000})
                for (int r : {-32000, -7000, 0, 500, 20000}) {
                    int p2, y2, r2;
                    Q4::fromRotator(p, y, r).toRotator(p2, y2, r2);
                    Q4 a = Q4::fromRotator(p, y, r), b = Q4::fromRotator(p2, y2, r2);
                    CHECK(orientationErrors(a, b).total < 0.05);
                }
    }
    // Errors
    {
        Q4 id;
        Errors e = orientationErrors(id, id);
        CHECK(near(e.pointing, 0, 1e-4) && near(e.twist, 0, 1e-4) && near(e.total, 0, 1e-4));
        e = orientationErrors(id, Q4::axisAngleDeg({1, 0, 0}, 40));  // pure roll
        CHECK(near(e.pointing, 0, 1e-4) && near(e.twist, 40, 1e-3) && near(e.total, 40, 1e-3));
        e = orientationErrors(id, Q4::axisAngleDeg({0, 0, 1}, 25));  // pure yaw
        CHECK(near(e.pointing, 25, 1e-3) && near(e.twist, 0, 1e-3) && near(e.total, 25, 1e-3));
        CHECK(tierFor(orientationErrors(id, Q4::axisAngleDeg({1, 0, 0}, 10))) == Tier::Perfect);
        CHECK(tierFor(orientationErrors(id, Q4::axisAngleDeg({1, 0, 0}, 25))) == Tier::Great);
        CHECK(tierFor(orientationErrors(id, Q4::axisAngleDeg({1, 0, 0}, 90))) == Tier::Good);
        CHECK(tierFor(orientationErrors(id, Q4::axisAngleDeg({0, 1, 0}, 60))) == Tier::Miss);
        CHECK(pointsFor(quality(orientationErrors(id, id))) == 300);
    }
    // Spot sampling: distinct, in range, deterministic
    {
        auto a = sampleSpotIndices(12345, 256), b = sampleSpotIndices(12345, 256);
        CHECK(a == b);
        std::set<int> s(a.begin(), a.end());
        CHECK((int)s.size() == 256);
        CHECK(*s.begin() >= 1 && *s.rbegin() <= kSpotCount);
        auto all = sampleSpotIndices(7, kSpotCount);
        std::set<int> sa(all.begin(), all.end());
        CHECK((int)sa.size() == kSpotCount);
        for (int i : {1, 50000, 100000}) {
            Spot sp = spotFromIndex(i);
            CHECK(sp.ahead >= 900 && sp.ahead <= 1600);
            CHECK(std::fabs(sp.lateral) <= 450 && std::fabs(sp.vertical) <= 260);
        }
    }
    // Targets + ghost flight
    {
        DrillConfig c = DrillConfig::forDifficulty(0, 32, 99);
        auto ts = buildTargets(c);
        CHECK((int)ts.size() == 32);
        for (auto& t : ts) {  // Easy: roll only, within 45 deg
            Errors e = orientationErrors(Q4{}, t.orientation);
            CHECK(e.pointing < 1e-3 && e.total <= 45.001);
        }
        V3 o;
        CHECK(!ghostOffset(ts[0], -0.1, o));
        CHECK(ghostOffset(ts[0], 0.0, o) && near(o.x, ts[0].spot.ahead, 1e-9));
        CHECK(ghostOffset(ts[0], ts[0].arrival - 1e-6, o) && o.length() < 0.01);
        CHECK(near(ts[3].arrival, 3 * 3.5 + 5.0));
        for (int d = 0; d <= 3; ++d) {  // upward only: nose never below the horizon
            DrillConfig u = DrillConfig::forDifficulty(d, 256, 7 + d);
            u.upwardOnly = true;
            for (auto& t : buildTargets(u)) CHECK(t.orientation.rotate({1, 0, 0}).z >= 0);
        }
        DrillConfig h = DrillConfig::forDifficulty(3, 256, 5);
        CHECK(near(h.interval, 1.3) && h.axisCount == 3);
    }
    // Dynamic timing
    {
        CHECK(nextPace(1.0, Tier::Perfect) < 1.0 && nextPace(1.0, Tier::Good) < 1.0);
        CHECK(nextPace(1.0, Tier::Miss) > 1.0 && nextPace(1.0, Tier::None) == 1.0);
        CHECK(near(nextPace(kPaceMin, Tier::Perfect), kPaceMin) && near(nextPace(kPaceMax, Tier::Miss), kPaceMax));
        DrillConfig c = DrillConfig::forDifficulty(1, 16, 7);  // interval 2.6, travel 3.5
        auto ts = buildTargets(c);
        const double now = 3.0;  // targets 0 and 1 in flight (spawn 0, 2.6), 2+ not spawned (5.2)
        auto before = ts;
        reschedule(ts, c, 0.5, now);
        CHECK(near(ts[0].arrival, before[0].arrival) && near(ts[1].arrival, before[1].arrival));
        CHECK(near(ts[1].travel, 3.5) && near(ts[2].travel, 1.75));
        CHECK(near(ts[2].arrival, ts[1].arrival + 1.3) && near(ts[3].arrival, ts[2].arrival + 1.3));
        CHECK(ts[2].arrival - ts[2].travel >= now);
        reschedule(ts, c, 2.0, now);  // slower: interval 5.2, travel 7
        CHECK(near(ts[2].arrival, before[1].arrival + 5.2) && near(ts[2].travel, 7.0));
        CHECK(near(ts[3].arrival, ts[2].arrival + 5.2));
        auto fresh = buildTargets(c);
        reschedule(fresh, c, 1.0, 0.0);  // pace 1 keeps the base schedule
        CHECK(near(fresh[5].arrival, 5 * 2.6 + 3.5) && near(fresh[5].travel, 3.5));
    }
    // Hitbox overlap
    {
        V3 half{59, 42, 18}, off{14, 0, 21};
        Q4 id;
        CHECK(hitboxesOverlap({0, 0, 0}, id, {100, 0, 0}, id, off, half, 0));    // 118 long -> overlap
        CHECK(!hitboxesOverlap({0, 0, 0}, id, {130, 0, 0}, id, off, half, 0));
        CHECK(hitboxesOverlap({0, 0, 0}, id, {130, 0, 0}, id, off, half, 10));   // margin
        CHECK(!hitboxesOverlap({0, 0, 0}, id, {0, 0, 50}, id, off, half, 0));    // 36 tall
        Q4 tilt = Q4::axisAngleDeg({0, 1, 0}, 90);                               // nose up: long axis vertical
        CHECK(hitboxesOverlap({0, 0, 0}, id, {0, 0, 70}, tilt, off, half, 0));
        CHECK(!hitboxesOverlap({0, 0, 0}, id, {0, 0, 200}, tilt, off, half, 0));
    }
    // Stats
    {
        Stats s;
        s.add(Tier::Perfect, 1.0, 300);
        s.add(Tier::Good, 0.5, 150);
        s.add(Tier::Miss, 0.0, 0);
        s.add(Tier::Great, 0.8, 240);
        CHECK(s.score == 690 && s.combo == 1 && s.bestCombo == 2 && near(s.accuracy(), 57.5));
    }
    // Suggested-input rotation vector
    {
        V3 r = Q4::axisAngleDeg({0, 1, 0}, 30).rotationVector();
        CHECK(near(r.y, 30 * 3.14159265358979 / 180, 1e-9) && near(r.x, 0) && near(r.z, 0));
    }
    // Suggested input: directional air roll
    {
        Q4 id;
        Q4 rollPos = Q4::axisAngleDeg({1, 0, 0}, 90), rollNeg = Q4::axisAngleDeg({1, 0, 0}, -90);
        CHECK(suggestInput(id, rollPos, true, true, false).roll == 1);
        CHECK(suggestInput(id, rollNeg, true, true, false).roll == -1);
        CHECK(suggestInput(id, rollPos, true, false, false).roll == -1);   // only negative: the long way
        CHECK(suggestInput(id, rollNeg, false, true, false).roll == 1);
        CHECK(suggestInput(id, id, true, true, false).roll == 0);          // nothing to do: release
        CHECK(suggestInput(id, Q4::axisAngleDeg({1, 0, 0}, 3), true, true, false).roll == 0);
        InputHint p = suggestInput(id, Q4::axisAngleDeg({0, 1, 0}, 30), true, true, false);
        CHECK(p.roll == 0 && p.pitch > 0.5 && near(p.yaw, 0, 1e-6));       // pure pitch: no roll
        InputHint f = suggestInput(id, Q4::axisAngleDeg({1, 0, 0}, 30), false, false, true);
        CHECK(f.roll > 0.5 && f.roll < 1);                                  // free roll is proportional
        // stickiness: near 180 degrees both directions tie, keep the previous one
        Q4 half = Q4::axisAngleDeg({1, 0, 0}, 179);
        CHECK(suggestInput(id, half, true, true, false, -1).roll == -1);
        CHECK(suggestInput(id, half, true, true, false, 1).roll == 1);
    }
    // Air control model + tornado planner
    {
        const V3 sgn{1, 1, 1};
        AirState st;
        for (int i = 0; i < 120; ++i) airStep(st, {1, 0, 0}, sgn, 1.0 / 120);
        CHECK(near(st.w.x, kMaxAngSpeed, 1e-6));                    // roll capped at 5.5 rad/s
        for (int i = 0; i < 240; ++i) airStep(st, {0, 0, 0}, sgn, 1.0 / 120);
        CHECK(std::fabs(st.w.x) < 0.1);                             // roll damps out
        CHECK(coastRotation({1, 0, 0}).x > 0.15 && coastRotation({1, 0, 0}).x < 0.3);

        // Nose turns of any size settle within about a second and stay (roll keeps the nose still).
        for (double ang : {30.0, 80.0, 150.0})
            for (V3 ax : {V3{0, 1, 0}, V3{0, 0, 1}, V3{0, 0.7, 0.7}}) {
                Q4 tg = Q4::axisAngleDeg(ax, ang) * Q4::axisAngleDeg({1, 0, 0}, 50);
                TornadoPlan p = planTornado(AirState{}, tg, 2.0, -1, sgn);
                CHECK(p.valid && !p.neutralNow() && p.error < 5.0 && p.alignedIn > 0 && p.alignedIn < 2.0);
            }
        // Half-stick modes: never suggest the forbidden side, still line up.
        for (int half : {1, -1})
            for (V3 ax : {V3{0, 1, 0}, V3{0, 0, 1}, V3{0, 0, -1}}) {
                AirState st;
                Q4 tg = Q4::axisAngleDeg(ax, 90);
                TornadoPlan prev;
                bool ok = true;
                for (int i = 0; i < 300; ++i) {  // follow the advice for 2.5 s at 120 Hz
                    prev = planTornado(st, tg, 2.5 - i / 120.0, -half, sgn, &prev, half);
                    if (half * prev.yaw < 0) ok = false;
                    airStep(st, {(double)-half, prev.pitch, prev.yaw}, sgn, 1.0 / 120);
                }
                CHECK(ok && prev.error < 10.0);
            }
        // Already facing it (other twist): neutral.
        {
            AirState s0;
            s0.w = {-5.5, 0, 0};
            TornadoPlan p = planTornado(s0, Q4::axisAngleDeg({1, 0, 0}, 77), 2.0, -1, sgn);
            CHECK(p.neutralNow() && p.error < 2.0 && p.alignedIn == 0);
        }
        CHECK(noseOnly(orientationErrors(Q4{}, Q4::axisAngleDeg({1, 0, 0}, 120))).total < 1e-6);
        auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < 20; ++i) planTornado(AirState{}, Q4::axisAngleDeg({0, 1, 0}, 120), 4.0, -1, sgn);
        double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / 20;
        std::printf("planTornado (4 s horizon): %.2f ms\n", ms);
    }
    // Sound
    {
        auto w = synthTierSound(Tier::Perfect, 0.4);
        CHECK(w.size() == 44 + (size_t)(0.24 * 48000) * 2);
        CHECK(w[0] == 'R' && w[8] == 'W');
    }
    std::printf(failures ? "%d FAILURES\n" : "all tests passed\n", failures);
    return failures ? 1 : 0;
}
