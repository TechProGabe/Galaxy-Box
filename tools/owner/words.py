#!/usr/bin/env python3
"""Lists every text of the game that names the Wii, a part of it, or a movement of its Remote, in every language of the disc.

  words.py --pack FOLDER --out FOLDER [--said]        writes there

  words.txt     the messages by name: what each names in each language, and its shape. None of the game's sentences are in it
  letters.txt   how wide each character of the game's text font is, to see whether another line fits
  said.txt      only with --said: the same messages with the game's own words

A shape is a text without its letters: `12{3.3}4/20|8` are 12 characters, tag 3 of group 3 (a picture), 4 characters, a new line of 20, and a new
page of 8. Tags keep what they carry in hex: `{255.0:0100}`. After it is the width of each line in the font's own units,
without the pictures in it.

What it finds are words from the lists below. `wii` is a sure one. `turn?` with a question mark can mean something else in a game, so somebody
has to read it. A message that has a word in one language is listed in all of them; `nothing` where it was found in another language
is either a sentence said differently or a word that is missing below. ALL OF IT IS FROM YOUR DISC: for looking and telling, never for the repository.
The pack is only read. SPDX-License-Identifier: GPL-3.0-or-later
"""
import argparse
import collections
import re
import struct
import sys
import unicodedata
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from check_pack import Pack  # noqa: E402
from prompts import Font, blocks, messages  # noqa: E402

FONT = "layoutdata/font.arc/messagefont26.brfnt"
DEVICES = {3: "picture of a Remote?", 4: "picture of a Nunchuk?"}  # by the tag's number

