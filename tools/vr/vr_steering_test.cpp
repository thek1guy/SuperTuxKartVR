// Standalone test for src/vr/vr_steering.*. Not part of the game build.
//
// Build and run from the repository root:
//   g++ -std=c++14 -Wall -Wextra -I src tools/vr/vr_steering_test.cpp src/vr/vr_steering.cpp -o /tmp/vr_steering_test && /tmp/vr_steering_test

#include "vr/vr_steering.hpp"

#include <cmath>
#include <cstdio>

static int g_failures = 0;
static int g_checks   = 0;

#define CHECK(cond, ...)                                                   \
    do {                                                                   \
        g_checks++;                                                        \
        if (!(cond)) {                                                     \
            g_failures++;                                                  \
            std::printf("FAIL line %d: %s  ", __LINE__, #cond);            \
            std::printf(__VA_ARGS__);                                      \
            std::printf("\n");                                             \
        }                                                                  \
    } while (0)

static const float PI = 3.14159265358979f;

static VRHandState hand(float x, float y, float grip = 1.0f)
{
    VRHandState h = {};
    h.position.x = x;
    h.position.y = y;
    h.position.z = -0.4f;
    h.tracked = true;
    h.grip = grip;
    return h;
}

/** Hands on a wheel of the given diameter, turned by angle_deg
 *  (positive = counter-clockwise as the player sees it = steer left). */
static void wheel(float angle_deg, VRHandState& l, VRHandState& r,
                  float grip = 1.0f)
{
    const float a = angle_deg * PI / 180.0f;
    const float radius = 0.20f;
    l = hand(-radius * std::cos(a), -radius * std::sin(a), grip);
    r = hand( radius * std::cos(a),  radius * std::sin(a), grip);
}

/** Runs the steering for 'seconds' at 'hz' with the hands held still. */
static VRDriveOutput settle(VRSteering& s, const VRHandState& l,
                            const VRHandState& r, float seconds = 1.0f,
                            float hz = 90.0f)
{
    VRDriveOutput out = {};
    const int n = (int)(seconds * hz);
    for (int i = 0; i < n; i++)
        out = s.update(1.0f / hz, l, r);
    return out;
}

int main()
{
    VRHandState l, r;

    // Level hands, wheel grabbed: straight ahead.
    {
        VRSteering s;
        wheel(0, l, r);
        VRDriveOutput o = settle(s, l, r);
        CHECK(std::fabs(o.steer) < 1e-4f, "steer=%f", o.steer);
        CHECK(o.wheel_grabbed, "not grabbed");
    }

    // Counter-clockwise (right hand up) steers left, clockwise steers right.
    {
        VRSteering s;
        wheel(0, l, r);
        settle(s, l, r, 0.2f);            // grab at 0 degrees
        wheel(45, l, r);
        VRDriveOutput o = settle(s, l, r);
        CHECK(o.steer > 0.2f && o.steer < 0.95f, "left 45deg: %f", o.steer);

        VRSteering s2;
        wheel(0, l, r);
        settle(s2, l, r, 0.2f);
        wheel(-45, l, r);
        VRDriveOutput o2 = settle(s2, l, r);
        CHECK(o2.steer < -0.2f && o2.steer > -0.95f, "right 45deg: %f", o2.steer);
        CHECK(std::fabs(o.steer + o2.steer) < 1e-3f,
              "asymmetric: %f vs %f", o.steer, o2.steer);
    }

    // Full lock and beyond saturates at exactly +-1.
    {
        VRSteering s;
        wheel(0, l, r);
        settle(s, l, r, 0.2f);
        wheel(90, l, r);
        CHECK(settle(s, l, r).steer > 0.999f, "lock left");
        wheel(150, l, r);
        CHECK(settle(s, l, r).steer <= 1.0f, "over lock must not exceed 1");
        wheel(-90, l, r);
        CHECK(settle(s, l, r).steer < -0.999f, "lock right");
    }

    // Monotonic: more wheel angle never gives less steering.
    {
        float prev = -2.0f;
        for (int deg = -90; deg <= 90; deg += 5)
        {
            VRSteering s;
            wheel(0, l, r);
            settle(s, l, r, 0.2f);
            wheel((float)deg, l, r);
            float v = settle(s, l, r, 1.5f).steer;
            CHECK(v >= prev - 1e-4f, "not monotonic at %d: %f < %f",
                  deg, v, prev);
            prev = v;
        }
    }

    // Deadzone: a small wiggle does nothing.
    {
        VRSteering s;
        wheel(0, l, r);
        settle(s, l, r, 0.2f);
        wheel(1, l, r);                   // 1/80 = 1.3% < 4% deadzone
        CHECK(std::fabs(settle(s, l, r).steer) < 1e-4f, "deadzone");
    }

    // Relative to grab: hands tilted 30 degrees when grabbing still drive
    // straight; turning further from there steers.
    {
        VRSteeringConfig cfg;
        cfg.relative_to_grab = true;
        VRSteering s(cfg);
        wheel(30, l, r);
        CHECK(std::fabs(settle(s, l, r, 0.5f).steer) < 1e-4f, "tilted grab");
        wheel(60, l, r);
        CHECK(settle(s, l, r).steer > 0.1f, "relative turn");
    }

    // Absolute mode (the default): the same tilted grab already steers.
    {
        VRSteering s;
        wheel(30, l, r);
        CHECK(settle(s, l, r).steer > 0.1f, "absolute mode");
    }

    // A thumbstick click sets the zero, and it survives losing tracking.
    {
        VRSteering s;
        wheel(30, l, r);
        settle(s, l, r, 0.2f);
        l.thumbstick_click = true;
        settle(s, l, r, 0.2f);
        l.thumbstick_click = false;
        CHECK(std::fabs(settle(s, l, r, 0.5f).steer) < 1e-3f, "zero set");
        l.tracked = false;
        settle(s, l, r, 0.5f);
        l.tracked = true;
        CHECK(std::fabs(settle(s, l, r, 0.5f).steer) < 1e-3f,
              "zero kept after tracking loss");
        wheel(50, l, r);
        CHECK(settle(s, l, r).steer > 0.1f, "turn from the new zero");
    }

    // Grip-to-grab mode: letting go of the grips centres the wheel, and
    // re-grabbing re-zeroes.
    {
        VRSteeringConfig cfg;
        cfg.grab_with_grips = true;
        cfg.relative_to_grab = true;
        VRSteering s(cfg);
        wheel(0, l, r);
        settle(s, l, r, 0.2f);
        wheel(60, l, r);
        CHECK(settle(s, l, r).steer > 0.3f, "turned");
        wheel(60, l, r, 0.0f);            // released
        VRDriveOutput o = settle(s, l, r, 1.5f);
        CHECK(std::fabs(o.steer) < 0.01f, "returns to centre: %f", o.steer);
        CHECK(!o.wheel_grabbed, "still grabbed");
        wheel(60, l, r);                  // grab again at 60 degrees
        CHECK(std::fabs(settle(s, l, r, 0.5f).steer) < 1e-3f, "re-zero");
    }

    // A lost controller counts as let go.
    {
        VRSteering s;
        wheel(0, l, r);
        settle(s, l, r, 0.2f);
        wheel(60, l, r);
        settle(s, l, r);
        r.tracked = false;
        CHECK(std::fabs(settle(s, l, r, 1.5f).steer) < 0.01f, "lost tracking");
    }

    // Hands on top of each other: angle is meaningless, wheel is let go.
    {
        VRSteering s;
        wheel(0, l, r);
        settle(s, l, r, 0.2f);
        l = hand(0.0f, 0.0f);
        r = hand(0.01f, 0.01f);
        VRDriveOutput o = settle(s, l, r, 1.0f);
        CHECK(!o.wheel_grabbed && std::fabs(o.steer) < 0.01f, "hands together");
    }

    // Result must not depend on the frame rate.
    {
        VRSteering a, b;
        wheel(0, l, r);
        settle(a, l, r, 0.2f, 60.0f);
        settle(b, l, r, 0.2f, 144.0f);
        wheel(50, l, r);
        float sa = settle(a, l, r, 0.1f, 60.0f).steer;
        float sb = settle(b, l, r, 0.1f, 144.0f).steer;
        CHECK(std::fabs(sa - sb) < 0.01f, "60Hz %f vs 144Hz %f", sa, sb);
    }

    // The steering must not depend on which way the player faces: rotating
    // both hands about the vertical axis gives the same result.
    {
        const float yaws[] = {0.0f, 37.0f, 90.0f, 180.0f, -120.0f, 271.0f};
        const float turns[] = {-60.0f, -25.0f, 25.0f, 60.0f, 85.0f};
        for (float turn : turns)
        {
            float expected = 0.0f;
            for (int i = 0; i < 6; i++)
            {
                const float yaw = yaws[i] * PI / 180.0f;
                const float c = std::cos(yaw), sn = std::sin(yaw);
                auto rotated = [&](VRHandState& h) {
                    const float x = h.position.x, z = h.position.z;
                    h.position.x = x * c - z * sn;
                    h.position.z = x * sn + z * c;
                    h.position.x += 3.0f;      // and a far-off origin
                    h.position.z -= 5.0f;
                };
                VRSteering s;
                wheel(0, l, r);
                rotated(l);
                rotated(r);
                settle(s, l, r, 0.2f);
                wheel(turn, l, r);
                rotated(l);
                rotated(r);
                const float v = settle(s, l, r).steer;
                if (i == 0)
                    expected = v;
                CHECK(std::fabs(v - expected) < 1e-3f,
                      "turn %.0f yaw %.0f: %f vs %f", turn, yaws[i], v,
                      expected);
            }
            CHECK((turn > 0) == (expected > 0), "sign at turn %.0f", turn);
        }
    }

    // Throttle and brake.
    {
        VRSteering s;
        VRHandState lh = hand(-0.2f, 0.0f), rh = hand(0.2f, 0.0f);
        rh.trigger = 0.8f;
        VRDriveOutput o = s.update(0.011f, lh, rh);
        CHECK(std::fabs(o.accel - 0.8f) < 1e-5f && !o.brake, "throttle");

        rh.trigger = 0.03f;               // inside trigger deadzone
        o = s.update(0.011f, lh, rh);
        CHECK(o.accel == 0.0f, "throttle deadzone");

        rh.trigger = 1.0f;
        lh.trigger = 0.9f;
        o = s.update(0.011f, lh, rh);
        CHECK(o.brake && o.accel == 0.0f, "brake wins");

        lh.trigger = 0.3f;                // below brake threshold
        o = s.update(0.011f, lh, rh);
        CHECK(!o.brake && o.accel == 1.0f, "light brake touch");
    }

    // Auto accelerate.
    {
        VRSteeringConfig cfg;
        cfg.auto_accelerate = true;
        VRSteering s(cfg);
        VRHandState lh = hand(-0.2f, 0.0f), rh = hand(0.2f, 0.0f);
        CHECK(s.update(0.011f, lh, rh).accel == 1.0f, "auto accel");
        lh.trigger = 1.0f;
        VRDriveOutput o = s.update(0.011f, lh, rh);
        CHECK(o.brake && o.accel == 0.0f, "auto accel yields to brake");
    }

    // Buttons: right grip = fire, left grip = nitro, A = drift,
    // B = look back, Y = rescue. Each one must act alone.
    {
        VRSteering s;
        VRHandState lh = hand(-0.2f, 0.0f, 0.0f), rh = hand(0.2f, 0.0f, 0.0f);
        VRDriveOutput o = s.update(0.011f, lh, rh);
        CHECK(!o.nitro && !o.fire && !o.look_back && !o.drift && !o.rescue &&
              !o.recenter && !o.pause, "idle hands press nothing");

        rh.grip = 1.0f;
        o = s.update(0.011f, lh, rh);
        CHECK(o.fire && !o.nitro, "right grip is fire only");
        rh.grip = 0.0f;
        lh.grip = 1.0f;
        o = s.update(0.011f, lh, rh);
        CHECK(o.nitro && !o.fire, "left grip is nitro only");
        lh.grip = 0.0f;

        rh.primary = true;
        o = s.update(0.011f, lh, rh);
        CHECK(o.drift && !o.look_back && !o.rescue, "A is drift only");
        rh.primary = false;
        rh.secondary = true;
        o = s.update(0.011f, lh, rh);
        CHECK(o.look_back && !o.drift && !o.rescue, "B is look back only");
        rh.secondary = false;
        lh.secondary = true;
        o = s.update(0.011f, lh, rh);
        CHECK(o.rescue && !o.drift && !o.look_back, "Y is rescue only");
        lh.secondary = false;
        lh.menu = true;
        o = s.update(0.011f, lh, rh);
        CHECK(o.pause && !o.rescue && !o.drift && !o.look_back,
              "left menu is pause only");
        lh.menu = false;
        rh.menu = true;                    // the right one is never bound
        o = s.update(0.011f, lh, rh);
        CHECK(!o.pause, "right menu is ignored");
        rh.menu = false;
        lh.primary = true;                 // X does nothing
        o = s.update(0.011f, lh, rh);
        CHECK(!o.rescue && !o.drift && !o.look_back && !o.nitro, "X unused");
        lh.primary = false;

        rh.grip = 1.0f;
        rh.primary = true;
        rh.tracked = false;
        o = s.update(0.011f, lh, rh);
        CHECK(o.fire && o.drift, "buttons work without position tracking");
    }

    // Default mode: squeezing the grips (fire / nitro) must not change the
    // wheel, and the wheel works with the grips released.
    {
        VRSteering s;
        wheel(0, l, r, 0.0f);
        settle(s, l, r, 0.2f);
        wheel(45, l, r, 0.0f);
        float released = settle(s, l, r).steer;
        VRSteering s2;
        wheel(0, l, r, 1.0f);
        settle(s2, l, r, 0.2f);
        wheel(45, l, r, 1.0f);
        float squeezed = settle(s2, l, r).steer;
        CHECK(released > 0.2f, "wheel live without grips: %f", released);
        CHECK(std::fabs(released - squeezed) < 1e-3f,
              "grips changed the wheel: %f vs %f", released, squeezed);
    }

    // Default mode: hands too far apart (one arm dropped) let go of the wheel.
    {
        VRSteering s;
        wheel(0, l, r);
        settle(s, l, r, 0.2f);
        wheel(60, l, r);
        CHECK(settle(s, l, r).steer > 0.3f, "turned");
        l = hand(-0.6f, -0.5f);
        r = hand(0.6f, 0.5f);              // 1.5 m apart
        VRDriveOutput o = settle(s, l, r, 1.5f);
        CHECK(!o.wheel_grabbed && std::fabs(o.steer) < 0.01f,
              "far apart: grabbed=%d steer=%f", (int)o.wheel_grabbed, o.steer);
    }

    // Thumbstick click re-zeroes the wheel at the current hand angle, for
    // either hand, and releasing the click keeps the new zero.
    {
        for (int hand_idx = 0; hand_idx < 2; hand_idx++)
        {
            VRSteering s;
            wheel(0, l, r, 0.0f);
            settle(s, l, r, 0.2f);
            wheel(50, l, r, 0.0f);
            CHECK(settle(s, l, r).steer > 0.2f, "turned before recenter");
            (hand_idx == 0 ? l : r).thumbstick_click = true;
            VRDriveOutput o = settle(s, l, r, 0.5f);
            CHECK(o.recenter && std::fabs(o.steer) < 1e-3f,
                  "recentering: steer=%f", o.steer);
            l.thumbstick_click = r.thumbstick_click = false;
            o = settle(s, l, r, 0.5f);
            CHECK(!o.recenter && std::fabs(o.steer) < 1e-3f,
                  "zero kept after release: %f", o.steer);
            wheel(80, l, r, 0.0f);         // 30 degrees past the new zero
            float v = settle(s, l, r).steer;
            wheel(0, l, r, 0.0f);
            wheel(30, l, r, 0.0f);
            VRSteering ref;
            wheel(0, l, r, 0.0f);
            settle(ref, l, r, 0.2f);
            wheel(30, l, r, 0.0f);
            float expect = settle(ref, l, r).steer;
            CHECK(std::fabs(v - expect) < 1e-3f,
                  "30deg from new zero: %f vs %f", v, expect);
        }
    }

    std::printf("%d checks, %d failed\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
