#!/usr/bin/env python3
"""The tests on a real console, one command each. On Windows: py tools/owner/test.py ...

    python3 tools/owner/test.py               lists the tests, and which are done
    python3 tools/owner/test.py graphics      makes the right build, says what to do, and packs what came back

Run the same command again after the test on the console: it takes the logs and makes one zip to send back. Everything stays in
build-owner/<test>/, also the default.map of the build, without which no report can be read.

    --collect FOLDER   take the logs from this folder, if you fetched them with an FTP program
    --run NAME         which run the logs are from, for tests with several
    --photos FOLDER    take the photos from there
    --program FOLDER   use this default.xbe and default.map and don't build, for example a download from GitHub
    --again            start this test over with a new build. The old results are kept beside it

docs/first-boot.md has every test with all of its steps.
"""
import sys

if sys.version_info < (3, 10):
    sys.exit("This needs Python 3.10 or newer. Get it from python.org")

import argparse  # noqa: E402
import contextlib  # noqa: E402
import hashlib  # noqa: E402
import io  # noqa: E402
import json  # noqa: E402
import os  # noqa: E402
import shutil  # noqa: E402
import subprocess  # noqa: E402
import tempfile  # noqa: E402
import time  # noqa: E402
import zipfile  # noqa: E402
from pathlib import Path  # noqa: E402

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]
sys.path[:0] = [str(HERE), str(REPO / "tools")]
import catalog  # noqa: E402
import deploy  # noqa: E402
import private  # noqa: E402

OUT = REPO / "build-owner"
OLDER = ("boot_prev.log", *(f"boot_{n}.log" for n in range(2, 9)))  # the starts before, the last one first (src/hw/log.cpp)
LOGS = ("boot.log", *OLDER, "crash.log", "hang.log", "blackbox.txt")
PHOTOS = (".jpg", ".jpeg", ".png", ".heic", ".heif")
FILMS = (".mov", ".mp4", ".m4v", ".avi", ".3gp")
SAVE_FOLDER = "42E8D9C1B38C"
LARGEST = 64 * 1024 * 1024  # nothing that the program writes is near this


class Stop(Exception):
    """One plain sentence for the person."""


def command(rest, windows=os.name == "nt"):
    """A command as this person types it."""
    return ("py " + rest.replace("/", "\\")) if windows else "python3 " + rest


def digest(path):
    value = hashlib.sha256()
    with path.open("rb") as file:
        for block in iter(lambda: file.read(1 << 20), b""):
            value.update(block)
    return value.hexdigest()


def say(text=""):
    print(text, flush=True)


# ---- getting ready -------------------------------------------------------------------------------------------------

def missing(test, repo=REPO):
    """What has to be there before a build: [(sentence, command that brings it, or None)]."""
    import setup
    found = []
    try:
        pins = setup.load_pins()
        if any(not setup.tool_dir(pins, name).exists() for name in ("llvm", "rxdk", "dotnet", "sdk", "cmake", "ninja")):
            found.append(("The tools that make the program aren't on this computer yet (about 1 GB, once).", ["tools/setup.py"]))
    except setup.SetupError as error:
        found.append((str(error), None))
    if not shutil.which("git"):
        found.append(("Git is missing. Get it from git-scm.com, then open a new terminal.", None))
    if test.pack and not shutil.which("cargo"):
        found.append(("Rust is missing: it makes the made-up game file. Get it from rustup.rs, then open a new terminal.", None))
    if not (repo / "third_party" / "petari").exists():
        found.append(("The game's source code isn't fetched yet.", ["tools/petari.py", "sync"]))
    return found


def run(arguments, env=None, cwd=REPO):
    if subprocess.run([str(word) for word in arguments], cwd=cwd, env=env).returncode:
        raise Stop("That didn't work. Send everything from this window, it says why")