# {kind: patterns}, for texts in small letters without accents. A kind with a question mark is only a hint.
ANY = {
    "wii": r"\bwiis?\b|\bnintendo\b|\brvl\b",
    "remote": r"\bwii ?motes?\b",
    "nunchuk": r"\bnunchuc?ks?\b",
    "mii": r"\bmiis?\b",
    "home": r"\bhome (?:button|menu)\b|\b(?:bouton|touche|menu|boton) home\b",
    "home?": r"\bhome\b",
}
# A button by its sign, after or before the word for it
SIGN = r"[\"'(<\[]?(?:[bcz12+\u2212\u2013-]|{names})[\"')>\]]?(?![\w'])"
WORDS = {
    "english": {
        "remote": r"\bremotes?\b",
        "controller?": r"\bcontrollers?\b",
        "stick?": r"\b(?:control |analog )?sticks?\b|\bjoysticks?\b|\bcontrol pad\b|\bd-?pad\b",
        "button": r"(?<![\w'])" + SIGN.format(names="plus|minus|one|two") + r"[ -]*buttons?\b|\bbuttons? " + SIGN.format(names="plus|minus|one|two"),
        "menu?": r"\bmenus?\b|\bchannels?\b|\bmessage board\b",
        "memory": r"\bsystem memory\b|\bconsoles?\b|\bdata management\b|\bsave data\b|\bblocks? of\b",
        "memory?": r"\bmemory\b|\bblocks\b",
        "part": r"\bstraps?\b|\bwrists?\b|\bbatter(?:y|ies)\b|\bsensors?\b|\bjackets?\b|\bcords?\b",
        "power?": r"\bpower\b|\breset\b|\beject\w*|\bdiscs?\b|\bturn(?:ing|ed)? off\b",
        "shake": r"\bshak(?:e|es|en|ing|y)\b|\bshook\b|\bwiggl\w*|\bjiggl\w*|\bwaggl\w*",
        "shake?": r"\bwav(?:e|es|ed|ing)\b|\bmotions?\b",
        "swing": r"\bswing\w*|\bswung\b|\bflick\w*",
        "tilt": r"\btilt\w*",
        "tilt?": r"\blean\w*|\bangl\w*|\bslant\w*|\btip(?:ping|ped)?\b|\bstead(?:y|ily)\b|\bbalanc\w*",
        "point": r"\bpointers?\b|\bcursors?\b|\bpoint(?:ing|ed)?\s+(?:it|them|this|that|the|your|at|to|toward\w*|with|and)\b",
        "point?": r"\bpoint(?:s|ing|ed)?\b|\baim\w*|\bscreens?\b|\btvs?\b|\btelevisions?\b",
        "twist": r"\btwist\w*",
        "twist?": r"\bturn(?:s|ing|ed)?\b|\brotat\w*|\broll(?:s|ing|ed)?\b",
        "hold": r"\bsideways\b|\bupright\b|\bvertical\w*|\bhorizontal\w*",
    },
    "french": {
        "remote": r"\btelecommandes?\b|\bremotes?\b",
        "controller?": r"\bmanettes?\b",
        "stick?": r"\b(?:joy)?sticks?\b|\bmanches?\b|\bleviers?\b|\bcroix\b|\bpave\b",
        "button": r"\b(?:boutons?|touches?) " + SIGN.format(names="plus|moins"),
        "menu?": r"\bmenus?\b|\bchaines?\b|\btableau\b",
        "memory": r"\bconsoles?\b|\bmemoire (?:de|du|interne|systeme)\b|\bgestion\b|\bdonnees de sauvegarde\b",
        "memory?": r"\bmemoires?\b|\bblocs?\b",
        "part": r"\bdragonnes?\b|\bsangles?\b|\bcourroies?\b|\bcordons?\b|\bpoignets?\b|\bpiles?\b|\bbatteries?\b|\bcapteurs?\b|\bdetecteurs?\b|\bhousses?\b|\betuis?\b",
        "power?": r"\betein\w*|\beject\w*|\bdisques?\b|\breset\b|\balimentation\b",
        "shake": r"\bsecou\w*|\bagit\w*",
        "shake?": r"\bremu\w*|\bbrandi\w*|\bmouvements?\b|\bboug\w*",
        "swing": r"\bcoups? secs?\b|\bfouett\w*",
        "swing?": r"\bbalanc\w*",
        "tilt": r"\binclin\w*",
        "tilt?": r"\bpench\w*|\bbascul\w*|\bstable\w*|\bequilibr\w*",
        "point": r"\bpointeurs?\b|\bcurseurs?\b|\bpoint(?:er|ez|ant|ons)\b|\bpointes? (?:le|la|les|l'|ta|ton|tes|vers|sur|avec)",
        "point?": r"\bvis(?:e|es|er|ez|ant)\b|\bdirig\w*|\becrans?\b|\btele\b|\btele(?:viseur|vision)s?\b|\bpointee?s?\b",
        "twist": r"\btord\w*|\bpivot\w*",
        "twist?": r"\btourn\w*|\brotations?\b|\broul(?:e|es|er|ez|ant)\b",
        "hold": r"\ba plat\b|\bvertical\w*|\bhorizontal\w*",
        "hold?": r"\bdroite?s?\b|\bdebout\b",
    },
    "spanish": {
        "remote": r"\bmandos?\b|\bcontrol(?:es)? remotos?\b|\bremotos?\b|\bremotes?\b",
        "controller?": r"\bcontrol(?:es)?\b|\bmandos\b",
        "stick?": r"\b(?:joy)?sticks?\b|\bpalancas?\b|\bcruz\b|\bcrucetas?\b",
        "button": r"\bboton(?:es)? " + SIGN.format(names="mas|menos"),
        "menu?": r"\bmenus?\b|\bcanal(?:es)?\b|\btablon\b|\btablero\b",
        "memory": r"\bconsolas?\b|\bmemoria (?:de|del|interna)\b|\bgestion\b|\bdatos guardados\b|\bdatos de guardado\b",
        "memory?": r"\bmemorias?\b|\bbloques?\b",
        "part": r"\bcorreas?\b|\bmunecas?\b|\bcordon(?:es)?\b|\bpilas?\b|\bbaterias?\b|\bsensor(?:es)?\b|\bfundas?\b",
        "power?": r"\bapag\w*|\bexpuls\w*|\bdiscos?\b|\breset\b",
        "shake": r"\bsacud\w*|\bagit\w*|\bmene\w*|\bzarande\w*",
        "shake?": r"\bmovimientos?\b|\bmuev\w*|\bmover\w*",
        "swing": r"\blatigazos?\b|\bblande\w*",
        "swing?": r"\bbalance\w*|\boscil\w*",
        "tilt": r"\binclin\w*|\bladea\w*",
        "tilt?": r"\bestable\w*|\bequilibr\w*",
        "point": r"\bpunteros?\b|\bcursor(?:es)?\b|\bapunt\w*",
        "point?": r"\bsenal\w*|\bdirig\w*|\bdirij\w*|\bpantallas?\b|\btele\b|\btelevis\w*",
        "twist": r"\btuerc\w*|\btuerz\w*|\btorc\w*|\btorz\w*",
        "twist?": r"\bgir(?:a|as|ar|e|en|es|o|os|ando|alo|ala)\b|\brot(?:a|ar|ando|acion)\b|\brod(?:ar|ando)\b|\brueda\b",
        "hold": r"\bvertical\w*|\bhorizontal\w*|\bde lado\b",
        "hold?": r"\bderech[oa]s?\b|\brect[oa]s?\b",
    },
}
LANGUAGE = re.compile(r"^(?:us|eu|jp|kr|cn|tw)(english|french|spanish|german|italian|dutch|japanese|korean|\w+?ese)$")
COMPILED = {language: [(kind, re.compile(pattern)) for kinds in (ANY, own) for kind, pattern in kinds.items()] for language, own in {**WORDS, "": {}}.items()}


