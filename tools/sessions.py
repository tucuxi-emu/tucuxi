#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Collect and compare the reports of runs on a Wii U.

Tucuxi Dev keeps each run's reports in sd:/wiiu/vm/sessions/<id>/ (see
lib/include/vm/session.h). This copies them over FTP into a folder on this
computer, with an SQLite index of what ran and how fast.

    tools/sessions.py pull 192.168.1.20       # or set TUCUXI_WIIU
    tools/sessions.py list [name]
    tools/sessions.py show last
    tools/sessions.py compare 3 last          # numbers from `list`
    tools/sessions.py import DIR --prefix p_ --name ClassiCube --id ID

Nothing leaves this computer, and nothing on the Wii U is changed. The files
are in ~/.tucuxi/sessions; TUCUXI_SESSIONS names another folder. The index can
be rebuilt from them at any time (`reindex`).
"""
import argparse
import ftplib
import os
import pathlib
import re
import shutil
import sqlite3
import statistics
import sys

REMOTE = "/fs/vol/external01/wiiu/vm/sessions"
REPORTS = ("vm_test", "vm_profile", "vm_shaders", "sd_changes")
FILES = ("session",) + REPORTS
ID = re.compile(r"[0-9]{8}-[0-9]{6}-[a-z0-9-]{1,40}")
MAX_FILE = 4 * 1024 * 1024
PHASES = ("native", "helper", "gx", "publish", "wait", "draw", "devices")

# Column, heading, format. All are numbers, or NULL when a report lacks them.
METRICS = (
    ("fps", "pictures per second", "{:.2f}"),
    ("speed", "speed, % of a Wii", "{:.1f}"),
    ("vertices_s", "vertices per second", "{:,.0f}"),
    ("vertices_frame", "vertices per picture", "{:,.0f}"),
    ("draws_peak", "most draws in a frame", "{:,.0f}"),
    ("draws_limit", "draw limit", "{:,.0f}"),
    ("draws_dropped", "draws dropped", "{:,.0f}"),
    ("worker_us", "worker, us per vertex", "{:.2f}"),
    ("gpu_ms", "graphics chip, ms a refresh", "{:.1f}"),
    ("gx_ms_mb", "GX hand-over, ms per MB", "{:.2f}"),
    ("room_waits", "waits for ring room", "{:,.0f}"),
) + tuple(("p_" + p, f"{p}, % of the time", "{:.1f}") for p in PHASES)

# Raise it when a metric is worked out in another way: the index is made again.
RULES = 1

SCHEMA = (
    "CREATE TABLE IF NOT EXISTS sessions (id TEXT PRIMARY KEY, name TEXT, "
    "started TEXT, state TEXT, halt TEXT, seconds REAL, size INTEGER, "
    "crc32 TEXT, build TEXT, commit_id TEXT, sd_failures INTEGER, "
    + ", ".join(f"{m[0]} REAL" for m in METRICS) + ")"
)


def record(text):
    """The key=value lines of a session.txt."""
    return dict(line.split("=", 1) for line in text.splitlines() if "=" in line)


def numbers(line):
    return {k: float(v) for k, v in re.findall(r"(\w+)=(-?\d+(?:\.\d+)?)", line)}


def lines(text, word):
    return [numbers(l) for l in text.splitlines() if l.split(" ", 1)[0] == word]


def busiest(windows):
    """The slowest half of the profile's windows: a program's menus and
    loading would hide how it runs when it has much to do. The last window is
    left out, as the program is closed in it."""
    whole = windows[:-1] or windows
    return sorted(whole, key=lambda w: w.get("speed", 0))[: (len(whole) + 1) // 2]


def shown_part(test):
    """Pictures shown for each frame finished. Reports up to 0.6.0 counted in
    each window the frames, also those that only made a texture."""
    frames = (lines(test, "gx") or [{}])[0].get("frames")
    published = (lines(test, "threads") or [{}])[0].get("published")
    return min(published / frames, 1) if frames and published else 1


def metrics(test, profile):
    """Every METRICS value that the two reports give. Those of the windows are
    medians: one with the HOME Menu open does not count for much."""
    out = {}
    windows = lines(profile, "window")
    part = shown_part(test)
    for w in windows:
        if "frames" in w:
            w["pictures"] = w["frames"] * part
    slow = busiest(windows)
    if slow:
        out["speed"] = statistics.median(w.get("speed", 0) for w in slow)
        for phase in PHASES:
            out["p_" + phase] = statistics.median(w.get(phase, 0) for w in slow)
        gpu = [w["gpu_ms"] for w in slow if "gpu_ms" in w]
        if gpu:
            out["gpu_ms"] = statistics.median(gpu)
        if all(w.get("ms") and "pictures" in w for w in slow):
            out["fps"] = statistics.median(w["pictures"] * 1000 / w["ms"] for w in slow)
            out["vertices_s"] = statistics.median(w["vertices"] * 1000 / w["ms"] for w in slow)
            drawn = [w["vertices"] / w["pictures"] for w in slow if w["pictures"]]
            if drawn:
                out["vertices_frame"] = statistics.median(drawn)
    gx = (lines(test, "gx") or [{}])[0]
    worker = (lines(test, "gx_thread") or [{}])[0]
    if gx.get("frames") and "vertices_frame" not in out:
        out["vertices_frame"] = gx["vertices"] / (gx["frames"] * part)
    if "dropped_draws" in gx:
        out["draws_dropped"] = gx["dropped_draws"]
    draws = (lines(test, "gx_draws") or [{}])[0]
    if "peak" in draws:
        out["draws_peak"] = draws["peak"]
        out["draws_limit"] = draws["limit"]
    if gx.get("vertices") and "busy_ms" in worker:
        out["worker_us"] = worker["busy_ms"] * 1000 / gx["vertices"]
    if worker.get("bytes") and windows:
        # Without its length a window is taken to be the usual ten seconds.
        ms = sum(w.get("gx", 0) / 100 * w.get("ms", 10000) for w in windows)
        out["gx_ms_mb"] = ms / (worker["bytes"] / 1e6)
    if "room_waits" in worker:
        out["room_waits"] = worker["room_waits"]
    return out


class Store:
    def __init__(self, root):
        self.root = pathlib.Path(root)
        self.root.mkdir(parents=True, exist_ok=True)
        self.db = sqlite3.connect(self.root / "sessions.db")
        self.db.row_factory = sqlite3.Row
        self.db.execute(SCHEMA)
        columns = {c["name"] for c in self.db.execute("PRAGMA table_info(sessions)")}
        rules = self.db.execute("PRAGMA user_version").fetchone()[0]
        if not {m[0] for m in METRICS} <= columns or rules != RULES:
            self.reindex()  # the index of an earlier version of this script

    def read(self, session, name):
        path = self.root / session / f"{name}.txt"
        return path.read_text(errors="replace") if path.is_file() else ""

    def add(self, session):
        """Index a session whose files are in the store."""
        info = record(self.read(session, "session"))
        row = {
            "id": session,
            "name": info.get("name", "?"),
            "started": info.get("started"),
            "state": info.get("state", "running"),
            "halt": info.get("halt"),
            "seconds": info.get("seconds"),
            "size": info.get("size"),
            "crc32": info.get("crc32"),
            "build": info.get("build"),
            "commit_id": info.get("commit"),
            "sd_failures": info.get("sd_failures"),
        }
        row.update(metrics(self.read(session, "vm_test"), self.read(session, "vm_profile")))
        with self.db:
            self.db.execute(
                f"INSERT OR REPLACE INTO sessions ({', '.join(row)}) "
                f"VALUES ({', '.join('?' * len(row))})", list(row.values()))

    def reindex(self):
        with self.db:
            self.db.execute("DROP TABLE sessions")
            self.db.execute(SCHEMA)
            self.db.execute(f"PRAGMA user_version = {RULES}")
        for path in self.root.iterdir():
            if path.is_dir() and ID.fullmatch(path.name):
                self.add(path.name)

    def rows(self):
        """All sessions, oldest first; a session's number is its place here."""
        return self.db.execute("SELECT * FROM sessions ORDER BY id").fetchall()

    def find(self, which):
        rows = self.rows()
        if which == "last" and rows:
            return rows[-1]
        if which.isdigit() and 1 <= int(which) <= len(rows):
            return rows[int(which) - 1]
        found = [r for r in rows if r["id"] == which]
        if not found:
            raise SystemExit(f"no session {which!r}; see `list`")
        return found[0]