def git(*arguments):
    result = subprocess.run(["git", *arguments], cwd=REPO, capture_output=True, encoding="utf-8", errors="replace")
    return result.stdout.strip() if result.returncode == 0 else ""


def build(test):
    """Makes the build of this test. Returns the folder with default.xbe and default.map."""
    env = {name: value for name, value in os.environ.items() if not name.startswith("GXB_") or name == "GXB_CACHE"}
    if test.env:
        env[test.env] = "1"
    run([sys.executable, REPO / "tools" / "petari.py", "sync"], env)
    say("Making the program. The first time takes some minutes.")
    run([sys.executable, REPO / "tools" / "build.py", *test.options], env)
    return REPO / "build-xbox"


def made_up_pack(folder):
    say("Making the made-up game file.")
    with tempfile.TemporaryDirectory(dir=folder.parent) as temporary:
        run(["cargo", "run", "--quiet", "--release", "--locked", "-p", "gxfixture", "--", "--size", "stage", temporary], cwd=REPO / "prep")
        for path in Path(temporary).iterdir():
            if deploy.GAME_FILE.search(path.name):  # there is a list for our tests beside them
                shutil.move(path, folder / path.name)


def prepare(test, folder, program=None):
    """Lays out build-owner/<test>/. The folder only gets its name when everything is in it."""
    if program:
        program = Path(program).expanduser()
        for name in ("default.xbe", "default.map"):
            if not (program / name).is_file():
                raise Stop(f"There is no {name} in {program}. Both files of one build are needed")
    else:
        for sentence, words in missing(test):
            say(sentence)
            if not words or not deploy.yes("Shall I get it now?", True):
                raise Stop(f"Do that first, with: {command(' '.join(words))}" if words else "Do that first, then run this command again")
            run([sys.executable, *words])
    source = program or build(test)
    folder.parent.mkdir(parents=True, exist_ok=True)
    new = Path(tempfile.mkdtemp(prefix=f".{test.key}-", dir=folder.parent))
    try:
        to_xbox, keep = new / "to-xbox" / deploy.PROGRAM, new / "keep"
        to_xbox.mkdir(parents=True), keep.mkdir(), (new / "photos").mkdir()
        shutil.copyfile(source / "default.xbe", to_xbox / "default.xbe")
        shutil.copyfile(source / "default.map", keep / "default.map")
        for name, text in test.files.items():
            (to_xbox / name).write_bytes(text.encode("ascii"))
        if test.pack:
            made_up_pack(to_xbox)
        record = {"test": test.key, "made": time.strftime("%Y-%m-%d %H:%M"), "xbe_sha256": digest(to_xbox / "default.xbe"),
                  "map_sha256": digest(keep / "default.map"), "option": test.env or " ".join(test.options) or "none",
                  "commit": "" if program else git("rev-parse", "HEAD"),
                  "changed_source": None if program else bool(git("status", "--porcelain")), "given": bool(program)}
        (keep / "build.json").write_text(json.dumps(record, indent=2) + "\n", encoding="utf-8")
        if folder.exists():
            put_away(folder)
        new.rename(folder)
    except BaseException:
        shutil.rmtree(new, ignore_errors=True)
        raise


def put_away(folder):
    """Results are never thrown away."""
    number = 1
    while (old := folder.with_name(f"{folder.name}-old-{number}")).exists():
        number += 1
    folder.rename(old)
    say(f"The earlier try of this test is kept in {old}")


def explain(test, folder):
    say(f"\nREADY. Everything for this test is in:\n  {folder}\n")
    if test.game:
        say("This test needs the real game files, already beside default.xbe on the Xbox. This program never touches or copies them.\n")
    say("On the console:")
    for number, step in enumerate(test.steps, 1):
        say(f"  {number}. {step}")
    if test.photos:
        say(f"Put your photos in {folder / 'photos'}")
    say()


