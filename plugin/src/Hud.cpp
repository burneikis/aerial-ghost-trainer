// Canvas HUD + in-world hitbox outlines (game thread, via RegisterDrawable).
#include "pch.h"
#include "AerialGhostTrainer.h"

#include <algorithm>
#include <cmath>

using namespace agt;

namespace {
constexpr double kPi = 3.14159265358979323846;

const LinearColor kWhite{244, 249, 255, 255};
const LinearColor kLabel{191, 213, 236, 255};
const LinearColor kPanel{8, 14, 22, 190};
const LinearColor kCyan{99, 224, 255, 255};
const LinearColor kHint{255, 233, 165, 255};
const LinearColor kPink{255, 162, 191, 255};

LinearColor tierColor(Tier t) {
    switch (t) {
        case Tier::Perfect: return {255, 220, 111, 255};
        case Tier::Great: return {101, 240, 246, 255};
        case Tier::Good: return {123, 239, 156, 255};
        default: return {255, 101, 128, 255};
    }
}

LinearColor withAlpha(LinearColor c, float a) {
    c.A = std::clamp(c.A * a, 0.f, 255.f);
    return c;
}

Vector toVec(const V3& v) { return Vector{(float)v.x, (float)v.y, (float)v.z}; }
V3 toV3(const Vector& v) { return {v.X, v.Y, v.Z}; }

float easeOutCubic(float t) { t = std::clamp(t, 0.f, 1.f); return 1 - (1 - t) * (1 - t) * (1 - t); }

// Hitbox description (half extents + local offset), cached from the player's car.
struct Hitbox {
    V3 half{59.0, 42.1, 18.1};   // Octane fallback
    V3 offset{13.9, 0.0, 20.8};
};
Hitbox g_hitbox;

struct Projector {
    CanvasWrapper* c;
    V3 camLoc, camFwd;
    bool project(const V3& p, Vector2F& out) const {
        if ((p - camLoc).dot(camFwd) < 5.0) return false;
        out = c->ProjectF(toVec(p));
        return std::isfinite(out.X) && std::isfinite(out.Y);
    }
};

void line(CanvasWrapper& c, Vector2F a, Vector2F b, float w, LinearColor col) {
    c.SetColor(col);
    c.DrawLine(a, b, w);
}

void dashed(CanvasWrapper& c, Vector2F a, Vector2F b, float dash, float period, float w, LinearColor col) {
    float dx = b.X - a.X, dy = b.Y - a.Y, len = std::sqrt(dx * dx + dy * dy);
    if (len < 1) return;
    c.SetColor(col);
    for (float d = 0; d < len; d += period) {
        float e = std::min(d + dash, len);
        c.DrawLine(Vector2F{a.X + dx * d / len, a.Y + dy * d / len}, Vector2F{a.X + dx * e / len, a.Y + dy * e / len}, w);
    }
}

void fill(CanvasWrapper& c, float x, float y, float w, float h, LinearColor col) {
    c.SetColor(col);
    c.SetPosition(Vector2F{x, y});
    c.FillBox(Vector2F{w, h});
}

void circle(CanvasWrapper& c, Vector2F ctr, float r, float w, LinearColor col, int seg = 48) {
    c.SetColor(col);
    for (int i = 0; i < seg; ++i) {
        float a0 = (float)(2 * kPi * i / seg), a1 = (float)(2 * kPi * (i + 1) / seg);
        c.DrawLine(Vector2F{ctr.X + r * std::cos(a0), ctr.Y + r * std::sin(a0)},
                   Vector2F{ctr.X + r * std::cos(a1), ctr.Y + r * std::sin(a1)}, w);
    }
}

void disc(CanvasWrapper& c, Vector2F ctr, float r, LinearColor col, int seg = 20) {
    for (int i = 0; i < seg; ++i) {
        float a0 = (float)(2 * kPi * i / seg), a1 = (float)(2 * kPi * (i + 1) / seg);
        c.FillTriangle(ctr, Vector2F{ctr.X + r * std::cos(a0), ctr.Y + r * std::sin(a0)},
                       Vector2F{ctr.X + r * std::cos(a1), ctr.Y + r * std::sin(a1)}, col);
    }
}

// Corner i: bit0 -> +x, bit1 -> +y, bit2 -> +z
void boxCorners(const V3& origin, const Q4& q, V3 out[8]) {
    V3 ctr = origin + q.rotate(g_hitbox.offset);
    for (int i = 0; i < 8; ++i) {
        V3 l{(i & 1) ? g_hitbox.half.x : -g_hitbox.half.x, (i & 2) ? g_hitbox.half.y : -g_hitbox.half.y,
             (i & 4) ? g_hitbox.half.z : -g_hitbox.half.z};
        out[i] = ctr + q.rotate(l);
    }
}

const int kEdges[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3},
                           {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};

enum class BoxStyle { Solid, Dashed, Faint };

// Draw a car hitbox with orientation markers: an X on the front face and a nose arrow on the roof.
void drawCarBox(CanvasWrapper& c, const Projector& pr, const V3& origin, const Q4& q, LinearColor col, BoxStyle style,
                float u) {
    V3 w[8];
    boxCorners(origin, q, w);
    Vector2F s[8];
    bool ok[8];
    for (int i = 0; i < 8; ++i) ok[i] = pr.project(w[i], s[i]);

    auto seg = [&](Vector2F a, Vector2F b, float width) {
        if (style == BoxStyle::Dashed) {
            dashed(c, a, b, 6 * u, 10 * u, 1.8f * u, col);
        } else if (style == BoxStyle::Faint) {
            line(c, a, b, 1.0f * u, col);
        } else {
            line(c, a, b, width + 1.8f * u, LinearColor{9, 24, 34, col.A * 0.7f});
            line(c, a, b, width, col);
        }
    };
    for (auto& e : kEdges)
        if (ok[e[0]] && ok[e[1]]) seg(s[e[0]], s[e[1]], 2.2f * u);

    // front face (+x): corners 1,3,5,7 -> X
    if (ok[1] && ok[7]) seg(s[1], s[7], 1.4f * u);
    if (ok[3] && ok[5]) seg(s[3], s[5], 1.4f * u);
    // roof (+z) nose arrow: from roof center to front-top edge midpoint
    V3 roofC = (w[4] + w[5] + w[6] + w[7]) * 0.25;
    V3 roofF = (w[5] + w[7]) * 0.5;
    V3 roofL = (w[4] + w[5]) * 0.5 * 0.5 + roofC * 0.5;
    V3 roofR = (w[6] + w[7]) * 0.5 * 0.5 + roofC * 0.5;
    Vector2F a, b, l, r;
    if (pr.project(roofC, a) && pr.project(roofF, b)) {
        seg(a, b, 2.2f * u);
        if (pr.project(roofL, l)) seg(l, b, 1.6f * u);
        if (pr.project(roofR, r)) seg(r, b, 1.6f * u);
    }
}

float maxCornerRadius(const Projector& pr, const V3& origin, const Q4& q, Vector2F& ctrOut) {
    V3 w[8];
    boxCorners(origin, q, w);
    if (!pr.project(origin + q.rotate(g_hitbox.offset), ctrOut)) return 0;
    float r = 0;
    for (auto& p : w) {
        Vector2F s;
        if (pr.project(p, s)) r = std::max(r, std::hypot(s.X - ctrOut.X, s.Y - ctrOut.Y));
    }
    return r;
}
}  // namespace

