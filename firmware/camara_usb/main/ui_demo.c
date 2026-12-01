// Interfaz de demostración: franja de estado, contadores, relé y botones táctiles
// para simular las clases del modelo (sin modelo todavía).
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "driver/gpio.h"
#include "bsp/esp-bsp.h"
#include "bsp/display.h"
#include "bsp/touch.h"
#include "esp_lcd_touch.h"
#include "ui_demo.h"
#include "fsm_c.h"

static const char *TAG = "ui_demo";

extern const uint16_t logo_amphenol_w, logo_amphenol_h;
extern const uint16_t logo_amphenol[];

// ---- AJUSTAR: GPIO del relé (-1 = sin relé). No usar 32, 33, 37, 38. ----
#define PIN_RELE          (-1)
#define RELE_ACTIVO_ALTO  1

#define FB_SIZE (BSP_LCD_H_RES * BSP_LCD_V_RES * 2)

static esp_painter_handle_t s_painter;
static esp_lcd_panel_handle_t s_panel;
static uint8_t *s_fb[2];
static uint8_t **s_cur_fb;
static volatile bool *s_cam_connected;
static SemaphoreHandle_t s_lock;
static volatile uint32_t s_ui_ver = 1;
static uint32_t s_fb_ver[2] = {0, 0};
static int s_sim_class = CL_VACIO;

typedef struct { uint16_t x, y, w, h; const char *txt; int accion; } boton_t;
enum { A_VACIO = CL_VACIO, A_SIN_SOLD = CL_SIN_SOLD, A_SOLD_OK = CL_SOLD_OK, A_TAPA_OK = CL_TAPA_OK, A_TAPA_MAL = CL_TAPA_MAL, A_RESET = 100 };

#define BW 178
#define BH 88
#define BX1 (PANEL_X)
#define BX2 (PANEL_X + BW + 10)
static const boton_t s_btn[] = {
    {BX1, 318, BW, BH - 4, "VACIO",     A_VACIO},
    {BX2, 318, BW, BH - 4, "SIN SOLD",  A_SIN_SOLD},
    {BX1, 412, BW, BH - 4, "SOLD OK",   A_SOLD_OK},
    {BX2, 412, BW, BH - 4, "TAPA OK",   A_TAPA_OK},
    {BX1, 506, BW, BH - 4, "TAPA MAL",  A_TAPA_MAL},
    {BX2, 506, BW, BH - 4, "REINICIO",  A_RESET},
};
#define NBTN (sizeof(s_btn) / sizeof(s_btn[0]))

void ui_lock(void)   { xSemaphoreTake(s_lock, portMAX_DELAY); }
void ui_unlock(void) { xSemaphoreGive(s_lock); }
void ui_invalidate(void) { s_ui_ver++; }

static const char *nombre_estado(int e)
{
    switch (e) {
    case 0: return "ESPERANDO PIEZA";
    case 1: return "REVISANDO";
    case 2: return "SOLDADURA OK";
    case 3: return "EN PRENSA";
    case 4: return "VERIFICANDO TAPA";
    case 5: return "OK";
    default: return "NG";
    }
}
static const char *texto_motivo(int m)
{
    switch (m) {
    case 1: return "Falta soldadura";
    case 2: return "Tapa mal o ausente";
    case 3: return "La pieza no regreso a tiempo";
    case 4: return "Pieza inesperada";
    case 5: return "Cambio de pieza";
    default: return "";
    }
}
static uint32_t color_estado(int e)
{
    switch (e) {
    case 0: return 0x404040;
    case 1: case 4: return 0x0050C8;
    case 2: case 5: return 0x00A000;
    case 3: return 0xE08000;
    default: return 0xC00000;
    }
}

static void texto_centrado(uint8_t *fb, uint16_t x, uint16_t w, uint16_t y,
                           const esp_painter_basic_font_t *f, uint32_t col, uint32_t bg, const char *s)
{
    uint16_t tw = 0, th = 0;
    esp_painter_get_text_size(f, s, &tw, &th);
    uint16_t tx = (w > tw) ? x + (w - tw) / 2 : x;
    esp_painter_draw_string(s_painter, fb, FB_SIZE, tx, y, f, col, bg, s);
}

