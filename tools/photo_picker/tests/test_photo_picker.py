#!/usr/bin/env python3
"""Host tests for tools/photo_picker: the state folder, the older layout, HEIC conversion, the
board export, the zip import, the upload diff, the port refusals, the card jobs and the server.

Run: python3 -E -P tools/photo_picker/tests/test_photo_picker.py   (make -C test/host test runs it)
(-E -P instead of -I: Pillow may live in the user site packages, which -I hides.)
No test opens a real USB port: the port pattern points at a folder that does not exist, and the
card is a fake.
"""
import hashlib
import http.client
import json
import os
import shutil
import subprocess
import sys
import tempfile
import threading
import time
import unittest
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
PKG = os.path.dirname(HERE)
sys.path.insert(0, PKG)
NO_PORTS = os.path.join(tempfile.gettempdir(), "photo-picker-no-such-dir", "cu.usbmodem*")
os.environ["PHOTO_PICKER_PORT_GLOB"] = NO_PORTS

try:
    from PIL import Image
except ImportError:
    sys.exit(f"Pillow is missing for {sys.executable}: {sys.executable} -m pip install --user Pillow")

import board_upload  # noqa: E402
import photolib  # noqa: E402
import server  # noqa: E402


def make_photo(path, w=800, h=600, color=(200, 40, 40), date=None, orientation=None, fmt=None):
    img = Image.new("RGB", (w, h), color)
    exif = Image.Exif()
    if date:
        exif[306] = date
    if orientation:
        exif[0x0112] = orientation
    kw = {"exif": exif.tobytes()} if (date or orientation) else {}
    img.save(path, fmt or ("PNG" if path.lower().endswith(".png") else "JPEG"), **kw)
    return path


def snapshot(folder):
    """Every file under folder except the tool's state folder: {relative path: (size, mtime, sha1)}."""
    out = {}
    for d, dirs, files in os.walk(folder):
        dirs[:] = [x for x in dirs if x != photolib.STATE_DIR]
        for f in files:
            p = os.path.join(d, f)
            with open(p, "rb") as fh:
                digest = hashlib.sha1(fh.read()).hexdigest()
            st = os.stat(p)
            out[os.path.relpath(p, folder)] = (st.st_size, st.st_mtime_ns, digest)
    return out


def tools_for(folder):
    paths = photolib.Paths(folder)
    lib = photolib.Library(paths)
    return paths, lib, photolib.MetaCache(paths, lib), photolib.Thumbs(paths, lib)


class TempDir(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="pp-test-")
        self.folder = os.path.join(self.tmp, "My photos")
        os.makedirs(self.folder)

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)