def pull(store, ftp, remote=REMOTE):
    """Copy sessions that are new, or had not ended when last copied."""
    try:
        names = ftp.nlst(remote)
    except ftplib.error_perm as error:
        raise SystemExit(f"no sessions on the Wii U ({error})")
    ended = {r["id"] for r in store.rows() if r["state"] == "ended"}
    added = []
    for name in sorted(n.rsplit("/", 1)[-1] for n in names):
        # Names from the network become paths here: only IDs may.
        if not ID.fullmatch(name) or name in ended:
            continue
        files = {}
        for report in FILES:
            data = bytearray()

            def keep(block, data=data):
                data.extend(block)
                if len(data) > MAX_FILE:
                    raise SystemExit(f"{name}/{report}.txt is too large")

            try:
                ftp.retrbinary(f"RETR {remote}/{name}/{report}.txt", keep)
            except (ftplib.error_perm, ftplib.error_temp):
                continue  # not written, or being written
            files[report] = bytes(data)
        if "session" not in files:
            continue
        (store.root / name).mkdir(exist_ok=True)
        for report, data in files.items():
            (store.root / name / f"{report}.txt").write_bytes(data)
        store.add(name)
        added.append(name)
    return added


def bring_in(store, folder, prefix, name, session):
    """Add reports saved by hand, from before there were sessions."""
    if not ID.fullmatch(session):
        raise SystemExit("an ID looks like 20261226-193512-name-0000")
    target = store.root / session
    if target.exists():
        raise SystemExit(f"{session} exists")
    found = [(r, pathlib.Path(folder) / f"{prefix}{r}.txt") for r in REPORTS]
    if not found[0][1].is_file():
        raise SystemExit(f"no {found[0][1]}")
    target.mkdir()
    for report, path in found:
        if path.is_file():
            shutil.copyfile(path, target / f"{report}.txt")
    test = store.read(session, "vm_test")
    halt = record(test).get("halt", "?")
    wall = (lines(test, "perf") or [{}])[0].get("wall_ms", 0)
    d = session
    (target / "session.txt").write_text(
        f"format=1\nid={session}\nname={name}\nbuild=imported\n"
        f"started={d[:4]}-{d[4:6]}-{d[6:8]} {d[9:11]}:{d[11:13]}:{d[13:15]}\n"
        f"state=ended\nhalt={halt}\nseconds={wall / 1000:.0f}\n")
    store.add(session)


