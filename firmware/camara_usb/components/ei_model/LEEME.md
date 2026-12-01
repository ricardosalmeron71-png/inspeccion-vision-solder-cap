# Modelo Edge Impulse (componente ESP-IDF)

- `model-parameters/`, `tflite-model/`: modelo v1 (2 clases: sin_sold, sold_ok), int8, 160x160.
- `edge-impulse-sdk/` NO está en el repositorio (31 MB): copiarlo del `.zip` "C++ library" de Edge Impulse.
- Cambios al SDK: en `porting/espressif/ei_classifier_porting.cpp` reemplazar `portTICK_RATE_MS` por `portTICK_PERIOD_MS`; se borran `porting/espressif/ESP-NN` y `esp-dsp` (no se usan).
- Para un modelo nuevo: reemplazar `model-parameters/` y `tflite-model/` con los del nuevo `.zip`.
