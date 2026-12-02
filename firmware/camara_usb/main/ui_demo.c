// Interfaz de demostración + modo captura de fotos para entrenamiento.
//  - Modo DEMO: estado del ciclo, contadores, relé y botones táctiles que simulan
//    la clase del modelo (todavía no hay modelo).
//  - Modo CAPTURA: al tocar una clase se guarda el cuadro actual de la cámara en la
//    microSD como /sdcard/fotos/<clase>.L<lote>.d<dia>.<num>.jpg
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>
#include <sys/stat.h>
#include <dirent.h>
#include <errno.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "driver/gpio.h"
#include "bsp/esp-bsp.h"
#include "bsp/display.h"
#include "bsp/touch.h"
#include "esp_lcd_touch.h"
#include "ui_demo.h"
#include "fsm_c.h"
#include "dht_std.h"
#include "ei_infer.h"

static const char *TAG = "ui_demo";

extern const uint16_t logo_amphenol_w, logo_amphenol_h;
extern const uint16_t logo_amphenol[];

// ---- AJUSTAR: GPIO del relé (-1 = sin relé). No usar 32, 33, 37, 38, 39-44. ----
#define PIN_RELE          (-1)
#define RELE_ACTIVO_ALTO  1

#define FB_SIZE (BSP_LCD_H_RES * BSP_LCD_V_RES * 2)
#define PANEL_BG 0x101010

typedef struct { uint16_t x, y, w, h; const char *txt; int accion; } boton_t;
enum { A_VACIO = CL_VACIO, A_SIN_SOLD = CL_SIN_SOLD, A_SOLD_OK = CL_SOLD_OK, A_TAPA_OK = CL_TAPA_OK,
       A_TAPA_MAL = CL_TAPA_MAL, A_RESET = 100, A_MODO = 200, A_LOTE = 201, A_DIA = 202 };

#define BW 178
#define BH 84
#define BX1 (PANEL_X)
#define BX2 (PANEL_X + BW + 10)
static const boton_t s_btn[] = {
    {BX1, 318, BW, BH, "VACIO",     A_VACIO},
    {BX2, 318, BW, BH, "SIN SOLD",  A_SIN_SOLD},
    {BX1, 412, BW, BH, "SOLD OK",   A_SOLD_OK},
    {BX2, 412, BW, BH, "TAPA OK",   A_TAPA_OK},
    {BX1, 506, BW, BH, "TAPA MAL",  A_TAPA_MAL},
    {BX2, 506, BW, BH, "REINICIO",  A_RESET},     // en captura: no se usa
};
#define NBTN (sizeof(s_btn) / sizeof(s_btn[0]))
static const boton_t s_btn_modo = {330, 8, 210, 40, "", A_MODO};
static const boton_t s_btn_lote = {BX1, 232, BW, 60, "", A_LOTE};
static const boton_t s_btn_dia  = {BX2, 232, BW, 60, "", A_DIA};

static esp_painter_handle_t s_painter;
static esp_lcd_panel_handle_t s_panel;
static uint8_t *s_fb[2];
static uint8_t **s_cur_fb;
static volatile bool *s_cam_connected;
static SemaphoreHandle_t s_lock;
static volatile uint32_t s_ui_ver = 1;
static uint32_t s_fb_ver[2] = {0, 0};
static int s_sim_class = CL_VACIO;

// ---- captura ----
#define CAP_DIR  BSP_SD_MOUNT_POINT "/fotos"
#define CAP_MAX  (1024 * 1024)
enum { MODO_AUTO = 0, MODO_SIM = 1, MODO_CAP = 2, MODO_PRAC = 3 };
#define N_MODOS 4
static volatile int s_modo = MODO_AUTO;
#define s_modo_captura (s_modo == MODO_CAP)

// ---- modelo (Edge Impulse) ----
static uint32_t *s_ei_in = NULL;            // 160x160 RGB888 empaquetado
static volatile bool s_ei_busy = false;
static SemaphoreHandle_t s_ei_sem;
static volatile int s_ei_cls = CL_NINGUNA;  // clase (CL_*) del último cuadro
static volatile int s_ei_idx = -1;          // índice en el modelo
static volatile float s_ei_conf = 0;
static volatile int s_ei_ms = 0;
static volatile uint32_t s_ei_seq = 0;
static bool s_ei_tiene_vacio = false;
// Región que ve el modelo. 0 = cuadro central 480x480 (modelo v1, entrenado con foto completa).
// 1 = solo el círculo interior (RECORTE_PX x RECORTE_PX alrededor del centro detectado).
//     Requiere un modelo entrenado con fotos recortadas igual (docs/recortar_fotos.py).
#define RECORTE_CENTRO 0
#define RECORTE_PX     240     // tamaño inicial; luego se ajusta al tamaño del conector
#define RECORTE_FACTOR 0.75f   // recorte = 75 % del lado del cuerpo detectado (no depende del zoom)
#define RECORTE_MIN    96
static volatile int s_rec_lado = RECORTE_PX;
static volatile int s_rec_cx = 320, s_rec_cy = 240;   // centro de la pieza (px de la cámara)

#define UMBRAL_CONF 0.85f
#define UMBRAL_NG   0.60f   // para rechazar basta menos certeza (rechazar de más es seguro)
#define UMBRAL_OK   0.95f   // más estricto para aprobar: un falso OK es el error peligroso
// 1 = OK, -1 = NG, 0 = incierto
static int tipo_resultado(int cls, float conf)
{
    if ((cls == CL_SOLD_OK || cls == CL_TAPA_OK) && conf >= UMBRAL_OK) return 1;
    if ((cls == CL_SIN_SOLD || cls == CL_TAPA_MAL) && conf >= UMBRAL_NG) return -1;
    return 0;
}

// ---- posición de la pieza (detección por color, sin modelo) ----
// Busca el aislante color crema del conector dentro del recuadro guía y mide
// qué tan lejos está su centro del centro del recuadro.
static volatile bool s_pos_ok = false;
static volatile float s_pos_dist = 1.0f;   // distancia al centro / lado del recuadro
static volatile float s_pos_area = 0.0f;   // fracción del recuadro con color crema
// Calibrado con fotos reales: centrada d=0.10 a=0.09 · movida d=0.16 a=0.07 · vacío a=0.00
#define POS_AREA_MIN   0.025f
#define POS_DIST_MAX   0.17f   // entrar a "bien colocada" (perno dentro de ~2/3 del círculo)
#define POS_DIST_SALIDA 0.20f  // para salir (histéresis: no parpadea en el borde)
#define QUIETO_MOV     0.02f   // movimiento máx. entre cuadros para considerarla quieta
#define QUIETO_CUADROS 3       // ~0.1 s a 30 fps (casi inmediato)
static volatile bool s_pos_quieto = false;

// ---- disparo por posición (modo AUTO): una inspección por pieza ----
enum { T_ESPERA = 0, T_ANALIZANDO, T_RESULTADO, T_MOVIDA };
static volatile int s_trig = T_ESPERA;
static volatile bool s_trig_req = false;    // pedir el siguiente cuadro para el modelo
static uint32_t s_trig_t0 = 0, s_trig_seq0 = 0;
static int s_res_cls = CL_NINGUNA, s_res_idx = -1;
static float s_res_conf = 0;
static uint32_t s_n_ok = 0, s_n_ng = 0, s_n_inc = 0;
static void disparo_paso(uint32_t now);
#define MODO_DISPARO (s_modo == MODO_AUTO && !s_ei_tiene_vacio)
static volatile float s_pos_cx = 0, s_pos_cy = 0;   // centro detectado, relativo al lado (-0.5..0.5)
static volatile bool s_pieza_presente = false;

