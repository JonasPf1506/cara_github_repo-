#ifndef VOLTAGE_CHECK_H
#define VOLTAGE_CHECK_H

#include "esp_err.h"

// Initialisiert den ADC
esp_err_t voltage_check_init(void);

// Gibt die aktuelle Spannung in Volt zurück
float get_voltage_v(void);

#endif