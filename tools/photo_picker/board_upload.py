"""Upload the board export to the board's SD card (/sdcard/pictures) over USB.

It talks to the board with ../sd_upload.py (the same protocol and checks as
`python3 tools/sd_upload.py put --dest pictures`). Only new or changed files are sent: a file
counts as changed when its size differs from the card's, or when the card still has the size this
tool uploaded last time but the export's content changed since (uploaded.json in the state folder).
Files on the card that are not in the export are only listed; removing them is a separate step the
person confirms.
"""

import errno
import glob
import io
import json
import os
import subprocess
import sys
import threading
import time
import zlib
from contextlib import redirect_stdout

import photolib

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.dirname(HERE)
FOLDER = "pictures"
JPEG_EXTS = (".jpg", ".jpeg")
# Tests point this at a pattern that matches nothing (or fake files), so they never open a real port.
PORT_GLOB = os.environ.get("PHOTO_PICKER_PORT_GLOB", "/dev/cu.usbmodem*")

MESSAGES = {
    "no-board": "No board found. Plug the board into this Mac with a USB cable that carries data, wait a few seconds and try again.",
    "several": "More than one USB serial device is plugged in ({ports}). Unplug everything but the board and try again.",
    "busy": "The board's USB port is in use by another program ({who}). Quit it and try again.",
    "no-answer": "The board did not answer. Check that it is on and showing the launcher, then try again. ({detail})",
    "failed": "{detail}",
}


class BoardError(Exception):
    def __init__(self, code, **kw):
        self.code = code
        super().__init__(MESSAGES[code].format(**kw))


def _sd_upload():
    if TOOLS not in sys.path:
        sys.path.insert(0, TOOLS)
    import sd_upload
    return sd_upload


# ---------------------------------------------------------------- the port

def port_holders(path):
    """[(pid, command)] of other processes that have the port open (lsof), empty when free."""
    try:
        r = subprocess.run(["/usr/sbin/lsof", "-t", "-w", "--", path], capture_output=True, text=True, timeout=10)
    except (FileNotFoundError, subprocess.TimeoutExpired):
        return []
    out = []
    for line in r.stdout.split():
        try:
            pid = int(line)
        except ValueError:
            continue
        if pid == os.getpid():
            continue
        try:
            name = subprocess.run(["/bin/ps", "-o", "comm=", "-p", str(pid)], capture_output=True, text=True,
                                  timeout=5).stdout.strip()
        except Exception:
            name = ""
        out.append((pid, os.path.basename(name) or "unknown"))
    return out


def find_board_port(glob_fn=glob.glob, holders_fn=port_holders, pattern=None):
    """The one /dev/cu.usbmodem* port, free. Raises BoardError when there is none, several, or it is busy."""
    ports = sorted(glob_fn(pattern or PORT_GLOB))
    if not ports:
        raise BoardError("no-board")
    if len(ports) > 1:
        raise BoardError("several", ports=", ".join(ports))
    holders = holders_fn(ports[0])
    if holders:
        raise BoardError("busy", who=", ".join(f"{name}, PID {pid}" for pid, name in holders))
    return ports[0]


