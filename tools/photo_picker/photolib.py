"""The Photo picker's library: where things live, the photo list, HEIC conversion, thumbnails,
picks.json, the board export and the Google Photos zip import.

The photos folder is read only. Everything the tool writes goes to its state folder:

- A plain folder of photos (the usual case): the photos are the images at the top of the folder,
  and the state is <folder>/.photo-picker/ (picks.json, thumbs/, converted/, imported/, board/).
- Sandy's older layout (a folder with originals/ and picks.json or board/ next to it, as in
  ~/src/apps/waveshare/photos): the photos are originals/, and picks.json, .thumbs/ and board/ stay
  where they are, so the old scripts and the new tool share one state.

Crops are stored as fractions of the image after EXIF orientation is applied:
{"x", "y", "w", "h"} where x and w are fractions of the oriented width and y and h of the
oriented height. A null crop means the default: the largest centered rectangle of the target
aspect (1:1 for a single photo, 1:2 for each half of a pair).
"""

import datetime as _dt
import hashlib
import io
import json
import math
import os
import re
import shutil
import subprocess
import tempfile
import threading
import zipfile

from PIL import Image, ImageCms, ImageOps

BOARD_SIZE = 480
JPEG_QUALITY = 85
PLAIN_EXTS = (".jpg", ".jpeg", ".png")
HEIC_EXTS = (".heic", ".heif")
IMAGE_EXTS = PLAIN_EXTS + HEIC_EXTS
THUMB_SIZES = {"sm": 560, "lg": 1600}  # long side in pixels
STATE_VERSION = 1
STATE_DIR = ".photo-picker"
# Names the board's upload accepts (tools/sd_upload.py NAME_RE): up to 80 characters.
BOARD_NAME_RE = re.compile(r"^[A-Za-z0-9_+\-][A-Za-z0-9._+\-]{0,79}$")
SIPS = "/usr/bin/sips"  # macOS's built in image converter; tests point this at a stub


class Paths:
    """Where the photos are read from and where the tool's own files go, for one folder."""

    def __init__(self, folder):
        self.folder = os.path.abspath(os.path.expanduser(folder))
        originals = os.path.join(self.folder, "originals")
        legacy = os.path.isdir(originals) and (
            os.path.isfile(os.path.join(self.folder, "picks.json")) or os.path.isdir(os.path.join(self.folder, "board")))
        self.layout = "legacy" if legacy else "folder"
        if legacy:
            self.state = self.folder
            self.sources = [originals]
            self.picks = os.path.join(self.folder, "picks.json")
            self.thumbs = os.path.join(self.folder, ".thumbs")
            self.board = os.path.join(self.folder, "board")
            self.converted = os.path.join(self.thumbs, "converted")
            self.imported = originals  # import_zip.py has always added to originals/
        else:
            self.state = os.path.join(self.folder, STATE_DIR)
            self.imported = os.path.join(self.state, "imported")
            self.sources = [self.folder, self.imported]
            self.picks = os.path.join(self.state, "picks.json")
            self.thumbs = os.path.join(self.state, "thumbs")
            self.board = os.path.join(self.state, "board")
            self.converted = os.path.join(self.state, "converted")
        self.uploaded = os.path.join(self.thumbs if legacy else self.state, "uploaded.json")

    def ensure_state(self):
        os.makedirs(self.state, exist_ok=True)


# ---------------------------------------------------------------- photos

def is_heic(name):
    return name.lower().endswith(HEIC_EXTS)


def list_sources(paths):
    """{name: path of the original} for every photo, the first source folder winning a name."""
    out = {}
    for d in paths.sources:
        try:
            names = os.listdir(d)
        except (FileNotFoundError, NotADirectoryError):
            continue
        for n in sorted(names):
            if n.startswith(".") or n in out or not n.lower().endswith(IMAGE_EXTS):
                continue
            p = os.path.join(d, n)
            if os.path.isfile(p):
                out[n] = p
    return out


def list_photo_names(paths):
    return sorted(list_sources(paths))


def _stat_key(st):
    return f"{st.st_size}:{int(st.st_mtime)}"