// ---- modo práctica (entrenamiento de operadores para centrar la pieza) ----
#define PRAC_INTENTOS 5
enum { P_ESPERA = 0, P_CENTRANDO, P_LOGRADO, P_FIN };
static int s_prac_estado = P_ESPERA;
static int s_prac_n = 0;                    // intentos completados
static uint32_t s_prac_t0 = 0;              // inicio del intento (ms)
static uint32_t s_prac_ms[PRAC_INTENTOS];   // tiempo de cada intento
static const char *pista_direccion(void);
static void practica_reiniciar(void);
static void practica_paso(uint32_t now);
static bool s_sd_ok = false;
static int s_lote = 1, s_dia = 1;
static int s_cnt[7];
static char s_msg[160];
static uint32_t s_msg_bg = 0x0050C8;
static volatile int s_cap_req = 0;
static volatile bool s_cap_ready = false;
static uint8_t *s_cap_buf = NULL;
static volatile size_t s_cap_len = 0;
static const char *k_clase[] = {"", "vacio", "sin_sold", "sold_ok", "tapa_ok", "tapa_mal", "otro"};

void ui_lock(void)   { xSemaphoreTake(s_lock, portMAX_DELAY); }
void ui_unlock(void) { xSemaphoreGive(s_lock); }
void ui_invalidate(void) { s_ui_ver++; }

static void set_msg(uint32_t bg, const char *fmt, const char *a)
{
    snprintf(s_msg, sizeof(s_msg), fmt, a ? a : "");
    s_msg_bg = bg;
    ui_invalidate();
}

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
    if (tw > w && f == &esp_painter_basic_font_24) {           // si no cabe, letra chica
        f = &esp_painter_basic_font_16;
        esp_painter_get_text_size(f, s, &tw, &th);
    }
    uint16_t tx = (w > tw) ? x + (w - tw) / 2 : x;
    esp_painter_draw_string(s_painter, fb, FB_SIZE, tx, y, f, col, bg, s);
}

static void dibujar_boton(uint8_t *fb, const boton_t *b, const char *txt, uint32_t fondo)
{
    esp_painter_draw_fill_rect(s_painter, fb, FB_SIZE, b->x, b->y, b->w, b->h, fondo);
    esp_painter_draw_rect(s_painter, fb, FB_SIZE, b->x, b->y, b->w, b->h, 2, 0xFFFFFF);
    texto_centrado(fb, b->x, b->w, b->y + (b->h - 24) / 2, &esp_painter_basic_font_24, 0xFFFFFF, fondo, txt);
}

