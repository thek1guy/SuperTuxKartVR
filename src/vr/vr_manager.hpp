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

#ifndef HEADER_VR_MANAGER_HPP
#define HEADER_VR_MANAGER_HPP

#ifdef ENABLE_VR

#include "vr/vr_steering.hpp"

/** Owns the OpenXR instance and session, reads the Touch controllers once per
 *  main loop iteration and drives the local player's kart through
 *  VRSteering. Step 1 of the VR port: no picture is rendered into the
 *  headset yet (empty frames are submitted, so the headset shows black).
 *
 *  Started with the --vr command line option. If the runtime is missing or
 *  no headset is connected, creation fails with a log message and the game
 *  carries on normally. */
class VRManager
{
public:
    /** Creates the manager when it is not there yet. Returns false (and logs
     *  why) when OpenXR could not be started. */
    static bool create();
    static void destroy();
    static VRManager* get() { return m_vr_manager; }

    /** Call once per main loop iteration. Blocks in xrWaitFrame, so it also
     *  paces the loop to the headset's refresh rate. */
    void update(float dt);

    bool isFocused() const;

    /** Called by the renderer around STK's 2D GUI (HUD, menus, dialogs):
     *  the GUI is drawn into a texture that is shown as a flat panel in the
     *  headset. With copy_to_screen it is also copied to the window. */
    void beginGuiCapture();
    void endGuiCapture(bool copy_to_screen);

private:
    struct Impl;
    Impl* m_impl;

    static VRManager* m_vr_manager;

    VRManager();
    ~VRManager();
    bool init();
    void driveKart(const VRDriveOutput& out);
};

#endif   // ENABLE_VR
#endif