class TestStateFolder(TempDir):
    def test_photos_are_read_and_state_goes_to_the_state_folder(self):
        make_photo(os.path.join(self.folder, "a.jpg"), date="2021:05:03 10:00:00")
        make_photo(os.path.join(self.folder, "b.png"), 600, 900, (20, 120, 220))
        make_photo(os.path.join(self.folder, "C.JPEG"), 640, 640)
        with open(os.path.join(self.folder, "notes.txt"), "w") as f:
            f.write("not a photo")
        os.makedirs(os.path.join(self.folder, "sub"))
        make_photo(os.path.join(self.folder, "sub", "d.jpg"))
        make_photo(os.path.join(self.folder, ".hidden.jpg"))
        before = snapshot(self.folder)

        paths, lib, meta, thumbs = tools_for(self.folder)
        self.assertEqual(paths.layout, "folder")
        self.assertEqual(paths.state, os.path.join(self.folder, ".photo-picker"))
        self.assertEqual(sorted(lib.sources()), ["C.JPEG", "a.jpg", "b.png"])
        photos = meta.all()
        self.assertEqual([p["date"] for p in photos if p["name"] == "a.jpg"], ["20210503"])
        for n in lib.sources():
            thumbs.get(n, "sm")
        state = photolib.load_state(paths)
        state["photos"]["b.png"] = {"picked": False, "crop": None}
        photolib.save_state(paths, state)
        res = photolib.export_board(paths, lib, meta)
        self.assertEqual(res["count"], 2)
        self.assertTrue(os.path.isfile(os.path.join(paths.state, "picks.json")))
        self.assertTrue(os.path.isdir(os.path.join(paths.state, "board")))
        self.assertTrue(os.listdir(paths.thumbs))
        self.assertEqual(snapshot(self.folder), before, "the photos folder must not change")

    def test_older_layout_uses_originals_and_picks_json_in_place(self):
        orig = os.path.join(self.folder, "originals")
        os.makedirs(orig)
        make_photo(os.path.join(orig, "20230529_190819.jpg"), 1600, 1200)
        make_photo(os.path.join(orig, "20230603_152137.jpg"), 1200, 1600)
        picks = {"version": 1, "photos": {
            "20230529_190819.jpg": {"picked": True, "crop": {"x": 0.0, "y": 0.17898, "w": 1.0, "h": 0.75}, "batch": "2026-12-03"},
            "20230603_152137.jpg": {"picked": False, "crop": None}}, "pairs": []}
        with open(os.path.join(self.folder, "picks.json"), "w") as f:
            json.dump(picks, f)
        paths, lib, meta, _ = tools_for(self.folder)
        self.assertEqual(paths.layout, "legacy")
        self.assertEqual(paths.picks, os.path.join(self.folder, "picks.json"))
        self.assertEqual(paths.board, os.path.join(self.folder, "board"))
        state = photolib.load_state(paths)
        self.assertEqual(state["photos"]["20230529_190819.jpg"]["batch"], "2026-12-03")
        self.assertEqual(state["photos"]["20230529_190819.jpg"]["crop"]["y"], 0.17898)
        res = photolib.export_board(paths, lib, meta)
        self.assertEqual(res["files"], ["20230529_20230529_190819.jpg"])
        self.assertTrue(os.path.isfile(os.path.join(self.folder, "board", "20230529_20230529_190819.jpg")))
        self.assertFalse(os.path.exists(os.path.join(self.folder, photolib.STATE_DIR)))


class TestHeic(TempDir):
    def test_heic_is_converted_once_into_the_state_folder_with_a_stub(self):
        stub_dir = os.path.join(self.tmp, "bin")
        os.makedirs(stub_dir)
        calls = os.path.join(self.tmp, "calls.log")
        stub = os.path.join(stub_dir, "sips")
        with open(stub, "w") as f:
            # sips -s format jpeg -s formatOptions 95 SRC --out OUT: the "HEIC" here is a JPEG, so copy it
            f.write(f'#!/bin/sh\necho "$@" >> "{calls}"\ncp "$7" "$9"\n')
        os.chmod(stub, 0o755)
        make_photo(os.path.join(self.folder, "IMG_0001.HEIC"), 900, 1200, date="2022:07:10 12:22:04", fmt="JPEG")
        before = snapshot(self.folder)
        old = photolib.SIPS
        photolib.SIPS = stub
        try:
            paths, lib, meta, thumbs = tools_for(self.folder)
            self.assertEqual(list(lib.sources()), ["IMG_0001.HEIC"])
            photos = meta.all()
            self.assertEqual((photos[0]["w"], photos[0]["h"], photos[0]["date"]), (900, 1200, "20220710"))
            readable = lib.readable("IMG_0001.HEIC")
            self.assertTrue(readable.startswith(paths.converted + os.sep))
            thumbs.get("IMG_0001.HEIC", "lg")
            res = photolib.export_board(paths, lib, meta)
            self.assertEqual(res["files"], ["20220710_IMG_0001.jpg"])
            with open(calls) as f:
                self.assertEqual(len(f.read().splitlines()), 1, "converted once, then reused")
        finally:
            photolib.SIPS = old
        self.assertEqual(snapshot(self.folder), before)

    @unittest.skipUnless(os.path.exists("/usr/bin/sips"), "needs macOS sips")
    def test_real_sips_reads_a_heic_made_by_sips(self):
        jpg = make_photo(os.path.join(self.tmp, "src.jpg"), 640, 480, (30, 160, 90))
        heic = os.path.join(self.folder, "IMG_0002.heic")
        r = subprocess.run(["/usr/bin/sips", "-s", "format", "heic", jpg, "--out", heic], capture_output=True, text=True)
        if r.returncode != 0 or not os.path.exists(heic):
            self.skipTest("this sips cannot write HEIC: " + r.stderr.strip())
        with open(heic, "rb") as f:
            self.assertEqual(f.read(12)[4:8], b"ftyp")
        paths, lib, meta, _ = tools_for(self.folder)
        photos = meta.all()
        self.assertNotIn("error", photos[0])
        self.assertEqual((photos[0]["w"], photos[0]["h"]), (640, 480))
        res = photolib.export_board(paths, lib, meta)
        self.assertEqual(res["count"], 1)
        with Image.open(os.path.join(paths.board, res["files"][0])) as im:
            r, g, b = im.convert("RGB").getpixel((240, 240))
        self.assertTrue(g > r + 60 and g > b + 30, (r, g, b))


