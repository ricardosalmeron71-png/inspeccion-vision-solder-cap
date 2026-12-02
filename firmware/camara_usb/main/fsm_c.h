// Interfaz en C para la máquina de estados (InspectionFSM, C++)
#pragma once
#include <stdint.h>
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif
// Clases: 1=vacio 2=sin_sold 3=sold_ok 4=tapa_ok 5=tapa_mal
enum { CL_NINGUNA = 0, CL_VACIO, CL_SIN_SOLD, CL_SOLD_OK, CL_TAPA_OK, CL_TAPA_MAL, CL_OTRO };
// Estados: 0 ESPERANDO 1 REVISANDO 2 DESBLOQUEADO 3 EN_PRENSA 4 VERIFICANDO 5 OK 6 NG
void     fsm_c_update(uint32_t now_ms, int clase, float conf);
void     fsm_c_tick(uint32_t now_ms);
void     fsm_c_reset(void);
int      fsm_c_estado(void);
int      fsm_c_motivo(void);
bool     fsm_c_relay(void);
uint32_t fsm_c_ok(void);
uint32_t fsm_c_ng(void);
#ifdef __cplusplus
}
#endif
