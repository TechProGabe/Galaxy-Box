# First boot on a console (F02, owner step)

About 10 minutes. You need an Xbox that runs homebrew from its hard drive, on the same network as your computer, and one controller.
No game files are needed. The program writes only to its own folders and doesn't touch other games or settings.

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

If it isn't there, look for `boot.log` beside `default.xbe`. If you started the program twice, also send `boot_prev.log` from the same
folder: that's the run before. The log has no personal data: build, kernel version, memory, video mode and button presses.

Send the log with these answers:

1. Did you see **IT WORKS**? If not, what was the last thing on screen? A photo is fine.
2. How long did ten fills take?
3. Did every button show the right name, and did quitting work?
4. Which console (version if you know it), modchip or softmod, RAM or CPU upgrades, and which video cable?

## Later: the clock (S02)

Only after the first boot worked. Use the newest green run on `dev` for tests 1 and 3. For each: start it, wait 15 seconds at the last screen, quit
with **L + R + Back + Black**, and send back `boot.log`.

1. **Normal console, normal build.** The log should say that the clock "agrees with the display" and end the code check with "no changes". The bar
   fills once every 10 seconds by a watch.
2. **Same console, test mode.** Build with `python3 tools/build.py --debug` and put an empty file `clocktest.txt` beside `default.xbe`. The log
   should show two "TEST, changed" lines, both undone, then a clock at about 120%, "follows the display" and "right after the correction".
3. **A console with a faster CPU, normal build.** As in 1, or "right after the correction". If its BIOS can patch games for the CPU (Cerbios:
   `AdvCPUSupport`), run once with that on and once with it off.