static void dibujar_ui(uint8_t *fb)
{
    bool cap = s_modo_captura;
    int e = fsm_c_estado();

    // ---- Encabezado: logo + botón de modo + título ----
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
        esp_painter_draw_string(s_painter, fb, FB_SIZE, BSP_LCD_H_RES - 12 - tw, (HEADER_H - th) / 2,
                                &esp_painter_basic_font_24, 0x0063A7, 0xFFFFFF, titulo);
    }
    {
        const char *tm = (s_modo == MODO_AUTO) ? "MODO: AUTO" : (s_modo == MODO_SIM) ? "MODO: SIMULACION" :
                         (s_modo == MODO_CAP) ? "MODO: CAPTURA" : "MODO: PRACTICA";
        uint32_t cm = (s_modo == MODO_AUTO) ? 0x00A000 : (s_modo == MODO_SIM) ? 0x0063A7 :
                      (s_modo == MODO_CAP) ? 0xE08000 : 0x8030C0;
        dibujar_boton(fb, &s_btn_modo, tm, cm);
    }
    esp_painter_draw_fill_rect(s_painter, fb, FB_SIZE, 0, HEADER_H - 4, BSP_LCD_H_RES * 82 / 100, 4, 0x0063A7);
    esp_painter_draw_fill_rect(s_painter, fb, FB_SIZE, BSP_LCD_H_RES * 82 / 100, HEADER_H - 4,
                               BSP_LCD_H_RES - BSP_LCD_H_RES * 82 / 100, 4, 0xFFDD18);

    // ---- Franja de estado ----
    if (cap) {
        esp_painter_draw_fill_rect(s_painter, fb, FB_SIZE, 0, HEADER_H, BSP_LCD_H_RES, UI_BAND_H - HEADER_H, s_msg_bg);
        texto_centrado(fb, 0, BSP_LCD_H_RES, HEADER_H + 18, &esp_painter_basic_font_24, 0xFFFFFF, s_msg_bg, s_msg);
    } else if (s_modo == MODO_PRAC) {
        char tb[64];
        const char *txt; uint32_t bg;
        if (!*s_cam_connected) { txt = "SIN CAMARA"; bg = 0x404040; }
        else if (s_prac_estado == P_ESPERA) { txt = "COLOQUE LA PIEZA EN EL CIRCULO"; bg = 0x0050C8; }
        else if (s_prac_estado == P_CENTRANDO) { txt = pista_direccion(); bg = 0xE07000; }
        else if (s_prac_estado == P_LOGRADO) {
            snprintf(tb, sizeof(tb), "CENTRADA en %.1f s - RETIRE LA PIEZA", s_prac_ms[s_prac_n - 1] / 1000.0f);
            txt = tb; bg = 0x00A000;
        } else { txt = "PRACTICA TERMINADA"; bg = 0x00A000; }
        esp_painter_draw_fill_rect(s_painter, fb, FB_SIZE, 0, HEADER_H, BSP_LCD_H_RES, UI_BAND_H - HEADER_H, bg);
        texto_centrado(fb, 0, BSP_LCD_H_RES, HEADER_H + 18, &esp_painter_basic_font_24, 0xFFFFFF, bg, txt);
    } else if (s_modo == MODO_AUTO && !s_ei_tiene_vacio) {
        // Modelo sin clase "vacio": inspección directa cuadro a cuadro (sin ciclo)
        const char *txt; uint32_t bg;
        char tb[64];
        if (!*s_cam_connected) { txt = "SIN CAMARA"; bg = 0x404040; }
        else if (s_trig == T_ANALIZANDO) {
            snprintf(tb, sizeof(tb), "ANALIZANDO... NO MUEVA (%lu s)",
                     (unsigned long)(((uint32_t)(esp_timer_get_time() / 1000) - s_trig_t0) / 1000));
            txt = tb; bg = 0x0050C8;
        }
        else if (s_trig == T_RESULTADO) {
            int t = tipo_resultado(s_res_cls, s_res_conf);
            if (s_res_cls == CL_OTRO && s_res_conf >= UMBRAL_NG) { txt = "PIEZA NO VALIDA - REVISE"; bg = 0xE07000; }
            else if (t == 0) { txt = "INCIERTO - RECOLOQUE"; bg = 0xB09000; }
            else if (s_res_cls == CL_SOLD_OK) { txt = "SOLDADURA OK"; bg = 0x00A000; }
            else if (s_res_cls == CL_SIN_SOLD) { txt = "SIN SOLDADURA"; bg = 0xC00000; }
            else { txt = ei_label(s_res_idx); bg = t > 0 ? 0x00A000 : 0xC00000; }
        }
        else if (s_trig == T_MOVIDA) { txt = "PIEZA MOVIDA - CENTRE DE NUEVO"; bg = 0xE07000; }
        else if (!s_pos_ok) { txt = "COLOQUE LA PIEZA"; bg = 0xE07000; }
        else { txt = "MANTENGA LA PIEZA QUIETA"; bg = 0xB09000; }
        esp_painter_draw_fill_rect(s_painter, fb, FB_SIZE, 0, HEADER_H, BSP_LCD_H_RES, UI_BAND_H - HEADER_H, bg);
        texto_centrado(fb, 0, BSP_LCD_H_RES, HEADER_H + 6, &esp_painter_basic_font_48, 0xFFFFFF, bg, txt);
    } else {
        uint32_t bg = color_estado(e);
        esp_painter_draw_fill_rect(s_painter, fb, FB_SIZE, 0, HEADER_H, BSP_LCD_H_RES, UI_BAND_H - HEADER_H, bg);
        texto_centrado(fb, 0, BSP_LCD_H_RES, HEADER_H + 6, &esp_painter_basic_font_48, 0xFFFFFF, bg, nombre_estado(e));
    }

    // ---- Fondo del panel derecho y bordes ----
    esp_painter_draw_fill_rect(s_painter, fb, FB_SIZE, 0, UI_BAND_H, BSP_LCD_H_RES, CAM_Y - UI_BAND_H, 0x000000);
    esp_painter_draw_fill_rect(s_painter, fb, FB_SIZE, CAM_W, CAM_Y, BSP_LCD_H_RES - CAM_W, BSP_LCD_V_RES - CAM_Y, PANEL_BG);
    if (CAM_Y + CAM_H < BSP_LCD_V_RES) {
        esp_painter_draw_fill_rect(s_painter, fb, FB_SIZE, 0, CAM_Y + CAM_H, CAM_W, BSP_LCD_V_RES - CAM_Y - CAM_H, 0x000000);
    }

    char buf[48];
    if (s_modo == MODO_PRAC) {
        esp_painter_draw_string(s_painter, fb, FB_SIZE, PANEL_X, CAM_Y + 4, &esp_painter_basic_font_24, 0xFFDD18, PANEL_BG,
                                "PRACTICA DE CENTRADO");
        const char *pasos[] = {"1. Coloque la pieza en el circulo",
                               "2. Siga la flecha hasta que",
                               "   el recuadro se ponga VERDE",
                               "3. Retire la pieza y repita",
                               "Meta: 5 piezas, menos de 3 s c/u"};
        for (int i = 0; i < 5; i++) {
            esp_painter_draw_string(s_painter, fb, FB_SIZE, PANEL_X, CAM_Y + 36 + i * 20, &esp_painter_basic_font_16,
                                    0xFFFFFF, PANEL_BG, pasos[i]);
        }
        uint32_t suma = 0;
        for (int i = 0; i < PRAC_INTENTOS; i++) {
            if (i < s_prac_n) {
                snprintf(buf, sizeof(buf), "Pieza %d: %.1f s", i + 1, s_prac_ms[i] / 1000.0f);
                suma += s_prac_ms[i];
            } else {
                snprintf(buf, sizeof(buf), "Pieza %d: --", i + 1);
            }
            esp_painter_draw_string(s_painter, fb, FB_SIZE, PANEL_X + (i % 2) * 188, CAM_Y + 146 + (i / 2) * 22,
                                    &esp_painter_basic_font_16,
                                    (i < s_prac_n) ? (s_prac_ms[i] <= 3000 ? 0x00E000 : 0xFFDD18) : 0x808080, PANEL_BG, buf);
        }
        if (s_prac_n > 0) {
            snprintf(buf, sizeof(buf), "Promedio: %.1f s", suma / 1000.0f / s_prac_n);
            esp_painter_draw_string(s_painter, fb, FB_SIZE, PANEL_X, CAM_Y + 216, &esp_painter_basic_font_24,
                                    (suma / s_prac_n) <= 3000 ? 0x00E000 : 0xFFDD18, PANEL_BG, buf);
        }
    } else if (!cap) {
        bool disp = MODO_DISPARO;
        snprintf(buf, sizeof(buf), "OK: %lu", (unsigned long)(disp ? s_n_ok : fsm_c_ok()));
        esp_painter_draw_string(s_painter, fb, FB_SIZE, PANEL_X, CAM_Y + 4, &esp_painter_basic_font_48, 0x00E000, PANEL_BG, buf);
        if (disp) {
            snprintf(buf, sizeof(buf), "Inciertas: %lu", (unsigned long)s_n_inc);
            esp_painter_draw_string(s_painter, fb, FB_SIZE, PANEL_X + 196, CAM_Y + 20, &esp_painter_basic_font_16,
                                    0xFFDD18, PANEL_BG, buf);
        }
        snprintf(buf, sizeof(buf), "NG: %lu", (unsigned long)(disp ? s_n_ng : fsm_c_ng()));
        esp_painter_draw_string(s_painter, fb, FB_SIZE, PANEL_X, CAM_Y + 60, &esp_painter_basic_font_48, 0xFF3030, PANEL_BG, buf);
        esp_painter_draw_string(s_painter, fb, FB_SIZE, PANEL_X, CAM_Y + 124, &esp_painter_basic_font_24,
                                fsm_c_relay() ? 0x00E000 : 0xC0C0C0, PANEL_BG,
                                fsm_c_relay() ? "Rele: ON (desbloqueado)" : "Rele: OFF (bloqueado)");
        const char *sub = "";
        if (e == 6) sub = texto_motivo(fsm_c_motivo());
        else if (e == 2 || e == 3) sub = "PRENSA DESBLOQUEADA";
        texto_centrado(fb, PANEL_X, BSP_LCD_H_RES - PANEL_X - 4, CAM_Y + 150, &esp_painter_basic_font_24,
                       (e == 6) ? 0xFF6060 : 0xFFDD18, PANEL_BG, sub);
        if (s_modo == MODO_AUTO) {
            snprintf(buf, sizeof(buf), "Modelo: %s %d%% (%d ms)", s_ei_idx >= 0 ? ei_label(s_ei_idx) : "-",
                     (int)(s_ei_conf * 100 + 0.5f), s_ei_ms);
            esp_painter_draw_string(s_painter, fb, FB_SIZE, PANEL_X, CAM_Y + 180, &esp_painter_basic_font_16,
                                    s_ei_conf >= UMBRAL_CONF ? 0x00E000 : 0xFFDD18, PANEL_BG, buf);
            if (sub[0] == 0) {
                snprintf(buf, sizeof(buf), "Posicion: %s%s (d=%.2f a=%.2f)", s_pos_ok ? "OK" : "NO",
                         (s_pos_ok && s_pos_quieto) ? " quieta" : "", s_pos_dist, s_pos_area);
                esp_painter_draw_string(s_painter, fb, FB_SIZE, PANEL_X, CAM_Y + 156, &esp_painter_basic_font_16,
                                        s_pos_ok ? 0x00E000 : 0xFF8000, PANEL_BG, buf);
            }
        } else {
            esp_painter_draw_string(s_painter, fb, FB_SIZE, PANEL_X, CAM_Y + 180, &esp_painter_basic_font_16, 0xA0A0A0, PANEL_BG,
                                    "Simulacion (demo):");
        }
    } else {
        // Conteo de fotos por clase
        esp_painter_draw_string(s_painter, fb, FB_SIZE, PANEL_X, CAM_Y + 2, &esp_painter_basic_font_16,
                                s_sd_ok ? 0x00E000 : 0xFF3030, PANEL_BG,
                                s_sd_ok ? "microSD OK - fotos en /fotos" : "SIN microSD (inserte y toque modo)");
        for (int c = 1; c <= 6; c++) {
            snprintf(buf, sizeof(buf), "%-9s %4d", k_clase[c], s_cnt[c]);
            esp_painter_draw_string(s_painter, fb, FB_SIZE, PANEL_X + (c % 2 == 1 ? 0 : 188), CAM_Y + 24 + ((c - 1) / 2) * 26,
                                    &esp_painter_basic_font_24, 0xFFFFFF, PANEL_BG, buf);
        }
        snprintf(buf, sizeof(buf), "LOTE L%02d", s_lote);
        dibujar_boton(fb, &s_btn_lote, buf, 0x505050);
        snprintf(buf, sizeof(buf), "DIA d%d", s_dia);
        dibujar_boton(fb, &s_btn_dia, buf, 0x505050);
        esp_painter_draw_string(s_painter, fb, FB_SIZE, PANEL_X, CAM_Y + 176, &esp_painter_basic_font_16, 0xFFDD18, PANEL_BG,
                                "Toque la clase para guardar la foto:");
    }

    // ---- Botones de clase ----
    for (size_t i = 0; i < NBTN; i++) {
        const boton_t *b = &s_btn[i];
        if (s_modo == MODO_PRAC) {
            if (b->accion == A_RESET) dibujar_boton(fb, b, "REINICIAR", 0x8030C0);
            continue;   // en práctica solo existe el botón REINICIAR
        }
        if (cap && b->accion == A_RESET) {   // en captura este botón es la clase OTRO
            dibujar_boton(fb, b, "OTRO", (s_cap_req == CL_OTRO) ? 0xE08000 : 0x303030);
            continue;
        }
        uint32_t fondo;
        if (cap) fondo = (s_cap_req == b->accion) ? 0xE08000 : 0x303030;
        else if (b->accion == A_RESET) fondo = (e == 6) ? 0xE08000 : 0x505050;
        else if (s_modo == MODO_AUTO) fondo = (b->accion == s_ei_cls && s_ei_conf >= UMBRAL_CONF) ? 0x006030 : 0x181818;
        else fondo = (b->accion == s_sim_class) ? 0x0050C8 : 0x303030;
        dibujar_boton(fb, b, b->txt, fondo);
    }

    // ---- Área de cámara cuando no hay cámara ----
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