def is_baseline_jpeg(path):
    with open(path, "rb") as f:
        data = f.read()
    return data[:2] == b"\xff\xd8" and b"\xff\xc0" in data and b"\xff\xc2" not in data


class TestExport(TempDir):
    def test_export_is_480_baseline_jpeg_for_photos_and_pairs(self):
        make_photo(os.path.join(self.folder, "wide.jpg"), 1600, 900, (220, 30, 30), date="2020:01:02 03:04:05")
        make_photo(os.path.join(self.folder, "left.jpg"), 600, 1200, (30, 30, 220), date="2021:03:04 00:00:00")
        make_photo(os.path.join(self.folder, "right.png"), 600, 1200, (30, 200, 30))
        make_photo(os.path.join(self.folder, "turned.jpg"), 800, 400, (240, 240, 0), orientation=6)
        paths, lib, meta, _ = tools_for(self.folder)
        info = {p["name"]: p for p in meta.all()}
        self.assertEqual((info["turned.jpg"]["w"], info["turned.jpg"]["h"]), (400, 800), "EXIF orientation applied")
        state = photolib.empty_state()
        state["pairs"].append({"id": photolib.pair_id("left.jpg", "right.png"), "picked": True,
                               "left": {"photo": "left.jpg", "crop": None}, "right": {"photo": "right.png", "crop": None}})
        state["photos"]["left.jpg"] = {"picked": False, "crop": None}
        state["photos"]["right.png"] = {"picked": False, "crop": None}
        photolib.save_state(paths, state)
        res = photolib.export_board(paths, lib, meta)
        self.assertEqual(res["errors"], [])
        self.assertEqual((res["photos"], res["pairs"]), (2, 1))
        pair_file = [f for f in res["files"] if "_pair_" in f][0]
        self.assertTrue(pair_file.startswith("20210304_pair_left_right"))
        for f in res["files"]:
            p = os.path.join(paths.board, f)
            with Image.open(p) as im:
                self.assertEqual((im.format, im.size, im.mode), ("JPEG", (480, 480), "RGB"))
                self.assertFalse(im.info.get("progressive") or im.info.get("progression"))
            self.assertTrue(is_baseline_jpeg(p), f)
            self.assertTrue(photolib.BOARD_NAME_RE.match(f), f)
        with Image.open(os.path.join(paths.board, pair_file)) as im:
            lr, lg, lb = im.getpixel((100, 240))
            rr, rg, rb = im.getpixel((380, 240))
        self.assertTrue(lb > 150 and lr < 80, "left half is the left photo")
        self.assertTrue(rg > 150 and rr < 80, "right half is the right photo")

    def test_long_names_are_cut_to_what_the_board_accepts(self):
        long = "x" * 120 + ".jpg"
        name = photolib.solo_file_name(long, "20240101")
        self.assertLessEqual(len(name), 80)
        self.assertTrue(photolib.BOARD_NAME_RE.match(name))
        self.assertTrue(name.startswith("20240101_xxx"))
        self.assertNotEqual(name, photolib.solo_file_name("y" + long, "20240101"))
        self.assertEqual(photolib.solo_file_name("20230529_190819.jpg", "20230529"), "20230529_20230529_190819.jpg")


