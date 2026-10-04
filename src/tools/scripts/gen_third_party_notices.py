#!/usr/bin/env python
"""Compile the vendored libraries' licences into the client's end-user notices file.

Reads each library's licence from its own folder under external/ (per the rule in
external/readme.md that vendored files keep their upstream licence alongside them) and writes
one banner-delimited document to stage/client/licenses/THIRD-PARTY-NOTICES.txt, which the client
deploy copies next to client.exe.

Change tracking is by CONTENT, not a sidecar hash file: the document is composed in memory and
written only when it differs from what is already on disk. So the output's timestamp moves only
on a real change, robocopy skips it otherwise, and there is no cache to go stale or be lost.

A library whose licence file has GONE is dropped from the output with a warning rather than
failing - removing a dependency should not break the build, but it must not silently leave a
stale licence in a document that claims to describe what ships.

Run after adding, removing or updating any vendored library:
    python src/tools/scripts/gen_third_party_notices.py
The client deploy (deploy_assets.ps1 -Side client) runs it automatically.
"""
import hashlib
import io
import os
import sys

REPO = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", ".."))
OUTPUT = os.path.join(REPO, "stage", "client", "licenses", "THIRD-PARTY-NOTICES.txt")
BAR = "=" * 78

# What ships in the CLIENT binary, in the order it is presented. `source` is relative to external/.
# A library vendored but NOT linked by the client is deliberately absent: its terms
# attach to nothing we distribute. See external/readme.md for the full vendored inventory.
#
# The FONT licences live in external/fonts (the font binaries are inside general.hba; only their
# licences are vendored). `extract_from_header` pulls the licence out of a single-file library that carries it inline rather
# than as a separate file (stb's canonical text lives at the end of each header).
MANIFEST = [
    {
        "title": "Open Sans (Regular, Bold, Italic, BoldItalic, SemiBold, SemiBoldItalic, Light, LightItalic)",
        "url": "https://github.com/googlefonts/opensans",
        "licence": "SIL Open Font License 1.1",
        "source": "fonts/open-sans-OFL.txt",
        "note": "Shipped as data/general.hba -> fonts/open_sans*.ttf, unmodified.",
    },
    {
        "title": "Material Icons Outlined",
        "url": "https://github.com/google/material-design-icons",
        "licence": "Apache License 2.0",
        "source": "fonts/material-icons-Apache-2.0.txt",
        "note": (
            "Shipped as data/general.hba -> fonts/material_icons_outlined.ttf\n"
            "\n"
            "MODIFICATION NOTICE (Apache License 2.0, section 4(b)):\n"
            "The shipped font is DERIVED from the upstream MaterialIconsOutlined-Regular.otf. It was\n"
            "converted from CFF (PostScript) outlines to TrueType (quadratic) outlines so the client\n"
            "ships a single font format. No glyph design was altered beyond that curve conversion; no\n"
            "glyphs were added, removed or redrawn."
        ),
    },
    {
        "title": "Noto Color Emoji (COLRv1)",
        "url": "https://github.com/googlefonts/noto-emoji",
        "licence": "SIL Open Font License 1.1",
        "source": "fonts/noto-emoji-OFL.txt",
        "note": "Shipped as data/general.hba -> fonts/noto_emoji_colr.ttf, unmodified.",
    },
    {
        "title": "Black Chancery",
        "url": "No upstream home - a 1993 public-domain font by Doug Miles, outlines by Earl Allen & Doug Miles",
        "licence": "Public Domain",
        "source": "fonts/black-chancery-public-domain.txt",
        "note": "Shipped as data/general.hba -> fonts/black_chancery.ttf (spell book rows, the cast shout).",
    },
    {
        "title": "Niramit (Bold)",
        "url": "https://github.com/cadsondemak/Niramit",
        "licence": "SIL Open Font License 1.1",
        "source": "fonts/niramit-OFL.txt",
        "note": "Shipped as data/general.hba -> fonts/niramit_bold.ttf, unmodified (floating combat text).",
    },
    {
        "title": "Gulim",
        "url": "https://github.com/googlefonts/gulim",
        "licence": "SIL Open Font License 1.1",
        "source": "fonts/gulim-OFL.txt",
        "note": (
            "Shipped as data/general.hba -> fonts/gulim_latin.ttf (small overlay text).\n"
            "\n"
            "MODIFICATION NOTICE: the shipped font is a SUBSET of the upstream gulim.ttf. It keeps the\n"
            "Basic Latin and Latin-1 glyphs only and drops the hinting instructions. No glyph outline\n"
            "was altered."
        ),
    },
    {
        "title": "Tahoma (Wine's replacement font, Regular and Bold)",
        "url": "https://www.winehq.org",
        "licence": "GNU LGPL 2.1 or later",
        "source": "fonts/wine-tahoma-LGPL-2.1.txt",
        "note": (
            "Shipped as data/general.hba -> fonts/wine_tahoma.ttf and fonts/wine_tahoma_bold.ttf,\n"
            "unmodified. Each is a separate data file inside the archive and can be replaced without\n"
            "relinking the game. Source: the Wine source tree, fonts/tahoma.sfd and fonts/tahomabd.sfd\n"
            "(https://gitlab.winehq.org/wine/wine)."
        ),
    },
    {
        "title": "AvQest",
        "url": "https://www.fontspace.com/gemfonts/avqest",
        "licence": "Freeware",
        "source": "fonts/avqest-freeware.txt",
        "note": "Shipped as data/general.hba -> fonts/avqest.ttf (the title face, spell book circle numerals).",
    },
    {
        "title": "stb (stb_truetype.h, stb_image.h, stb_image_write.h, and stb_vorbis as bundled by miniaudio)",
        "url": "https://github.com/nothings/stb",
        "licence": "MIT or Public Domain",
        "source": "stb/LICENSE.txt",
        "extract_from_header": "stb/include/stb/stb_truetype.h",
        "note": (
            "Compiled into the client. Dual-licensed; this project elects the MIT option\n"
            "(Alternative A). Both alternatives are reproduced below exactly as they appear upstream."
        ),
    },
    {
        "title": "colr_truetype",
        "url": "https://codeberg.org/memononen/colr_truetype",
        "licence": "MIT License",
        "source": "colr_truetype/LICENSE.txt",
        "note": (
            "Compiled into the client. Colour-emoji (COLRv0/v1) glyph rasterization, as an extension\n"
            "to stb_truetype."
        ),
    },
    {
        "title": "SDL3 (Simple DirectMedia Layer)",
        "url": "https://libsdl.org",
        "licence": "zlib License",
        "source": "sdl3/license.txt",
        "note": "Shipped as SDL3.dll alongside the client. Window, input, audio and rendering.",
    },
    {
        "title": "Zstandard (zstd)",
        "url": "https://github.com/facebook/zstd",
        "licence": "BSD-3-Clause / GPLv2",
        "source": "hba/LICENSE-zstd.txt",
        "note": (
            "Compiled into the client via the .hba archive library. Asset compression.\n"
            "Dual-licensed; the BSD-3-Clause text below is what applies here."
        ),
    },
    {
        "title": "JSON for Modern C++ (nlohmann/json)",
        "url": "https://github.com/nlohmann/json",
        "licence": "MIT License",
        "source": "nlohmann_json/LICENSE.MIT.txt",
        "note": "Compiled into the client. Settings and game-data parsing.",
    },
    {
        "title": "miniaudio",
        "url": "https://github.com/mackron/miniaudio",
        "licence": "Public Domain or MIT-0",
        "source": "miniaudio/LICENSE.txt",
        "note": (
            "Compiled into the client. Sound and music playback. Dual-licensed; either option waives\n"
            "the attribution requirement, so this notice is included for completeness, not obligation."
        ),
    },
]

