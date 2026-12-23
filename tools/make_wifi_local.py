#!/usr/bin/env python3
"""Writes a board profile's wifi.local (mode 600), asking for the network name and password in the terminal.

    python3 -I tools/make_wifi_local.py --to profiles/<name>

It asks for the network name (shown) and the password (not shown, twice), so the password is never typed on a
command line or into a chat. --to takes a board profile folder (wifi.local goes in it) or a file ending in .local.
It never prints the password, only its length. The build reads wifi.local through cmake/wifi_local.cmake into
build/generated (ignored by git).
"""
import argparse
import getpass
import os
import sys


def target_file(dst):
    """--to: a file ending in .local, or a board profile folder that gets wifi.local."""
    if os.path.isdir(dst) or not dst.endswith(".local"):
        os.makedirs(dst, mode=0o700, exist_ok=True)
        return os.path.join(dst, "wifi.local")
    return dst


def ask(prompt=input, secret=getpass.getpass):
    """Asks for the SSID (shown) and the password (not shown, twice). None when they differ or one is empty."""
    ssid = prompt("Wi-Fi network name (SSID, exactly as the router shows it): ").strip()
    password = secret("Wi-Fi password (not shown): ")
    if password != secret("Wi-Fi password again: "):
        print("the two passwords differ; nothing written")
        return None
    if not ssid or not password:
        print("the network name or password is empty; nothing written")
        return None
    for name, v in (("network name", ssid), ("password", password)):
        if "\n" in v or "\r" in v:
            print("the %s has a line break; nothing written" % name)
            return None
    return ssid, password


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--to", dest="dst", required=True, help="board profile folder, or the wifi.local file to write")
    args = ap.parse_args()
    answers = ask()
    if answers is None:
        return 1
    ssid, password = answers
    dst = target_file(args.dst)
    tmp = dst + ".tmp"
    fd = os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
    with os.fdopen(fd, "w", encoding="utf-8") as f:
        f.write("SSID=%s\nPASSWORD=%s\n" % (ssid, password))
    os.chmod(tmp, 0o600)
    os.replace(tmp, dst)
    print("wrote %s (mode 600): network name length %d, password length %d" % (dst, len(ssid), len(password)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
