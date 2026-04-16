#include "01_PAW3389.h"
#include "driver/spi_master.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <string.h>

static const char *TAG = "PAW3389"; // Log-Tag für diesen Sensor

/* -------------------------------------------------------------------------- */
/* Pinbelegung & Sensor-Register */
/* -------------------------------------------------------------------------- */

// HSPI Pins für den ESP32 (Carrera-Board Layout)
#define HSPI_SCK   6
#define HSPI_MOSI  7
#define HSPI_MISO  5
#define HSPI_SS    4 // Chip Select (manuell gesteuert)

// Wichtige Register-Adressen laut PAW3389 Datenblatt
#define Product_ID         0x00 // Sollte 0x00 oder 0xFF sein (vor FW Upload)
#define Motion             0x02 // Motion Status, muss gelesen werden zum Clearen
#define Delta_X_L          0x03 // X-Bewegung Low Byte
#define Delta_X_H          0x04 // X-Bewegung High Byte
#define Delta_Y_L          0x05 // Y-Bewegung Low Byte
#define Delta_Y_H          0x06 // Y-Bewegung High Byte
#define Config1            0x0F // Konfiguration CPI etc.
#define Config2            0x10 // Power-Modi
#define SROM_Enable        0x13 // Firmware Download aktivieren
#define SROM_ID            0x2A // ID der geladenen Firmware
#define Power_Up_Reset     0x3A // Soft-Reset
#define SROM_Load_Burst    0x62 // Burst-Register für FW Upload

static spi_device_handle_t spi_handle; // Handle für den SPI Bus

// Externe Firmware-Daten (liegen in 01_PAW3389_firmware.c)
extern const uint16_t firmware_length;
extern const uint8_t firmware_data[];

// Mux für kritische Sektionen (Timing-Sicherung beim Burst Read)
static portMUX_TYPE paw3389_mux = portMUX_INITIALIZER_UNLOCKED;

/* -------------------------------------------------------------------------- */
/* Low-Level SPI Kommunikation */
/* -------------------------------------------------------------------------- */

// CS Pin auf Low ziehen (Kommunikation starten)
static void adns_com_begin() {
    gpio_set_level(HSPI_SS, 0);
}

// CS Pin auf High ziehen (Kommunikation beenden)
static void adns_com_end() {
    gpio_set_level(HSPI_SS, 1);
}

// Überträgt ein Byte via SPI (Senden & Empfangen gleichzeitig)
static uint8_t spi_transfer(uint8_t data) {
    uint8_t rx_data = 0;
    spi_transaction_t t = {
        .length = 8,        // 8 Bit
        .tx_buffer = &data, // Sende-Puffer
        .rx_buffer = &rx_data, // Empfangs-Puffer
    };
    // Polling Übertragung (schneller als Interrupt für einzelne Bytes)
    spi_device_polling_transmit(spi_handle, &t);
    return rx_data;
}

/* -------------------------------------------------------------------------- */
/* Register Lese-/Schreib-Operationen mit exaktem Timing */
/* -------------------------------------------------------------------------- */

// Liest ein Byte aus einem Register
uint8_t adns_read_reg(uint8_t reg_addr) {
    adns_com_begin();
    // MSB muss 0 sein für Lesezugriff
    spi_transfer(reg_addr & 0x7f);
    // WICHTIG: t_SRAD (160µs) Pause zwischen Adresse und Daten laut Datenblatt!
    esp_rom_delay_us(160); 
    uint8_t data = spi_transfer(0); // Dummy senden um Daten zu lesen
    // t_SCLK-NCS (20µs) Pause vor CS High
    esp_rom_delay_us(20); 
    adns_com_end();
    return data;
}

// Schreibt ein Byte in ein Register
void adns_write_reg(uint8_t reg_addr, uint8_t data) {
    adns_com_begin();
    // MSB muss 1 sein für Schreibzugriff
    spi_transfer(reg_addr | 0x80);
    spi_transfer(data);
    // t_SCLK-NCS (20µs) Pause vor CS High
    esp_rom_delay_us(20); 
    adns_com_end();
    // t_SWW / t_SWR (180µs) Pause nach Schreibvorgang
    esp_rom_delay_us(180); 
}

