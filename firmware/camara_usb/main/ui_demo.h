#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "esp_painter.h"
#include "esp_lcd_panel_ops.h"

// Distribución de la pantalla 1024x600
#define HEADER_H      56       // encabezado con logo
#define UI_BAND_H     116      // fin de la franja de estado (56..116)
#define CAM_X         0
#define CAM_Y         120
#define CAM_W         640
#define CAM_H         480
#define PANEL_X       652

void ui_init(esp_painter_handle_t painter, esp_lcd_panel_handle_t panel,
             uint8_t *fb1, uint8_t *fb2, uint8_t **cur_fb, volatile bool *camera_connected);
// Dibuja la interfaz (franja + panel derecho) sobre un framebuffer si quedó desactualizado.
void ui_compose_if_needed(uint8_t *fb);
// Bloqueo compartido para componer y enviar framebuffers (cámara y UI).
void ui_lock(void);
void ui_unlock(void);
// Marca la interfaz como cambiada (redibujar en ambos framebuffers).
void ui_invalidate(void);
// Entrega cada cuadro MJPEG crudo (para el modo captura).
void ui_on_camera_frame(const uint8_t *data, size_t len);
// Entrega cada cuadro ya decodificado (RGB565) para el modelo.
void ui_on_decoded_frame(const uint16_t *img, int w, int h, int stride);
// Detección de posición de la pieza y color del recuadro guía.
void ui_evaluar_posicion(const uint16_t *img, int w, int h, int stride);
uint32_t ui_color_guia(void);
// Modo práctica: dirección (relativa al lado del recuadro) hacia donde mover la pieza.
bool ui_flecha_practica(float *dx, float *dy);
// Área que ve el modelo (solo con RECORTE_CENTRO=1), en px de la imagen de cámara.
bool ui_recorte(int *cx, int *cy, int *lado);