// ============================================================ world overlays

void AerialGhostTrainer::DrawWorld(CanvasWrapper& c) {
    Vector2 size = c.GetSize();
    if (size.X < 160 || size.Y < 120) return;
    float u = std::clamp(size.Y / 1080.f, 0.65f, 2.0f);

    g_hitbox.half = hitboxHalf_;
    g_hitbox.offset = hitboxOffset_;

    Projector pr{&c};
    if (*pinCamera_) {
        pr.camLoc = {center_.X - 650.0, center_.Y, center_.Z + 210.0};
        pr.camFwd = V3{650.0, 0, -210.0}.normalized();
    } else {
        CameraWrapper cam = gameWrapper->GetCamera();
        if (cam.IsNull()) return;
        Rotator r = cam.GetRotation();
        pr.camLoc = toV3(cam.GetLocation());
        pr.camFwd = Q4::fromRotator(r.Pitch, r.Yaw, r.Roll).rotate({1, 0, 0});
    }
    const V3 ctr = toV3(center_);

    // Player's own hitbox, faint
    drawCarBox(c, pr, ctr, carQ_, LinearColor{255, 255, 255, 70}, BoxStyle::Faint, u);

    if (state_ == State::Running || state_ == State::Complete) {
        // Target outline on your car shortly before arrival
        if (nextJudge_ < targets_.size() && *hintTime_ > 0) {
            const Target& t = targets_[nextJudge_];
            double left = t.arrival - clock_;
            if (left <= *hintTime_) {
                float a = 0.35f + 0.65f * (float)std::clamp(1.0 - left / std::max(0.01f, *hintTime_), 0.0, 1.0);
                drawCarBox(c, pr, ctr, t.orientation, withAlpha(kHint, a * 0.96f), BoxStyle::Dashed, u);
            }
        }
        // Ghosts in flight (farthest first)
        // (bot mode: a bot hides just before it would touch your car; its wireframe takes over)
        const bool botsShowing = BotsWanted() && !botsFailed_ && !bots_.empty();
        for (size_t i = std::min(nextJudge_ + 6, targets_.size()); i-- > nextJudge_;) {
            const Target& t = targets_[i];
            V3 off;
            if (!ghostOffset(t, clock_, off)) continue;
            if (!WireframesWanted() && botsShowing && !GhostTouchesCar(t)) continue;
            double age = clock_ - (t.arrival - t.travel);
            float a = (float)std::clamp(age / 0.25, 0.0, 1.0) * 0.92f;
            drawCarBox(c, pr, ctr + off, t.orientation, withAlpha(kCyan, a), BoxStyle::Solid, u);
        }
    }

    // Tornado mode: stick guide around your car (where to push the stick now, or keep it neutral)
    if (TornadoMode() && *showStick_ && state_ == State::Running && tornado_.valid && tornadoTarget_ == nextJudge_)
        DrawTornadoGuide(c, &pr, ctr, u);

    // Judgement ring
    if (lastTier_ != Tier::None) {
        float since = std::chrono::duration<float>(Clock::now() - lastJudgeAt_).count();
        if (since < 0.8f) {
            Vector2F sc;
            float r = maxCornerRadius(pr, ctr, carQ_, sc);
            if (r > 0) {
                float p = since / 0.8f;
                circle(c, sc, r * (1.05f + 0.35f * easeOutCubic(p)), 2.0f * u, withAlpha(tierColor(lastTier_), 1 - p));
            }
        }
    }
}

