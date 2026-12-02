// Interfaz en C para el modelo de Edge Impulse.
#pragma once
#include <stdint.h>
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif
// Tamaño de entrada del modelo (viene del modelo exportado)
int ei_input_w(void);
int ei_input_h(void);
// Número de clases y nombre de cada una (orden del modelo).
int ei_label_count(void);
const char *ei_label(int i);
// Clasifica una imagen ya recortada/escalada al tamaño del modelo en RGB888 empaquetado
// (0x00RRGGBB por pixel). Devuelve el índice de la clase ganadora (-1 = error),
// su confianza en *conf y el tiempo de inferencia en ms en *ms.
int ei_classify_rgb888(const uint32_t *img, float *conf, int *ms);
#ifdef __cplusplus
}
#endif