def language_of(path):
    """(folder of the language, language) from a file's path in the pack, both empty if it is in none"""
    for part in path.split("/"):
        match = LANGUAGE.match(part)
        if match:
            return part, match[1]
    return "", ""


class Text:
    """What a UTF-16 text says, its shape, its lines without tags, and the numbers of its pictures"""

    def __init__(self, data, at, end=None):
        end = len(data) if end is None else end
        self.said, self.shape, self.lines, self.pictures = "", "", [""], []
        letters = 0

        def close(mark=""):
            nonlocal letters
            self.shape += (str(letters) if letters else "") + mark
            letters = 0

        while at + 1 < end:
            c, = struct.unpack_from("<H", data, at)
            if not c:
                break
            if c == 0x1A:
                size, group, number = struct.unpack_from("<BBH", data, at + 2)
                size = max(size, 6)
                carried = data[at + 6:at + size]
                page = group == 1 and number == 1
                close("|" if page else f"{{{group}.{number}{':' + carried.hex() if carried else ''}}}")
                self.said += " || " if page else f"[{group}.{number}]"
                if page:
                    self.lines.append("")
                if group == 3:
                    self.pictures.append(number)
                    self.lines[-1] += "\ufffc"
                at += size
                continue
            at += 2
            if c == 10:
                close("/")
                self.said += " / "
                self.lines.append("")
            else:
                letters += 1
                self.said += chr(c)
                self.lines[-1] += chr(c)
        close()


def plain(lines):
    """Small letters without accents, lines and pages joined, no tags: a color in the middle of a word doesn't hide it"""
    joined = " ".join(lines).replace("\u2019", "'").replace("\ufffc", " ")
    joined = "".join(c for c in unicodedata.normalize("NFKD", joined.lower()) if not unicodedata.combining(c))
    return re.sub(r"\s+", " ", joined)


def names_in(text, language):
    """The kinds of words in it, the sure ones first. A hint isn't said when the sure kind of the same name is there."""
    words = plain(text.lines)
    # A language without a list here is looked through for the names that are the same everywhere
    found = {kind for kind, pattern in COMPILED[language if language in WORDS else ""] if pattern.search(words)}
    found |= {DEVICES[n] for n in text.pictures if n in DEVICES}
    return sorted((k for k in found if not (k.endswith("?") and k[:-1] in found)), key=lambda k: (k.endswith("?"), k))


def width(line, font):
    glyphs = [font.glyphs.get(ord(c), font.other) for c in line if c != "\ufffc"]
    return sum(font.widths.get(g, font.default)[2] for g in glyphs)