def shown(value, form):
    return "-" if value is None else form.format(value)


def print_list(store, name):
    print(f"{'#':>3}  {'started':19}  {'program':22} {'time':>6}  {'fps':>6} {'speed':>6}  "
          f"{'commit':16} ended")
    for number, r in enumerate(store.rows(), 1):
        if name and name.lower() not in r["name"].lower():
            continue
        end = r["halt"] if r["state"] == "ended" else "NO (open, or crashed)"
        if r["sd_failures"]:
            end += f", {r['sd_failures']} SD card files not saved"
        speed = "-" if r["speed"] is None else f"{r['speed']:.1f}%"
        print(f"{number:>3}  {r['started'] or '?':19}  {r['name'][:22]:22} "
              f"{shown(r['seconds'], '{:.0f}s'):>6}  {shown(r['fps'], '{:.1f}'):>6} {speed:>6}  "
              f"{(r['commit_id'] or '-')[:16]:16} {end}")


def print_compare(rows):
    print(f"{'':26}" + "".join(f"{r['started'][5:16] if r['started'] else '?':>16}" for r in rows))
    for key, heading in (("name", "program"), ("commit_id", "commit"), ("crc32", "crc32")):
        print(f"{heading:26}" + "".join(f"{(r[key] or '-')[:15]:>16}" for r in rows))
    for key, heading, form in METRICS:
        print(f"{heading:26}" + "".join(f"{shown(r[key], form):>16}" for r in rows))
    print("\nFrames, speed and shares are medians of the slowest half of each run.")
    if len({r["crc32"] for r in rows if r["crc32"]}) > 1:
        print("These are different programs, or different versions of one.")


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    commands = parser.add_subparsers(dest="command", required=True)
    p = commands.add_parser("pull", help="copy new sessions from a Wii U")
    p.add_argument("host", nargs="?", default=os.environ.get("TUCUXI_WIIU"))
    p = commands.add_parser("list", help="every session, numbered")
    p.add_argument("name", nargs="?")
    p = commands.add_parser("show", help="one session's files")
    p.add_argument("session")
    p = commands.add_parser("compare", help="sessions side by side")
    p.add_argument("session", nargs="+")
    p = commands.add_parser("import", help="add reports saved by hand")
    p.add_argument("folder")
    p.add_argument("--prefix", default="")
    p.add_argument("--name", required=True)
    p.add_argument("--id", required=True)
    commands.add_parser("reindex", help="rebuild the index from the files")
    args = parser.parse_args(argv)

    store = Store(os.environ.get("TUCUXI_SESSIONS") or
                  pathlib.Path.home() / ".tucuxi" / "sessions")
    if args.command == "pull":
        if not args.host:
            parser.error("give the Wii U's address, or set TUCUXI_WIIU")
        with ftplib.FTP(args.host, timeout=20) as ftp:
            ftp.login()
            added = pull(store, ftp)
        print(f"{len(added)} new or updated")
        print_list(store, None)
    elif args.command == "list":
        print_list(store, args.name)
    elif args.command == "show":
        session = store.find(args.session)["id"]
        for name in FILES:
            print(f"== {store.root / session / name}.txt\n{store.read(session, name)}")
    elif args.command == "compare":
        print_compare([store.find(s) for s in args.session])
    elif args.command == "import":
        bring_in(store, args.folder, args.prefix, args.name, args.id)
    elif args.command == "reindex":
        store.reindex()
    return 0


if __name__ == "__main__":
    sys.exit(main())