/* -------------------------------------------------------------------------- */
/* SROM Firmware Upload Sequenz (Ohne FW läuft der Sensor nicht richtig) */
/* -------------------------------------------------------------------------- */
void adns_upload_firmware() {
    ESP_LOGI(TAG, "Uploading firmware (%d Bytes)...", firmware_length);
    
    // 1. In Performance Modus wechseln
    adns_write_reg(Config2, 0x20); 
    // 2. SROM Download vorbereiten
    adns_write_reg(SROM_Enable, 0x1d); 
    vTaskDelay(pdMS_TO_TICKS(10)); // Warten
    // 3. Download starten
    adns_write_reg(SROM_Enable, 0x18); 

    adns_com_begin();
    // Burst-Schreibbefehl auf FW-Register
    spi_transfer(SROM_Load_Burst | 0x80); 
    esp_rom_delay_us(15); // t_NCS-SCLK

    // Firmware Byte für Byte senden mit t_LoadUS (15µs) Pause
    for (int i = 0; i < firmware_length; i++) {
        spi_transfer(firmware_data[i]);
        esp_rom_delay_us(15); 
    }
    adns_com_end();
    esp_rom_delay_us(10); // t_BEXIT

    // Kontrolle: SROM ID lesen (Sollte nicht 0x00 sein)
    uint8_t s_id = adns_read_reg(SROM_ID);
    ESP_LOGI(TAG, "Firmware Upload fertig. SROM ID: 0x%02X", s_id);
    
    // 4. Sensor Konfiguration nach FW-Load
    adns_write_reg(Config2, 0x00); // Normal Power Mode
    adns_write_reg(Config1, 0x15); // Standard CPI etc.
    
    // CPI grob setzen (Altlasten? Wird in main.c dynamisch berechnet)
    adns_write_reg(0x4E, 0x20); 
    adns_write_reg(0x4F, 0x00);
}

/* -------------------------------------------------------------------------- */
/* Sensor Hardware Initialisierung */
/* -------------------------------------------------------------------------- */
esp_err_t paw3389_init(void) {
    ESP_LOGI(TAG, "Initialisiere PAW3389...");
    
    // GPIO Setup für Chip Select
    gpio_set_direction(HSPI_SS, GPIO_MODE_OUTPUT);
    gpio_set_level(HSPI_SS, 1); // Deselektiert

    // SPI Bus Konfiguration (Carrera-Board nutzt HSPI/SPI2)
    spi_bus_config_t buscfg = {
        .miso_io_num = HSPI_MISO,
        .mosi_io_num = HSPI_MOSI,
        .sclk_io_num = HSPI_SCK,
        .quadwp_io_num = -1, // Nicht genutzt
        .quadhd_io_num = -1, // Nicht genutzt
    };
    
    // SPI Device Konfiguration
    spi_device_interface_config_t devcfg = {
        .clock_speed_hz = 2000000, // 2 MHz (stabil für ADNS/PAW)
        .mode = 3,                 // SPI Mode 3 (CPOL=1, CPHA=1)
        .spics_io_num = -1,        // WICHTIG: Manuelles CS Handling!
        .queue_size = 7,           // Queue für Transaktionen
    };
    
    // Bus und Device initialisieren
    spi_bus_initialize(SPI2_HOST, &buscfg, SPI_DMA_CH_AUTO);
    spi_bus_add_device(SPI2_HOST, &devcfg, &spi_handle);

    // Power-Up Sequenz laut Datenblatt ("performStartup")
    adns_com_end(); // NCS hoch
    adns_com_begin(); // NCS tief
    adns_com_end(); // NCS hoch (Fake Toggle zum Aufwecken)

    // Soft-Reset durchführen
    adns_write_reg(Power_Up_Reset, 0x5a);
    vTaskDelay(pdMS_TO_TICKS(50)); // Warten auf Reset

    // Motion Register lesen um eventuelle Alt-Daten zu löschen
    adns_read_reg(Motion);
    adns_read_reg(Delta_X_L);
    adns_read_reg(Delta_X_H);
    adns_read_reg(Delta_Y_L);
    adns_read_reg(Delta_Y_H);

    // WICHTIG: Ohne Firmware-Upload liefert der Sensor keine Wegdaten!
    adns_upload_firmware();
    vTaskDelay(pdMS_TO_TICKS(10));

    // Endkontrolle: Product ID lesen (Sollte jetzt valid sein)
    uint8_t pid = adns_read_reg(Product_ID);
    if (pid != 0x00 && pid != 0xFF) {
        ESP_LOGI(TAG, "PAW3389 Erfolgreich initialisiert. PID: 0x%02X", pid);
        return ESP_OK;
    }
    
    ESP_LOGE(TAG, "PAW3389 Initialisierung fehlgeschlagen! PID: 0x%02X", pid);
    return ESP_FAIL;
}


