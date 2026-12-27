# First boot on a console (F02, owner step)

About 10 minutes. You need an Xbox that runs homebrew from its hard drive, on the same network as your computer, and one controller.
No game files are needed. The program writes only to its own folders and doesn't touch other games or settings.

## The short way

One command does everything but the steps on the console. In a terminal, in the repo folder:

| Mac | Windows | |
|---|---|---|
| `python3 tools/owner/test.py` | `py tools\owner\test.py` | lists all tests in their order, and which are done |
| `python3 tools/owner/test.py first-boot` | `py tools\owner\test.py first-boot` | the first test |

1. The first time, it makes the right program, copies it to the Xbox if you like, and says what to do there. It asks once for the address, the
   name and the password that your dashboard shows for FTP. The Xbox has to be on, with its dashboard on the screen.
2. After the test, with the dashboard on the screen again, run the same command. It fetches the logs, says what they show, asks some questions, and
   makes one zip to send back. It lists what goes in first. Your user name is taken out, and so is the place where a photo was taken.

Everything stays in the folder `build-owner`. Nothing on the Xbox is ever deleted, and a `GALAXY.GXP` of another size is only replaced if you type
its name. If you fetched the logs yourself, add `--collect` and the folder. The command makes the newest version. For the very first
boot the small one from step 1 below is better: add `--program` and the folder with its `default.xbe` and `default.map`.

The rest of this page is the same by hand.

## 1. Get the program

