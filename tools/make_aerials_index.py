"""Builds aerials.tsv, the title index the Aerials app reads from /sdcard/videos.

    python3 tools/make_aerials_index.py [MANIFEST] [OUT]

MANIFEST defaults to ../media/videos/aerials/manifest.json and OUT to aerials.tsv in the current folder.
Each line is "file name<TAB>title<TAB>place". The file name comes from the manifest's "file" field, or
<source>-<slug>.mjpeg when it has none (the slug is the title in lower case with dashes). Tabs and line
breaks inside a title or place become spaces. Copy the result to the card's videos folder, for example
python3 tools/sd_upload.py put aerials.tsv
"""
import json
import os
import re
import sys


def clean(text):
    return re.sub(r"[\t\r\n]+", " ", text or "").strip()


def slug(text):
    return re.sub(r"[^a-z0-9]+", "-", text.lower()).strip("-")


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    manifest = sys.argv[1] if len(sys.argv) > 1 else os.path.join(here, "..", "..", "media", "videos", "aerials",
                                                                 "manifest.json")
    out_path = sys.argv[2] if len(sys.argv) > 2 else "aerials.tsv"
    with open(manifest, encoding="utf-8") as f:
        data = json.load(f)
    files = data["files"] if isinstance(data, dict) else data
    lines = ["# Aerials titles: file name, tab, title, tab, place. Made by tools/make_aerials_index.py"]
    seen = set()
    for item in files:
        title = clean(item.get("title"))
        if not title:
            continue
        name = item.get("file") or "%s-%s.mjpeg" % (item.get("source", "video"), slug(title))
        if name in seen:
            continue
        seen.add(name)
        lines.append("%s\t%s\t%s" % (name, title, clean(item.get("location"))))
    with open(out_path, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines) + "\n")
    print("%s: %d videos" % (out_path, len(lines) - 1))


if __name__ == "__main__":
    main()