class Library:
    """Maps a photo name to a file Pillow can read: the original, or for HEIC a JPEG copy made
    with sips in the state folder (made once, again only when the original changes)."""

    def __init__(self, paths):
        self.paths = paths
        self.lock = threading.Lock()
        self.locks = {}

    def sources(self):
        return list_sources(self.paths)

    def original(self, name):
        p = self.sources().get(name)
        if not p:
            raise FileNotFoundError(name)
        return p

    def converted_path(self, name, src=None):
        st = os.stat(src or self.original(name))
        h = hashlib.sha1(f"{name}|{st.st_size}|{int(st.st_mtime)}".encode()).hexdigest()[:16]
        return os.path.join(self.paths.converted, f"{h}.jpg")

    def needs_conversion(self, name, src=None):
        return is_heic(name) and not os.path.exists(self.converted_path(name, src))

    def readable(self, name, src=None):
        src = src or self.original(name)
        if not is_heic(name):
            return src
        out = self.converted_path(name, src)
        if os.path.exists(out):
            return out
        with self.lock:
            lk = self.locks.setdefault(name, threading.Lock())
        with lk:
            if not os.path.exists(out):
                convert_heic(src, out)
        return out


def convert_heic(src, out):
    """HEIC or HEIF to JPEG with macOS's sips (keeps the EXIF date and orientation)."""
    if not os.path.exists(SIPS):
        raise RuntimeError("HEIC photos need macOS (sips was not found)")
    os.makedirs(os.path.dirname(out), exist_ok=True)
    fd, tmp = tempfile.mkstemp(dir=os.path.dirname(out), prefix=".sips-", suffix=".jpg")
    os.close(fd)
    try:
        r = subprocess.run([SIPS, "-s", "format", "jpeg", "-s", "formatOptions", "95", src, "--out", tmp],
                           capture_output=True, text=True, timeout=120)
        if r.returncode != 0 or os.path.getsize(tmp) == 0:
            raise RuntimeError("sips could not convert it: " + (r.stderr or r.stdout).strip()[-200:])
        os.replace(tmp, out)
    finally:
        if os.path.exists(tmp):
            os.unlink(tmp)


_DATE_IN_NAME = re.compile(r"(?<!\d)((?:19|20)\d{2})(\d{2})(\d{2})(?!\d)")


def _valid_ymd(y, m, d):
    try:
        _dt.date(int(y), int(m), int(d))
        return True
    except ValueError:
        return False


def date_from_name(name):
    for m in _DATE_IN_NAME.finditer(name):
        y, mo, d = m.groups()
        if _valid_ymd(y, mo, d):
            return f"{y}{mo}{d}"
    return None


def exif_date(img):
    try:
        ex = img.getexif()
        sub = ex.get_ifd(0x8769)
        for value in (sub.get(36867), sub.get(36868), ex.get(306)):
            if not value:
                continue
            m = re.match(r"\s*(\d{4})[:\-](\d{2})[:\-](\d{2})", str(value))
            if m and _valid_ymd(*m.groups()) and m.group(1) != "0000":
                return "".join(m.groups())
    except Exception:
        pass
    return None


def oriented_size(img):
    w, h = img.size
    try:
        o = img.getexif().get(274, 1)
    except Exception:
        o = 1
    if o in (5, 6, 7, 8):
        return h, w
    return w, h


class MetaCache:
    """Oriented size and date of each photo, cached in thumbs/meta.json by name, size and mtime."""

    def __init__(self, paths, library):
        self.paths = paths
        self.library = library
        self.file = os.path.join(paths.thumbs, "meta.json")
        self.lock = threading.Lock()
        try:
            with open(self.file) as f:
                self.data = json.load(f)
        except Exception:
            self.data = {}
        self.dirty = False

    def get(self, name, src=None):
        src = src or self.library.original(name)
        st = os.stat(src)
        key = _stat_key(st)
        with self.lock:
            hit = self.data.get(name)
            if hit and hit.get("key") == key:
                return hit
        with Image.open(self.library.readable(name, src)) as img:
            w, h = oriented_size(img)
            date = exif_date(img)
        source = "exif"
        if not date:
            date = date_from_name(name)
            source = "name"
        if not date:
            date = _dt.datetime.fromtimestamp(st.st_mtime).strftime("%Y%m%d")
            source = "file time"
        entry = {"key": key, "w": w, "h": h, "date": date, "dateSource": source}
        with self.lock:
            self.data[name] = entry
            self.dirty = True
        return entry

    def save(self):
        with self.lock:
            if not self.dirty:
                return
            os.makedirs(self.paths.thumbs, exist_ok=True)
            atomic_write_json(self.file, self.data)
            self.dirty = False

    def all(self):
        out = []
        for name, src in sorted(self.library.sources().items()):
            try:
                m = self.get(name, src)
            except Exception as e:  # unreadable file: show it as broken, never crash the list
                out.append({"name": name, "error": str(e)})
                continue
            out.append({"name": name, "sid": stable_id(name), "w": m["w"], "h": m["h"], "date": m["date"],
                        "dateSource": m["dateSource"], "v": m["key"].replace(":", "-")})
        self.save()
        return out


