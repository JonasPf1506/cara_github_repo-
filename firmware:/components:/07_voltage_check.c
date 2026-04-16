#include "07_voltage_check.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_log.h"

static const char *TAG = "VOLT_CHECK"; // Tag für Log-Ausgaben

/* -------------------------------------------------------------------------- */
/* ADC Hardware Konfiguration */
/* -------------------------------------------------------------------------- */
// SCL an GPIO11, SDA an GPIO10 (entspricht Carrera-Board v2)
#define VOLTAGE_ADC_CHANNEL     ADC_CHANNEL_0 
#define VOLTAGE_ADC_UNIT        ADC_UNIT_1

// Handles für ADC Unit, Kalibrierung und den Verbindungsstatus
static adc_oneshot_unit_handle_t adc_handle;
static adc_cali_handle_t cali_handle = NULL;
static bool cali_enabled = false;

/* -------------------------------------------------------------------------- */
/* Initialisierung des ADC für Spannungsüberwachung */
/* -------------------------------------------------------------------------- */
esp_err_t voltage_check_init(void) {
    // 1. ADC Unit Setup
    // Hier legen wir fest, welche ADC-Unit wir nutzen wollen (Wichtig für FreeRTOS Queues)
    adc_oneshot_unit_init_cfg_t init_config = {
        .unit_id = VOLTAGE_ADC_UNIT,
        .ulp_mode = ADC_ULP_MODE_DISABLE, // ULP Modus deaktivieren
    };
    ESP_ERROR_CHECK(adc_oneshot_new_unit(&init_config, &adc_handle));

    // 2. ADC Kanal Konfiguration
    // Hier legen wir fest, welcher Kanal und welche Auflösung wir nutzen wollen
    adc_oneshot_chan_cfg_t config = {
        .bitwidth = ADC_BITWIDTH_DEFAULT, // Standard Auflösung
        .atten = ADC_ATTEN_DB_12, 
    };
    ESP_ERROR_CHECK(adc_oneshot_config_channel(adc_handle, VOLTAGE_ADC_CHANNEL, &config));

    // 3. Kalibrierung einrichten (Korrigierte Struktur für ESP32-C6)
    // Hier legen wir fest, welche ADC-Unit, welcher Kanal und welche Auflösung wir nutzen wollen
    adc_cali_curve_fitting_config_t cali_config = {
        .unit_id = VOLTAGE_ADC_UNIT,
        .chan = VOLTAGE_ADC_CHANNEL,
        .atten = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    
    // Wir prüfen den Erfolg der Kalibrierung direkt
    // Wenn die Kalibrierung erfolgreich war, markieren wir sie als aktiviert
    esp_err_t ret = adc_cali_create_scheme_curve_fitting(&cali_config, &cali_handle);
    if (ret == ESP_OK) {
        cali_enabled = true;
        ESP_LOGI(TAG, "ADC Kalibrierung erfolgreich aktiviert");
    } else {
        ESP_LOGW(TAG, "Kalibrierung nicht verfügbar (Error: %s), nutze Standard", esp_err_to_name(ret));
    }

    return ESP_OK;
}

/* -------------------------------------------------------------------------- */
/* Daten auslesen und konvertieren */
/* -------------------------------------------------------------------------- */
// Holt die aktuelle Spannung am ADC Kanal und konvertiert sie in Millivolt
float get_voltage_v(void) {
    int raw_val = 0;
    int voltage_mv = 0;

    // Wenn das Lesen erfolgreich war, konvertieren wir den Rohwert in Millivolt
    if (adc_oneshot_read(adc_handle, VOLTAGE_ADC_CHANNEL, &raw_val) == ESP_OK) {
        if (cali_enabled) {
            // Umrechnung Rohwert -> Millivolt
            adc_cali_raw_to_voltage(cali_handle, raw_val, &voltage_mv);
            return (float)voltage_mv / 1000.0f;
        } else {
            // Fallback: (Rohwert / 4095) * 3.3V
            return ((float)raw_val / 4095.0f) * 3.3f;
        }
    }
    // Wenn das Lesen fehlgeschlagen ist, geben wir 0V zurück
    return 0.0f;
}