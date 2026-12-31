"""Builds the minimal flat transparent LiteShot feather icon:
  res/LiteShot.ico         (16, 20, 24, 32, 40, 48, 64, 128, 256)
  res/LiteShot-small.ico   (16, 24, 32, 48 — embedded in LiteShot.exe)
  res/icon/logo.png        (1024x1024 transparent PNG)
  res/icon/liteshot.svg    (clean flat vector SVG)

    python make_icon.py      (needs Pillow)
"""
import math
import os
from PIL import Image, ImageDraw

S = 1024
SS = 4  # 4x supersampling for crisp anti-aliased edges
COLOR = (46, 158, 247)  # #2E9EF7 — crisp flat sky blue, readable on both dark and light backgrounds
COLOR_HEX = "#2e9ef7"


def lerp(a, b, t):
    return a + (b - a) * t


def cubic(p0, p1, p2, p3, steps=48):
    pts = []
    for i in range(steps + 1):
        t = i / steps
        mt = 1.0 - t
        x = (mt**3) * p0[0] + 3 * (mt**2) * t * p1[0] + 3 * mt * (t**2) * p2[0] + (t**3) * p3[0]
        y = (mt**3) * p0[1] + 3 * (mt**2) * t * p1[1] + 3 * mt * (t**2) * p2[1] + (t**3) * p3[1]
        pts.append((x, y))
    return pts


def feather_pt(u, v, cx=512.0, cy=526.0, length=1040.0, angle_deg=-45.0):
    """Maps feather-local coordinates (u along quill 0..1, v perpendicular) to canvas (x, y),
    with a gentle upward arch so the feather feels light and organic.
    """
    arch = 0.035 * math.sin(u * math.pi)
    rad = math.radians(angle_deg)
    ca, sa = math.cos(rad), math.sin(rad)
    lx = (u - 0.50) * length
    ly = -(v + arch) * length
    return (cx + lx * ca - ly * sa, cy + lx * sa + ly * ca)


def feather_vane(cx, cy, length, scale_v=1.0):
    def pt(u, v):
        return feather_pt(u, v * scale_v, cx, cy, length)

    # Upper vane with two clean feather barb notches and a smooth rounded tip
    u1 = (pt(0.22, 0.014), pt(0.26, 0.130), pt(0.37, 0.194), pt(0.49, 0.198))
    n1_in = pt(0.415, 0.095)
    n1_out = pt(0.538, 0.194)

    u2 = (n1_out, pt(0.61, 0.188), pt(0.68, 0.175), pt(0.735, 0.160))
    n2_in = pt(0.678, 0.090)
    n2_out = pt(0.778, 0.144)

    u3 = (n2_out, pt(0.885, 0.110), pt(0.995, 0.056), pt(1.00, -0.004))

    # Lower vane sweeping smoothly back to the quill
    l1 = (pt(1.00, -0.004), pt(1.00, -0.070), pt(0.84, -0.146), pt(0.60, -0.150))
    l2 = (pt(0.60, -0.150), pt(0.42, -0.148), pt(0.30, -0.090), pt(0.26, -0.014))

    poly = []
    poly.extend(cubic(*u1, 40))
    poly.append(n1_in)
    poly.extend(cubic(*u2, 28))
    poly.append(n2_in)
    poly.extend(cubic(*u3, 40))
    poly.extend(cubic(*l1, 44))
    poly.extend(cubic(*l2, 40))

    svg_d = (
        f"M {u1[0][0]:.1f} {u1[0][1]:.1f} "
        f"C {u1[1][0]:.1f} {u1[1][1]:.1f}, {u1[2][0]:.1f} {u1[2][1]:.1f}, {u1[3][0]:.1f} {u1[3][1]:.1f} "
        f"L {n1_in[0]:.1f} {n1_in[1]:.1f} "
        f"L {n1_out[0]:.1f} {n1_out[1]:.1f} "
        f"C {u2[1][0]:.1f} {u2[1][1]:.1f}, {u2[2][0]:.1f} {u2[2][1]:.1f}, {u2[3][0]:.1f} {u2[3][1]:.1f} "
        f"L {n2_in[0]:.1f} {n2_in[1]:.1f} "
        f"L {n2_out[0]:.1f} {n2_out[1]:.1f} "
        f"C {u3[1][0]:.1f} {u3[1][1]:.1f}, {u3[2][0]:.1f} {u3[2][1]:.1f}, {u3[3][0]:.1f} {u3[3][1]:.1f} "
        f"C {l1[1][0]:.1f} {l1[1][1]:.1f}, {l1[2][0]:.1f} {l1[2][1]:.1f}, {l1[3][0]:.1f} {l1[3][1]:.1f} "
        f"C {l2[1][0]:.1f} {l2[1][1]:.1f}, {l2[2][0]:.1f} {l2[2][1]:.1f}, {l2[3][0]:.1f} {l2[3][1]:.1f} Z"
    )
    return poly, svg_d