# ---------------------------------------------------------------- image loading

def _to_srgb(img):
    icc = img.info.get("icc_profile")
    if icc:
        try:
            src = ImageCms.ImageCmsProfile(io.BytesIO(icc))
            desc = (ImageCms.getProfileDescription(src) or "").lower()
            if "srgb" not in desc:
                dst = ImageCms.createProfile("sRGB")
                mode_in = img.mode if img.mode in ("RGB", "CMYK") else "RGB"
                if img.mode != mode_in:
                    img = img.convert(mode_in)
                img = ImageCms.profileToProfile(img, src, dst, outputMode="RGB")
        except Exception:
            pass
    if img.mode != "RGB":
        if img.mode in ("RGBA", "LA") or (img.mode == "P" and "transparency" in img.info):
            img = img.convert("RGBA")
            bg = Image.new("RGB", img.size, (0, 0, 0))
            bg.paste(img, mask=img.split()[-1])
            img = bg
        else:
            img = img.convert("RGB")
    return img


def open_oriented(path, max_scale=1):
    """Open an image, apply EXIF orientation and convert to sRGB RGB. For a JPEG, decode at
    1/2, 1/4 or 1/8 size when max_scale allows it (faster, and still enough pixels)."""
    img = Image.open(path)
    if max_scale > 1 and img.format == "JPEG":
        w, h = img.size
        scale = 1
        while scale < 8 and scale * 2 <= max_scale:
            scale *= 2
        if scale > 1:
            img.draft("RGB", (math.ceil(w / scale), math.ceil(h / scale)))
    icc = img.info.get("icc_profile")
    img = ImageOps.exif_transpose(img)
    if icc and "icc_profile" not in img.info:
        img.info["icc_profile"] = icc
    return _to_srgb(img)


# ---------------------------------------------------------------- thumbnails

class Thumbs:
    def __init__(self, paths, library):
        self.paths = paths
        self.library = library
        self.locks = {}
        self.lock = threading.Lock()

    def path_for(self, name, size, src=None):
        st = os.stat(src or self.library.original(name))
        h = hashlib.sha1(f"{name}|{st.st_size}|{int(st.st_mtime)}".encode()).hexdigest()[:16]
        return os.path.join(self.paths.thumbs, f"{h}-{size}.jpg")

    def get(self, name, size):
        if size not in THUMB_SIZES:
            raise ValueError("unknown size")
        src = self.library.original(name)
        target = self.path_for(name, size, src)
        if os.path.exists(target):
            return target
        with self.lock:
            lk = self.locks.setdefault(name, threading.Lock())
        with lk:
            if os.path.exists(target):
                return target
            self._make(name, src)
        return target

    def _make(self, name, src):
        os.makedirs(self.paths.thumbs, exist_ok=True)
        biggest = max(THUMB_SIZES.values())
        img = Image.open(self.library.readable(name, src))
        if img.format == "JPEG":
            w, h = img.size
            k = max(w, h) / biggest
            scale = 1
            while scale < 8 and k >= scale * 2:
                scale *= 2
            if scale > 1:
                img.draft("RGB", (math.ceil(w / scale), math.ceil(h / scale)))
        icc = img.info.get("icc_profile")
        img = ImageOps.exif_transpose(img)
        if icc:
            img.info["icc_profile"] = icc
        img = _to_srgb(img)
        for size, long_side in sorted(THUMB_SIZES.items(), key=lambda kv: -kv[1]):
            t = img.copy()
            t.thumbnail((long_side, long_side), Image.LANCZOS)
            out = self.path_for(name, size, src)
            fd, tmp = tempfile.mkstemp(dir=self.paths.thumbs, suffix=".tmp")
            os.close(fd)
            t.save(tmp, "JPEG", quality=82, optimize=True)
            os.replace(tmp, out)


