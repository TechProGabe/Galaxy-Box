# Testing

| level | runs where | proves |
|---|---|---|
| Unit tests | CI | converters, combiners, vertex programs, clock logic, pack reader, ADPCM loops |
| Prep tool in a browser | CI, Playwright | page opens from `file://`, makes a pack from a made-up disc, makes no network requests |
| Host build | CI and any Linux machine | the game code itself, as a 32-bit Linux program with no graphics. Catches crashes, bad struct sizes, missing functions |
| Made-up console | CI, Mac and Linux | the real `default.xbe` from its entry point to the file select and into a stage, with its pictures. No console, no real pack |
| State hash | made-up console and console | an optimization didn't change the game |
| xemu | owner's computer | boot, screens, memory. Needs a BIOS we can't ship, so never in CI. Its speed means nothing |
| Console | owner | speed, sound, clock, real drives. The only place gates M0, M2, M3 and M5 pass |

## Host build

It is a Linux program, so on Windows it runs in WSL2 and on a Mac in Docker, where 32-bit x86 is emulated and slow. That's
fine: CI runs it for every batch of merges to `dev`, and nobody needs it to build or test an XBE.

One small program of that kind, the game's heaps on our arenas (`tests/mem/heaps_test.cpp`), also runs on a Mac without any of this: `tests/mem/run32.cpp` puts its code through the made-up console's processor, with a handful of C library functions of its own. It takes about 10 seconds.

32-bit so pointers and structs match the Xbox. Same game code and port layer; `src/hw/` is swapped for a Linux version, and the renderer
records GX calls instead of drawing. With a made-up pack it runs in CI. With the owner's real pack it runs whole
galaxies overnight without an Xbox, which finds most crashes before a console ever sees them.

The made-up pack comes from `cargo run -p gxfixture -- --size tiny|stage <folder>`, run in `prep/`. `tiny` goes through every converter; `stage` has
what the game loads up to file select, two galaxies with one planet each, the second with a crowd of enemies, and an observatory; `dome` is a second one with a dome and its galaxies. A card that changes a converter's output on purpose also updates the golden hashes in
`tests/fixtures/gen/tests/packs.rs`. How to add a file: [README](../tests/fixtures/gen/README.md).

## Pictures without a console

`tests/console/` is a made-up Xbox: it runs `default.xbe` in an x86 interpreter, with a made-up kernel, disk, E: drive, controller, graphics
chip and sound chip (`tests/audio/`). Direct3D's library and the driver in `src/nv2a/` run as they are. What they push is decoded and drawn on this computer's processor.

```bash
GXB_START_GAME=1 python3 tools/build.py                 # a program that starts the game
python3 tools/play.py --out ~/pictures                  # a made-up pack, to the file select, every 30th picture
python3 tools/play.py --out ~/pictures --pack GALAXY.GXP --press pad.txt --until file-select+20 --every 60
python3 tools/play.py --out ~/costs --stage EggStarGalaxy --until stage+30 --costs 5   # what each function costs: docs/performance.md
GXB_DEVELOPER=1 python3 tools/build.py                  # a developer build: it starts the game, in any stage
python3 tools/play.py --out ~/pictures --stage EggStarGalaxy:2 --press pad.txt --until stage+30
```

The folder gets the pictures as PNG, `boot.log`, and `pictures.txt` with a line for each picture: seconds, the game's steps, bytes pushed, draws,
pixels, whether it copied the screen into a texture. The folder can't be inside the repository. The pack is only read, all of it into memory.
With your own pack, let a script begin with `0 press B` and `1 release B`: that skips the check of its files, which takes long here. Without
`--press` that happens by itself.

If the game played anything, the folder also gets `sound.wav`: what the sound chip's model heard, from the start on. `--quiet` makes the made-up pack
without sound files. `--language french` or `spanish` is as if that had been chosen in the options.

The options are pictures like all others, but for the plain version, before the game's files are loaded: the game stands still, and the processor draws
on the picture that is shown. Each such change is saved too:
`00238-1.png` is the first after picture 238.

It needs clang++, on a Mac or Linux (on Windows: WSL2), and draws between 1000 and 2500 pictures of the made-up pack a minute.

The same input gives the same pictures to the byte: time is counted in instructions, 2 ns each, and the chip's speed is made up. So the pictures
don't depend on `--every`, the computer's speed or its number of processors. Pictures that nobody saves are only drawn if they copy the screen.

**Places in the game**, for `--until` and scripts: `logo`, `title`, `title-end`, `file-select`; after a script's `stage` line also `stage` and the
stage's own name. `--until` knows `file-select-loads` too. More go into `src/port/stages_game.cpp`, for normal builds also into `kPoints` in
`tests/console/play.cpp`.

### Pad scripts

