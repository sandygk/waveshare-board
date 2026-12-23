# Board profiles

A profile is one folder outside git with one board's own files:

| File | What it holds |
| --- | --- |
| `wifi.local` | The Wi-Fi network the board joins (`SSID`, `PASSWORD`). |
| `nvr.local` | The Lorex NVR login for the Cameras app (`HOST`, `USERNAME`, `PASSWORD`, ports). |
| `board.local` | The time zone (`TZ`), an optional board name (`BOARD_NAME`) and the Cameras app's channel order (`CAMERA_ORDER`, `CAMERA_HIDE`). |
| `photos/` | The Photos app's pictures, copied to the card's `/sdcard/pictures`. |

The `.example` files here show every key with placeholder values. None of the real files go in git (`.gitignore` has `profiles/`, `*.local` and `photos/`).

## Make one

```sh
mkdir -p ../profiles/<name>
cp profiles.example/wifi.local.example ../profiles/<name>/wifi.local    # then edit
cp profiles.example/board.local.example ../profiles/<name>/board.local  # then edit
python3 -I tools/make_nvr_local.py --ask --to ../profiles/<name>        # asks, no echo
```

## Build with it

```sh
idf.py -B build-<name> -DBOARD_PROFILE=$PWD/../profiles/<name> build
```

Give `BOARD_PROFILE` as an absolute path. A separate build folder per profile (`-B`) keeps each board's build apart. A file missing from the profile counts as empty (no Wi-Fi, no NVR login, New York time); the build never falls back to the files next to the repo.

## Without a profile

The build reads `../wifi.local`, `../nvr.local` and `../board.local` next to the repo, as before profiles. An explicit `-DWIFI_LOCAL_FILE`, `-DNVR_LOCAL_FILE` or `-DBOARD_LOCAL_FILE` wins over both.
