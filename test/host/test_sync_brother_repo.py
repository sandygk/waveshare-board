"""Runs tools/sync_brother_repo.sh between two made up git repos: what it leaves out, what it changes, the files it
removes, the scan, and when --commit refuses. No real repo, no network, no push.

    python3 -I test/host/test_sync_brother_repo.py
"""
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
TOOL = os.path.join(HERE, "..", "..", "tools", "sync_brother_repo.sh")

failures = 0
ENV = dict(os.environ, GIT_CONFIG_GLOBAL=os.devnull, GIT_CONFIG_NOSYSTEM="1", GIT_TERMINAL_PROMPT="0")


def check(cond, what, detail=""):
    global failures
    if not cond:
        failures += 1
        print("FAIL %s %s" % (what, detail))


def git(repo, *args):
    return subprocess.run(["git", "-C", repo] + list(args), capture_output=True, text=True, env=ENV, check=True).stdout


def write(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8") as f:
        f.write(text)


def read(path):
    with open(path, encoding="utf-8") as f:
        return f.read()


def new_repo(path, email):
    os.makedirs(path)
    git(path, "init", "-q", "-b", "main")
    git(path, "config", "user.name", "Test")
    git(path, "config", "user.email", email)


def commit_all(repo, message):
    git(repo, "add", "-A")
    git(repo, "commit", "-q", "-m", message)


def sync(src, dest, *args):
    return subprocess.run(["bash", os.path.join(src, "tools", "sync_brother_repo.sh"), dest] + list(args),
                          capture_output=True, text=True, env=ENV)


def main():
    with tempfile.TemporaryDirectory() as tmp:
        src = os.path.join(tmp, "firmware")
        new_repo(src, "owner@example.org")
        write(os.path.join(src, "README.md"), "# Firmware\n\nThe notes.\n")
        write(os.path.join(src, "dependencies.lock"),
              "  core:\n    source:\n      path: /Users/someone/src/w/vendor/Demo/components/core\n      type: local\n")
        write(os.path.join(src, "share", "CLAUDE.md"), "# Setup guide\n")
        write(os.path.join(src, "share", "README.md"), "**Setting up a board:** see CLAUDE.md.\n")
        write(os.path.join(src, "media", "clip.txt"), "private\n")
        write(os.path.join(src, "backups", "old.txt"), "private\n")
        write(os.path.join(src, "main", "keep.local"), "SECRET=1\n")
        write(os.path.join(src, "components", "brookesia_app_poker", "assets", "poker_icon_felt_112.c"), "felt\n")
        write(os.path.join(src, "components", "app.cpp"), "int x;\n")
        write(os.path.join(src, "test", "host", "fixture.txt"), "HOST=10.0.0.50\n")
        os.makedirs(os.path.join(src, "tools"))
        shutil.copy(TOOL, os.path.join(src, "tools", "sync_brother_repo.sh"))
        commit_all(src, "firmware")

        dest = os.path.join(tmp, "brother")
        new_repo(dest, "brother@example.org")
        write(os.path.join(dest, "README.md"), "# Old\n")
        write(os.path.join(dest, "gone.txt"), "left the firmware\n")
        commit_all(dest, "first")
        first = git(dest, "rev-parse", "HEAD").strip()

        r = sync(src, dest)
        check(r.returncode == 0, "a sync with no --commit exits 0", r.stdout + r.stderr)
        check(git(dest, "rev-parse", "HEAD").strip() == first, "with no --commit nothing is committed")
        staged = set(git(dest, "diff", "--cached", "--name-only").split())
        files = set(git(dest, "ls-files").split())
        check("gone.txt" not in files and not os.path.exists(os.path.join(dest, "gone.txt")),
              "a tracked file the firmware does not have is removed", repr(files))
        for private in ("media/clip.txt", "backups/old.txt", "main/keep.local",
                        "components/brookesia_app_poker/assets/poker_icon_felt_112.c"):
            check(private not in files and not os.path.exists(os.path.join(dest, private)), "left out: " + private)
        check("share/CLAUDE.md" not in files and read(os.path.join(dest, "CLAUDE.md")) == "# Setup guide\n",
              "share/CLAUDE.md becomes CLAUDE.md", repr(files))
        check(read(os.path.join(dest, "README.md")) ==
              "# Firmware\n\n**Setting up a board:** see CLAUDE.md.\n\nThe notes.\n",
              "the README pointer goes under the title", repr(read(os.path.join(dest, "README.md"))))
        lock = read(os.path.join(dest, "dependencies.lock"))
        check("/Users/someone" not in lock and "path: /Users/you/waveshare/vendor/Demo/components/core" in lock,
              "dependencies.lock gets the placeholder vendor path", lock)
        check({"components/app.cpp", "CLAUDE.md", "dependencies.lock"} <= staged, "the result is staged", repr(staged))
        check("  test/host/fixture.txt:1: 10.0.0.50" in r.stdout and "elsewhere (check each): 0" in r.stdout,
              "the scan counts the test address apart", r.stdout)
        print("ok   sync_brother_repo: leaves out the private files, removes what left, scrubs, stages, commits nothing")

        r = sync(src, dest)
        check(r.returncode == 3 and "has changes" in r.stderr, "a clone with uncommitted changes is refused", r.stderr)
        git(dest, "reset", "-q", "--hard")

        git(dest, "config", "user.email", "someone@hubspot.com")
        r = sync(src, dest, "--commit", "Sync")
        check(r.returncode == 5 and git(dest, "rev-parse", "HEAD").strip() == first,
              "--commit with a hubspot.com email commits nothing", r.stdout + r.stderr)
        git(dest, "reset", "-q", "--hard")

        git(dest, "config", "user.email", "brother@example.org")
        write(os.path.join(src, "tools", "encode.py"), "HOST = '10.0.0.9'\n")
        commit_all(src, "a leak")
        r = sync(src, dest, "--commit", "Sync")
        check(r.returncode == 5 and "tools/encode.py:1: 10.0.0.9" in r.stdout and
              git(dest, "rev-parse", "HEAD").strip() == first,
              "--commit with a LAN address outside the tests commits nothing", r.stdout + r.stderr)
        git(dest, "reset", "-q", "--hard")

        os.remove(os.path.join(src, "tools", "encode.py"))
        commit_all(src, "no leak")
        r = sync(src, dest, "--commit", "Sync the firmware")
        log = git(dest, "log", "-1", "--format=%ae%n%B")
        check(r.returncode == 0 and log.startswith("brother@example.org\nSync the firmware\n") and "Synced from" in log,
              "--commit commits with the clone's own email", r.stdout + r.stderr + log)
        check(git(dest, "status", "--porcelain") == "", "the clone is clean after --commit")
        r = sync(src, dest, "--commit", "Again")
        check(r.returncode == 0 and "nothing to commit" in r.stdout, "a second sync has nothing to commit", r.stdout)
        print("ok   sync_brother_repo: --commit refuses a hubspot.com email or a scan hit, else commits; never pushes")

    if failures:
        print("%d check(s) failed" % failures)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
