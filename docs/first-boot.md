# First boot on a console (F02, owner step)

About 10 minutes. You need an Xbox that runs homebrew from its hard drive, on the same network as your computer, and one controller.
No game files are needed. The program writes only to its own folders and doesn't touch other games or settings.

## 1. Get the program

**Download it:** on GitHub open this repo, **Actions**, **CI**, the newest green run on `dev`. Under **Artifacts** click
`galaxy-box-xbe`. Unzip it. You need `default.xbe`; keep `default.map` beside it on your computer.

**Or build it** in a terminal, in the repo folder:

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
