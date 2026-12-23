"""Runs tools/make_wifi_local.py on fake answers: --to a profile folder, two different passwords, an empty name.

    python3 -I test/host/test_make_wifi_local.py
"""
import builtins
import contextlib
import getpass
import importlib.util
import io
import os
import stat
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
TOOL = os.path.join(HERE, "..", "..", "tools", "make_wifi_local.py")

failures = 0


def check(cond, what, detail=""):
    global failures
    if not cond:
        failures += 1
        print("FAIL %s %s" % (what, detail))


def read(path):
    with open(path, encoding="utf-8") as f:
        return f.read()


def load_tool(answers):
    """The tool as a module, with input and getpass answering from the list in order."""
    answers = list(answers)
    asked = []

    def answer(prompt=""):
        asked.append(prompt)
        return answers.pop(0)

    saved_input, saved_getpass = builtins.input, getpass.getpass
    builtins.input, getpass.getpass = answer, answer
    try:
        spec = importlib.util.spec_from_file_location("make_wifi_local", TOOL)
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)
    finally:
        builtins.input, getpass.getpass = saved_input, saved_getpass
    return mod, asked


def run_main(mod, args):
    saved = sys.argv
    sys.argv = [TOOL] + args
    out = io.StringIO()
    try:
        with contextlib.redirect_stdout(out):
            code = mod.main()
    finally:
        sys.argv = saved
    return code, out.getvalue()


def main():
    with tempfile.TemporaryDirectory() as tmp:
        profile = os.path.join(tmp, "profiles", "test")
        mod, asked = load_tool(["Test Net", "test-wifi-pass", "test-wifi-pass"])
        code, out = run_main(mod, ["--to", profile])
        dst = os.path.join(profile, "wifi.local")
        check(code == 0 and read(dst) == "SSID=Test Net\nPASSWORD=test-wifi-pass\n", "writes SSID and PASSWORD", out)
        check(stat.S_IMODE(os.stat(dst).st_mode) == 0o600, "wifi.local is mode 600")
        check(len(asked) == 3 and "not shown" in asked[1], "asks the name, then the password twice", repr(asked))
        check("test-wifi-pass" not in out, "prints no password", out)
        check("secret=getpass.getpass" in read(TOOL), "the password is read with getpass")
        print("ok   make_wifi_local: --to a profile folder writes wifi.local (mode 600) and prints no password")

        mod, _ = load_tool(["Test Net", "one", "two"])
        code, out = run_main(mod, ["--to", os.path.join(tmp, "differ")])
        check(code != 0 and not os.path.exists(os.path.join(tmp, "differ", "wifi.local")),
              "two different passwords write nothing", out)
        mod, _ = load_tool(["", "pass", "pass"])
        code, out = run_main(mod, ["--to", os.path.join(tmp, "empty")])
        check(code != 0 and not os.path.exists(os.path.join(tmp, "empty", "wifi.local")),
              "an empty network name writes nothing", out)
        print("ok   make_wifi_local: different passwords or an empty name write nothing")

    if failures:
        print("%d check(s) failed" % failures)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