void AerialGhostTrainer::DrawTornadoGuide(CanvasWrapper& c, const void* projector, const V3& ctr, float u) {
    const Projector& pr = *static_cast<const Projector*>(projector);
    Vector2F P;
    if (!pr.project(ctr + carQ_.rotate(hitboxOffset_), P)) return;
    const float R = 125 * u, fy = *invertStickY_ ? -1.f : 1.f;
    auto at = [&](double pitch, double yaw) {
        return Vector2F{P.X + (float)yaw * R, P.Y + fy * (float)pitch * R};
    };
    const TornadoPlan& t = tornado_;
    const bool neutral = t.neutralNow();
    const float off = std::hypot(inPitch_ - (float)t.pitch, inYaw_ - (float)t.yaw);
    const bool matching = off < 0.25f;
    const LinearColor good = tierColor(Tier::Good);
    const LinearColor col = matching ? good : kCyan;
    float k = 17 * u / baseGlyphH_;
    auto label = [&](float lx, float ly, const std::string& str, LinearColor lc) {
        Vector2F sz = c.GetStringSize(str, k, k);
        c.SetColor(LinearColor{0, 0, 0, 160});
        c.SetPosition(Vector2F{lx - sz.X / 2 + 1.5f * u, ly + 1.5f * u});
        c.DrawString(str, k, k, false);
        c.SetColor(lc);
        c.SetPosition(Vector2F{lx - sz.X / 2, ly});
        c.DrawString(str, k, k, false);
    };

    circle(c, P, R, 1.2f * u, withAlpha(kWhite, 0.22f), 64);
    if (int half = TornadoStickHalf()) {  // usable half: brighter arc + divider; other half dimmed
        line(c, Vector2F{P.X, P.Y - R}, Vector2F{P.X, P.Y + R}, 1.5f * u, withAlpha(kWhite, 0.35f));
        const int seg = 32;
        for (int i = 0; i < seg; ++i) {
            float a0 = (float)(kPi * (i / (double)seg - 0.5)), a1 = (float)(kPi * ((i + 1) / (double)seg - 0.5));
            line(c, Vector2F{P.X + half * R * std::cos(a0), P.Y + R * std::sin(a0)},
                 Vector2F{P.X + half * R * std::cos(a1), P.Y + R * std::sin(a1)}, 2.5f * u, withAlpha(kCyan, 0.45f));
        }
        if (half * inYaw_ < -0.25f) label(P.X, P.Y - R - 30 * u, half > 0 ? "RIGHT HALF ONLY" : "LEFT HALF ONLY", kPink);
    }
    if (neutral) {
        circle(c, P, 16 * u, 3.f * u, col, 28);
        disc(c, P, 6 * u, col);
    } else {
        Vector2F tip = at(t.pitch, t.yaw);
        float dx = tip.X - P.X, dy = tip.Y - P.Y, len = std::max(1.f, std::hypot(dx, dy));
        float ux = dx / len, uy = dy / len, hl = 16 * u;
        line(c, P, tip, 5.f * u, withAlpha(LinearColor{0, 0, 0, 255}, 0.4f));
        line(c, P, tip, 3.5f * u, col);
        c.FillTriangle(Vector2F{tip.X + ux * hl, tip.Y + uy * hl},
                       Vector2F{tip.X - uy * hl * 0.6f, tip.Y + ux * hl * 0.6f},
                       Vector2F{tip.X + uy * hl * 0.6f, tip.Y - ux * hl * 0.6f}, col);
    }
    // Your stick
    circle(c, at(inPitch_, inYaw_), 9 * u, 2.5f * u, inRoll_ == 0 ? kPink : kWhite, 20);

    char buf[96];
    if (t.alignedIn == 0 && neutral) std::snprintf(buf, sizeof buf, "STICK NEUTRAL, NOSE ON");
    else if (neutral) std::snprintf(buf, sizeof buf, "STICK NEUTRAL");
    else if (t.alignedIn > 0) std::snprintf(buf, sizeof buf, "PUSH STICK, NOSE ON IN %.1fs", t.alignedIn);
    else std::snprintf(buf, sizeof buf, "PUSH STICK");
    label(P.X, P.Y + R + 10 * u, buf, col);
    if (inRoll_ == 0) label(P.X, P.Y + R + 32 * u, TornadoRoll() < 0 ? "HOLD AIR ROLL LEFT" : "HOLD AIR ROLL RIGHT", kPink);
}