/* -------------------------------------------------------------------------- */
/* Hocheffizienter Burst-Read zur Distanzmessung (200Hz stabil) */
/* -------------------------------------------------------------------------- */
void paw3389_read_burst(paw3389_burst_t *data) {
    uint8_t raw[12] = {0};

    // --- START DER KRITISCHEN SEKTION ---
    // Der PAW3389 ist extrem timing-sensitiv beim Burst-Read (t_SRAD_MOTBR).
    // Wenn FreeRTOS hier einen Task-Wechsel macht, wird aus µs ms und die Daten sind korrupt.
    // Wir sperren Interrupts auf diesem Kern für ca. 250µs.
    taskENTER_CRITICAL(&paw3389_mux);

    adns_com_begin();
    
    // 1. Trigger: Schreib-Befehl auf Burst-Register abfeuern (MSB=1)
    spi_transfer(0x50 | 0x80); // Register 0x50, Write-Bit gesetzt -> 0xD0
    spi_transfer(0x00);        // Dummy Daten zum Triggern
    adns_com_end();
    
    // Kurze Pause vor Lese-Befehl laut Datenblatt
    esp_rom_delay_us(20); 

    adns_com_begin();
    // 2. Lese-Befehl senden (MSB=0)
    spi_transfer(0x50); 
    
    // 3. WICHTIGSTE PAUSE: DSP-Verarbeitungszeit (t_SRAD_MOTBR)
    // Der Sensor-DSP braucht Zeit, um die 12 Bytes in den Ausgangspuffer zu schaufeln.
    // Datenblatt sagt min. 150µs, wir nehmen 180µs für absolute Sicherheit.
    esp_rom_delay_us(180); 

    // 4. 12 Bytes am Stück auslesen (Motion, SQ, DX_L, DX_H, DY_L, DY_H, etc.)
    for (int i = 0; i < 12; i++) {
        raw[i] = spi_transfer(0x00);
    }
    adns_com_end();

    // --- ENDE DER KRITISCHEN SEKTION ---
    taskEXIT_CRITICAL(&paw3389_mux);

    // 5. Rohdaten in die Struct mappen (Vorzeichen-Behandlung DX/DY)
    data->motion      = raw[0]; // Motion Status
    data->observation = raw[1]; // Observation
    // DX: raw[3] ist High, raw[2] ist Low. Zusammenfügen zu 16-Bit Signed Integer.
    data->dx          = (int16_t)(((uint16_t)raw[3] << 8) | raw[2]);
    // DY: raw[5] ist High, raw[4] ist Low.
    data->dy          = (int16_t)(((uint16_t)raw[5] << 8) | raw[4]);
    data->squal       = raw[6]; // Surface Quality (sehr wichtig zur Validierung)
    // Shutter: raw[10] High, raw[11] Low.
    data->shutter     = (uint16_t)(((uint16_t)raw[10] << 8) | raw[11]);
}