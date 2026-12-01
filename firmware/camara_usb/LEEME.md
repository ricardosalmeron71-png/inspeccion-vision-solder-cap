# Prueba de cámara USB (ESP-IDF)

Basado en el ejemplo oficial `esp-iot-solution/examples/usb/host/usb_camera_lcd_display`, adaptado a la placa Waveshare ESP32-P4-WIFI6-Touch-LCD-7B:
- BSP `waveshare/esp32_p4_wifi6_touch_lcd_7b` 3.0.1 en lugar de la placa de evaluación de Espressif.
- `sdkconfig.defaults` para chip revisión 3.x (`CONFIG_ESP32P4_REV_MIN_300`), flash de 32 MB y PSRAM.
- Botón de cambio de resolución deshabilitado.

Compilado con **ESP-IDF v5.5.5** (la v5.5.1 no soporta chips rev 3.x).

Binario listo: `../camara_usb_prueba.bin`, grabar en 0x0 con esptool 5.3.1.

Limitación: solo acepta cámaras que envían MJPEG; la resolución se limita a 1024x600 (no escala).

## Demo con touch (`../demo_camara_touch.bin`)
- Imagen de la cámara a la izquierda (área 640x480), franja de estado arriba, contadores y relé a la derecha.
- Botones táctiles: VACIO, SIN SOLD, SOLD OK, TAPA OK, TAPA MAL (simulan la clase que daría el modelo) y REINICIO (supervisor).
- La lógica es la misma `InspectionFSM` probada en PC y en la placa (`main/fsm_c.cpp` la expone a C).
- `PIN_RELE` en `main/ui_demo.c` (-1 = sin relé).