# ---------------------------------------------------------------- state (picks.json)

def atomic_write_json(path, data):
    d = os.path.dirname(path)
    os.makedirs(d, exist_ok=True)
    fd, tmp = tempfile.mkstemp(dir=d, prefix=".tmp-", suffix=".json")
    try:
        with os.fdopen(fd, "w") as f:
            json.dump(data, f, indent=1, sort_keys=False)
            f.write("\n")
        os.replace(tmp, path)
    except BaseException:
        if os.path.exists(tmp):
            os.unlink(tmp)
        raise


def empty_state():
    return {"version": STATE_VERSION, "photos": {}, "pairs": []}


def load_state(paths):
    try:
        with open(paths.picks) as f:
            data = json.load(f)
    except FileNotFoundError:
        return empty_state()
    return normalize_state(data)


def _clean_crop(c):
    if not isinstance(c, dict):
        return None
    try:
        vals = {k: float(c[k]) for k in ("x", "y", "w", "h")}
    except (KeyError, TypeError, ValueError):
        return None
    if not all(math.isfinite(v) for v in vals.values()):
        return None
    if vals["w"] <= 0 or vals["h"] <= 0:
        return None
    return {k: round(v, 6) for k, v in vals.items()}


def normalize_state(data):
    out = empty_state()
    if not isinstance(data, dict):
        return out
    photos = data.get("photos") or {}
    if isinstance(photos, dict):
        for name, e in photos.items():
            if not isinstance(name, str) or not isinstance(e, dict):
                continue
            out["photos"][name] = {"picked": bool(e.get("picked", True)), "crop": _clean_crop(e.get("crop"))}
            if isinstance(e.get("batch"), str) and e["batch"]:
                out["photos"][name]["batch"] = e["batch"]
    pairs = data.get("pairs") or []
    seen = set()
    if isinstance(pairs, list):
        for p in pairs:
            if not isinstance(p, dict):
                continue
            left, right = p.get("left") or {}, p.get("right") or {}
            if not isinstance(left, dict) or not isinstance(right, dict):
                continue
            a, b = left.get("photo"), right.get("photo")
            if not isinstance(a, str) or not isinstance(b, str) or a == b:
                continue
            pid = p.get("id") if isinstance(p.get("id"), str) else pair_id(a, b)
            if pid in seen:
                continue
            seen.add(pid)
            before = p.get("soloBefore") if isinstance(p.get("soloBefore"), dict) else {}
            out["pairs"].append({
                "id": pid,
                "picked": bool(p.get("picked", True)),
                "left": {"photo": a, "crop": _clean_crop(left.get("crop"))},
                "right": {"photo": b, "crop": _clean_crop(right.get("crop"))},
                "soloBefore": {k: bool(v) for k, v in before.items() if isinstance(k, str)},
            })
    return out


def save_state(paths, data):
    state = normalize_state(data)
    paths.ensure_state()
    atomic_write_json(paths.picks, state)
    return state


# ---------------------------------------------------------------- names

def stable_id(name):
    stem = os.path.splitext(name)[0]
    clean = re.sub(r"[^A-Za-z0-9_-]+", "-", stem).strip("-") or "photo"
    if clean != stem:
        clean += "-" + hashlib.sha1(stem.encode()).hexdigest()[:4]
    return clean


def pair_id(a, b):
    return f"pair_{stable_id(a)}_{stable_id(b)}"


