# Controls and UI

## Default controls

| Xbox | does | on the Wii |
|---|---|---|
| Left stick | move; also tilt for the ray-surfing and ball-rolling stages | Nunchuk stick, Remote tilt |
| Right stick | move the star pointer | Remote pointer |
| Right stick click | center the pointer | |
| A | jump, confirm, grab a pull star | A |
| X | spin | shake |
| Right trigger | shoot star bits | B |
| Left trigger | crouch, ground pound | Z |
| White or Left stick click | center the camera | C |
| D-pad | turn the camera, first person | D-pad |
| Start | pause | + |
| Back | port options | - |
| B | cancel in menus, spin in play | |
| L + R + Back + Black | quit to the dashboard | HOME |

Controller 2 works as the co-star pointer: right stick to aim, A and right trigger to act.

**Option: right stick is the camera.** Hold left trigger halfway to move the pointer instead (a full pull still crouches), and nearby star
bits are collected automatically.

## Making the pointer feel right

This decides whether the port is fun, so I04 gets real tuning time with the owner.

- Speed grows with stick push, with a short ramp up. Default crosses the screen in about 0.8 s.
- Light magnetism near things the game already marks as pointer targets, stronger for pull stars. Never moves a resting
  pointer.
- Star bits within a small radius of the pointer are collected, about the forgiveness a shaky hand gets on a Wii.
- The pointer hides after 3 seconds without use, except where the game needs it.
- Menus: D-pad or left stick jumps between buttons, so no menu needs the pointer.

Hook at `WPad`, `WPadPointer`, `WPadHVSwing` and `KPADStatus`: feed them plausible Remote data and leave game code alone. Tilt stages use
`SphereAccelSensorController` and the surfing code; give them a synthetic gravity vector from the stick. `SphereAccelSensorController` is
built on top of a class named `SpherePadController`, so check first whether the stick version already does the job.

Rumble maps to both motors with a strength setting. On-screen prompts that show a Wii Remote get Xbox button
art that we draw ourselves.

## Port options

Reached from the title screen (**Back**), and as an extra row in the pause menu. It uses the game's own window frames, font
and sounds from the player's pack, driven through the game's layout code, so it looks like it belongs. Nothing from
the game is stored in this repo. If the layouts can't load, a plain built-in version appears.

Hold the game while it is open and run a small loop of its own; Prime-X's first version drew over the running game and felt slow.

| page | rows |
|---|---|
| Video | Output 480i / 480p*, Widescreen, Frame rate: 30 / 60 when possible, Bloom: full / simple / off, Flicker filter, FPS counter |
| Controls | Right stick: pointer / camera, Pointer speed, Pointer magnet, Invert camera X / Y, Rumble, Dead zones, Tilt strength |
| Sound | Music, effects, Remote sounds |
| System | Check game files, Log file, Defaults, Quit to dashboard |

`*` applies after a restart. If the dashboard doesn't allow a mode, show what will really be used. Settings live in
`E:\UDATA\<title id>\settings.ini`, with a comment on every line. A bad line is fixed and reported, and the old file is kept.

## Loading screen

**First version (U01, day one).** Black screen, "GALAXY-BOX" in a free bitmap font, the current step, a bar, version, CPU speed and memory
found. Drawn by the CPU, no assets. This is the first thing that ever runs.

**Final version (U05).** Original art, all generated in code:

- Deep black, with a starfield that slowly drifts toward the viewer.
- A dark cube turns at the center, green light leaking along its edges.
- The cube cracks open as loading starts, and thousands of points pour out into a spiral galaxy that turns around it.
- **The galaxy is the progress bar.** Its arms fill in from the core outward, green to white-gold.
- While checking files, each checked chunk is one star lighting up. A bad chunk burns red and stays lit.
- At 100% the camera dives through the core, the stars stretch into lines, and it fades to the game.
- Errors use the same scene, stopped and dimmed, with the message in large plain text.

Point sprites through one vertex program: under 1 ms of CPU and 512 KB, all of it freed before the game starts. Minimum time on screen 2
seconds, any button skips the wait. No characters, logos, music or fonts from Nintendo or Microsoft.
