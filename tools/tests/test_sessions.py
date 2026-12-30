# SPDX-License-Identifier: GPL-2.0-or-later
import contextlib
import ftplib
import importlib.util
import io
import pathlib
import tempfile
import unittest

_path = pathlib.Path(__file__).resolve().parents[1] / "sessions.py"
_spec = importlib.util.spec_from_file_location("sessions", _path)
sessions = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(sessions)

A = "20261226-193512-classicube-3f2a"
B = "20261226-201500-openhcl-0001"


def session(name, state="ended"):
    text = f"format=1\nid=x\nname={name}\nsize=5\ncrc32=000000AB\n" \
           f"started=2026-12-26 19:35:12\nstate={state}\n"
    return text + ("halt=sc\nseconds=40\nsd_failures=0\n" if state == "ended" else "")


PROFILE = """window at_s=0 ms=10000 pictures=600 vertices=600 speed=100% mips=9.0 native=10.0%
window at_s=10 ms=10000 pictures=20 vertices=2000000 speed=4% mips=9.0 gpu_ms=40.0 native=50.0% gx=10.0%
window at_s=20 ms=10000 pictures=30 vertices=3000000 speed=6% mips=9.0 gpu_ms=50.5 native=60.0% gx=20.0%
window at_s=30 ms=5000 pictures=0 vertices=0 speed=1% mips=9.0 native=90.0%
"""
TEST = """halt=sc
gx primitives=1 vertices=5000600 frames=650
gx_thread core=0 bytes=100000000 room_waits=7 busy_ms=2000
"""


class FakeFtp:
    def __init__(self, files):
        self.files = files
        self.read = []

    def nlst(self, path):
        return sorted({f"{path}/{name.split('/')[0]}" for name in self.files})

    def retrbinary(self, command, callback):
        name = command[len(f"RETR {sessions.REMOTE}/"):]
        self.read.append(name)
        if name not in self.files:
            raise ftplib.error_perm("550")
        callback(self.files[name].encode())


class SessionsTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = pathlib.Path(folder.name) / "store"
        self.store = sessions.Store(self.root)
        self.addCleanup(lambda: self.store.db.close())

    def test_metrics_come_from_the_slowest_half_without_the_last_window(self):
        m = sessions.metrics(TEST, PROFILE)
        self.assertAlmostEqual(m["fps"], 2.5)
        self.assertAlmostEqual(m["speed"], 5)
        self.assertAlmostEqual(m["vertices_s"], 250000)
        self.assertAlmostEqual(m["vertices_frame"], 100000)
        self.assertAlmostEqual(m["p_native"], 55)
        self.assertAlmostEqual(m["gpu_ms"], 45.25)
        self.assertAlmostEqual(m["gx_ms_mb"], 30)
        self.assertAlmostEqual(m["worker_us"], 0.4, places=3)
        self.assertEqual(m["room_waits"], 7)
        self.assertNotIn("draws_peak", m)

    def test_metrics_have_the_draws_a_frame_needed(self):
        m = sessions.metrics("gx frames=2 vertices=8 dropped_draws=30\n"
                             "gx_draws limit=2048 peak=2078\n", "")
        self.assertEqual((m["draws_peak"], m["draws_limit"], m["draws_dropped"]),
                         (2078, 2048, 30))

    def test_an_index_from_before_a_metric_is_made_again(self):
        (self.root / A).mkdir()
        (self.root / A / "session.txt").write_text(session("ClassiCube"))
        with self.store.db:
            self.store.db.execute("DROP TABLE sessions")
            self.store.db.execute("CREATE TABLE sessions (id TEXT PRIMARY KEY, started TEXT)")
        store = sessions.Store(self.root)
        self.addCleanup(store.db.close)
        self.assertEqual([r["name"] for r in store.rows()], ["ClassiCube"])

    def test_a_window_with_the_home_menu_open_does_not_move_the_result(self):
        line = "window at_s=0 ms=10000 pictures={} vertices=7000000 speed={}% publish={}%\n"
        text = line.format(5, 1, 90) + line.format(35, 6, 0.5) * 5
        m = sessions.metrics("", text)
        self.assertAlmostEqual(m["fps"], 3.5)
        self.assertAlmostEqual(m["p_publish"], 0.5)

    def test_frames_that_were_never_shown_do_not_count_in_older_reports(self):
        # Up to 0.6.0 a window counted every finished frame, also those that
        # only made a texture: here two for each picture.
        window = "window at_s=0 ms=10000 frames=480 vertices=2400000 speed=40%\n"
        test = "gx vertices=17080404 frames=5478\nthreads frame_ms=9 published=2739\n"
        m = sessions.metrics(test, window)
        self.assertAlmostEqual(m["fps"], 24)
        self.assertAlmostEqual(m["vertices_frame"], 10000)
        m = sessions.metrics(test, window.replace("frames", "pictures"))
        self.assertAlmostEqual(m["fps"], 48)
        self.assertAlmostEqual(sessions.metrics("", window)["fps"], 48)
        self.assertAlmostEqual(sessions.metrics(test, "")["vertices_frame"], 6236, places=0)

    def test_an_index_with_other_rules_is_made_again(self):
        (self.root / A).mkdir()
        (self.root / A / "session.txt").write_text(session("ClassiCube"))
        self.store.reindex()
        with self.store.db:
            self.store.db.execute("UPDATE sessions SET name = 'old'")
            self.store.db.execute("PRAGMA user_version = 0")
        store = sessions.Store(self.root)
        self.addCleanup(store.db.close)
        self.assertEqual([r["name"] for r in store.rows()], ["ClassiCube"])

    def test_reports_without_window_counts_give_no_frame_rate(self):
        m = sessions.metrics(TEST, "window at_s=0 speed=4% mips=9.0 gx=10.0%\n")
        self.assertNotIn("fps", m)
        self.assertAlmostEqual(m["gx_ms_mb"], 10)
        self.assertEqual(sessions.metrics("", ""), {})

    def test_pull_adds_each_session_once_and_updates_running_ones(self):
        ftp = FakeFtp({f"{A}/session.txt": session("ClassiCube"),
                       f"{A}/vm_test.txt": TEST, f"{A}/vm_profile.txt": PROFILE,
                       f"{B}/session.txt": session("OpenHCL", "running")})
        self.assertEqual(sessions.pull(self.store, ftp), [A, B])
        self.assertAlmostEqual(self.store.find("1")["fps"], 2.5)
        self.assertEqual(self.store.find("last")["state"], "running")
        ftp.files[f"{B}/session.txt"] = session("OpenHCL")
        self.assertEqual(sessions.pull(self.store, ftp), [B])
        self.assertEqual(self.store.find(B)["halt"], "sc")
        self.assertEqual(sessions.pull(self.store, ftp), [])

    def test_pull_ignores_names_that_are_not_ids(self):
        ftp = FakeFtp({"../session.txt": session("x"), "..x/session.txt": session("x"),
                       "notes/session.txt": session("x")})
        self.assertEqual(sessions.pull(self.store, ftp), [])
        self.assertEqual(ftp.read, [])

    def test_the_index_can_be_rebuilt(self):
        ftp = FakeFtp({f"{A}/session.txt": session("ClassiCube"),
                       f"{A}/vm_test.txt": TEST, f"{A}/vm_profile.txt": PROFILE})
        sessions.pull(self.store, ftp)
        before = [tuple(r) for r in self.store.rows()]
        self.store.reindex()
        self.assertEqual([tuple(r) for r in self.store.rows()], before)

    def test_import_list_and_compare(self):
        old = self.root.parent / "old"
        old.mkdir()
        (old / "cc2_vm_test.txt").write_text(TEST + "perf wall_ms=40000\n")
        sessions.bring_in(self.store, old, "cc2_", "ClassiCube", A)
        with self.assertRaises(SystemExit):
            sessions.bring_in(self.store, old, "cc2_", "ClassiCube", A)
        with self.assertRaises(SystemExit):
            sessions.bring_in(self.store, old, "cc2_", "ClassiCube", "../x")
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            sessions.print_list(self.store, "classi")
            sessions.print_compare([self.store.find("1"), self.store.find(A)])
        self.assertIn("40s", out.getvalue())
        self.assertIn("vertices per picture", out.getvalue())


if __name__ == "__main__":
    unittest.main()
