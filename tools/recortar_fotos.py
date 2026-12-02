"""
Recorta las fotos de entrenamiento al CIRCULO INTERIOR del conector (zona de soldadura),
igual que lo hace la placa con RECORTE_CENTRO=1 (ui_demo.c).

Uso (Windows):
    pip install pillow numpy
    python recortar_fotos.py C:\\ruta\\fotos C:\\ruta\\fotos_recortadas

- Lee todas las .jpg de la carpeta de entrada (fotos 640x480 de la microSD).
- Localiza la pieza EN CUALQUIER LUGAR de la foto, sin depender del color
  (dorado, plateado, niquel...), con o sin tapa: mismo metodo que la placa.
  Si no la encuentra (p.ej. clase vacio) recorta el centro.
- Guarda recortes (75 % del tamaño del conector, escalados a 240x240) con el MISMO nombre (las etiquetas no cambian).
Sube a Edge Impulse las fotos recortadas.
"""
import sys, os
import numpy as np
from PIL import Image

RECORTE_PX = 240        # recorte si no se detecta pieza
RECORTE_FACTOR = 0.75   # igual que en ui_demo.c: recorte = 75 % del lado del cuerpo
RECORTE_MIN = 96
SALIDA_PX = 240         # tamaño de las fotos recortadas guardadas


def _tramo(pf):
    """Mayor tramo contiguo >= 50 % del máximo (tolera huecos de 3), igual que la placa."""
    mx = pf.max()
    if mx == 0:
        return 0, -1
    idx = np.where(pf >= mx // 2)[0]
    best = (idx[0], idx[0]); s = p = idx[0]
    for i in idx[1:]:
        if i - p > 3:
            if p - s > best[1] - best[0]:
                best = (s, p)
            s = i
        p = i
    if p - s > best[1] - best[0]:
        best = (s, p)
    return best


def centro_pieza(img):
    """Localiza la pieza sin depender de su color (mismo método que localizar_cuerpo en ui_demo.c)."""
    a = np.asarray(img.convert("RGB"), dtype=np.int32)
    a = (a[0::4, 0::4] + a[0::4, 2::4] + a[2::4, 0::4] + a[2::4, 2::4]) >> 2    # celdas 4x4
    a = a & np.array([0xF8, 0xFC, 0xF8])                                        # como RGB565
    GH, GW, _ = a.shape
    Y = (a[..., 0] * 2 + a[..., 1] * 5 + a[..., 2]) >> 3
    orilla = np.zeros((GH, GW), bool); orilla[0] = orilla[-1] = orilla[:, 0] = orilla[:, -1] = True
    orilla1 = np.zeros((GH, GW), bool); orilla1[1, 1:-1] = orilla1[-2, 1:-1] = orilla1[1:-1, 1] = orilla1[1:-1, -2] = True
    bg = np.median(a[orilla], axis=0).astype(int)
    d = np.abs(a - bg).sum(2)
    g = np.zeros_like(Y)
    g[1:-1, 1:-1] = np.abs(Y[1:-1, 2:] - Y[1:-1, :-2]) + np.abs(Y[2:, 1:-1] - Y[:-2, 1:-1])
    tc = max(45, int(np.median(d[orilla])) * 3 + 30)
    tg = max(25, int(np.median(g[orilla1])) * 4)
    m = np.zeros((GH, GW), bool)
    m[1:-1, 1:-1] = (d[1:-1, 1:-1] > tc) | (g[1:-1, 1:-1] > tg)
    for _ in range(4):
        n = m.copy(); n[1:] |= m[:-1]; n[:-1] |= m[1:]; n[:, 1:] |= m[:, :-1]; n[:, :-1] |= m[:, 1:]; m = n
    y0, y1 = _tramo(m.sum(1)); x0, x1 = _tramo(m.sum(0))
    area = m.mean()
    ok = area >= 0.25 and (x1 - x0) >= 25 and (y1 - y0) >= 25
    w, h = img.size
    if not ok:
        return w // 2, h // 2, RECORTE_PX, area, False
    lc = max(x1 - x0, y1 - y0) * 4 + 4
    lr = min(max(int(lc * RECORTE_FACTOR) & ~1, RECORTE_MIN), min(w, h))
    return (x0 + x1) * 2 + 2, (y0 + y1) * 2 + 2, lr, area, True


def recortar(ruta_in, ruta_out):
    img = Image.open(ruta_in).convert("RGB")
    w, h = img.size
    cx, cy, lr, area, ok = centro_pieza(img)
    x0 = min(max(cx - lr // 2, 0), w - lr)
    y0 = min(max(cy - lr // 2, 0), h - lr)
    img.crop((x0, y0, x0 + lr, y0 + lr)).resize((SALIDA_PX, SALIDA_PX), Image.BILINEAR).save(ruta_out, quality=95)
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