A line for each thing that the player does: when, what, with what. `#` starts a comment. `include/gxb/pad_script.h` reads it, on the computer and on
the console.

```
title         stage EggStarGalaxy 2   # goes there, scenario 2. Developer builds only
stage+3       stick left 0 1
stage+227f    state          # writes down every actor at this step, see "State hash". Developer builds only
0             whole          # from here every step does all of its work, see "State hash", O07. Developer builds only
0             slow           # a skipped scene (U10) runs at its usual speed, seen and heard. Developer builds only
stage+1       roam 7 warps   # from here the game plays by itself, with 7 as the seed, see "Roaming". Developer builds only
title+1       door           # the next stage line leaves through a door of the observatory: its wipe and still picture. Developer builds only
title         luigi          # from here on the save is Luigi's. Before the stage line. Developer builds only
stage+9       fault crash    # or hang, leak, speed: goes wrong on purpose, for the test of roam.py. After a roam line
title+0.6     press A B          # held until released
title-end     release A B
12.5          tap START          # for a tenth of a second
file-select+1 stick left 0 1     # -1 to 1; up and right are positive. Stays there
```

When: seconds since the start, a place, or seconds after a place; `title+30f` is 30 steps after it. A second is 60 reads of the controller, and the
game reads it once in each step. So a script goes with the game's steps, not with the clock: a slow moment changes nothing about what the game is
told. A line that waits for a place where the game never gets does nothing. A `stage` line waits until the game can change the scene, and the later
lines wait with it. From the `title` it needs no buttons, and `title-end` never comes then: what is held until there stays held in the stage, and
the log says so. `demo3` is the start of the third scene that the game plays itself,
`demo-end3` its end (developer builds only). A `tap` lets go of a held button first. Buttons:
`A B X Y BLACK WHITE L R START BACK UP DOWN LEFT RIGHT LSTICK RSTICK`. Sticks: `left`, `right`.

### Developer builds

`GXB_DEVELOPER=1 python3 tools/build.py` makes a program that plays `D:\script.txt`, the folder of `default.xbe`, when it finds one. At most 8 KB and
160 lines. The same file does the same on a console, in xemu and in `play.py`, which gives its script to a developer build this way. Without the
file, the program is like a normal one with a list of stages.

- **The script is controller 1.** The real one can only quit: L, R, BACK and BLACK together. The log has `[script]` lines: places, stages, mistakes.
- **A stage** starts by the game's own change of scene (`MR::requestChangeStageInGameWithSyncGameData`), with a new game's data in memory.
- **Nobody's save is touched**: while a script plays, saves and settings are kept in memory and start empty (`src/sdk/nand/disk_memory.h`).
- **A line `miss`** (`stage+2 miss`) loses a life, as if Mario had fallen out of the stage.
- **A line `star`** (`stage+3 star`) wins the star that the stage is played for, and the game goes on as after the picture with the star: back to the
  observatory or its dome, with all that happens there because of this star.
- **Memory**: 52 KB in the image, with the state hash, the list of stages and roaming, and up to 700 KB for the saves from the 2 MB that the ledger keeps free.

**`[bind]` in the log.** The game goes along a movement in steps of 35 and looks for collisions at each, so a velocity of millions stops it for
minutes; it happened on a console (M01). A developer build says so for everything with a velocity over 35,000 in a step of the game: who it is,
its nerve, the velocity as numbers and in hex before and after the nerve, the state of the floating point unit, the stage, its step and the
stage before. Over 350,000 (10,000 steps) what has a Binder stays where it is and its velocity is set to 0, so that the game goes on; a normal build does that
too, with one line. `[bind] the most steps so far` shows how far real movements stay below that limit.

#### The list of stages

For trying levels on a real console. **X and Y together at the title** open it, once **Debug mode** is on: Back, then L, the second row. In `settings.ini` it is
`debug_mode = on`. A file `debugmode.txt` beside `default.xbe` turns it on at every start; the prep page adds it when "Debug mode" is ticked, under "Want a
level select?" below the steps. It is off by default, and then nothing at the title says that there is a list. The list is in every build. With it on, small letters there do. A script needs no setting. It has every
stage of the disc's own table, by name, with the disc's title and star names for the one under the cursor.

| Button | does |
|---|---|
| Up, Down, left stick | another stage. L and R: ten at a time |
| Left, Right | another star |
| A | starts the stage, as a script's `stage` line does |
| Y | Mario or Luigi, for every stage from then on. Only in memory: the save stays as it is |
| B | back: at first to the title as it was. After a stage, the title is loaded |

- **In the stage** the controller works as in the game, with pause, the options and quitting.
- **However the stage ends, the list comes back**: a miss, a star, the end of the lives, or leaving through the pause menu. Neither the observatory nor the
  title is loaded in between. A way from one stage into another works as in the game. When the lives are gone or the stage is left, the game may still
  ask whether to save; the answer doesn't matter.
