#!/usr/bin/env python3
# PS5Tv - Joins Heebo (Hebrew) and Noto Sans Arabic into one small TTF per weight,
# because every baked atlas takes one of the renderer's few font slots.
# SPDX-License-Identifier: GPL-3.0-or-later
#
# usage: merge-rtl-fonts.py <Heebo.ttf> <NotoSansArabic.ttf> <output folder>
#
# Needs fontTools. The inputs are the variable fonts from Google Fonts. Arabic
# letters are taken in their joined shapes (presentation forms), which is what
# src/gfx/bidi.cpp asks for; shaping tables are dropped.

import sys
import tempfile
from pathlib import Path

from fontTools import merge, subset
from fontTools.ttLib import TTFont
from fontTools.ttLib.scaleUpem import scale_upem
from fontTools.varLib import instancer

HEBREW = [*range(0x5D0, 0x5EB), 0x5BE, 0x5F3, 0x5F4, 0x20AA]
ARABIC = [*range(0x600, 0x700), *range(0xFB50, 0xFC00), *range(0xFE70, 0xFEFD)]


def part(source, axes, codepoints, folder, name):
    font = instancer.instantiateVariableFont(TTFont(source), axes)
    options = subset.Options()
    options.layout_features = []
    options.drop_tables += ["GSUB", "GPOS", "GDEF", "STAT", "HVAR", "MVAR", "gasp", "DSIG"]
    options.hinting = False
    options.notdef_outline = True
    worker = subset.Subsetter(options)
    worker.populate(unicodes=codepoints)
    worker.subset(font)
    scale_upem(font, 1000)
    path = Path(folder) / name
    font.save(path)
    return str(path)


def main():
    hebrew, arabic, output = sys.argv[1:4]
    for name, weight in (("Regular", 400), ("SemiBold", 600)):
        with tempfile.TemporaryDirectory() as folder:
            parts = [
                part(hebrew, {"wght": weight}, HEBREW, folder, "hebrew.ttf"),
                part(arabic, {"wght": weight, "wdth": 100}, ARABIC, folder, "arabic.ttf"),
            ]
            merged = merge.Merger().merge(parts)
            for record in merged["name"].names:
                if record.nameID in (1, 3, 4, 6, 16):
                    record.string = "PS5TvHebrewArabic" + ("-" + name if record.nameID in (3, 4, 6) else "")
            merged.save(Path(output) / f"HebrewArabic-{name}.ttf")


main()
