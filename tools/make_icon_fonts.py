#!/usr/bin/env python3
"""Rebuilds the two embedded icon fonts from Google's Material Symbols Rounded variable font.

    python3 tools/make_icon_fonts.py <MaterialSymbolsRounded[FILL,GRAD,opsz,wght].ttf>

Source: https://github.com/google/material-design-icons/tree/master/variablefont (Apache-2.0).
Needs fontTools (pip install fonttools). The glyph set is assets/fonts/icon-list.txt
("name codepoint" per line, same order as ui::Icon in src/ui/icons.h).

Writes:
  assets/fonts/MaterialSymbolsRounded-subset.ttf        outline style (FILL 0), normal UI icons
  assets/fonts/MaterialSymbolsRounded-Filled-subset.ttf filled style (FILL 1), selected/active states
"""
import os
import sys

from fontTools import subset
from fontTools.ttLib import TTFont
from fontTools.varLib import instancer

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LIST = os.path.join(ROOT, "assets/fonts/icon-list.txt")


def main():
    if len(sys.argv) != 2:
        print(__doc__)
        return 2
    codepoints = []
    for line in open(LIST):
        parts = line.split()
        if len(parts) == 2:
            codepoints.append(int(parts[1], 16))
    for fill, name in ((0, "MaterialSymbolsRounded-subset.ttf"), (1, "MaterialSymbolsRounded-Filled-subset.ttf")):
        font = TTFont(sys.argv[1])
        # opsz 20 is drawn for 20 px icons (the size most of the UI uses); weight 400 matches Inter Regular.
        font = instancer.instantiateVariableFont(font, {"FILL": fill, "GRAD": 0, "opsz": 20, "wght": 400})
        opts = subset.Options()
        opts.layout_features = []  # no ligatures: the app addresses glyphs by codepoint
        opts.name_IDs = ["*"]
        opts.notdef_outline = True
        sub = subset.Subsetter(opts)
        sub.populate(unicodes=codepoints)
        sub.subset(font)
        out = os.path.join(ROOT, "assets/fonts", name)
        font.save(out)
        print(f"{out}: {len(codepoints)} glyphs, {os.path.getsize(out)} bytes")
    return 0


if __name__ == "__main__":
    sys.exit(main())
