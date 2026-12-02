# 6. Entrenamiento con imágenes (Edge Impulse, navegador)

## Clases
| Clase | Qué muestra |
|-------|-------------|
| `vacio` | Nido vacío (controla la espera de pieza) |
| `sin_sold` | Conector sin soldadura |
| `sold_ok` | Soldadura correcta |
| `tapa_ok` | Tapa colocada correctamente |
| `tapa_mal` | Tapa mal colocada/ausente (opcional) |

## Cantidad
80-100 fotos por clase, cantidad similar entre clases.

## Reglas de captura
- Cámara en su base, apuntando hacia abajo; altura y foco marcados y fijos.
- Pieza siempre en la plantilla (nido) bajo la cámara; las clases de tapa también se fotografían ahí (la pieza regresa a la misma estación).
- **Antes de tomar las ~400 fotos:** tomar unas pruebas y confirmar que la soldadura se ve bien desde arriba.
- Misma resolución que usará la placa (probable 1280x720 o menor por UVC; verificar).
- Luz constante (marcar nivel del LED); tapar luz ambiente.
- **Recolocar la pieza en cada foto** (sacarla y volver a ponerla en la plantilla).
- Variar lote, día y operador.
- `vacio`: con y sin mano del operador.
- `sin_sold`: usar piezas malas reales (pedir rechazos a calidad).

## Nombres de archivo
`clase.lote.dia.consecutivo.jpg`, p. ej. `sold_ok.L23.d1.001.jpg`.
En Edge Impulse: *Infer from filename* para etiquetar.

## Validación
Probar con un día o lote **completo separado** (no mezclado con entrenamiento). Registrar matriz de confusión; prioridad: **cero falsos OK** (`sin_sold` clasificado como `sold_ok`).

## Estructura sugerida
```
data/
  train/ vacio, sin_sold, sold_ok, tapa_ok, tapa_mal
  test/  (lote/día separado)
```
> No subir fotos con información confidencial de la empresa sin permiso.

## Registro de capturas
| Fecha | Lote | Operador | Clase | Cantidad | Notas |
|-------|------|----------|-------|----------|-------|

## Captura con la placa (recomendado)
Programa: `firmware/captura_fotos.bin` (incluye la demo). Grabar en 0x0 con esptool 5.3.1.

1. Insertar una microSD (FAT32, 4-32 GB) en la ranura de la placa y conectar el microscopio al USB-A.
2. Tocar **MODO CAPTURA** (encabezado). El panel derecho muestra cuántas fotos hay por clase.
3. Ajustar **LOTE** y **DIA** (cada toque suma 1).
4. Colocar la pieza y tocar su clase (VACIO, SIN SOLD, SOLD OK, TAPA OK, TAPA MAL). La franja verde confirma el archivo guardado.
5. Sacar y volver a colocar la pieza antes de la siguiente foto.
6. **IR A DEMO** regresa a la demostración.

Las fotos quedan en `/fotos/` de la microSD como `clase.Lxx.dN.NNN.jpg`, en la misma resolución que ve el sistema (hasta 640x480). Si la cámara envía MJPEG sin tablas Huffman, el programa agrega las estándar para que el archivo abra en cualquier visor.

## Recuadro guía (área del modelo)
Edge Impulse con *Fit shortest axis* recorta la imagen de 640x480 a un cuadro central de 480x480 antes de clasificar. La pantalla dibuja ese cuadro en amarillo: la pieza debe quedar **dentro y centrada**. En la primera prueba, una foto `sin_sold` con la pieza pegada al borde salió como `sold_ok` con 94 % de confianza (falso OK). Las fotos guardadas en la microSD no llevan el recuadro.


## Modelo enfocado en el círculo interior (recomendado para el modelo v2)

El modelo v1 ve el cuadro central completo (480x480 → 160x160): el cuerpo dorado
ocupa la mayor parte y la soldadura queda en ~50 px. Para el modelo v2:

1. Capturar normal en MODO CAPTURA (fotos 640x480 completas).
2. Recortar en la PC: `python tools/recortar_fotos.py fotos fotos_recortadas`
   (240x240 alrededor del aislante, mismo método que la placa).
3. Subir a Edge Impulse **las recortadas** y entrenar a 160x160.
4. En la placa: `#define RECORTE_CENTRO 1` en `ui_demo.c`, la placa recorta igual
   alrededor del centro detectado de la pieza.

![recorte](img/recorte_circulo_interior.png)
