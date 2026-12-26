"""The tests on a console, in the order of docs/first-boot.md: which build, what to do, and which lines the log should have.

A new test is one entry here and its steps in docs/first-boot.md. tests/tools/test_owner.py compares the two, and looks for every `source` in src/.
"""
import re
from dataclasses import dataclass, field

WANT, BAD, INFO = "want", "bad", "info"


@dataclass
class Line:
    """Something to look for in a log. A person reads `found` or `missing`; {1} is what the pattern's first group matched, {n} how often."""
    kind: str
    pattern: str
    found: str
    missing: str = ""
    source: str = ""      # words of the pattern as they stand in src/, so that a change there is noticed
    least: int = 1
    file: str = "boot.log"
    runs: tuple = ()      # only for these runs

    def look(self, text):
        """(kind for the report, sentence), or None when there's nothing to say."""
        matches = list(re.finditer(self.pattern, text, re.M))
        enough = len(matches) >= self.least
        sentence = self.found if enough else self.missing
        for number, group in enumerate(matches[-1].groups() if matches else (), 1):
            sentence = sentence.replace(f"{{{number}}}", group or "")
        sentence = sentence.replace("{n}", str(len(matches)))
        if self.kind == BAD:
            return ("BAD", sentence) if matches else None
        if self.kind == INFO:
            return ("note", sentence) if sentence else None
        return ("good" if enough else "MISSING", sentence)


@dataclass
class Test:
    key: str
    title: str            # the heading in docs/first-boot.md, or its beginning
    sentence: str
    steps: tuple          # what the person does, on the console
    questions: tuple = ()
    lines: tuple = ()
    env: str = ""         # the build's variable
    options: tuple = ()   # of tools/build.py
    runs: tuple = ()      # names of the runs, when there are several and each has its own logs
    files: dict = field(default_factory=dict)   # beside default.xbe: {name: text}
    pack: bool = False    # needs the made-up GALAXY.GXP
    game: bool = False    # needs the real game files, already on the console
    photos: bool = False
    saves: bool = False   # the saved game goes into the zip
    also: tuple = ()      # more files of the log folder
    ledger: bool = False  # compare the memory with the ledger
    ends: bool = True     # the log should show the usual start and end
    after: str = ""       # said when everything is collected


START = (
    Line(WANT, r"boot steps done", "The program got through its start steps.", "The program didn't get to the end of its start steps.", "boot steps done"),
    Line(WANT, r"quit: L \+ R \+ Back \+ Black", "It was quit with the four buttons.",
         "It doesn't say that you quit with L + R + Back + Black, so the last lines may be missing.", "L + R + Back + Black"),
)
TROUBLE = (
    Line(BAD, r"\[crash\] (?!raw|end)(.{0,90})", "The program crashed: {1}", source="[crash] %s"),
    Line(BAD, r"\[hang\] no frame for (\d+) s", "The program stood still for {1} seconds.", source="[hang] no frame for %u s"),
    Line(BAD, r"\[box\] (?:hung|crashed) after", "The run before this one ended with a crash or a freeze."),
)
QUIT = "Hold L + R + Back + Black together to go back to the dashboard."
FROZEN = "If it freezes, wait 70 seconds, then turn the console off and on. The logs are still useful."


def crash(first, name=True):
    return (Line(WANT, first, "crash.log begins as it should: {1}", "crash.log doesn't have the expected first line.", file="crash.log"),
            *((Line(WANT, r"test_inner", "The report names the function test_inner.", "The report doesn't name the function test_inner.",
                    "test_inner", file="crash-names.txt"),) if name else ()))


def for_run(run, lines):
    return tuple(Line(**{**line.__dict__, "runs": (run,)}) for line in lines)