FOOTER = (
    BAR + "\nSCOPE - developer note\n" + BAR + "\n\n"
    "This file covers the CLIENT binary. The server and tools are separate programs with their own\n"
    "dependency sets and would need their own notices if distributed. (The MySQL client library\n"
    "with its OpenSSL 3 DLLs is used by the server only.)\n"
    "\n"
    "Nothing else is vendored under external/ that the client does not link. Re-check if that\n"
    "ever changes.\n"
    "\n"
    "Generated by src/tools/scripts/gen_third_party_notices.py - do not edit by hand.\n"
)


def read_text(path):
    """The file's contents, or None when it is not there (a removed dependency)."""
    if not os.path.isfile(path):
        return None
    with io.open(path, encoding="utf-8", errors="replace") as handle:
        return handle.read().strip()


def licence_text(entry):
    """The licence body for one manifest entry, or None when its source has gone."""
    text = read_text(os.path.join(REPO, "external", entry["source"]))
    if text is not None:
        return text
    # the copy is missing, but a single-file library may still carry the canonical text inline
    header = entry.get("extract_from_header")
    if header:
        raw = read_text(os.path.join(REPO, "external", header))
        if raw:
            marker = raw.rfind("This software is available under 2 licenses")
            if marker != -1:
                inline = raw[marker:].rstrip()
                return inline[:-2].rstrip() if inline.endswith("*/") else inline
    return None


def compose(entries):
    contents = "\n".join(
        "  {0}. {1}".format(index, entry["title"].split(" (")[0]).ljust(36, ".")
        + " " + entry["licence"]
        for index, entry in enumerate(entries, 1))
    header = (
        "THIRD-PARTY NOTICES\n\n"
        "This game includes third-party software and fonts. Their licences are reproduced in\n"
        "full below, each preceded by a banner naming the component it covers.\n\n"
        "CONTENTS\n" + contents + "\n\n"
        "Windows system libraries (bcrypt, ws2_32) are not listed - they are part of the\n"
        "operating system, not redistributed with this game.\n\n\n")
    body = "".join(
        "{0}\n{1}\n{2}\n\n{3}\n{0}\n\n{4}\n\n\n".format(
            BAR, entry["title"], entry["url"], entry["note"], entry["text"])
        for entry in entries)
    return header + body + FOOTER


def main():
    resolved, dropped = [], []
    for entry in MANIFEST:
        text = licence_text(entry)
        if text is None:
            dropped.append(entry["title"].split(" (")[0])
            continue
        resolved.append(dict(entry, text=text))

    for name in dropped:
        print("  WARNING: no licence text for '{0}' - dropped from the notices".format(name))
    if not resolved:
        print("ERROR: no licences resolved; refusing to write an empty notices file")
        return 1

    document = compose(resolved)
    existing = read_text(OUTPUT)
    # compare on content: an unchanged document must keep its timestamp so the deploy skips it
    if existing is not None and existing.strip() == document.strip():
        print("third-party notices unchanged ({0} component(s))".format(len(resolved)))
        return 0

    os.makedirs(os.path.dirname(OUTPUT), exist_ok=True)
    with io.open(OUTPUT, "w", encoding="utf-8") as handle:
        handle.write(document)
    digest = hashlib.sha256(document.encode("utf-8")).hexdigest()[:16]
    print("third-party notices written: {0} component(s), {1} bytes, sha256 {2}".format(
        len(resolved), len(document), digest))
    return 0


if __name__ == "__main__":
    sys.exit(main())