static void dibujar_ui(uint8_t *fb)
{
    int e = fsm_c_estado();
    uint32_t bg = color_estado(e);

    // Encabezado blanco: logo + título
    esp_painter_draw_fill_rect(s_painter, fb, FB_SIZE, 0, 0, BSP_LCD_H_RES, HEADER_H, 0xFFFFFF);
    uint16_t *px = (uint16_t *)fb;
    const uint16_t lx = 12, ly = (HEADER_H - logo_amphenol_h) / 2;
    for (uint16_t y = 0; y < logo_amphenol_h; y++) {
        memcpy(&px[(ly + y) * BSP_LCD_H_RES + lx], &logo_amphenol[y * logo_amphenol_w], logo_amphenol_w * 2);
    }
    {
        const char *titulo = "INSPECCION DE SOLDADURA Y TAPA";
        uint16_t tw = 0, th = 0;
        esp_painter_get_text_size(&esp_painter_basic_font_24, titulo, &tw, &th);
        uint16_t x0 = lx + logo_amphenol_w + 20;
        uint16_t tx = (BSP_LCD_H_RES - 12 > x0 + tw) ? BSP_LCD_H_RES - 12 - tw : x0;
        esp_painter_draw_string(s_painter, fb, FB_SIZE, tx, (HEADER_H - th) / 2, &esp_painter_basic_font_24, 0x0063A7, 0xFFFFFF, titulo);
    }
    esp_painter_draw_fill_rect(s_painter, fb, FB_SIZE, 0, HEADER_H - 4, BSP_LCD_H_RES * 82 / 100, 4, 0x0063A7);
    esp_painter_draw_fill_rect(s_painter, fb, FB_SIZE, BSP_LCD_H_RES * 82 / 100, HEADER_H - 4, BSP_LCD_H_RES - BSP_LCD_H_RES * 82 / 100, 4, 0xFFDD18);

    // Franja de estado
    esp_painter_draw_fill_rect(s_painter, fb, FB_SIZE, 0, HEADER_H, BSP_LCD_H_RES, UI_BAND_H - HEADER_H, bg);
    texto_centrado(fb, 0, BSP_LCD_H_RES, HEADER_H + 6, &esp_painter_basic_font_48, 0xFFFFFF, bg, nombre_estado(e));
    const char *sub = "";
    if (e == 6) sub = texto_motivo(fsm_c_motivo());
    else if (e == 2 || e == 3) sub = "PRENSA DESBLOQUEADA";

    // Separación y panel derecho
    esp_painter_draw_fill_rect(s_painter, fb, FB_SIZE, 0, UI_BAND_H, BSP_LCD_H_RES, CAM_Y - UI_BAND_H, 0x000000);
    esp_painter_draw_fill_rect(s_painter, fb, FB_SIZE, CAM_W, CAM_Y, BSP_LCD_H_RES - CAM_W, BSP_LCD_V_RES - CAM_Y, 0x101010);
    esp_painter_draw_fill_rect(s_painter, fb, FB_SIZE, 0, CAM_Y + CAM_H, CAM_W, BSP_LCD_V_RES - CAM_Y - CAM_H, 0x000000);

    char buf[40];
    snprintf(buf, sizeof(buf), "OK: %lu", (unsigned long)fsm_c_ok());
    esp_painter_draw_string(s_painter, fb, FB_SIZE, PANEL_X, CAM_Y + 4, &esp_painter_basic_font_48, 0x00E000, 0x101010, buf);
    snprintf(buf, sizeof(buf), "NG: %lu", (unsigned long)fsm_c_ng());
    esp_painter_draw_string(s_painter, fb, FB_SIZE, PANEL_X, CAM_Y + 60, &esp_painter_basic_font_48, 0xFF3030, 0x101010, buf);
    esp_painter_draw_string(s_painter, fb, FB_SIZE, PANEL_X, CAM_Y + 124, &esp_painter_basic_font_24,
                            fsm_c_relay() ? 0x00E000 : 0xC0C0C0, 0x101010,
                            fsm_c_relay() ? "Rele: ON (desbloqueado)" : "Rele: OFF (bloqueado)  ");
    esp_painter_draw_fill_rect(s_painter, fb, FB_SIZE, PANEL_X, CAM_Y + 150, BSP_LCD_H_RES - PANEL_X, 26, 0x101010);
    {
        uint16_t tw = 0, th = 0;
        const esp_painter_basic_font_t *fm = &esp_painter_basic_font_24;
        esp_painter_get_text_size(fm, sub, &tw, &th);
        if (tw > BSP_LCD_H_RES - PANEL_X - 4) fm = &esp_painter_basic_font_16;
        esp_painter_draw_string(s_painter, fb, FB_SIZE, PANEL_X, CAM_Y + 150, fm,
                                (e == 6) ? 0xFF6060 : 0xFFDD18, 0x101010, sub);
    }
    esp_painter_draw_string(s_painter, fb, FB_SIZE, PANEL_X, CAM_Y + 180, &esp_painter_basic_font_16, 0xA0A0A0, 0x101010,
                            "Simulacion (demo):");

    // Botones
    for (size_t i = 0; i < NBTN; i++) {
        const boton_t *b = &s_btn[i];
        bool activo = (b->accion == s_sim_class);
        uint32_t fondo = (b->accion == A_RESET) ? (e == 6 ? 0xE08000 : 0x505050) : (activo ? 0x0050C8 : 0x303030);
        esp_painter_draw_fill_rect(s_painter, fb, FB_SIZE, b->x, b->y, b->w, b->h, fondo);
        esp_painter_draw_rect(s_painter, fb, FB_SIZE, b->x, b->y, b->w, b->h, 2, 0xFFFFFF);
        texto_centrado(fb, b->x, b->w, b->y + (b->h - 24) / 2, &esp_painter_basic_font_24, 0xFFFFFF, fondo, b->txt);
    }

    // Área de cámara cuando no hay cámara
    if (!*s_cam_connected) {
        esp_painter_draw_fill_rect(s_painter, fb, FB_SIZE, CAM_X, CAM_Y, CAM_W, CAM_H, 0x000000);
        esp_painter_draw_rect(s_painter, fb, FB_SIZE, CAM_X, CAM_Y, CAM_W, CAM_H, 2, 0x606060);
        texto_centrado(fb, CAM_X, CAM_W, CAM_Y + CAM_H / 2 - 12, &esp_painter_basic_font_24, 0xFFFFFF, 0x000000,
                       "Esperando camara USB...");
    }
}