// Llamada desde la tarea de la cámara con cada cuadro MJPEG crudo.
void ui_on_camera_frame(const uint8_t *data, size_t len)
{
    if (s_cap_req == 0 || s_cap_ready || s_cap_buf == NULL) return;
    if (len == 0 || len > CAP_MAX) return;
    memcpy(s_cap_buf, data, len);
    s_cap_len = len;
    s_cap_ready = true;
}

// ---------------- microSD ----------------
static void contar_fotos(void)
{
    memset(s_cnt, 0, sizeof(s_cnt));
    DIR *d = opendir(CAP_DIR);
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        for (int c = 1; c <= 6; c++) {
            size_t n = strlen(k_clase[c]);
            if (strncmp(de->d_name, k_clase[c], n) == 0 && de->d_name[n] == '.') { s_cnt[c]++; break; }
        }
    }
    closedir(d);
}

static void montar_sd(void)
{
    if (s_sd_ok) return;
    esp_err_t err = bsp_sdcard_mount();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "microSD no disponible: %s", esp_err_to_name(err));
        s_sd_ok = false;
        return;
    }
    mkdir(CAP_DIR, 0775);
    s_sd_ok = true;
    contar_fotos();
    ESP_LOGI(TAG, "microSD montada");
}

// Busca la posición del marcador SOS (FF DA) y si existe una tabla Huffman (FF C4) antes.
static size_t buscar_sos(const uint8_t *d, size_t n, bool *tiene_dht)
{
    *tiene_dht = false;
    for (size_t i = 2; i + 3 < n;) {
        if (d[i] != 0xFF) { i++; continue; }
        uint8_t m = d[i + 1];
        if (m == 0xDA) return i;
        if (m == 0xC4) *tiene_dht = true;
        if (m == 0xFF || m == 0x00 || (m >= 0xD0 && m <= 0xD7)) { i++; continue; }
        size_t L = ((size_t)d[i + 2] << 8) | d[i + 3];
        i += 2 + L;
    }
    return 0;
}

static void guardar_foto(void)
{
    int c = s_cap_req;
    const uint8_t *d = s_cap_buf;
    size_t n = s_cap_len;
    if (n < 4 || d[0] != 0xFF || d[1] != 0xD8) {
        set_msg(0xC00000, "Cuadro invalido de la camara, intente otra vez%s", NULL);
        return;
    }
    bool dht = false;
    size_t sos = buscar_sos(d, n, &dht);

    char path[128];
    int num = s_cnt[c] + 1;
    struct stat st;
    for (;; num++) {
        snprintf(path, sizeof(path), CAP_DIR "/%s.L%02d.d%d.%03d.jpg", k_clase[c], s_lote, s_dia, num);
        if (stat(path, &st) != 0) break;
    }
    FILE *f = fopen(path, "wb");
    if (!f) {
        ESP_LOGE(TAG, "No se pudo crear %s (errno %d)", path, errno);
        s_sd_ok = false;
        set_msg(0xC00000, "Error al escribir en la microSD%s", NULL);
        return;
    }
    size_t w;
    if (!dht && sos > 0) {   // MJPEG sin tablas Huffman: insertar las estándar
        w = fwrite(d, 1, sos, f);
        w += fwrite(k_dht_std, 1, sizeof(k_dht_std), f);
        w += fwrite(d + sos, 1, n - sos, f);
        n += sizeof(k_dht_std);
    } else {
        w = fwrite(d, 1, n, f);
    }
    fclose(f);
    if (w != n) {
        set_msg(0xC00000, "Error al escribir en la microSD%s", NULL);
        return;
    }
    s_cnt[c]++;
    ESP_LOGI(TAG, "Foto guardada: %s (%u bytes)", path, (unsigned)n);
    set_msg(0x00A000, "GUARDADA: %s", path + strlen(CAP_DIR) + 1);
}

// ---------------- Relé y touch ----------------
static void escribir_rele(bool on)
{
#if PIN_RELE >= 0
    gpio_set_level(PIN_RELE, (on == RELE_ACTIVO_ALTO) ? 1 : 0);
#else
    (void)on;
#endif
}

static bool dentro(const boton_t *b, uint16_t x, uint16_t y)
{
    return x >= b->x && x < b->x + b->w && y >= b->y && y < b->y + b->h;
}

