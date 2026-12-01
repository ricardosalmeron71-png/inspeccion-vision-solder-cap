// Inspección: ciclo + pantalla. Va en una COPIA de la carpeta 01_HelloWorld (necesita displays_config.h y serial_log.h).
#include <string.h>
#include <stdio.h>

// ===================== MÁQUINA DE ESTADOS =====================
// Lógica del ciclo de inspección (sin dependencias de Arduino ni de ESP-IDF).
// Se puede compilar y probar en una PC. Ver docs/05-guia-programacion.md.
#include <stdint.h>

enum class Clase : uint8_t { NINGUNA = 0, VACIO, SIN_SOLD, SOLD_OK, TAPA_OK, TAPA_MAL };

enum class Estado : uint8_t {
  ESPERANDO,     // nido libre o esperando pieza; relé OFF (bloqueado)
  REVISANDO,     // evaluando soldadura
  DESBLOQUEADO,  // relé ON, pieza aún bajo la cámara
  EN_PRENSA,     // pieza retirada hacia la prensa
  VERIFICANDO,   // pieza regresó; evaluando tapa
  OK,            // ciclo correcto, espera retirar la pieza
  NG             // rechazo, bloqueado, espera reinicio de supervisor
};

enum class MotivoNG : uint8_t {
  NINGUNO = 0, SIN_SOLDADURA, TAPA_MAL, NO_REGRESO, PIEZA_INESPERADA, SOLDADURA_CAMBIO
};

struct Config {
  float    umbralConf   = 0.85f;   // confianza mínima para aceptar una clase
  uint8_t  nFrames      = 3;       // cuadros consecutivos iguales para dar por estable
  uint32_t tDesbloqMs   = 20000;   // tiempo máximo con el relé ON (a calibrar)
  uint32_t tRetornoMs   = 60000;   // plazo para que la pieza regrese (desde el desbloqueo)
};

class InspectionFSM {
 public:
  explicit InspectionFSM(const Config& c = Config()) : cfg_(c) {}

  // Llamar una vez por cuadro clasificado. now_ms: reloj en milisegundos.
  void update(uint32_t now_ms, Clase clase, float confianza);
  // Llamar periódicamente aunque no haya cuadro nuevo (vence tiempos).
  void tick(uint32_t now_ms);
  // Reinicio de supervisor tras un NG.
  void reinicioSupervisor();

  Estado   estado()  const { return estado_; }
  MotivoNG motivo()  const { return motivo_; }
  bool     relayOn() const { return relay_; }   // true = desbloqueado
  uint32_t contadorOK() const { return ok_; }
  uint32_t contadorNG() const { return ng_; }
  bool     exigeRetirarPieza() const { return needClear_; }

 private:
  Clase estable(Clase clase, float conf);   // devuelve NINGUNA si aún no es estable
  void  irNG(MotivoNG m);
  void  bloquear() { relay_ = false; }
  void  procesar(uint32_t now, Clase est);
  void  vencimientos(uint32_t now);

  Config   cfg_;
  Estado   estado_ = Estado::ESPERANDO;
  MotivoNG motivo_ = MotivoNG::NINGUNO;
  bool     relay_ = false;
  bool     needClear_ = false;   // hay que ver VACIO antes de aceptar otra pieza
  uint32_t t0_ = 0;              // instante del desbloqueo
  uint32_t ok_ = 0, ng_ = 0;
  Clase    cand_ = Clase::NINGUNA;
  uint8_t  candN_ = 0;
};


Clase InspectionFSM::estable(Clase clase, float conf) {
  if (clase == Clase::NINGUNA || conf < cfg_.umbralConf) {   // cuadro dudoso: reinicia la cuenta
    cand_ = Clase::NINGUNA; candN_ = 0; return Clase::NINGUNA;
  }
  if (clase == cand_) { if (candN_ < 255) candN_++; }
  else { cand_ = clase; candN_ = 1; }
  return (candN_ >= cfg_.nFrames) ? cand_ : Clase::NINGUNA;
}

