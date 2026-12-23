"""Checks where tools/encode_1up.py gets the PC's LAN address: $ENCODE_1UP_HOST, else encode_1up.local next to the
repo, else nothing (the tool stops before any SSH). It never connects.

    python3 -I test/host/test_encode_1up.py
"""
import importlib.util
import os
import re
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
TOOL = os.path.join(HERE, "..", "..", "tools", "encode_1up.py")

failures = 0


def check(cond, what, detail=""):
    global failures
    if not cond:
        failures += 1
        print("FAIL %s %s" % (what, detail))


def load_tool():
    spec = importlib.util.spec_from_file_location("encode_1up", TOOL)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def main():
    mod = load_tool()
    with tempfile.TemporaryDirectory() as tmp:
        # A made up repo (not a git repo) with tools/ in it, so only the file next to it counts.
        tools = os.path.join(tmp, "repo", "tools")
        os.makedirs(tools)
        check(mod.pc_host(env={}, here=tools) == "", "no variable and no file: no address")
        with open(os.path.join(tmp, "encode_1up.local"), "w", encoding="utf-8") as f:
            f.write("# the PC\nHOST=10.9.8.7\n")
        check(mod.pc_host(env={}, here=tools) == "10.9.8.7", "the address comes from encode_1up.local next to the repo")
        check(mod.pc_host(env={"ENCODE_1UP_HOST": "10.1.1.1"}, here=tools) == "10.1.1.1",
              "ENCODE_1UP_HOST wins over the file")
        print("ok   encode_1up: the PC address is ENCODE_1UP_HOST, else encode_1up.local next to the repo")

    tunnel = mod.ssh_command("10.9.8.7", False)
    direct = mod.ssh_command("10.9.8.7", True)
    check("HostKeyAlias=10.9.8.7" in tunnel and tunnel[-1] == "sandy@127.0.0.1", "the tunnel names the PC's host key",
          repr(tunnel))
    check(direct[-1] == "sandy@10.9.8.7", "--direct connects to the PC's address", repr(direct))
    with open(TOOL, encoding="utf-8") as f:
        text = f.read()
    check(not re.search(r"\b10\.0\.0\.\d+\b", text) and "C:\\Users\\" not in text,
          "the tool has no built in LAN address or Windows home folder")

    env = {k: v for k, v in os.environ.items() if k != "ENCODE_1UP_HOST"}
    with tempfile.TemporaryDirectory() as tmp:
        # A copy of the tool alone in a folder: no address anywhere, so it stops before SSH.
        tools = os.path.join(tmp, "repo", "tools")
        os.makedirs(tools)
        copy = os.path.join(tools, "encode_1up.py")
        with open(copy, "w", encoding="utf-8") as f:
            f.write(text)
        r = subprocess.run([sys.executable, "-I", copy, "--check"], capture_output=True, text=True, env=env, cwd=tmp,
                           timeout=30)
        check(r.returncode == 2 and '"ok": false' in r.stdout and "ENCODE_1UP_HOST" in r.stdout,
              "with no address it stops and says how to set one", r.stdout + r.stderr)
    print("ok   encode_1up: no built in address; with none set it stops before SSH")

    if failures:
        print("%d check(s) failed" % failures)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
