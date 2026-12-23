#!/usr/bin/env python3
"""Encodes one aerial video on 1up (Sandy's Windows PC) for the board, by piping tools/encode_1up.ps1
to PowerShell over SSH. 1up downloads the source, converts it with ffmpeg and checks the result; the
file lands in D:\\Projects\\Waveshare\\aerials\\board-480 on 1up. Nothing is copied to the PC.

    python3 -I tools/encode_1up.py --check
    python3 -I tools/encode_1up.py --url URL --name apple-mountains-china [--bytes N] [--q 6]

--check only reads: it confirms SSH works, ffmpeg is where the script expects it and the output
folder exists. A run prints one JSON line: ok, file, frames, bytes, seconds, avg_frame_kb,
max_frame_kb, or a reason when it failed.

SSH goes through the tunnel Sandy starts in Terminal (127.0.0.1:2222 to 1up's port 22), because
macOS keeps Bench sessions off the home network. --direct connects to the PC's LAN address (ENCODE_1UP_HOST) instead, for a
shell that can reach the LAN. See the 1up-pc-access skill for the SSH options.

The videos are for Sandy's personal use only: never publish, commit or upload them anywhere else.
"""
import argparse
import json
import os
import re
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
KEY = os.path.expanduser("~/.ssh/id_ed25519_personal")
PC = os.environ.get("ENCODE_1UP_HOST", "your-pc-lan-ip")
COMMON = ["-o", "ProxyCommand=none", "-i", KEY, "-o", "IdentitiesOnly=yes", "-o", "BatchMode=yes",
          "-o", "ConnectTimeout=10", "-o", "ServerAliveInterval=30", "-o", "ServerAliveCountMax=4"]
TUNNEL = ["ssh", "-p", "2222", "-o", "HostKeyAlias=" + PC] + COMMON + ["sandy@127.0.0.1"]
DIRECT = ["ssh"] + COMMON + ["sandy@" + PC]
PS = 'powershell -NoProfile -ExecutionPolicy Bypass -Command "$s=[Console]::In.ReadToEnd(); & ([scriptblock]::Create($s))"'
NAME_RE = re.compile(r"^[A-Za-z0-9_+\-][A-Za-z0-9._+\-]{0,72}$")
CHECK = r"""
$Bin = Join-Path $env:LOCALAPPDATA 'Microsoft\WinGet\Packages\Gyan.FFmpeg_Microsoft.Winget.Source_8wekyb3d8bbwe\ffmpeg-9.1-full_build\bin'
$d = 'D:\Projects\Waveshare\aerials\board-480'
$n = 0; if (Test-Path -LiteralPath $d) { $n = (Get-ChildItem -LiteralPath $d -File -Filter '*.mjpeg').Count }
Write-Output ('RESULT ' + ([ordered]@{ ok = $true; ffmpeg = (Test-Path -LiteralPath (Join-Path $Bin 'ffmpeg.exe'));
  ffprobe = (Test-Path -LiteralPath (Join-Path $Bin 'ffprobe.exe')); folder = (Test-Path -LiteralPath $d); mjpeg_files = $n;
  d_free_gb = [math]::Round((Get-PSDrive D).Free / 1GB, 1) } | ConvertTo-Json -Compress))
"""


def run(ssh, script, timeout):
    started = time.time()
    try:
        r = subprocess.run(ssh + [PS], input=script, capture_output=True, text=True, timeout=timeout)
    except subprocess.TimeoutExpired:
        return {"ok": False, "reason": "no answer from 1up within %d s" % timeout}
    res = None
    for line in r.stdout.splitlines():
        if line.startswith("RESULT "):
            res = json.loads(line[7:])
    if res is None:
        tail = (r.stderr or r.stdout).strip()[-300:]
        res = {"ok": False, "ssh_exit": r.returncode, "reason": "no RESULT (ssh exit %d): %s" % (r.returncode, tail)}
    res["wall_s"] = round(time.time() - started, 1)
    return res


def main(argv=None):
    p = argparse.ArgumentParser(description="Encode one aerial video on 1up for the board.")
    p.add_argument("--check", action="store_true", help="only check SSH, ffmpeg and the output folder")
    p.add_argument("--url", help="source video URL (http or https)")
    p.add_argument("--name", help="output name with no extension, for example apple-mountains-china")
    p.add_argument("--bytes", type=int, default=0, help="expected source size in bytes (0 if unknown)")
    p.add_argument("--q", type=int, default=6, help="MJPEG quality, 2 (best) to 31 (default 6)")
    p.add_argument("--direct", action="store_true", help="connect to ENCODE_1UP_HOST instead of the 2222 tunnel")
    args = p.parse_args(argv)
    ssh = DIRECT if args.direct else TUNNEL
    if args.check:
        print(json.dumps(run(ssh, CHECK, 60)))
        return
    if not args.url or not args.name:
        p.error("--url and --name are required (or use --check)")
    if not re.match(r"^https?://", args.url) or "'" in args.url or '"' in args.url:
        p.error("--url must be http or https with no quotes")
    if not NAME_RE.match(args.name):
        p.error("--name may use letters, digits and . _ + - (the board's file name rules)")
    if not 2 <= args.q <= 31:
        p.error("--q must be 2 to 31")
    ext = os.path.splitext(args.url.split("?")[0])[1] or ".mov"
    if not re.match(r"^\.[A-Za-z0-9]{1,5}$", ext):
        ext = ".mov"
    header = "$Url='%s'\n$Bytes=%d\n$Name='%s'\n$Ext='%s'\n$Q=%d\n" % (args.url, args.bytes, args.name, ext, args.q)
    with open(os.path.join(HERE, "encode_1up.ps1"), encoding="utf-8") as f:
        script = header + f.read()
    res = run(ssh, script, 3000)
    print(json.dumps(res))
    sys.exit(0 if res.get("ok") else 1)


if __name__ == "__main__":
    main()