class SerialCard:
    """The board's card over USB, through sd_upload.py. One instance holds the port until close()."""

    def __init__(self, path):
        self.sd = _sd_upload()
        try:
            self.port = self.sd.Port(path)
        except OSError as e:
            if e.errno == errno.EBUSY:
                raise BoardError("busy", who="Resource busy")
            raise BoardError("failed", detail=f"Could not open {path}: {e.strerror}")
        self.port.drain_input()

    def _call(self, fn, *args):
        try:
            with redirect_stdout(io.StringIO()):  # sd_upload prints its own progress lines
                return fn(*args)
        except SystemExit as e:
            raise BoardError("failed", detail=str(e.code if e.code is not None else "the board stopped answering"))
        except self.sd.ProtocolError as e:
            raise BoardError("failed", detail=str(e))

    def hello(self):
        try:
            return self._call(self.sd.hello, self.port)
        except BoardError as e:
            if "No answer from the board" in str(e):
                raise BoardError("no-answer", detail="no reply on the USB port")
            raise

    def list(self, folder=FOLDER):
        """{name: size} of the files in /sdcard/<folder> (the protocol of sd_upload.py cmd_ls)."""
        sd, port = self.sd, self.port
        self.hello()
        port.write(sd.frame("L", folder.encode("ascii")))
        files = {}
        deadline = time.monotonic() + 15.0
        while True:
            reply = port.reply(max(0.0, deadline - time.monotonic()))
            if reply is None:
                raise BoardError("failed", detail=f"Timed out while listing /sdcard/{folder} on the board.")
            if reply[0] == "ERR":
                raise BoardError("failed", detail="The board says: " + " ".join(reply[1:]))
            if reply[0] == "FILE":
                files[" ".join(reply[2:])] = int(reply[1])
            elif reply[0] == "LISTEND":
                return files

    def put(self, path, name):
        self._call(self.sd.cmd_put, self.port, path, FOLDER, name, self.sd.CHUNK_DEFAULT)

    def remove(self, name):
        self._call(self.sd.cmd_rm, self.port, FOLDER, name)

    def close(self):
        try:
            self.port.close()
        except Exception:
            pass


# ---------------------------------------------------------------- what to send

def crc_file(path):
    crc = 0
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            crc = zlib.crc32(block, crc)
    return crc & 0xFFFFFFFF


def load_manifest(paths):
    try:
        with open(paths.uploaded) as f:
            data = json.load(f)
        return data if isinstance(data, dict) else {}
    except Exception:
        return {}


def plan_upload(local, card, manifest=None, local_crc=None):
    """Compare the export with the card.
    local: {name: size} of the export; card: {name: size} on the card;
    manifest: {name: {"size", "crc"}} of what this tool uploaded before; local_crc(name) -> crc.
    Returns {"new", "changed", "same", "extra", "other"} (sorted name lists): extra are JPEGs on the
    card that are not in the export, other are non JPEG files there (never touched)."""
    manifest = manifest or {}
    new, changed, same = [], [], []
    for name in sorted(local):
        if name not in card:
            new.append(name)
        elif card[name] != local[name]:
            changed.append(name)
        else:
            m = manifest.get(name)
            if m and local_crc and m.get("size") == card[name] and m.get("crc") != local_crc(name):
                changed.append(name)
            else:
                same.append(name)
    rest = sorted(n for n in card if n not in local)
    extra = [n for n in rest if n.lower().endswith(JPEG_EXTS)]
    other = [n for n in rest if not n.lower().endswith(JPEG_EXTS)]
    return {"new": new, "changed": changed, "same": same, "extra": extra, "other": other}


# ---------------------------------------------------------------- the jobs (one at a time)