static int buscar_boton(uint16_t x, uint16_t y)
{
    if (dentro(&s_btn_modo, x, y)) return A_MODO;
    if (s_modo == MODO_PRAC) {
        for (size_t i = 0; i < NBTN; i++) if (s_btn[i].accion == A_RESET && dentro(&s_btn[i], x, y)) return A_RESET;
        return -1;
    }
    if (s_modo_captura) {
        if (dentro(&s_btn_lote, x, y)) return A_LOTE;
        if (dentro(&s_btn_dia, x, y)) return A_DIA;
    }
    for (size_t i = 0; i < NBTN; i++) {
        if (dentro(&s_btn[i], x, y)) {
            if (s_modo_captura && s_btn[i].accion == A_RESET) return CL_OTRO;
            return s_btn[i].accion;
        }
    }
    return -1;
}

static void accion_touch(int acc)
{
    if (acc == A_MODO) {
        s_modo = (s_modo + 1) % N_MODOS;
        if (s_modo == MODO_PRAC) practica_reiniciar();
        if (s_modo_captura) {
            montar_sd();
            set_msg(s_sd_ok ? 0x0050C8 : 0xC00000,
                    s_sd_ok ? "MODO CAPTURA: coloque la pieza y toque la clase%s" : "No se detecta la microSD%s", NULL);
        }
        ui_invalidate();
        return;
    }
    if (s_modo == MODO_PRAC) {
        if (acc == A_RESET) practica_reiniciar();
        return;
    }
    if (s_modo_captura) {
        if (acc == A_LOTE) { s_lote = (s_lote % 99) + 1; ui_invalidate(); return; }
        if (acc == A_DIA)  { s_dia = (s_dia % 9) + 1;   ui_invalidate(); return; }
        if (acc >= CL_VACIO && acc <= CL_OTRO) {
            if (!*s_cam_connected) { set_msg(0xC00000, "Sin camara: conecte el microscopio%s", NULL); return; }
            if (!s_sd_ok) { montar_sd(); }
            if (!s_sd_ok) { set_msg(0xC00000, "No se detecta la microSD%s", NULL); return; }
            if (s_cap_req == 0) {
                s_cap_ready = false;
                s_cap_req = acc;
                set_msg(0xE08000, "Guardando foto de %s...", k_clase[acc]);
            }
        }
        return;
    }
    if (acc == A_RESET) {
        fsm_c_reset();
        s_n_ok = s_n_ng = s_n_inc = 0;
        s_trig = T_ESPERA;
        ui_invalidate();
    } else if (acc >= CL_VACIO && acc <= CL_TAPA_MAL && s_modo == MODO_SIM) {
        s_sim_class = acc;
        ui_invalidate();
    }
}