void InspectionFSM::irNG(MotivoNG m) {
  bloquear();
  estado_ = Estado::NG;
  motivo_ = m;
  ng_++;
}

void InspectionFSM::vencimientos(uint32_t now) {
  uint32_t dt = now - t0_;   // seguro ante desborde de uint32
  if (estado_ == Estado::DESBLOQUEADO) {
    if (dt > cfg_.tDesbloqMs) { bloquear(); needClear_ = true; estado_ = Estado::ESPERANDO; }
  } else if (estado_ == Estado::EN_PRENSA) {
    if (dt > cfg_.tDesbloqMs) bloquear();                 // se vuelve a bloquear
    if (dt > cfg_.tRetornoMs) irNG(MotivoNG::NO_REGRESO); // la pieza no regresó
  }
}

void InspectionFSM::procesar(uint32_t now, Clase est) {
  switch (estado_) {
    case Estado::ESPERANDO:
      if (est == Clase::VACIO) { needClear_ = false; break; }
      if (est != Clase::NINGUNA && !needClear_) { estado_ = Estado::REVISANDO; procesar(now, est); }
      break;
    case Estado::REVISANDO:
      if (est == Clase::SOLD_OK) { relay_ = true; t0_ = now; estado_ = Estado::DESBLOQUEADO; }
      else if (est == Clase::SIN_SOLD) irNG(MotivoNG::SIN_SOLDADURA);
      else if (est == Clase::TAPA_OK || est == Clase::TAPA_MAL) irNG(MotivoNG::PIEZA_INESPERADA);
      else if (est == Clase::VACIO) estado_ = Estado::ESPERANDO;
      break;
    case Estado::DESBLOQUEADO:
      if (est == Clase::VACIO) estado_ = Estado::EN_PRENSA;           // la pieza se llevó a la prensa
      else if (est == Clase::SIN_SOLD) irNG(MotivoNG::SOLDADURA_CAMBIO);
      break;
    case Estado::EN_PRENSA:
      if (est != Clase::NINGUNA && est != Clase::VACIO) {            // la pieza regresó
        bloquear(); estado_ = Estado::VERIFICANDO; procesar(now, est);
      }
      break;
    case Estado::VERIFICANDO:
      if (est == Clase::TAPA_OK) { estado_ = Estado::OK; ok_++; motivo_ = MotivoNG::NINGUNO; }
      else if (est == Clase::TAPA_MAL || est == Clase::SOLD_OK) irNG(MotivoNG::TAPA_MAL);
      else if (est == Clase::SIN_SOLD) irNG(MotivoNG::SIN_SOLDADURA);
      break;
    case Estado::OK:
      if (est == Clase::VACIO) { estado_ = Estado::ESPERANDO; needClear_ = false; }
      break;
    case Estado::NG:
      break;   // solo el reinicio de supervisor sale de NG
  }
}

void InspectionFSM::update(uint32_t now_ms, Clase clase, float confianza) {
  vencimientos(now_ms);
  procesar(now_ms, estable(clase, confianza));
}

void InspectionFSM::tick(uint32_t now_ms) { vencimientos(now_ms); }

void InspectionFSM::reinicioSupervisor() {
  if (estado_ != Estado::NG) return;
  bloquear(); estado_ = Estado::ESPERANDO; motivo_ = MotivoNG::NINGUNO;
  needClear_ = true;                     // retirar la pieza rechazada
  cand_ = Clase::NINGUNA; candN_ = 0;
}

// ===================== PANTALLA (mismas líneas que 01_HelloWorld) =====================
#ifndef BOARD_HAS_PSRAM
#error "Este programa requiere PSRAM: Tools -> PSRAM -> Enabled"
#endif

#include <Arduino_GFX_Library.h>
#include "displays_config.h"
#include "serial_log.h"

Arduino_ESP32DSIPanel *dsipanel = new Arduino_ESP32DSIPanel(
  display_cfg.hsync_pulse_width,
  display_cfg.hsync_back_porch,
  display_cfg.hsync_front_porch,
  display_cfg.vsync_pulse_width,
  display_cfg.vsync_back_porch,
  display_cfg.vsync_front_porch,
  display_cfg.prefer_speed,
  display_cfg.lane_bit_rate);
