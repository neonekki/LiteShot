"""Builds the LiteShell icons: res/ (LiteShell.ico 16 to 256 px, LiteShell-small.ico 16 to 48 px, the two tray
icons), res/icon/ (liteshell.svg, logo.png), and the copies in LiteStart's res/ and docs/images/.

The mark is an L made of a Start panel standing on a taskbar. Up to 48 px, and in the tray, its edges sit on
whole pixels of the 16 px size.

    python make_icon.py      (needs Pillow)
"""
import os
import shutil
from PIL import Image, ImageDraw

S = 1024
TILE, TILE_R = (32, 32, 992, 992), 216
TOP, BOTTOM = (76, 194, 255), (0, 90, 206)
WHITE, TINT = (255, 255, 255), (205, 234, 255)
SMALL = 48                      # sizes up to this use the pixel-aligned mark
# (panel, bar): each (box, corner radius)
BIG_MARK = (((286, 226, 526, 630), 60), ((286, 694, 738, 798), 52))
SMALL_MARK = (((256, 192, 512, 640), 64), ((256, 704, 768, 832), 64))
# Smaller, minimalist tray mark (8x10 px inside 16x16, 2 px rounded strokes on whole pixels).
TRAY_MARK = (((256, 192, 384, 640), 64), ((256, 704, 768, 832), 64))


def rounded(box, r):
    m = Image.new("L", (S * 4, S * 4), 0)
    ImageDraw.Draw(m).rounded_rectangle([v * 4 for v in box], r * 4, fill=255)
    return m.resize((S, S), Image.LANCZOS)


def tile(mark):
    ramp = Image.new("RGB", (1, S))
    for y in range(S):
        ramp.putpixel((0, y), tuple(round(a + (b - a) * y / (S - 1)) for a, b in zip(TOP, BOTTOM)))
    out = ramp.resize((S, S))
    for (box, r), color in zip(mark, (WHITE, TINT)):
        out.paste(color, (0, 0), rounded(box, r))
    out = out.convert("RGBA")
    out.putalpha(rounded(TILE, TILE_R))
    return out


def tray(color):
    out = Image.new("RGBA", (S, S), color + (0,))
    for box, r in TRAY_MARK:
        out.paste(color + (255,), (0, 0), rounded(box, r))
    return out


def svg():
    hexa = lambda c: "#%02x%02x%02x" % c
    rect = lambda b, r, fill: f'<rect x="{b[0]}" y="{b[1]}" width="{b[2] - b[0]}" height="{b[3] - b[1]}" rx="{r}" fill="{fill}"/>'
    (panel, pr), (bar, br) = BIG_MARK
    return f'''<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {S} {S}">
<linearGradient id="g" x1="0" y1="0" x2="0" y2="1"><stop stop-color="{hexa(TOP)}"/><stop offset="1" stop-color="{hexa(BOTTOM)}"/></linearGradient>
{rect(TILE, TILE_R, "url(#g)")}
{rect(panel, pr, hexa(WHITE))}
{rect(bar, br, hexa(TINT))}
</svg>
'''


def save_ico(path, sizes, big, small, crisp=False):
    resample = Image.LANCZOS if crisp else Image.BOX
    frames = [(small if s <= SMALL else big).resize((s, s), resample if s <= SMALL else Image.LANCZOS) for s in sizes]
    frames[-1].save(path, sizes=[(s, s) for s in sizes], append_images=frames[:-1])


if __name__ == "__main__":
    here = os.path.dirname(os.path.abspath(__file__))
    res, root = os.path.dirname(here), os.path.abspath(os.path.join(here, "..", "..", "..", ".."))
    big, small = tile(BIG_MARK), tile(SMALL_MARK)
    ico = os.path.join(res, "LiteShell.ico")
    save_ico(ico, (16, 20, 24, 32, 40, 48, 64, 128, 256), big, small)
    save_ico(os.path.join(res, "LiteShell-small.ico"), (16, 24, 32, 48), big, small)
    for name, color in (("dark", (255, 255, 255)), ("light", (24, 24, 27))):   # named after the taskbar they sit on
        mark = tray(color)
        save_ico(os.path.join(res, f"LiteShell-tray-{name}.ico"), (16, 20, 24, 32, 40, 48), mark, mark, crisp=True)
    big.save(os.path.join(here, "logo.png"))
    with open(os.path.join(here, "liteshell.svg"), "w", encoding="utf-8", newline="\n") as f:
        f.write(svg())
    shutil.copy(ico, os.path.join(root, "apps", "litestart", "src", "Src", "LiteStart", "res", "LiteShell.ico"))
    shutil.copy(os.path.join(here, "logo.png"), os.path.join(root, "docs", "images", "liteshell.png"))
    print("ok")
