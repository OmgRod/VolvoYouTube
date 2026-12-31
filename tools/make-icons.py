#!/usr/bin/env python3
"""Builds the VolvoYouTube icons in the sizes the Sensus manifest expects,
from the logo in the project root (logo.png). Also copies the logo into qml/
so the in-app header can show it.
Run: python tools/make-icons.py   (needs pillow)"""
import os
import shutil
from PIL import Image

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
# name: (canvas width, canvas height) - the sizes the manifest and QML use
SIZES = {"app_pane": (84, 56), "icon": (84, 56), "mini": (80, 54), "tile_icon": (176, 120)}
APP_ICON = (128, 112)


def fit(pic, cw, ch):
    """Fit the picture inside a transparent cw x ch canvas, keeping its aspect ratio."""
    pic = pic.crop(pic.getchannel("A").getbbox())
    k = min(cw / pic.width, ch / pic.height)
    pic = pic.resize((max(1, round(pic.width * k)), max(1, round(pic.height * k))), Image.LANCZOS)
    im = Image.new("RGBA", (cw, ch), (0, 0, 0, 0))
    im.alpha_composite(pic, ((cw - pic.width) // 2, (ch - pic.height) // 2))
    return im


def main():
    src = os.path.join(HERE, "logo.png")
    pic = Image.open(src).convert("RGBA")
    out = os.path.join(HERE, "assets")
    os.makedirs(out, exist_ok=True)
    for name, (cw, ch) in SIZES.items():
        fit(pic, cw, ch).save(os.path.join(out, name + ".png"), optimize=True)
    icons = os.path.join(HERE, "qml", "icons")
    os.makedirs(icons, exist_ok=True)
    fit(pic, APP_ICON[0], APP_ICON[1]).save(os.path.join(icons, "app.png"), optimize=True)
    # in-app header logo (relative URL "logo.png" from qml/main.qml)
    shutil.copyfile(src, os.path.join(HERE, "qml", "logo.png"))
    print("wrote assets, qml/icons/app.png and qml/logo.png from logo.png")


if __name__ == "__main__":
    main()