Arduino_DSI_Display *gfx = new Arduino_DSI_Display(
  display_cfg.width,
  display_cfg.height,
  dsipanel,
  0,
  true,
  display_cfg.lcd_rst,
  display_cfg.init_cmds,
  display_cfg.init_cmds_size);

// ===================== AJUSTES =====================
// GPIO del relé: -1 = sin relé. NO usar 32, 33, 37 ni 38 (los usa la placa).
static const int  PIN_RELE         = -1;
static const bool RELE_ACTIVO_ALTO = true;   // módulo con puente en H

// Colores RGB565
static const uint16_t C_NEGRO  = 0x0000;
static const uint16_t C_BLANCO = 0xFFFF;
static const uint16_t C_GRIS   = 0x4208;
static const uint16_t C_AZUL   = 0x0319;
static const uint16_t C_VERDE  = 0x0560;
static const uint16_t C_ROJO   = 0xC000;
static const uint16_t C_AMBAR  = 0xFC60;

static Config cfg;
static InspectionFSM fsm(cfg);
static Clase claseSim = Clase::VACIO;
static bool  relePrevio = false;

static void escribirRele(bool desbloquear) {
  if (PIN_RELE < 0) return;
  digitalWrite(PIN_RELE, (desbloquear == RELE_ACTIVO_ALTO) ? HIGH : LOW);
}

static const char* nombreEstado(Estado e) {
  switch (e) {
    case Estado::ESPERANDO:    return "ESPERANDO PIEZA";
    case Estado::REVISANDO:    return "REVISANDO";
    case Estado::DESBLOQUEADO: return "SOLDADURA OK";
    case Estado::EN_PRENSA:    return "EN PRENSA";
    case Estado::VERIFICANDO:  return "VERIFICANDO TAPA";
    case Estado::OK:           return "OK";
    default:                   return "NG";
  }
}

static const char* textoMotivo(MotivoNG m) {
  switch (m) {
    case MotivoNG::SIN_SOLDADURA:    return "Falta soldadura";
    case MotivoNG::TAPA_MAL:         return "Tapa mal o ausente";
    case MotivoNG::NO_REGRESO:       return "La pieza no regreso a tiempo";
    case MotivoNG::PIEZA_INESPERADA: return "Pieza inesperada";
    case MotivoNG::SOLDADURA_CAMBIO: return "Cambio de pieza";
    default:                         return "";
  }
}

static uint16_t colorEstado(Estado e) {
  switch (e) {
    case Estado::ESPERANDO:    return C_GRIS;
    case Estado::REVISANDO:    return C_AZUL;
    case Estado::VERIFICANDO:  return C_AZUL;
    case Estado::DESBLOQUEADO: return C_VERDE;
    case Estado::EN_PRENSA:    return C_AMBAR;
    case Estado::OK:           return C_VERDE;
    default:                   return C_ROJO;
  }
}

// Texto centrado con la fuente integrada (6x8 px por carácter a tamaño 1)
static void textoCentrado(const char* s, int16_t y, uint8_t tam, uint16_t color, uint16_t fondo) {
  int16_t ancho = (int16_t)strlen(s) * 6 * tam;
  int16_t x = (gfx->width() - ancho) / 2;
  if (x < 0) x = 0;
  gfx->setTextSize(tam);
  gfx->setTextColor(color, fondo);
  gfx->setCursor(x, y);
  gfx->print(s);
}

