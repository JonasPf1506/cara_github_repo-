#ifndef WIFI_MANAGER_H
#define WIFI_MANAGER_H

#include <stdbool.h>

/**
 * @brief Startet den ESP32 als Access Point (eigenes WLAN).
 */
void wifi_init_softap(void);

/**
 * @brief Gibt zurück, ob eine Station (z.B. dein Laptop) verbunden ist.
 * @return true wenn verbunden, false wenn nicht.
 */
bool wifi_is_sta_connected(void);

// Funktion um die EIGENE MAC-Adresse auszulesen
void wifi_get_own_mac_str(char *mac_str_out);

#endif

