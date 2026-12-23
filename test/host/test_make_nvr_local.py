"""Runs tools/make_nvr_local.py on fake values: the default from a properties file, --to a profile folder, and --ask.

    python3 -I test/host/test_make_nvr_local.py
"""
import builtins
import contextlib
import getpass
import importlib.util
import io
import os
import re
import stat
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
TOOL = os.path.join(HERE, "..", "..", "tools", "make_nvr_local.py")

failures = 0


def check(cond, what, detail=""):
    global failures
    if not cond:
        failures += 1
        print("FAIL %s %s" % (what, detail))


def read(path):
    with open(path, encoding="utf-8") as f:
        return f.read()


def run(args):
    return subprocess.run([sys.executable, "-I", TOOL] + args, capture_output=True, text=True)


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
        spec = importlib.util.spec_from_file_location("make_nvr_local", TOOL)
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
        props = os.path.join(tmp, "nvr.properties")
        with open(props, "w", encoding="utf-8") as f:
            f.write("nvr.username=propuser\nnvr.password=prop\\=pass\n")

        dst = os.path.join(tmp, "nvr.local")
        r = run(["--from", props, "--to", dst, "--host", "10.1.2.3"])
        check(r.returncode == 0, "default run exits 0", r.stdout + r.stderr)
        check(read(dst) == "HOST=10.1.2.3\nUSERNAME=propuser\nPASSWORD=prop=pass\nHTTP_PORT=80\nRTSP_PORT=554\n",
              "default run writes the properties' login", repr(read(dst)))
        check(stat.S_IMODE(os.stat(dst).st_mode) == 0o600, "nvr.local is mode 600")
        check("propuser" not in r.stdout and "prop=pass" not in r.stdout, "default run prints no login", r.stdout)
        print("ok   make_nvr_local: the default reads the properties file and writes nvr.local (mode 600)")

        r = run(["--from", props, "--to", dst])
        check(r.returncode == 0 and read(dst).startswith("HOST=10.1.2.3\nUSERNAME=propuser\n"),
              "with no --host, the host of the nvr.local it replaces is kept", r.stdout + r.stderr)
        print("ok   make_nvr_local: with no --host it keeps the host of the nvr.local it replaces")

        profile = os.path.join(tmp, "profiles", "brother")
        r = run(["--from", props, "--to", profile])
        check(r.returncode != 0 and not os.path.exists(os.path.join(profile, "nvr.local")),
              "no --host and no nvr.local to take it from writes nothing", r.stdout + r.stderr)
        r = run(["--from", props, "--to", profile, "--host", "10.4.5.6"])
        check(r.returncode == 0 and read(os.path.join(profile, "nvr.local")).startswith("HOST=10.4.5.6\n"),
              "--to a new profile folder writes <folder>/nvr.local", r.stdout + r.stderr)
        addresses = set(re.findall(r"\b\d{1,3}\.\d{1,3}\.\d{1,3}\.\d{1,3}\b", read(TOOL)))
        check(addresses <= {"192.168.1.100"}, "the tool has no built in NVR address, only the example",
              repr(sorted(addresses)))
        print("ok   make_nvr_local: --to a profile folder makes it and writes nvr.local in it; no host, no file")

        mod, asked = load_tool(["", "keptuser", "kept-pass", "kept-pass"])
        code, out = run_main(mod, ["--ask", "--to", profile])
        check(code == 0 and read(os.path.join(profile, "nvr.local")).startswith("HOST=10.4.5.6\nUSERNAME=keptuser\n"),
              "--ask with an empty host answer keeps the existing host", out)
        check("10.4.5.6" in asked[0], "--ask offers the existing host as the default", repr(asked))

        mod, asked = load_tool(["192.168.5.5", "askeduser", "asked-pass", "asked-pass"])
        ask_dst = os.path.join(tmp, "asked")
        code, out = run_main(mod, ["--ask", "--from", os.path.join(tmp, "missing.properties"), "--to", ask_dst])
        check(code == 0, "--ask exits 0", out)
        check(read(os.path.join(ask_dst, "nvr.local")).startswith("HOST=192.168.5.5\nUSERNAME=askeduser\n"
                                                                   "PASSWORD=asked-pass\n"),
              "--ask writes the answers, not the properties file")
        check(len(asked) == 4 and "not shown" in asked[1] and "not shown" in asked[2],
              "--ask asks host, username, password twice", repr(asked))
        check("askeduser" not in out and "asked-pass" not in out, "--ask prints no login", out)
        check("secret=getpass.getpass" in read(TOOL) and 'user = secret(' in read(TOOL),
              "the username and password are read with getpass")

        mod, _ = load_tool(["", "askeduser", "one", "two"])
        code, out = run_main(mod, ["--ask", "--to", os.path.join(tmp, "differ")])
        check(code != 0 and not os.path.exists(os.path.join(tmp, "differ", "nvr.local")),
              "--ask with two different passwords writes nothing", out)
        print("ok   make_nvr_local: --ask asks with no echo for the login, twice for the password, and prints none of it")

    if failures:
        print("%d check(s) failed" % failures)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
