#!/usr/bin/env python3

import argparse
import base64
import fcntl
import glob
import os
import re
import select
import struct
import sys
import termios
import time
import zlib

MAGIC = b"\xa5SDU"
CHUNK_DEFAULT = 16384
REPLY_TIMEOUT = 3.0
RETRIES = 5
NAME_RE = re.compile(r"^[A-Za-z0-9_+\-][A-Za-z0-9._+\-]{0,79}$")
REPLY_RE = re.compile(r"@SDU (.*)$")


class ProtocolError(Exception):
    pass


def frame(kind, payload):
    head = kind.encode("ascii") + struct.pack("<I", len(payload))
    crc = zlib.crc32(head + payload) & 0xFFFFFFFF
    return MAGIC + head + payload + struct.pack("<I", crc)


class Port:
    def __init__(self, path, verbose=False):
        self.verbose = verbose
        self.buf = b""
        self.fd = os.open(path, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
        try:
            excl = getattr(termios, "TIOCEXCL", None)
            if excl is not None:
                fcntl.ioctl(self.fd, excl)
            attrs = termios.tcgetattr(self.fd)
            attrs[0] = 0
            attrs[1] = 0
            cflag = attrs[2]
            cflag &= ~(termios.CSIZE | termios.PARENB | termios.CSTOPB | getattr(termios, "CRTSCTS", 0))
            attrs[2] = cflag | termios.CS8 | termios.CREAD | termios.CLOCAL
            attrs[3] = 0
            attrs[4] = termios.B115200
            attrs[5] = termios.B115200
            attrs[6][termios.VMIN] = 0
            attrs[6][termios.VTIME] = 0
            termios.tcsetattr(self.fd, termios.TCSANOW, attrs)
            flags = fcntl.fcntl(self.fd, fcntl.F_GETFL)
            fcntl.fcntl(self.fd, fcntl.F_SETFL, flags & ~os.O_NONBLOCK)
            termios.tcflush(self.fd, termios.TCIFLUSH)
        except Exception:
            os.close(self.fd)
            raise

    def close(self):
        nxcl = getattr(termios, "TIOCNXCL", None)
        if nxcl is not None:
            try:
                fcntl.ioctl(self.fd, nxcl)
            except OSError:
                pass
        os.close(self.fd)

    def write(self, data):
        view = memoryview(data)
        while view:
            n = os.write(self.fd, view)
            view = view[n:]

    def drain_input(self):
        deadline = time.monotonic() + 0.3
        while time.monotonic() < deadline:
            r, _, _ = select.select([self.fd], [], [], 0.05)
            if not r:
                break
            if not os.read(self.fd, 4096):
                break
        self.buf = b""

    def reply(self, timeout):
        deadline = time.monotonic() + timeout
        while True:
            while b"\n" in self.buf:
                line, self.buf = self.buf.split(b"\n", 1)
                text = line.decode("latin-1").rstrip("\r")
                m = REPLY_RE.search(text)
                if m:
                    return m.group(1).split()
                if self.verbose and text.strip():
                    sys.stderr.write("  [board] %s\n" % text)
            left = deadline - time.monotonic()
            if left <= 0:
                return None
            r, _, _ = select.select([self.fd], [], [], left)
            if r:
                data = os.read(self.fd, 4096)
                if data:
                    self.buf += data


def find_port():
    ports = sorted(glob.glob("/dev/cu.usbmodem*"))
    if len(ports) == 1:
        return ports[0]
    if not ports:
        raise SystemExit("No /dev/cu.usbmodem* port found. Is the board plugged in? Use --port.")
    raise SystemExit("Several ports found (%s). Pick one with --port." % ", ".join(ports))


def request(port, kind, payload, accept, timeout=REPLY_TIMEOUT, tries=3):
    for _ in range(tries):
        port.write(frame(kind, payload))
        deadline = time.monotonic() + timeout
        while True:
            reply = port.reply(max(0.0, deadline - time.monotonic()))
            if reply is None:
                break
            if reply[0] == "ERR":
                raise ProtocolError("board says: %s" % " ".join(reply[1:]))
            if reply[0] in accept:
                return reply
            if reply[0] == "NAK":
                break
    return None


def hello(port, need_sd=True):
    reply = request(port, "I", b"", ("HELLO",), timeout=1.5, tries=3)
    if reply is None:
        raise SystemExit(
            "No answer from the board. Check that the firmware with SD upload is flashed and that "
            "idf.py monitor (or any other program) is not holding the port.")
    if need_sd and reply[2] != "1":
        raise SystemExit("The board answered but no SD card is mounted.")
    return int(reply[3]), int(reply[4])


def human(n):
    return "%.1f MB" % (n / 1048576.0) if n >= 1048576 else "%.1f KB" % (n / 1024.0)


def cmd_ls(port, folder):
    hello(port)
    port.write(frame("L", folder.encode("ascii")))
    files = []
    deadline = time.monotonic() + 10.0
    while True:
        reply = port.reply(max(0.0, deadline - time.monotonic()))
        if reply is None:
            raise SystemExit("Timed out while listing /sdcard/%s" % folder)
        if reply[0] == "ERR":
            raise SystemExit("board says: %s" % " ".join(reply[1:]))
        if reply[0] == "FILE":
            files.append((int(reply[1]), " ".join(reply[2:])))
            continue
        if reply[0] == "LISTEND":
            free_kb = int(reply[2])
            break
    print("/sdcard/%s: %d file(s), %s free" % (folder, len(files), human(free_kb * 1024)))
    for size, name in sorted(files, key=lambda f: f[1].lower()):
        print("  %10s  %s" % (human(size), name))


RM_ERRORS = {
    "nofile": "there is no such file",
    "notfile": "it is not a regular file (folders are never removed)",
    "inuse": "the board is playing it right now; let Aerials move to another clip (or leave the app) and try again",
    "busy": "an upload is in progress",
    "badname": "the name is not allowed",
    "badfolder": "that folder is not allowed",
}


def cmd_rm(port, folder, name):
    if not NAME_RE.match(name):
        raise SystemExit("Name %r is not allowed: one file name, letters, digits, . _ + - (no wildcards or paths)." % name)
    hello(port)
    try:
        reply = request(port, "R", ("%s/%s" % (folder, name)).encode("ascii"), ("REMOVED",), timeout=5.0, tries=1)
    except ProtocolError as e:
        why = RM_ERRORS.get(str(e).replace("board says: ", "").split(" ")[0], str(e))
        raise SystemExit("Could not remove /sdcard/%s/%s: %s." % (folder, name, why))
    if reply is None:
        raise SystemExit("No answer from the board to the remove request.")
    print("Removed /sdcard/%s/%s (%s)" % (folder, name, human(int(reply[1]))))


def cmd_put(port, path, folder, name, chunk):
    data_size = os.path.getsize(path)
    if data_size > 0xFFFFFFFF:
        raise SystemExit("FAT32 cannot hold files of 4 GB or more.")
    if not NAME_RE.match(name):
        raise SystemExit("Name %r is not allowed: use letters, digits, . _ + - (up to 80 characters)." % name)

    crc = 0
    with open(path, "rb") as f:
        while True:
            block = f.read(1 << 20)
            if not block:
                break
            crc = zlib.crc32(block, crc)
    crc &= 0xFFFFFFFF

    board_chunk, free_kb = hello(port)
    chunk = max(512, min(chunk, board_chunk))
    if free_kb * 1024 < data_size:
        raise SystemExit("Not enough space on the card: %s free, file is %s." % (human(free_kb * 1024), human(data_size)))

    header = ("%s/%s %d %08x" % (folder, name, data_size, crc)).encode("ascii")
    try:
        reply = request(port, "P", header, ("READY",), timeout=5.0)
    except ProtocolError as e:
        raise SystemExit(str(e))
    if reply is None:
        raise SystemExit("The board did not accept the upload header.")

    print("Sending %s (%s, CRC32 %08x) to /sdcard/%s/%s in %d byte chunks"
          % (path, human(data_size), crc, folder, name, chunk))
    start = time.monotonic()
    sent = 0
    seq = 0
    last_draw = 0.0
    with open(path, "rb") as f:
        while sent < data_size:
            block = f.read(chunk)
            payload = struct.pack("<I", seq) + block
            for attempt in range(RETRIES):
                port.write(frame("D", payload))
                acked = False
                deadline = time.monotonic() + REPLY_TIMEOUT
                while True:
                    reply = port.reply(max(0.0, deadline - time.monotonic()))
                    if reply is None:
                        break
                    if reply[0] == "ERR":
                        print()
                        raise SystemExit("board says: %s" % " ".join(reply[1:]))
                    if reply[0] == "ACK" and int(reply[1]) == seq:
                        acked = True
                        break
                    if reply[0] == "NAK":
                        break
                if acked:
                    break
                sys.stderr.write("\n  chunk %d not acknowledged, retry %d of %d\n" % (seq, attempt + 1, RETRIES - 1))
            else:
                port.write(frame("A", b""))
                raise SystemExit("Giving up: chunk %d was not acknowledged after %d tries." % (seq, RETRIES))
            sent += len(block)
            seq += 1
            now = time.monotonic()
            if now - last_draw >= 0.25 or sent == data_size:
                last_draw = now
                elapsed = max(now - start, 1e-6)
                rate = sent / elapsed
                eta = (data_size - sent) / rate if rate > 0 else 0
                sys.stdout.write("\r  %5.1f%%  %s of %s  %4.0f KB/s  ETA %3.0f s "
                                 % (100.0 * sent / max(data_size, 1), human(sent), human(data_size), rate / 1024, eta))
                sys.stdout.flush()
    print()
    print("Verifying on the card (the board reads the file back and checks its CRC32)...")
    verify_timeout = 30.0 + data_size / (256 * 1024.0)
    port.write(frame("E", b""))
    deadline = time.monotonic() + verify_timeout
    while True:
        reply = port.reply(max(0.0, deadline - time.monotonic()))
        if reply is None:
            raise SystemExit("Timed out waiting for the final check.")
        if reply[0] == "ERR":
            raise SystemExit("Final check failed, board says: %s" % " ".join(reply[1:]))
        if reply[0] == "DONE":
            size, board_crc = int(reply[1]), int(reply[2], 16)
            if size != data_size or board_crc != crc:
                raise SystemExit("Mismatch: board has %d bytes CRC %08x, expected %d bytes CRC %08x"
                                 % (size, board_crc, data_size, crc))
            break
    elapsed = time.monotonic() - start
    print("Done: /sdcard/%s/%s, %s in %.1f s (%.0f KB/s), CRC32 %08x matches"
          % (folder, name, human(data_size), elapsed, data_size / 1024.0 / max(elapsed, 1e-6), crc))


SHOT_STRIP = 32


def write_png(path, width, height, rows_rgb):
    raw = b"".join(b"\x00" + rows_rgb[y] for y in range(height))

    def chunk(kind, data):
        body = kind + data
        return struct.pack(">I", len(data)) + body + struct.pack(">I", zlib.crc32(body) & 0xFFFFFFFF)

    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b"")
    with open(path, "wb") as f:
        f.write(png)


