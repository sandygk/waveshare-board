#!/bin/bash
# Makes the brother's repo (sandygk/waveshare-board) from this firmware repo, so the two never drift: the files of
# this repo's HEAD (git archive, so only committed files) replace the tracked files of a clone of that repo.
#   bash tools/sync_brother_repo.sh <brother clone dir> [--commit "<message>"] [--push]
# What it leaves out: media/, backups/, profiles/, photos/, every *.local file and the felt picture.
# What it changes: dependencies.lock gets a placeholder vendor path instead of this Mac's home folder;
# share/CLAUDE.md becomes CLAUDE.md, and share/README.md goes at the top of README.md, under the title.
# Then it stages the result, prints git status and a scan for LAN addresses, home folders and email addresses,
# and stops. --commit commits there (refused when the scan finds something outside the tests and examples, or
# when the clone's user.email is empty or a hubspot.com address). --push pushes that commit; nothing is ever
# pushed without it.
set -euo pipefail

usage() { echo "usage: sync_brother_repo.sh <brother clone dir> [--commit \"<message>\"] [--push]" >&2; exit 2; }
[ $# -ge 1 ] || usage
dest=$1
shift
message=""
push=""
while [ $# -gt 0 ]; do
  case "$1" in
    --commit) [ $# -ge 2 ] || usage; message=$2; shift 2 ;;
    --push) push=1; shift ;;
    *) usage ;;
  esac
done
if [ -n "$push" ] && [ -z "$message" ]; then
  echo "--push needs --commit" >&2
  exit 2
fi

src=$(cd "$(dirname "$0")/.." && pwd -P)
[ -d "$dest" ] || { echo "no folder $dest" >&2; exit 2; }
dest=$(cd "$dest" && pwd -P)
git -C "$dest" rev-parse --git-dir >/dev/null 2>&1 || { echo "$dest is not a git clone" >&2; exit 2; }
dest_top=$(git -C "$dest" rev-parse --show-toplevel)
[ "$dest_top" = "$dest" ] || { echo "$dest is inside a repo, not its top folder ($dest_top)" >&2; exit 2; }
src_common=$(git -C "$src" rev-parse --path-format=absolute --git-common-dir)
dest_common=$(git -C "$dest" rev-parse --path-format=absolute --git-common-dir)
[ "$src_common" != "$dest_common" ] || { echo "$dest is this firmware repo itself, not the brother's clone" >&2; exit 2; }
if [ -n "$(git -C "$dest" status --porcelain --untracked-files=all)" ]; then
  echo "$dest has changes or untracked files; commit or remove them first (git -C $dest status)" >&2
  exit 3
fi
if git -C "$dest" ls-files -v | grep -q '^S '; then
  echo "$dest has skip-worktree files (git ls-files -v | grep '^S'); a sync would not stage them. Undo that first." >&2
  exit 3
fi
if [ -n "$(git -C "$src" status --porcelain --untracked-files=no)" ]; then
  echo "note: the firmware has uncommitted changes; they are not synced (only HEAD is)"
fi
head=$(git -C "$src" rev-parse --short HEAD)