def fit_board_name(fname):
    """Keep a file name the board accepts (80 characters at most): a longer one is cut and gets a
    short hash, so it stays unique. Shorter names are left exactly as they are."""
    if BOARD_NAME_RE.match(fname):
        return fname
    stem, ext = os.path.splitext(fname)
    tag = hashlib.sha1(fname.encode()).hexdigest()[:8]
    stem = re.sub(r"[^A-Za-z0-9._+\-]+", "-", stem)[: 80 - len(ext) - 9]
    return f"{stem}-{tag}{ext}"


def solo_file_name(name, date):
    return fit_board_name(f"{date}_{stable_id(name)}.jpg")


def pair_file_name(pid, dates):
    return fit_board_name(f"{min(dates)}_{pid}.jpg")


# ---------------------------------------------------------------- crop math and rendering

def default_crop(w, h, aspect):
    """Largest centered rectangle with pixel aspect `aspect` (width / height), as fractions."""
    if w / h > aspect:
        cw = aspect * h / w
        return {"x": (1 - cw) / 2, "y": 0.0, "w": cw, "h": 1.0}
    ch = w / (aspect * h)
    return {"x": 0.0, "y": (1 - ch) / 2, "w": 1.0, "h": ch}


def crop_box(crop, w, h, aspect):
    """Pixel box (left, top, right, bottom) for a fraction crop on a w x h image, with the
    aspect enforced (the width fraction wins) and the box kept inside the image."""
    c = crop or default_crop(w, h, aspect)
    bw = max(1.0, min(c["w"] * w, w, aspect * h))
    bh = bw / aspect
    cx = (c["x"] + c["w"] / 2) * w
    cy = (c["y"] + c["h"] / 2) * h
    left = min(max(cx - bw / 2, 0.0), w - bw)
    top = min(max(cy - bh / 2, 0.0), h - bh)
    return (left, top, left + bw, top + bh)


def render_part(path, crop, out_w, out_h):
    aspect = out_w / out_h
    with Image.open(path) as probe:
        ow, oh = oriented_size(probe)
    l, t, r, b = crop_box(crop, ow, oh, aspect)
    # decode smaller only while the crop keeps at least the output size in pixels
    max_scale = min((r - l) / out_w, (b - t) / out_h)
    img = open_oriented(path, max_scale=max_scale)
    sx, sy = img.width / ow, img.height / oh
    box = (l * sx, t * sy, r * sx, b * sy)
    return img.resize((out_w, out_h), Image.LANCZOS, box=box)


def save_board_jpeg(img, path):
    img = img.convert("RGB")
    img.save(path, "JPEG", quality=JPEG_QUALITY, optimize=True, progressive=False, subsampling="4:2:0")


def plan_export(paths, library, meta, state=None):
    """List what an export writes: [{file, kind, ...}] in a stable order."""
    state = normalize_state(state) if state is not None else load_state(paths)
    names = set(library.sources())
    plan = []
    for name in sorted(names):
        e = state["photos"].get(name, {})
        if not e.get("picked", True):
            continue
        try:
            m = meta.get(name)
        except Exception:
            continue
        plan.append({"kind": "photo", "file": solo_file_name(name, m["date"]), "photo": name, "crop": e.get("crop")})
    for p in state["pairs"]:
        if not p.get("picked", True):
            continue
        a, b = p["left"]["photo"], p["right"]["photo"]
        if a not in names or b not in names:
            continue
        try:
            dates = [meta.get(a)["date"], meta.get(b)["date"]]
        except Exception:
            continue
        plan.append({"kind": "pair", "file": pair_file_name(p["id"], dates), "left": p["left"], "right": p["right"]})
    meta.save()
    return plan


