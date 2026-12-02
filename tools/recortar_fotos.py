"""
Recorta las fotos de entrenamiento al CIRCULO INTERIOR del conector (zona de soldadura),
igual que lo hace la placa con RECORTE_CENTRO=1 (ui_demo.c).

Uso (Windows):
    pip install pillow numpy
    python recortar_fotos.py C:\\ruta\\fotos C:\\ruta\\fotos_recortadas

- Lee todas las .jpg de la carpeta de entrada (fotos 640x480 de la microSD).
- Busca el aislante color crema dentro del recuadro guia (mismo metodo que la placa)
  y centra el recorte ahi. Si no lo encuentra (p.ej. clase vacio/otro) recorta el centro.
- Guarda recortes de 240x240 con el MISMO nombre (las etiquetas no cambian).
Sube a Edge Impulse las fotos recortadas.
"""
import sys, os
import numpy as np
from PIL import Image

RECORTE_PX = 240        # igual que RECORTE_PX en ui_demo.c
AREA_MIN = 0.025        # igual que POS_AREA_MIN


def centro_pieza(img):
    a = np.asarray(img.convert("RGB"), dtype=np.int32)
    h, w, _ = a.shape
    lado = min(w, h) * 8 // 10
    x0, y0 = (w - lado) // 2, (h - lado) // 2
    ys, xs = np.mgrid[0:lado:4, 0:lado:4]
    p = a[y0 + ys, x0 + xs]
    r, g, b = p[..., 0] & 0xF8, p[..., 1] & 0xFC, p[..., 2] & 0xF8   # como RGB565
    dentro = (xs - lado // 2) ** 2 + (ys - lado // 2) ** 2 <= (lado * 4 // 10) ** 2
    crema = dentro & (r > 170) & (g > 150) & (r - b >= 0) & (r - b <= 90)
    n = int(crema.sum())
    area = n / crema.size
    if area < AREA_MIN:
        return w // 2, h // 2, area, False
    cx = xs[crema].mean() - lado / 2
    cy = ys[crema].mean() - lado / 2
    return int(w / 2 + cx), int(h / 2 + cy), area, True


def recortar(ruta_in, ruta_out):
    img = Image.open(ruta_in).convert("RGB")
    w, h = img.size
    cx, cy, area, ok = centro_pieza(img)
    x0 = min(max(cx - RECORTE_PX // 2, 0), w - RECORTE_PX)
    y0 = min(max(cy - RECORTE_PX // 2, 0), h - RECORTE_PX)
    img.crop((x0, y0, x0 + RECORTE_PX, y0 + RECORTE_PX)).save(ruta_out, quality=95)
    return ok, area


def main():
    if len(sys.argv) != 3:
        print(__doc__)
        sys.exit(1)
    src, dst = sys.argv[1], sys.argv[2]
    os.makedirs(dst, exist_ok=True)
    n = sin = 0
    for f in sorted(os.listdir(src)):
        if not f.lower().endswith((".jpg", ".jpeg", ".png")):
            continue
        ok, area = recortar(os.path.join(src, f), os.path.join(dst, f))
        n += 1
        if not ok:
            sin += 1
            print(f"  (centro fijo) {f}  area={area:.3f}")
    print(f"{n} fotos recortadas en {dst}  ({sin} sin pieza detectada -> recorte central)")


if __name__ == "__main__":
    main()
