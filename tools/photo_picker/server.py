"""The Photo picker's web server: the page, thumbnails, picks.json, the export and the board upload.
Listens on 127.0.0.1 only. Started by run.py."""

import json
import os
import sys
import threading
import time
import traceback
from concurrent.futures import ThreadPoolExecutor
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import unquote, urlsplit

import board_upload
import photolib

HERE = os.path.dirname(os.path.abspath(__file__))
WEB = os.path.join(HERE, "web")
STATIC = {"/": ("index.html", "text/html; charset=utf-8"),
          "/app.js": ("app.js", "text/javascript; charset=utf-8"),
          "/app.css": ("app.css", "text/css; charset=utf-8"),
          "/favicon.svg": ("favicon.svg", "image/svg+xml")}
# Requests that change something must carry this header. A web page on another site cannot add it
# without a CORS preflight, which this server never answers, so only the picker's own page can.
WRITE_HEADER = "X-Photo-Picker"


class App:
    def __init__(self, folder, card_factory=board_upload.SerialCard, find_port=board_upload.find_board_port):
        self.paths = photolib.Paths(folder)
        self.library = photolib.Library(self.paths)
        self.meta = photolib.MetaCache(self.paths, self.library)
        self.thumbs = photolib.Thumbs(self.paths, self.library)
        self.state_lock = threading.Lock()
        self.export_lock = threading.Lock()
        self.jobs = board_upload.CardJobs(self.paths, self.export, card_factory, find_port)

    def board_info(self):
        files = photolib.board_files(self.paths)
        try:
            mtime = os.path.getmtime(self.paths.board) if files else None
        except FileNotFoundError:
            mtime = None
        return {"count": len(files), "mtime": mtime}

    def warm_thumbs(self):
        names = photolib.list_photo_names(self.paths)

        def one(n):
            try:
                self.thumbs.get(n, "sm")
            except Exception as e:
                print(f"could not read {n}: {e}", flush=True)
        with ThreadPoolExecutor(max_workers=3) as ex:
            list(ex.map(one, names))
        print(f"Thumbnails ready for {len(names)} photos.", flush=True)

    def export(self, state=None):
        if not self.export_lock.acquire(timeout=600):
            raise RuntimeError("an export is already running")
        try:
            with self.state_lock:
                if isinstance(state, dict):
                    photolib.save_state(self.paths, state)
                current = photolib.load_state(self.paths)
            t0 = time.time()
            res = photolib.export_board(self.paths, self.library, self.meta, current)
            res["seconds"] = round(time.time() - t0, 1)
            res["board"] = self.board_info()
            print(f"Exported {res['count']} board photos in {res['seconds']} s.", flush=True)
            return res
        finally:
            self.export_lock.release()


def make_handler(app, port_ref):
    class Handler(BaseHTTPRequestHandler):
        server_version = "PhotoPicker/2"

        def log_message(self, fmt, *args):
            if os.environ.get("PHOTO_PICKER_VERBOSE"):
                sys.stderr.write("%s\n" % (fmt % args))

        def _send(self, code, body, ctype="application/json", headers=None):
            if isinstance(body, (dict, list)):
                body = json.dumps(body).encode()
            elif isinstance(body, str):
                body = body.encode()
            self.send_response(code)
            self.send_header("Content-Type", ctype)
            self.send_header("Content-Length", str(len(body)))
            self.send_header("X-Content-Type-Options", "nosniff")
            for k, v in (headers or {}).items():
                self.send_header(k, v)
            self.end_headers()
            self.wfile.write(body)

        def _host_ok(self):
            host = (self.headers.get("Host") or "").lower()
            return host in (f"127.0.0.1:{port_ref[0]}", f"localhost:{port_ref[0]}")

        def _json_body(self):
            n = int(self.headers.get("Content-Length") or 0)
            if n > 5 * 1024 * 1024:
                raise ValueError("body too large")
            return json.loads(self.rfile.read(n) or b"{}")

        def _write_ok(self):
            if not self._host_ok() or self.headers.get(WRITE_HEADER) != "1":
                self._send(403, {"error": "forbidden"})
                return False
            return True

        def do_GET(self):
            if not self._host_ok():
                return self._send(403, {"error": "forbidden"})
            path = urlsplit(self.path).path
            try:
                if path in STATIC:
                    fname, ctype = STATIC[path]
                    with open(os.path.join(WEB, fname), "rb") as f:
                        return self._send(200, f.read(), ctype, {"Cache-Control": "no-store"})
                if path == "/api/photos":
                    photos = app.meta.all()
                    with app.state_lock:
                        state = photolib.load_state(app.paths)
                    return self._send(200, {
                        "photos": photos, "state": state, "board": app.board_info(),
                        "paths": {"folder": app.paths.folder, "state": app.paths.state, "picks": app.paths.picks,
                                  "board": app.paths.board, "layout": app.paths.layout},
                    })
                if path == "/api/upload":
                    return self._send(200, app.jobs.snapshot())
                if path.startswith("/thumb/"):
                    parts = path.split("/", 3)
                    if len(parts) != 4:
                        return self._send(404, {"error": "not found"})
                    size, name = parts[2], unquote(parts[3])
                    if size not in photolib.THUMB_SIZES or name not in app.library.sources():
                        return self._send(404, {"error": "not found"})
                    with open(app.thumbs.get(name, size), "rb") as f:
                        return self._send(200, f.read(), "image/jpeg", {"Cache-Control": "private, max-age=31536000, immutable"})
                return self._send(404, {"error": "not found"})
            except Exception as e:
                traceback.print_exc()
                return self._send(500, {"error": str(e)})

        def do_PUT(self):
            if not self._write_ok():
                return
            path = urlsplit(self.path).path
            try:
                if path == "/api/state":
                    data = self._json_body()
                    with app.state_lock:
                        photolib.save_state(app.paths, data)
                    return self._send(200, {"ok": True, "saved": time.time()})
                return self._send(404, {"error": "not found"})
            except Exception as e:
                traceback.print_exc()
                return self._send(400, {"error": str(e)})

        def do_POST(self):
            if not self._write_ok():
                return
            path = urlsplit(self.path).path
            try:
                data = self._json_body()
                if path == "/api/export":
                    if app.export_lock.locked():
                        return self._send(409, {"error": "an export is already running"})
                    return self._send(200, app.export(data.get("state")))
                if path == "/api/upload":
                    with app.state_lock:
                        if isinstance(data.get("state"), dict):
                            photolib.save_state(app.paths, data["state"])
                    if not app.jobs.start_upload():
                        return self._send(409, {"error": "The board is already busy with an upload or a removal."})
                    return self._send(202, app.jobs.snapshot())
                if path == "/api/remove":
                    try:
                        started = app.jobs.start_remove(data.get("names"))
                    except ValueError as e:
                        return self._send(400, {"error": str(e)})
                    if not started:
                        return self._send(409, {"error": "The board is already busy with an upload or a removal."})
                    return self._send(202, app.jobs.snapshot())
                return self._send(404, {"error": "not found"})
            except Exception as e:
                traceback.print_exc()
                return self._send(500, {"error": str(e)})

        def do_OPTIONS(self):
            self._send(405, {"error": "not allowed"})

    return Handler


def make_server(app, port=0):
    port_ref = [port]
    srv = ThreadingHTTPServer(("127.0.0.1", port), make_handler(app, port_ref))
    srv.daemon_threads = True
    port_ref[0] = srv.server_address[1]
    return srv
