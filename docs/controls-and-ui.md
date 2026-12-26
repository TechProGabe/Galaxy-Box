# Controls and UI

## Default controls

| Xbox | does | on the Wii |
|---|---|---|
| Left stick | move; in menus, move the pointer; also tilt for the ray-surfing and ball-rolling stages | Nunchuk stick, Remote tilt |
| Right stick | move the star pointer | Remote pointer |
| Right stick click | center the pointer | |
| A | jump, confirm, grab a pull star | A |
| X | spin | shake the Remote |
| Y | spin with the other hand | shake the Nunchuk |
| Right trigger | shoot star bits | B |
| Left trigger | crouch, ground pound | Z |
| White or Left stick click | center the camera | C |
| D-pad | turn the camera, first person | D-pad |
| Start | pause | + |
| Start, held for a second | skip a movie and some cutscenes ([below](#skipping-u10)) | |
| Back | port options | - |
| B | cancel in menus, spin in play | B, shake |
| L + R + Back + Black | quit to the dashboard | HOME |

Controller 2 works as the co-star pointer: right stick to aim, A and right trigger to act.

**Option: right stick is the camera.** Hold left trigger halfway to move the pointer instead (a full pull still crouches), and nearby star
bits are collected automatically.

## The pads

Card I01: `include/gxb/pad.h`, `src/hw/pad.cpp`, and the rules in `include/gxb/pad_core.h`. One poll per game step reads all four ports;
everyone sees that snapshot. Only gamepads are asked for, so memory units and headsets don't count.

| | |
|---|---|
| Plugging in, pulling out | noticed at the next step, at any time. A pad that is there at power-on is just an early plug |
| Reads without an answer | six in a row (100 ms) count as unplugged; until then the last snapshot stays |
| Pressure buttons | down from 48 of 255, up below 32. Triggers 64 and 40 |
| Dead zone | 24% (7,849 of 32,767), round. The speed starts at zero at its edge |
| A stick's full push | learned from the pad: 95% of the furthest it went in each of the four directions, at first 22,000. So the first push after plugging in runs a little early, and a worn stick still reaches full speed. Forgotten when unplugged |
| Rumble | both motors alike, times the strength setting. Sent only when it changes and the last send is done, sent again if it failed. By the interrupt pipe first; after 100 ms without an answer or ten failures by the control pipe, and after ten more once a second |
| Rumble stops | when the game says so (its pause does), when unplugged, when quitting, and after a crash or hang, by the watchdog |
| L + R + Back + Black | on one pad, for a third of a second |

Reading and rumble never wait. RXDK's `XInputOpen` and `XInputClose` do wait for the pad, so the step in which a pad comes or goes may be late. The same goes for the one change to the control pipe.

`GXB_PAD_TEST=1 python3 tools/build.py` makes a build whose first screen shows what became of the last send while **X** is held (`INT` or `CTL`: which pipe,
then its number, the result, the error and the time). **Y** changes the pipe. `boot.log` then has every send, and what the pad says about itself.

## The Remote the game sees

Card I02: `src/sdk/wpad/`. The game's own `WPad` classes are unchanged. They get what a Remote with a Nunchuk would send, through `KPADRead`.

| | |
|---|---|
| Timing | 200 samples a second. The game reads channel 0 once per step, and each step gets 3, 3 or 4, whatever the clock says. **S08:** this holds while `GameSystem::update` runs once per sixtieth, also when two steps share a picture |
| Who plays | Player 1 has the pad in the lowest port at first. When it is pulled, the game hears "disconnected", all buttons are let go, and its own message and pause follow after two seconds. A pad that is plugged in then takes over at once; one that was already in another port, after any button. That press does nothing else |
| B | Cancels, or spins while the star pointer's mode says Mario can be moved. The cannon counts as a menu: B gets out |
| Start, Back | A tap counts as held for 14 steps, because the game pauses in the 12th. X and B don't spin for that long, since it doesn't pause while the Remote shakes. As on the Wii, there is no pause while A or the Remote's B is held in the 12th step |
| Spin | A made-up shake that the game's swing test sees in the same step (Remote) or by the next (Nunchuk), once per press, for five to seven steps. The game can tell shakes apart from about 14 steps on; a faster press waits its turn |
| Pointer | Always on screen, always level, 1 m away. Plain version: 0.8 s across, short ramp. In menus (`gxbRemoteInMenu`: title, file select, star select, pause, yes or no, picture book, galaxy map, domes) both sticks move it. The game gets no left stick there, and one that was steering Mario has to be let go first |
| Remote's speaker | There while the pad is. Its sounds come out of the TV ([audio.md](audio.md#the-remotes-speaker-a05)). At 0% in the settings it says it's off |
| Battery, sleep, sensor bar | Never a problem |

For other cards, all in `remote.h`: `remote_hooks.tilt` (I03), `remote_hooks.pointer` and `remote_players(2)` (I04), `remote_hooks.in_play`, `remote_hooks.in_menu`.
A script (H03) defines `gxb_pad_poll` and `gxb_pad_get` in the host build.

**What reads what.** Files are in Petari's `src/Game/`. "Yes" means that the input reaches the game's own test functions, which
`tests/input/` checks. Nobody has played it yet.

| Action | Read in | Xbox | Now |
|---|---|---|---|
| Walk, swim, climb, steer | `MarioActorPad`, through `getPlayerStickX/Y` | left stick | yes |
| Jump, swim stroke, confirm, talk | `MarioActorPad` 182, 210; `TalkState`; `testSystemPadTriggerDecide` in menus | A | yes |
| Spin | `MarioActorPad` 291 (in water the first step of a swing) | X, B | yes |
| Spin with the other hand (a different spin jump) | `MarioActorPad` 314 | Y | yes |
| Crouch, ground pound, long jump, backflip | `MarioActorPad` 196, 224 | left trigger | yes |
| Shake free, or leave a ride | `BombTeresa`, `Sandstorm`, `WaterPressureBullet`, `GCapture`, `SlingShooter`, `SurfRay` | X, B, Y | yes |
| Shake on vines, plants, fluff, launch stars | `Creeper`, `Plant`, `Fluff`, `SpinDriver`, `SuperSpinDriver` | X, B, Y | yes |
| Shake, Remote only | `JumpBranch`, `WaterPlant`, `WaterRoad` | X, B | yes |
| Shoot star bits | `StarPieceDirector` 472 to 503 | right trigger | yes |
| Collect star bits, point at things | `StarPiece` 1078, `StarPointerUtil` | right stick | yes, plain (I04) |
| Pull stars | `GCapture` 268 to 334: A holds, Z or a shake lets go | right stick, A, left trigger | yes, plain (I04) |
| Sling pods, cocoons, webs: grab, pull, let go | `SlingShooter` 500, `SpaceCocoon` 486, `StringSpider` 652, `SpiderCoin` | hold A, right stick | yes, plain (I04) |
| Blow the bubble | `BigBubble` 940; leave with Z, 596 | hold A, right stick; left trigger | yes, plain (I04) |
| Point and hold B: tiles, rings, butterflies, feeding | `RevolvingWay`, `SnowFloorTile`, `SpinDriverOperateRing`, `Butterfly`, `TicoFat` | right trigger, right stick | yes, plain (I04) |
| Turn the camera; look around, and back | `CameraLocalUtil` 297, 309; `CameraDirector` 665, 726; `MarioFpView` 156 | D-pad | yes |
| Camera behind Mario | `CameraLocalUtil` 277, 285 | White, left stick click | yes |
| Camera while paused | `CameraManPause` | left stick, White, left trigger | yes |
| Cannon: aim, fire, get out | `MarioLauncher` 244, 251 | right stick, A, B | yes, plain (I04) |
| Ride a ray | `SurfRay` 837 (tilt), 617, 789 (A), 1010 (shake) | left stick, A, X | A and X. **Tilt: I03** |
| Roll a ball | `SphereAccelSensorController` 53, 61, 68 | left stick, A | A. **Tilt: I03** |
| The tutorials for both | `SurfRayTutorial` 49, `TamakoroTutorial` 108 | left stick | **I03** |
| Pause and back | `PauseButtonCheckerInGame`, `PauseMenu` 285 | Start | yes |
| Title: A and B together | `TitleSequenceProduct` 131 | A with B or right trigger | yes |
| Menus: choose, back | `ButtonPaneController`, `FileSelector`, `ScenarioSelectLayout`, `GalaxyMapController`, `AstroDomeGalaxySelector` | left or right stick and A; B | yes. Without the pointer: I04 |
| Turn pages, scroll the star list, co-star help | `PictureBookLayout` 700, `PowerStarList` 786, `Manual2P` 108 | D-pad, or the arrows with the pointer | yes |
| Co-star: hold enemies, help jump and spin, shoot | `isStarPointerPointing2P...`, `MarioActorPad` 91 to 147, 368 | second pad | works in tests, **off until I04** |
| Zoom by moving the Remote closer | `CameraDPD` 106 to 127, with Z held | | no: the distance never changes. I04 if a stage turns out to use it |
| HOME, 1, 2 | nothing the port keeps | L + R + Back + Black quits | |

## Making the pointer feel right

This decides whether the port is fun, so I04 gets real tuning time with the owner.

- Speed grows with stick push, with a short ramp up. Default crosses the screen in about 0.8 s.
- Light magnetism near things the game already marks as pointer targets, stronger for pull stars. Never moves a resting
  pointer.
- Star bits within a small radius of the pointer are collected, about the forgiveness a shaky hand gets on a Wii.
- The pointer hides after 3 seconds without use, except where the game needs it.
- Menus: the D-pad jumps between buttons, so no menu needs the pointer. The left stick moves the pointer like the right one.

The hook is `gxb::remote_hooks.pointer` (see "The Remote the game sees"). Tilt stages use
`SphereAccelSensorController` and the surfing code; give them a synthetic gravity vector from the stick. `SphereAccelSensorController` is
built on top of a class named `SpherePadController`, so check first whether the stick version already does the job.

Rumble maps to both motors with a strength setting. On-screen prompts that show a Wii Remote get Xbox button
art that we draw ourselves (card U07, low priority).

## Port options

Reached with **Back** from anywhere, and with an extra row in the pause menu. It has the game's own window, letters and sounds from the
player's pack, drawn by the game's own code ([the game's look](#the-games-look-u04)). Nothing of the game is stored in this repo. Where the
game can't draw it, a plain built-in version appears ([below](#the-plain-version-u03)).

The game is held while it is open, and a small loop of our own runs; Prime-X's first version drew over the running game and felt slow.

| page | rows |
|---|---|
| Video | Output 480i / 480p*, Widescreen, Frame rate: 30 / 60 when possible, Bloom: full / simple / off, Flicker filter, FPS counter |
| Controls | Right stick: pointer / camera, Pointer speed, Pointer magnet, Invert camera X / Y, Rumble, Dead zones, Tilt strength |
| Sound | Music, effects, Remote sounds |
| System | Check game files, Log file, Defaults, Quit to dashboard |

`*` applies after a restart. If the dashboard doesn't allow a mode, show what will really be used.

### The game's look (U04)

Code: `src/port/options/skin.cpp`, `include/gxb/skin.h`. Tests: the steps `options`, `options-simple` and `options-pause` of
`tests/console/run.py`, with the made-up pack. It hasn't been on a console yet.

- **The window is borrowed.** The question window about saving is loaded with the system files, never leaves, and lies idle. The options are
  drawn with it: its frame made larger, its button stretched to mark the row, its one text pane for all words, one after the other. All that is
  put back after each drawing. While a save is going on, or before the system files are loaded, the plain version opens.
- **No heap is touched.** Open, it takes less than 100 bytes of static memory. The pause menu's row takes 84 bytes of the scene's heap for as long as the
  scene lives. Both are in the log (`[options]`).
- **The picture behind it is drawn anew** each time by the game, with no step in between (`gxb_frame_hold()`, `include/gxb/frame.h`), so it costs
  what the scene costs. The game's own windows and speech balloons aren't in it: one that was fading would stand still beside ours. The game's sound goes on. Trails and blurs that mix in the picture before them fade out behind the window.
- **Four pages**, Video, Controls, Sound and System. L and R turn them; up and down also go on to the next one. Opening, moving and changing
  have the game's sounds.
- **The pause menu's row** "Options" is at 65% below the game's two buttons, which keep their places. The pointer chooses it like the others. It
  is a button of the pause menu's own question window ("leave?"), so it isn't there while that question is asked. B goes back to the pause menu.
- Panes are found by the names that the game's code uses, and below them by their kind. If something isn't there, the log says so, and the plain
  version opens.

### The plain version (U03)

Code: `src/port/options/`, `include/gxb/options.h`. Tests: `python3 tests/options/run.py`. What the table says about buttons and rows is true of
both looks.

| | |
|---|---|
| Opens | when **Back** is let go, unless L, R or Black were held with it (that is on the way to quitting), or White (a picture of the screen, [testing.md](testing.md)) |
| Closes | B, Back or Start. Settings are written then, if one changed |
| Move | d-pad or left stick; held, it repeats after 350 ms, then every 100 ms |
| Pages | L and R |
| Change | left and right stop at the ends; A goes round. A value takes effect as it changes |
| Defaults, Quit | A twice |
| Held while it opens | counts for nothing until it was let go: buttons, d-pad and stick |
| Buttons | the screen waits until all are let go before the game goes on |
| Drawing | `gxb::options_draw()` into a 640x480 buffer, with the loading screen's font |

Only rows whose feature is there are shown (`ready` in the table in `settings.cpp`; a card that adds a feature sets it):

| row | values | default | takes effect |
|---|---|---|---|
| Video output | 480p, 480i. 480p only if the cable and the dashboard allow it, else it is 480i | 480p | after a restart |
| Widescreen | auto (the dashboard's), on, off | auto | after a restart |
| Picture width, Picture height | 85% to 100%, auto (as on a Wii, [renderer.md](renderer.md)) | auto | at once |
| Move right, left; Move down, up | -48 to 48 in twos, as far as there is room | 0 | at once |
| Pointer speed | 50% to 200% in tens; 100% crosses the screen in 0.8 s | 100% | at once |
| Rumble | 0% to 100% in tens | 100% | at once |
| Dead zone | 0% to 50% in twos | 24% | at once |
| Music | 0% to 100% in tens; 50% is 12 dB less ([audio.md](audio.md)) | 100% | with the next picture |
| Effects | the same, for everything that isn't music | 100% | with the next picture |
| Check game files | only where the game is started | | at the next start |
| Defaults | all settings | | at once |
| Quit to dashboard | | | at once |

While one of the four picture rows is chosen, a green frame shows the true edge of what the game draws: change them until the TV shows
all of it. The game's picture itself moves at once in the game's look, and when the screen is closed in the plain one.

It opens over the loading screen and over the running game. There it holds the game between two pictures, so no step runs, and
never opens during a save. The game doesn't see Back any more; Start pauses.

### The settings file (U02)

`E:\UDATA\<title id>\settings.ini`, one `name = value` a line with a comment on every line. It has every setting of the table
above, also those whose feature isn't there yet. `src/port/settings.cpp`, `include/gxb/settings.h`.

- A value that can't be read, or is out of range, becomes the default. The log names it, and the file as it was is kept as
  `settings.bad.ini`. Lines the port doesn't know, and comments, stay.
- No file: it is written with the defaults. A file that can't be read or isn't text: the spare copy is used, else the defaults.
  The boot goes on in every case. A file over 6 KB counts as not text.
- A spare copy with a header and checksum is in `E:\TDATA\<title id>\settings.bak`. A save writes it first, marked as not yet
  in `settings.ini`, then `settings.ini`, then takes the mark away. Both files are written into, not replaced. After a power
  cut the next start has all old or all new values. The exception is a cut that leaves a folder itself unreadable.
- Nothing is written from a game thread, or while a game save is written.

## Skipping (U10)

**Start, held for a second**, ends a movie or a cutscene, also at the first time. The game reads Start only for its pause menu, and doesn't pause
in any of these scenes. A press of any button shows "Hold START to skip" for two seconds at the bottom right, with a bar that fills, and only
where skipping works. Who touches nothing sees nothing.

Code: `src/port/skip.cpp`, `include/gxb/skip.h`. A scene asks `gxb_skip()` in every step in which it could end. While it asks, and until Start is
let go afterwards, the game doesn't see Start: held on, it would open the pause menu. After a skip the next scene needs a new press.
Tests: `tests/input/run.py` (the button), `tests/console/movie.py` (movies), the step `skip` of `tests/console/run.py` (camera and flight).
Compared once by hand on the made-up console: the save written after a stage whose camera and flight were skipped is the save after watching them, but for
the time of saving.

A movie that is stopped while a read of it is under way keeps its buffer (in the movies' own heap, which nothing else uses) until the next movie opens or the
scene ends: the disk still writes there. Everything else is given back at once.

### Step 1, built: what ends without harm

| scene | how it ends |
|---|---|
| Movies, all seven of `MoviePlayingSequence` | `isSkipped()` there: the player stops, a subtitle goes, the wipe closes at once, then the nerve `EndWait`, which is where the game does all that follows a movie (next stage, wipe, music, sounds, pointer, Mario). Their flags are set when they begin. From the moment the file is opened; not in the short black before it, which waits for the music to fade |
| The camera that shows a galaxy first (`GameSceneScenarioOpeningCameraState`) | as with the game's own A |
| The flight into a galaxy (`ScenarioStarter`) | as with the game's own A. Mario then stands where he begins; watched, he comes out of the flight with a small jump |

The game has skips of its own, and they stay: A for the last two when the stage was visited before, A for the movie FinalBattle when its stage was.
There is no general "seen before".

### Steps 2 and 3, not built

They wait until step 1 has been tried on a console. The rest are demos of `DemoDirector`: those with a table of parts (`DemoExecutor`, `DemoTimeKeeper`),
and those that an actor starts and ends.

**Jumping to their end is wrong**: flags, switches, places, music and vanishing actors hang on the last step of a named part, on nerves and on the ends of
animations. Everything in them counts steps, nothing reads a clock. So the plan is to run them fast, undrawn, over a black screen, until they end by themselves.

| demos | set at or near the end |
|---|---|
| The prologue (`PrologueDirector`): picture book, letter, arrival | Mario's place and state |
| Coming back with a star, normal, dome and grand stars (`StorySequenceExecutor`, `StarReturnDemoStarter`) | flags and what comes next, by the sequence and after the demo; a result window in the middle; often a save |
| Rosetta and the butler explain; the lectures about domes, travel and star pieces | "explained" flags, some in a part's last step; the star counter |
| Meeting the Lumas, the red star, the blue Luma (`RunawayTico`, `RosettaDemoHeavensDoor`, `Tico`) | flags, the camera, music, switches, actors that go |
| Galaxies that open (`TicoGalaxy`, `SurprisedGalaxy`, `MiniatureGalaxy`, Rosetta) | "open" flags |
| Bosses | places, the start of the fight, music, the star |
| People and things: rabbits, penguins, the hungry Luma, the elevator, things that appear | places, switches |

Where running fast isn't enough:

- **Talks, the book, letters, Rosetta's monologue, result windows** wait for A: the skip has to press it. Never at a choice.
- **Sound:** effects and voices have to be quiet, and the music after it must be the right one.
- **Files, changes of the stage, saves** need their real time.
- A demo that hasn't ended after a set number of steps goes on at its normal speed.

**Never skipped:** races, the cleaning, Toads that aim, saves, first-time notices, Mario's transformations, growing plants and ordinary talks are play, or
short. They run without the black bars of `CinemaFrame` (`DemoDirector::_38`), which is the test for them. The exceptions: the prologue's picture book has no
bars and is skippable, Rosetta's is a book that the player opened to read. **Left out for now:** getting a star, which is short and has the save behind it, and
the staff roll, which goes with its music.

## Wii parts the game no longer has

Card D09. All of it is cut by patches in `port/patches/` (`GXB_PORT`), and none of its files are loaded.

| gone | what the game does instead |
|---|---|
| Miis | The file icons are Mario, Yoshi, Toad, Peach, and Luigi once he is unlocked. A file whose icon is a Mii shows Mario. Its Mii stays in the save, also when the file is copied, until the player picks another icon |
| Message board mail | The star list has no camera button. Letters read in the game are untouched. In Peach's Castle, Toad talks as if the final letter had been sent, and the picture is not shown anywhere |
| HOME menu | Never active. HOME does nothing |
| Save banner | A save ends when the game data is written. `GameData.bin` has the game's own layout |
| Wrist strap screen | The logo scene is black until the system files are loaded |
| Battery, "Nunchuk needed" | Not checked |

**Quitting.** Game code asks with `GameSystemFunction::requestGoWiiMenu(true)`; it finishes a running save, stops the sound and ends in
`gxb_leave_game()` in `src/port/wii_stubs/leave_game.cpp`, which goes to the dashboard. "Reset", the power button and the Wii Menu ended
there too. To go somewhere else, change that one function.

**"Controller disconnected".** The game's own message and pause are kept, after two seconds without a controller. The way in is the
callback the game gives to `WPADSetConnectCallback` (`WPad::connectCallback`): call it with `WPAD_ERR_NONE` or `WPAD_ERR_NO_CONTROLLER`.
Until something does, the game believes that no controller is there and shows the message. The text is the disc's and speaks of a Remote.

**System settings.** `src/port/wii_stubs/system_settings.cpp` answers the game with the dashboard's language (English, French, Spanish),
sound mode, and with the widescreen and 480p that `src/hw/video.cpp` really set, from the dashboard and the port's own settings.

## Loading screen

**First version (U01, day one).** Black screen, "GALAXY-BOX" in a free bitmap font, the current step, a bar, version, CPU speed and memory
found. Drawn by the CPU, no assets. This is the first thing that ever runs.

**Final version (U05).** `src/port/splash/` makes the picture, `src/hw/splash.cpp` brings it to the screen. Original art, all generated in code:

- Deep black, with a starfield that slowly drifts toward the viewer. A dark cube turns at the center, green light leaking along its edges.
- "TechProGabe Presents..." stands alone under the closed cube, in the small gray letters, and fades. Then come the name GALAXY-BOX and the step
  (STARTING, or how long the check still takes). The name is `look.title` in `open()`: null takes it out.
- The cube cracks open, and thousands of points pour out into a spiral galaxy that turns around it. **The galaxy is the progress bar.** Its
  arms fill in from the core outward, green to white-gold.
- While checking files, each checked chunk is a part of the arms lighting up. A bad chunk burns red where the progress was, and stays lit.
- At the end the camera dives through the core and the stars stretch into lines, without any text. The last picture is dim and stays until
  the game's first one.
- Errors use the same scene, stopped and dark, with the message in large plain text and no wait before it.

| | At most | When loading is over sooner |
|---|---|---|
| Cube closed, first line | 3.0 s | until then, but 1.0 s |
| Cube opens | 2.0 s | 0.8 s |
| Galaxy | as long as the check takes | full when the screen has been up for 2.0 s |
| Dive | 1.5 s | the same |

So a normal start shows it for 3.6 s, while the pack opens. The first version took 4.0 s for its steps, and opened the pack after that. Any
button skips to the dive. The full check runs only where `src/port/boot_check.cpp` says so: once for each set of files until it has passed,
or when asked for.

It is points, lines and a few faces through one vertex program of 29 instructions. Its numbers are made by `tests/splash/test_splash.py
--program` from the program in `tests/splash/test_scene.cpp`, so the console doesn't need the memory to make them. It takes no memory of its
own: 440 KB of vertices are in the block that is the driver's vertex ring afterwards (`frame.ring`), and the words of a picture in the last
5 KB of the game's MEM2. It never waits while something loads: a picture is only drawn when the one before is on the screen. `boot.log`
says how many pictures there were and what the CPU needed for one ("loading screen:"). The limit is 1 ms.

**Music.** While the files are checked, `src/hw/loading_music.cpp` plays `LOADING.GXM` from beside `default.xbe`: it fades in, begins anew when
it is over, and fades out in 0.7 s when the check ends or is skipped, before the dive. Any other start is silent, since it is over too soon.
Without the file the check is silent too, which is no error. To use a song of your own: `python3 tools/loading_music.py SONG.wav LOADING.GXM`,
and copy it there. The settings' music volume counts, and at 0 the file isn't even opened. At 100 it plays 10 dB below full scale.

It is Xbox ADPCM at the song's own rate; 48,000 Hz is what the chip plays unchanged. The disk writes it straight into a ring of 504 KB in the
game's sample memory, which is empty until the game starts, in rows of 252 KB: one every 4.8 s, so that the check loses little time. The two
voices are off and the ring is cleared before the game's sound begins.

Tests, the sound test, the cache test and the live screen keep the first version. So does a start without memory for the game. No characters,
logos, music or fonts from Nintendo or Microsoft.
