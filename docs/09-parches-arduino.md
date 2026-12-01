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