def rgb565_to_rgb(data):
    out = bytearray(len(data) // 2 * 3)
    o = 0
    for i in range(0, len(data), 2):
        v = data[i] | (data[i + 1] << 8)
        r, g, b = (v >> 11) & 0x1F, (v >> 5) & 0x3F, v & 0x1F
        out[o] = (r * 255 + 15) // 31
        out[o + 1] = (g * 255 + 31) // 63
        out[o + 2] = (b * 255 + 15) // 31
        o += 3
    return bytes(out)


def shot_strip(port, y0, rows):
    """Asks the board for screen rows y0 .. y0 + rows - 1; returns (width, height, {y: rgb565 bytes})."""
    port.write(frame("G", ("%d %d" % (y0, rows)).encode("ascii")))
    width = height = None
    got = {}
    deadline = time.monotonic() + 10.0
    while True:
        reply = port.reply(max(0.0, deadline - time.monotonic()))
        if reply is None:
            raise ProtocolError("timed out on rows %d to %d" % (y0, y0 + rows - 1))
        if reply[0] == "ERR":
            raise SystemExit("board says: %s" % " ".join(reply[1:]))
        if reply[0] == "NAK":
            raise ProtocolError("request not received")
        if reply[0] == "SHOT":
            width, height = int(reply[1]), int(reply[2])
        elif reply[0] == "PX" and len(reply) == 4:
            data = base64.b64decode(reply[3])
            if zlib.crc32(data) & 0xFFFFFFFF == int(reply[2], 16) and len(data) == width * 2:
                got[int(reply[1])] = data
        elif reply[0] == "SHOTEND":
            return width, height, got


def cmd_screenshot(port, out, top):
    hello(port, need_sd=False)
    width, height, _ = shot_strip(port, 0, 0)
    last = height if top is None else max(1, min(top, height))
    rows_rgb = {}
    y = 0
    while y < last:
        n = min(SHOT_STRIP, last - y)
        for attempt in range(RETRIES):
            try:
                _, _, got = shot_strip(port, y, n)
            except ProtocolError as e:
                sys.stderr.write("  rows %d to %d: %s, retry %d\n" % (y, y + n - 1, e, attempt + 1))
                port.drain_input()
                continue
            if all((y + r) in got for r in range(n)):
                break
            sys.stderr.write("  rows %d to %d arrived damaged, retry %d\n" % (y, y + n - 1, attempt + 1))
        else:
            raise SystemExit("Giving up on rows %d to %d after %d tries." % (y, y + n - 1, RETRIES))
        for r in range(n):
            rows_rgb[y + r] = rgb565_to_rgb(got[y + r])
        y += n
    write_png(out, width, last, rows_rgb)
    print("Saved %s (%d x %d of a %d x %d screen)" % (out, width, last, width, height))


# SD card folders the board accepts; compare is Aerials compare mode, poker holds Poker's felt, orbit Orbit Duet's
# music (README).
FOLDERS = ("videos", "pictures", "compare", "poker", "orbit")


def main(argv=None):
    parser = argparse.ArgumentParser(description="Copy, list and remove files on the board's SD card over USB, and take screenshots.")
    parser.add_argument("--port", help="serial port (default: the only /dev/cu.usbmodem*)")
    parser.add_argument("-v", "--verbose", action="store_true", help="show the board's log lines")
    sub = parser.add_subparsers(dest="cmd", required=True)
    p_put = sub.add_parser("put", help="send a file")
    p_put.add_argument("file")
    p_put.add_argument("--dest", choices=FOLDERS, default="videos")
    p_put.add_argument("--name", help="file name on the card (default: the local name)")
    p_put.add_argument("--chunk", type=int, default=CHUNK_DEFAULT, help="chunk size in bytes (max 16384)")
    p_ls = sub.add_parser("ls", help="list a folder")
    p_ls.add_argument("folder", nargs="?", choices=FOLDERS, default="videos")
    p_rm = sub.add_parser("rm", help="remove one file (no wildcards, never a folder)")
    p_rm.add_argument("folder", choices=FOLDERS)
    p_rm.add_argument("name")
    p_shot = sub.add_parser("screenshot", help="save what the screen shows as a PNG")
    p_shot.add_argument("out", help="PNG file to write")
    p_shot.add_argument("--top", type=int, help="only the top N rows (default: the whole screen)")
    args = parser.parse_args(argv)

    port = Port(args.port or find_port(), args.verbose)
    try:
        port.drain_input()
        if args.cmd == "ls":
            cmd_ls(port, args.folder)
        elif args.cmd == "rm":
            cmd_rm(port, args.folder, args.name)
        elif args.cmd == "screenshot":
            cmd_screenshot(port, args.out, args.top)
        else:
            cmd_put(port, args.file, args.dest, args.name or os.path.basename(args.file), args.chunk)
    except KeyboardInterrupt:
        port.write(frame("A", b""))
        raise SystemExit("\nCancelled; the partial file on the card was removed.")
    finally:
        port.close()


if __name__ == "__main__":
    main()