def copy_to_xbox(folder):
    source = folder / "to-xbox" / deploy.PROGRAM
    settings = deploy.load_settings()
    if settings is None:
        say(f"I can copy it to the Xbox. Or do it yourself with an FTP program: the folder {deploy.PROGRAM} in\n  {source.parent}")
        if not deploy.yes("Shall I copy it?", True):
            return
        settings = deploy.ask_settings()
    try:
        with deploy.Xbox(settings) as xbox:
            if deploy.send(xbox, deploy.files_in(source)):
                say("It is on the Xbox.")
    except deploy.DeployError as error:
        say(f"{error}\nThe folder is ready all the same. Run this command again to try once more, or copy it yourself.")


# ---- what came back ------------------------------------------------------------------------------------------------

def wanted(test):
    """Which files of the log folder this test needs. A saved game only where the test is about saves."""
    names = {*LOGS, *test.also}

    def check(parts):
        if len(parts) == 1:
            return parts[0].lower() in names or (test.saves and parts[0].lower() == "titlemeta.xbx")
        return test.saves and parts[0].upper() == SAVE_FOLDER
    return check


def take_folder(source, target, test):
    """The logs from a folder that the person fetched."""
    if not source.is_dir():
        raise Stop(f"There is no folder {source}")
    below = [path.parent for path in source.glob("**/boot.log") if len(path.relative_to(source).parts) < 6]
    if not (source / "boot.log").exists() and below:
        if len(below) > 1:
            raise Stop(f"There are several boot.log in {source}. Give the folder of one run")
        source = below[0]
    check, got = wanted(test), []
    for path in sorted(source.rglob("*")):
        parts = path.relative_to(source).parts
        if path.is_file() and not path.is_symlink() and check(parts) and path.stat().st_size <= LARGEST:
            place = target.joinpath(*(part.lower() if len(parts) == 1 else part for part in parts))
            place.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(path, place)
            got.append(place)
    if not got:
        raise Stop(f"There are no logs in {source}. It should be the folder 47580001 from the Xbox, with boot.log in it")
    return got


def free_name(folder, name):
    place, number = folder / name, 2
    while place.exists():
        place, number = folder / f"{name}-{number}", number + 1
    return place


def collect(test, folder, label, source=None):
    """Logs of one run into from-xbox/<label>/."""
    place = free_name(folder / "from-xbox", label)
    new = place.with_name("." + place.name)
    shutil.rmtree(new, ignore_errors=True)
    new.mkdir(parents=True)
    try:
        if source:
            take_folder(Path(source).expanduser(), new, test)
        else:
            settings = deploy.load_settings()
            if settings is None:
                say("I can fetch the logs from the Xbox, if it is on and shows its dashboard.")
                answer = input("Press Enter for that. Or, if you fetched the folder E:\\UDATA\\47580001 yourself, drag it into this window and press Enter: ").strip()
                if answer:
                    take_folder(Path(plain_path(answer)).expanduser(), new, test)
                else:
                    settings = deploy.ask_settings()
            if settings is not None:
                say("Fetching the logs from the Xbox:")
                with deploy.Xbox(settings) as xbox:
                    deploy.fetch(xbox, new, wanted(test))
        new.rename(place)
    finally:
        shutil.rmtree(new, ignore_errors=True)
    return place


def plain_path(text, windows=os.name == "nt"):
    """What a terminal writes when a folder is dragged into it."""
    text = text.strip().removeprefix("& ")
    if len(text) > 1 and text[0] == text[-1] and text[0] in "\"'":
        return text[1:-1]
    if windows:
        return text
    out, at = [], 0
    while at < len(text):
        at += text[at] == "\\" and at + 1 < len(text)
        out.append(text[at])
        at += 1
    return "".join(out)


# ---- reading it ----------------------------------------------------------------------------------------------------

def quiet(work, arguments):
    """Runs the main() of one of our tools. (its exit code, everything it printed)"""
    said = io.StringIO()
    with contextlib.redirect_stdout(said), contextlib.redirect_stderr(said):
        try:
            code = work([str(word) for word in arguments])
        except SystemExit as stop:
            code = stop.code if isinstance(stop.code, int) else 1
            if isinstance(stop.code, str):
                print(stop.code)
    return code or 0, said.getvalue()


