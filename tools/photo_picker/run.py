#!/usr/bin/env python3
"""Photo picker: pick and crop photos for the board's 480x480 screen, export the board JPEGs and
upload them to the board's SD card over USB.

  python3 tools/photo_picker/run.py FOLDER                 open the picker on a folder of photos
  python3 tools/photo_picker/run.py FOLDER --import-zip Z  first add the photos of a Google Photos zip

The folder is only read: picks, thumbnails and the export go to FOLDER/.photo-picker/.
Ctrl C stops it.
"""
import argparse
import os
import subprocess
import sys
import sysconfig
import threading

HERE = os.path.dirname(os.path.abspath(__file__))


def check_python():
    if sys.version_info < (3, 8):
        sys.exit(f"The Photo picker needs Python 3.8 or newer; this is {sys.version.split()[0]} ({sys.executable}).")
    try:
        import PIL  # noqa: F401
    except ImportError:
        managed = os.path.exists(os.path.join(sysconfig.get_paths()["stdlib"], "EXTERNALLY-MANAGED"))
        extra = " --break-system-packages" if managed else ""
        sys.exit("The Photo picker needs Pillow (the Python image library), which is not installed for\n"
                 f"{sys.executable}. Install it with:\n\n"
                 f"  \"{sys.executable}\" -m pip install --user{extra} Pillow\n\n"
                 "then run the picker again.")


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("folder", help="the folder with your photos (jpg, jpeg, png, heic)")
    ap.add_argument("--import-zip", nargs="+", metavar="ZIP", help="add the photos of Google Photos zips first")
    ap.add_argument("--port", type=int, default=0, help="web server port (default: a free one)")
    ap.add_argument("--no-browser", action="store_true", help="do not open the browser")
    args = ap.parse_args(argv)
    check_python()
    sys.path.insert(0, HERE)
    import photolib
    import server

    folder = os.path.abspath(os.path.expanduser(args.folder))
    if not os.path.isdir(folder):
        sys.exit(f"No such folder: {folder}")
    app = server.App(folder)
    paths = app.paths
    if args.import_zip:
        res = photolib.import_zip(paths, args.import_zip)
        print(f"Added {len(res['added'])} new photos to {paths.imported}")
        if res["same_name"] or res["same_content"]:
            print(f"Skipped {len(res['same_name']) + len(res['same_content'])} already there")
        if res["other"]:
            print(f"Skipped {len(res['other'])} other or unreadable files")

    sources = app.library.sources()
    heic = [n for n, src in sources.items() if app.library.needs_conversion(n, src)]
    if heic:
        print(f"Converting {len(heic)} iPhone photos (HEIC) to JPEG, once; this takes a moment...", flush=True)
    photos = app.meta.all()
    broken = [p for p in photos if p.get("error")]
    print(f"{len(photos) - len(broken)} photos in {folder}" + (f" ({len(broken)} could not be read)" if broken else ""))
    for p in broken[:10]:
        print(f"  could not read {p['name']}: {p['error']}")
    print(f"Picks and exports are kept in {paths.state}" if paths.layout == "folder"
          else f"Using the older layout: photos in {paths.sources[0]}, picks in {paths.picks}")

    srv = server.make_server(app, args.port)
    url = f"http://127.0.0.1:{srv.server_address[1]}/"
    threading.Thread(target=app.warm_thumbs, daemon=True).start()
    print(f"\nPhoto picker is running at {url}\nKeep this window open while you use it. Press Ctrl C to stop.\n", flush=True)
    if not args.no_browser:
        subprocess.run(["open", url], check=False)
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        print("\nStopping...")
        if app.jobs.busy():
            print("Waiting for the photo being sent to the board to finish...")
            app.jobs.stop.set()
            app.jobs.wait(60)
    finally:
        srv.server_close()
    print("Stopped.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
