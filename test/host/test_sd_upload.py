import filecmp
import os
import shutil
import subprocess
import struct
import sys
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
SCRIPT = os.path.join(HERE, "..", "..", "tools", "sd_upload.py")


class Sim:
    def __init__(self, binary, mount, env_extra=None):
        env = dict(os.environ)
        env.update(env_extra or {})
        self.proc = subprocess.Popen([binary, mount], stderr=subprocess.PIPE, env=env)
        self.port = self.proc.stderr.readline().decode().strip()
        if not self.port.startswith("/dev/"):
            raise RuntimeError("simulator did not print its port: %r" % self.port)

    def stop(self):
        self.proc.terminate()
        self.proc.wait(timeout=5)


def run(port, *args):
    return subprocess.run([sys.executable, "-I", SCRIPT, "--port", port] + list(args),
                          capture_output=True, text=True, timeout=300)


def fresh_mount(root, name):
    mount = os.path.join(root, name)
    shutil.rmtree(mount, ignore_errors=True)
    os.makedirs(os.path.join(mount, "videos"))
    os.makedirs(os.path.join(mount, "pictures"))
    return mount


def read_png(path):
    """Width, height and RGB rows of an 8 bit RGB PNG with filter 0 rows (what sd_upload.py writes)."""
    data = open(path, "rb").read()
    assert data[:8] == b"\x89PNG\r\n\x1a\n"
    pos, idat, width, height = 8, b"", 0, 0
    while pos < len(data):
        n, kind = struct.unpack(">I4s", data[pos:pos + 8])
        body = data[pos + 8:pos + 8 + n]
        if kind == b"IHDR":
            width, height = struct.unpack(">II", body[:8])
        elif kind == b"IDAT":
            idat += body
        pos += 12 + n
    raw = zlib.decompress(idat)
    stride = 1 + width * 3
    return width, height, [raw[y * stride + 1:(y + 1) * stride] for y in range(height)]