static void dibujarPantalla() {
  const int16_t W = gfx->width();
  const int16_t H = gfx->height();
  const int16_t hFranja = H * 45 / 100;
  Estado e = fsm.estado();
  uint16_t fondo = colorEstado(e);

  // Franja de estado
  gfx->fillRect(0, 0, W, hFranja, fondo);
  textoCentrado(nombreEstado(e), hFranja / 2 - 40, 10, C_BLANCO, fondo);
  if (e == Estado::NG) {
    textoCentrado(textoMotivo(fsm.motivo()), hFranja - 50, 4, C_BLANCO, fondo);
  } else if (e == Estado::DESBLOQUEADO || e == Estado::EN_PRENSA) {
    textoCentrado("PRENSA DESBLOQUEADA", hFranja - 50, 4, C_BLANCO, fondo);
  }

  // Contadores
  gfx->fillRect(0, hFranja, W, H - hFranja, C_NEGRO);
  char buf[32];
  int16_t yCont = hFranja + 40;
  gfx->setTextSize(8);
  gfx->setTextColor(C_VERDE, C_NEGRO);
  snprintf(buf, sizeof(buf), "OK %u", (unsigned)fsm.contadorOK());
  gfx->setCursor(W / 10, yCont);
  gfx->print(buf);
  gfx->setTextColor(C_ROJO, C_NEGRO);
  snprintf(buf, sizeof(buf), "NG %u", (unsigned)fsm.contadorNG());
  gfx->setCursor(W * 6 / 10, yCont);
  gfx->print(buf);

  // Relé y ayuda
  textoCentrado(fsm.relayOn() ? "Rele: ON (desbloqueado)" : "Rele: OFF (bloqueado)",
                yCont + 110, 3, C_BLANCO, C_NEGRO);
  if (e == Estado::NG) {
    textoCentrado("Supervisor: enviar 'r' para reiniciar", H - 40, 2, C_AMBAR, C_NEGRO);
  } else {
    textoCentrado("Simulacion por Monitor Serie: v s o t m r", H - 40, 2, C_GRIS, C_NEGRO);
  }
}

void setup(void) {
  serial_log::begin(115200);
  if (PIN_RELE >= 0) { escribirRele(false); pinMode(PIN_RELE, OUTPUT); escribirRele(false); }
  display_cfg_backlight(true);
  delay(500);

  serial_log::println("Inspeccion: iniciando pantalla...");
  if (!gfx->begin()) {
    serial_log::println("gfx->begin() failed!");
  } else {
    serial_log::println("gfx->begin() ok");
  }
  gfx->fillScreen(C_NEGRO);
  dibujarPantalla();
  serial_log::println("Simulacion: v s o t m r");
}

void loop() {
  while (Serial.available()) {
    char c = Serial.read();
    if (c == 'v') claseSim = Clase::VACIO;
    else if (c == 's') claseSim = Clase::SIN_SOLD;
    else if (c == 'o') claseSim = Clase::SOLD_OK;
    else if (c == 't') claseSim = Clase::TAPA_OK;
    else if (c == 'm') claseSim = Clase::TAPA_MAL;
    else if (c == 'r') fsm.reinicioSupervisor();
  }

  // Aquí irá: clase = clasificar(cuadro_de_la_camara). Por ahora, la clase simulada.
  static uint32_t ultimo = 0;
  uint32_t ahora = millis();
  if (ahora - ultimo >= 100) {
    ultimo = ahora;
    fsm.update(ahora, claseSim, 0.99f);
  }

  if (fsm.relayOn() != relePrevio) { relePrevio = fsm.relayOn(); escribirRele(relePrevio); }

  // Redibujar solo cuando cambia algo (evita parpadeo)
  static Estado eAnt = Estado::NG; static uint32_t okAnt = 0xFFFFFFFF, ngAnt = 0xFFFFFFFF; static bool relAnt = false;
  if (fsm.estado() != eAnt || fsm.contadorOK() != okAnt || fsm.contadorNG() != ngAnt || fsm.relayOn() != relAnt) {
    eAnt = fsm.estado(); okAnt = fsm.contadorOK(); ngAnt = fsm.contadorNG(); relAnt = fsm.relayOn();
    dibujarPantalla();
    Serial.printf("[UI] %s  OK:%u  NG:%u  rele:%s\n", nombreEstado(eAnt), (unsigned)okAnt, (unsigned)ngAnt, relAnt ? "ON" : "OFF");
  }
}
