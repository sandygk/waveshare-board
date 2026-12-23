# Photo picker

Pick photos for the board's Album Clock app and send them to the board. Point it at a folder of
photos, keep or skip each one, drag to choose what shows in the board's 480x480 square, put two
portrait photos side by side, then press **Upload to board**.

## Start it

Double click `tools/photo_picker/Photo Picker.command` in Finder, pick your photos folder, and the
picker opens in your browser. Or from Terminal, at the top of this repo:

```sh
python3 tools/photo_picker/run.py ~/Pictures/Board
```

Keep the Terminal window open while you use it; press Ctrl C (or close the window) to stop.

It needs Python 3 and Pillow. If Pillow is missing, the picker prints the exact install line, for
example `python3 -m pip install --user Pillow`. Nothing else to install: the board upload uses
`tools/sd_upload.py`, which needs no extra package.

## Your photos are safe

- The folder you pick is only read. Nothing in it is changed, moved or deleted.
- The picker keeps its own files in a hidden `.photo-picker` folder inside it: `picks.json` (what
  you kept, skipped, cropped and paired), thumbnails, JPEG copies of iPhone HEIC photos and the
  board export in `board/`. Delete that folder to start over.
- It reads `.jpg`, `.jpeg`, `.png`, `.heic` and `.heif` at the top of the folder (not subfolders).
  HEIC photos are converted with macOS's own `sips`, once.
- The page only works on this computer (it listens on 127.0.0.1).

## Using it

- Drag a photo to move its crop; click it for the editor with zoom. The **Board corners** switch
  shows the board's rounded corners.
- The circle at the top right of a photo keeps or skips it.
- Tick two photos (the circle at the top left) and press **Make pair** to show them side by side.
- **Export** writes the board photos (480x480 baseline JPEGs) to `.photo-picker/board/`.
- **Upload to board** exports, finds the board on USB, and sends only the photos that are new or
  changed. Plug the board in with a USB cable that carries data and leave it on the launcher.
  It refuses to start when no board or more than one USB serial device is plugged in, or when
  another program (such as `idf.py monitor`) is using the port.
- After an upload it lists the photos on the board that are not in your export. They stay on the
  board unless you press **Remove these from the board** and confirm.

## Google Photos albums

Download the album as a zip and add it with:

```sh
python3 tools/photo_picker/run.py ~/Pictures/Board --import-zip ~/Downloads/Photos-001.zip
```

The photos go into `.photo-picker/imported/` (your folder is still not touched). Photos already
there, by name or content, are skipped.

## Sandy's older layout

A folder with `originals/` and `picks.json` or `board/` next to it (such as
`~/src/apps/waveshare/photos`) is used as it is: photos from `originals/`, picks in its
`picks.json`, the export in its `board/`, imports into `originals/`, so the older scripts and this
tool share one state.

## Tests

`make -C test/host test` runs `tools/photo_picker/tests/test_photo_picker.py`, or run it alone with
`python3 -E -P tools/photo_picker/tests/test_photo_picker.py` (`-E -P` instead of `-I`, since
Pillow may be in the user site packages). The tests never open a real USB port: the upload runs
against a fake card and against the firmware's upload code in `test/host/build/upload_sim`.