// ============================================================ screen HUD

void AerialGhostTrainer::DrawHud(CanvasWrapper& c) {
    Vector2 size = c.GetSize();
    const float W = (float)size.X, H = (float)size.Y;
    if (W < 160 || H < 120) return;
    const float s = std::min(W / 1920.f, H / 1080.f);

    if (baseGlyphH_ <= 0) {
        Vector2F g = c.GetStringSize("Ag", 1, 1);
        baseGlyphH_ = g.Y > 1 ? g.Y : 12.f;
    }
    auto text = [&](float x, float y, const std::string& str, float px, LinearColor col, int anchor) {
        float k = px / baseGlyphH_;
        Vector2F sz = c.GetStringSize(str, k, k);
        if (anchor == 1) x -= sz.X / 2;
        else if (anchor == 2) x -= sz.X;
        c.SetColor(col);
        c.SetPosition(Vector2F{x, y});
        c.DrawString(str, k, k, true);
    };
    char buf[128];

    // ---- top bar
    const float bw = 1000 * s, bh = 92 * s, bx = (W - bw) / 2, by = 16 * s;
    fill(c, bx, by, bw, bh, kPanel);
    fill(c, bx, by, bw, 2 * s, withAlpha(kCyan, 0.8f));
    const char* labels[4] = {"SCORE", "ACCURACY", "COMBO", "TARGETS"};
    std::string values[4];
    values[0] = std::to_string(stats_.score);
    std::snprintf(buf, sizeof buf, "%.1f%%", stats_.accuracy());
    values[1] = buf;
    values[2] = std::to_string(stats_.combo);
    values[3] = std::to_string(stats_.judged) + " / " + std::to_string(targets_.size());
    for (int i = 0; i < 4; ++i) {
        float cx = bx + bw * (0.125f + 0.25f * i);
        text(cx, by + 10 * s, labels[i], 15 * s, kLabel, 1);
        LinearColor vc = i == 1 ? kCyan : (i == 2 && stats_.combo >= 5 ? kPink : kWhite);
        text(cx, by + 30 * s, values[i], (i == 3 ? 34 : 38) * s, vc, 1);
    }
    float prog = targets_.empty() ? 0 : (float)stats_.judged / targets_.size();
    fill(c, bx + 24 * s, by + 80 * s, bw - 48 * s, 4 * s, LinearColor{255, 255, 255, 40});
    fill(c, bx + 24 * s, by + 80 * s, (bw - 48 * s) * prog, 4 * s, kCyan);

    // ---- status line
    std::string status;
    if (state_ == State::Aligning) {
        status = "GET READY";
    } else if (state_ == State::Complete) {
        status = "RUN COMPLETE";
    } else if (pausedNow_) {
        status = userPaused_ ? "PAUSED  (agt_pause to resume)" : "PAUSED  -  close menus and focus Rocket League";
    } else if (nextJudge_ < targets_.size()) {
        const Target& t = targets_[nextJudge_];
        double left = t.arrival - clock_;
        if (left > t.travel) status = "BETWEEN TARGETS";
        else {
            std::snprintf(buf, sizeof buf, "MATCH GHOST %d  IN  %.1f s", (int)nextJudge_ + 1, std::max(0.0, left));
            status = buf;
        }
    }
    if (cfg_.dynamic && state_ != State::Aligning) {
        std::snprintf(buf, sizeof buf, "   |   SPEED %.0f%%", 100.0 / pace_);
        status += buf;
    }
    text(W / 2, by + bh + 8 * s, status, 19 * s, kWhite, 1);
    float msgAge = std::chrono::duration<float>(Clock::now() - messageAt_).count();
    if (!message_.empty() && msgAge < 5.f)
        text(W / 2, by + bh + 32 * s, message_, 15 * s, withAlpha(kLabel, std::min(1.f, 5.f - msgAge)), 1);

    // ---- suggested input panel
    if (*showStick_ && state_ == State::Running && nextJudge_ < targets_.size())
        DrawStickPanel(c, bx + bw - 200 * s, by + bh + 12 * s, s);

    // ---- judgement card
    if (lastTier_ != Tier::None) {
        float t = std::chrono::duration<float>(Clock::now() - lastJudgeAt_).count();
        if (t < 1.05f) {
            float in = easeOutCubic(t / 0.14f);
            float out = t > 0.72f ? 1 - (t - 0.72f) / 0.33f : 1.f;
            float a = std::clamp(std::min(in, out), 0.f, 1.f);
            float x = 0.06f * W - (1 - in) * 40 * s, y = 0.40f * H - 5 * s * (t / 1.05f);
            LinearColor tc = tierColor(lastTier_);
            fill(c, x, y, 300 * s, 104 * s, withAlpha(kPanel, a));
            fill(c, x, y, 5 * s, 104 * s, withAlpha(tc, a));
            text(x + 22 * s, y + 10 * s, tierName(lastTier_), 40 * s, withAlpha(tc, a), 0);
            text(x + 22 * s, y + 56 * s, "+" + std::to_string(lastPoints_) + " POINTS", 20 * s, withAlpha(kWhite, a), 0);
            if (lastCombo_ >= 5)
                text(x + 22 * s, y + 80 * s, std::to_string(lastCombo_) + " IN A ROW", 17 * s, withAlpha(kPink, a), 0);
        }
    }

    // ---- session complete card
    if (state_ == State::Complete) {
        const float cw = 780 * s, ch = 250 * s, cx = (W - cw) / 2, cy = std::max(140 * s, 0.27f * H);
        fill(c, cx, cy, cw, ch, kPanel);
        fill(c, cx, cy, cw, 2 * s, withAlpha(kCyan, 0.8f));
        text(W / 2, cy + 16 * s, "SESSION COMPLETE", 32 * s, kWhite, 1);
        const Tier tiers[4] = {Tier::Perfect, Tier::Great, Tier::Good, Tier::Miss};
        const int counts[4] = {stats_.perfect, stats_.great, stats_.good, stats_.miss};
        const char* names[4] = {"PERFECT", "GREAT", "GOOD", "MISS"};
        for (int i = 0; i < 4; ++i) {
            float colX = cx + cw * (0.125f + 0.25f * i);
            text(colX, cy + 66 * s, std::to_string(counts[i]), 40 * s, tierColor(tiers[i]), 1);
            text(colX, cy + 116 * s, names[i], 17 * s, kLabel, 1);
        }
        std::snprintf(buf, sizeof buf, "SCORE %llu   |   ACCURACY %.1f%%   |   BEST COMBO %d",
                      (unsigned long long)stats_.score, stats_.accuracy(), stats_.bestCombo);
        text(W / 2, cy + 156 * s, buf, 21 * s, kPink, 1);
        text(W / 2, cy + 200 * s, "agt_restart for new positions   /   agt_stop to restore your car", 15 * s, kLabel, 1);
    }

    // ---- footer caption
    if (state_ == State::Running)
        text(W / 2, H - 34 * s, "Match each approaching ghost as it reaches your car. Use your normal aerial controls.",
             15 * s, withAlpha(kLabel, 0.8f), 1);
}

