"""Takes out of texts and photos what nobody else should see: user names, home folders, and where a photo was taken."""
import getpass
import re
from pathlib import Path

HOMES = re.compile(r"(?i)((?:\b[a-z]:|/mnt/[a-z]|/[a-z])?[\\/]+(?:Users|home)[\\/]+)(?!<name>)[^\\/\r\n\"'<>:|]+")
# As a user name these say nothing about anybody, and they stand in every log
COMMON = {"xbox", "user", "users", "admin", "administrator", "root", "owner", "guest", "test", "game", "main", "default", "home"}


class Cleaner:
    def __init__(self, home=None, user=None, repo=None):
        self.changes = 0
        home = str(home or Path.home())
        if user is None:
            try:
                user = getpass.getuser()
            except (OSError, KeyError, ImportError):
                user = ""
        names = {user, re.split(r"[\\/]", home.rstrip("\\/"))[-1]}
        self.rules = []
        for path, instead in ((repo and str(repo), "<repo>"), (home, "<home>")):
            parts = [part for part in re.split(r"[\\/]+", path or "") if part]
            if len(parts) > 1:
                start = r"[\\/]+" if path[0] in "\\/" else ""
                self.rules.append((re.compile(start + r"[\\/]+".join(map(re.escape, parts)) + r"(?![\w-])", re.I), instead))
        self.rules.append((HOMES, r"\1<name>"))
        self.paths = list(self.rules)
        for name in sorted(names, key=len, reverse=True):
            if len(name) > 2 and name.lower() not in COMMON:
                self.rules.append((re.compile(rf"(?<!\w){re.escape(name)}(?!\w)", re.I), "<name>"))

    def text(self, text, only_paths=False):
        for pattern, instead in self.paths if only_paths else self.rules:
            text, count = pattern.subn(instead, text)
            self.changes += count
        return text

    def data(self, data, only_paths=False):
        """The bytes of a text file. What isn't UTF-8 in it stays as it is."""
        return self.text(data.decode("utf-8", "surrogateescape"), only_paths).encode("utf-8", "surrogateescape")

    def clean(self, data):
        """Has this file, which isn't text, no path of this computer in it? A short name alone turns up in any numbers."""
        text = data.decode("utf-8", "replace")
        return not any(pattern.search(text) for pattern, _ in self.paths)


# ---- photos --------------------------------------------------------------------------------------------------------

def orientation(exif):
    """1 to 8, how a camera was held, from the data of an Exif segment."""
    tiff = exif[6:]
    order = {b"II": "little", b"MM": "big"}.get(tiff[:2])
    if exif[:6] != b"Exif\0\0" or not order:
        return 1
    at = int.from_bytes(tiff[4:8], order)
    for entry in range(int.from_bytes(tiff[at:at + 2], order)):
        row = tiff[at + 2 + entry * 12:at + 14 + entry * 12]
        if len(row) == 12 and int.from_bytes(row[:2], order) == 0x112:
            value = int.from_bytes(row[8:10], order)
            return value if 1 <= value <= 8 else 1
    return 1


def jpeg(data):
    """Without Exif, comments and all else that isn't the picture. None if it isn't a whole JPEG."""
    if data[:2] != b"\xff\xd8":
        return None
    out, at, turned = [], 2, 1
    while at + 4 <= len(data):
        if data[at] != 0xFF:
            return None
        kind = data[at + 1]
        if kind == 0xFF:
            at += 1
            continue
        if kind == 0xD9:  # the end. Phones put a film or a second picture behind it
            head = b"\xff\xd8"
            if turned != 1:
                tiff = b"MM\0*\0\0\0\x08\0\x01\x01\x12\0\x03\0\0\0\x01\0" + bytes([turned]) + b"\0\0\0\0\0\0"
                head += b"\xff\xe1" + (len(tiff) + 8).to_bytes(2, "big") + b"Exif\0\0" + tiff
            return head + b"".join(out) + b"\xff\xd9"
        end = at + 2 + int.from_bytes(data[at + 2:at + 4], "big")
        body = data[at + 4:end]
        if end > len(data):
            return None
        if kind == 0xE1 and turned == 1:
            turned = orientation(body)
        picture = not (0xE0 <= kind <= 0xEF or kind == 0xFE)
        if picture or (kind == 0xE0 and body[:5] == b"JFIF\0") or (kind == 0xE2 and body[:12] == b"ICC_PROFILE\0") or (kind == 0xEE and body[:5] == b"Adobe"):
            out.append(data[at:end])
        at = end
        if kind == 0xDA:  # the picture itself, up to the next mark that isn't part of it
            while True:
                at = data.find(b"\xff", at)
                if at < 0 or at + 1 >= len(data):
                    return None
                if data[at + 1] and not 0xD0 <= data[at + 1] <= 0xD7 and data[at + 1] != 0xFF:
                    break
                at += 1 if data[at + 1] == 0xFF else 2
            out.append(data[end:at])
    if data[at:at + 2] == b"\xff\xd9":  # nothing behind it
        return jpeg(data + b"\0\0")
    return None


def png(data):
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        return None
    out, at = [data[:8]], 8
    while at + 12 <= len(data):
        end = at + 12 + int.from_bytes(data[at:at + 4], "big")
        kind = data[at + 4:at + 8]
        if end > len(data):
            return None
        if kind in (b"IHDR", b"PLTE", b"IDAT", b"IEND", b"tRNS", b"gAMA", b"cHRM", b"sRGB", b"pHYs"):
            out.append(data[at:end])
        if kind == b"IEND":
            return b"".join(out)
        at = end
    return None


def photo(data):
    """(the photo without anything but the picture, its ending), or (None, "")."""
    for ending, clean in ((".jpg", jpeg), (".png", png)):
        done = clean(data)
        if done:
            return done, ending
    return None, ""
