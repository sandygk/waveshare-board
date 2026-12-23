"""Runs tools/capture_log.py against a pseudo terminal and checks what lands in the file.

    python3 -I test/host/test_capture_log.py
"""
import os
import pty
import subprocess
import sys
import tempfile
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
TOOL = os.path.join(HERE, "..", "..", "tools", "capture_log.py")

LINES = [
    b"I (1361) SDUpload: SD upload over USB ready",
    b"I (2000) WiFi: Password set for network",
    b"I (2001) WiFi: SSID is HomeNet",
    b"I (2002) wifi: ssid HomeNet connected",
    b"I (5000) VideoPlayer: 19.8 fps shown (target 20.0)",
    b"E (6000) Memory: Not enough memory for decode buffers",
]


def run(extra):
    master, slave = pty.openpty()
    name = os.ttyname(slave)
    with tempfile.TemporaryDirectory() as tmp:
        out = os.path.join(tmp, "board.log")
        os.write(master, b"I (100) Stale: buffered before the capture started\r\n")
        time.sleep(0.1)
        proc = subprocess.Popen([sys.executable, "-I", TOOL, "--port", name, "--seconds", "2", "--out", out,
                                 "--tail", "0"] + extra, stdout=subprocess.PIPE, stderr=subprocess.PIPE)

        def feed():
            time.sleep(0.4)
            for line in LINES:
                os.write(master, line + b"\r\n")
                time.sleep(0.02)
            os.write(master, b"I (7000) partial line with no newline")

        t = threading.Thread(target=feed)
        t.start()
        stdout, stderr = proc.communicate(timeout=10)
        t.join()
        os.close(master)
        os.close(slave)
        if proc.returncode != 0:
            raise SystemExit("capture_log.py failed: %s" % stderr.decode())
        with open(out, "rb") as f:
            return f.read().splitlines(), stdout.decode()


def check(cond, what):
    if not cond:
        raise SystemExit("FAIL: " + what)
    print("ok   " + what)


def main():
    lines, stdout = run([])
    check(LINES[0] in lines and LINES[4] in lines and LINES[5] in lines, "ordinary lines are kept")
    check(not any(b"assword" in l or b"ssid" in l.lower() for l in lines), "password and SSID lines are dropped")
    check(all(not l.endswith(b"\r") for l in lines), "carriage returns are stripped")
    check(not any(b"Stale" in l for l in lines), "lines buffered before the capture are thrown away")
    check(lines[-1] == b"I (7000) partial line with no newline", "a last line with no newline is kept")
    check("Captured 4 lines" in stdout, "the summary counts kept lines")

    lines, _ = run(["--grep", "fps|memory"])
    check(lines == [LINES[4], LINES[5]], "--grep keeps only matching lines, any case")
    print("capture_log: all checks passed")


if __name__ == "__main__":
    main()