void ui_compose_if_needed(uint8_t *fb)
{
    int i = (fb == s_fb[0]) ? 0 : 1;
    uint32_t v = s_ui_ver;
    if (s_fb_ver[i] != v) {
        dibujar_ui(fb);
        s_fb_ver[i] = v;
    }
}

static void escribir_rele(bool on)
{
#if PIN_RELE >= 0
    gpio_set_level(PIN_RELE, (on == RELE_ACTIVO_ALTO) ? 1 : 0);
#else
    (void)on;
#endif
}

static int buscar_boton(uint16_t x, uint16_t y)
{
    for (size_t i = 0; i < NBTN; i++) {
        const boton_t *b = &s_btn[i];
        if (x >= b->x && x < b->x + b->w && y >= b->y && y < b->y + b->h) return b->accion;
    }
    return -1;
}

static void ui_task(void *arg)
{
    esp_lcd_touch_handle_t tp = NULL;
    if (bsp_touch_new(NULL, &tp) != ESP_OK || tp == NULL) {
        ESP_LOGE(TAG, "No se pudo iniciar el touch");
    }
    bool presionado = false;
    int last_e = -1, last_ok = -1, last_ng = -1, last_rel = -1;
    uint32_t t_fsm = 0;

    while (1) {
        uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);

        // Touch
        if (tp) {
            esp_lcd_touch_read_data(tp);
            esp_lcd_touch_point_data_t pt[1];
            uint8_t n = 0;
            esp_lcd_touch_get_data(tp, pt, &n, 1);
            if (n > 0 && !presionado) {
                presionado = true;
                int acc = buscar_boton(pt[0].x, pt[0].y);
                ESP_LOGI(TAG, "touch x=%u y=%u -> %d", pt[0].x, pt[0].y, acc);
                if (acc == A_RESET) {
                    fsm_c_reset();
                } else if (acc > 0) {
                    s_sim_class = acc;
                }
                if (acc != -1) ui_invalidate();
            } else if (n == 0) {
                presionado = false;
            }
        }

        // Máquina de estados a ~10 cuadros/s con la clase simulada
        if (now - t_fsm >= 100) {
            t_fsm = now;
            fsm_c_update(now, s_sim_class, 0.99f);
        }

        int e = fsm_c_estado(), ok = (int)fsm_c_ok(), ng = (int)fsm_c_ng(), rel = fsm_c_relay();
        if (e != last_e || ok != last_ok || ng != last_ng || rel != last_rel) {
            if (rel != last_rel) escribir_rele(rel);
            last_e = e; last_ok = ok; last_ng = ng; last_rel = rel;
            ESP_LOGI(TAG, "[UI] %s OK:%d NG:%d rele:%s", nombre_estado(e), ok, ng, rel ? "ON" : "OFF");
            ui_invalidate();
        }

        // Sin cámara, nadie refresca la pantalla: hacerlo aquí
        if (!*s_cam_connected) {
            ui_lock();
            int i = (*s_cur_fb == s_fb[0]) ? 0 : 1;
            if (s_fb_ver[i] != s_ui_ver) {
                ui_compose_if_needed(*s_cur_fb);
                esp_lcd_panel_draw_bitmap(s_panel, 0, 0, BSP_LCD_H_RES, BSP_LCD_V_RES, *s_cur_fb);
                *s_cur_fb = (*s_cur_fb == s_fb[0]) ? s_fb[1] : s_fb[0];
            }
            ui_unlock();
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

void ui_init(esp_painter_handle_t painter, esp_lcd_panel_handle_t panel,
             uint8_t *fb1, uint8_t *fb2, uint8_t **cur_fb, volatile bool *camera_connected)
{
    s_painter = painter; s_panel = panel; s_fb[0] = fb1; s_fb[1] = fb2; s_cur_fb = cur_fb;
    s_cam_connected = camera_connected;
    s_lock = xSemaphoreCreateMutex();
#if PIN_RELE >= 0
    escribir_rele(false);
    gpio_config_t io = { .pin_bit_mask = 1ULL << PIN_RELE, .mode = GPIO_MODE_OUTPUT };
    gpio_config(&io);
    escribir_rele(false);
#endif
    xTaskCreatePinnedToCore(ui_task, "ui_task", 6144, NULL, 4, NULL, 0);
}