void AerialGhostTrainer::DrawStickPanel(CanvasWrapper& c, float x, float y, float s) {
    const Target& t = targets_[nextJudge_];
    const V3 sg = InputSigns();  // input = sgn * local rotation
    auto sgn = [&](int i) { return i == 0 ? sg.x : i == 1 ? sg.y : sg.z; };
    const int mode = std::clamp(*airRollMode_, 0, 7);
    const bool tornado = mode >= 4;
    const bool freeRoll = mode == 3;
    // Left air roll is input -1, i.e. local rotation sign -sgn(0); right is +sgn(0).
    const double leftLocal = -sgn(0);
    const bool allowNeg = mode == 0 || (mode == 1 && leftLocal < 0) || (mode == 2 && leftLocal > 0);
    const bool allowPos = mode == 0 || (mode == 1 && leftLocal > 0) || (mode == 2 && leftLocal < 0);
    InputHint hint = suggestInput(carQ_, t.orientation, allowNeg, allowPos, freeRoll, prevHintRoll_);
    if (!freeRoll) prevHintRoll_ = (int)hint.roll;
    float sRoll = (float)(sgn(0) * hint.roll), sPitch = (float)(sgn(1) * hint.pitch), sYaw = (float)(sgn(2) * hint.yaw);
    if (tornado) {  // plan is already in input space
        sRoll = (float)TornadoRoll();
        sPitch = tornado_.valid ? (float)tornado_.pitch : 0.f;
        sYaw = tornado_.valid ? (float)tornado_.yaw : 0.f;
    }

    const float w = 200 * s, h = (tornado ? 250 : 214) * s;
    fill(c, x, y, w, h, kPanel);
    float k = 14 * s / baseGlyphH_;
    auto label = [&](float lx, float ly, const char* str, LinearColor col, bool center) {
        Vector2F sz = c.GetStringSize(str, k, k);
        c.SetColor(col);
        c.SetPosition(Vector2F{center ? lx - sz.X / 2 : lx, ly});
        c.DrawString(str, k, k, true);
    };
    label(x + w / 2, y + 6 * s, "SUGGESTED INPUT", kLabel, true);

    const float R = 52 * s;
    Vector2F ctr{x + w / 2, y + 30 * s + R};
    circle(c, ctr, R, 1.5f * s, withAlpha(kWhite, 0.6f));
    line(c, Vector2F{ctr.X - R, ctr.Y}, Vector2F{ctr.X + R, ctr.Y}, 1.f, withAlpha(kWhite, 0.2f));
    line(c, Vector2F{ctr.X, ctr.Y - R}, Vector2F{ctr.X, ctr.Y + R}, 1.f, withAlpha(kWhite, 0.2f));
    const float fy = *invertStickY_ ? -1.f : 1.f;
    Vector2F you{ctr.X + inYaw_ * R, ctr.Y + fy * inPitch_ * R};
    Vector2F sug{ctr.X + sYaw * R, ctr.Y + fy * sPitch * R};
    line(c, ctr, sug, 1.5f * s, withAlpha(kCyan, 0.7f));
    disc(c, sug, 5 * s, kCyan);
    circle(c, you, 7 * s, 2.f * s, kWhite, 20);

    // roll bar: L / R ends light up for the suggested air roll button
    const float ry = ctr.Y + R + 16 * s, rx0 = ctr.X - R, rx1 = ctr.X + R;
    fill(c, rx0, ry - 1 * s, rx1 - rx0, 2 * s, withAlpha(kWhite, 0.35f));
    const bool sugL = sRoll < -0.5f, sugR = sRoll > 0.5f;
    label(rx0 - 10 * s, ry - 7 * s, "L", sugL ? kCyan : kLabel, true);
    label(rx1 + 10 * s, ry - 7 * s, "R", sugR ? kCyan : kLabel, true);
    disc(c, Vector2F{ctr.X + sRoll * R, ry}, 5 * s, kCyan);
    circle(c, Vector2F{ctr.X + inRoll_ * R, ry}, 7 * s, 2.f * s, inAirRoll_ ? kPink : kWhite, 20);
    if (tornado) {
        label(x + w / 2, ry + 9 * s, sugL ? "TORNADO: HOLD AIR ROLL L" : "TORNADO: HOLD AIR ROLL R", kCyan, true);
        if (tornado_.valid && tornado_.horizon > 0.05) {
            char buf[64];
            label(x + w / 2, ry + 27 * s, tornado_.neutralNow() ? "STICK NEUTRAL" : "PUSH STICK", kCyan, true);
            if (tornado_.alignedIn >= 0)
                std::snprintf(buf, sizeof buf, "NOSE ON IN %.1fs, %.0f DEG", tornado_.alignedIn, tornado_.error);
            else
                std::snprintf(buf, sizeof buf, "NOSE LANDS %.0f DEG OFF", tornado_.error);
            label(x + w / 2, ry + 45 * s, buf, kLabel, true);
        }
    } else if (!freeRoll) {
        label(x + w / 2, ry + 9 * s, sugL ? "HOLD AIR ROLL LEFT" : sugR ? "HOLD AIR ROLL RIGHT" : "NO AIR ROLL",
              sugL || sugR ? kCyan : kLabel, true);
    }

    label(x + 10 * s, y + h - 22 * s, "o You", kWhite, false);
    label(x + w - 92 * s, y + h - 22 * s, "* Suggested", kCyan, false);
}