class TestZipImport(TempDir):
    def test_zip_photos_go_to_the_state_folder_and_duplicates_are_skipped(self):
        make_photo(os.path.join(self.folder, "a.jpg"))
        src = os.path.join(self.tmp, "zipsrc")
        os.makedirs(src)
        make_photo(os.path.join(src, "new.jpg"), color=(1, 2, 3))
        shutil.copy(os.path.join(self.folder, "a.jpg"), os.path.join(src, "copy-of-a.jpg"))
        zpath = os.path.join(self.tmp, "Photos-001.zip")
        with zipfile.ZipFile(zpath, "w") as z:
            for n in ("new.jpg", "copy-of-a.jpg"):
                z.write(os.path.join(src, n), f"Album/{n}")
            z.writestr("Album/a.jpg", b"same name")
            z.writestr("Album/metadata.json", b"{}")
        before = snapshot(self.folder)
        paths, lib, _, _ = tools_for(self.folder)
        res = photolib.import_zip(paths, [zpath])
        self.assertEqual(res["added"], ["new.jpg"])
        self.assertEqual(res["same_content"], ["copy-of-a.jpg"])
        self.assertEqual(res["same_name"], ["a.jpg"])
        self.assertEqual(res["other"], ["metadata.json"])
        self.assertTrue(os.path.isfile(os.path.join(paths.state, "imported", "new.jpg")))
        self.assertEqual(sorted(lib.sources()), ["a.jpg", "new.jpg"])
        self.assertEqual(snapshot(self.folder), before)


class TestUploadPlan(unittest.TestCase):
    def test_new_changed_same_extra_other(self):
        local = {"a.jpg": 10, "b.jpg": 20, "c.jpg": 30}
        card = {"a.jpg": 10, "b.jpg": 21, "old.jpg": 5, "OLD2.JPEG": 6, "notes.txt": 3}
        plan = board_upload.plan_upload(local, card)
        self.assertEqual(plan, {"new": ["c.jpg"], "changed": ["b.jpg"], "same": ["a.jpg"],
                                "extra": ["OLD2.JPEG", "old.jpg"], "other": ["notes.txt"]})

    def test_same_size_but_new_content_since_the_last_upload_counts_as_changed(self):
        local = {"a.jpg": 10, "b.jpg": 10}
        card = {"a.jpg": 10, "b.jpg": 10}
        manifest = {"a.jpg": {"size": 10, "crc": 111}, "b.jpg": {"size": 10, "crc": 222}}
        crcs = {"a.jpg": 999, "b.jpg": 222}
        plan = board_upload.plan_upload(local, card, manifest, crcs.get)
        self.assertEqual((plan["changed"], plan["same"]), (["a.jpg"], ["b.jpg"]))


class TestPortRefusals(unittest.TestCase):
    def test_no_board(self):
        with self.assertRaises(board_upload.BoardError) as cm:
            board_upload.find_board_port()  # the test pattern matches nothing
        self.assertEqual(cm.exception.code, "no-board")
        self.assertIn("No board found", str(cm.exception))

    def test_several_ports(self):
        with self.assertRaises(board_upload.BoardError) as cm:
            board_upload.find_board_port(glob_fn=lambda p: ["/dev/cu.usbmodem2", "/dev/cu.usbmodem1"], holders_fn=lambda p: [])
        self.assertEqual(cm.exception.code, "several")
        self.assertIn("/dev/cu.usbmodem1, /dev/cu.usbmodem2", str(cm.exception))

    def test_busy_port_from_a_fake_holder(self):
        with self.assertRaises(board_upload.BoardError) as cm:
            board_upload.find_board_port(glob_fn=lambda p: ["/dev/cu.usbmodem1"], holders_fn=lambda p: [(4242, "idf.py")])
        self.assertEqual(cm.exception.code, "busy")
        self.assertIn("idf.py, PID 4242", str(cm.exception))

    def test_one_free_port(self):
        self.assertEqual(board_upload.find_board_port(glob_fn=lambda p: ["/dev/cu.usbmodem9"], holders_fn=lambda p: []),
                         "/dev/cu.usbmodem9")

    @unittest.skipUnless(os.path.exists("/usr/sbin/lsof"), "needs lsof")
    def test_busy_port_seen_by_lsof(self):
        master, slave = os.openpty()
        tty = os.ttyname(slave)
        holder = subprocess.Popen(["/bin/sleep", "30"], stdin=slave, stdout=subprocess.DEVNULL)
        try:
            time.sleep(0.3)
            holders = board_upload.port_holders(tty)
            self.assertIn(holder.pid, [pid for pid, _ in holders])
            with self.assertRaises(board_upload.BoardError) as cm:
                board_upload.find_board_port(glob_fn=lambda p: [tty])
            self.assertEqual(cm.exception.code, "busy")
        finally:
            holder.kill()
            holder.wait()
            os.close(master)
            os.close(slave)


