#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Look at frame dumps: how a Wii U drew one picture, step by step.

With `frame_dump = on` in Tucuxi's settings, ZL + ZR + - on the GamePad saves
the next picture to the SD card (lib/include/vm/frame_dump.h). The file is a
gxToGx2/include/gx/dump.h one, and good up to its end if it was cut short.

    tools/frame_dump.py pull 192.168.1.20     # or set TUCUXI_WIIU
    tools/frame_dump.py list
    tools/frame_dump.py summary last          # times and the slowest draws
    tools/frame_dump.py report last           # a page with every picture

`pull` copies the dumps of recorded sessions next to their reports (see
tools/sessions.py). `report` writes a folder beside the dump with index.html,
the pictures as PNGs, the textures, the shaders and the raw GX data.

Nothing leaves this computer, and nothing on the Wii U is changed. A dump of a
game holds its pictures: do not publish it.
"""
import argparse
import array
import ftplib
import html
import os
import pathlib
import re
import struct
import sys
import zlib

REMOTE = "/fs/vol/external01/wiiu/vm/sessions"
SESSION = re.compile(r"[0-9]{8}-[0-9]{6}-[a-z0-9-]{1,40}")
NAME = re.compile(r"frame-[0-9]{2}\.tfd")
MAGIC = b"TUCUXIFD"
VERSION = 1
HEADER = struct.Struct(">4s6I3I")
MAX_CHUNK = 64 * 1024 * 1024
MAX_SIDE = 4096
SCREENS = ("efb", "gamepad", "tv", "xfb")
SIDES = ("guest", "chip", "copy")
SAFE = re.compile(r"[^A-Za-z0-9_-]")


class Chunk:
    def __init__(self, tag, numbers, data):
        self.tag, self.numbers, self.data = tag, numbers, data


def read_chunks(blob):
    """The chunks of a dump, and why it ends early ("" if it does not)."""
    if blob[:8] != MAGIC:
        raise ValueError("not a frame dump")
    version, = struct.unpack_from(">I", blob, 8)
    if version != VERSION:
        raise ValueError(f"a dump of version {version}; this reads {VERSION}")
    chunks, at = [], 16
    while at < len(blob):
        if at + HEADER.size > len(blob):
            return chunks, "cut short in a header"
        tag, *numbers, packed, size, stored = HEADER.unpack_from(blob, at)
        at += HEADER.size
        if size > MAX_CHUNK or stored > MAX_CHUNK:
            return chunks, f"a chunk of {size} bytes cannot be right"
        data = blob[at:at + stored]
        if len(data) != stored:
            return chunks, "cut short in a chunk"
        at += stored
        if packed:
            unpacker = zlib.decompressobj()
            try:
                data = unpacker.decompress(data, size + 1)
            except zlib.error as error:
                return chunks, f"damaged: {error}"
        if len(data) != size:
            return chunks, "a chunk has another size than it says"
        chunks.append(Chunk(tag.decode("ascii", "replace"), tuple(numbers), data))
    return chunks, ""


def fields(line):
    """`word key=value ...` as (word, {key: value}); whole numbers as int."""
    word, *pairs = line.split()
    values = {}
    for pair in pairs:
        key, _, value = pair.partition("=")
        values[key] = int(value) if re.fullmatch(r"-?[0-9]+", value) else value
    return word, values


class Dump:
    """A dump, sorted out."""

    def __init__(self, blob):
        self.chunks, self.problem = read_chunks(blob)
        self.lines = [fields(line) for c in self.chunks if c.tag == "TEXT"
                      for line in c.data.decode("utf-8", "replace").splitlines() if line.strip()]
        if not self.problem and not self.all("end") and not self.of("PICT", 3):
            self.problem = "the dump was stopped before it was complete"

    def all(self, word):
        return [values for w, values in self.lines if w == word]

    def one(self, word):
        found = self.all(word)
        return found[0] if found else {}

    def of(self, tag, first=None):
        return [c for c in self.chunks
                if c.tag == tag and (first is None or c.numbers[0] == first)]


def png(width, height, rgba):
    """An RGBA8 picture as a PNG file."""
    stride = width * 4
    rows = b"".join(b"\0" + rgba[y * stride:(y + 1) * stride] for y in range(height))

    def part(tag, data):
        return (struct.pack(">I", len(data)) + tag + data +
                struct.pack(">I", zlib.crc32(tag + data)))
    return (b"\x89PNG\r\n\x1a\n" + part(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)) +
            part(b"IDAT", zlib.compress(rows, 1)) + part(b"IEND", b""))


def opaque(rgba):
    """The same colours without the alpha, which a screen does not show."""
    out = bytearray(rgba)
    out[3::4] = b"\xff" * (len(out) // 4)
    return bytes(out)


def depth_picture(data):
    """Depth as grey, from the nearest (black) to the farthest there is."""
    values = array.array("f", data)
    if sys.byteorder == "little":
        values.byteswap()
    values = [v if v == v and abs(v) < 1e9 else 1.0 for v in values]
    low, high = min(values), max(values)
    scale = 255.0 / (high - low) if high > low else 0.0
    out = bytearray(len(values) * 4)
    grey = bytes(int((v - low) * scale) for v in values)
    out[0::4] = out[1::4] = out[2::4] = grey
    out[3::4] = b"\xff" * len(values)
    return bytes(out), low, high


class Canvas:
    """A screen, put together from the parts that changed."""

    def __init__(self, width, height):
        self.width, self.height = width, height
        self.pixels = bytearray(width * height * 4)

    def put(self, chunk):
        _, _, x, y, width, height = chunk.numbers
        if (x + width > self.width or y + height > self.height or
                len(chunk.data) != width * height * 4):
            raise ValueError("a part does not fit on its screen")
        for row in range(height):
            at = ((y + row) * self.width + x) * 4
            self.pixels[at:at + width * 4] = chunk.data[row * width * 4:(row + 1) * width * 4]


def ms(ns):
    return f"{ns / 1e6:.2f}"


def summary(dump, count=12):
    """What to read first, as lines."""
    out = []
    if dump.problem:
        out.append(f"INCOMPLETE: {dump.problem}")
    frame, guest, end = dump.one("frame"), dump.one("guest"), dump.one("end")
    if frame:
        out.append("frame: {draws} draws, {vertices} vertices, {states} states, {copies} copies, "
                   "{dropped_draws} draws dropped".format(**frame))
    if guest:
        out.append(f"guest side: {guest['commands']:,} bytes of commands over "
                   f"{ms(guest['frame_ns'])} ms; decoding draws {ms(guest['decode_draws_ns'])} ms, "
                   f"textures {ms(guest['textures_ns'])} ms, waiting for a free slot "
                   f"{ms(guest['wait_ns'])} ms, upload {ms(guest['upload_ns'])} ms")
        if guest["commands_lost"]:
            out.append(f"  the last {guest['commands_lost']:,} bytes of commands did not fit")
    for number, name in enumerate(SCREENS):
        steps = [s for s in dump.all("step") if s["screen"] == number]
        whole = [w for w in dump.all("whole") if w["screen"] == number]
        if not steps:
            continue
        nothing = min((s["chip_ns"] for s in steps if s["what"] == "nothing"), default=0)
        text = f"{name}: "
        if whole:
            text += (f"at once {ms(min(w['cpu_ns'] for w in whole))} ms processor + "
                     f"{ms(min(w['chip_ns'] for w in whole))} ms chip; ")
        text += (f"step by step {ms(sum(s['cpu_ns'] for s in steps))} + "
                 f"{ms(sum(max(s['chip_ns'] - nothing, 0) for s in steps))} ms in {len(steps)} steps")
        out.append(text)
        idle = [s for s in steps if s["what"] == "draw" and s["changed"] == 0]
        if idle:
            out.append(f"  {len(idle)} draws changed nothing, "
                       f"{ms(sum(max(s['chip_ns'] - nothing, 0) for s in idle))} ms chip")
        slow = sorted(steps, key=lambda s: -s["chip_ns"])[:count]
        for s in slow:
            out.append(f"  {s['what']:7} {s['index']:5}  chip {ms(max(s['chip_ns'] - nothing, 0)):>7} ms"
                       f"  processor {ms(s['cpu_ns']):>6} ms  {s['changed']:>9,} pixels changed")
    odd = [t for t in dump.all("texture")
           if t["state"] != "efb" and (not t["guest"] or not t["host"] or t["differ"] != 0)]
    for t in odd:
        why = ("cannot be decoded" if not t["guest"] else "is not on the graphics chip"
               if not t["host"] else f"differs on the chip in {t['differ']} texels")
        out.append(f"texture {t['index']} ({t['width']}x{t['height']}, format {t['format']}, "
                   f"{t['address']}) {why}")
    waiting = [s for s in dump.all("state") if s["status"] != "ready"]
    if waiting:
        out.append(f"{len(waiting)} states had no shader: "
                   + ", ".join(f"{s['index']} ({s['status']})" for s in waiting[:10]))
    missing = [s["index"] for s in dump.all("state") if "missing" in str(s["textures"])]
    if missing:
        out.append(f"{len(missing)} states sample a texture that is not there: "
                   + ", ".join(map(str, missing[:20])))
    if end:
        out.append(f"the dump took {end['ms'] / 1000:.1f} s; {end['omitted']} chunks left out "
                   "for its size limit")
    return out


STYLE = """
body{font:14px system-ui,sans-serif;margin:1.5rem;background:#16181c;color:#e4e6ea}
a{color:#8ab4ff} table{border-collapse:collapse;margin:.5rem 0}
td,th{padding:.15rem .6rem;text-align:right;border-bottom:1px solid #333}
td.l,th.l{text-align:left} tr:hover{background:#23262c}
pre{background:#0e0f12;padding:.8rem;overflow:auto} figure{display:inline-block;margin:.4rem}
figcaption{font-size:12px;color:#aab} .bar{display:inline-block;height:.7em;background:#e0834a}
.grid img{max-width:220px;max-height:160px;background:repeating-conic-gradient(#444 0 25%,#666 0 50%) 0 0/16px 16px}
.view{position:sticky;top:0;background:#16181c;padding:.5rem 0;z-index:1}
.view img{max-width:min(100%,960px);max-height:55vh;border:1px solid #444}
"""

SCRIPT = """
function show(id,row){const v=document.getElementById(id);v.querySelector('img').src=row.dataset.p;
v.querySelector('span').textContent=row.dataset.t;}
document.querySelectorAll('tr[data-p]').forEach(r=>{r.style.cursor='pointer';
r.onclick=()=>{r.closest('table').querySelectorAll('.on').forEach(o=>{o.classList.remove('on');o.style.background=''});
r.classList.add('on');r.style.background='#30405a';show(r.dataset.v,r);};});
document.addEventListener('keydown',e=>{if(e.key!='ArrowDown'&&e.key!='ArrowUp')return;
const o=document.querySelectorAll('.on');if(!o.length)return;const c=o[o.length-1];
let n=e.key=='ArrowDown'?c.nextElementSibling:c.previousElementSibling;
while(n&&!n.dataset.p)n=e.key=='ArrowDown'?n.nextElementSibling:n.previousElementSibling;
if(n){n.click();n.scrollIntoView({block:'nearest'});e.preventDefault();}});
"""


def screen_report(dump, number, folder, out):
    """Every step of one screen: its pictures and a table."""
    name = SCREENS[number]
    info = next((s for s in dump.all("screen") if s["index"] == number), None)
    parts = {}
    for chunk in dump.of("PICT", number):
        parts.setdefault(chunk.numbers[1], []).append(chunk)
    if not info or not parts:
        return
    if not (0 < info["width"] <= MAX_SIDE and 0 < info["height"] <= MAX_SIDE):
        raise ValueError("a screen's size cannot be right")
    canvas = Canvas(info["width"], info["height"])
    steps = {s["step"]: s for s in dump.all("step") if s["screen"] == number}
    draws = {d["index"]: d for d in dump.all("draw")}
    states = {s["index"]: s for s in dump.all("state")}
    nothing = min((s["chip_ns"] for s in steps.values() if s["what"] == "nothing"), default=0)
    longest = max([max(s["chip_ns"] - nothing, 0) for s in steps.values()] + [1])
    out.append(f"<h2 id={name}>{name}, {info['width']}&times;{info['height']}</h2>"
               f"<p>Click a step, then use the arrow keys.</p>"
               f"<div class=view id=v{number}><img alt=''><br><span></span></div><table>"
               "<tr><th>step<th class=l>what<th>chip ms<th class=l><th>processor ms<th>changed"
               "<th>vertices<th class=l>primitive<th>state<th class=l>how</tr>")
    last = ""
    for step in sorted(set(steps) | set(parts)):
        for chunk in parts.get(step, ()):
            canvas.put(chunk)
        if step in parts:
            last = f"{name}-{step:04}.png"
            (folder / last).write_bytes(png(canvas.width, canvas.height, opaque(canvas.pixels)))
        s = steps.get(step)
        if not s:
            out.append(f"<tr data-v=v{number} data-p='{last}' data-t='before'><td>{step}"
                       "<td class=l>before</tr>")
            continue
        chip = max(s["chip_ns"] - nothing, 0)
        draw = draws.get(s["index"], {}) if s["what"] == "draw" else {}
        state = states.get(draw.get("state"), {})
        how = html.escape(" ".join(f"{k}={state[k]}" for k in
                                   ("stages", "textures", "blend", "write", "depth", "status")
                                   if k in state))
        title = html.escape(f"{s['what']} {s['index']}: chip {ms(chip)} ms, {s['changed']} pixels")
        out.append(f"<tr data-v=v{number} data-p='{last}' data-t='{title}'><td>{step}"
                   f"<td class=l>{html.escape(str(s['what']))} {s['index']}<td>{ms(chip)}"
                   f"<td class=l><span class=bar style='width:{100 * chip / longest:.0f}px'></span>"
                   f"<td>{ms(s['cpu_ns'])}<td>{s['changed']:,}<td>{draw.get('vertices', '')}"
                   f"<td class=l>{html.escape(str(draw.get('primitive', '')))}"
                   f"<td>{draw.get('state', '')}<td class=l>{how}</tr>")
    out.append("</table>")
    for chunk in dump.of("DPTH", number):
        _, _, _, _, width, height = chunk.numbers
        if len(chunk.data) == width * height * 4 and width and height:
            picture, low, high = depth_picture(chunk.data)
            (folder / f"{name}-depth.png").write_bytes(png(width, height, picture))
            out.append(f"<figure><img src={name}-depth.png style='max-width:480px'>"
                       f"<figcaption>depth at the end, {low:.4f} to {high:.4f}</figure>")


def report(dump, folder, title):
    """Write the page and its files; returns the page's path."""
    folder.mkdir(exist_ok=True)
    out = [f"<!doctype html><meta charset=utf-8><title>{html.escape(title)}</title>"
           f"<style>{STYLE}</style><h1>{html.escape(title)}</h1>"
           f"<pre>{html.escape(chr(10).join(summary(dump)))}</pre>"
           "<p>" + " &middot; ".join(f"<a href=#{n}>{n}</a>" for i, n in enumerate(SCREENS)
                                     if dump.of("PICT", i))
           + " &middot; <a href=#textures>textures</a> &middot; <a href=#states>states</a>"
             " &middot; <a href=#files>files</a></p>"]
    for number in range(len(SCREENS)):
        screen_report(dump, number, folder, out)
    out.append("<h2 id=textures>textures</h2><div class=grid>")
    texts = {t["index"]: t for t in dump.all("texture")}
    for chunk in dump.of("TXTR"):
        index, side, _, _, width, height = chunk.numbers
        if side >= len(SIDES) or len(chunk.data) != width * height * 4 or not width or not height:
            continue
        name = f"texture-{index:03}-{SIDES[side]}.png"
        (folder / name).write_bytes(png(width, height, chunk.data))
        info = texts.get(index, {}) if side < 2 else {}
        out.append(f"<figure><a href={name}><img loading=lazy src={name}></a><figcaption>{index} {SIDES[side]}, "
                   f"{width}&times;{height}"
                   + (f"<br>format {info['format']}, {info['state']}, decoded in "
                      f"{ms(info['decode_ns'])} ms" if info else "") + "</figure>")
    out.append("</div><h2 id=states>states</h2><table><tr><th>state<th class=l>shader<th class=l>how</tr>")
    first = {}
    for chunk in dump.of("GLSL"):
        first[chunk.numbers[0]] = f"shader-{chunk.numbers[0]:04}.glsl"
        (folder / first[chunk.numbers[0]]).write_bytes(chunk.data)
    links = {}
    for s in dump.all("state"):
        if s["index"] in first:
            links[s["shader"]] = first[s["index"]]
        shader = html.escape(str(s["shader"]))
        if s["shader"] in links:
            shader = f"<a href={links[s['shader']]}>{shader}</a>"
        rest = html.escape(" ".join(f"{k}={v}" for k, v in s.items() if k not in ("index", "shader")))
        out.append(f"<tr><td>{s['index']}<td class=l>{shader}<td class=l>{rest}</tr>")
    out.append("</table><h2 id=files>files</h2><ul>")
    for tag, name, what in (("GXCM", "commands.bin", "the GX commands the program sent"),
                            ("GXRG", "registers.bin", "the GX registers before them"),
                            ("GXPK", "frame.gxf", "the decoded frame (gx2_replay)")):
        for chunk in dump.of(tag)[:1]:
            (folder / name).write_bytes(chunk.data)
            out.append(f"<li><a href={name}>{name}</a>: {what}, {len(chunk.data):,} bytes")
    text = "".join(c.data.decode("utf-8", "replace") for c in dump.of("TEXT"))
    (folder / "lines.txt").write_text(text)
    out.append("<li><a href=lines.txt>lines.txt</a>: every number of the dump")
    times = command_times(dump)
    if times:
        out.append("</ul><h2>slowest draws to decode</h2><table><tr><th>draw<th>vertices<th>ms</tr>")
        for _, _, draw, size, ticks in sorted((t for t in times if t[0] == 0),
                                              key=lambda t: -t[4])[:25]:
            out.append(f"<tr><td>{'dropped' if draw == 0xFFFFFFFF else draw}<td>{size}"
                       f"<td>{ticks / times_per_ms(dump):.3f}</tr>")
        out.append("</table>")
    else:
        out.append("</ul>")
    out.append(f"<script>{SCRIPT}</script>")
    page = folder / "index.html"
    page.write_text("\n".join(out))
    return page


def command_times(dump):
    """(kind, offset, draw or address, size, ticks) of each draw and list."""
    return [t for c in dump.of("GXTM")
            for t in struct.iter_unpack(">5I", c.data[:len(c.data) // 20 * 20])]


def times_per_ms(dump):
    return max(dump.one("dump").get("ticks_per_second", 0), 1000) / 1000


def store():
    return pathlib.Path(os.environ.get("TUCUXI_SESSIONS") or
                        pathlib.Path.home() / ".tucuxi" / "sessions")


def dumps(root):
    """Every dump in the store, oldest first."""
    return sorted(p for p in root.glob("*/frame-*.tfd")
                  if NAME.fullmatch(p.name) and SESSION.fullmatch(p.parent.name))


def find(root, which):
    if pathlib.Path(which).is_file():
        return pathlib.Path(which)
    found = dumps(root)
    if which == "last" and found:
        return found[-1]
    if which.isdigit() and 1 <= int(which) <= len(found):
        return found[int(which) - 1]
    raise SystemExit(f"no dump {which!r}; see `list`")


def pull(root, ftp, remote=REMOTE):
    """Copy the dumps that are not here, or not complete here."""
    ftp.voidcmd("TYPE I")
    added = []
    for session in sorted(n.rsplit("/", 1)[-1] for n in ftp.nlst(remote)):
        # Names from the network become paths here: only the expected ones may.
        if not SESSION.fullmatch(session):
            continue
        for name in sorted(n.rsplit("/", 1)[-1] for n in ftp.nlst(f"{remote}/{session}")):
            if not NAME.fullmatch(name):
                continue
            path, source = root / session / name, f"{remote}/{session}/{name}"
            size = ftp.size(source)
            if path.is_file() and path.stat().st_size == size:
                continue
            path.parent.mkdir(parents=True, exist_ok=True)
            part = path.with_suffix(".part")
            print(f"{session}/{name}: {(size or 0) / 1e6:.1f} MB", flush=True)
            with part.open("wb") as file:
                ftp.retrbinary(f"RETR {source}", file.write, 65536)
            if size is not None and part.stat().st_size != size:
                raise SystemExit(f"{name}: got {part.stat().st_size} of {size} bytes; try again")
            part.replace(path)
            added.append(path)
    return added


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    commands = parser.add_subparsers(dest="command", required=True)
    p = commands.add_parser("pull", help="copy new dumps from a Wii U")
    p.add_argument("host", nargs="?", default=os.environ.get("TUCUXI_WIIU"))
    commands.add_parser("list", help="every dump, numbered")
    for name, text in (("summary", "times and the slowest draws"),
                       ("report", "write a page with every picture")):
        p = commands.add_parser(name, help=text)
        p.add_argument("dump", help="a number from `list`, `last` or a file")
    args = parser.parse_args(argv)

    root = store()
    if args.command == "pull":
        if not args.host:
            parser.error("give the Wii U's address, or set TUCUXI_WIIU")
        with ftplib.FTP(args.host, timeout=30) as ftp:
            ftp.login()
            print(f"{len(pull(root, ftp))} new")
    elif args.command == "list":
        for number, path in enumerate(dumps(root), 1):
            print(f"{number:>3}  {path.parent.name}/{path.name}  {path.stat().st_size / 1e6:.1f} MB")
    else:
        path = find(root, args.dump)
        try:
            dump = Dump(path.read_bytes())
            if args.command == "summary":
                print("\n".join(summary(dump)))
            else:
                folder = path.with_suffix("")
                title = f"{SAFE.sub('_', path.parent.name)} {path.stem}"
                print(report(dump, folder, title))
        except ValueError as error:
            raise SystemExit(f"{path}: {error}") from None
    return 0


if __name__ == "__main__":
    sys.exit(main())
