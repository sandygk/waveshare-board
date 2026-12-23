#!/bin/bash
# Double click this file in Finder: it asks for the folder with your photos, then starts the
# Photo picker in your browser. Keep the Terminal window open while you use it; close it (or press
# Ctrl C) to stop. The same as: python3 tools/photo_picker/run.py <folder>
cd "$(dirname "$0")" || exit 1
if [ -n "$1" ]; then
  FOLDER=$1
  shift
else
  FOLDER=$(/usr/bin/osascript -e 'POSIX path of (choose folder with prompt "Pick the folder with your photos")' 2>/dev/null)
fi
if [ -z "$FOLDER" ]; then
  echo "No folder picked. You can close this window."
  exit 0
fi
# The first Python 3 that has Pillow; else the first Python 3 found (run.py then says how to install Pillow).
PY=""
FIRST=""
for c in python3 /opt/homebrew/bin/python3 /usr/local/bin/python3 /usr/bin/python3; do
  p=$(command -v "$c" 2>/dev/null) || continue
  [ -z "$FIRST" ] && FIRST=$p
  if "$p" -c "import PIL" 2>/dev/null; then
    PY=$p
    break
  fi
done
PY=${PY:-$FIRST}
if [ -z "$PY" ]; then
  echo "Python 3 was not found. Install it from https://www.python.org/downloads/macos/ and try again."
  read -r -p "Press Return to close."
  exit 1
fi
"$PY" run.py "$FOLDER" "$@"
STATUS=$?
if [ $STATUS -ne 0 ]; then
  read -r -p "Press Return to close."
fi
exit $STATUS