static void ui_task(void *arg)
{
    esp_lcd_touch_handle_t tp = NULL;
    if (bsp_touch_new(NULL, &tp) != ESP_OK || tp == NULL) {
        ESP_LOGE(TAG, "No se pudo iniciar el touch");
    }
    montar_sd();

    bool presionado = false;
    int last_e = -1, last_ok = -1, last_ng = -1, last_rel = -1;
    uint32_t t_fsm = 0, t_cap = 0;

    while (1) {
        uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);

        if (tp) {
            esp_lcd_touch_read_data(tp);
            esp_lcd_touch_point_data_t pt[1];
            uint8_t n = 0;
            esp_lcd_touch_get_data(tp, pt, &n, 1);
            if (n > 0 && !presionado) {
                presionado = true;
                int acc = buscar_boton(pt[0].x, pt[0].y);
                ESP_LOGI(TAG, "touch x=%u y=%u -> %d", pt[0].x, pt[0].y, acc);
                if (acc != -1) {
                    accion_touch(acc);
                    if (s_cap_req) t_cap = now;
                }
            } else if (n == 0) {
                presionado = false;
            }
        }

        // Foto lista para guardar
        if (s_cap_req) {
            if (s_cap_ready) {
                guardar_foto();
                s_cap_ready = false;
                s_cap_req = 0;
                ui_invalidate();
            } else if (now - t_cap > 3000) {
                s_cap_req = 0;
                set_msg(0xC00000, "No llego imagen de la camara%s", NULL);
            }
        }

        if (s_modo == MODO_PRAC) practica_paso(now);
        if (MODO_DISPARO) disparo_paso(now);

        // Ciclo
        if (s_modo == MODO_SIM && now - t_fsm >= 100) {
            t_fsm = now;
            fsm_c_update(now, s_sim_class, 0.99f);
        } else if (s_modo == MODO_AUTO) {
            static uint32_t seq_ant = 0;
            if (s_ei_seq != seq_ant) {
                seq_ant = s_ei_seq;
                if (s_ei_tiene_vacio) {
                    // Sin pieza bien colocada solo se acepta "vacio"
                    int c = s_ei_cls;
                    if (!s_pos_ok && c != CL_VACIO) c = CL_NINGUNA;
                    if (c == CL_OTRO) c = CL_NINGUNA;
                    fsm_c_update(now, c, s_ei_conf);
                }
                ui_invalidate();
            } else if (now - t_fsm >= 100) {
                t_fsm = now;
                fsm_c_tick(now);
            }
        }

        int e = fsm_c_estado(), ok = (int)fsm_c_ok(), ng = (int)fsm_c_ng(), rel = fsm_c_relay();
        if (e != last_e || ok != last_ok || ng != last_ng || rel != last_rel) {
            if (rel != last_rel) escribir_rele(rel);
            last_e = e; last_ok = ok; last_ng = ng; last_rel = rel;
            ESP_LOGI(TAG, "[UI] %s OK:%d NG:%d rele:%s", nombre_estado(e), ok, ng, rel ? "ON" : "OFF");
            ui_invalidate();
        }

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

static int clase_por_nombre(const char *n)
{
    for (int c = 1; c <= 6; c++) if (strcmp(n, k_clase[c]) == 0) return c;
    return CL_NINGUNA;
}

// Desde la tarea de la cámara: evalúa si la pieza está centrada.
// Para dibujar en pantalla el área que se inspecciona.
bool ui_recorte(int *cx, int *cy, int *lado)
{
#if RECORTE_CENTRO
    if (!s_pieza_presente) return false;
    *cx = s_rec_cx; *cy = s_rec_cy; *lado = s_rec_lado;
    return true;
#else
    return false;
#endif
}

#if RECORTE_CENTRO
// Mayor tramo contiguo de un perfil por encima del 50 % de su máximo (tolera huecos de 3).
static void tramo(const uint16_t *pf, int n, int *a, int *b)
{
    int mx = 0;
    for (int i = 0; i < n; i++) if (pf[i] > mx) mx = pf[i];
    int t = mx / 2, s = -1, p = -1, ba = 0, bb = -1;
    if (mx == 0) { *a = 0; *b = -1; return; }
    for (int i = 0; i < n; i++) {
        if (pf[i] < t || pf[i] == 0) continue;
        if (s < 0) { s = p = i; continue; }
        if (i - p > 3) { if (p - s > bb - ba) { ba = s; bb = p; } s = i; }
        p = i;
    }
    if (s >= 0 && p - s > bb - ba) { ba = s; bb = p; }
    *a = ba; *b = bb;
}

// Localiza la PIEZA en TODA la imagen sin depender de su color (dorado, plateado, níquel...):
// celdas de 4x4 px que difieren del color del fondo (estimado en la orilla de la imagen)
// o que tienen bordes/textura; se dilatan para rellenar el interior y se toma el
// mayor bloque por filas y columnas (la patita delgada queda fuera).
// Sirve igual con o sin tapa. Devuelve el centro (px) y la fracción de celdas de pieza.
#define LG_W 160
#define LG_H 120
static int mediana_hist(const uint16_t *hist, int nb, int total)
{
    int acc = 0;
    for (int i = 0; i < nb; i++) { acc += hist[i]; if (acc * 2 >= total) return i; }
    return nb - 1;
}
static bool localizar_cuerpo(const uint16_t *img, int w, int h, int stride, int *pcx, int *pcy, float *parea, int *plado)
{
    static uint8_t *R, *G, *B, *M, *T;
    static int16_t *Y;
    static uint16_t hist[3][256], hd[800], hg[512];
    static uint16_t filas[LG_H], cols[LG_W];
    if (!R) {
        size_t n = LG_W * LG_H;
        uint8_t *buf = heap_caps_malloc(n * 5 + n * 2, MALLOC_CAP_SPIRAM);
        if (!buf) return false;
        R = buf; G = R + n; B = G + n; M = B + n; T = M + n; Y = (int16_t *)(T + n);
    }
    int GW = w / 4, GH = h / 4;
    if (GW > LG_W) GW = LG_W;
    if (GH > LG_H) GH = LG_H;
    // 1) promedio de 4 muestras por celda
    for (int gy = 0; gy < GH; gy++) {
        const uint16_t *f0 = img + (size_t)(gy * 4) * stride, *f1 = f0 + 2 * stride;
        for (int gx = 0; gx < GW; gx++) {
            uint16_t q[4] = {f0[gx * 4], f0[gx * 4 + 2], f1[gx * 4], f1[gx * 4 + 2]};
            int r = 0, g = 0, b = 0;
            for (int k = 0; k < 4; k++) {
                r += ((q[k] >> 11) & 0x1F) << 3; g += ((q[k] >> 5) & 0x3F) << 2; b += (q[k] & 0x1F) << 3;
            }
            int i = gy * LG_W + gx;
            R[i] = r >> 2; G[i] = g >> 2; B[i] = b >> 2;
            Y[i] = (int16_t)((R[i] * 2 + G[i] * 5 + B[i]) >> 3);
        }
    }
    // 2) color del fondo = mediana de la orilla
    memset(hist, 0, sizeof(hist));
    int nb = 0;
    for (int gy = 0; gy < GH; gy++) for (int gx = 0; gx < GW; gx++) {
        if (gy != 0 && gy != GH - 1 && gx != 0 && gx != GW - 1) continue;
        int i = gy * LG_W + gx;
        hist[0][R[i]]++; hist[1][G[i]]++; hist[2][B[i]]++; nb++;
    }
    int br = mediana_hist(hist[0], 256, nb), bgc = mediana_hist(hist[1], 256, nb), bb = mediana_hist(hist[2], 256, nb);
    // 3) umbrales adaptativos (ruido del fondo)
    memset(hd, 0, sizeof(hd)); memset(hg, 0, sizeof(hg));
    int ng = 0;
    for (int gy = 0; gy < GH; gy++) for (int gx = 0; gx < GW; gx++) {
        int i = gy * LG_W + gx;
        bool orilla = (gy == 0 || gy == GH - 1 || gx == 0 || gx == GW - 1);
        bool orilla1 = (gy == 1 || gy == GH - 2 || gx == 1 || gx == GW - 2) && !orilla;
        if (orilla) { int d = abs(R[i] - br) + abs(G[i] - bgc) + abs(B[i] - bb); hd[d < 799 ? d : 799]++; }
        if (orilla1) {
            int gr = abs(Y[i + 1] - Y[i - 1]) + abs(Y[i + LG_W] - Y[i - LG_W]);
            hg[gr < 511 ? gr : 511]++; ng++;
        }
    }
    int tc = mediana_hist(hd, 800, nb) * 3 + 30; if (tc < 45) tc = 45;
    int tg = mediana_hist(hg, 512, ng) * 4;      if (tg < 25) tg = 25;
    // 4) máscara: distinto al fondo o con bordes
    memset(M, 0, LG_W * LG_H);
    for (int gy = 1; gy < GH - 1; gy++) for (int gx = 1; gx < GW - 1; gx++) {
        int i = gy * LG_W + gx;
        int d = abs(R[i] - br) + abs(G[i] - bgc) + abs(B[i] - bb);
        int gr = abs(Y[i + 1] - Y[i - 1]) + abs(Y[i + LG_W] - Y[i - LG_W]);
        M[i] = (d > tc || gr > tg);
    }
    // 5) dilatar 4 veces (rellena el interior liso entre bordes)
    for (int it = 0; it < 4; it++) {
        memcpy(T, M, LG_W * LG_H);
        for (int gy = 0; gy < GH; gy++) for (int gx = 0; gx < GW; gx++) {
            int i = gy * LG_W + gx;
            if (T[i]) continue;
            if ((gx > 0 && T[i - 1]) || (gx < GW - 1 && T[i + 1]) || (gy > 0 && T[i - LG_W]) || (gy < GH - 1 && T[i + LG_W])) M[i] = 1;
        }
    }
    // 6) perfiles y mayor bloque
    memset(filas, 0, sizeof(filas)); memset(cols, 0, sizeof(cols));
    uint32_t n = 0;
    for (int gy = 0; gy < GH; gy++) for (int gx = 0; gx < GW; gx++)
        if (M[gy * LG_W + gx]) { filas[gy]++; cols[gx]++; n++; }
    int y0, y1, x0, x1;
    tramo(filas, GH, &y0, &y1);
    tramo(cols, GW, &x0, &x1);
    *parea = (float)n / (GW * GH);
    *pcx = (x0 + x1) * 2 + 2;
    *pcy = (y0 + y1) * 2 + 2;
    int lc = ((x1 - x0) > (y1 - y0) ? (x1 - x0) : (y1 - y0)) * 4 + 4;   // lado del cuerpo (px)
    int lr = (int)(lc * RECORTE_FACTOR) & ~1;
    int lmax = (w < h) ? w : h;
    if (lr < RECORTE_MIN) lr = RECORTE_MIN;
    if (lr > lmax) lr = lmax;
    *plado = lr;
    return (*parea >= 0.25f && (x1 - x0) >= 25 && (y1 - y0) >= 25);
}
#endif

void ui_evaluar_posicion(const uint16_t *img, int w, int h, int stride)
{
#if RECORTE_CENTRO
    {
        int lg = ((w < h) ? w : h) * 8 / 10;
        int cx = w / 2, cy = h / 2; float area = 0;
        int lr = s_rec_lado;
        bool pres = localizar_cuerpo(img, w, h, stride, &cx, &cy, &area, &lr);
        static int quietos = 0, buenos = 0;
        float rx = (float)(cx - w / 2) / lg, ry = (float)(cy - h / 2) / lg;
        if (pres) {
            float mx = rx - s_pos_cx, my = ry - s_pos_cy;
            quietos = (sqrtf(mx * mx + my * my) <= QUIETO_MOV) ? (quietos < QUIETO_CUADROS ? quietos + 1 : QUIETO_CUADROS) : 0;
            s_pos_cx = rx; s_pos_cy = ry;
            s_rec_cx = cx; s_rec_cy = cy;
            s_rec_lado = (s_rec_lado * 3 + lr) / 4 & ~1;   // suavizado
        } else {
            quietos = 0;
        }
        // Basta con que el recorte quepa en la imagen: la pieza puede estar en cualquier lugar.
        int m = s_pos_ok ? 0 : 8, hr = s_rec_lado / 2;
        bool ok = pres && cx >= hr - m && cx <= w - hr + m && cy >= hr - m && cy <= h - hr + m;
        if (!s_pos_ok) ok = ok && cx >= hr + 8 && cx <= w - hr - 8 && cy >= hr + 8 && cy <= h - hr - 8;
        buenos = ok ? (buenos < 3 ? buenos + 1 : 3) : 0;
        s_pieza_presente = pres;
        s_pos_area = area;
        s_pos_dist = sqrtf(rx * rx + ry * ry);
        static int64_t t_log = 0;
        int64_t ahora = esp_timer_get_time();
        if (ahora - t_log > 1000000) {
            t_log = ahora;
            ESP_LOGI(TAG, "posicion: cuerpo en (%d,%d) area=%.3f -> %s", cx, cy, area, ok ? "OK" : "NO");
        }
        bool antes = s_pos_ok, q_antes = s_pos_quieto;
        s_pos_ok = (buenos >= 3);
        s_pos_quieto = (quietos >= QUIETO_CUADROS);
        if (antes != s_pos_ok || q_antes != s_pos_quieto) ui_invalidate();
        return;
    }
#endif
    int lado = ((w < h) ? w : h) * 8 / 10;
    int x0 = (w - lado) / 2, y0 = (h - lado) / 2;
    uint32_t n = 0, tot = 0;
    uint64_t sx = 0, sy = 0;
    for (int y = 0; y < lado; y += 4) {
        const uint16_t *fila = img + (size_t)(y0 + y) * stride + x0;
        for (int x = 0; x < lado; x += 4) {
            uint16_t p = fila[x];
            int r = ((p >> 11) & 0x1F) << 3, g = ((p >> 5) & 0x3F) << 2, b = (p & 0x1F) << 3;
            tot++;
            // crema: claro, cálido (R > B), poco saturado (no dorado, no gris azulado)
            // solo dentro de un círculo central (evita brillos del cuerpo dorado en las orillas)
            int dx = x - lado / 2, dy = y - lado / 2;
            if (dx * dx + dy * dy > (lado * 4 / 10) * (lado * 4 / 10)) continue;
            if (r > 170 && g > 150 && (r - b) >= 0 && (r - b) <= 90) /* tolera balance de blancos azulado */ { n++; sx += x; sy += y; }
        }
    }
    float area = tot ? (float)n / tot : 0;
    float dist = 1.0f;
    static int quietos = 0;
    if (n > 0) {
        float cx = (float)sx / n - lado / 2.0f, cy = (float)sy / n - lado / 2.0f;
        dist = sqrtf(cx * cx + cy * cy) / lado;
        float mx = cx / lado - s_pos_cx, my = cy / lado - s_pos_cy;
        quietos = (sqrtf(mx * mx + my * my) <= QUIETO_MOV) ? (quietos < QUIETO_CUADROS ? quietos + 1 : QUIETO_CUADROS) : 0;
        s_pos_cx = cx / lado;
        s_pos_cy = cy / lado;
    } else {
        quietos = 0;
    }
    s_pieza_presente = (area >= POS_AREA_MIN);
    static int buenos = 0;
    bool ok = (area >= POS_AREA_MIN && dist <= (s_pos_ok ? POS_DIST_SALIDA : POS_DIST_MAX));
    buenos = ok ? (buenos < 3 ? buenos + 1 : 3) : 0;
    static int64_t t_log = 0;
    int64_t ahora = esp_timer_get_time();
    if (ahora - t_log > 1000000) {
        t_log = ahora;
        ESP_LOGI(TAG, "posicion: area=%.3f dist=%.3f -> %s", area, dist, ok ? "OK" : "NO");
    }
    s_pos_area = area;
    s_pos_dist = dist;
    bool antes = s_pos_ok;
    s_pos_ok = (buenos >= 3);
    bool q_antes = s_pos_quieto;
    s_pos_quieto = (quietos >= QUIETO_CUADROS);
    if (antes != s_pos_ok || q_antes != s_pos_quieto) ui_invalidate();
}

// Color del recuadro guía:
//  naranja = sin pieza o mal colocada · amarillo = bien colocada (sin veredicto)
//  verde = inspección OK · rojo = defecto detectado
uint32_t ui_color_guia(void)
{
    if (MODO_DISPARO) {
        if (s_trig == T_RESULTADO) {
            int t = tipo_resultado(s_res_cls, s_res_conf);
            return t > 0 ? 0x00E000 : t < 0 ? 0xFF2020 : 0xFFDD18;
        }
        return s_pos_ok ? 0xFFDD18 : 0xFF8000;
    }
    if (!s_pos_ok) return 0xFF8000;
    if (s_modo == MODO_PRAC) return 0x00E000;
    if (s_modo == MODO_AUTO && s_ei_conf >= UMBRAL_CONF) {
        if (s_ei_cls == CL_SOLD_OK || s_ei_cls == CL_TAPA_OK) return 0x00E000;
        if (s_ei_cls == CL_SIN_SOLD || s_ei_cls == CL_TAPA_MAL) return 0xFF2020;
    }
    if (s_modo == MODO_SIM) {
        int e = fsm_c_estado();
        if (e == 5 || e == 2) return 0x00E000;
        if (e == 6) return 0xFF2020;
    }
    return 0xFFDD18;
}

// Modo práctica: dirección en que hay que mover la pieza (para dibujar la flecha).
bool ui_flecha_practica(float *dx, float *dy)
{
    if (s_modo != MODO_PRAC || !s_pieza_presente || s_pos_ok || s_prac_estado != P_CENTRANDO) return false;
    *dx = -s_pos_cx;
    *dy = -s_pos_cy;
    return true;
}

static const char *pista_direccion(void)
{
    float dx = -s_pos_cx, dy = -s_pos_cy;   // hacia dónde mover la pieza (en la pantalla)
    bool horiz = fabsf(dx) >= fabsf(dy);
    if (horiz) return dx < 0 ? "Mueva la pieza a la IZQUIERDA" : "Mueva la pieza a la DERECHA";
    return dy < 0 ? "Mueva la pieza hacia ARRIBA" : "Mueva la pieza hacia ABAJO";
}

static void practica_reiniciar(void)
{
    s_prac_estado = P_ESPERA;
    s_prac_n = 0;
    memset(s_prac_ms, 0, sizeof(s_prac_ms));
    ui_invalidate();
}

// Avanza la práctica (se llama desde ui_task).
static void practica_paso(uint32_t now)
{
    static bool ok_ant = false;
    int antes = s_prac_estado;
    switch (s_prac_estado) {
    case P_ESPERA:
        if (s_pieza_presente) { s_prac_estado = P_CENTRANDO; s_prac_t0 = now; }
        break;
    case P_CENTRANDO:
        if (!s_pieza_presente) { s_prac_estado = P_ESPERA; break; }
        if (s_pos_ok) {
            s_prac_ms[s_prac_n] = now - s_prac_t0;
            s_prac_n++;
            s_prac_estado = P_LOGRADO;
        }
        break;
    case P_LOGRADO:
        if (!s_pieza_presente) s_prac_estado = (s_prac_n >= PRAC_INTENTOS) ? P_FIN : P_ESPERA;
        break;
    default:
        break;
    }
    // refrescar pista de dirección mientras se centra
    static uint32_t t_ref = 0;
    if (s_prac_estado == P_CENTRANDO && now - t_ref > 300) { t_ref = now; ui_invalidate(); }
    if (antes != s_prac_estado || ok_ant != s_pos_ok) ui_invalidate();
    ok_ant = s_pos_ok;
}

// Modo AUTO con disparo por posición: una inspección por pieza colocada.
static void disparo_paso(uint32_t now)
{
    int antes = s_trig;
    static uint32_t t_aus = 0, t_ref = 0;
    switch (s_trig) {
    case T_ESPERA:
        if (s_pos_ok && s_pos_quieto && !s_ei_busy && *s_cam_connected) {
            s_trig_seq0 = s_ei_seq;
            s_trig_t0 = now;
            s_trig_req = true;
            s_trig = T_ANALIZANDO;
            ESP_LOGI(TAG, "disparo: pieza centrada (d=%.2f) -> analizando", s_pos_dist);
        }
        break;
    case T_ANALIZANDO:
        if (!s_pos_ok) {                  // la movieron o la quitaron: se descarta
            s_trig_req = false;
            s_trig = s_pieza_presente ? T_MOVIDA : T_ESPERA;
            ESP_LOGW(TAG, "disparo: pieza movida durante el analisis, se descarta");
        } else if (s_ei_seq != s_trig_seq0) {
            s_res_cls = s_ei_cls; s_res_idx = s_ei_idx; s_res_conf = s_ei_conf;
            int t = tipo_resultado(s_res_cls, s_res_conf);
            if (t == 0) s_n_inc++;
            else if (t > 0) s_n_ok++;
            else s_n_ng++;
            s_trig = T_RESULTADO;
            t_aus = now;
            ESP_LOGI(TAG, "disparo: resultado %s %.2f", ei_label(s_res_idx), s_res_conf);
        } else if (now - t_ref >= 1000) {
            t_ref = now; ui_invalidate();     // contador de segundos
        }
        break;
    case T_RESULTADO:
        // se queda fijo hasta que retiran la pieza (0.5 s sin pieza)
        if (s_pieza_presente) t_aus = now;
        else if (now - t_aus > 500) s_trig = T_ESPERA;
        break;
    case T_MOVIDA:
        if (!s_pieza_presente) s_trig = T_ESPERA;
        else if (s_pos_ok && s_pos_quieto) s_trig = T_ESPERA;   // vuelve a disparar al estar lista
        break;
    }
    if (antes != s_trig) ui_invalidate();
}

// Desde la tarea de la cámara: recorta el cuadro central y lo escala a 160x160.
void ui_on_decoded_frame(const uint16_t *img, int w, int h, int stride)
{
    if (s_ei_in == NULL || s_ei_busy || s_modo != MODO_AUTO) return;
    if (!s_ei_tiene_vacio) {            // modo disparo: solo el cuadro pedido
        if (!s_trig_req) return;
        s_trig_req = false;
    }
#if RECORTE_CENTRO
    // Solo el círculo interior (zona de soldadura), centrado donde se detectó la pieza.
    int lado = s_rec_lado;
    int cx = s_rec_cx, cy = s_rec_cy;                    // centro del cuerpo detectado
    int x0 = cx - lado / 2, y0 = cy - lado / 2;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x0 + lado > w) x0 = w - lado;
    if (y0 + lado > h) y0 = h - lado;
#else
    int lado = (w < h) ? w : h;                          // cuadro central completo (modelo v1)
    int x0 = (w - lado) / 2, y0 = (h - lado) / 2;
#endif
    const int EW = ei_input_w(), EH = ei_input_h();
    for (int y = 0; y < EH; y++) {
        const uint16_t *fila = img + (size_t)(y0 + y * lado / EH) * stride + x0;
        for (int x = 0; x < EW; x++) {
            uint16_t p = fila[x * lado / EW];
            uint32_t r = (p >> 11) & 0x1F, g = (p >> 5) & 0x3F, b = p & 0x1F;
            r = (r << 3) | (r >> 2); g = (g << 2) | (g >> 4); b = (b << 3) | (b >> 2);
            s_ei_in[y * EW + x] = (r << 16) | (g << 8) | b;
        }
    }
    s_ei_busy = true;
    xSemaphoreGive(s_ei_sem);
}

