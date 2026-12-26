#!/usr/bin/env python3
"""Copies the program to the Xbox by FTP, and fetches what it wrote.

    python3 tools/deploy.py                   build-xbox/default.xbe (on Windows: py tools/deploy.py)
    python3 tools/deploy.py FOLDER            everything in FOLDER
    python3 tools/deploy.py --fetch FOLDER    the logs, into FOLDER; --saves also takes the saved games
    python3 tools/deploy.py --setup           asks for the address and the rest again

The Xbox has to be on, with its dashboard showing: most dashboards of modded consoles have an FTP server.

It writes only in the folder Galaxy-Box, inside the folder you name for programs, for example E:\\Apps. It says what it will
replace and asks first. It never deletes anything. A GALAXY file of another size is only replaced if you type its name, because it may be
the real game.

The address, name and password are asked for once. If you like they are kept in build-owner/xbox.ini, which git ignores; the password
is written there as you type it. There is no option for the password, so that it isn't in the terminal's history.
"""
import argparse
import configparser
import ftplib
import getpass
import os
import re
import socket
import sys
import time
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
SETTINGS = REPO / "build-owner" / "xbox.ini"
PROGRAM = "Galaxy-Box"
LOGS = "E:\\UDATA\\47580001"
TRIES = 3
PAUSES = (2, 5)  # seconds before the second and the third try
LONGEST_NAME = 42  # of FATX
SAFE_NAME = re.compile(r"[A-Za-z0-9 _.!#$%&'()@^`{}~+\[\]-]+")
GAME_FILE = re.compile(r"galaxy\.g\w+$", re.I)
UNIX_ROW = re.compile(r"([-dl])[-rwxsStT]{9}\S*\s+\d+\s+\S+\s+\S+\s+(\d+)\s+\w{3}\s+\d+\s+[\d:]+\s(.+)$")
DOS_ROW = re.compile(r"\d\d-\d\d-\d\d(?:\d\d)?\s+\d\d:\d\d(?:[AP]M)?\s+(<DIR>|\d+)\s+(.+)$", re.I)


class DeployError(Exception):
    """One or two plain sentences for the person."""


def python():
    return "py" if os.name == "nt" else "python3"


def size_text(size):
    return f"{size / 1048576:.1f} MB" if size >= 1048576 else f"{size / 1024:.1f} KB" if size >= 1024 else f"{size} bytes"


# ---- the settings --------------------------------------------------------------------------------------------------

class Settings:
    def __init__(self, address, user="xbox", password="xbox", folder="E:\\Apps", port=21):
        self.address, self.user, self.password, self.port = address, user, password, port
        self.folder = check_folder(folder)


def check_folder(text):
    """'E:\\Apps' from what a person may type. Without the program's own folder at the end."""
    parts = [part for part in re.split(r"[\\/]+", text.strip().strip("\"'")) if part]
    if parts and re.fullmatch(r"[A-Za-z]:?", parts[0]):
        parts[0] = parts[0][0].upper() + ":"
    if len(parts) > 1 and parts[-1].lower() == PROGRAM.lower():
        parts.pop()
    if not parts or not re.fullmatch(r"[C-Z]:", parts[0]) or any(set(part) <= {"."} or not SAFE_NAME.fullmatch(part) for part in parts[1:]):
        raise DeployError(f"\"{text}\" isn't a folder on the Xbox. It should look like E:\\Apps")
    if parts[0] == "C:":
        raise DeployError("Drive C: holds the Xbox's own system. Choose a folder on E:, F: or G:")
    return "\\".join(parts) if len(parts) > 1 else parts[0] + "\\"


def load_settings(path=SETTINGS):
    """The kept settings, or None."""
    if not path.exists():
        return None
    parser = configparser.ConfigParser(interpolation=None)
    try:
        parser.read_string(path.read_text(encoding="utf-8-sig"))
        row = parser["xbox"]
        return Settings(row["address"], row.get("user", "xbox"), row.get("password", "xbox"), row.get("folder", "E:\\Apps"), int(row.get("port", "21")))
    except (configparser.Error, KeyError, ValueError, UnicodeDecodeError):
        raise DeployError(f"{path} can't be read. Delete it, and you will be asked again") from None


def save_settings(settings, path=SETTINGS):
    parser = configparser.ConfigParser(interpolation=None)
    parser["xbox"] = {"address": settings.address, "port": str(settings.port), "user": settings.user, "password": settings.password, "folder": settings.folder}
    path.parent.mkdir(parents=True, exist_ok=True)
    path.unlink(missing_ok=True)  # so that the new one gets the rights below
    with os.fdopen(os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600), "w", encoding="utf-8") as file:
        parser.write(file)