class CardJobs:
    """Runs the upload and the removal in a background thread, one at a time, and keeps a status
    the page polls. export_fn() runs the export and returns its summary."""

    def __init__(self, paths, export_fn, card_factory=SerialCard, find_port=find_board_port):
        self.paths = paths
        self.export_fn = export_fn
        self.card_factory = card_factory
        self.find_port = find_port
        self.lock = threading.Lock()
        self.thread = None
        self.stop = threading.Event()
        self.status = {"kind": None, "phase": "idle"}
        self.extra = []  # the card's files not in the export, from the last upload
        self._card = None

    def snapshot(self):
        with self.lock:
            return json.loads(json.dumps(self.status))

    def _set(self, **kw):
        with self.lock:
            self.status.update(kw)

    def busy(self):
        return self.thread is not None and self.thread.is_alive()

    def start_upload(self):
        return self._start("upload", self._upload)

    def start_remove(self, names):
        names = list(dict.fromkeys(names or []))
        if not names:
            raise ValueError("nothing to remove")
        unknown = [n for n in names if n not in self.extra]
        if unknown:
            raise ValueError("only files the last upload listed as not in the export can be removed: " + ", ".join(unknown[:5]))
        return self._start("remove", lambda: self._remove(names))

    def _start(self, kind, fn):
        with self.lock:
            if self.thread is not None and self.thread.is_alive():
                return False
            self.status = {"kind": kind, "phase": "starting", "started": time.time()}
            self.stop.clear()
            self.thread = threading.Thread(target=self._run, args=(fn,), daemon=True, name=f"card-{kind}")
            self.thread.start()
        return True

    def wait(self, timeout=None):
        t = self.thread
        if t:
            t.join(timeout)
        return not (t and t.is_alive())

    def _run(self, fn):
        self._card = None
        try:
            fn()
        except BoardError as e:
            self._set(phase="error", code=e.code, message=str(e))
        except Exception as e:  # never leave the page waiting
            self._set(phase="error", code="failed", message=f"{type(e).__name__}: {e}")
        finally:
            if self._card is not None:
                self._card.close()
                self._card = None
            self._set(finished=time.time())

    def _open(self):
        self._set(phase="connecting", message="Looking for the board")
        port = self.find_port()
        self._set(port=port)
        card = self._card = self.card_factory(port)
        card.hello()
        return card

    def _upload(self):
        self._set(phase="exporting", message="Exporting the board photos")
        res = self.export_fn()
        if res.get("errors"):
            self._set(exportErrors=res["errors"])
        local = photolib.board_files(self.paths)
        card = self._open()
        self._set(phase="listing", message="Reading the photos on the board")
        on_card = card.list()
        manifest = load_manifest(self.paths)
        crcs = {}

        def local_crc(n):
            if n not in crcs:
                crcs[n] = crc_file(os.path.join(self.paths.board, n))
            return crcs[n]

        plan = plan_upload(local, on_card, manifest, local_crc)
        todo = plan["new"] + plan["changed"]
        self.extra = list(plan["extra"])
        self._set(phase="uploading", total=len(todo), done=0, new=len(plan["new"]), changed=len(plan["changed"]),
                  same=len(plan["same"]), extra=[{"name": n, "size": on_card[n]} for n in plan["extra"]],
                  other=plan["other"], uploaded=[], failed=[], message="Sending photos")
        uploaded, failed = [], []
        for i, name in enumerate(todo):
            if self.stop.is_set():
                self._set(phase="error", code="stopped", message=f"Stopped after {i} of {len(todo)} photos.")
                return card
            self._set(current=name)
            path = os.path.join(self.paths.board, name)
            try:
                card.put(path, name)
            except BoardError as e:
                failed.append({"name": name, "error": str(e)})
                self._set(failed=list(failed))
                if len(failed) >= 3 and not uploaded:
                    raise BoardError("failed", detail=f"Uploads keep failing: {e}")
                continue
            uploaded.append(name)
            manifest[name] = {"size": local[name], "crc": local_crc(name)}
            photolib.atomic_write_json(self.paths.uploaded, manifest)
            self._set(done=i + 1, uploaded=list(uploaded))
        self._set(phase="done", current=None, done=len(todo),
                  message=f"Sent {len(uploaded)} photos" + (f", {len(failed)} failed" if failed else ""))
        return card

    def _remove(self, names):
        card = self._open()
        self._set(phase="listing", message="Reading the photos on the board")
        on_card = card.list()
        local = photolib.board_files(self.paths)
        # remove only what is still on the card and still not in the export
        todo = [n for n in names if n in on_card and n not in local]
        self._set(phase="removing", total=len(todo), done=0, removed=[], failed=[], message="Removing photos")
        removed, failed = [], []
        for i, name in enumerate(todo):
            if self.stop.is_set():
                break
            self._set(current=name)
            try:
                card.remove(name)
                removed.append(name)
            except BoardError as e:
                failed.append({"name": name, "error": str(e)})
            self._set(done=i + 1, removed=list(removed), failed=list(failed))
        self.extra = [n for n in self.extra if n not in removed]
        self._set(phase="done", current=None,
                  message=f"Removed {len(removed)} photos" + (f", {len(failed)} failed" if failed else ""))
        return card