def run_name(test, place):
    """'A' for the folders A, A-2 and so on."""
    return next((name for name in sorted(test.runs, key=len, reverse=True) if place.name == name or
                 (place.name.startswith(name + "-") and place.name[len(name) + 1:].isdigit())), place.name)


def examine(test, folder, place):
    """What the logs of one run show: [(kind, sentence)], and {name: text} of what our tools made of them."""
    import sym
    rows, made = [], {}
    kept_map = folder / "keep" / "default.map"
    symbols = sym.Map(kept_map.read_text(encoding="utf-8", errors="replace"))
    texts, other, unnamed = {}, set(), set()
    for path in sorted(place.iterdir()):
        if path.name in LOGS and path.is_file():
            texts[path.name] = sym.in_order(path.read_bytes()).decode("utf-8", "replace")
    if "boot.log" not in texts:
        rows.append(("MISSING", "There is no boot.log."))
    for name, text in texts.items():
        if name == "blackbox.txt" or name in OLDER:
            continue
        if not sym.BUILD.search(text):  # the first versions didn't say it
            rows.append(("note", f"{name} doesn't say which build it is from. Its lines are read all the same."))
            unnamed.add(name)
            continue
        problems = sym.check_build(text, symbols)
        if problems:
            other.add(name)
            # A crash or a freeze from long ago stays in the folder until the next one
            old = name != "boot.log" and "boot.log" in texts and "boot.log" not in other
            rows.append(("note", f"{name} is left from an earlier build, so it isn't read here.") if old else
                        ("BAD", f"{name} doesn't belong to this test's build ({problems[0]}). Was the right default.xbe on the Xbox?"))
    if "boot.log" in other:
        fits = [name for name in OLDER if sym.BUILD.search(texts.get(name, "")) and not sym.check_build(texts[name], symbols)]
        if fits:
            rows.append(("note", f"{fits[0]} is from this test's build: other programs of ours were started after it."))
    for name, result in (("crash.log", "crash-names.txt"), ("hang.log", "hang-names.txt"), ("boot.log", "boot-names.txt")):
        text = texts.get(name, "")
        if name not in other | unnamed and ("[crash] " in text or "[hang] " in text):
            made[result] = quiet(sym.main, [place / name, "--map", kept_map])[1]
    if (place / "prof.bin").exists():
        import prof
        code, made["prof.txt"] = quiet(prof.main, [place / "prof.bin", "--map", kept_map])
        rows.append(("good", "The measurement could be read: see prof.txt.") if code == 0 else
                    ("BAD", f"The measurement can't be read: {made['prof.txt'].strip().splitlines()[0] if made['prof.txt'].strip() else 'no reason given'}"))
    if test.ledger and "boot.log" in texts and "boot.log" not in other:
        import ledger
        code, made["memory.txt"] = quiet(ledger.main, ["report", place / "boot.log"])
        rows.append(("good", "The memory is within its budget.") if code == 0 else ("BAD", "The memory isn't within its budget, or can't be compared: see memory.txt."))
    looked = {**{name: text for name, text in texts.items() if name not in other}, **made}
    for line in (*test.lines, *(catalog.TROUBLE if test.ends or test.game else ())):
        if line.runs and run_name(test, place) not in line.runs:
            continue
        if line.file == "boot.log" and "boot.log" not in looked:
            continue  # said above
        result = line.look(looked.get(line.file, ""))
        if result:
            rows.append(result)
    return rows, made


# ---- the zip -------------------------------------------------------------------------------------------------------