def export_board(paths, library, meta, state=None, log=None):
    """Write the board JPEGs into the board folder, replacing what was there. Returns a summary."""
    plan = plan_export(paths, library, meta, state)
    paths.ensure_state()
    tmp = tempfile.mkdtemp(prefix=".board-new-", dir=paths.state)
    os.chmod(tmp, 0o755)
    written, errors = [], []
    try:
        for item in plan:
            out = os.path.join(tmp, item["file"])
            try:
                if item["kind"] == "photo":
                    img = render_part(library.readable(item["photo"]), item["crop"], BOARD_SIZE, BOARD_SIZE)
                else:
                    half = BOARD_SIZE // 2
                    img = Image.new("RGB", (BOARD_SIZE, BOARD_SIZE))
                    img.paste(render_part(library.readable(item["left"]["photo"]), item["left"]["crop"], half, BOARD_SIZE), (0, 0))
                    img.paste(render_part(library.readable(item["right"]["photo"]), item["right"]["crop"], half, BOARD_SIZE), (half, 0))
                save_board_jpeg(img, out)
                written.append(item["file"])
                if log:
                    log(item["file"])
            except Exception as e:
                errors.append({"file": item["file"], "error": str(e)})
        old = None
        if os.path.isdir(paths.board):
            old = tempfile.mkdtemp(prefix=".board-old-", dir=paths.state)
            os.rmdir(old)
            os.replace(paths.board, old)
        os.replace(tmp, paths.board)
        tmp = None
        if old:
            shutil.rmtree(old, ignore_errors=True)
    finally:
        if tmp and os.path.isdir(tmp):
            shutil.rmtree(tmp, ignore_errors=True)
    return {
        "count": len(written),
        "photos": sum(1 for p in plan if p["kind"] == "photo" and p["file"] in written),
        "pairs": sum(1 for p in plan if p["kind"] == "pair" and p["file"] in written),
        "dir": paths.board,
        "files": written,
        "errors": errors,
    }


def board_files(paths):
    """{name: size} of the JPEGs in the board folder (the last export)."""
    out = {}
    try:
        for n in os.listdir(paths.board):
            p = os.path.join(paths.board, n)
            if n.lower().endswith((".jpg", ".jpeg")) and not n.startswith(".") and os.path.isfile(p):
                out[n] = os.path.getsize(p)
    except FileNotFoundError:
        pass
    return out


# ---------------------------------------------------------------- Google Photos zip import

MAX_MEMBER = 200 * 1024 * 1024  # skip anything bigger than 200 MB (not a phone photo)


def _sha1_file(path):
    h = hashlib.sha1()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def _readable_image(path, name):
    if is_heic(name):
        with open(path, "rb") as f:
            head = f.read(12)
        return head[4:8] == b"ftyp"
    try:
        with Image.open(path) as im:
            im.verify()
        return True
    except Exception:
        return False


def import_zip(paths, zips, dry_run=False):
    """Add the photos in Google Photos zips to the import folder (the state folder, or originals/
    in the older layout). A name already there or a file with the same content is skipped;
    nothing is ever overwritten. Returns {added, same_name, same_content, other}."""
    os.makedirs(paths.imported, exist_ok=True)
    existing = {n.lower() for n in list_sources(paths)}
    hashes = {_sha1_file(p) for p in list_sources(paths).values()}
    res = {"added": [], "same_name": [], "same_content": [], "other": []}
    for zpath in zips:
        with zipfile.ZipFile(zpath) as z:
            for info in z.infolist():
                if info.is_dir():
                    continue
                base = os.path.basename(info.filename.replace("\\", "/"))
                if not base or base.startswith("."):
                    continue
                if not base.lower().endswith(IMAGE_EXTS) or info.file_size > MAX_MEMBER:
                    res["other"].append(base)
                    continue
                if base.lower() in existing:
                    res["same_name"].append(base)
                    continue
                fd, tmp = tempfile.mkstemp(dir=paths.imported, prefix=".import-", suffix=".part")
                try:
                    h = hashlib.sha1()
                    with os.fdopen(fd, "wb") as out, z.open(info) as src:
                        for chunk in iter(lambda: src.read(1 << 20), b""):
                            h.update(chunk)
                            out.write(chunk)
                    digest = h.hexdigest()
                    if digest in hashes:
                        res["same_content"].append(base)
                        continue
                    if not _readable_image(tmp, base):
                        res["other"].append(base)
                        continue
                    if not dry_run:
                        dest = os.path.join(paths.imported, base)
                        os.link(tmp, dest)  # fails if dest exists, so nothing is ever overwritten
                        try:
                            t = _dt.datetime(*info.date_time).timestamp()
                            os.utime(dest, (t, t))
                        except Exception:
                            pass
                    res["added"].append(base)
                    hashes.add(digest)
                    existing.add(base.lower())
                finally:
                    if os.path.exists(tmp):
                        os.unlink(tmp)
    return res