def feather_slit(cx, cy, length, scale_v=1.0):
    """Tapered negative-space central spine slit."""
    def pt(u, v):
        return feather_pt(u, v * scale_v, cx, cy, length)

    top_pts = [pt(lerp(0.26, 0.84, i / 40), lerp(0.015, 0.0, (i / 40) ** 0.85)) for i in range(41)]
    bot_pts = [pt(lerp(0.84, 0.26, i / 40), -lerp(0.0, 0.015, (i / 40) ** 1.15)) for i in range(41)]
    cap_pts = [
        pt(0.26 - 0.012 * math.sin(math.pi * i / 12), -0.015 * math.cos(math.pi * i / 12))
        for i in range(1, 12)
    ]
    poly = top_pts + bot_pts + cap_pts

    p0 = pt(0.26, 0.015)
    p_tip = pt(0.84, 0.0)
    p1 = pt(0.26, -0.015)
    c1a, c1b = pt(0.45, 0.012), pt(0.68, 0.005)
    c2a, c2b = pt(0.68, -0.005), pt(0.45, -0.012)
    cap_ctrl = pt(0.242, 0.0)
    svg_d = (
        f"M {p0[0]:.1f} {p0[1]:.1f} "
        f"C {c1a[0]:.1f} {c1a[1]:.1f}, {c1b[0]:.1f} {c1b[1]:.1f}, {p_tip[0]:.1f} {p_tip[1]:.1f} "
        f"C {c2a[0]:.1f} {c2a[1]:.1f}, {c2b[0]:.1f} {c2b[1]:.1f}, {p1[0]:.1f} {p1[1]:.1f} "
        f"Q {cap_ctrl[0]:.1f} {cap_ctrl[1]:.1f} {p0[0]:.1f} {p0[1]:.1f} Z"
    )
    return poly, svg_d


def feather_quill(cx, cy, length, thick=1.0):
    """Smooth curved tapered quill stem."""
    steps = 32
    top_pts, bot_pts = [], []
    for i in range(steps + 1):
        t = i / steps
        u = lerp(0.0, 0.30, t)
        half_w = lerp(0.017, 0.023, t) * thick
        top_pts.append(feather_pt(u, half_w, cx, cy, length))
        bot_pts.append(feather_pt(u, -half_w, cx, cy, length))
    cap = [
        feather_pt(-0.017 * thick * math.sin(math.pi * i / 14), -0.017 * thick * math.cos(math.pi * i / 14), cx, cy, length)
        for i in range(1, 14)
    ]
    return top_pts + list(reversed(bot_pts)) + cap


def render_icon(small=False):
    length = 1140.0 if small else 1080.0
    cx, cy = 516.0, 526.0
    scale_v = 1.08 if small else 1.0
    thick = 1.25 if small else 1.0

    vane_poly, _ = feather_vane(cx, cy, length, scale_v)
    slit_poly, _ = feather_slit(cx, cy, length, scale_v)
    quill_poly = feather_quill(cx, cy, length, thick)

    mask = Image.new("L", (S * SS, S * SS), 0)
    d = ImageDraw.Draw(mask)
    d.polygon([(x * SS, y * SS) for x, y in vane_poly], fill=255)
    d.polygon([(x * SS, y * SS) for x, y in quill_poly], fill=255)
    d.polygon([(x * SS, y * SS) for x, y in slit_poly], fill=0)

    out = Image.new("RGBA", (S, S), COLOR + (0,))
    out.putalpha(mask.resize((S, S), Image.LANCZOS))
    return out


def build_svg():
    cx, cy, length = 516.0, 526.0, 1080.0
    _, vane_d = feather_vane(cx, cy, length, 1.0)
    _, slit_d = feather_slit(cx, cy, length, 1.0)
    q0 = feather_pt(0.00, 0.0, cx, cy, length)
    q1 = feather_pt(0.15, 0.0, cx, cy, length)
    q2 = feather_pt(0.30, 0.0, cx, cy, length)

    return f'''<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 1024 1024">
  <defs>
    <mask id="slit">
      <rect width="1024" height="1024" fill="#fff"/>
      <path d="{slit_d}" fill="#000"/>
    </mask>
  </defs>
  <g mask="url(#slit)">
    <path d="{vane_d}" fill="{COLOR_HEX}"/>
    <path d="M {q0[0]:.1f} {q0[1]:.1f} Q {q1[0]:.1f} {q1[1]:.1f} {q2[0]:.1f} {q2[1]:.1f}" fill="none" stroke="{COLOR_HEX}" stroke-width="38" stroke-linecap="round"/>
  </g>
</svg>
'''


def save_ico(path, sizes, big, small):
    frames = [
        (small if s <= 48 else big).resize((s, s), Image.LANCZOS)
        for s in sizes
    ]
    frames[-1].save(path, sizes=[(s, s) for s in sizes], append_images=frames[:-1])


if __name__ == "__main__":
    here = os.path.dirname(os.path.abspath(__file__))
    res = os.path.dirname(here)
    big = render_icon(small=False)
    small = render_icon(small=True)

    big.save(os.path.join(here, "logo.png"))
    with open(os.path.join(here, "liteshot.svg"), "w", encoding="utf-8", newline="\n") as f:
        f.write(build_svg())

    save_ico(os.path.join(res, "LiteShot.ico"), (16, 20, 24, 32, 40, 48, 64, 128, 256), big, small)
    save_ico(os.path.join(res, "LiteShot-small.ico"), (16, 24, 32, 48), big, small)
    print("Generated flat transparent LiteShot feather icon.")