def photos_from(source, folder):
    """Copies them into photos/, in the order of their names."""
    source = Path(source).expanduser()
    if not source.is_dir():
        raise Stop(f"There is no folder {source}")
    for path in sorted(source.iterdir()):
        if path.is_file() and path.suffix.lower() in (*PHOTOS, *FILMS):
            place = folder / "photos" / path.name
            if not place.exists():
                shutil.copyfile(path, place)


def to_jpeg(path):
    """An iPhone's HEIC as JPEG, by a program that every Mac has. None elsewhere."""
    if sys.platform != "darwin" or not shutil.which("sips"):
        return None
    with tempfile.TemporaryDirectory() as temporary:
        out = Path(temporary) / "photo.jpg"
        done = subprocess.run(["sips", "-s", "format", "jpeg", str(path), "--out", str(out)], capture_output=True)
        return out.read_bytes() if done.returncode == 0 and out.exists() else None


def contents(test, folder, report, answers, made, cleaner):
    """({name in the zip: bytes}, sentences about what stays out)."""
    inside, out = {}, []

    def text(name, data, only_paths=False):
        inside[name] = cleaner.data(data, only_paths)

    text("report.txt", report.encode("utf-8"))
    text("answers.txt", answers.encode("utf-8"))
    text("build.json", (folder / "keep" / "build.json").read_bytes())
    text("default.map", (folder / "keep" / "default.map").read_bytes(), True)  # a function may have the person's name
    check = wanted(test)
    results = folder / "from-xbox"
    for place in sorted(results.iterdir()) if results.exists() else ():
        if place.name.startswith(".") or not place.is_dir():
            continue
        for path in sorted(p for p in place.rglob("*") if p.is_file()):
            parts = path.relative_to(place).parts
            name = "/".join((place.name, *parts))
            if not check(parts) or deploy.GAME_FILE.search(path.name) or path.stat().st_size > LARGEST:
                out.append(f"{name} isn't needed for this test")
            elif path.suffix.lower() in (".log", ".txt", ".ini"):
                text(name, path.read_bytes())
            elif cleaner.clean(path.read_bytes()):
                inside[name] = path.read_bytes()
            else:
                out.append(f"{name} has your user name in it")
        for name, value in made.get(place.name, {}).items():
            text(f"{place.name}/{name}", value.encode("utf-8"))
    number = 0
    for path in sorted((folder / "photos").iterdir()) if (folder / "photos").exists() else ():
        if path.name.startswith(".") or not path.is_file():
            continue
        kind = path.suffix.lower()
        if kind not in PHOTOS:
            out.append(f"{path.name} isn't a photo" + (": send films by themselves" if kind in FILMS else ""))
            continue
        data = to_jpeg(path) if kind in (".heic", ".heif") else path.read_bytes()
        data, ending = private.photo(data) if data else (None, "")
        if data is None:
            out.append(f"{path.name}: I can't take the place where it was taken out of this kind of photo. Save it as JPG, then run this again")
            continue
        number += 1
        inside[f"photos/photo-{number:02}{ending}"] = data
    return inside, out


