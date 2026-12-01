/* Wi-Fi de la practica 2: punto de acceso o estacion con router. */
#ifndef __WIFI_H__
#define __WIFI_H__

#include <stdbool.h>
#include <stdint.h>

/* true si hay enlace de capa 2/3 utilizable:
 *   modo AP : hay al menos una estacion (el PC) asociada a nuestra red
 *   modo STA: estamos asociados al router y tenemos IP */
bool wifi_up(void);

/* Estaciones asociadas (modo AP); 0 en modo STA */
uint8_t wifi_stations(void);

/* RSSI del AP en dBm (modo STA); 0 en otro caso */
int wifi_rssi(void);

#endif