class FakeCard:
    """The card as a dict {name: bytes}; put can be held with an event to test one job at a time."""

    def __init__(self, files, gate=None):
        self.files = files
        self.gate = gate
        self.puts, self.removes, self.closed = [], [], 0

    def __call__(self, port):  # used as the card factory
        self.port = port
        return self

    def hello(self):
        return 16384, 1 << 20

    def list(self, folder="pictures"):
        return {n: len(b) for n, b in self.files.items()}

    def put(self, path, name):
        if self.gate:
            self.gate.wait(10)
        with open(path, "rb") as f:
            self.files[name] = f.read()
        self.puts.append(name)

    def remove(self, name):
        del self.files[name]
        self.removes.append(name)

    def close(self):
        self.closed += 1


class TestCardJobs(TempDir):
    def setUp(self):
        super().setUp()
        for i, c in enumerate([(200, 0, 0), (0, 200, 0), (0, 0, 200)]):
            make_photo(os.path.join(self.folder, f"p{i}.jpg"), 640, 480, c, date=f"2021:01:0{i + 1} 00:00:00")
        self.paths, self.lib, self.meta, _ = tools_for(self.folder)

    def export(self):
        return photolib.export_board(self.paths, self.lib, self.meta)

    def jobs(self, card):
        return board_upload.CardJobs(self.paths, self.export, card_factory=card,
                                     find_port=lambda: "/dev/cu.usbmodemFAKE")

    def test_upload_sends_new_and_changed_lists_extra_then_removes_only_confirmed(self):
        self.export()
        exported = photolib.board_files(self.paths)
        same = "20210101_p0.jpg"
        with open(os.path.join(self.paths.board, same), "rb") as f:
            same_bytes = f.read()
        card = FakeCard({same: same_bytes, "20210102_p1.jpg": b"old", "20190101_gone.jpg": b"x" * 50, "readme.txt": b"t"})
        jobs = self.jobs(card)
        self.assertTrue(jobs.start_upload())
        self.assertTrue(jobs.wait(30))
        st = jobs.snapshot()
        self.assertEqual(st["phase"], "done", st)
        self.assertEqual(sorted(card.puts), ["20210102_p1.jpg", "20210103_p2.jpg"])
        self.assertEqual((st["new"], st["changed"], st["same"]), (1, 1, 1))
        self.assertEqual(st["extra"], [{"name": "20190101_gone.jpg", "size": 50}])
        self.assertEqual(st["other"], ["readme.txt"])
        self.assertEqual(card.closed, 1)
        self.assertEqual(sorted(board_upload.load_manifest(self.paths)), ["20210102_p1.jpg", "20210103_p2.jpg"])
        self.assertEqual(set(exported), {same, "20210102_p1.jpg", "20210103_p2.jpg"})
        self.assertNotIn("20190101_gone.jpg", card.removes, "nothing is removed without the second step")

        with self.assertRaises(ValueError):
            jobs.start_remove(["readme.txt"])
        with self.assertRaises(ValueError):
            jobs.start_remove([same])
        self.assertTrue(jobs.start_remove(["20190101_gone.jpg"]))
        self.assertTrue(jobs.wait(30))
        st = jobs.snapshot()
        self.assertEqual((st["kind"], st["phase"], st["removed"]), ("remove", "done", ["20190101_gone.jpg"]))
        self.assertEqual(sorted(card.files), [same, "20210102_p1.jpg", "20210103_p2.jpg", "readme.txt"])

        # a second upload finds nothing to send
        card.puts.clear()
        self.assertTrue(jobs.start_upload())
        self.assertTrue(jobs.wait(30))
        st = jobs.snapshot()
        self.assertEqual((st["phase"], st["total"], card.puts), ("done", 0, []))

    def test_only_one_job_at_a_time(self):
        gate = threading.Event()
        card = FakeCard({}, gate)
        jobs = self.jobs(card)
        self.assertTrue(jobs.start_upload())
        deadline = time.time() + 20
        while jobs.snapshot()["phase"] != "uploading" and time.time() < deadline:
            time.sleep(0.02)
        self.assertFalse(jobs.start_upload(), "a second upload must wait for the first")
        jobs.extra = ["x.jpg"]
        self.assertFalse(jobs.start_remove(["x.jpg"]))
        gate.set()
        self.assertTrue(jobs.wait(30))
        self.assertEqual(jobs.snapshot()["phase"], "done")

    def test_no_board_stops_before_touching_anything(self):
        jobs = board_upload.CardJobs(self.paths, self.export, card_factory=lambda p: self.fail("no card"))
        self.assertTrue(jobs.start_upload())
        self.assertTrue(jobs.wait(30))
        st = jobs.snapshot()
        self.assertEqual((st["phase"], st["code"]), ("error", "no-board"))
        self.assertTrue(os.path.isdir(self.paths.board), "the export still ran")


