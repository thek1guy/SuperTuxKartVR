//
//  SuperTuxKart - a fun racing game with go-kart
//
//  This program is free software; you can redistribute it and/or
//  modify it under the terms of the GNU General Public License
//  as published by the Free Software Foundation; either version 3
//  of the License, or (at your option) any later version.
//
//  This program is distributed in the hope that it will be useful,
//  but WITHOUT ANY WARRANTY; without even the implied warranty of
//  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
//  GNU General Public License for more details.

#include "vr/vr_steering.hpp"

#include <algorithm>
#include <cmath>

namespace
{
    const float PI = 3.14159265358979f;

    float clampf(float v, float lo, float hi)
    {
        return std::max(lo, std::min(hi, v));
    }

    /** Moves 'current' towards 'target' as a first-order low-pass filter
     *  with the given time constant. Frame-rate independent. */
    float lowPass(float current, float target, float dt, float time_constant)
    {
        if (time_constant <= 0.0f || dt <= 0.0f)
            return target;
        const float alpha = 1.0f - std::exp(-dt / time_constant);
        return current + (target - current) * alpha;
    }

    /** Wraps an angle to (-PI, PI]. */
    float wrapAngle(float a)
    {
        while (a >   PI) a -= 2.0f * PI;
        while (a <= -PI) a += 2.0f * PI;
        return a;
    }
}   // anonymous namespace

// ----------------------------------------------------------------------------
void VRSteering::reset()
{
    m_grabbed    = false;
    m_grab_angle = 0.0f;
    m_steer      = 0.0f;
}   // reset

// ----------------------------------------------------------------------------
float VRSteering::getWheelAngleDeg() const
{
    return m_steer * m_config.max_wheel_angle_deg;
}   // getWheelAngleDeg

// ----------------------------------------------------------------------------
VRDriveOutput VRSteering::update(float dt, const VRHandState& left,
                                 const VRHandState& right)
{
    const VRSteeringConfig& c = m_config;
    VRDriveOutput out = {};

    // ---- Wheel ------------------------------------------------------------
    // The wheel faces the player, so its angle is how steeply the line from
    // the left hand to the right hand climbs: the height difference against
    // the horizontal distance between the hands. Using the horizontal
    // distance (X and Z together) makes this independent of which way the
    // player faces in the tracking space. Right hand above the left hand
    // turns the wheel counter-clockwise, which is steering left. The angle
    // is limited to +-90 degrees (hands level to hands stacked vertically).
    const bool both_tracked = left.tracked && right.tracked;
    const bool grips_ok = !c.grab_with_grips ||
                          (left.grip  >= c.grip_threshold &&
                           right.grip >= c.grip_threshold);
    const float dx = right.position.x - left.position.x;
    const float dy = right.position.y - left.position.y;
    const float dz = right.position.z - left.position.z;
    const float dh = std::sqrt(dx * dx + dz * dz);   // horizontal distance
    const float separation = std::sqrt(dh * dh + dy * dy);
    const bool usable = both_tracked && grips_ok &&
                        separation >= c.min_hand_separation &&
                        separation <= c.max_hand_separation;
    const bool recenter = (left.tracked && left.thumbstick_click) ||
                          (right.tracked && right.thumbstick_click);

    float target = 0.0f;
    float time_constant = c.release_time;
    if (usable)
    {
        const float angle = std::atan2(dy, dh);
        if (!m_grabbed)
        {
            m_grabbed    = true;
            m_grab_angle = c.relative_to_grab ? angle : 0.0f;
        }
        // Holding a thumbstick click makes the current hand angle "straight".
        if (recenter && c.relative_to_grab)
            m_grab_angle = angle;

        const float max_angle = c.max_wheel_angle_deg * PI / 180.0f;
        const float rel = wrapAngle(angle - m_grab_angle);
        float x = clampf(rel / max_angle, -1.0f, 1.0f);

        // Deadzone, rescaled so the output still reaches +-1 at full lock,
        // then the response curve.
        const float mag = std::fabs(x);
        if (mag <= c.deadzone)
            x = 0.0f;
        else
        {
            const float scaled = (mag - c.deadzone) / (1.0f - c.deadzone);
            x = std::copysign(std::pow(scaled, c.curve_exponent), x);
        }
        target = x;
        time_constant = c.smoothing_time;
    }
    else
    {
        m_grabbed = false;
    }

    m_steer = lowPass(m_steer, target, dt, time_constant);
    out.steer = clampf(m_steer, -1.0f, 1.0f);
    out.wheel_grabbed = m_grabbed;
    out.recenter = usable && recenter;

    // ---- Pedals and buttons -------------------------------------------------
    // These do not depend on the controllers being tracked: a hand held low
    // in the lap or outside the headset cameras loses its position but its
    // buttons still work (an inactive controller reads as all zero anyway).
    const float throttle = right.trigger;
    const float brake    = left.trigger;
    out.brake = brake >= c.brake_threshold;

    float accel = throttle < c.trigger_deadzone ? 0.0f : throttle;
    if (c.auto_accelerate)
        accel = 1.0f;
    // Braking always wins over throttle, like in PlayerController.
    out.accel = out.brake ? 0.0f : clampf(accel, 0.0f, 1.0f);

    out.fire      = right.grip >= c.grip_threshold;
    out.nitro     = left.grip  >= c.grip_threshold;
    out.drift     = right.primary;      // A
    out.look_back = right.secondary;    // B
    out.rescue    = left.secondary;     // Y
    out.pause     = left.menu;          // left menu button

    return out;
}   // update