CRASHES = (
    *for_run("A", crash(r"\[crash\] (access violation \(c0000005\) at .*write to 00000004)")),
    *for_run("B", crash(r"\[crash\] (illegal instruction \(c000001d\).*)")),
    *for_run("X", crash(r"\[crash\] (integer divide by zero \(c0000094\).*)")),
    *for_run("Y", crash(r"\[crash\] (stack overflow \(c00000fd\).*)", False)),
    *for_run("Black", crash(r"\[crash\] (stopped at .*pool scene is full.*)")),
    *for_run("Start", crash(r"\[crash\] (access violation .*at 00000010.*)")),
    *for_run("Left", crash(r"\[crash\] (access violation \(c0000005\) at .*write to 00000004)")),
    *for_run("Right", crash(r"\[crash\] (access violation \(c0000005\) at .*write to 00000004)")),
    *for_run("Back", crash(r"\[crash\] (stopped at .*assert.*)", False)),
    *for_run("Up", (Line(WANT, r"\[hang\] (no frame for \d+ s)", "hang.log has the freeze: {1}.", "hang.log doesn't have the freeze.", "[hang] no frame", file="hang.log"),
                    Line(WANT, r"\[hang\] running at", "hang.log says where it was running.", "hang.log doesn't say where it was running.", "[hang] running at", file="hang.log"))),
    *for_run("Down", (Line(WANT, r"\[hang\] (no frame for \d+ s)", "hang.log has the freeze: {1}.", "hang.log doesn't have the freeze.", "[hang] no frame", file="hang.log"),)),
    *for_run("L", (Line(WANT, r"divide test \d: numbers right, x87 and SSE kept", "The division test was right {n} times.",
                        "The division test should be right three times, and it is not.", "divide test %d: numbers", least=3),
                   Line(WANT, r"divide test: (1000 divisions by 0 in \d+ us)", "It timed {1}.", "The line with the time of 1000 divisions isn't there.", "divide test: 1000 divisions by 0"),
                   Line(BAD, r"divide test \d.*(WRONG|LOST)", "A division gave something {1}."))),
)

VIDEO = Line(INFO, r"video: (640x\S+ \d+ Hz)", "The picture was {1}.", "The log doesn't name a video mode.", "video: 640x")
CLOCK_GOOD = (
    Line(WANT, r"clock: agrees with the display", "The clock agrees with the display.", "The log doesn't say that the clock agrees with the display.", "clock: agrees with the display"),
    Line(WANT, r"code: compared \d+ KB with the file: no changes", "The BIOS changed nothing in the program.", "The code check doesn't say \"no changes\".", "no changes"),
)
FIRST_PICTURE = Line(WANT, r"frame: the game's first picture", "The game showed its first picture.", "The game never showed a picture.", "frame: the game's first picture")