static void ei_task(void *arg)
{
    for (int i = 0; i < ei_label_count(); i++) {
        ESP_LOGI(TAG, "Modelo clase %d: %s", i, ei_label(i));
        if (strcmp(ei_label(i), "vacio") == 0) s_ei_tiene_vacio = true;
    }
    {   // Prueba de velocidad al arrancar (imagen gris, sin cámara)
        for (int i = 0; i < ei_input_w() * ei_input_h(); i++) s_ei_in[i] = 0x808080;
        float c = 0; int ms = 0;
        int k = ei_classify_rgb888(s_ei_in, &c, &ms);
        ESP_LOGW(TAG, "PRUEBA DE VELOCIDAD: %d ms (resultado %s %.2f)", ms, k >= 0 ? ei_label(k) : "ERROR", c);
    }
    while (1) {
        xSemaphoreTake(s_ei_sem, portMAX_DELAY);
        float conf = 0; int ms = 0;
        int idx = ei_classify_rgb888(s_ei_in, &conf, &ms);
        if (idx >= 0) {
            s_ei_idx = idx;
            s_ei_cls = clase_por_nombre(ei_label(idx));
            s_ei_conf = conf;
            s_ei_ms = ms;
            s_ei_seq++;
            ESP_LOGI(TAG, "modelo: %s %.2f (%d ms)", ei_label(idx), conf, ms);
        } else {
            ESP_LOGE(TAG, "Error en la inferencia");
        }
        s_ei_busy = false;
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}

void ui_init(esp_painter_handle_t painter, esp_lcd_panel_handle_t panel,
             uint8_t *fb1, uint8_t *fb2, uint8_t **cur_fb, volatile bool *camera_connected)
{
    s_painter = painter; s_panel = panel; s_fb[0] = fb1; s_fb[1] = fb2; s_cur_fb = cur_fb;
    s_cam_connected = camera_connected;
    s_lock = xSemaphoreCreateMutex();
    s_cap_buf = heap_caps_malloc(CAP_MAX, MALLOC_CAP_SPIRAM);
    snprintf(s_msg, sizeof(s_msg), "MODO CAPTURA: coloque la pieza y toque la clase");
#if PIN_RELE >= 0
    escribir_rele(false);
    gpio_config_t io = { .pin_bit_mask = 1ULL << PIN_RELE, .mode = GPIO_MODE_OUTPUT };
    gpio_config(&io);
    escribir_rele(false);
#endif
    xTaskCreatePinnedToCore(ui_task, "ui_task", 8192, NULL, 4, NULL, 0);
    s_ei_sem = xSemaphoreCreateBinary();
    s_ei_in = heap_caps_malloc(ei_input_w() * ei_input_h() * sizeof(uint32_t), MALLOC_CAP_SPIRAM);
    xTaskCreatePinnedToCore(ei_task, "ei_task", 16384, NULL, 6, NULL, 1); // núcleo 1 dedicado al modelo
}
