#!/usr/bin/env python3
"""Captures the board's log from the USB port for a while, unfiltered, into a file.

    python3 -I tools/capture_log.py --seconds 30 --out /path/to/board.log
    python3 -I tools/capture_log.py --seconds 60 --out board.log --grep 'fps|Memory|panic'

Every line is written as it arrives, except lines that could hold a Wi-Fi secret: any line with
"assword" or "ssid" in it (any case) is dropped. --grep keeps only matching lines (a Python regex,
any case). The file is appended to, so several captures can share one. At the end the last --tail
lines (default 40) are printed.

Only one program can use the port at a time: close idf.py monitor, and make sure no esptool or
sd_upload.py is running. The port is opened exclusively, so another program that tries to open it
during the capture gets "Resource busy" instead of a garbled transfer. DTR and RTS are never
toggled, so opening the port does not reset the board. Whatever the Mac buffered before the capture
started (old lines from minutes ago) is thrown away first. Plain python3 works (standard library only).
"""
import argparse
import fcntl
import glob
import os
import re
import select
import sys
import termios
import time

SECRET_RE = re.compile(rb"assword|ssid", re.I)


def find_port():
    ports = sorted(glob.glob("/dev/cu.usbmodem*"))
    if len(ports) == 1:
        return ports[0]
    if not ports:
        raise SystemExit("No /dev/cu.usbmodem* port found. Is the board plugged in? Use --port.")
    raise SystemExit("Several ports found (%s). Pick one with --port." % ", ".join(ports))


def open_port(path):
    try:
        fd = os.open(path, os.O_RDONLY | os.O_NOCTTY | os.O_NONBLOCK)
    except OSError as e:
        raise SystemExit("Cannot open %s: %s. Is another program holding the port?" % (path, e.strerror))
    try:
        excl = getattr(termios, "TIOCEXCL", None)
        if excl is not None:
            fcntl.ioctl(fd, excl)
        attrs = termios.tcgetattr(fd)
        attrs[0] = 0
        attrs[1] = 0
        attrs[2] = attrs[2] | termios.CREAD | termios.CLOCAL
        attrs[3] = 0
        attrs[6][termios.VMIN] = 0
        attrs[6][termios.VTIME] = 0
        termios.tcsetattr(fd, termios.TCSANOW, attrs)
        termios.tcflush(fd, termios.TCIFLUSH)
    except termios.error:
        pass
    return fd


def keep(line, pattern):
    if SECRET_RE.search(line):
        return False
    return pattern is None or pattern.search(line) is not None


def capture(fd, seconds, out_path, pattern):
    kept = 0
    buf = b""
    end = time.monotonic() + seconds
    with open(out_path, "ab") as out:
        while time.monotonic() < end:
            ready, _, _ = select.select([fd], [], [], min(0.5, max(0.0, end - time.monotonic())))
            if not ready:
                continue
            try:
                data = os.read(fd, 4096)
            except (BlockingIOError, InterruptedError):
                continue
            except OSError as e:
                sys.stderr.write("Port read failed (%s); the board may have reset or been unplugged.\n" % e.strerror)
                break
            if not data:
                time.sleep(0.05)
                continue
            buf += data
            while b"\n" in buf:
                line, buf = buf.split(b"\n", 1)
                line = line.rstrip(b"\r")
                if keep(line, pattern):
                    out.write(line + b"\n")
                    out.flush()
                    kept += 1
        if buf and keep(buf, pattern):
            out.write(buf + b"\n")
            kept += 1
    return kept


def main(argv=None):
    parser = argparse.ArgumentParser(description="Capture the board's log from the USB port into a file.")
    parser.add_argument("--port", help="serial port (default: the only /dev/cu.usbmodem*)")
    parser.add_argument("--seconds", type=float, default=30.0, help="how long to capture (default 30)")
    parser.add_argument("--out", required=True, help="log file to append to")
    parser.add_argument("--grep", help="keep only lines matching this regex (any case)")
    parser.add_argument("--tail", type=int, default=40, help="lines to print at the end (default 40, 0 for none)")
    args = parser.parse_args(argv)
    pattern = re.compile(args.grep.encode("utf-8"), re.I) if args.grep else None
    port = args.port or find_port()
    fd = open_port(port)
    try:
        kept = capture(fd, args.seconds, args.out, pattern)
    finally:
        os.close(fd)
    print("Captured %d lines from %s into %s" % (kept, port, args.out))
    if args.tail > 0:
        with open(args.out, "rb") as f:
            lines = f.read().decode("utf-8", "replace").splitlines()
        print("\n".join(lines[-args.tail:]))


if __name__ == "__main__":
    main()