**Download it** from [this run](https://github.com/TechProGabe/galaxy-box/actions/runs/51887044666), signed in to GitHub: under **Artifacts** click
`galaxy-box-xbe`. Use this one, not a newer run: it is the small first version, so a problem has few possible causes. GitHub keeps it until
January 9, 2027. Unzip it. You need `default.xbe`; keep `default.map` beside it on your computer.

**Or build it** in a terminal, in the repo folder. This gives the newest version, which does more at start:

| Mac | Windows |
|---|---|
| `python3 tools/setup.py` | `py tools/setup.py` |
| `python3 tools/build.py` | `py tools/build.py` |

The files are then in `build-xbox`.

## 2. Copy it to the Xbox

1. Turn the Xbox on and leave it on its dashboard. Find its IP address there, usually under settings or network.
2. In an FTP program (FileZilla works on both), connect to that address, port 21. The usual name and password are `xbox` and `xbox`.
3. Open the folder your dashboard lists games or apps from, for example `E:\Apps` or `F:\Games`. Make a folder in it named `Galaxy-Box`.
4. Copy `default.xbe` into it. If your FTP program has a transfer type, choose **binary**.

## 3. Run it

Start **Galaxy-Box** from the dashboard. If it isn't listed, restart the console or use the dashboard's file manager to start
`default.xbe`.

What should happen:

1. A black screen with **GALAXY-BOX**, a green bar, and `RAM 64 MB` at the bottom. `CPU ? MHz` is right for now.
2. Five steps, a little under a second each: log file open, kernel version, video mode (`480p 60 Hz` or `480i 60 Hz`), controller, ready.
3. **IT WORKS. PRESS ANY BUTTON.** The bar now fills again and again.

Then:

- Time ten fills of the bar with a watch. It should take **100 seconds**.
- Press each button. Its name shows while you hold it.
- Unplug the controller and plug it in again. The text changes to **PLUG IN A CONTROLLER** and back.
- Hold **L + R + Back + Black** together. The console returns to its dashboard.

If the screen stays black, freezes or shows an error, wait 30 seconds, then turn the console off and on. The log is still useful.

## 4. Send back

With the FTP program, fetch this file:

`E:\UDATA\47580001\boot.log`

If it isn't there, look for `boot.log` beside `default.xbe`. If you started the program more than once, also send `boot_prev.log` from the
same folder, the run before, and `boot_2.log` to `boot_8.log`, which are older and older. The log has no personal data: build, kernel version, memory, video mode and button presses.

Send the log with these answers:

1. Did you see **IT WORKS**? If not, what was the last thing on screen? A photo is fine.
2. How long did ten fills take?
3. Did every button show the right name, and did quitting work?
4. Which console (version if you know it), modchip or softmod, RAM or CPU upgrades, and which video cable?

## Later: the clock (S02)

**One command** for each:

| Mac | Windows |
|---|---|
| `python3 tools/owner/test.py clock` | `py tools\owner\test.py clock` |
| `python3 tools/owner/test.py clock-check` | `py tools\owner\test.py clock-check` |

By hand:

Only after the first boot worked. Use the newest green run on `dev` for tests 1 and 3. For each: start it, wait 15 seconds at the last screen, quit
with **L + R + Back + Black**, and send back `boot.log`.

1. **Normal console, normal build.** The log should say that the clock "agrees with the display" and end the code check with "no changes". The bar
   fills once every 10 seconds by a watch.
2. **Same console, test mode.** Build with `python3 tools/build.py --debug` and put an empty file `clocktest.txt` beside `default.xbe`. The log
   should show two "TEST, changed" lines, both undone, then a clock at about 120%, "follows the display" and "right after the correction".
3. **A console with a faster CPU, normal build.** As in 1, or "right after the correction". If its BIOS can patch games for the CPU (Cerbios:
   `AdvCPUSupport`), run once with that on and once with it off.

## Later: crashes and hangs (S01)

**One command:** `python3 tools/owner/test.py crashes` (Windows: `py tools\owner\test.py crashes`). By hand:

Only after the clock tests worked. This build crashes on purpose, to see that the console then writes down why. It doesn't touch anything outside
its folders, but don't give it to anyone.

1. Build it with `python3 tools/build.py --crash-test` (Windows: `py tools/build.py --crash-test`). Keep `default.map` from `build-xbox`: the
   reports can't be read without exactly this one.
2. Copy `default.xbe` over and start it. At **IT WORKS**, hold **White** and press one button from the table.
3. Wait 15 seconds. The light on the front should blink red, or orange for **Up** and **Down**.
4. Hold **L + R + Back + Black**. The console should go to its dashboard. If it doesn't, turn it off and on.
5. Start the program once more and quit with the same four buttons. Then fetch the whole folder `E:\UDATA\47580001\`, before the next test
   overwrites it.

| button | does | first line of the report |
|---|---|---|
| A | writes to a bad address | `access violation (c0000005) at ...: write to 00000004` |
| B | illegal instruction | `illegal instruction (c000001d)` |
| X | divides by zero | `integer divide by zero (c0000094)` |
| Y | uses up the stack | `stack overflow (c00000fd)` |
| Black | `gxb_fatal` | `stopped at ...: test: pool scene is full` |
| Start | calls a bad address | `access violation ... at 00000010` |
| Up | endless loop | after 10 s `[hang] no frame for 10 s`, and `running at` in `test_inner` |
| Down | waits forever | after 10 s the same, without `running at` |
| Left | writes to a bad address with thread switching off | as A, `level 2` |
| Right | the same with the heap destroyed | as A |
| Back | `RtlAssert` | `stopped at ...: assert` |
| L | divides by 0 in the game's part; no crash | none: four lines `divide test` in `boot.log` |

**L** is different: the program goes on, and the light stays as it is. Skip steps 3 and 4, quit with the four buttons and send `boot.log`. It should
say `numbers right, x87 and SSE kept` three times, then how long 1000 divisions took. If the program stops instead, send the folder as for the
others. Let go of **L** before you quit.

**A**, **Up** and **Y** matter most. **Y** is the least certain: if the console just freezes, that's an answer too.

Send back one folder of files per button, `default.map`, and what the light did. To look yourself:

`python3 tools/sym.py crash.log --map default.map`, or `hang.log` for **Up** and **Down**. It should name `test_inner`, `test_middle` and
`test_outer`; for **Y**, `test_deep` again and again.

## Later: memory (S03)

**One command** for each:

| Mac | Windows |
|---|---|
| `python3 tools/owner/test.py memory` | `py tools\owner\test.py memory` |
| `python3 tools/owner/test.py memory-cache` | `py tools\owner\test.py memory-cache` |

By hand:

Only after the first boot worked. Neither test needs game files.

**Test 1: 64 MB.** Use the newest normal build. If you have consoles with 128 MB and with 64 MB, do it on both.

1. Start it and wait 15 seconds at **IT WORKS**. The bottom of the screen should say `RAM 64 MB`, on a 128 MB console too.
2. Quit with **L + R + Back + Black** and send back `boot.log`, with how much memory the console has.

On a 128 MB console the log should have a line `mem: a console with 128 MB; held ... KB above 64 MB`, or `the BIOS keeps to the XBE's 64 MB
flag`. No line should have `(128MB)` or `NOT HELD` in it. On both consoles it should say `mem: arenas: ... in one piece` (`two pieces` is
fine, but tell us), and `python3 tools/ledger.py report boot.log` compares its `[mem]` lines with the budget.

**Test 2: how the graphics chip sees memory.** One run on one console is enough to start with; a second console is better.

1. Build it: `GXB_CACHE_TEST=1 python3 tools/build.py`. On Windows, in PowerShell: `$env:GXB_CACHE_TEST=1; py tools/build.py`, and afterwards
   `Remove-Item Env:GXB_CACHE_TEST`.
2. Copy `default.xbe` over and start it. After the five steps, colored squares flicker for some seconds. Wrong colors are fine: finding them is
   the point. Then **IT WORKS** comes back.
3. Quit with **L + R + Back + Black** and send back `boot.log`. If it froze, wait 70 seconds, turn the console off and on, and send the whole
   folder `E:\UDATA\47580001\`.
4. Build again without the option before the next test.

The log should have seven `[cache]` lines between `start` and `done`. `docs/memory.md`, "Cache modes", says what each result decides. After them come the `[string]` lines, up to
`[string] done`: how long copies, fills and comparisons take. `docs/performance.md`, "Copies and fills", says what each of those decides.

## Later: the game files, with a made-up pack (S05)

**One command:** `python3 tools/owner/test.py made-up-pack` (Windows: `py tools\owner\test.py made-up-pack`). By hand:

Only after the first boot worked. The pack is made by a script and has no game data. It needs [Rust](https://rustup.rs).

1. In the folder `prep`: `cargo run -p gxfixture -- --size stage ../made-up`. It writes `GALAXY.GXP` in the folder `made-up`.
2. Copy that file beside `default.xbe` (newest normal build) on the Xbox.
3. Hold **L + R + Y** while the program starts, until it says it checks the game files. Then wait for **IT WORKS** and quit as usual.
4. Send back `boot.log`, and say which hard drive is in the console. Then delete `GALAXY.GXP` from the Xbox: it isn't the game.

## Later: the graphics test (G03)

**One command:** `python3 tools/owner/test.py graphics` (Windows: `py tools\owner\test.py graphics`). By hand:

Only after the first boot worked. It draws fifteen test pages made by code and needs no game files.

1. Build it: `GXB_GFX_TEST=1 python3 tools/build.py`. On Windows, in PowerShell: `$env:GXB_GFX_TEST=1; py tools/build.py`, and afterwards
   `Remove-Item Env:GXB_GFX_TEST`.
2. Copy `default.xbe` over and start it. Page 1 shows a brick ring that should turn smoothly for 20 seconds, with no holes, flicker or
   tearing. Its last line should end in `TILES OK`.
3. The other pages turn every 10 seconds. **A** or right is next, left is back; turning one by hand stops the automatic turning. Take a photo
   of each page. In every cell the left and right half should look the same. On the page DEPTH, STENCIL, ALPHA, **DEPTH READ** may differ: either answer helps.
   **PASS COUNTS** and **FAIL COUNTS** tell which way the chip counts shadows.
   On the page BENT PICTURES, FUR, **BEND FAR** may be shifted a little: take a close photo of it.
   On the page VISIBILITY COUNTS, left and right must be alike and nothing may flicker: sun glare and the star pointer hang on it. Take a photo.
   On the page WATER, CONTOUR has one bright stripe, the squares behind the water sway, and nothing is torn or black. Write down the frame
   time in its last line.
4. Quit with **L + R + Back + Black** and send back `boot.log` and the photos. The log has one practice hang report at frame 3: that isn't a
   real hang.
5. If the picture freezes, wait 70 seconds, turn the console off and on, and send `hang.log` too.
6. If GPU ERROR appears, wait 10 seconds, hold **L + R + Back + Black**, and send `boot.log` and `hang.log`. `hang.log` can also be there without
   a freeze: its lines with `[chip]` are notes about the graphics chip.
7. Build again without the option before the next test.

`python3 tests/nv2a/run.py --pictures DIR` saves the pages as they should look.

## Later: controllers (I01)

**One command:** `python3 tools/owner/test.py controllers` (Windows: `py tools\owner\test.py controllers`). By hand:

Only after the first boot worked. Use the newest normal build; it needs no game files. If you have them, try a Duke, an S and a third-party pad.

1. With nothing touched, the screen should say **IT WORKS** and show no button names or stick numbers. Numbers at rest mean the dead zone is
   too small.
2. Press every button. Each should be named, and only that one. Push both sticks all the way around: they should reach 100.
3. Hold **X**. The pad rumbles, and stops when you let go.
4. Plug and unplug in all four ports, also while **X** rumbles, and once with a pad already in at power-on. Watch for a hitch.
5. Hold **L + R + Back + Black**. The dashboard should come up with no motor left running.
6. Send back `boot.log` and which pads you used.

## Later: video modes (S08)

**One command:** `python3 tools/owner/test.py video-modes` (Windows: `py tools\owner\test.py video-modes`). By hand:

Only after the first boot worked. Use the newest normal build; it needs no game files.

1. Start it with your usual dashboard settings. The loading screen should look as before, and `boot.log` should have a line
   `video: 640x480p 60 Hz` (or `480i`).
2. Do the same with 480p turned off in the dashboard, and once with widescreen turned on.
3. If you have a PAL console, do it with 50 Hz set: the line should say `480i 50 Hz`.
4. Send back each `boot.log`, named after the setting, and say if the picture was missing, cut off or stretched.

## Later: the game's start (S06)

**One command:** `python3 tools/owner/test.py game-start` (Windows: `py tools\owner\test.py game-start`). By hand:

Only after the first boot and the made-up pack (S05) worked. The pack has made-up shapes instead of the game's, so the pictures will look
odd: this shows how far the game's own code gets. In our simulation it gets to the file select.

1. Build it: `GXB_START_GAME=1 python3 tools/build.py`. On Windows, in PowerShell: `$env:GXB_START_GAME=1; py tools/build.py`, and
   afterwards `Remove-Item Env:GXB_START_GAME`.
2. Copy `default.xbe` and the made-up `GALAXY.GXP` from S05's test into the same folder, and start it.
3. Make the made-up pack again if it is older than this build. Wait 30 seconds, press **A + B** together for the title screen, and wait another
   60 seconds. Take a photo of anything on the screen. There is no sound yet.
4. Send back the whole folder `E:\UDATA\47580001\` and `default.map`. Good signs in `boot.log`: a `[dvd]` line with the number of files,
   many `[load]` lines, and `frame: the game's first picture`.
5. Build again without the option before the next test.

## Later: saves (S07)

**One command:** `python3 tools/owner/test.py saves` (Windows: `py tools\owner\test.py saves`). By hand:

This needs the game running far enough to save, so not yet. It is written down here so it isn't forgotten. Use a console whose E: drive
has nothing on it that you'd miss.

1. Save, quit and start again: the progress is there. Send `boot.log`: its `[save]` lines have the times.
2. Pull the power while "Saving" is on the screen, about ten times at different moments. Each time the last save or the new one must load.
3. In the dashboard, Galaxy-Box shows up with its picture, and so does the save. Delete its save there: the game then starts fresh.
4. Fill E: until less than 384 KB is free and start without a save. A message says the drive is full, and both answers work.
5. With the game off, change one byte past 4096 in the newest `GameData.bin` over FTP. On the next start a message says, once, that the
   newest save was damaged.
6. Read every message about saves: the text fits its window, and none mentions the Wii.

## Later: options (U02, U03)

**One command:** `python3 tools/owner/test.py options` (Windows: `py tools\owner\test.py options`). By hand:

Only after the first boot and the controller test (I01) worked. Use the newest normal build; it needs no game files.

1. At **IT WORKS**, press **Back** and let go. The options screen should come up, with all its text on the TV.
2. Set **Rumble** to 50%, press **B**, then hold **X**: the rumble should be weaker. Restart, press **Back**: it should still say 50%.
3. Over FTP, open `E:\UDATA\47580001\settings.ini`, change the rumble line to `rumble = banana`, and restart. It should say that the settings were
   repaired. Send back `boot.log`.
4. Change a value, close the screen and pull the power at once. The next start should have the old or the new value, nothing else.

## Later: the profiler (O05)

**One command:** `python3 tools/owner/test.py profiler` (Windows: `py tools\owner\test.py profiler`). By hand:

Only when the game itself runs with the real files.

1. Build with `GXB_DEVELOPER=1 python3 tools/build.py`. Copy `build-xbox/default.xbe` to the console and keep `build-xbox/default.map` from the
   same build.
2. Put a text file `prof.txt` beside `default.xbe` with `20 60` in it: wait 20 seconds, then take samples for 60. For a stage, choose the wait so
   that you are playing by then.
3. Start the game and play until the time is over. `boot.log` then has `[prof] sampling for 60 s` and `[prof] done: ...`. Expect close to 60,000
   samples.
4. Fetch `E:\UDATA\47580001\prof.bin` and run `python3 tools/prof.py prof.bin --map default.map`.
5. It should name 50 functions under "The game's own thread (main)". Send the whole output, above all a line with DOUBT or LOST, the "not seen"
   time and the sampler's share.
6. Play the same place once without `prof.txt` and compare the frame rate. The difference is what the profiler costs. Delete `prof.txt` afterwards.

## Later: a stage twice (G16)

**One command:** `python3 tools/owner/test.py stage-twice` (Windows: `py tools\owner\test.py stage-twice`). By hand:

Only when the game itself runs with the real files. Play a stage for more than a minute, start the console again and play the same stage.
`boot.log` of the second time should say `[shaders] list N` with N above 0, and the first seconds should be as smooth as before or smoother. Send both logs.

## Later: sound (A01, A02)

**One command:** `python3 tools/owner/test.py sound` (Windows: `py tools\owner\test.py sound`). By hand:

Only after the first boot worked. Needs no game files. Turn the TV down first. Build with `GXB_SOUND_TEST=1` and go through the seven pages in
[audio.md](audio.md#the-sound-test). Send back what you heard on each page, and `boot.log`.

With the real game files, later (A03, A04, A05), also do the steps for streams, samples, reverb and the Remote in [audio.md](audio.md#tests): write down the line `[audio] waves:` for each
galaxy, play a stage twice and listen for effects that come late the first time, and turn Music, Effects and Remote sounds to 0% in the options.
The line `[audio] reverb:` with its `step_us` matters most: nobody knows yet what the echo costs.