TESTS = (
    Test("first-boot", "First boot on a console", "Does the program start at all? About 10 minutes.",
         ("Start Galaxy-Box from the dashboard. You should see GALAXY-BOX, a green bar, five short steps, then IT WORKS. PRESS ANY BUTTON.",
          "Time ten fills of the bar with a watch.",
          "Press every button. Its name shows while you hold it.",
          "Unplug the controller and plug it in again.", QUIT, FROZEN),
         ("Did you see IT WORKS? If not, what was the last thing on the screen?", "How many seconds did ten fills of the bar take? (100 is right)",
          "Did every button show the right name?", "Did L + R + Back + Black go back to the dashboard?",
          "Which console, which modchip or softmod, any RAM or CPU upgrade, and which video cable?"),
         (*START, VIDEO, Line(INFO, r"clock: 600 frames in (\d+) ms", "600 pictures took {1} ms by the console's clock. About 10,010 is right for 60 Hz.", source="clock: 600 frames in"))),

    Test("clock", "Later: the clock (S02)", "Does the console's clock run at the right speed?",
         ("Start it and wait 15 seconds at IT WORKS.", "Time one fill of the bar with a watch.", QUIT,
          "Only if you have a console with a faster CPU: do the same there, once with the BIOS's patch for it on and once with it off."),
         ("How many seconds did one fill of the bar take? (10 is right)", "Which console was it? If its CPU is faster: how fast, and which BIOS?"),
         (*START, *for_run("normal", CLOCK_GOOD),
          *(Line(INFO, r"clock: (right after the correction|agrees with the display)", "The clock: {1}.", "The clock doesn't agree with the display.", runs=(run,))
            for run in ("faster-cpu-patch-on", "faster-cpu-patch-off"))),
         runs=("normal", "faster-cpu-patch-on", "faster-cpu-patch-off")),

    Test("clock-check", "Later: the clock (S02)", "Does the program notice a wrong clock and changed code? It makes both wrong on purpose.",
         ("Start it and wait 25 seconds at IT WORKS.", QUIT), (),
         (*START,
          Line(WANT, r"code: TEST, changed", "Two places in the code were changed on purpose.", "The two changes on purpose aren't there. Is clocktest.txt beside default.xbe?", "code: TEST, changed", least=2),
          Line(WANT, r"with the file: repaired", "Both were undone.", "The log doesn't say that the changes were undone.", "repaired"),
          Line(WANT, r"follows the display", "The wrong clock was noticed.", "The wrong clock wasn't noticed.", "follows the display"),
          Line(WANT, r"right after the correction", "The clock was right after the correction.", "The clock wasn't right after the correction.", "right after the correction")),
         options=("--debug",), files={"clocktest.txt": ""}),

    Test("crashes", "Later: crashes and hangs (S01)", "Does the console write down why it crashed? This build crashes on purpose. Don't give it to anyone.",
         ("Start it. At IT WORKS hold White and press ONE of these buttons: A, B, X, Y, Black, Start, Up, Down, Left, Right, Back, L. A, Up and Y matter most.",
          "Wait 15 seconds. The light on the front should blink red, or orange for Up and Down. (For L nothing happens to the light.)",
          "Hold L + R + Back + Black. If the console doesn't go to its dashboard, turn it off and on.",
          "Start the program once more and quit with the same four buttons. (Not for L.)",
          "Then come back here before the next button, because the next one overwrites the logs."),
         ("For each button: what did the light do, and did the console go back to its dashboard?",), CRASHES,
         options=("--crash-test",), runs=("A", "Up", "Y", "B", "X", "Black", "Start", "Down", "Left", "Right", "Back", "L"), ends=False),

    Test("memory", "Later: memory (S03)", "Does the program keep to 64 MB?",
         ("Start it and wait 15 seconds at IT WORKS. The bottom of the screen should say RAM 64 MB, on a console with 128 MB too.", QUIT,
          "If you have consoles with 64 MB and with 128 MB, do it on both."),
         ("What did the bottom of the screen say after RAM?", "How much memory does the console have?"),
         (*START, Line(INFO, r"mem: (a console with \d+ MB[^\r\n]{0,80})", "Memory: {1}.", source="mem: a console with"),
          Line(WANT, r"mem: arenas: .* in (one piece|two pieces)", "The game's memory is in {1}.", "The game's memory isn't there.", "mem: arenas: MEM1"),
          Line(BAD, r"\(128MB\)|NOT HELD", "The memory above 64 MB isn't kept away from the program.", source="IS NOT HELD")),
         runs=("64-mb", "128-mb"), ledger=True),

    Test("memory-cache", "Later: memory (S03)", "How does the graphics chip see memory? One run is enough.",
         ("Start it. After the five steps colored squares flicker for some seconds. Wrong colors are fine: finding them is the point.",
          "Wait until IT WORKS comes back.", QUIT, FROZEN),
         ("Did IT WORKS come back after the squares?",),
         (*START, Line(WANT, r"\[cache\] mode=", "It measured {n} ways to use memory.", "There are no measurements in the log.", "[cache] mode="),
          Line(WANT, r"\[cache\] done", "The measurement ran to its end.", "The measurement didn't get to its end.", "[cache] done")),
         env="GXB_CACHE_TEST"),

    Test("made-up-pack", "Later: the game files, with a made-up pack (S05)", "Can the program read a game file from the console's drive? The file is made up.",
         ("Hold L + R + Y while the program starts, until it says that it checks the game files.", "Wait for IT WORKS.", QUIT,
          "Then delete GALAXY.GXP from the folder Galaxy-Box on the Xbox, if you don't do the test game-start next. It isn't the game."),
         ("Did it say that it checks the game files?", "Which hard drive is in the console?"),
         (*START, Line(WANT, r"\[pack\] (\d+ MiB in \d+ parts, \d+ files)", "It found the file: {1}.", "It didn't find the file.", "MiB in %u parts"),
          Line(BAD, r"\[pack\] (P\d\d[^\r\n]{0,80})", "There was a problem with the file: {1}.", source="[pack] P%02d")),
         pack=True),

    Test("graphics", "Later: the graphics test (G03)", "Does the graphics chip draw what we think? Pages of small pictures to photograph.",
         ("Start it. Page 1 shows a brick ring that should turn smoothly for 20 seconds, with no holes, flicker or tearing. Its last line should end in TILES OK.",
          "The other pages turn every 10 seconds. A or right is next, left is back.",
          "Take a photo of every page, in their order. In every cell the left and the right half should look the same.",
          "On the page WATER write down the frame time in its last line. On BENT PICTURES, FUR take a close photo of BEND FAR.", QUIT, FROZEN),
         ("Did the ring on page 1 turn smoothly, without holes, flicker or tearing?", "Did its last line end in TILES OK?",
          "In which cells did the left and the right half look different? (page and cell)", "Did anything flicker on VISIBILITY COUNTS?",
          "What frame time did WATER show, and was anything torn or black there?"),
         (Line(WANT, r"test: page 1, ", "The test pages started.", "The test pages never started.", "test: page %u, %s"),
          Line(INFO, r"test: page (\d+), ", "It turned pages {n} times, the last one was page {1}.", source="test: page %u, %s"),
          Line(BAD, r"NOT TILED", "The picture memory isn't set up for speed (NOT TILED).", source="NOT TILED"), START[1]),
         env="GXB_GFX_TEST", photos=True),

    Test("controllers", "Later: controllers (I01)", "Do all controllers, sticks and the rumble work?",
         ("With nothing touched, the screen should say IT WORKS and show no button names or stick numbers.",
          "Press every button: each should be named, and only that one. Push both sticks all the way around: they should reach 100.",
          "Hold X. The pad rumbles, and stops when you let go.",
          "Plug and unplug in all four ports, also while X rumbles, and once with a pad already in when you turn the console on.", QUIT),
         ("Were there numbers on the screen with nothing touched?", "Was every button named right, and did both sticks reach 100?",
          "Did the rumble start and stop with X, and was no motor left running at the end?", "Did the picture stop for a moment when you plugged a pad in?",
          "Which pads did you use?"),
         (*START, Line(WANT, r"pad \d: ", "The log saw controllers come and go {n} times.", "The log has no line about a controller.", "pad %d: %s"))),

    Test("video-modes", "Later: video modes (S08)", "Is the picture right with each video setting of the dashboard?",
         ("Set the dashboard as below, start the program, look at the picture, and quit with L + R + Back + Black.",
          "Settings: as you always have it; 480p turned off; widescreen turned on; and on a PAL console 50 Hz.",
          "Come back here after each, because the next one overwrites the log."),
         ("For each setting: was the picture missing, cut off or stretched?",),
         (*START, Line(WANT, r"video: (640x\S+ \d+ Hz)", "The picture was {1}.", "The log doesn't name a video mode.", "video: 640x"),
          Line(BAD, r"video: (no 640x480 mode|CreateDevice failed.*)", "There was no picture: {1}.", source="video: CreateDevice failed")),
         runs=("usual", "480p-off", "widescreen", "pal-50-hz")),

    Test("game-start", "Later: the game's start (S06)", "How far does the game's own code get, with a made-up pack?",
         ("Start it. Wait 30 seconds and press A + B together for the title screen. The pictures look odd, because the shapes are made up.",
          "Wait another 60 seconds. Take a photo of anything on the screen.", FROZEN),
         ("What did you see, and how far did it get?", "Did you hear anything?"),
         (Line(WANT, r"starting the game", "The game's code was started.", "The game's code was never started.", "starting the game"),
          Line(WANT, r"\[dvd\] (\d+) files", "It found {1} files.", "It found no files.", "[dvd] %u files"),
          Line(WANT, r"\[load\] ", "It loaded {n} times from the drive.", "It loaded nothing.", "[load] %s"), FIRST_PICTURE),
         env="GXB_START_GAME", pack=True, photos=True),

    Test("saves", "Later: saves (S07)", "Are saved games safe, also when the power goes? Not yet: the game must run far enough to save.",
         ("Use a console whose drive E: has nothing on it that you'd miss.", "Save, quit and start again: the progress is there.",
          "Pull the power while \"Saving\" is on the screen, about ten times at different moments. Each time the last save or the new one must load.",
          "The other steps are in docs/first-boot.md, \"Later: saves\"."),
         ("Was the progress there after a restart?", "Each time the power went: did the last save or the new one load?",
          "Did Galaxy-Box show up in the dashboard with its picture, and could you delete its save there?", "Which messages about saves did you see, and did their text fit?"),
         (Line(WANT, r"\[save\] copies: (.{0,120})", "The saves at the start: {1}", "The log says nothing about saved games.", "[save] copies:"),
          Line(BAD, r"\[save\] (can't [^\r\n]{0,80})", "Saving had a problem: {1}.", source="[save] can't")),
         env="GXB_START_GAME", game=True, saves=True),

    Test("options", "Later: options (U02, U03)", "Does the options screen work, and does it keep what you set?",
         ("At IT WORKS press Back and let go. The options screen should come up, with all its text on the TV.",
          "Set Rumble to 50%, press B, then hold X: the rumble should be weaker. Restart and press Back: it should still say 50%.",
          "With an FTP program change the rumble line in E:\\UDATA\\47580001\\settings.ini to: rumble = banana. Restart. It should say that the settings were repaired.",
          "Come back here now, before the next step.",
          "Then change a value, close the screen and pull the power at once. The next start should have the old or the new value, nothing else."),
         ("Was all the text of the options screen on the TV?", "Was the rumble weaker at 50%, and still 50% after a restart?", "Did it say that the settings were repaired?",
          "After pulling the power: was the value the old one or the new one?"),
         (START[0], Line(WANT, r"\[settings\] bad value for rumble", "It noticed the wrong word in settings.ini.", "It didn't notice a wrong word in settings.ini.", "[settings] bad value for"),
          Line(WANT, r"\[settings\] loaded", "It read the settings.", "It didn't read the settings.", "[settings] loaded")),
         also=("settings.ini", "settings.bad.ini")),

    Test("profiler", "Later: the profiler (O05)", "Where does the time go in a stage?",
         ("Start the game and play until 80 seconds have passed since the start. It measures from second 20 to second 80, so be in a stage by then.",
          "Afterwards delete prof.txt from the folder Galaxy-Box on the Xbox. Play the same place once more without it."),
         ("Which stage did you play?", "Was the game slower with the measurement than without it?"),
         (Line(WANT, r"\[prof\] sampling for (\d+) s", "It measured for {1} seconds.", "It didn't measure. Is prof.txt beside default.xbe?", "[prof] sampling for"),
          Line(WANT, r"\[prof\] done: (\d+) samples", "It has {1} samples. About 60,000 is right.", "The measurement didn't get to its end.", "[prof] done:")),
         env="GXB_DEVELOPER", game=True, files={"prof.txt": "20 60\n"}, also=("prof.bin",)),

    Test("stage-twice", "Later: a stage twice (G16)", "Is a stage smoother when it is played the second time?",
         ("Play a stage for more than a minute. Quit, and come back here.", "Start the console again and play the same stage. Come back here again."),
         ("Which stage was it?", "Were the first seconds smoother the second time, the same, or worse?"),
         (Line(WANT, r"\[shaders\] list ([1-9]\d*)", "The second time it had a list of {1}.", "The second time it had no list from the first.", "[shaders] list", runs=("second",)),
          FIRST_PICTURE),
         env="GXB_START_GAME", game=True, runs=("first", "second")),

    Test("sound", "Later: sound (A01, A02)", "Does the sound chip play what we think? Seven pages of sounds made by the program.",
         ("Turn the TV down first. Start it. After the start steps page 1 plays. A or right is the next page, left is back.",
          "Page 1: one steady tone, equally loud left and right. Page 2: rises smoothly over six octaves. Page 3: wanders from left to right.",
          "Page 4: a bright knock that turns into the steady tone. Page 5: a running chord; MISSING and STUCK stay 0.",
          "Page 6: a beep every second. Is it high, or low? Page 7: wait 15 seconds.", QUIT),
         ("Page 1: one steady tone, equally loud on both sides?", "Page 2: smooth, without steps?", "Page 3: from left to right, about equally loud?",
          "Page 4: did you hear clicks?", "Page 5: did MISSING and STUCK stay 0?", "Page 6: were the beeps high, or low, or first low and then high?"),
         (Line(WANT, r"audio: open in \d+ ms: (\d+) voices", "The sound chip started with {1} voices.", "The sound chip didn't start.", "audio: open in"),
          Line(BAD, r"audio: ([^\r\n]{0,80}No sound)", "There was no sound: {1}.", source="No sound"),
          Line(WANT, r"\[sound\] voices=64", "Page 7 measured what 64 voices cost.", "Page 7 wasn't open long enough to measure 64 voices.", "[sound] voices=%d"), START[1]),
         env="GXB_SOUND_TEST"),
)
BY_KEY = {test.key: test for test in TESTS}
