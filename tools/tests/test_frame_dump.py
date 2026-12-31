# SPDX-License-Identifier: GPL-2.0-or-later
"""tools/frame_dump.py, with dumps made here."""
import importlib.util
import pathlib
import struct
import tempfile
import unittest
import zlib

TOOL = pathlib.Path(__file__).resolve().parents[1] / "frame_dump.py"
spec = importlib.util.spec_from_file_location("frame_dump", TOOL)
frame_dump = importlib.util.module_from_spec(spec)
spec.loader.exec_module(frame_dump)

START = b"TUCUXIFD\0\0\0\1\0\0\0\0"
RED, GREEN, BLUE = b"\xff\0\0\0", b"\0\xff\0\0", b"\0\0\xff\0"

# The first two chunks of dump_writes_the_documented_bytes in
# gxToGx2/tests/test_dump.c, so that both sides agree on the format.
GOLDEN = (START + b"PICT" + bytes.fromhex(
    "00000001 00000002 00000003 00000004 00000001 00000001 00000000 00000004 00000004 0a0b0c0d"))


def chunk(tag, data, numbers=(0,) * 6, pack=False):
    numbers = tuple(numbers) + (0,) * (6 - len(numbers))
    stored = zlib.compress(data) if pack else data
    return tag + struct.pack(">9I", *numbers, pack, len(data), len(stored)) + stored


def text(*lines):
    return b"".join(chunk(b"TEXT", line.encode() + b"\n") for line in lines)


def step(screen, number, what, index, chip, changed):
    return text(f"step screen={screen} step={number} what={what} index={index} cpu_ns=20000 "
                f"chip_ns={chip} changed={changed} rect=0,0,1,1")


def whole_dump():
    """A frame of two draws on a 2x2 TV; the second changes nothing."""
    return (START + text(
        "dump build=dev ticks_per_second=62156250",
        "frame draws=2 vertices=7 states=1 copies=0 shown_first=0 dropped_draws=0 "
        "dropped_copies=0 texcoord_sets=0 flags=0x0",
        "guest commands=5 commands_lost=0 times=1 times_lost=0 frame_ns=9000000 "
        "decode_draws_ns=1000000 wait_ns=0 hand_over_ns=0 textures_ns=0 upload_ns=2000000",
        "draw index=0 primitive=triangles vertices=3 state=0",
        "draw index=1 primitive=quads vertices=4 state=0",
        "texture index=0 state=cached slot=3 address=0x00001000 width=1 height=1 format=6 "
        "levels=1 palette=0 guest=1 host=1 decode_ns=1000 differ=1",
        "state index=0 shader=00ff status=ready color_status=none textures=0:0 stages=1",
        "screen index=2 name=tv width=2 height=2 picture=0,0,2,2")
        + chunk(b"GXCM", b"\x61\x41\0\0\0")
        + chunk(b"GXTM", struct.pack(">5I", 0, 0, 0, 3, 62156))
        + chunk(b"GLSL", b"void main() {}", (0,))
        + chunk(b"TXTR", RED, (0, 1, 3, 0, 1, 1))
        + step(2, 0, "nothing", 0, 50000, 0)
        + step(2, 1, "clear", 0, 60000, 4)
        + chunk(b"PICT", BLUE * 4, (2, 1, 0, 0, 2, 2), pack=True)
        + step(2, 2, "draw", 0, 1050000, 1)
        + chunk(b"PICT", GREEN, (2, 2, 1, 0, 1, 1))
        + step(2, 3, "draw", 1, 3050000, 0)
        + chunk(b"DPTH", struct.pack(">4f", 0, 0.5, 1, 1), (2, 3, 0, 0, 2, 2))
        + text("end steps=4 ms=1500 omitted=0"))


