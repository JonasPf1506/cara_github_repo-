#include "02_ADXL345.h"
#include "driver/i2c.h"
#include "esp_log.h"

static const char *TAG = "ADXL345"; // Tag für Log-Ausgaben

/* -------------------------------------------------------------------------- */
/* I2C Hardware Konfiguration */
/* -------------------------------------------------------------------------- */
// SCL an GPIO11, SDA an GPIO10 (entspricht Carrera-Board v2)
#define I2C_MASTER_SCL_IO           11    
#define I2C_MASTER_SDA_IO           10   
#define I2C_MASTER_NUM              I2C_NUM_0      // Wir nutzen I2C Port 0
#define I2C_MASTER_FREQ_HZ          400000         // Fast Mode (400kHz)
#define ADXL345_ADDR                0x53           // I2C Adresse (SDO Pin auf Masse)

/* -------------------------------------------------------------------------- */
/* Sensor Register Adressen & Konstanten */
/* -------------------------------------------------------------------------- */
#define ADXL345_REG_DEVID           0x00 // Device ID (sollte 0xE5 sein)
#define ADXL345_REG_BW_RATE         0x2C // Datenrate und Power Mode
#define ADXL345_REG_POWER_CTL       0x2D // Power Control (Sleep, Measure)
#define ADXL345_REG_DATA_FORMAT     0x31 // Datenformat (Range, Resolution)
#define ADXL345_REG_DATAX0          0x32 // Startadresse der Achsdaten (X0, X1, Y0, Y1, Z0, Z1)

// Umrechnung Raw-Werte -> m/s²
// WICHTIG: Da wir "Full Resolution" nutzen, ist die Empfindlichkeit immer 
// konstant bei 3.9mg/LSB, unabhängig vom eingestellten G-Bereich!
#define ADXL345_MG_PER_LSB          0.0039f      // 3.9mg pro LSB
#define GRAVITY_EARTH               9.80665f     // Erdbeschleunigung

/* -------------------------------------------------------------------------- */
/* Globale Variablen für Kalibrierung */
/* -------------------------------------------------------------------------- */
// Werden beim Start berechnet (adxl345_calibrate) und beim Lesen abgezogen
static float offset_x = 0;
static float offset_y = 0;
static float offset_z = 0;

/* -------------------------------------------------------------------------- */
/* Initialisierung des Sensors */
/* -------------------------------------------------------------------------- */
esp_err_t adxl345_init(void) {
    ESP_LOGI(TAG, "Initialisiere ADXL345 am I2C Bus...");
    
    // 1. I2C Master Treiber Konfiguration setzen
    i2c_config_t conf = {
        .mode = I2C_MODE_MASTER,
        .sda_io_num = I2C_MASTER_SDA_IO,
        .scl_io_num = I2C_MASTER_SCL_IO,
        .sda_pullup_en = GPIO_PULLUP_ENABLE, // Interne Pullups aktivieren
        .scl_pullup_en = GPIO_PULLUP_ENABLE,
        .master.clk_speed = I2C_MASTER_FREQ_HZ,
    };
    
    esp_err_t err = i2c_param_config(I2C_MASTER_NUM, &conf);
    if (err != ESP_OK) return err;
    
    // 2. I2C Treiber installieren
    err = i2c_driver_install(I2C_MASTER_NUM, conf.mode, 0, 0, 0);
    if (err != ESP_OK) return err;

    // 3. Sensor aufwecken: Power Control Register -> Measure Mode (Bit 3 setzen)
    uint8_t pwr_buf[] = {ADXL345_REG_POWER_CTL, 0x08}; 
    err = i2c_master_write_to_device(I2C_MASTER_NUM, ADXL345_ADDR, pwr_buf, sizeof(pwr_buf), pdMS_TO_TICKS(1000));
    if (err != ESP_OK) return err;

    // 4. NEU: Datenrate (ODR) auf 200 Hz setzen (Register 0x2C -> Wert 0x0B)
    // Das ist nötig, um die schnelle 5ms Loop in der main.c stabil zu bedienen.
    uint8_t rate_buf[] = {ADXL345_REG_BW_RATE, 0x0B}; 
    err = i2c_master_write_to_device(I2C_MASTER_NUM, ADXL345_ADDR, rate_buf, sizeof(rate_buf), pdMS_TO_TICKS(1000));
    if (err != ESP_OK) return err;

    // 5. NEU: Datenformat einstellen: Full Resolution UND +-16g Messbereich (Register 0x31 -> Wert 0x0B)
    // Bit 3 (FULL_RES) = 1, Bit 1:0 (Range) = 11 (+-16g)
    uint8_t format_buf[] = {ADXL345_REG_DATA_FORMAT, 0x0B}; 
    err = i2c_master_write_to_device(I2C_MASTER_NUM, ADXL345_ADDR, format_buf, sizeof(format_buf), pdMS_TO_TICKS(1000));
    
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "ADXL345 erfolgreich konfiguriert (200Hz ODR, +-16g Range, FullRes activated)!");
    } else {
        ESP_LOGE(TAG, "Fehler bei der Sensor-Konfiguration!");
    }
    
    return err;
}

