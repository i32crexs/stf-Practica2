/******************************************************************************
* FILENAME : sensor_model.h
*
* DESCRIPTION :
*   - Detector de cambios: un evento solo se genera cuando la temperatura se
*     aparta mas de 'delta' del ultimo valor notificado (asi el log registra
*     CAMBIOS, no un flujo continuo de muestras).
*   - Generador de temperatura simulada (determinista) para poder probar todo
*     el sistema sin termistor conectado.
*   Modulo portable: no depende de ESP-IDF.
******************************************************************************/
#ifndef __SENSOR_MODEL_H__
#define __SENSOR_MODEL_H__

#include <stdint.h>
#include <stdbool.h>

typedef struct {
    bool    have;           /* ya hay un valor de referencia */
    int16_t last;           /* ultimo valor notificado (centesimas de grado) */
} chg_detector_t;

/* Devuelve true si hay que notificar 'now_centi' (primera lectura o |cambio| >= delta). */
bool chg_update(chg_detector_t *d, int16_t now_centi, int16_t delta_centi);

/* Temperatura simulada en centesimas de grado para el instante t_ms:
 * onda lenta (~21..29 C) + rizado + un pico ocasional. */
int16_t sim_temp_centi(uint32_t t_ms);

/* Lectura cruda (LSB del ADC de 12 bits) que daria el divisor NTC 10k + 10k fija
 * para una temperatura en centesimas de grado (inversa de therm.c: beta=3950). */
uint16_t sim_lsb_from_centi(int16_t centi);

/* Valor central de tres lecturas (salida del TMR con resolucion completa). */
uint16_t median3_u16(uint16_t a, uint16_t b, uint16_t c);

#endif
