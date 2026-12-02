# 9. Parches conocidos (librerías de Waveshare para Arduino)

## GFX_Library_for_Arduino: error `spiFrequencyToClockDiv`

**Síntoma:** al compilar cualquier sketch que use `Arduino_GFX` (p. ej. `01_HelloWorld`), error:
```
error: too few arguments to function 'uint32_t spiFrequencyToClockDiv(spi_t*, uint32_t)'
```
en `Arduino_ESP32SPI.cpp` y `Arduino_ESP32SPIDMA.cpp`.

**Causa confirmada:** la copia de `GFX_Library_for_Arduino` incluida en el ZIP de Waveshare es anterior a un cambio de API en el core `esp32` (Arduino-ESP32 ≥ 3.3.6), donde `spiFrequencyToClockDiv` pasó a pedir dos argumentos. **No se resuelve cambiando la versión del core** (falla igual en 3.3.11 y 3.3.12): el problema está en esa copia específica de la librería.

Verificado contra el código público y actual de la librería (`moononournation/Arduino_GFX`, rama `master`), que ya trae la corrección con un `#if ESP_ARDUINO_VERSION >= 3.3.6`. La copia de Waveshare no tiene ese `#if`.

**Parche** (en `Documents\Arduino\libraries\GFX_Library_for_Arduino\src\databus\`):

`Arduino_ESP32SPI.cpp`:
```diff
- _spi->dev->clock.val = spiFrequencyToClockDiv(old_apb / ((_spi->dev->clock.clkdiv_pre + 1) * (_spi->dev->clock.clkcnt_n + 1)));
+ _spi->dev->clock.val = spiFrequencyToClockDiv(_spi, old_apb / ((_spi->dev->clock.clkdiv_pre + 1) * (_spi->dev->clock.clkcnt_n + 1)));
```
```diff
- _div = spiFrequencyToClockDiv(_speed);
+ _div = spiFrequencyToClockDiv(&_spi_bus_array[_spi_num], _speed);
```

`Arduino_ESP32SPIDMA.cpp`:
```diff
- _div = spiFrequencyToClockDiv(_speed);
+ // _div = spiFrequencyToClockDiv(_speed); // deshabilitado: no aplica en core ESP32 >= 3.3.6
```

**Importante:** si vuelves a copiar `GFX_Library_for_Arduino` desde el ZIP de Waveshare (por ejemplo, en otra PC o tras reinstalar), hay que **reaplicar este parche**, porque el archivo del ZIP sigue siendo la versión vieja.

## Parche ESP-NN (ESP-IDF, v1h)

En `edge-impulse-sdk/porting/espressif/ESP-NN/include/esp_nn.h` cambiar
`#ifdef CONFIG_IDF_TARGET_ESP32P4` por
`#if defined(CONFIG_IDF_TARGET_ESP32P4) && !defined(ESP_NN_FORCE_GENERIC)`
y compilar con `EI_CLASSIFIER_TFLITE_ENABLE_ESP_NN=1 ESP_NN_FORCE_GENERIC=1`.
Usa los kernels C optimizados de ESP-NN (los de ensamblador P4 daban resultados
erróneos). Verificado en PC: mismas probabilidades que los kernels de referencia
y ~7x más rápido.