- **The game's saves are not written** from the first stage on, until the program is started again. The game is told that they were, and
  reading goes on. That holds for the title and the player's own save too, so for playing in earnest restart first. The list, the title and the file
  select say so in yellow. The options are saved as always.
- **"Needs more memory"** and a size: when measured, the stage needed that much more than a console has, and will probably end in the crash screen. The table is
  `src/port/stage_needs.inc`, made by `tools/owner/stage_needs.py` from the `numbers.csv` of `tools/owner/measure.py` and the sizes in `port/ledger.toml`. Run it again when either changes. The peaks are from
  the made-up console, not from a real one. A stage that isn't marked fits, or was never measured.
- **The log** has a few `[stages]` lines for each visit: when it was chosen, how long it loaded, each heap's free bytes when it began, how it ended,
  how long it was, how many pictures, their average and longest time, how many stood longer than two sixtieths of a second (`late`), and each heap's
  peak during the visit and size. When a stage crashes or hangs, its `starts` line is the last one.

`src/port/stage_list.h` has the overview of its files. The patch in `GameSequenceProgress.cpp`, through which every change of scene goes, sends the game back to
the list.

`src/port/autopad.cpp` is the script, and `src/port/stages_game.cpp` asks the game for it and for the list. `tools/checks/run.py developer` fails if the script or
`src/port/statehash.cpp`, is in a build; it is part of `binary`, so don't expect a developer build to pass that.

### The test

`python3 tests/console/run.py` boots made-up packs with and without sound files. It has steps, two at once
(`--jobs N`), and what goes wrong in one doesn't keep the others from running. `--only music save` runs just these; `--help` has all the names.
When several people test on one computer, its steps can be shared out that way. It fails if

- the game doesn't get to the file select, or a method, value, texture format or blend turns up that the chip model doesn't know;
- two runs of the same differ, in pictures, log or sound;
- the title, the file select or the options screen doesn't look like the small pictures in `tests/console/pictures/` (the average color of every
  16x16 pixels). After a change that is meant to be seen, look at the pictures with `--out DIR`, then `--update`;
- the title can't be heard, or the sound chip refused a voice;
- the options, in the game's look or the plain one, draw outside of the safe borders or don't save (also with the settings really written, as a script's run in a developer build doesn't), or the game's pictures after them aren't those of a
  run without them, to the byte;
- the game doesn't start in French as the options say, or in Spanish as the dashboard says, or the options don't look as they should in either;
- in a developer build: the pause menu's row doesn't open the options, by pointer or by D-pad, or the pause menu or one of the game's questions looks
  different after them; or a question that is fading is seen behind them;
- a made-up movie, played by the game's `MoviePlayingSequence`, isn't in step with its sound, has wrong colors or subtitles, or doesn't end as it should:
  slow chip, silent drive, damage, no movie at all, skipped at any moment; or a skipped one leaves its memory, a voice or a subtitle behind
  (`movie.py`, `movie.cpp`);
- in a developer build: with the right stick as the camera, chosen in the options, it doesn't get into first person and out, or doesn't turn to a pull
  star behind the camera that the pointer then takes hold of, or star bits near Mario don't come, or far ones do; or any of that happens with "pointer";
- in a developer build: Start, held in a galaxy's first camera and flight or in a talk, changes anything or shows the hint; or a long scene that was skipped
  leaves another state than watched, or a short one shows the hint;
- in a developer build: ten rounds between the made-up observatory and the stage leave more or less memory in use from one to the next, or other files
  loaded, or a file is loaded while a scene runs (`[late]` in the log);
- in a developer build: Mario doesn't get into the made-up pack's stage, doesn't look like `stage.txt` as he jumps, or two runs differ; the state hash
  changes with the processor's speed or with what was in memory at the start, or misses a changed bit; the flare of the stage's bright object doesn't
  come on once, or comes and goes, or still shines after a change to another stage; that stage, with a crowd of enemies, has another state or other
  pictures when undrawn steps do all of their work. With another build it says `NOT RUN`;
- in a developer build: the game that plays by itself doesn't get from a dome through the galaxies and the list of stars into a galaxy, or a heap that is as
  small as what it holds after the start is asked for more on the way;