def write_zip(path, top, inside):
    path.parent.mkdir(parents=True, exist_ok=True)
    part = path.with_name(path.name + ".part")
    with zipfile.ZipFile(part, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as archive:
        for name, data in inside.items():
            archive.writestr(f"{top}/{name}", data)
    os.replace(part, path)


def ask_answers(test, folder):
    """Asks what only a person can know. Keeps the answers, so that they aren't asked twice."""
    file = folder / "answers.json"
    known = json.loads(file.read_text(encoding="utf-8")) if file.exists() else {}
    questions = (*test.questions, "Anything else?")
    say("\nOnly you can answer these. Enter leaves one empty" + (", or keeps what you said before." if known else "."))
    for question in questions:
        answer = input(f"  {question}{f' [{known[question]}]' if known.get(question) else ''}\n  > ").strip()
        if answer:
            known[question] = answer
    file.write_text(json.dumps(known, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    return known


def finish(test, folder, asking=True, sure=False):
    """Reads everything that came back, says what it shows, and makes the zip."""
    record = json.loads((folder / "keep" / "build.json").read_text(encoding="utf-8"))
    if digest(folder / "keep" / "default.map") != record["map_sha256"]:
        raise Stop(f"The default.map in {folder / 'keep'} was changed, so the logs can't be read with it. Do the test again with --again")
    rows, made = [f"{test.key}, build made {record['made']}, commit {record['commit'] or 'unknown'}"], {}
    results = folder / "from-xbox"
    for place in sorted(p for p in results.iterdir() if p.is_dir() and not p.name.startswith(".")) if results.exists() else ():
        found, made[place.name] = examine(test, folder, place)
        rows += ["", f"What the logs show{'' if place.name == 'logs' else f' ({place.name})'}:"]
        rows += [f"  {kind + ':':9}{sentence}" for kind, sentence in found]
    report = "\n".join(rows) + "\n"
    say("\n" + report)
    known = ask_answers(test, folder) if asking else json.loads((folder / "answers.json").read_text(encoding="utf-8")) if (folder / "answers.json").exists() else {}
    answers = "".join(f"{question}\n  {known.get(question) or '(no answer)'}\n" for question in (*test.questions, "Anything else?"))
    cleaner = private.Cleaner(repo=REPO)
    inside, out = contents(test, folder, report, answers, made, cleaner)
    say("\nThis goes into the zip:")
    for name, data in inside.items():
        say(f"  {name}, {deploy.size_text(len(data))}")
    if test.saves:
        say("  YOUR SAVED GAME is in it, because this test is about saves.")
    for sentence in out:
        say(f"  left out: {sentence}")
    if cleaner.changes:
        say(f"  Your user name or home folder stood in these texts {cleaner.changes} times and is taken out.")
    if not sure and not deploy.yes("Make the zip?", True):
        return None
    path = free_zip(folder / "send", f"galaxy-box-{test.key}-{time.strftime('%Y-%m-%d')}")
    write_zip(path, path.stem, inside)
    say(f"\nSend this file back:\n  {path}")
    say("The lines above are only what the logs show. Whether the test went well depends on your answers too.")
    if test.after:
        say(test.after)
    (folder / "sent.json").write_text(json.dumps({"zip": path.name, "when": time.strftime("%Y-%m-%d %H:%M")}) + "\n", encoding="utf-8")
    return path


def free_zip(folder, name):
    path, number = folder / f"{name}.zip", 2
    while path.exists():
        path, number = folder / f"{name}-{number}.zip", number + 1
    return path


# ---- the command ---------------------------------------------------------------------------------------------------

def state(test, out):
    folder = out / test.key
    if not (folder / "keep" / "build.json").exists():
        return "not done"
    if (folder / "sent.json").exists():
        return "done, zip made " + json.loads((folder / "sent.json").read_text(encoding="utf-8"))["when"][:10]
    results = folder / "from-xbox"
    fetched = [p.name for p in results.iterdir() if p.is_dir()] if results.exists() else []
    return f"logs are here ({', '.join(sorted(fetched))}), no zip yet" if fetched else "ready for the console"


def show_list(out):
    say("The tests on a console, in this order. Do the first one first.\n")
    for number, test in enumerate(catalog.TESTS, 1):
        say(f"{number:3}. {test.key:13} {test.sentence}{' Needs the real game files.' if test.game else ''}")
        say(f"     {'':13} {state(test, out)}")
    say(f"\nStart one with: {command('tools/owner/test.py ' + catalog.TESTS[0].key)}")


def choose_run(test, folder, name):
    if not test.runs:
        return "logs"
    if name:
        match = [r for r in test.runs if r.lower() == name.lower()]
        if not match:
            raise Stop(f"There is no run \"{name}\". This test has: {', '.join(test.runs)}")
        return match[0]
    results = folder / "from-xbox"
    have = {run_name(test, p) for p in results.iterdir()} if results.exists() else set()
    for number, run_ in enumerate(test.runs, 1):
        say(f"  {number}. {run_}{' (have it)' if run_ in have else ''}")
    while True:
        answer = input("Which one are the logs on the Xbox from now? A number, or Enter for none: ").strip()
        if not answer:
            return None
        if answer.isdigit() and 1 <= int(answer) <= len(test.runs):
            return test.runs[int(answer) - 1]
        if answer.lower() in (r.lower() for r in test.runs):
            return next(r for r in test.runs if r.lower() == answer.lower())


def results(test, folder, args):
    if args.collect or args.run or not test.runs:
        collect(test, folder, choose_run(test, folder, args.run), args.collect)
    else:
        while (label := choose_run(test, folder, None)) is not None:
            collect(test, folder, label)
            say("Got it. Do the next run on the console now if you like, and then choose it here. You can also close this window and come back.")
    if args.photos:
        photos_from(plain_path(args.photos), folder)
    elif test.photos and not args.yes:
        input(f"Put your photos in this folder, then press Enter:\n  {folder / 'photos'}\n")
    finish(test, folder, not args.yes, args.yes)


def main(arguments=None, out=OUT):
    parser = argparse.ArgumentParser(description="Do a test on the console: build, copy, collect, and make one zip to send back.")
    parser.add_argument("name", nargs="?", help="which test. Without it: the list")
    parser.add_argument("--collect", metavar="FOLDER", help="take the logs from this folder, not from the Xbox")
    parser.add_argument("--run", metavar="NAME", help="which run the logs are from")
    parser.add_argument("--photos", metavar="FOLDER", help="take the photos from this folder")
    parser.add_argument("--program", metavar="FOLDER", help="use the default.xbe and default.map in it, and don't build")
    parser.add_argument("--again", action="store_true", help="start over with a new build")
    parser.add_argument("--prepare", action="store_true", help="only make the folder for the Xbox, and stop")
    parser.add_argument("--yes", action="store_true", help="ask nothing: for scripts")
    args = parser.parse_args(arguments)
    try:
        if not args.name:
            show_list(out)
            return 0
        test = catalog.BY_KEY.get(args.name.lower())
        if not test:
            raise Stop(f"There is no test \"{args.name}\". The tests are: {', '.join(catalog.BY_KEY)}")
        folder = out / test.key
        ready = (folder / "keep" / "build.json").exists()
        if ready and not (args.again or args.program or args.prepare or args.collect or args.run or args.yes):
            say(f"{test.key}: {state(test, out)}.")
            answer = deploy.ask("1: I did it on the console, take the logs. 2: show the steps and copy it to the Xbox. 3: start over with a new build", "1")
            if answer == "3":
                args.again = True
            elif answer == "2":
                explain(test, folder)
                copy_to_xbox(folder)
                return 0
        if (args.collect or args.run) and not ready:
            raise Stop(f"This test has no build here yet. Start with: {command('tools/owner/test.py ' + test.key)}")
        if ready and not (args.again or args.program or args.prepare):
            results(test, folder, args)
            return 0
        prepare(test, folder, args.program)
        explain(test, folder)
        if args.prepare or args.yes:
            return 0
        copy_to_xbox(folder)
        say(f"\nNow do the steps on the console. You can close this window. When you are done, run the same command again:\n"
            f"  {command('tools/owner/test.py ' + test.key)}")
        return 0
    except (Stop, deploy.DeployError) as error:
        print(error, file=sys.stderr)
    except (EOFError, KeyboardInterrupt):
        print("\nStopped. Nothing is lost: run the same command again.", file=sys.stderr)
    except OSError as error:
        print(f"This computer said: {error}", file=sys.stderr)
    return 1


if __name__ == "__main__":
    for stream in (sys.stdout, sys.stderr):
        stream.reconfigure(errors="replace")  # a Windows terminal may not have every letter of a path
    sys.exit(main())
