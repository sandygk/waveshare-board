# Setting up and running this Waveshare board

This file is for a Claude Code session on the Mac of the person who owns the board. It walks through the whole setup: tools, the board's own settings, building, flashing and the SD card. Do the sections in order the first time. Nothing here needs access to anyone else's computer.

## 1. What this is

- **The board:** a Waveshare ESP32-S3-Touch-AMOLED-2.16. A round cornered 480x480 AMOLED touch screen, three keys on the side, a microSD card slot, a battery connector and one USB-C port. 8 MB PSRAM, 16 MB flash.
- **The firmware:** this repo. It is built with Espressif's ESP-IDF and runs Espressif's Brookesia phone launcher with our own apps on it, in three folders:
  - Clocks: Album Clock (photos from the card with a clock), Aerials Clock (aerial videos from the card with a clock), Aerials Timer.
  - Games: Poker, Orbit Duet, 4 in a Row.
  - Tools: Cameras (live view of a Lorex NVR's cameras), Flashlight, Settings (Wi-Fi, brightness, volume).
- **The keys:** the first key (GPIO0, also called BOOT), the middle key (GPIO16, the power key) and the last key (GPIO18). Apps use short presses.
- **Design notes:** `README.md` describes every app, the USB upload protocol and the memory budget. Read the section of an app before changing it.
- **Updates:** Sandy keeps `main` current. Make your own changes on your own branch (`git switch -c <your-name>/<change>`) and never push to `main`.

## 2. Rules that always apply

- **Secrets:** never print, `cat`, read aloud, paste into chat or commit a `*.local` file (`wifi.local`, `nvr.local`, `board.local`). The build reads them itself. Never put a password on a command line you run; the person types it into the Terminal prompts in section 5.
- **One program on the USB port at a time.** Flashing, `idf.py monitor`, `tools/capture_log.py` and `tools/sd_upload.py` all use the same port. Two at once fail with "Resource busy" or garble each other. Before you use the port, check that nothing holds it (no output means free):

  ```sh
  lsof /dev/cu.usbmodem* ; pgrep -fl 'esptool|sd_upload|capture_log|idf.py'
  ```

- **Never a long press on the middle key.** It powers the board off. Never ask the person to do it.
- **The SD card:** ask the person before erasing or formatting the card, removing any file on it, or replacing a file that is already there. Adding a new file needs no ask.
- **Git:** turn on the repo's push check once per clone (section 3). Never commit `profiles/`, `photos/`, `build/`, `managed_components/`, videos or anything from `../vendor`.

## 3. Get the repo

Keep the repo and Waveshare's demo side by side in one folder; the build looks for `../vendor` next to the repo.

```sh
mkdir -p ~/waveshare
cd ~/waveshare
git clone https://github.com/sandygk/waveshare-board.git
cd ~/waveshare/waveshare-board
git config core.hooksPath githooks
```

The repo is private: the person needs access from Sandy, and `gh auth login` (or an SSH key on GitHub) for the clone. The last line turns on `githooks/pre-push`, which refuses a push that adds a `*.local` file, `profiles/`, `photos/`, build output, a video or a file over 50 MB.

## 4. Install the tools (macOS, once)

This repo builds with **ESP-IDF v5.5.6** (the version `dependencies.lock` was made with). Use exactly that version.

1. Apple's command line tools (git, clang). Skip when `xcode-select -p` prints a folder.

   ```sh
   xcode-select --install
   ```

2. Homebrew packages (install Homebrew from https://brew.sh first if `brew` is missing):

   ```sh
   brew install cmake ninja dfu-util ccache python pillow
   ```

3. ESP-IDF v5.5.6 into `~/esp/esp-idf`, with the tools for the ESP32-S3 (a few GB, several minutes):

   ```sh
   mkdir -p ~/esp
   git clone -b v5.5.6 --recursive https://github.com/espressif/esp-idf.git ~/esp/esp-idf
   ~/esp/esp-idf/install.sh esp32s3
   ```

4. Check it. This must print `ESP-IDF v5.5.6`:

   ```sh
   . ~/esp/esp-idf/export.sh >/dev/null && idf.py --version
   ```

5. Check Python and Pillow (Pillow is only for the icon and font tools; the build does not need it):

   ```sh
   python3 -I -c 'import PIL; print("Pillow", PIL.__version__)'
   ```

   If that fails because `python3` is Apple's and not Homebrew's, run `/opt/homebrew/bin/python3 -m pip install Pillow --break-system-packages` or put `/opt/homebrew/bin` first on the PATH.

Each Bash call in Claude Code starts a new shell, so every `idf.py` command below starts with `. ~/esp/esp-idf/export.sh >/dev/null &&`.

## 5. Waveshare's demo (once)

The launcher's core (`brookesia_core`) comes from Waveshare's own example repo, pinned to commit `e8e5d13`. It is not ours: never commit or push it.

```sh
cd ~/waveshare
git clone https://github.com/waveshareteam/ESP32-S3-Touch-AMOLED-2.16.git vendor/ESP32-S3-Touch-AMOLED-2.16
git -C vendor/ESP32-S3-Touch-AMOLED-2.16 checkout e8e5d13
ls vendor/ESP32-S3-Touch-AMOLED-2.16/examples/esp-idf/03_esp-brookesia/components/brookesia_core/CMakeLists.txt
```

The last line must list the file. The build reads `../vendor/ESP32-S3-Touch-AMOLED-2.16/examples/esp-idf/03_esp-brookesia` from the repo.

## 6. The board's profile (once)

A profile is the folder `profiles/board/` in the repo (git ignores it). It holds this board's own settings:

| File | What it holds | Secret |
| --- | --- | --- |
| `wifi.local` | The Wi-Fi network the board joins (`SSID`, `PASSWORD`) | yes |
| `nvr.local` | The Lorex NVR login for the Cameras app (`HOST`, `USERNAME`, `PASSWORD`, ports) | yes |
| `board.local` | The time zone (`TZ`), a board name for the log (`BOARD_NAME`) and the Cameras app's channel order (`CAMERA_ORDER`, `CAMERA_HIDE`) | no |

`profiles.example/` shows every key with placeholder values.

1. **Make the folder and the board settings:**

   ```sh
   cd ~/waveshare/waveshare-board
   mkdir -p profiles/board
   cp profiles.example/board.local.example profiles/board/board.local
   ```

   Ask the person for the board's name and their time zone, then edit `profiles/board/board.local` (this file is not secret, you may read and edit it). The default time zone is Eastern. Other US zones:

   | Zone | TZ= |
   | --- | --- |
   | Eastern (default) | `EST5EDT,M3.2.0,M11.1.0` |
   | Central | `CST6CDT,M3.2.0,M11.1.0` |
   | Mountain | `MST7MDT,M3.2.0,M11.1.0` |
   | Arizona | `MST7` |
   | Pacific | `PST8PDT,M3.2.0,M11.1.0` |

   The camera lines (`CAMERA_ORDER`, `CAMERA_HIDE`) start as all 8 NVR channels in number order with none hidden. Change them later if the person wants another order or a camera left out (section 14).

2. **Wi-Fi:** ask the person to open a second Terminal window (the prompts need a real terminal, which your Bash tool is not) and run the line below. It asks for the network name and the password with no echo, twice, and writes `profiles/board/wifi.local` (mode 600). Don't ask for the password in chat.

   ```sh
   cd ~/waveshare/waveshare-board && python3 -I tools/make_wifi_local.py --to profiles/board
   ```

   The board is 2.4 GHz only: use the 2.4 GHz network name if the router shows two.

3. **The Lorex NVR login** (for the Cameras app; skip if there is no Lorex NVR). Ask the person for the NVR's IP address on the home network (the Lorex app or the router's device list shows it), then have them run in Terminal:

   ```sh
   cd ~/waveshare/waveshare-board && python3 -I tools/make_nvr_local.py --ask --to profiles/board
   ```

   It asks for the host (shown), the username and the password (not shown, the password twice) and writes `profiles/board/nvr.local` (mode 600).

4. **Check what was written** without reading the secrets. Both tools print only lengths. This shows the files exist and their keys, never the values:

   ```sh
   ls -l profiles/board && cut -d= -f1 profiles/board/wifi.local profiles/board/nvr.local
   ```

## 7. Plug in the board and find its port

1. Use a USB-C cable that carries data (some cables only charge). Plug the board into the Mac.
2. Find the port. It is a name like `/dev/cu.usbmodem14301`:

   ```sh
   ls /dev/cu.usbmodem*
   ```

3. The name changes when the board is replugged or resets. Run the line again every time; never reuse an old name.
4. No port: try another cable, then another USB port on the Mac (not a hub). If it still shows nothing, have the person hold the first key (BOOT) while plugging the cable in, then let go. That starts the chip's own download mode, which always shows a port.

## 8. Build

**Once, before the first build:** `dependencies.lock` pins every component's version, and it holds the full path of `brookesia_core` in the vendor folder, which is different on every Mac (a path that does not exist stops the build with `The "path" field ... does not point to a directory`). Write this Mac's path into it, then tell git to leave that local change alone:

```sh
cd ~/waveshare/waveshare-board && sed -i '' "s#path: .*/brookesia_core\$#path: $(cd .. && pwd -P)/vendor/ESP32-S3-Touch-AMOLED-2.16/examples/esp-idf/03_esp-brookesia/components/brookesia_core#" dependencies.lock && git update-index --skip-worktree dependencies.lock && grep -n 'path:' dependencies.lock && git status --short
```

It prints the new path (it must end in `vendor/ESP32-S3-Touch-AMOLED-2.16/examples/esp-idf/03_esp-brookesia/components/brookesia_core`) and then nothing from `git status`. A clean `git status` keeps `-dirty` out of the image's version, so the flash check in section 10 passes.

**The build.** The first one downloads components (needs internet) and takes several minutes: run it with a 10 minute timeout or in the background.

```sh
cd ~/waveshare/waveshare-board && . ~/esp/esp-idf/export.sh >/dev/null && idf.py -DBOARD_PROFILE="$PWD/profiles/board" build
```

- The `-DBOARD_PROFILE` setting is saved in `build/`, so later builds are just `idf.py build`. To switch profiles, pass it again.
- The image is `build/waveshare_phone.bin` (about 4.5 MB).
- The configure lines say what it found: `Board profile: .../profiles/board`, `Wi-Fi station: configured ... (password length N)` and `NVR login: configured ...`. "not configured" means the file is missing or a value is empty.
- Expected warnings, all fine:
  - The image overflows the `ota_0` slot (nothing uses OTA).
  - `Orbit Duet: ... STAND IN fonts` (or a stop saying fonts are missing): the fonts in `components/brookesia_app_orbit/fonts/` are gone. Restore them, or build with `-DORBIT_ALLOW_STAND_IN_FONTS=ON` on purpose. `jump.oda or death.oda missing`: the game has no sound effects.
  - The status line `Poker: launcher icon with the plain table`: the felt picture is not in this repo.
  - `invalidate(...) defined but not used` in `esp_brookesia_app_orbit.cpp`, and CMake's notes about `cmake_minimum_required` and `ExternalProject`.
- Any other error is real; read it from the top.
- After the build `git status --short` must still print nothing.

## 9. Host tests

They build the apps' logic for the Mac and run it (a minute or two the first time). Run them after the first build (they use the components it downloaded) and before every flash:

```sh
cd ~/waveshare/waveshare-board && make -C test/host test
```

Every line is `ok ...` or `skip ...`; a `FAIL` line or a non zero exit is a real failure. The two `skip real ...` lines are expected: the Big Buck Bunny test clips are not in this repo.

## 10. Flash

**The first flash on a new board** writes everything (bootloader, partition table and app), because the board comes with Waveshare's own demo and partition table. It keeps nothing of the demo. Check the port is free first (section 2):

```sh
cd ~/waveshare/waveshare-board && . ~/esp/esp-idf/export.sh >/dev/null && idf.py -p "$(ls /dev/cu.usbmodem* | head -1)" flash
```

**Every later flash** writes only the app, which is faster and keeps the saved settings and the card:

```sh
cd ~/waveshare/waveshare-board && bash tools/flash_app.sh --dry-run
cd ~/waveshare/waveshare-board && bash tools/flash_app.sh
```

- The script checks the image was built from the commit checked out (`tools/image_version.py` reads the version inside the image), that there is exactly one port, and that nothing holds it. Then it flashes.
- `FLASHED <version> to <port>` is success. The board reboots into the launcher.
- `BLOCKED: ...` means nothing was written. It says why: no build, an image from another commit (rebuild), no port, several ports, or the port in use.
- `FAILED` means esptool ran and failed: read the log it names. Have the person replug the board and try once more.
- `--any-build` skips the version check, only for a deliberate test build with uncommitted changes.

## 11. Check the board

**The boot log.** Start the capture, then have the person press the board's reset (or flash; a flash holds the port, so start the capture right after it returns):

```sh
cd ~/waveshare/waveshare-board && python3 -I tools/capture_log.py --seconds 30 --out /tmp/board.log
```

It never resets the board and drops every line with "assword" or "ssid" in it. Lines to look for: `Board: <BOARD_NAME>`, `WiFi: Connected, IP address ...`, `Clock set by SNTP`, and any `panic`, `abort()` or `Not enough`. Add `--grep 'WiFi|Cams|panic|abort'` to keep only some lines.

**A screenshot** of what the screen shows (as a PNG you can then read):

```sh
cd ~/waveshare/waveshare-board && python3 -I tools/sd_upload.py screenshot /tmp/screen.png
```

While a video plays the video goes straight to the panel, so the screenshot is black with only the home bar. Touch and keys cannot be driven from the Mac: ask the person for one thing at a time ("open Aerials, then tell me").

## 12. Photos (Album Clock)

The Photo picker picks photos and puts them on the board. Details: [tools/photo_picker/README.md](../tools/photo_picker/README.md).

What it does:

- Point it at a folder of photos.
- Keep or skip each photo.
- Drag a photo to move what shows in the 480x480 screen, and zoom in the editor.
- Pair two portrait photos side by side.
- Export the board JPEGs.
- Press **Upload to board** to send them to the card.

Album Clock shows the photos from the card's pictures folder (`/sdcard/pictures`).

How to start it, from the repo root:

```sh
python3 tools/photo_picker/run.py <folder>
```

Or double click `tools/photo_picker/Photo Picker.command` in Finder and pick the folder. It opens in the browser; Ctrl C in the Terminal window stops it. Add `--import-zip <zip>` to first add the photos of a Google Photos zip.

Things to know:

- The folder's originals are never changed. The picker keeps its state (picks, thumbnails, the board export) in `<folder>/.photo-picker/`. Delete that folder to start over.
- iPhone HEIC photos are converted with `sips` (the macOS tool), once.
- Upload needs the board plugged in over USB and nothing else using the port (such as `idf.py monitor`). It sends only new or changed photos.
- Removing photos from the card asks first: after an upload it lists photos on the board that are not in the export, and removes them only when the person presses **Remove these from the board** and confirms.

Without the picker, what Album Clock needs: baseline JPEGs of exactly 480x480 in `/sdcard/pictures`, named `YYYYMMDD_anything.jpg` so the date shows as the title. Upload one with:

```sh
cd ~/waveshare/waveshare-board && python3 -I tools/sd_upload.py put 20230803_beach.jpg --dest pictures
python3 -I tools/sd_upload.py ls pictures
```

Keep the person's photos in `photos/` or outside the repo; git ignores `photos/` and they never go in git.

## 13. Aerials videos

The videos are not in this repo and never go in git; they come from Sandy, for personal use only. Never publish or upload them anywhere but the board's card.

- **Where they go:** every `.mjpeg` in `/sdcard/videos` plays in Aerials Clock (shuffled) and lists in the Video app.
- **Titles:** `/sdcard/videos/aerials.tsv`, one line per video, `file name<TAB>title<TAB>place`. Lines starting with `#` are ignored. A video with no line gets a title from its file name (`apple-great-wall-china.mjpeg` shows "Great Wall China").
- **The format the board plays:** raw MJPEG (baseline JPEG frames back to back), 480x480, 20 fps, `yuvj420p`, every frame under 128 KB.
- **Upload over USB** (slow for many large files; one file at a time):

  ```sh
  cd ~/waveshare/waveshare-board && python3 -I tools/sd_upload.py ls
  python3 -I tools/sd_upload.py put apple-mountains-china.mjpeg
  python3 -I tools/sd_upload.py put aerials.tsv
  ```

  Run `ls` first: a `put` with a name that is already on the card replaces it, so ask the person before that.
- **Many videos:** faster with the card in a card reader on the Mac (it must be FAT32). Ask the person to move the card; check the drive is the board's card (it holds `videos`) before copying into `videos/`.
- **Remove one** (ask first): `python3 -I tools/sd_upload.py rm videos FILE.mjpeg`. It refuses the video that is playing; let Aerials move on and try again.

## 14. Troubleshooting

- **"Resource busy" or `BLOCKED: the USB port is in use`:** another program holds the port. Run the check in section 2. A process you started: stop it by its PID (`kill <PID>`). The person's own `idf.py monitor`: ask them to quit it (`Ctrl+]`).
- **No `/dev/cu.usbmodem*`:** section 7, step 4.
- **Several ports:** something else is plugged in over USB serial. Unplug it, or pass the port by hand (`--port` for the Python tools).
- **No Wi-Fi** (no `WiFi: Connected` in the log, no clock in the status bar): check the build said `Wi-Fi station: configured`; the network must be 2.4 GHz; the name is case sensitive. Run `tools/make_wifi_local.py` again, rebuild, flash. The Settings app can also join another network on the board.
- **A black Cameras screen or an error on it:** a wrong NVR host or login. Capture the log with `--grep 'Cams|NVR|401'`. `The NVR refused the login (401: unauthorized ...)` means a wrong username or password; no answer at all means a wrong host or the NVR is off the network. Run `tools/make_nvr_local.py --ask --to profiles/board` again, rebuild, flash. Too many wrong logins can lock the NVR account for a while.
- **The camera order or names look odd:** the order comes from `profiles/board/board.local`. `CAMERA_ORDER=` lists the NVR channels (1 to 8) in the order the First and Last keys step through them; channels it leaves out follow in number order. `CAMERA_HIDE=` lists channels never shown (empty: none). Edit the two lines, rebuild and flash; the build prints `Board: cameras in the order ...`. The names come from the NVR once it signs in; the built in names (`components/brookesia_app_cameras/cam_view.hpp`) show only until then.
- **Out of memory** (`Not enough`, `abort()`, a reboot when an app opens): capture the log while the person opens the app, and read the "PSRAM budget" section of `README.md`. Don't make large allocations each time something opens.
- **The flash says the image is from another commit:** rebuild (`idf.py build`). If it still lags, run `idf.py reconfigure` and build again.
- **`git pull` refuses because of `dependencies.lock`:** undo section 8's skip, pull, then run section 8's "once, before the first build" line again:

  ```sh
  cd ~/waveshare/waveshare-board && git update-index --no-skip-worktree dependencies.lock && git checkout dependencies.lock && git pull
  ```

- **The build can't find `brookesia_core`:** section 5 was skipped, or the repo is not next to `vendor/`.