class Reading(unittest.TestCase):
    def test_reads_what_the_c_side_writes(self):
        chunks, problem = frame_dump.read_chunks(GOLDEN)
        self.assertEqual(problem, "")
        self.assertEqual((chunks[0].tag, chunks[0].numbers, chunks[0].data),
                         ("PICT", (1, 2, 3, 4, 1, 1), b"\x0a\x0b\x0c\x0d"))

    def test_a_dump_that_was_cut_short_is_good_up_to_there(self):
        blob = whole_dump()
        for size in range(16, len(blob), 37):
            dump = frame_dump.Dump(blob[:size])
            self.assertTrue(dump.problem)
            self.assertIn("INCOMPLETE", frame_dump.summary(dump)[0])

    def test_refuses_what_cannot_be_right(self):
        with self.assertRaises(ValueError):
            frame_dump.Dump(b"something else, long enough")
        with self.assertRaises(ValueError):
            frame_dump.Dump(START[:11] + b"\2" + START[12:])
        # A small chunk that unpacks to a huge one stops at the size it gives.
        bomb = zlib.compress(b"\0" * 10_000_000)
        header = b"PICT" + struct.pack(">9I", 0, 0, 0, 0, 0, 0, 1, 16, len(bomb))
        chunks, problem = frame_dump.read_chunks(START + header + bomb)
        self.assertEqual(chunks, [])
        self.assertIn("another size", problem)

    def test_a_part_outside_its_screen_is_refused(self):
        canvas = frame_dump.Canvas(2, 2)
        with self.assertRaises(ValueError):
            canvas.put(frame_dump.Chunk("PICT", (2, 1, 1, 1, 2, 1), RED * 2))


class Results(unittest.TestCase):
    def test_summary_names_the_slowest_and_the_useless_draws(self):
        lines = "\n".join(frame_dump.summary(frame_dump.Dump(whole_dump())))
        self.assertNotIn("INCOMPLETE", lines)
        self.assertIn("1 draws changed nothing, 3.00 ms chip", lines)
        self.assertLess(lines.index("draw        1"), lines.index("draw        0"))
        self.assertIn("texture 0 (1x1, format 6, 0x00001000) differs on the chip in 1 texels", lines)

    def test_report_puts_the_pictures_together(self):
        with tempfile.TemporaryDirectory() as root:
            folder = pathlib.Path(root) / "frame-01"
            page = frame_dump.report(frame_dump.Dump(whole_dump()), folder, "a <b>")
            words = page.read_text()
            self.assertIn("a &lt;b&gt;", words)
            self.assertIn("tv-0002.png", words)
            blue, green = b"\0\0\xff\xff", b"\0\xff\0\xff"
            self.assertEqual((folder / "tv-0001.png").read_bytes(), frame_dump.png(2, 2, blue * 4))
            self.assertEqual((folder / "tv-0002.png").read_bytes(),
                             frame_dump.png(2, 2, blue + green + blue * 2))
            self.assertFalse((folder / "tv-0003.png").exists())
            self.assertEqual((folder / "commands.bin").read_bytes(), b"\x61\x41\0\0\0")
            for name in ("tv-depth.png", "texture-000-chip.png", "shader-0000.glsl", "lines.txt"):
                self.assertTrue((folder / name).is_file(), name)


class Pulling(unittest.TestCase):
    def test_copies_only_dumps_with_the_expected_names(self):
        good = "20261230-120000-game-0000"

        class Ftp:
            files = {f"/s/{good}/frame-01.tfd": b"12345", f"/s/{good}/vm_test.txt": b"no",
                     f"/s/{good}/frame-1.tfd": b"no", "/s/../frame-01.tfd": b"no"}
            asked = []

            def voidcmd(self, _):
                pass

            def nlst(self, path):
                return sorted({f"{path}/{f[len(path) + 1:].split('/')[0]}" for f in self.files
                               if f.startswith(path + "/")})

            def size(self, path):
                return len(self.files[path])

            def retrbinary(self, command, take, _):
                self.asked.append(command)
                take(self.files[command[5:]])

        with tempfile.TemporaryDirectory() as root:
            root, ftp = pathlib.Path(root), Ftp()
            self.assertEqual(frame_dump.pull(root, ftp, "/s"), [root / good / "frame-01.tfd"])
            self.assertEqual((root / good / "frame-01.tfd").read_bytes(), b"12345")
            self.assertEqual(frame_dump.pull(root, ftp, "/s"), [])
            self.assertEqual(ftp.asked, [f"RETR /s/{good}/frame-01.tfd"])
            self.assertEqual(frame_dump.dumps(root), [root / good / "frame-01.tfd"])


if __name__ == "__main__":
    unittest.main()