tmp=$(mktemp -d "${TMPDIR:-/tmp}/brother-sync.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
tree="$tmp/tree"
mkdir "$tree"
git -C "$src" archive HEAD | tar -x -C "$tree"

# Leaves out what is private or per board, applies the scrubs, and puts the brother's CLAUDE.md and README pointer
# in place.
[ -f "$tree/share/CLAUDE.md" ] && [ -f "$tree/share/README.md" ] || { echo "share/CLAUDE.md or share/README.md missing at $head" >&2; exit 4; }
python3 -I - "$tree" <<'PY'
import os
import re
import shutil
import sys

tree = sys.argv[1]
for folder in ("media", "backups", "profiles", "photos"):
    shutil.rmtree(os.path.join(tree, folder), ignore_errors=True)
felt = os.path.join(tree, "components", "brookesia_app_poker", "assets", "poker_icon_felt_112.c")
if os.path.exists(felt):
    os.remove(felt)
for root, dirs, files in os.walk(tree):
    for name in files:
        if name.endswith(".local"):
            os.remove(os.path.join(root, name))
lock = os.path.join(tree, "dependencies.lock")
if os.path.exists(lock):
    with open(lock, encoding="utf-8") as f:
        text = f.read()
    text = re.sub(r"(path: )\S*/vendor/", r"\1/Users/you/waveshare/vendor/", text)
    with open(lock, "w", encoding="utf-8") as f:
        f.write(text)
share = os.path.join(tree, "share")
with open(os.path.join(share, "README.md"), encoding="utf-8") as f:
    pointer = f.read().strip("\n")
readme = os.path.join(tree, "README.md")
with open(readme, encoding="utf-8") as f:
    lines = f.read().split("\n")
with open(readme, "w", encoding="utf-8") as f:
    f.write("\n".join(lines[:1] + ["", pointer] + lines[1:]))
os.replace(os.path.join(share, "CLAUDE.md"), os.path.join(tree, "CLAUDE.md"))
os.remove(os.path.join(share, "README.md"))
if not os.listdir(share):
    os.rmdir(share)
PY

# Tracked files of the clone that the new tree no longer has go; then the new tree goes in.
(cd "$dest" && git ls-files -z) | while IFS= read -r -d '' f; do
  if [ ! -e "$tree/$f" ] && [ ! -L "$tree/$f" ]; then
    git -C "$dest" rm -q --cached -- "$f"
    rm -f "$dest/$f"
  fi
done
(cd "$tree" && tar -cf - .) | (cd "$dest" && tar -xf -)
git -C "$dest" add -A

echo "== synced the firmware at $head into $dest (staged, not committed)"
git -C "$dest" status --short
git -C "$dest" diff --cached --stat | tail -1

echo "== scan of the staged files: LAN addresses, home folders, email addresses"
scan_out="$tmp/scan"
(cd "$dest" && git ls-files -z) | python3 -I -c '
import os, re, sys
top = sys.argv[1]
names = [n for n in sys.stdin.buffer.read().decode().split("\0") if n]
pat = re.compile(r"(?<![\d.])(?:10\.\d{1,3}\.\d{1,3}\.\d{1,3}|192\.168\.\d{1,3}\.\d{1,3}|172\.(?:1[6-9]|2\d|3[01])\.\d{1,3}\.\d{1,3})(?![\d.])"
                 r"|/Users/(?!you/)[A-Za-z0-9._-]+|/home/[A-Za-z0-9._-]+|C:\\Users\\[A-Za-z0-9._-]+"
                 r"|[A-Za-z0-9._%+-]+@[A-Za-z0-9-]+(?:\.[A-Za-z0-9-]+)*\.[A-Za-z]{2,}")
review, known = [], []
for name in names:
    try:
        with open(os.path.join(top, name), encoding="utf-8") as f:
            text = f.read()
    except (UnicodeDecodeError, OSError):
        continue
    for n, line in enumerate(text.split("\n"), 1):
        for m in pat.finditer(line):
            hit = "%s:%d: %s" % (name, n, m.group(0))
            placeholder = m.group(0) in ("192.168.1.100", "/Users/you", "/home/you")
            (known if placeholder or name.startswith(("test/host/", "profiles.example/")) else review).append(hit)
print("in tests, examples and placeholders (made up values): %d" % len(known))
for h in known:
    print("  " + h)
print("elsewhere (check each): %d" % len(review))
for h in review:
    print("  " + h)
sys.exit(1 if review else 0)
' "$dest" > "$scan_out" && scan_clean=1 || scan_clean=""
cat "$scan_out"

if [ -z "$message" ]; then
  echo "== stopped before commit. Commit with --commit \"<message>\", or undo with: git -C $dest reset -q --hard"
  exit 0
fi
if [ -z "$scan_clean" ]; then
  echo "== not committed: the scan found something outside the tests and examples" >&2
  exit 5
fi
email=$(git -C "$dest" config user.email || true)
case "$email" in
  "") echo "== not committed: no user.email in $dest" >&2; exit 5 ;;
  *@hubspot.com|*@*.hubspot.com) echo "== not committed: user.email is a hubspot.com address; set a personal one" >&2; exit 5 ;;
esac
if git -C "$dest" diff --cached --quiet; then
  echo "== nothing to commit: the clone already matches the firmware at $head"
else
  git -C "$dest" commit -q -m "$message" -m "Synced from the firmware at $head."
  echo "== committed $(git -C "$dest" rev-parse --short HEAD) as $email"
fi
if [ -n "$push" ]; then
  git -C "$dest" push origin HEAD
  echo "== pushed"
fi
