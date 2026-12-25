"""Generate native/app.ico: a rounded navy tile with a plotted curve."""
import io, math, os, struct, sys
from PIL import Image, ImageDraw

SIZES = [16, 20, 24, 32, 40, 48, 64, 128, 256]
SS = 8  # supersampling factor

def lerp(a, b, t):
    return tuple(int(round(a[i] + (b[i] - a[i]) * t)) for i in range(3))

def draw(size, simple):
    n = size * SS
    im = Image.new("RGBA", (n, n), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    # rounded tile with a vertical gradient
    top, bot = (36, 49, 77), (20, 25, 39)
    mask = Image.new("L", (n, n), 0)
    ImageDraw.Draw(mask).rounded_rectangle([0, 0, n - 1, n - 1], radius=n * 0.22, fill=255)
    grad = Image.new("RGBA", (n, n))
    gd = ImageDraw.Draw(grad)
    for y in range(n):
        gd.line([(0, y), (n, y)], fill=lerp(top, bot, y / max(1, n - 1)) + (255,))
    im.paste(grad, (0, 0), mask)
    if not simple and size >= 48:
        grid = (255, 255, 255, 22)
        w = max(1, int(round(n * 0.012)))
        for f in (0.25, 0.75):
            d.line([(n * f, n * 0.16), (n * f, n * 0.84)], fill=grid, width=w)
            d.line([(n * 0.16, n * f), (n * 0.84, n * f)], fill=grid, width=w)
    axis = (226, 232, 240, 70)
    aw = max(1, int(round(n * 0.014)))
    d.line([(n * 0.12, n * 0.5), (n * 0.88, n * 0.5)], fill=axis, width=aw)
    d.line([(n * 0.5, n * 0.12), (n * 0.5, n * 0.88)], fill=axis, width=aw)
    # the curve: one period and a half of a sine, drawn as a polyline
    pts = []
    steps = 200
    x0, x1 = 0.11, 0.89
    period = 0.50 if simple else 0.44
    for i in range(steps + 1):
        t = i / steps
        x = x0 + t * (x1 - x0)
        y = 0.5 - 0.31 * math.sin((x - x0) * 2 * math.pi / period)
        pts.append((n * x, n * y))
    cw = max(2, int(round(n * (0.10 if simple else 0.062))))
    d.line(pts, fill=(96, 158, 255, 255), width=cw, joint="curve")
    for p in (pts[0], pts[-1]):
        d.ellipse([p[0] - cw / 2, p[1] - cw / 2, p[0] + cw / 2, p[1] + cw / 2], fill=(96, 158, 255, 255))
    # red marker where the curve crosses the vertical axis
    crest = min(pts, key=lambda p: abs(p[0] - n * 0.5) + abs(p[1] - n * 0.5) * 0.5)
    r = n * (0.075 if simple else 0.055)
    d.ellipse([crest[0] - r, crest[1] - r, crest[0] + r, crest[1] + r], fill=(229, 72, 77, 255))
    return im.resize((size, size), Image.LANCZOS)

def main(out, preview_dir=None):
    images = []
    for s in SIZES:
        images.append((s, draw(s, simple=s <= 24)))
    blobs = []
    for s, im in images:
        buf = io.BytesIO()
        im.save(buf, format="PNG", optimize=True)
        blobs.append((s, buf.getvalue()))
    header = struct.pack("<HHH", 0, 1, len(blobs))
    offset = 6 + 16 * len(blobs)
    entries = b""
    data = b""
    for s, blob in blobs:
        w = 0 if s >= 256 else s
        entries += struct.pack("<BBBBHHII", w, w, 0, 0, 1, 32, len(blob), offset)
        data += blob
        offset += len(blob)
    with open(out, "wb") as f:
        f.write(header + entries + data)
    print("wrote", out, sum(len(b) for _, b in blobs), "bytes of PNG data")
    for s, im in images:
        if preview_dir:
            im.save(os.path.join(preview_dir, "icon-%d.png" % s))

if __name__ == "__main__":
    main(sys.argv[1] if len(sys.argv) > 1 else "native/app.ico",
         sys.argv[2] if len(sys.argv) > 2 else None)