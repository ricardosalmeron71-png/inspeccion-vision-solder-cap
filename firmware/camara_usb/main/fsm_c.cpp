#include "fsm_c.h"
#include "InspectionFSM.h"
static InspectionFSM s_fsm;
extern "C" {
void fsm_c_update(uint32_t now_ms, int clase, float conf) { s_fsm.update(now_ms, (Clase)clase, conf); }
void fsm_c_tick(uint32_t now_ms) { s_fsm.tick(now_ms); }
void fsm_c_reset(void) { s_fsm.reinicioSupervisor(); }
int fsm_c_estado(void) { return (int)s_fsm.estado(); }
int fsm_c_motivo(void) { return (int)s_fsm.motivo(); }
bool fsm_c_relay(void) { return s_fsm.relayOn(); }
uint32_t fsm_c_ok(void) { return s_fsm.contadorOK(); }
uint32_t fsm_c_ng(void) { return s_fsm.contadorNG(); }
}
