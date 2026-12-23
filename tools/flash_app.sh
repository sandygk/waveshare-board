#!/bin/bash
# Flashes only the app image (factory slot, 0x20000) of this repo, after checking the image was built
# from the commit checked out here, exactly one board port exists and nothing else holds it.
#   bash tools/flash_app.sh [--dry-run] [--any-build] [--build-dir DIR]
# --dry-run     runs every check and prints the esptool command, writes nothing.
# --any-build   skips the version check (for a deliberate debug build with uncommitted changes).
# --build-dir   the idf.py build folder (default: build).
# Exit 0 only when esptool exited 0 and printed "Hash of data verified". The log goes to
# $FLASH_LOG (default: <build dir>/flash_app.log).
set -u
dir=$(cd "$(dirname "$0")/.." && pwd)
here="$dir/tools"
dry=""; any=""; build="$dir/build"
while [ $# -gt 0 ]; do
  case "$1" in
    --dry-run) dry=1 ;;
    --any-build) any=1 ;;
    --build-dir) shift; build=$(cd "${1:?--build-dir needs a folder}" && pwd) || exit 2 ;;
    *) echo "unknown option $1"; exit 2 ;;
  esac
  shift
done
bin="$build/waveshare_phone.bin"
log=${FLASH_LOG:-$build/flash_app.log}
if [ ! -f "$bin" ]; then echo "BLOCKED: no $bin. Run idf.py build first."; exit 2; fi

image=$(python3 -I "$here/image_version.py" "$bin") || { echo "BLOCKED: $bin is not an app image"; exit 2; }
image_ver=${image%% *}
head_ver=$(git -C "$dir" describe --always --dirty 2>/dev/null || echo unknown)
echo "Image: $image. Checkout: $head_ver."
if [ -z "$any" ] && [ "$image_ver" != "$head_ver" ]; then
  echo "BLOCKED: the image ($image_ver) was not built from the checkout ($head_ver). Rebuild, or pass --any-build for a deliberate debug build."
  exit 2
fi

shopt -s nullglob
ports=(/dev/cu.usbmodem*)
if [ ${#ports[@]} -eq 0 ]; then echo "BLOCKED: no /dev/cu.usbmodem* port. Is the board plugged in?"; exit 3; fi
if [ ${#ports[@]} -gt 1 ]; then echo "BLOCKED: several ports: ${ports[*]}"; exit 3; fi
port=${ports[0]}

# Who holds the port: lsof is the real answer. Also look for port tools between two opens, but skip
# shells whose command line only mentions them.
holders=$(lsof "$port" 2>/dev/null | tail -n +2)
others=""
for pid in $(pgrep -f 'esptool|sd_upload\.py|capture_log\.py|capture_raw\.py|idf\.py .*(flash|monitor)'); do
  comm=$(ps -o comm= -p "$pid" 2>/dev/null) || continue
  case "$(basename "$comm")" in
    zsh|bash|sh|-zsh|-bash|pgrep) continue ;;
  esac
  others="$others$(ps -o pid=,command= -p "$pid" | cut -c1-200)"$'\n'
done
if [ -n "$holders" ] || [ -n "$others" ]; then
  echo "BLOCKED: the USB port is in use. Quit the program below (an idf.py monitor, a log capture, an upload) and try again."
  [ -n "$holders" ] && echo "$holders"
  [ -n "$others" ] && printf '%s' "$others"
  exit 4
fi

cmd=(python -m esptool --chip esp32s3 -p "$port" -b 460800 --before default_reset --after hard_reset
     write_flash --flash_mode dio --flash_size 16MB --flash_freq 80m 0x20000 "$bin")
echo "Port $port"
if [ -n "$dry" ]; then echo "DRY RUN: ${cmd[*]}"; exit 0; fi

idf=${IDF_PATH:-$HOME/esp/esp-idf}
. "$idf/export.sh" >/dev/null 2>&1 || { echo "BLOCKED: ESP-IDF export failed ($idf/export.sh)"; exit 5; }
"${cmd[@]}" >"$log" 2>&1
rc=$?
tail -6 "$log"
if [ $rc -eq 0 ] && grep -q "Hash of data verified" "$log"; then
  echo "FLASHED $image_ver to $port (log $log)"
  exit 0
fi
echo "FAILED: esptool exit $rc, see $log"
exit 1
