# Neşter simgesi: koyu zeminde neşter bıçağı. gui/nester.ico dosyasını üretir (Pillow gerekir).
from pathlib import Path

from PIL import Image, ImageDraw

K = 8  # büyük çizilip küçültülür


def draw(n):
    s = n * K
    u = s / 64
    im = Image.new("RGBA", (s, s), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    d.rounded_rectangle([u * 2, u * 2, u * 62, u * 62], radius=u * 14, fill=(33, 33, 33, 255), outline=(70, 70, 70, 255), width=max(1, int(u * 1.4)))
    p = lambda *v: [(x * u, y * u) for x, y in v]
    # Sap
    d.polygon(p((13, 46), (18, 51), (37, 32), (32, 27)), fill=(166, 166, 166, 255))
    # Bıçak: sırtı düz, ağzı kavisli
    d.polygon(p((33, 26), (38, 31), (45, 27.5), (50, 21.5), (52, 12), (45, 14.5)), fill=(235, 235, 235, 255))
    # Kesik çizgisi
    d.line(p((24, 53), (53, 53)), fill=(76, 157, 243, 255), width=max(1, int(u * 4)))
    d.ellipse([u * 22, u * 51, u * 26, u * 55], fill=(76, 157, 243, 255))
    d.ellipse([u * 51, u * 51, u * 55, u * 55], fill=(76, 157, 243, 255))
    return im.resize((n, n), Image.LANCZOS)


if __name__ == "__main__":
    out = Path(__file__).resolve().parent.parent / "gui" / "nester.ico"
    sizes = [256, 64, 48, 40, 32, 24, 20, 16]
    ims = [draw(n) for n in sizes]
    ims[0].save(out, format="ICO", sizes=[(n, n) for n in sizes], append_images=ims[1:])
    print(out, out.stat().st_size)