def ask(question, default=""):
    answer = input(f"{question}{f' [{default}]' if default else ''}: ").strip()
    return answer or default


def yes(question, default=False):
    answer = input(f"{question} [{'Y/n' if default else 'y/N'}] ").strip().lower()
    return default if not answer else answer in ("y", "yes")


def ask_settings(old=None, path=SETTINGS):
    """Asks for everything, and keeps it if the person wants that."""
    print("The Xbox shows its IP address on its dashboard, usually under settings or network.")
    address = ask("Its address, for example 192.168.1.20", old.address if old else "")
    if not re.fullmatch(r"[A-Za-z0-9.:-]+", address):
        raise DeployError("That isn't an address. It is four numbers with dots between them")
    user = ask("Name for FTP", old.user if old else "xbox")
    password = getpass.getpass("Password for FTP (not shown; Enter for the usual one, xbox): ") or "xbox"
    folder = ask("The folder on the Xbox where your dashboard looks for programs", old.folder if old else "E:\\Apps")
    settings = Settings(address, user, password, folder, old.port if old else 21)
    if yes("Keep this for next time, in a file on this computer? The password is readable in it.", True):
        save_settings(settings, path)
    return settings


# ---- the connection ------------------------------------------------------------------------------------------------

def parse_list(rows):
    """{name: size, or None for a folder}. FTP servers on the Xbox answer LIST like Unix or like DOS."""
    found = {}
    for row in rows:
        row = row.rstrip("\r\n")
        unix, dos = UNIX_ROW.match(row), DOS_ROW.match(row)
        if unix:
            found[unix[3]] = None if unix[1] == "d" else int(unix[2])
        elif dos:
            found[dos[2]] = None if dos[1].upper() == "<DIR>" else int(dos[1])
    return {name: size for name, size in found.items() if name not in (".", "..")}