- in a developer build: `roam.py` misses a crash, a hang, a leak or a far too large velocity that is made on purpose, or the repeated run ends differently; a stage doesn't start with Luigi in place of Mario;
- in a developer build: `measure.py`'s numbers aren't those of the program's own `[mem]` lines, or watching the heaps changes the game;
- in a developer build: the [profiler](performance.md#the-profiler) gets the shares of a known load wrong, changes the state hash, finds fewer than 50
  functions in the stage, or has samples from a place that has no name;
- in a developer build: the way from the title to the first stage can't be gone with the D-pad, the left stick or the right stick alone
  (`menus.py`);
- a function doesn't return to where it was called from;
- the graphics chip reads a texture, a vertex or a word of commands that the processor wrote and hasn't written back from its cache.

The last is checked at every return, in all tests that use this console (`Cpu::Frame` in `xbox/cpu.h`). It finds callbacks with the wrong calling
convention: their caller returns with a stack that is off. The machine itself checks interrupt routines and DPCs. Not seen: a caller that takes its
stack back from `ebp` before it returns, and the start function of a thread, which never returns to code of ours.

**The processor's cache** (`Cache` in `xbox/cpu.h`, `written.h`): the made-up console keeps a list of the lines that were written since the last `wbinvd`, and looks at everything that the chip reads. What it finds is a
`note` with the function that wrote it, so `tools/play.py` and `tools/owner/measure.py` say it too, with real files as well. The movies' dark dashes on the console were this ([renderer.md](renderer.md#buffers-and-waits)).
Textures and vertices are looked at only in pictures that are drawn: use `--every 1`. A cache that is full writes lines back by itself, which isn't copied here, so a console may show less than this finds. Not seen: a write-back
that comes after the commands were pushed, but before the made-up chip runs them. `wbinvd=0` for `play.cpp` makes the instruction do nothing, for the test that something is found then.

`tests/dvd/test_dvd.py` uses the same console without the graphics chip.

### What it doesn't show

- **Speed.** Instructions take the same time here whether they hit the cache or not, and the chip's times are guesses. Only counts mean something:
  steps, draws, bytes, pixels.
- **What Direct3D does with the TV encoder.** `Av...` functions of the kernel answer yes to everything: standard AV cable, NTSC, 60 Hz.
- **What the real chip does differently from the names of its registers.** The chip model knows no caches of its own, no tiles' compression and no hang after a
  wrong order of methods. Rounding, the exact place of samples and the choice of mipmaps are as in OpenGL, not measured.
- **The end of `src/hw/main.cpp`'s start.** The console calls the loading screen, the pack's check, the driver and the game itself, in the same order.
- 480i, 16:9. A thing that the painter can't draw is a `note` in `pictures.txt`.

## State hash

A developer build that plays a script writes down the state of the game at each step, as eight numbers. Two runs with the same numbers went the same
way. That is how to show that an optimization changes nothing but the speed:

```bash
GXB_DEVELOPER=1 python3 tools/build.py                                    # before the change
python3 tools/play.py --out ~/before --stage EggStarGalaxy --press pad.txt --until stage+60 --every 0
GXB_DEVELOPER=1 python3 tools/build.py                                    # after it
python3 tools/play.py --out ~/after --stage EggStarGalaxy --press pad.txt --until stage+60 --every 0
python3 tools/statehash.py ~/before ~/after
```

It says `the same`, or the first step that differs and in which part: `pad`, `random`, `game`, `player`, `places`, `speeds`, `states`, `camera`
(`tools/statehash.py --help` says what is in each). The part that differs first is where to look; the others follow. For the actors themselves, add the
line that it prints, such as `EggStarGalaxy+227f state`, to the script of both runs: `state.txt` then has every living actor at that step, and the
tool names those that differ, with their values.

- **O07, work left out on undrawn steps** ([performance](performance.md#what-an-undrawn-step-leaves-out)): needs one build only. Play a script twice,
  the second time with the line `0 whole` at its start: then every step does all of its work. The state must be the same, and in the made-up console
  the pictures too. This is how to try it on real stages:

  ```bash
  python3 tools/play.py --pack ~/GALAXY.GXP --out ~/lean --stage EggStarGalaxy --press pad.txt --until stage+60 --every 60
  python3 tools/play.py --pack ~/GALAXY.GXP --out ~/whole --stage EggStarGalaxy --press pad-whole.txt --until stage+60 --every 60
  python3 tools/statehash.py ~/lean ~/whole
  ```

  Also compare a normal run with a slow one: the player's option `cpu=24` makes an instruction take 24 ns instead of 2, so that four steps go into a
  picture instead of two. `tests/console/run.py` does all of this with a crowd of enemies.
- **O08, collision and gravity**: compare before and after, in a stage and with a script that touch the changed code. The made-up pack's stage is one
  flat floor with plane gravity, so it proves next to nothing here: use your own pack with `--pack`, and more than one stage.
- **On a console** it is the same: `script.txt` beside `default.xbe`, then fetch `state.bin` from `E:\UDATA\<title id>\`. The next run writes it anew.
  About 160 KB a minute, once a second into the drive's cache. The log says every 1024 steps what the hash cost.
- **Only the same with the same.** A console and the made-up console can differ in the last bit of a float, and so can a build with other math flags,
  or a formula with `double`, which the x87 computes with more digits as long as it stays in a register. A difference in one last bit after a
  change to other code is a finding to explain, not yet a mistake.

What isn't in it: effects, sound, what animations look like, sensors, collision parts' matrices, layouts, and the private members of each actor's class. If
they matter for the game, they show in a place, a speed or a state soon after, but not at the step where they went wrong. The logo has no steps in it:
it lasts as long as its files take to load. For the same reason each scene starts with its own fixed random seed while a script plays.

This runs in the made-up console and not in the host build, which the card named: here it is the console's own program, with its compiler, its math and
its scheduler, that gets compared. The host build doesn't play scripts.

## Owner runs

One command, one file back. Python, so they work the same on Mac and Windows.

| script | does |
|---|---|
| `tools/owner/test.py` | lists the tests of [first-boot.md](first-boot.md). With a name: builds, lays out the folder, and afterwards reads the logs and packs them |
| `tools/deploy.py` | copies a build to the Xbox by FTP and fetches the logs. It never deletes |
| `tools/owner/measure.py` | plays the owner's pack on the made-up console and writes down how much memory each heap needs, and how each run ended. See below |
| `tools/owner/roam.py` | lets the game play by itself, many pieces of a minute, and writes down what went wrong. See "Roaming" |
| `gxprep census` | what is in the real dump: counts and sizes ([prep-tool.md](prep-tool.md)) |

Reports go in `reports/` as text. Screenshots and packs never do.

### The game's memory with the real files

`python3 tools/owner/measure.py --pack <folder> --out <folder outside the repository> title fileselect EggStarGalaxy:2` runs each target by itself on
the [made-up console](#pictures-without-a-console), so a crash costs only its own run. `stages` is scenario 1 of every stage in the disc's tables, `all` every scenario,
`EggStarGalaxy:all` those of one stage. `--jobs 4` plays four at a time. After a stop the same command goes on where it was: results
of the same program, pack and limits are kept (`--again` ignores them). `--build` takes another branch's developer build. It needs one; nothing in the program is changed or
added for this, `tests/console/census.cpp` watches its heaps from outside.

- **`<target>/report.txt`**: for each scene and heap what it has, its peak, files and objects apart, the largest free piece; how full the arrays for actors, particles, hit
  sensors and draw buffers got; how it ended, and if early, the stack (the made-up CPU's own list of calls, so nothing old is in it), the files that the innermost functions have
  an address of, the last ones that were loaded and the program's own last `[mem]` lines.
- **`<target>/callers.txt`**: who the objects in each heap belong to, by the names of the program's functions, in three tables: by what the scene was making (`StarPiece::init`), by the function that asked for
  the memory (`J3DMtxBuffer::create`), and by every function that was running then, so there a block counts many times. The stationed heaps after the start, the others at the end of each scene and of the run.
  The linker keeps one of several functions with the same code, and what the compiler put into its caller has the caller's name.
- **`overview.txt`**: a line for each target, equal endings together, and the five fullest for each heap. `numbers.csv` has all numbers.
- **Out of memory**: the target runs a second time with 96 MB more for the game's heaps than a console has. What it has is still the console's in the report, so a
  negative rest is what is missing. `--no-more-room` leaves this out; nothing else gets a second run.
- A file is a block that the disc was read into, or that one of our functions unpacked something into. Everything else is an object.

### Roaming

`measure.py` shows whether a stage loads and runs for some seconds. `python3 tools/owner/roam.py --pack <folder> --out <folder outside the repository>` finds what breaks
later. It needs a developer build. In that, a script's line `roam SEED` plays (`src/port/roam.cpp`): it reads where Mario is and what is around him, and presses
buttons like a player: to things, launch stars, pipes, pull stars and doors, with jumps, spins, crouch jumps and the pointer, a pause now and then, the options, a lost life, a star, and out of
the galaxy by the pause menu. In menus it goes from button to button and takes one. The same seed gives the same run to the step.

- **`way`**, without any other target: a piece begins in the observatory or a dome, at one of ten points of the story, and goes where that leads: dome, galaxies, the list of stars, a galaxy, back.
- **`EggStarGalaxy:2`**, `EggStarGalaxy:all`, `stages`, `all`, as with `measure.py`: a piece begins in that stage and comes back to it.
- **`--pieces 20 --seed 1`**: each target with the seeds 1 to 20. **`--seconds 60`**: how long one plays, in the console's time. **`--jobs 3`** at the same time. After a stop, the same command goes on.
- **`--luigi`**: with Luigi. The game loads his files into heaps that it had made as large as Mario's need and 64 KB more, so he needs a run of his own.
- **`--repeat way-7`** plays that piece again and saves pictures of its last ten seconds (`--last`, `--every`). It says whether it ended as before.
- Now and then Mario is set down beside something that he hasn't been at, since many places are hard to get to; `--no-warps` leaves that out.

`overview.txt` has first what ended pieces, the same endings together, with the piece that got there soonest. Then what didn't end them: memory of a scene that gets less from one report to the next (every 10
seconds, at least four), velocities (`[bind]`), Mario without ground for 12 seconds, a picture that stays the same for 15 seconds or black for 8, notes in the log that aren't in the
tool's list of known ones, and what a heap was asked for that has nothing left after the start. Then which way was gone how often. `for-others.txt` is the same without the disc's names.
Each piece has a folder with `script.txt`, which also works on a console as `D:\script.txt`, `report.txt`, `boot.log` and the last picture.

What it can't say: how anything looks or sounds, and whether a level can be finished. It is no good player. A picture that stays the same may be a menu.

**Heaps that are full.** After the start, the game makes its two heaps for all scenes as small as what is in them (`HeapMemoryWatcher::adjustStationedHeaps`). Whoever asks them for memory later stops the game,
on a console as here. With `heaps=1` the made-up console notes every such request: `play.Played.late`. `stationed.napa/inner` is a heap that lies in it and has its memory already.

### Colors beside the Wii's

`python3 tools/owner/colors.py --pack <folder> --out <folder outside the repository> EggStarGalaxy HeavensDoorGalaxy:2` plays each stage on the made-up console and takes
eight pictures, a second apart (`--pictures`, `--every`, `--after`). For every pixel that a material draws in them, it works out what the Wii's chip makes of the same texels, lit
vertex colors and registers (`tests/tev/gx_model.h`, whole numbers), and compares that with what our combiners made, after fog, alpha test and blending.
`<stage>/colors.txt` has the materials that differ, the worst for the whole picture first:

- **average, largest**: of the most different of red, green and blue, in 1/255. **share**: the material's pixels in the picture, also those that something covers later, so
  the shares can add up to more than 100%. **off>3, off>15**: how many of them are that far off. **ours**: brighter or darker, and by how much on average.
- **cut by GX**: where a number didn't fit, in how many of the pixels that are off. `register`: a, b or c read a register outside 0 to 255, of which GX takes the low 8 bits.
  `stage`: the same with what an earlier stage left. `result`: the last stage doesn't clamp. `big`: d is past 255, which GX adds as it is.
- **Also off**: materials that are off by more than 3 on average on a few pixels only. They fill the screen when the camera is near.
- **compiler**: the reasons that our own compiler gave ([renderer.md](renderer.md), "What isn't exact").

`nameless.txt` is the same without the disc's names, `materials.csv` everything. `--beside` plays the stage once more and draws the Wii's result: `3-ours.png`, `3-wii.png`.
In these pictures the combiners' registers hold steps of 1/255, about what the chip's nine bits do, and not what a float holds as in all other pictures; else a compare for equality never holds.
What it can't say: textures, lights and texture coordinates are ours in both. Materials of more than one pass are only listed. It needs a developer build, which tells of each draw as soon as
somebody asks (`src/sdk/gx/told.h`); the program does nothing of this on a console.

**Before that, every file:** `python3 tools/owner/check_pack.py --pack <folder>` gives all files of the pack to the program's own checks, on the same made-up console without the
game, and lists what they refuse: a real pack takes under a minute. The game itself stops at the first one. It needs
`GXB_START_GAME=1 GXB_DEVELOPER=1 python3 tools/build.py --debug`. That a file passes doesn't mean that the game gets along with it.

**Freed memory.** In every run of `measure.py`, `play.py` and `tests/console` the made-up console overwrites what the game gives back to a heap with the byte `dd`, and in all
but `measure.py` it keeps up to 64 small blocks a heap from being given out again at once. So an address like `dddddddd` in a crash is something that was used after it was freed. A
console doesn't do that: there it would go wrong now and then.

**The stack.** A console's interrupts write under the stack of whatever thread runs; the made-up console has none. `python3 tools/owner/check_stack.py --pack <folder>/GALAXY.GXP
--stage HeavensDoorGalaxy:1 --seconds 40 --taps 20,22,24` runs a stage three times, twice with a word of its own there all the time, and compares the state hashes. A
difference, with the first actor that has it, is a local variable that is read before it has a value. `--from <stage>` goes through another stage first.

**Skipped scenes.** `python3 tools/owner/scenes.py --pack <folder>/GALAXY.GXP --stage PeachCastleGardenGalaxy:1 --seconds 120 --out <DIR>` plays a stage twice
and holds Start in every scene that the game plays itself (U10). In the first run a skipped scene goes at its usual speed, in the second it runs fast. The state
hash has to be the same in every step, and the actors at the end, the memory and the scenes too. The lens flare's three models are left out: they go by what the last
picture shows. It lists the scenes and saves a picture of each with the hint. `--hold 8` presses Start eight seconds after
a scene's start, when somebody already talks. `--press` has what the player does besides, `--not 2,5` leaves scenes alone,
`--watch` only lists what there is. A made-up player gets to the later scenes only as far as such a script takes it.

**The heaps.** On a console a new object lies where the last scene had something, and a member that no constructor sets has a plausible number in it.
`python3 tools/owner/check_heap.py --pack <folder>/GALAXY.GXP --stage HeavensDoorGalaxy:1 --seconds 15 --out <DIR>` plays a stage with all that the heaps give out full
of `dd`, of 0 and of 100.0, and compares the state hashes. `--find 3` then looks for up to three members behind a difference: who made the object, and at which
offset in it. That is some ten rounds of three runs for each.
A value with which the game crashes is an answer too: it says which, how the run ended and the last lines of its log. What each run gave is in DIR as soon as it
ends, and the same command again plays only what is missing. `--jobs 1` for a computer that is busy.

What it can't say: a stage is played for ten seconds without a player, so what comes later isn't in the peaks. Pictures and `boot.log` are of the owner's game: only numbers go into this repository.

## Logs on the console

In `E:\UDATA\47580001\`:

| file | holds |
|---|---|
| `boot.log`, `boot_prev.log`, `boot_2.log` to `boot_8.log` | this run, the one before, and seven older ones; `boot_8.log` is the oldest. Each at most 512 KB: the first 256 KB stay, the rest is overwritten in turn. Without a writable E: it is `D:\boot.log` |
| `crash.log`, `hang.log` | the last crash or hang: the facts every report needs, the last 8 KB of the log, the report. The report is in `boot.log` too |
| `shot_1.bmp` to `shot_8.bmp` | developer builds: pictures of the screen, see below. 1.2 MB each |
| `blackbox.txt` | one disk sector, rewritten every second: state, frame, free memory, last log lines. The next start copies it into `boot.log` if the run didn't end normally. It also notes at once when L + R are both down, see below |

```bash
python3 tools/sym.py boot.log --map default.map     # function names under every address of a report
```

The map must be from the same build, so keep `default.map` beside each `default.xbe` you give away. `sym.py` compares the build ID and the places
of three functions, and refuses another map with exit code 3. A call marked `?` is in doubt: there are no frame pointers, so calls are found
by looking on the stack for addresses that come right after a call instruction, and old ones can lie there.

**In code** (`include/gxb/`):

- `gxb_log("...")` from any thread, also with interrupts off. Until `gxb_log_start_writer()`, which comes just before the loading screen, each line is on the disk when it returns; after
  that a low-priority thread writes it within two seconds, or sooner when half of the 8 KB is full, because each write costs a slow disk some seeks
  ([performance.md](performance.md#the-hard-disk)). A crash, a hang and L + R write the rest at once. If the power goes, up to two seconds of lines are missing, and the black box has the last ones. The thread has the highest priority while it writes, because it holds locks of the file system
  then: with a game thread that spins, nobody else could write any more, not even the watchdog. If the disk falls 8 KB behind, lines are dropped and counted: `(12 lines lost)`.
- `gxb_log_fact()` for lines that every report should repeat: pack version, CPU speed, video mode. `GXB_LOG_ONCE("stub: DVDOpen")` for stubs.
- `gxb_fatal("pool scene: asked %u, free %u", ...)` stops with a full report.
- **Every thread's body goes through `gxb_crash_guard(fn, arg, "name")`.** RXDK's library was built without its own exception handler, so
  `SetUnhandledExceptionFilter` does nothing, and a crash in a thread without the guard is a silent freeze.
- `gxb_watchdog_frame()` for each picture, `gxb_watchdog_loading(1)` and `(0)` around a load, `gxb_watchdog_progress()` for each step of a long
  job without pictures. No frame for 10 seconds, or 60 while loading and before the first frame, is a hang.

After a hang or a crash the picture stands still. The light on the front is left alone, because many modchips use it. **L + R + Back + Black** then leads to the dashboard, as long as the controller still
answers; the power button always works.

**A softmod may reset the console by itself** on L + R + Back + Black (NKPatcher does; Start works like Black), at the moment the last button goes down
and before our program sees it. So the black box is written as soon as both triggers of a controller are down, and the next start says `the last run
ended while L + R were held: a reset with L + R + Back + Black, unless somebody saw it freeze`, not that the run ended badly.

**What the graphics chip refuses** is in `boot.log` and `hang.log` (`src/hw/chip_error.cpp`; Direct3D's own answer is an `int3` in its interrupt
work, which nothing can report):

- `[chip] refused: class 97 method 1d94 data 00000bad, source 2, get 03f01234. Going on without it`. A mistake of ours, but the game goes on: the
  chip has only left out this one method. Eight different ones are written down, and a line at 10, 100, 1000 and so on refusals. `method` is in
  hexadecimal, as in `src/nv2a/`. `get` is where the chip was reading, some words after the method. `source` is a sum: 2 bad data, 4 protection,
  8 a range, 10 and 20 (hexadecimal, as all of these) the limit of the color and depth buffer, 80 and 100 a read or write outside of its memory,
  200 a format, 800 settings that don't go together. A method that the chip doesn't know at all (40) Direct3D skips without telling anybody.
- `[chip] no command: word 3f800003 before get 03f01230, ...`: the chip read something that is no command. What follows can't be trusted either, so it
  gets no more words, and the report of a hang comes at once. In the graphics test the same follows a refused method, and the error stays on the screen. The top digit of `state`: 8 or 9 is a word that means nothing, 2 a call inside of a call,
  6 a return without one, c or d an address outside of memory.

**What leaves no report:** a crash inside another interrupt or a thread that a library started, and a freeze of the whole machine. For those there is
only the black box. A stack overflow is reported in crash-test builds only, until a console has shown that it works; otherwise it freezes, and
the log may say `[stack] thread "main" has used all of its stack`. If the file system itself crashed, nothing can be written.

`python3 tools/build.py --crash-test` makes a build that crashes on purpose, for [the owner's test](first-boot.md#later-crashes-and-hangs-s01). Its
report must name `test_inner`, `test_middle` and `test_outer`, in that order. None of this has been tried on a console yet.

Tests without a console: `python3 tests/crash/test_crash.py`. **Does it start at all?** `python3 tests/boot/run.py` runs the last build on the
made-up console from its entry point to its screens, with nothing replaced; with `--all` it makes and starts each kind of build. Run it after any
change to the boot, the linking or `src/hw/`: the other tests on the made-up console take a shorter way to the game. Threads: `python3 tests/os/test_os.py`.

### A picture of what the console drew

In a developer build **Back + White** writes the picture that is on the screen to `shot_N.bmp`, as the GPU left it in the color buffer, 640x480. After
eight the oldest one is replaced. `boot.log` gets two lines: the file, the stage, scenario and step, then the settings that aren't as delivered.
The game stands still for a moment while it is written; the options screen doesn't open, and the game doesn't see White.

It is for telling two kinds of wrong colors apart. `play.py` gives the same stage at the same step. If the two agree, the drawing is right and the
difference comes after it: the chip's table of colors, the TV's signal, the TV. The line also says whether that table is `straight`, so that 0 to 255 go out as
they are. The program sets it at its start, and `video: color table` says what the dashboard and Direct3D had left there. A photo of a TV can't
show any of this.

## Tests that pass on a Mac and fail on Linux

- **Missing includes.** macOS's C++ headers include each other, Linux's often don't. Check with
  `clang++ -D_LIBCPP_REMOVE_TRANSITIVE_INCLUDES` (through `CXX=`, with a small script that adds the flag).
- **Petari's intrinsics.** `revolution/types.h` declares `__fabs`, `__fabsf` and `__abs`, and Linux's `math.h` does too, in another way. A file
  that includes both doesn't compile. `tests/nand/run.py` gives our own files a copy of `types.h` without them.
- **Timing.** The runners on GitHub have few processors. A test of threads has to pass with every processor busy, and waits by the
  clock, not for a number of frames.
- **Unused code.** With the sanitizers on, Linux's own linker keeps every function that a variable mentions, so game code that nothing
  uses asks for the rest of the game. `unused_out()` in `tests/model/run.py` has the flags: our own `ld.lld` and `-Wl,--gc-sections`.
- **`operator new`.** The thread sanitizer on Linux has its own, and a test that brings the game's can't link. `tests/nand/run.py` links
  that one program with `--driver-mode=gcc -lstdc++ -lm`. The runner's clang is version 18: options of newer ones may do nothing there.
- **`calloc` and `delete[]`.** Only Linux's address sanitizer complains when memory from one is given back with the other. A test whose game
  heaps are `calloc` sets `alloc_dealloc_mismatch=0`, or brings its own `operator delete`.
- **A copy of nothing.** Linux's `memcpy`, `memmove`, `memset` and `memcmp` may never get a null pointer, not even with 0 bytes, and the
  sanitizer stops there. An empty `std::vector` gives one: use `std::copy`. To see it on a Mac, declare the four again with
  `__attribute__((nonnull))` in a header, and add it with `-include` through `CXX=`.
- **Wider numbers.** `std::mt19937` gives an `unsigned long` of 64 bits on Linux. In a list of `u32`, as in `call("...", {...})`, that
  doesn't compile: write `u32(dice() % 20)`.
- **Dividing whole numbers by 0.** ARM goes on with 0, x86 stops on Linux. The Wii goes on, and so does the game's code on the console, but not ours
  ([nonmatching.md](nonmatching.md#dividing-whole-numbers-by-0)). Run game code with `-fsanitize=integer-divide-by-zero` to find it on a Mac.