/* -------------------------------------------------------------------------- */
/* Statische Kalibrierung im Stillstand */
/* -------------------------------------------------------------------------- */
// Nimmt 20 Messwerte auf und berechnet die Offsets, damit das Auto im Stand 0 m/s² liefert.
void adxl345_calibrate(void) {
    int32_t sum_x = 0, sum_y = 0, sum_z = 0;
    const int samples = 20; // Anzahl der Mittelwerte

    ESP_LOGI(TAG, "Starte Kalibrierung... Bitte Auto nicht bewegen!");
    
    for (int i = 0; i < samples; i++) {
        uint8_t reg_addr = ADXL345_REG_DATAX0;
        uint8_t data[6];
        // Burst Read der 6 Datenbytes (X0, X1, Y0, Y1, Z0, Z1)
        i2c_master_write_read_device(I2C_MASTER_NUM, ADXL345_ADDR, &reg_addr, 1, data, 6, pdMS_TO_TICKS(1000));
        
        // Rohwerte als Signed 16-Bit Integer zusammenfügen und aufsummieren
        sum_x += (int16_t)((data[1] << 8) | data[0]);
        sum_y += (int16_t)((data[3] << 8) | data[2]);
        sum_z += (int16_t)((data[5] << 8) | data[4]);

        // Kurze Pause zwischen den Messungen
        vTaskDelay(pdMS_TO_TICKS(20));
    }

    // Mittelwerte berechnen
    offset_x = (float)(sum_x / samples);
    offset_y = (float)(sum_y / samples);
    
    // Z-Achse Sonderbehandlung: 
    // Wir wollen die Erdbeschleunigung im Stillstand NICHT wegkalibrieren, 
    // sondern behalten. Bei FullRes entspricht 1g ca. 256 LSB (1g / 3.9mg/LSB). 
    // Also ziehen wir 1g vom berechneten Durchschnitts-Offset ab.
    offset_z = (float)((sum_z / samples) - 256); 

    ESP_LOGI(TAG, "Kalibrierung beendet. Offsets (LSB): X=%.1f, Y=%.1f, Z=%.1f", offset_x, offset_y, offset_z);
}

/* -------------------------------------------------------------------------- */
/* Daten auslesen und konvertieren */
/* -------------------------------------------------------------------------- */
adxl_data_t adxl345_read(void) {
    uint8_t reg_addr = ADXL345_REG_DATAX0;
    uint8_t data[6];
    adxl_data_t result = {0.0f, 0.0f, 0.0f}; // Default 0g

    // Burst Read der 6 Bytes
    esp_err_t err = i2c_master_write_read_device(I2C_MASTER_NUM, ADXL345_ADDR, &reg_addr, 1, data, 6, pdMS_TO_TICKS(1000));

    if (err == ESP_OK) {
        // 1. WICHTIG: Rohwerte GESTEUERT als SIGNED 16-Bit Integer zusammenfügen.
        // Nur so wird aus der Sensor-Zweierkomplement-Darstellung (z.B. 0xFFFF) 
        // mathematisch korrekt eine negative Zahl (-1).
        int16_t x_raw_signed = (int16_t)((data[1] << 8) | data[0]);
        int16_t y_raw_signed = (int16_t)((data[3] << 8) | data[2]);
        int16_t z_raw_signed = (int16_t)((data[5] << 8) | data[4]);

        // 2. Offsets abziehen, skalieren (LSB -> mg) und in m/s² umwandeln
        result.x = ((float)x_raw_signed - offset_x) * ADXL345_MG_PER_LSB * GRAVITY_EARTH;
        result.y = ((float)y_raw_signed - offset_y) * ADXL345_MG_PER_LSB * GRAVITY_EARTH;
        
        // Z-Achse: Hier ziehen wir am Ende die Erdbeschleunigung (9.8m/s²) ab.
        // Da offset_z so berechnet wurde, dass die Schwerkraft im Rohwert erhalten bleibt, 
        // erhalten wir so 0 m/s² im Stillstand.
        result.z = ((float)z_raw_signed - offset_z) * ADXL345_MG_PER_LSB * GRAVITY_EARTH - 9.8f; 
    } else {
        ESP_LOGE(TAG, "I2C Lese-Fehler beim ADXL345!");
    }
    return result; // Struct mit Beschleunigungen in m/s² zurückgeben
}