class Xbox:
    """An FTP connection that is opened when it's needed, and again when it drops."""

    def __init__(self, settings, timeout=15, sleep=time.sleep, say=print):
        self.settings, self.timeout, self.sleep, self.say = settings, timeout, sleep, say
        self.ftp = None
        self.drives = {}

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.close()

    def close(self):
        if self.ftp:
            try:
                self.ftp.close()
            except OSError:
                pass
        self.ftp = None

    def connect(self):
        s = self.settings
        ftp = ftplib.FTP(timeout=self.timeout, encoding="latin-1")
        try:
            ftp.connect(s.address, s.port)
            ftp.login(s.user, s.password)
            ftp.voidcmd("TYPE I")
        except ftplib.error_perm:
            ftp.close()
            raise DeployError(f"The Xbox doesn't accept the name or the password for FTP. Look on its dashboard, then: {python()} tools/deploy.py --setup") from None
        except BaseException:
            ftp.close()
            raise
        self.ftp = ftp

    def again(self, work):
        """work(ftp), tried again when the connection fails. A clear no from the Xbox comes through as ftplib.error_perm."""
        s = self.settings
        for attempt in range(TRIES):
            connected = self.ftp is not None
            try:
                if not connected:
                    self.connect()
                    connected = True
                return work(self.ftp)
            except socket.gaierror:
                raise DeployError(f"There is no computer named \"{s.address}\". Use the numbers from the Xbox's dashboard") from None
            except (ftplib.error_temp, ftplib.error_proto, ftplib.error_reply, EOFError, OSError):
                self.close()
                if attempt + 1 == TRIES:
                    if connected:
                        raise DeployError("The connection to the Xbox broke off three times. Look at the network cable, then run the same command again") from None
                    raise DeployError(f"The Xbox at {s.address} doesn't answer. Is it on, with its dashboard showing, and on the same network as this computer?") from None
                self.say("  the connection broke off, trying again" if connected else "  no answer yet, trying again")
                self.sleep(PAUSES[attempt])

    def path(self, folder):
        """'E:\\Apps' as this server writes it: some have /E, some /E:"""
        drive, *rest = [part for part in folder.split("\\") if part]
        if drive not in self.drives:
            for name in (f"/{drive[0]}", f"/{drive}"):
                if self.list_path(name) is not None:
                    self.drives[drive] = name
                    break
            else:
                raise DeployError(f"The Xbox doesn't show a drive {drive} over FTP")
        return "/".join([self.drives[drive], *rest])

    def list_path(self, path):
        def work(ftp):
            rows = []
            ftp.cwd(path)
            ftp.retrlines("LIST", rows.append)
            return parse_list(rows)
        try:
            return self.again(work)
        except ftplib.error_perm:
            return None

    def list(self, folder):
        """What is in a folder, {name: size, or None for a folder}. None if there is no such folder."""
        return self.list_path(self.path(folder))

    # --- writing: only below the program's own folder

    def home(self):
        return self.settings.folder.rstrip("\\") + "\\" + PROGRAM

    def own_path(self, parts):
        if any(not SAFE_NAME.fullmatch(part) or set(part) <= {"."} for part in parts):
            raise DeployError(f"\"{'/'.join(parts)}\" isn't a name the Xbox can have")
        return "/".join([self.path(self.home()), *parts])

    def make_folder(self, parts=()):
        path = self.own_path(parts)
        if self.list_path(path) is None:
            try:
                self.again(lambda ftp: ftp.mkd(path))
            except ftplib.error_perm:
                if self.list_path(path) is None:  # it may have been made just before the connection broke off
                    raise DeployError(f"The Xbox doesn't let me make the folder {self.home()}") from None

    def put(self, local, parts):
        path, size = self.own_path(parts), local.stat().st_size

        def work(ftp):
            with local.open("rb") as file:
                ftp.storbinary(f"STOR {path}", file, 64 * 1024)
            there = self.size(ftp, path)
            if there != size:
                raise EOFError
        try:
            self.again(work)
        except ftplib.error_perm as error:
            raise DeployError(f"The Xbox didn't take {parts[-1]}: {str(error)[:80]}. Is the drive full, or is the program still running?") from None

    @staticmethod
    def size(ftp, path):
        """Asks in the three ways there are."""
        try:
            ftp.voidcmd("TYPE I")
            size = ftp.size(path)
            if size is not None:
                return size
        except (ftplib.error_perm, ValueError):
            pass
        folder, _, name = path.rpartition("/")
        rows = []
        ftp.cwd(folder)
        ftp.retrlines("LIST", rows.append)
        for other, size in parse_list(rows).items():
            if other.lower() == name.lower():
                return size
        count = [0]
        ftp.retrbinary(f"RETR {path}", lambda block: count.__setitem__(0, count[0] + len(block)))
        return count[0]

    # --- reading

    def get(self, folder, name, target):
        """One file. `target` only appears when all of it is there."""
        path = f"{self.path(folder)}/{name}"
        part = target.with_name(target.name + ".part")

        def work(ftp):
            size = self.size(ftp, path)
            with part.open("wb") as file:
                ftp.retrbinary(f"RETR {path}", file.write)
            if part.stat().st_size != size:
                raise EOFError
        try:
            self.again(work)
            os.replace(part, target)
        except ftplib.error_perm as error:
            raise DeployError(f"The Xbox doesn't give {name}: {str(error)[:80]}") from None
        finally:
            part.unlink(missing_ok=True)


# ---- the two jobs --------------------------------------------------------------------------------------------------

def files_in(folder):
    """[(path, parts on the Xbox)], default.xbe last, so that a copy that breaks off doesn't start with half of the rest."""
    found = []
    for path in sorted(folder.rglob("*")):
        parts = path.relative_to(folder).parts
        if path.is_file() and not any(part.startswith(".") or part in ("Thumbs.db", "desktop.ini") for part in parts):
            for part in parts:
                if len(part) > LONGEST_NAME or not SAFE_NAME.fullmatch(part):
                    raise DeployError(f"\"{part}\" can't be a file name on the Xbox: at most {LONGEST_NAME} plain letters, digits and signs")
            found.append((path, parts))
    if not found:
        raise DeployError(f"There is nothing to copy in {folder}")
    return sorted(found, key=lambda entry: entry[1][-1].lower() == "default.xbe")