def layout_texts(pack):
    """(layout's file, pane, Text) of the texts that layouts bring along"""
    for path in sorted(pack.files):
        if not path.endswith(".brlyt"):
            continue
        data = pack.read(*pack.files[path][1:])
        for kind, at, _ in blocks(data):
            if kind == "txt1":
                used, = struct.unpack_from("<H", data, at + 78)
                start, = struct.unpack_from("<I", data, at + 88)
                if used:
                    pane = data[at + 12:at + 28].split(b"\0")[0].decode("shift_jis", "replace")
                    yield path, pane, Text(data, at + start, at + start + used)


def collect(pack):
    """{name: {language's folder: (Text, kinds)}} of all messages, the program's own ones as `name (program)`, and the layouts' texts"""
    texts = collections.defaultdict(dict)
    for path, name, data, at in messages(pack):
        folder, language = language_of(path)
        text = Text(data, at)
        texts[name + (" (program)" if path.startswith("programdata/") else "")][folder or path] = text, names_in(text, language)
    layouts = []
    for path, pane, text in layout_texts(pack):
        kinds = set().union(*(names_in(text, language) for language in ([language_of(path)[1]] if language_of(path)[0] else WORDS)))
        if kinds:
            layouts.append((path, pane, text, sorted(kinds)))
    return texts, layouts


def tell(texts, layouts, font=None, said=False):
    """The lines of words.txt, or of said.txt"""
    folders = sorted({folder for each in texts.values() for folder in each})
    unknown = [f for f in folders if language_of(f)[1] not in WORDS]
    found = {name: each for name, each in texts.items() if any(kinds for _, kinds in each.values())}
    sure = {name for name, each in found.items() if any(not kind.endswith("?") for _, kinds in each.values() for kind in kinds)}
    out = [f"{len(texts)} messages in {len(folders)} languages: {' '.join(folders)}", f"{len(sure)} surely name something, {len(found) - len(sure)} perhaps, "
           f"{len(layouts)} texts of layouts"]
    out += [f"NO WORDS KNOWN for {f}: only names that are the same everywhere were looked for" for f in unknown]
    for title, chosen in (("SURE", sorted(sure)), ("PERHAPS", sorted(set(found) - sure))):
        out += ["", title]
        for name in chosen:
            out.append(name)
            for folder in folders:
                if folder not in found[name]:
                    out.append(f"  {folder}: isn't there")
                    continue
                text, kinds = found[name][folder]
                row = f"  {folder}: {', '.join(kinds) or 'nothing'}"
                if said:
                    row += f": {text.said}"
                else:
                    row += f"; {text.shape or 'empty'}"
                    if font:
                        row += f"; wide {' '.join(str(width(line, font)) for line in text.lines)}"
                out.append(row)
    out += ["", "LAYOUTS"]
    out += [f"{path} {pane}: {', '.join(kinds)}{': ' + text.said if said else '; ' + text.shape}" for path, pane, text, kinds in layouts]
    return out


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--pack", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--said", action="store_true")
    options = parser.parse_args(argv)
    pack = Pack(options.pack)
    options.out.mkdir(parents=True, exist_ok=True)

    def write(name, lines):
        (options.out / name).write_text("\n".join(lines) + "\n", encoding="utf-8")

    font = None
    if FONT in pack.files:
        font = Font(pack.read(*pack.files[FONT][1:]), pack.read(*pack.files[FONT + "/pixels"][1:]))
        write("letters.txt", [f"font {font.width}x{font.height}, line {font.feed}; character in hex, its step",
                              *(f"{code:04x} {font.widths.get(glyph, font.default)[2]}" for code, glyph in font.glyphs.items())])
    texts, layouts = collect(pack)
    lines = tell(texts, layouts, font)
    write("words.txt", lines)
    if options.said:
        write("said.txt", tell(texts, layouts, said=True))
    print("\n".join(lines[:lines.index("")]) + f"\n{options.out}")
    if not font:
        print(f"no {FONT}: no widths")
    return 0


if __name__ == "__main__":
    sys.exit(main())
