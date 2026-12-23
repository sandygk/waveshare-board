#!/usr/bin/env python3
"""Writes ~/src/apps/waveshare/nvr.local (mode 600) from the TV app's nvr.properties, for the Cameras app's build.

    python3 -I tools/make_nvr_local.py [--from PATH] [--to PATH] [--host 192.168.1.100]
    python3 -I tools/make_nvr_local.py --ask --to ../profiles/<name>

It reads nvr.username and nvr.password from the properties file and writes HOST, USERNAME, PASSWORD,
HTTP_PORT and RTSP_PORT lines. Without --host it keeps the HOST of the nvr.local it replaces (with --ask, that
host is the default answer); with neither, --ask asks for it and the properties run stops. With --ask it asks for the host, username and password instead (the username
and password with no echo, the password twice), so no password is typed on a command line. --to takes a file
or a board profile folder (nvr.local goes in it). It never prints the username or password, only their
lengths. The build reads nvr.local through cmake/nvr_local.cmake into build/generated (ignored by git).
"""
import argparse
import getpass
import os
import sys

HOME = os.path.expanduser("~")
DEFAULT_FROM = os.path.join(HOME, "src/apps/tv-cameras/nvr.properties")
DEFAULT_TO = os.path.join(HOME, "src/apps/waveshare/nvr.local")


def unescape(value):
    """Java properties escapes: \\: \\= \\\\ \\t \\n and \\uXXXX."""
    out = []
    i = 0
    while i < len(value):
        c = value[i]
        if c == "\\" and i + 1 < len(value):
            n = value[i + 1]
            if n == "u" and i + 5 < len(value):
                out.append(chr(int(value[i + 2:i + 6], 16)))
                i += 6
                continue
            out.append({"t": "\t", "n": "\n", "r": "\r", "f": "\f"}.get(n, n))
            i += 2
            continue
        out.append(c)
        i += 1
    return "".join(out)


def read_properties(path):
    props = {}
    with open(path, encoding="utf-8") as f:
        for raw in f:
            line = raw.strip("\r\n").lstrip()
            if not line or line[0] in "#!":
                continue
            # key ends at the first unescaped = or : (or whitespace)
            k = 0
            while k < len(line):
                if line[k] == "\\":
                    k += 2
                    continue
                if line[k] in "=: \t":
                    break
                k += 1
            key = unescape(line[:k])
            rest = line[k:].lstrip(" \t")
            if rest[:1] in ("=", ":"):
                rest = rest[1:].lstrip(" \t")
            props[key] = unescape(rest)
    return props


def target_file(dst):
    """--to: a file, or a board profile folder (an existing folder, or a path not ending in .local) that gets nvr.local."""
    if os.path.isdir(dst) or not dst.endswith(".local"):
        os.makedirs(dst, mode=0o700, exist_ok=True)
        return os.path.join(dst, "nvr.local")
    return dst


def existing_host(dst):
    """The HOST= value of the nvr.local that --to points at, "" when there is no such file or line."""
    path = os.path.join(dst, "nvr.local") if os.path.isdir(dst) else dst
    try:
        with open(path, encoding="utf-8") as f:
            for line in f:
                if line.startswith("HOST="):
                    return line[5:].strip()
    except OSError:
        pass
    return ""


def ask(host_default, prompt=input, secret=getpass.getpass):
    """Asks for the host (shown), username and password (not shown, the password twice). None when cancelled."""
    if host_default:
        host = prompt("NVR host [%s]: " % host_default).strip() or host_default
    else:
        host = prompt("NVR host (its IP address, for example 192.168.1.100): ").strip()
    user = secret("NVR username (not shown): ").strip()
    password = secret("NVR password (not shown): ")
    if password != secret("NVR password again: "):
        print("the two passwords differ; nothing written")
        return None
    return host, user, password


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--from", dest="src", default=DEFAULT_FROM)
    ap.add_argument("--to", dest="dst", default=DEFAULT_TO,
                    help="nvr.local to write, or a board profile folder to write it in")
    ap.add_argument("--host", default=None,
                    help="the NVR's address on the home network (default: the HOST of the nvr.local it replaces)")
    ap.add_argument("--ask", action="store_true",
                    help="ask for the host, username and password (no echo) instead of reading --from")
    args = ap.parse_args()
    host_default = args.host or existing_host(args.dst)
    if args.ask:
        answers = ask(host_default)
        if answers is None:
            return 1
        host, user, password = answers
        source = "the answers"
    else:
        props = read_properties(args.src)
        host = host_default
        if not host:
            print("no --host given and no HOST in an existing %s; nothing written" % args.dst)
            return 1
        user = props.get("nvr.username", "").strip()
        password = props.get("nvr.password", "")
        source = args.src
    if not host or not user or not password:
        print("host, username or password missing in %s; nothing written" % source)
        return 1
    for name, v in (("host", host), ("username", user), ("password", password)):
        if "\n" in v or "\r" in v:
            print("the %s has a line break; nothing written" % name)
            return 1
    dst = target_file(args.dst)
    text = "HOST=%s\nUSERNAME=%s\nPASSWORD=%s\nHTTP_PORT=80\nRTSP_PORT=554\n" % (host, user, password)
    tmp = dst + ".tmp"
    fd = os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
    with os.fdopen(fd, "w", encoding="utf-8") as f:
        f.write(text)
    os.chmod(tmp, 0o600)
    os.replace(tmp, dst)
    print("wrote %s (mode 600): host %s, username length %d, password length %d"
          % (dst, host, len(user), len(password)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