UPLOAD_SIM = os.path.join(PKG, "..", "..", "test", "host", "build", "upload_sim")


@unittest.skipUnless(os.path.exists(UPLOAD_SIM), "needs test/host/build/upload_sim (make -C test/host test builds it)")
class TestWithUploadSimulator(TempDir):
    """The real SerialCard and sd_upload.py against the firmware's upload code over a pseudo terminal."""

    def setUp(self):
        super().setUp()
        for i, c in enumerate([(200, 0, 0), (0, 200, 0), (0, 0, 200)]):
            make_photo(os.path.join(self.folder, f"p{i}.jpg"), 640, 480, c, date=f"2021:01:0{i + 1} 00:00:00")
        self.paths, self.lib, self.meta, _ = tools_for(self.folder)
        # a short relative mount: the firmware caps a folder path at 32 characters (UP_DIR_MAX)
        self.mount = os.path.join(self.tmp, "sd")
        os.makedirs(os.path.join(self.mount, "pictures"))
        with open(os.path.join(self.mount, "pictures", "20190101_gone.jpg"), "wb") as f:
            f.write(b"\xff\xd8 not in the export")
        self.sim = subprocess.Popen([os.path.abspath(UPLOAD_SIM), "sd"], stderr=subprocess.PIPE, cwd=self.tmp)
        self.port = self.sim.stderr.readline().decode().strip()
        self.assertTrue(self.port.startswith("/dev/"), self.port)

    def tearDown(self):
        self.sim.terminate()
        self.sim.wait(timeout=5)
        self.sim.stderr.close()
        super().tearDown()

    def test_upload_list_and_remove_through_the_protocol(self):
        # the simulator holds its own end of the pseudo terminal, so skip the lsof check here
        find = lambda: board_upload.find_board_port(glob_fn=lambda p: [self.port], holders_fn=lambda p: [])
        jobs = board_upload.CardJobs(self.paths, lambda: photolib.export_board(self.paths, self.lib, self.meta), find_port=find)
        self.assertTrue(jobs.start_upload())
        self.assertTrue(jobs.wait(120))
        st = jobs.snapshot()
        self.assertEqual(st["phase"], "done", st)
        self.assertEqual((st["new"], st["total"], len(st["uploaded"])), (3, 3, 3))
        self.assertEqual([e["name"] for e in st["extra"]], ["20190101_gone.jpg"])
        for name in photolib.board_files(self.paths):
            with open(os.path.join(self.paths.board, name), "rb") as a, open(os.path.join(self.mount, "pictures", name), "rb") as b:
                self.assertEqual(a.read(), b.read(), name)
        self.assertTrue(os.path.exists(os.path.join(self.mount, "pictures", "20190101_gone.jpg")))

        self.assertTrue(jobs.start_upload())
        self.assertTrue(jobs.wait(120))
        self.assertEqual((jobs.snapshot()["total"], jobs.snapshot()["same"]), (0, 3))

        self.assertTrue(jobs.start_remove(["20190101_gone.jpg"]))
        self.assertTrue(jobs.wait(60))
        st = jobs.snapshot()
        self.assertEqual((st["phase"], st["removed"]), ("done", ["20190101_gone.jpg"]), st)
        self.assertEqual(sorted(os.listdir(os.path.join(self.mount, "pictures"))), sorted(photolib.board_files(self.paths)))


