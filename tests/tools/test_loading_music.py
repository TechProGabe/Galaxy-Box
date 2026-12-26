"""tools/loading_music.py: a made-up tone, there and back."""
import array
import math
import struct
import sys
import tempfile
import unittest
import wave
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import loading_music as music


def tone(path, seconds=3.0, rate=48000, sides=2, width=2):
    count = int(seconds * rate)
    samples = array.array("h")
    for i in range(count):
        for side in range(sides):
            samples.append(round(9000 * math.sin(i * (440 + 220 * side) * 2 * math.pi / rate)))
    with wave.open(str(path), "wb") as out:
        out.setnchannels(sides), out.setsampwidth(width), out.setframerate(rate)
        out.writeframes(samples.tobytes())
    return samples


def decode(blocks):
    out = []
    for at in range(0, len(blocks), music.BLOCK):
        value, index = struct.unpack_from("<hB", blocks, at)
        out.append(value)
        for i in range(music.SAMPLES - 1):
            code = blocks[at + 4 + i // 2] >> (i % 2 * 4) & 15
            step = music.STEPS[index]
            change = (step >> 3) + (step >> 2 if code & 1 else 0) + (step >> 1 if code & 2 else 0) + (step if code & 4 else 0)
            value = max(-32768, min(32767, value - change if code & 8 else value + change))
            index = max(0, min(88, index + music.MOVES[code & 7]))
            out.append(value)
    return out


class LoadingMusic(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.song = Path(folder.name) / "song.wav"

    def test_there_and_back(self):
        samples = tone(self.song, 6.0)
        made = music.convert(*music.read(self.song))
        name, rate, row, rows = music.KIND.unpack_from(made)
        self.assertEqual((name, rate, row, rows), (b"GXMUSIC1", 48000, music.ROW, 2))
        self.assertEqual(len(made), music.SECTOR + rows * 2 * row)
        self.assertEqual((row % music.SECTOR, row % music.BLOCK), (0, 0))
        self.assertFalse(any(made[music.KIND.size:music.SECTOR]))
        for side in range(2):
            blocks = b"".join(made[music.SECTOR + (r * 2 + side) * row:][:row] for r in range(rows))
            heard, wanted = decode(blocks), samples[side::2]
            wrong = sum((a - b) ** 2 for a, b in zip(heard, wanted)) / len(wanted)
            self.assertGreater(10 * math.log10(9000 ** 2 / 2 / wrong), 35)  # dB
            self.assertFalse(any(heard[len(wanted) + music.SAMPLES:]), "silence after the end")

    def test_nothing_but_the_samples_gets_in(self):
        tone(self.song, 0.2)
        plain = self.song.read_bytes()
        first = music.convert(*music.read(self.song))
        words = b"INFOINAM\x0c\0\0\0Private Name"
        tags = b"LIST" + struct.pack("<I", len(words)) + words + b"id3 " + struct.pack("<I", 4) + b"ID3\x04"
        self.song.write_bytes(plain[:4] + struct.pack("<I", len(plain) - 8 + len(tags)) + plain[8:12] + tags + plain[12:])
        second = music.convert(*music.read(self.song))
        self.assertEqual(first, second)
        self.assertNotIn(b"Private", second)

    def test_mono_is_on_both_sides(self):
        tone(self.song, 0.1, 22050, 1)
        made = music.convert(*music.read(self.song))
        self.assertEqual(made[music.SECTOR:music.SECTOR + music.ROW], made[music.SECTOR + music.ROW:])

    def test_what_it_refuses(self):
        self.song.write_bytes(b"no music")
        self.assertRaisesRegex(ValueError, "not a WAV", music.read, self.song)
        tone(self.song, 0.1, 96000)
        self.assertRaisesRegex(ValueError, "8,000 to 48,000", music.read, self.song)
        tone(self.song, 0)
        self.assertRaisesRegex(ValueError, "no sound", music.read, self.song)

    def test_loud_noise_stays_in_range(self):
        noise = array.array("h", [32767 if i // 3 % 2 else -32768 for i in range(music.SAMPLES * 4)])
        self.assertTrue(all(-32768 <= v <= 32767 for v in decode(music.encode(noise))))


if __name__ == "__main__":
    unittest.main()
