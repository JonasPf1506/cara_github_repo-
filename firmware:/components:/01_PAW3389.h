#ifndef PAW3389_H
#define PAW3389_H

#include "esp_err.h"
#include <stdint.h>
#include <stdbool.h>

// 1. Zuerst die Struktur definieren
typedef struct {
    uint8_t motion;
    uint8_t observation;
    int16_t dx;
    int16_t dy;
    uint8_t squal;
    uint16_t raw_sum;
    uint8_t max_pix;
    uint8_t min_pix;
    uint16_t shutter;
} paw3389_burst_t;

// Firmware-Variablen
extern const uint16_t firmware_length;
extern const uint8_t firmware_data[];

// --- Initialisierung ---
esp_err_t paw3389_init(void);

// --- High-Level Funktionen ---
// 2. Jetzt kann die Funktion die Struktur benutzen
void paw3389_read_burst(paw3389_burst_t *data);

// --- Low-Level Debugging ---
uint8_t adns_read_reg(uint8_t reg_addr);
void adns_write_reg(uint8_t reg_addr, uint8_t data);

#endif