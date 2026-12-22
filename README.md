# SuperTuxKart VR

SuperTuxKart 1.5 with a VR mode: you sit in the driver's seat, steer with two
controllers like a real wheel, and the menus and HUD float in front of you.

**Made with Claude (Anthropic's AI assistant).**

**WiVRn is required.** This only works with WiVRn (the WiVRn Flatpak,
`io.github.wivrn.wivrn`) streaming to a Meta Quest headset. Install and start
WiVRn first, or the game will not enter VR.

## ⚠️ Warning: nausea, vomiting, seizures

**Read this before you play.**

Your view is attached to the kart. When the kart gets spun around, the whole
view spins with it, in both eyes: a bowling ball, a cupcake, an explosion or
anything else that sends the kart tumbling or flipping can rotate your view a
full 360 degrees. This can cause **motion sickness, nausea, vomiting, dizziness
and may trigger seizures**, especially in people who are sensitive to flashing
or rotating images.

There are **no comfort options yet** (no vignette, no fixed horizon, no
snap-turning). If you feel unwell, take the headset off right away. If you or
anyone in your family has a history of seizures or motion sickness, don't play
this.

---

## How it works

### What you need
- A Linux PC with a GPU that runs SuperTuxKart (developed on an AMD RX 9060 XT
  with Mesa, KDE Plasma 6 / Wayland, CachyOS).
- A Meta Quest headset streaming through **WiVRn** (PCVR). Developed and tested
  only on a **Quest 3S** with the **WiVRn Flatpak** (`io.github.wivrn.wivrn`).
- **WiVRn is required**, there is no other way to run this. The release is a
  Flatpak, which can only reach the **Flatpak** build of WiVRn.

### Install and run (Flatpak)
```
flatpak install --user SuperTuxKartVR.flatpak
flatpak run org.k1.SuperTuxKartVR
```
1. Start the WiVRn server first.
2. Run the game with the command above (the game window opens on your desktop).
3. Connect the headset from WiVRn. The menu appears in the headset.

If VR does not start, the game falls back to the normal desktop window. In the
terminal, lines beginning with `VR:` show what is going on.

### What the game does
- **OpenXR.** The game opens an OpenXR session (`--vr`, which the Flatpak
  launcher adds for you) with WiVRn as the runtime.
- **Your view.** The camera is a first-person view from the driver's seat. Both
  eyes are rendered separately with the headset's own field of view, and you can
  move your head freely inside the seat. Where you sit when the race starts is
  your "seat"; click a thumbstick to re-centre.
- **Steering.** Hold both controllers like a steering wheel. The wheel angle
  comes from the height difference between your hands, and it locks at 80
  degrees each way. A wheel is drawn at your hands.
- **HUD and menus.** STK's 2D interface is captured and shown on a flat panel
  in the headset. In a race it is a small panel in front of you. In menus it is
  a big panel placed where your head was when the menu opened. The right
  controller is a laser pointer.

### Controls
| Control | Action |
|---|---|
| Both hands on the "wheel" | Steer |
| Right trigger | Gas |
| Left trigger | Brake / reverse |
| Right grip | Fire / throw weapon (goes forward) |
| Left grip | Nitro |
| A (right) | Drift |
| B (right) | Look back |
| Y (left) | Rescue |
| Click either thumbstick | Re-centre the wheel and seat (in menus: re-place the menu panel) |
| Left menu button | Pause |

**In menus:** point with the right controller, right trigger clicks, B goes
back, left menu button is escape.

### Settings (environment variables)
Set them with `flatpak run --env=NAME=value org.k1.SuperTuxKartVR`.

| Variable | Default | What it does |
|---|---|---|
| `STK_VR_SCALE` | `0.75` | Eye resolution scale. Lower is faster. |
| `STK_VR_MENU_SIZE` | `2.2` | Menu panel width in metres. |
| `STK_VR_HUD_SIZE` | `1.0` | Race HUD panel width in metres. |
| `STK_VR_HUD_DIST` | `1.3` | Race HUD distance in metres. |
| `STK_VR_WHEEL_TILT` | `26` | Tilt of the drawn wheel, in degrees. |
| `STK_VR_POINTER_PITCH` | `0` | Pointer angle correction, in degrees. |

### Known issues
- The menu can look cropped at first and fixes itself after you click an item.
- The game can crash when you quit.
- Only tested on one setup (Quest 3S, WiVRn Flatpak, AMD GPU, Linux). Anything
  else may or may not work.
- Frame rate in races is around 55 to 60 on the developer's PC; the image is
  read back from the GPU through the CPU, which is not the fastest path.

### Build it yourself
The VR code lives in `src/vr/`, plus small hooks in the camera, renderer and
main loop. It builds with CMake:
```
mkdir cmake_build && cd cmake_build
cmake .. -DUSE_VR=ON
make -j$(nproc)
SUPERTUXKART_DATADIR=/path/to/SuperTuxKart-1.5-linux-x86_64 ./bin/supertuxkart --vr
```
You need the usual SuperTuxKart build dependencies plus the OpenXR loader and
Vulkan. The game data comes from the official SuperTuxKart 1.5 release folder.

To build the Flatpak yourself, use the manifest in `flatpak/`:
```
cd flatpak && sh fetch-data-sha.sh
flatpak-builder --force-clean --user --install-deps-from=flathub --repo=repo build-dir org.k1.SuperTuxKartVR.yml
```

### Credits and license
SuperTuxKart is made by the SuperTuxKart team (GPL-3.0-or-later). This fork adds
the VR mode and is released under the same license. Game data comes from the
official SuperTuxKart 1.5 release.

---

## Windows

**Not supported.** A Flatpak only runs on Linux, and this VR mode is written for
Linux with WiVRn. If you are on Windows, install Linux, or build it on your own
machine and port it yourself. There is no Windows build and none is planned.