class TestServer(TempDir):
    def setUp(self):
        super().setUp()
        make_photo(os.path.join(self.folder, "a.jpg"), date="2021:05:03 10:00:00")
        self.app = server.App(self.folder)
        self.srv = server.make_server(self.app)
        self.port = self.srv.server_address[1]
        threading.Thread(target=self.srv.serve_forever, daemon=True).start()

    def tearDown(self):
        self.srv.shutdown()
        self.srv.server_close()
        super().tearDown()

    def call(self, method, path, body=None, host=None, write=True):
        c = http.client.HTTPConnection("127.0.0.1", self.port, timeout=30)
        headers = {"Host": host or f"127.0.0.1:{self.port}", "Content-Type": "application/json"}
        if write:
            headers["X-Photo-Picker"] = "1"
        c.request(method, path, body=json.dumps(body) if body is not None else None, headers=headers)
        r = c.getresponse()
        data = r.read()
        c.close()
        ctype = r.getheader("Content-Type") or ""
        return r.status, (json.loads(data) if ctype.startswith("application/json") else data)

    def test_listens_on_loopback_only(self):
        self.assertEqual(self.srv.server_address[0], "127.0.0.1")

    def test_page_photos_and_state(self):
        st, body = self.call("GET", "/")
        self.assertEqual(st, 200)
        self.assertIn(b"Upload to board", body)
        self.assertNotIn(b"bench:", body)
        st, data = self.call("GET", "/api/photos")
        self.assertEqual(st, 200)
        self.assertEqual([p["name"] for p in data["photos"]], ["a.jpg"])
        self.assertEqual(data["paths"]["state"], os.path.join(self.folder, ".photo-picker"))
        st, img = self.call("GET", "/thumb/sm/a.jpg")
        self.assertEqual(st, 200)
        self.assertEqual(img[:2], b"\xff\xd8")
        state = {"version": 1, "photos": {"a.jpg": {"picked": True, "crop": {"x": 0.1, "y": 0, "w": 0.75, "h": 1}}}, "pairs": []}
        st, _ = self.call("PUT", "/api/state", state)
        self.assertEqual(st, 200)
        with open(os.path.join(self.folder, ".photo-picker", "picks.json")) as f:
            self.assertEqual(json.load(f)["photos"]["a.jpg"]["crop"]["x"], 0.1)

    def test_other_sites_cannot_write_or_read(self):
        st, _ = self.call("PUT", "/api/state", {"photos": {}}, write=False)
        self.assertEqual(st, 403)
        st, _ = self.call("GET", "/api/photos", host="evil.example:80")
        self.assertEqual(st, 403)
        st, _ = self.call("POST", "/api/upload", {}, host=f"evil.example:{self.port}")
        self.assertEqual(st, 403)
        self.assertFalse(os.path.exists(os.path.join(self.folder, ".photo-picker", "picks.json")))

    def test_export_then_upload_with_no_board_says_so(self):
        st, res = self.call("POST", "/api/export", {})
        self.assertEqual((st, res["count"]), (200, 1))
        st, _ = self.call("POST", "/api/upload", {})
        self.assertEqual(st, 202)
        self.assertTrue(self.app.jobs.wait(30))
        st, s = self.call("GET", "/api/upload")
        self.assertEqual((s["phase"], s["code"]), ("error", "no-board"))
        self.assertIn("No board found", s["message"])
        st, err = self.call("POST", "/api/remove", {"names": ["20210503_a.jpg"]})
        self.assertEqual(st, 400, "nothing to remove without an upload that listed it")


class TestRunChecks(unittest.TestCase):
    def test_missing_pillow_prints_the_install_line(self):
        probe = subprocess.run([sys.executable, "-I", "-c", "import PIL"], capture_output=True)
        if probe.returncode == 0:
            self.skipTest("Pillow is importable even with -I here, so it cannot be hidden")
        tmp = tempfile.mkdtemp(prefix="pp-run-")
        try:
            r = subprocess.run([sys.executable, "-I", os.path.join(PKG, "run.py"), tmp, "--no-browser"],
                               capture_output=True, text=True, timeout=30)
        finally:
            shutil.rmtree(tmp, ignore_errors=True)
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("-m pip install --user", r.stderr)
        self.assertIn("Pillow", r.stderr)


if __name__ == "__main__":
    unittest.main(verbosity=1)