def send(xbox, files, sure=False, say=print):
    """Copies [(path, parts)] into the program's folder. False if the person said no."""
    parent, home = xbox.settings.folder, xbox.home()
    if xbox.list(parent) is None:
        raise DeployError(f"The Xbox has no folder {parent}. Make it there, or choose another one: {python()} tools/deploy.py --setup")
    there = {}
    for folder in sorted({parts[:-1] for _, parts in files}):
        listed = xbox.list("\\".join([home, *folder]))
        there.update({(*(part.lower() for part in folder), name.lower()): (name, size) for name, size in (listed or {}).items()})
    say(f"Into {home} on the Xbox:")
    precious = []
    for path, parts in files:
        old = there.get(tuple(part.lower() for part in parts))
        size = path.stat().st_size
        if old and old[1] is None:
            raise DeployError(f"{home} has a folder where the file {parts[-1]} should go")
        say(f"  {'/'.join(parts)}, {size_text(size)}, " + (f"REPLACES the one there ({size_text(old[1])})" if old else "new"))
        if old and GAME_FILE.search(parts[-1]) and old[1] != size:
            precious.append(old[0])
    for name in precious:
        say(f"CAREFUL: the {name} on the Xbox has another size. It may be the REAL GAME, which takes long to copy again.")
        if sure or input(f"To replace it all the same, type {name}: ").strip().lower() != name.lower():
            raise DeployError(f"Nothing was copied. Move your {name} to another folder on the Xbox first")
    if not sure and not precious and not yes("Copy?", True):
        return False
    xbox.make_folder()
    for folder in sorted({parts[:n] for _, parts in files for n in range(1, len(parts))}):
        xbox.make_folder(folder)
    for path, parts in files:
        started = time.monotonic()
        say(f"  copying {'/'.join(parts)} ...")
        xbox.put(path, parts)
        say(f"  {'/'.join(parts)}: all {size_text(path.stat().st_size)} are there, {time.monotonic() - started:.0f} s")
    return True


def fetch(xbox, target, wanted=lambda parts: len(parts) == 1, say=print):
    """Copies what the program wrote on the Xbox into `target`. Returns the files. `wanted` gets the path as a tuple of names."""
    target.mkdir(parents=True, exist_ok=True)
    got = []

    def folder(where, parts):
        for name, size in sorted((xbox.list(where) or {}).items()):
            inner = (*parts, name)
            # A name from the other side becomes a path here
            if not SAFE_NAME.fullmatch(name) or set(name) <= {".", " "} or len(inner) > 6:
                continue
            if size is None:
                folder(f"{where}\\{name}", inner)
            elif wanted(inner):
                place = target.joinpath(*inner)
                if place.exists():
                    raise DeployError(f"{place} is there already. Choose an empty folder")
                place.parent.mkdir(parents=True, exist_ok=True)
                xbox.get(where, name, place)
                say(f"  {'/'.join(inner)}, {size_text(place.stat().st_size)}")
                got.append(place)

    folder(LOGS, ())
    # Without a writable drive E: the log is beside the program
    if not any(place.name.lower() == "boot.log" for place in got) and "boot.log" in {name.lower() for name in xbox.list(xbox.home()) or {}} and wanted(("boot.log",)):
        xbox.get(xbox.home(), "boot.log", target / "boot.log")
        say("  boot.log, from beside default.xbe")
        got.append(target / "boot.log")
    if not got:
        raise DeployError(f"The Xbox has no logs in {LOGS}. Did the program run?")
    return got


def main(arguments=None, settings_path=SETTINGS):
    parser = argparse.ArgumentParser(description="Copy the program to the Xbox by FTP, or fetch its logs.")
    parser.add_argument("folder", nargs="?", type=Path, help="everything in it is copied. Without: build-xbox/default.xbe")
    parser.add_argument("--fetch", type=Path, metavar="FOLDER", help="copy the logs from the Xbox into this folder")
    parser.add_argument("--saves", action="store_true", help="with --fetch: also the saved games and all else in the log folder")
    parser.add_argument("--setup", action="store_true", help="ask for the address and the rest again")
    parser.add_argument("--yes", action="store_true", help="don't ask before copying. A GALAXY file of another size is still not replaced")
    args = parser.parse_args(arguments)
    try:
        settings = load_settings(settings_path) if not args.setup else None
        if settings is None:
            settings = ask_settings(None, settings_path)
            if args.setup and not args.folder and not args.fetch:
                return 0
        with Xbox(settings) as xbox:
            if args.fetch:
                fetch(xbox, args.fetch, (lambda parts: True) if args.saves else lambda parts: len(parts) == 1)
                print(f"All of it is in {args.fetch}")
            else:
                program = REPO / "build-xbox" / "default.xbe"
                if not args.folder and not program.exists():
                    raise DeployError(f"There is no program yet. Make it with: {python()} tools/build.py")
                if args.folder and not args.folder.is_dir():
                    raise DeployError(f"There is no folder {args.folder}")
                if send(xbox, files_in(args.folder) if args.folder else [(program, ("default.xbe",))], args.yes):
                    print("Done. Start Galaxy-Box from the dashboard.")
    except DeployError as error:
        print(error, file=sys.stderr)
        return 1
    except (EOFError, KeyboardInterrupt):
        print("\nStopped.", file=sys.stderr)
        return 1
    except OSError as error:
        print(f"This computer said: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    for stream in (sys.stdout, sys.stderr):
        stream.reconfigure(errors="replace")  # a Windows terminal may not have every letter of a path
    sys.exit(main())
