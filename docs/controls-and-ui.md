# Controls and UI

## Default controls

| Xbox | does | on the Wii |
|---|---|---|
| Left stick | move; in menus, move the pointer; aim the cannon, from a pull star, a pod and in the bubble; pull with A held; tilt for the ray-surfing and ball-rolling stages | Nunchuk stick, Remote tilt, Remote pointer |
| Right stick | move the star pointer | Remote pointer |
| Right stick click | center the pointer; as the camera, center the camera or leave first person | |
| A | jump, confirm, grab a pull star | A |
| X | spin, [once Mario can](#no-spin-at-the-start) | shake the Remote |
| Y | spin with the other hand | shake the Nunchuk |
| Right trigger | shoot star bits; the same as A with the pointer on a pull star or a pod, and in the bubble | B, or A |
| Left trigger | crouch, ground pound | Z |
| White or Left stick click | center the camera | C |
| D-pad | turn the camera, first person; jump between buttons in menus | D-pad |
| Start | pause | + |
| Start, held for a second | skip a movie or a long cutscene ([below](#skipping-u10)) | |
| Back | port options | - |
| B | cancel in menus, spin in play | B, shake |
| L + R + Back + Black | quit to the dashboard | HOME |

Controller 2 works as the co-star pointer: right stick to aim, A and right trigger to act.

**Option: the right stick is the camera (D-30).** A light pull on the right trigger moves the pointer instead, and so does everything that can't do without
it. Star bits near Mario are collected by themselves in either way, unless "Auto-grab bits" is off. [Below](#the-right-stick-as-the-camera-i05).

### No spin at the start

X, Y and B do nothing for Mario in a new game, and that is the game's own rule (issue 2). `GameSequenceProgress` calls `setPlayerSwingPermission(false)` in every
scene until the story event for the spin has passed, and `MarioActor::isRequestRush()` then ignores the shake. The event comes with the window about the spin, when
Rosalina gives him the Luma on the first planet. Skipping that scene with Start doesn't lose it: the scene runs to its end and the window gets its A.

### Pull stars with one thumb on the stick

Pointing with the right stick and holding A take the same thumb (issues 1 and 3). So there are two more ways, and A stays as it was.

| | |
|---|---|
| Right trigger | Is A when it is pressed with the pointer on a pull star or a pod, and in the bubble (`gxbRemoteGrabs`). Everywhere else it shoots. What it was when pressed it stays until it is let go. Player 1 only. Webs are grabbed with A alone: the game doesn't say when the pointer is on one |
| Left stick | Aims like the right one while Mario hangs on a pull star, waits in a pod or is in the bubble, where the game has no use for it. One that was steering him has to be let go first. He has it back as soon as he falls |

Tests: `tests/input/run.py` (`remote`, `pointer`), and the step `pull` of `tests/console/run.py` on the game's own pull star. Pods and the bubble aren't in the
made-up pack. Pull stars were played on the console on January 1, 2027; pods and the bubble not yet.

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
| Rumble | both motors alike, at most at 75% of their power (Gabe's choice), times the strength setting. Sent only when it changes and the last send is done, sent again if it failed, after ten failures once a second. The way is the library's own (`XInputOpen` without parameters), as in other RXDK programs. Seen on the console with a Microsoft pad (045e:0289); a Mad Catz (0738:4526) answers "ok" and lies still in every way that was tried |
| Rumble stops | when the game says so (its pause does), when unplugged, when quitting, and after a crash or hang, by the watchdog |
| L + R + Back + Black | on one pad, for a third of a second |

Reading and rumble never wait. RXDK's `XInputOpen` and `XInputClose` do wait for the pad, so the step in which a pad comes or goes may be late.

## The Remote the game sees

Card I02: `src/sdk/wpad/`. The game's own `WPad` classes are unchanged. They get what a Remote with a Nunchuk would send, through `KPADRead`.

| | |
|---|---|
| Timing | 200 samples a second. The game reads channel 0 once per step, and each step gets 3, 3 or 4, whatever the clock says. **S08:** this holds while `GameSystem::update` runs once per sixtieth, also when two steps share a picture |
| Who plays | Player 1 has the pad in the lowest port at first. When it is pulled, the game hears "disconnected", all buttons are let go, and its own message and pause follow after two seconds. A pad that is plugged in then takes over at once; one that was already in another port, after any button. That press does nothing else |
| B | Cancels, or spins while the star pointer's mode says Mario can be moved. The cannon counts as a menu: B gets out |
| Start, Back | A tap counts as held for 14 steps, because the game pauses in the 12th. X and B don't spin for that long, since it doesn't pause while the Remote shakes. As on the Wii, there is no pause while A or the Remote's B is held in the 12th step |
| Spin | A made-up shake that the game's swing test sees in the same step (Remote) or by the next (Nunchuk), once per press, for five to seven steps. The game can tell shakes apart from about 14 steps on; a faster press waits its turn |
| Pointer | Always on screen, always level, 1 m away. How it moves: [below](#making-the-pointer-feel-right). In menus (`gxbRemoteInMenu`: title, file select, star select, pause, yes or no, picture book, galaxy map, domes) both sticks move it. The game gets no left stick there, and one that was steering Mario has to be let go first |
| Remote's speaker | There while the pad is. Its sounds come out of the TV ([audio.md](audio.md#the-remotes-speaker-a05)). At 0% in the settings it says it's off |
| Battery, sleep, sensor bar | Never a problem |

For other cards, all in `remote.h`: `remote_hooks.tilt` (I03 uses it), `remote_hooks.pointer` and `remote_players(2)` (I04 uses both), `remote_hooks.in_play`, `remote_hooks.in_menu`.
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
| Collect star bits, point at things | `StarPiece` 1078, `StarPointerUtil` | right stick | yes |
| Pull stars | `GCapture` 268 to 334: A holds, Z or a shake lets go | right or left stick, A or right trigger; left trigger | yes |
| Sling pods, cocoons, webs: grab, pull, let go | `SlingShooter` 500, `SpaceCocoon` 486, `StringSpider` 652, `SpiderCoin` | hold A, or the right trigger for pods; either stick | yes |
| Blow the bubble | `BigBubble` 940; leave with Z, 596 | hold A or right trigger, either stick; left trigger | yes |
| Point and hold B: tiles, rings, butterflies, feeding | `RevolvingWay`, `SnowFloorTile`, `SpinDriverOperateRing`, `Butterfly`, `TicoFat` | right trigger, right stick | yes |
| Turn the camera; look around, and back | `CameraLocalUtil` 297, 309; `CameraDirector` 665, 726; `MarioFpView` 156 | D-pad; the right stick with [the option](#the-right-stick-as-the-camera-i05) | yes |
| Camera behind Mario | `CameraLocalUtil` 277, 285 | White, left stick click | yes |
| Camera while paused | `CameraManPause` | left stick, White, left trigger | yes |
| Cannon: aim, fire, get out | `MarioLauncher` 244, 251 | left or right stick, A, B | yes |
| Ride a ray | `SurfRay` 837 (tilt), 617, 789 (A), 1010 (shake) | left stick, A, X | yes, see [Tilt](#tilt) |
| Roll a ball | `SphereAccelSensorController` 53, 61, 68 | left stick, A | yes, see [Tilt](#tilt) |
| The tutorials for both | `SurfRayTutorial` 49, `TamakoroTutorial` 108 | left stick | **I03** |
| Pause and back | `PauseButtonCheckerInGame`, `PauseMenu` 285 | Start | yes |
| Title: A and B together | `TitleSequenceProduct` 131 | A with B or right trigger | yes |
| Menus: choose, back | `ButtonPaneController`, `FileSelector`, `ScenarioSelectLayout`, `GalaxyMapController`, `AstroDomeGalaxySelector` | D-pad, left or right stick, and A; B | yes, see [Menus without the pointer](#menus-without-the-pointer) |
| Turn pages, scroll the star list, co-star help | `PictureBookLayout` 700, `PowerStarList` 786, `Manual2P` 108 | D-pad, or the arrows with the pointer | yes |
| Co-star: hold enemies, help jump and spin, shoot | `isStarPointerPointing2P...`, `MarioActorPad` 91 to 147, 368 | second pad | yes |
| Zoom by moving the Remote closer | `CameraDPD` 106 to 127, with Z held | | no: the distance never changes |
| HOME, 1, 2 | nothing the port keeps | L + R + Back + Black quits | |

## Making the pointer feel right

Card I04: `src/port/pointer.cpp` decides, `src/sdk/wpad/pointer_game.cpp` asks the game, and **every number is in one table with a sentence
on each: `PointerFeel` in `include/gxb/pointer.h`**. Nobody has felt it on a console yet; the owner tunes it.

| | |
|---|---|
| Speed | 0.8 s from edge to edge with a full push, divided by the "Pointer speed" row. Half a push gives 3/8 of the speed. A push starts at 40% and is at full speed after 0.15 s |
| Magnet | Within 40 pixels of a target the way of the pointer bends toward it, and on it the pointer goes at 65%. For pull stars 90 pixels, more bend, 45%. It only bends what the stick does: a pointer at rest never moves, and leaving isn't held back. A target behind a wall doesn't pull. The "Pointer magnet" row switches it off |
| What is a target | Whatever asks in this step whether the pointer is on it and reacts to that: the game's own test. So nothing hidden or switched off is one, and there is no list to keep |
| Star bits | Collected within 45 pixels of the pointer, not 15, for 3 seconds after the stick last moved it |
| Hiding | After 3 seconds without right stick or right trigger. Never in menus, a dome, the cannon, a pod, a bubble, or while the game explains the pointer |
| Right stick click | To the middle |
| While A holds something | Pods, cocoons, webs, bubbles, a dome: both sticks move the pointer, without magnet |
| Player 2 | Is there as soon as a second pad is, and gone with it, at any moment. No jumps between buttons; the game itself lets only player 1 choose |

It counts the game's steps, not a clock, and asks the game's collision for walls, not the picture. So a script gives the same state hash at any picture
rate, and one that doesn't touch the pointer the same as before I04.

**For the owner: what to try, and which number to change** (all in `PointerFeel`)

| try | if it isn't right |
|---|---|
| Cross the screen, then stop on a star bit | too fast or slow: `cross_seconds`. Small steps overshoot: `curve` up, or `ramp_seconds` up. Feels heavy: `ramp_seconds` down |
| Aim at a pull star while falling | misses: `star_reach`, `star_pull` up. Grabs the wrong one of two: both down |
| Move past an enemy or a button without wanting it | sticks to it: `slow` toward 1, `pull` down |
| Run through a row of star bits with the pointer near them | too few: `bit_reach` up. Collects by itself: down |
| Let go for 3 seconds in a stage | vanishes too soon: `hide_seconds` |
| Go through the file select and a galaxy map with the left stick | hard to stop on a button: `slow` down, `pull` up. The rows about speed count for both sticks |
| The same with the D-pad | held too fast: `repeat_next` up. Lands on an unexpected button: say from which one and which way (`across_cost`, `crooked_cost`, `slant`) |

### The right stick as the camera (I05)

Row "Right stick" of the options, page Controls; the default is `pointer` (D-30), and then nothing here does anything, to the bit. `src/port/camera_mode.cpp` decides,
`src/sdk/wpad/pointer_game.cpp` asks the game, and **the numbers are in `CameraFeel` in `include/gxb/camera_mode.h`**. Nobody has felt it on a console.

**The game's camera isn't free.** Each place has its own, which turns by an eighth of a circle at a push of the D-pad, where the place allows it, and there is
a first person view while Mario stands still. So the stick presses the D-pad, and the game decides as before. A free camera isn't forced on places that weren't
made for one.

| Right stick | |
|---|---|
| Left, right | The view goes to that side by one step; held, on after 0.4 s and then every 0.25 s. "Invert camera X" turns it round. Where the place forbids it, the game shows and sounds its own no, once a push |
| Up | First person, when the game allows it now. Otherwise nothing, so that a careless push while running isn't answered with a buzz |
| In first person | Looks around, as the left stick does. Up looks up; "Invert camera Y" makes it look down. On the left stick, up looks down, as the game has it |
| Click | Camera behind Mario, as White. In first person: out of it, as D-pad down |

The D-pad, White and the left stick stay as they are.

**No lockout: when the star is on the screen, the stick moves it.** It is there

- where Mario can't be moved: menus, galaxy map, domes, cannon, pods, bubble, held by a pull star, and while the game explains the pointer. Asked from the
  star pointer's mode, as for hiding it
- while a pull star in reach, or a pod or cocoon within 1,000 units of Mario, is on the screen and not behind a wall: A takes hold of it with the pointer
  and nothing else does. If the stick is just turning the camera, only after it was let go, so that a turn isn't cut off
- while the **right trigger** is pulled lightly (from 24 of 255; it shoots from 128, not from 64). That reaches everything else from everywhere: aiming,
  enemies, tiles and rings, far star bits

It begins in the middle, stays for half a second after the last need and until the stick is let go, and then the stick is the camera again.

**Why not the left trigger halfway**, as this file said before: Z crouches from the first quarter of the way and lets go of a pull star, so a finger that
slips costs a jump; and who aims mostly wants to shoot next, which is the same finger here.

**Star bits** within 800 units of Mario (he is about 160 tall), not through a floor or wall, come to him by themselves, unless "Auto-grab bits" is off.

| try | if it isn't right (`CameraFeel`) |
|---|---|
| Turn once, then hold | two steps for one push: `turn_first` up. Holding is too slow: `turn_next` down, 0.17 is without a stop |
| Push up while standing | goes to first person by mistake: `look_push`, `look_seconds` up |
| Aim with a light pull, then shoot | shoots too early: `shoot_on` up. A resting finger shows the star: `aim_on` up |
| Come near a pull star while turning the camera | the camera comes back too late after it: `keep_seconds` down |
| Run past star bits | too many or few by themselves: `bits_near` |

Tests: `tests/input/run.py --only camera` (the rules, on a made-up game) and the step `camera` of `tests/console/run.py`. Not tried with real stages: which
places allow turning, and whether a pull star that is always in view keeps the camera away for too long there.

### Menus without the pointer

The D-pad jumps to the next button that way and the pointer goes with it; A presses it. Held, it goes on after 0.4 s. The pointer stays on
its button when that moves, and back leads to where one came from. In every layout each button can be reached from each other one:
`tests/input/test_pointer.cpp` checks that with 20,000 made-up ones.

| menu | how |
|---|---|
| Title | A with B or right trigger |
| File select | jumps between the six files. Then between the buttons of the file: start, copy, icon, delete, co-star help; Back or B. The brother's button too |
| Icons, "yes" and "no" everywhere (talk, save, error questions) | jumps |
| Co-star help | left and right turn the page, down goes to Back |
| Pause | up and down, also to our row "Options"; Start closes |
| Try a comet again | jumps between its two buttons |
| Star select | jumps between the stars and Back; B |
| Galaxy map | jumps between galaxies, list and Back; B |
| Star list | up and down scroll; B, or A on Back |
| Picture book | left and right turn the page, A goes on, up or down to the close button; B |
| Dome | jumps between galaxies and Back. With A held either stick turns the dome. Then start or Back; B |
| Save and error windows without a question | nothing to choose: A, or they go by themselves |

### Tilt

Card I03: the left stick turns the made-up Remote, and the game reads it as it reads a real one. `src/port/tilt.cpp`, and **every number is in
`TiltFeel` in `include/gxb/tilt.h`**. Nobody has felt it on a console yet.

| | what the game's code wants | what the stick gives |
|---|---|---|
| Ray (`SurfRay::updateRotate`) | The Remote flat, twisted to the side. Steering is the sideways part of down: 1 on its side, up to 1.5 turned over. Under 0.106 nothing happens. Turning ends at 1.12 degrees a step, which 1.11 reaches | 0.106 to 1 at 100%: 1.01 degrees a step. 0.7 at 50%, 1.35 at 150%, which turns only 11% faster than 100% but gets there sooner |
| Its lesson (`SurfRayTutorial`) | 0.65 to each side for 1.5 seconds, under 0.25 for straight on | reached at every strength |
| Ball (`SphereAccelSensorController`) | The Remote upright, 10 degrees forward is level. From 5 to 25 degrees away from that, in any direction, is no push to full push | the whole range. A full push is always full speed; the strength decides how much half a push is |
| Its lesson (`TamakoroTutorial`) | within 30 degrees of upright for a second | yes with the stick let go; not while it is pushed fully forward |

- **Who holds it how**: the game's code says before it reads whether it is the ray or the ball (`gxb_tilt()`, four small patches). After ten steps
  in which nobody asked, as in a pause or on a rail, the Remote goes back to level, so a ball doesn't start with a push.
- **At most 9 degrees a step.** The game takes a change of 1 g within 0.1 s for a shake. X still shakes at any tilt.
- `SpherePadController`, which the ball's class is built on, reads the stick itself. It isn't used: the lesson looks at the Remote, and the row
  "Tilt strength" would need the same code again.
- `python3 tests/input/run.py --only tilt` steers the game's own ray and ball along a made-up track and around corners, at 50, 100 and 150%.

**For the owner: what to try, and which number to change** (all in `TiltFeel`). First the row "Tilt strength", which works at once.

| try | if it isn't right |
|---|---|
| Surf straight on for a while | wanders: `dead` up |
| Small corrections on the ray, then a tight bend | too nervous near the middle: `curve` up. Too lazy there: `curve` down. Bends too wide with a full push: `ray` up, 1.11 is the most that helps |
| Weave from side to side | the ray lags behind the thumb: `turn_degrees` up, 9 is close to where a shake begins |
| Roll the ball along a narrow path, then stop | too fast with half a push: `curve` up. The ball itself is slow to stop, as on a Wii: A doesn't brake, it jumps |

Rumble maps to both motors with a strength setting.

## The game's own prompts (U07)

Texts, signs and lessons show Xbox controls. The art is ours, made by `tools/make_art.py` (`make_game_prompts()`), never drawn after the game's.
`src/port/prompts.cpp` writes it over the game's pictures in memory when they have been loaded; `src/sdk/layout/prompts.cpp` finds them. The
pack stays as it is, and what isn't as expected stays the game's, with a line in the log.

**In texts** a picture is a character of the picture font, named by a tag with its number less 48:

| character | on the Wii | here |
|---|---|---|
| 48 | A | A |
| 49 | B | right trigger; B where it means "back" (2 messages) |
| 51 | Remote | X, which shakes it. Where it is pointed: right stick. Where it is tilted: left stick. Where it is the thing itself: a pad |
| 52 | Nunchuk | a pad |
| 63 | Nunchuk's stick | left stick |
| 71, 72 | -, + | Start |
| 73 | Z | left trigger |

One picture of a Remote says four things, so 20 messages, known by name (`kRules`), get other numbers in their tags. The right stick and the B
button lie in 53 and 50, which no text of the disc uses. The D-pad looks right as it is, and stars, coins and faces aren't controls.
All control characters are 32 wide in cells of 34x35, and ours are drawn into the same cells: **a line is exactly as long as before**, in every
language. The font's sheets are A4R4G4B4, not packed, so a cell is written in place.

**In layouts** it is 17 pictures: the A that ends a page of text, up and down, and the hands with a Remote in the lessons for the ball (8), the
spin (3) and the ray (4). A hand becomes a pad with the control that is used beside it. The background is the game's own color, read from the
picture's corner. The number of pictures and their times stay, so the animations need no change. The code knows them by a number made from the
file's name (`gxb_prompts_name()`), because names from the disc stay out of the repository. The button's format can hold only gray; its record gets one with
colors and as many bits.

The words around them: [below](#the-games-own-words-u08).

- Memory: nothing is allocated. The program has about 9 KB of packed art and the code; unpacking takes 2 KB of the stack.
- `python3 tests/layout2d/run.py --only prompts` draws a text with each control and all 17 pictures in 4:3 and 16:9, compares them with a
  reference, and the lines' ends with those before. The console's step `start` sees that the game's own loading calls all three.
- `python3 tools/owner/prompts.py --pack FOLDER --out FOLDER` lists every picture of a control in a real pack: which text, line and layout. Its output has names
  and pictures from the disc: keep it out of the repository.

- `python3 tools/owner/words.py --pack FOLDER --out FOLDER` lists every text that names the Wii, a part of it or a movement, in each language of the disc,
  by name and shape and without its sentences (`--said` writes those too). For U08; the same goes for its output.

**For the owner: what to look at.** The title ("Press"), the first signs in the garden, the bunnies' lesson about spinning, a talk (the A at the
end of each page), then the ball's and the ray's first lesson. Is each control the one that does it? Is it readable from the sofa, and does it
stand on the line? A picture that is still the Wii's: note where.

## The game's own words (U08)

Where a text speaks of a Remote or of what one does with it, it now speaks of the pad. The lines are ours, in `src/port/words/`, one file per
language, by the message's name; none of the game's sentences are in this repository. `src/port/words.cpp` puts them into the messages in memory,
once after each load; `src/sdk/layout/words.cpp` hands it the messages. The pack stays as it is.

| what | how | messages |
|---|---|---|
| A line, or one page of a longer talk, about pointing, tilting or holding | ours instead. The other pages stay the game's to the last bit | 24 in 20 messages in English |
| "Shake" before the picture of a Remote, which is X | that one word becomes "press" | 27 |
| "- or +", both Start here | one of the two goes, with the word between them | 3 |

- **Known by its pictures.** A page is only exchanged if it has the picture that we expect in it (nearly always a Remote's), a word only right before
  one. Anything else stays the game's, with `words: NAME isn't as expected and stays` in the log. This comes before U07 changes the pictures.
- **Room.** A line that isn't longer goes where the game's was. A longer one goes where a message is that can't come up on an Xbox (`kNeverShown`)
  or into what others have left. If there is none, the game's line stays, and the log says so. Nothing is allocated. The program is about 13 KB larger,
  and 3 KB of the stack are used for a moment.
- Tags (pictures, colors, the end of a page) are written as `{3.15}`, `{c1}`. A pause or a number is only in lines that we leave alone.
- **French and Spanish are a careful best effort;** no native speaker has read them, and the owner decided that none has to. In French, characters and
  signs say "tu", system texts and the butler "vous"; Spanish is Latin American, "tú", and "usted" from the butler. The disc's other languages can't
  be chosen on an American disc and have only the program's error messages. How a player picks one: [Language](#language-u08).
- In French "shake" becomes "appuie sur", which is wider. One message, `PuffballZone_Rabbit000`, has no room for that and gets "presse" (`kShortVerbs`).

**What can't come up,** and so has no line of ours. The room of most of them is lent out, and they have no text any more. If one is asked for all the same, a
developer build logs `words: NAME was asked for and is lent out`, and the console tests fail:

| message | why |
|---|---|
| Wrist strap | the logo scene waits only until the system files are read. It doesn't ask for a button |
| CONT_01 (Nunchuk), CONT_10_2 (battery) | never checked. CONT_10, no controller, does come up and has our line; the window closes as soon as a pad is there |
| DISC_01 to 04 | `DVDGetDriveStatus()` never says that something is wrong with the disc |
| WC24_*, WiiMessageSending, AllStarList_ConfirmCapture | nothing sends mail |
| Toad's "couldn't be sent" (PeachCastleFinalGalaxy_Kinopio062) | the port answers that it could. So 061 follows, where Toad speaks of a letter: ours |
| RFL_01, 02, System_FileSelect006, 009, 010, 011, 015 | Miis |
| NAND_03, 05, 06, 08, 11, 11_2 | the port has two errors for all of these, in our words (`src/sdk/nand/text.cpp`) |

- `python3 tests/words/run.py` tests the exchange with made-up messages. With `--pack FOLDER --out FOLDER [--said]` it shows what becomes of the real ones
  and how wide our lines are. That output is partly from the disc: keep it out of the repository.

**For the owner: what to look at.** The first bunny's lesson and any sign that says "shake": now "press" and X. The ball's and the ray's lessons, start
to end: do you know what to do without having played it on a Wii? The file select's help for a second player. Pull the pad out for three seconds. Does
every line fit its balloon?

## Port options

Reached with **Back** from anywhere, with "Port Options" on the title screen, and with a row of that name in the pause menu. It has the game's own window, letters and sounds from the
player's pack, drawn by the game's own code ([the game's look](#the-games-look-u04)). Nothing of the game is stored in this repo. Where the
game can't draw it, a plain built-in version appears ([below](#the-plain-version-u03)).

The game is held while it is open, and a small loop of our own runs; Prime-X's first version drew over the running game and felt slow.

| page | rows |
|---|---|
| Video | Output 480i / 480p*, Widescreen, Frame rate: 30 / 60 when possible, Bloom: full / simple / off, Flicker filter, FPS counter |
| Controls | Right stick: pointer / camera, Pointer speed, Pointer magnet, Invert camera X / Y, Rumble, Dead zones, Tilt strength |
| Sound | Music, effects, Remote sounds |
| System | Language, Check game files, Log file, Defaults, Quit to dashboard |

`*` applies after a restart. If the dashboard doesn't allow a mode, show what will really be used.

### Language (U08)

**How a player changes it:** Back, then L, which leads to the last page. The first row there is "Language": "Xbox setting" (the dashboard's language,
the default), "English", "Français", "Español". Left and right choose, B closes, and the game speaks it **after a restart**.

- **The way back** is the same for whoever can't read the screen: Back, L, and the row that is lit up. Each language has its own name in all of them, and
  the row is called "Langue/Language" and "Idioma/Language" in the other two.
- The options screen itself changes at once (`gxb_language()`). The game reads its files in one language when it starts, so the game, its messages, the
  saving texts, the skip hint and the button "Port Options" stay with the language that was decided then (`gxb_language_of_game()`,
  `src/port/language.cpp`). Settings are read before the picture is even opened, long before the game asks (`SCGetLanguage()`). The log says
  `[language] French, from the options`.
- In `settings.ini` it is `language = xbox`, `english`, `french` or `spanish`. Anything else becomes `xbox`, and the log says so.
- **Our words** for all of this are in `src/port/options/words.cpp`, French and Spanish as a best effort like the game's lines. English labels
  and help are in the table in `settings.cpp`, since the file has them. A setting without words in one of the languages doesn't compile.
- **Room.** In the plain look a line has 33 letters, and a label and its value 30 together; `tests/options/run.py` checks every text of every language.
  In the game's look, whose letters come from the disc, what is too wide is drawn narrower. `python3 tests/options/run.py --pack FOLDER` measures that with
  a real pack, and says if the game's font lacks a letter.
- The plain look's font has only ASCII. `options/draw.cpp` puts the accents on its small letters; its capitals go without.
- **English only:** the loading screen, the start-up errors (`src/port/boot_check.cpp`), crash reports, the log, the comments in `settings.ini` and the
  developer's list of stages. The first two have fonts of our own without accents, and come before or instead of the game.

### The game's look (U04)

Code: `src/port/options/skin.cpp`, `include/gxb/skin.h`. Tests: the steps `options`, `options-simple`, `options-pause` and
`options-question` of `tests/console/run.py`, with the made-up pack. It hasn't been on a console yet.

- **The window is borrowed.** The question window about saving is loaded with the system files, never leaves, and lies idle. The options are
  drawn with it: its frame made larger, its button stretched to mark the row, its one text pane for all words, one after the other. All that is
  put back after each drawing. While a save is going on, or before the system files are loaded, the plain version opens.
- **No heap is touched.** Open, it takes less than 100 bytes of static memory. The pause menu's row takes 84 bytes of the scene's heap for as long as the
  scene lives. Both are in the log (`[options]`).
- **The picture behind it is drawn anew** each time by the game, with no step in between (`gxb_frame_hold()`, `include/gxb/frame.h`), so it costs
  what the scene costs. The game's own windows and speech balloons aren't in it: one that was fading would stand still beside ours. The game's sound goes on. Trails and blurs that mix in the picture before them fade out behind the window.
- **Four pages**, Video, Controls, Sound and System. L and R turn them; up and down also go on to the next one. Opening, moving and changing
  have the game's sounds.
- **The title screen's button** "Port Options" is below "Press A and B" and comes and goes with it. The game has no pointer there, so down (D-pad or left
  stick) lights it up, A opens the options, and up or B leaves it. While it isn't lit, A and B start the game as ever. It is drawn with the file select's own
  question window, which is idle until the title is over.
- **The pause menu's row** "Port Options" is at 65% below the game's two buttons, which keep their places. The pointer and the D-pad choose it like the others. It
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
| FPS counter | on, off. Top left, twice a second; 30 is full speed | off | at once |
| Move right, left; Move down, up | -48 to 48 in twos, as far as there is room | 0 | at once |
| Pointer speed | 50% to 200% in tens; 100% crosses the screen in 0.8 s | 100% | at once |
| Pointer magnet | on, off | on | at once |
| Auto-grab bits | on, off. Those within 800 units of Mario, not through a floor, come to him by themselves; the pointer still gets the far ones | on | at once |
| Rumble | 0% to 100% in tens. 100% is 75% of what the motors can do | 100% | at once |
| Dead zone | 0% to 50% in twos | 24% | at once |
| Music | 0% to 100% in tens; 50% is 12 dB less ([audio.md](audio.md)) | 100% | with the next picture |
| Effects | the same, for everything that isn't music | 100% | with the next picture |
| Language | Xbox setting, English, Français, Español. First on its page | Xbox setting | after a restart; the options at once |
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
in any of these scenes. A press of any button shows "Hold Start to skip", in the game's language, for two seconds at the bottom right, and only where skipping works. It is
written as the game writes a galaxy's name, white with a shadow and with the picture of Start, fades in and out, and turns gold from the left while Start is
held. Where the game can't draw for 15 pictures in a row, as in a movie, a plain version with a bar appears. Who touches nothing sees nothing.

Code: `src/port/skip.cpp`, `include/gxb/skip.h`. A scene asks `gxb_skip()` in every step in which it could end. While it asks, and until Start is
let go afterwards, the game doesn't see Start: held on, it would open the pause menu. After a skip the next scene needs a new press.
Tests: `tests/input/run.py` (the button), `tests/console/movie.py` (movies), the steps `scenes` (four), and `skip` and `talks`, where it does nothing, of
`tests/console/run.py`.

A movie that is stopped while a read of it is under way keeps its buffer (in the movies' own heap, which nothing else uses) until the next movie opens or the
scene ends: the disk still writes there. Everything else is given back at once.

### Movies

All seven of `MoviePlayingSequence`: `isSkipped()` there. The player stops, a subtitle goes, the wipe closes at once, then the nerve `EndWait`, which is
where the game does all that follows a movie (next stage, wipe, music, sounds, pointer, Mario). Their flags are set when they begin. From the moment the
file is opened; not in the short black before it, which waits for the music to fade.

The game has skips of its own, and they stay: A for a galaxy's first camera and the flight into it when the stage was visited before, A for the movie
FinalBattle when its stage was. There is no general "seen before".

### The scenes that the game plays itself

These are the demos of `DemoDirector`: those with a table of parts (`DemoExecutor`, `DemoTimeKeeper`), and those that an actor starts and ends.
`src/port/scenes_game.cpp` looks at it after every step.

**None is cut.** Flags, switches, places, music and vanishing actors hang on the last step of a named part, on nerves and on the ends of animations, so a
jump to the end would lose some of them. Everything in a demo counts steps, nothing reads a clock. So a skipped scene takes the same steps, only fast: up to
60 of them, or 200 ms, for each picture, until the game ends the scene by itself. Meanwhile the picture is black with the golden hint, the sound is off and
the motor too. The sound comes back within 20 steps.

**Only the long ones.** At first nearly every scene could be skipped, and in a galaxy the hint was on the screen all the time (the owner, after a level on the
console). Now it is a scene with the game's black bars whose table (`DemoTimeKeeper`) has at least 12 seconds, without what it waits for, and the prologue,
which has no table:

| scene | how it ends |
|---|---|
| The prologue: the book and the letter | fast, A turns the pages |
| The first planet, where the game is explained | fast |
| Coming back with a grand star, and Rosalina's first talk | fast, A closes the windows with the numbers. Each demo in the row is a scene, with a hold of its own |
| Bowser: how he comes in and falls. The epilogue | fast |

- **A question is the player's.** At a choice, a map, a save or a movie the scene is seen again at its usual speed, and `boot.log` says "the scene waits for the
  player". After the answer, Start can be held once more.
- **A scene that doesn't end** after five minutes of steps or 40 seconds goes on at its usual speed.
- **How long it takes** is in `boot.log`: `[skip] the scene is over, after 966 steps in 254 ms`, here on a Mac. A console needs longer for a step, by
  estimate 3 to 8 ms, which makes a skipped scene three to five times as fast as a watched one. Not measured on a console yet.

**What doesn't end on the button**, and shows no hint: everything shorter, and what an actor starts without a table. So in a galaxy: its first camera, the
flight, talks, stars and other things that appear, most bosses, what the hungry Luma does. In the observatory: the way back with an ordinary star, and the short
explanations. Also Rosalina's book in the library, which is long, but the player opened it to read. Saves, races and first-time notices never could.

**Tests.** The line `0 slow` in a script makes a skipped scene run at its usual speed, with all else the same, the presses of A too. So the state hash can be
compared in every step. The four steps `scenes` of `tests/console/run.py` do that with scenes of the made-up pack: a long one
and short ones after it, one with a talk in it, the prologue, and the way back with a star, its window and the save after it. `tools/owner/scenes.py` does it with the owner's pack: [testing](testing.md).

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
Until something does, the game believes that no controller is there and shows the message, in our words (U08).

**System settings.** `src/port/wii_stubs/system_settings.cpp` answers the game with the language (the [options'](#language-u08), else the dashboard's),
sound mode, and with the widescreen and 480p that `src/hw/video.cpp` really set, from the dashboard and the port's own settings.

## Loading screen

**First version (U01, day one).** Black screen, "GALAXY-BOX" in a free bitmap font, the current step, a bar, version, CPU speed and memory
found. Drawn by the CPU, no assets. This is the first thing that ever runs.

**Final version (U05).** `src/port/splash/` makes the picture, `src/hw/splash.cpp` brings it to the screen. Original art, all generated in code:

- Deep black with a few faint stars. A cube of eight small ones with bright edges turns at the center.
- "TechProGabe Presents..." stands alone under it and fades, with a small "L + R + Y FORCES INTEGRITY CHECK". It can be asked for in the first 2.4 s. Then come the name GALAXY-BOX, a bar with a bright end, the step on the left
  (STARTING, or CHECKING THE FILES) and the time left on the right, all in glowing lines. The name is `look.title` in `open()`: null takes it out.
- The cube bursts with a flash. A black hole opens in its place, with a thin ring of light, and the eight pieces go into orbit around it.
- **The disc around the hole is the progress.** It grows from the inside outward, hot and pale inside, green outside. Its left side is brighter than
  the right one, its inner parts turn faster, and its far side is seen bent over the hole and faintly under it. With every eighth of the way one
  of the pieces spirals in.
- A damaged piece of the files burns red in the disc, at the progress where it was, and goes around with it.
- At the end the camera dives into the hole, without any text. The last picture is nearly black and stays until the game's first one.
- Errors use the same scene, stopped and dark, with the message in large plain text and no wait before it.
- All words keep a tenth of the picture free on each side (columns 64 to 576), since many TVs cut some of it off. The disc goes beyond that.
- Nothing jumps when a start is short: the words fade in and out, and what is missing of the disc comes while the camera is already on its way.

| | At most | When loading is over sooner |
|---|---|---|
| Cube closed, first line | 3.4 s | until then, but 2.4 s |
| Cube falls in and bursts, the hole opens | 3.0 s | 2.2 s |
| Disc | as long as the check takes | full when the screen has been up for 5.6 s |
| Dive | 1.9 s | the same |

So a normal start shows it for about 7.5 s, while the pack opens. It took 3.6 s until the owner found that too fast to read and to enjoy. The cube
first draws the light and the sky in, gets small and trembles; then it bursts with a flash and a ring, and the hole opens. No
button shortens it. The full check runs only where `src/port/boot_check.cpp` says so: once for each set of files until it has passed,
or when asked for.

25,000 points, 220 soft lights and the ring stay in memory unchanged. Where each is follows in the vertex program (35 instructions) from its distance,
its angle and the time: turns = angle + time / distance^1.5. The bent copy is the same points drawn once more with other constants, and the hole a
black disc between the far half and the near half. The processor only makes the cubes and the bar anew, and the words when they change. Glow comes from two textures
of 64x64, made in code: a soft cloud, and a line with light around it for the letters. A second program of 7 instructions draws what is in
pixels already. Both are made by `tests/splash/test_splash.py --program` from `tests/splash/test_scene.cpp`, so the console doesn't need the memory to
make them.

It takes no memory of its own: 440 KB are in the block that is the driver's vertex ring afterwards (`frame.ring`), and the words of a picture in the
last 7 KB of the game's MEM2. It never waits while something loads: a picture is only drawn when the one before is on the screen. `boot.log`
says how many pictures there were and what the CPU needed for one ("loading screen:"). The limit is 1 ms.

`python3 tests/splash/test_splash.py --film DIR 20` saves every picture of a first start with a check of 20 seconds, and of the quick start after it:
`src/hw/splash.cpp` and the scene as they are, on an even display. All in them is ours.

**Music.** While the files are checked, `src/hw/loading_music.cpp` plays `LOADING.GXM` from beside `default.xbe`: it fades in, begins anew when
it is over, and fades out in 0.7 s when the check ends or is skipped, before the dive. Any other start is silent, since it is over too soon.
Without the file the check is silent too, which is no error. To use a song of your own: `python3 tools/loading_music.py SONG.wav LOADING.GXM`,
and copy it there. The settings' music volume counts, and at 0 the file isn't even opened. At 100 it plays 10 dB below full scale.

It is Xbox ADPCM at the song's own rate; 48,000 Hz is what the chip plays unchanged. The disk writes it straight into a ring of 504 KB in the
game's sample memory, which is empty until the game starts, in rows of 252 KB: one every 4.8 s, so that the check loses little time. The two
voices are off and the ring is cleared before the game's sound begins.

Tests, the sound test, the cache test and the live screen keep the first version. So does a start without memory for the game. No characters,
logos, music or fonts from Nintendo or Microsoft.
