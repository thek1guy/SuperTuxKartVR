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

#ifndef HEADER_VR_STEERING_HPP
#define HEADER_VR_STEERING_HPP

/** \file vr_steering.hpp
 *  Turns two VR controllers into kart controls: the two hands hold an
 *  imaginary steering wheel, the triggers are throttle and brake.
 *
 *  Mapping (Quest Touch names):
 *    right trigger = gas          left trigger = brake / reverse
 *    right grip    = fire / throw left grip    = nitro
 *    A = drift     B = look back  Y = rescue    left menu = pause
 *    either thumbstick click = re-zero the wheel
 *
 *  This file deliberately has no dependency on STK, OpenXR or the renderer, so
 *  the mapping can be tested on its own (see tools/vr/vr_steering_test.cpp).
 *  The OpenXR layer fills in VRHandState each frame and feeds the result to
 *  PlayerController::action().
 */

/** A position in any tracking space with +Y up (the OpenXR LOCAL space works
 *  as it is). Only the height difference and the horizontal distance between
 *  the two hands are used, so it does not matter which way the player faces
 *  in that space. */
struct VRVec3
{
    float x, y, z;
};

/** Everything the steering needs to know about one controller. */
struct VRHandState
{
    VRVec3 position;
    /** False if the runtime has lost the controller. */
    bool   tracked;
    /** Squeeze / grip button, 0..1. */
    float  grip;
    /** Index trigger, 0..1. */
    float  trigger;
    bool   primary;          //!< A (right) or X (left)
    bool   secondary;        //!< B (right) or Y (left)
    bool   thumbstick_click;
    /** Menu button (left controller only; the right one is reserved by the
     *  headset system). */
    bool   menu;
};

/** The kart controls that result from the controller state. Values follow
 *  STK's conventions. */
struct VRDriveOutput
{
    /** -1..1, positive steers LEFT (same sign as PA_STEER_LEFT). */
    float steer;
    /** 0..1 */
    float accel;
    bool  brake;
    bool  nitro;
    bool  fire;
    bool  drift;
    bool  rescue;
    bool  look_back;
    /** True while the wheel is live (both hands tracked and in range). */
    bool  wheel_grabbed;
    /** True while a thumbstick click is re-zeroing the wheel. */
    bool  recenter;
    /** True while the menu button is held. The caller turns the press into
     *  a single pause / unpause (it is a level here, not an event). */
    bool  pause;
};

struct VRSteeringConfig
{
    /** Wheel angle that gives full lock, in degrees. */
    float max_wheel_angle_deg = 80.0f;
    /** Fraction of full lock that is ignored around the centre (0..1). */
    float deadzone = 0.04f;
    /** Response curve exponent. 1 is linear, above 1 is gentler near the
     *  centre and sharper at the edges. */
    float curve_exponent = 1.25f;
    /** Time constant of the low-pass filter on the wheel, in seconds. */
    float smoothing_time = 0.04f;
    /** Time constant used when the wheel is let go and returns to centre. */
    float release_time = 0.12f;
    /** Grip value above which a grip counts as pressed (fire and nitro, and
     *  the wheel grab if grab_with_grips is set). */
    float grip_threshold = 0.6f;
    /** If true the wheel is only live while both grips are squeezed. The
     *  default is false: the grips are fire (right) and nitro (left), so the
     *  wheel is live whenever both hands are tracked and in range. */
    bool  grab_with_grips = false;
    /** If the hands are closer than this (metres, measured in the wheel
     *  plane) the angle is meaningless and the wheel is treated as let go. */
    float min_hand_separation = 0.08f;
    /** If the hands are further apart than this the player is not holding a
     *  wheel (one arm dropped or stretched out) and the wheel is let go. */
    float max_hand_separation = 0.80f;
    /** If true the wheel angle is measured from where the hands were when
     *  the wheel was grabbed, so the player does not have to hold their
     *  hands level to drive straight. */
    bool  relative_to_grab = false;
    /** Throttle stays fully pressed unless the brake is used. */
    bool  auto_accelerate = false;
    /** Trigger value above which the brake counts as pressed. */
    float brake_threshold = 0.5f;
    /** Throttle values below this are treated as zero. */
    float trigger_deadzone = 0.05f;
};

class VRSteering
{
public:
    VRSteering() { reset(); }
    explicit VRSteering(const VRSteeringConfig& config) : m_config(config)
    {
        reset();
    }

    void reset();
    /** Call once per frame.
     *  \param dt   Frame time in seconds.
     *  \param left,right The two controllers, positions in the seat frame. */
    VRDriveOutput update(float dt, const VRHandState& left,
                         const VRHandState& right);

    const VRSteeringConfig& getConfig() const { return m_config; }
    void setConfig(const VRSteeringConfig& config) { m_config = config; }
    /** The current (smoothed) wheel angle in degrees, positive = left. For
     *  drawing a wheel or driving a gauge. */
    float getWheelAngleDeg() const;

private:
    VRSteeringConfig m_config;
    bool  m_grabbed;
    /** Wheel angle (radians, positive = counter-clockwise seen by the
     *  player = left) at the moment of grabbing. */
    float m_grab_angle;
    /** Smoothed steering, -1..1. */
    float m_steer;
};

#endif

/* EOF */