def sim_rgb_row(y, w, h):
    out = bytearray()
    for x in range(w):
        v = ((x * 31 // (w - 1)) << 11) | ((y * 63 // (h - 1)) << 5) | ((x + y) & 31)
        r, g, b = (v >> 11) & 0x1F, (v >> 5) & 0x3F, v & 0x1F
        out += bytes(((r * 255 + 15) // 31, (g * 255 + 31) // 63, (b * 255 + 15) // 31))
    return bytes(out)


failures = []


def check(cond, what, result=None):
    if cond:
        print("ok   " + what)
        return
    failures.append(what)
    print("FAIL " + what)
    if result is not None:
        print("     exit %d\n     stdout: %s\n     stderr: %s" % (result.returncode, result.stdout[-800:], result.stderr[-800:]))


def main():
    binary, media, build = sys.argv[1], sys.argv[2], sys.argv[3]
    clip = os.path.join(media, "bunny_480_5s.mjpeg")
    if not os.path.exists(clip):
        # A fresh clone has no media/videos: a stand in of the same size takes the clip's place.
        clip = os.path.join(build, "stand_in", "bunny_480_5s.mjpeg")
        os.makedirs(os.path.dirname(clip), exist_ok=True)
        with open(clip, "wb") as f:
            f.write(os.urandom(1850902))
        print("note no bunny_480_5s.mjpeg in %s: a 1.8 MB stand in is uploaded instead" % media)
    random_file = os.path.join(build, "random_3mb.bin")
    with open(random_file, "wb") as f:
        f.write(os.urandom(3 * 1024 * 1024 + 12345))

    mount = fresh_mount(build, "sd_clean")
    sim = Sim(binary, mount)
    try:
        r = run(sim.port, "put", clip)
        dest = os.path.join(mount, "videos", "bunny_480_5s.mjpeg")
        check(r.returncode == 0 and os.path.exists(dest) and filecmp.cmp(clip, dest, shallow=False),
              "put copies the 1.8 MB clip byte for byte while the board prints log lines", r)
        check("CRC32" in r.stdout and "matches" in r.stdout, "put reports the final CRC check", r)
        check(not os.path.exists(dest + ".part"), "no .part file left after a good upload")

        r = run(sim.port, "put", random_file, "--dest", "pictures", "--name", "noise.bin", "--chunk", "4096")
        dest2 = os.path.join(mount, "pictures", "noise.bin")
        check(r.returncode == 0 and filecmp.cmp(random_file, dest2, shallow=False),
              "put with --dest pictures, --name and 4 KB chunks", r)

        r = run(sim.port, "put", clip)
        check(r.returncode == 0 and filecmp.cmp(clip, dest, shallow=False), "put again replaces the existing file", r)

        r = run(sim.port, "put", clip, "--dest", "compare", "--name", "01-bunny-old.mjpeg")
        dest3 = os.path.join(mount, "compare", "01-bunny-old.mjpeg")
        check(r.returncode == 0 and filecmp.cmp(clip, dest3, shallow=False),
              "put with --dest compare makes /sdcard/compare and copies the file", r)
        r = run(sim.port, "ls", "compare")
        check(r.returncode == 0 and "01-bunny-old.mjpeg" in r.stdout and "1 file(s)" in r.stdout, "ls compare lists it", r)

        r = run(sim.port, "put", random_file, "--dest", "poker", "--name", "felt.jpg")
        dest4 = os.path.join(mount, "poker", "felt.jpg")
        check(r.returncode == 0 and filecmp.cmp(random_file, dest4, shallow=False),
              "put with --dest poker makes /sdcard/poker and copies Poker's felt", r)
        r = run(sim.port, "ls", "poker")
        check(r.returncode == 0 and "felt.jpg" in r.stdout and "1 file(s)" in r.stdout, "ls poker lists it", r)

        r = run(sim.port, "put", random_file, "--dest", "orbit", "--name", "song.oda")
        dest5 = os.path.join(mount, "orbit", "song.oda")
        check(r.returncode == 0 and filecmp.cmp(random_file, dest5, shallow=False),
              "put with --dest orbit makes /sdcard/orbit and copies Orbit Duet's music", r)

        r = run(sim.port, "ls")
        check(r.returncode == 0 and "bunny_480_5s.mjpeg" in r.stdout and "1 file(s)" in r.stdout,
              "ls lists /sdcard/videos", r)
        r = run(sim.port, "ls", "pictures")
        check(r.returncode == 0 and "noise.bin" in r.stdout and "3.0 MB" in r.stdout, "ls pictures shows size", r)

        r = run(sim.port, "put", clip, "--name", "../evil.mjpeg")
        check(r.returncode != 0 and not os.path.exists(os.path.join(mount, "evil.mjpeg")),
              "a name with a path is refused", r)

        r = run(sim.port, "put", clip, "--dest", "compare", "--name", "02-bunny-new.mjpeg")
        r = run(sim.port, "rm", "compare", "01-bunny-old.mjpeg")
        check(r.returncode == 0 and "Removed /sdcard/compare/01-bunny-old.mjpeg" in r.stdout and not os.path.exists(dest3)
              and os.path.exists(os.path.join(mount, "compare", "02-bunny-new.mjpeg")),
              "rm removes that one file and leaves the other", r)
        r = run(sim.port, "ls", "compare")
        check(r.returncode == 0 and "1 file(s)" in r.stdout and "01-bunny-old" not in r.stdout, "ls no longer lists it", r)
        r = run(sim.port, "rm", "compare", "01-bunny-old.mjpeg")
        check(r.returncode != 0 and "no such file" in r.stderr, "rm of a missing file fails and says so", r)
        r = run(sim.port, "rm", "compare", "*.mjpeg")
        check(r.returncode != 0 and os.path.exists(os.path.join(mount, "compare", "02-bunny-new.mjpeg")),
              "rm refuses a wildcard", r)
        r = run(sim.port, "rm", "compare", "../videos/bunny_480_5s.mjpeg")
        check(r.returncode != 0 and os.path.exists(dest), "rm refuses a path", r)
        r = run(sim.port, "rm", "media", "x.mjpeg")
        check(r.returncode != 0, "rm refuses a folder outside videos, pictures and compare", r)
        os.makedirs(os.path.join(mount, "compare", "sub"))
        r = run(sim.port, "rm", "compare", "sub")
        check(r.returncode != 0 and "not a regular file" in r.stderr and os.path.isdir(os.path.join(mount, "compare", "sub")),
              "rm never removes a folder", r)
        shutil.copy(clip, os.path.join(mount, "compare", "busy.mjpeg"))
        r = run(sim.port, "rm", "compare", "busy.mjpeg")
        check(r.returncode != 0 and "playing it" in r.stderr and os.path.exists(os.path.join(mount, "compare", "busy.mjpeg")),
              "rm refuses the file the player has open", r)
    finally:
        sim.stop()

    mount = fresh_mount(build, "sd_shot")
    sim = Sim(binary, mount, {"SIM_SCREEN_W": "480", "SIM_SCREEN_H": "100"})
    try:
        out = os.path.join(build, "shot_full.png")
        r = run(sim.port, "screenshot", out)
        ok = r.returncode == 0 and os.path.exists(out)
        if ok:
            w, h, rows = read_png(out)
            ok = (w, h) == (480, 100) and all(rows[y] == sim_rgb_row(y, 480, 100) for y in range(100))
        check(ok, "screenshot saves every row of the screen, pixel for pixel, across 32 row strips", r)
        out = os.path.join(build, "shot_top.png")
        r = run(sim.port, "screenshot", out, "--top", "45")
        ok = r.returncode == 0 and os.path.exists(out)
        if ok:
            w, h, rows = read_png(out)
            ok = (w, h) == (480, 45) and all(rows[y] == sim_rgb_row(y, 480, 100) for y in range(45))
        check(ok and "480 x 45 of a 480 x 100 screen" in r.stdout, "screenshot --top 45 saves only the top 45 rows", r)
        r = run(sim.port, "ls")
        check(r.returncode == 0 and "0 file(s)" in r.stdout, "uploads still work after screenshots", r)
    finally:
        sim.stop()

    mount = fresh_mount(build, "sd_noisy")
    sim = Sim(binary, mount, {"SIM_CORRUPT_EVERY": "37"})
    try:
        r = run(sim.port, "put", random_file)
        dest = os.path.join(mount, "videos", "random_3mb.bin")
        check(r.returncode == 0 and filecmp.cmp(random_file, dest, shallow=False) and "retry" in r.stderr,
              "corrupted chunks are refused by CRC, resent, and the file still matches", r)
    finally:
        sim.stop()

    mount = fresh_mount(build, "sd_full")
    sim = Sim(binary, mount, {"SIM_FREE_BYTES": str(1024 * 1024)})
    try:
        r = run(sim.port, "put", clip)
        check(r.returncode != 0 and not os.listdir(os.path.join(mount, "videos")),
              "a file larger than the free space is refused before sending", r)
    finally:
        sim.stop()

    if failures:
        print("%d upload check(s) failed" % len(failures))
        sys.exit(1)
    print("all upload checks passed")


main()
