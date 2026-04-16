#include "03_DRV8871.h"
#include "driver/ledc.h"
#include "esp_err.h"
#include "esp_log.h"

static const char *TAG = "DRV8871";

// Pin-Definitionen (Passend für ESP32-C6)
#define MOTOR_IN1_GPIO          3  // PWM Signal
#define MOTOR_IN2_GPIO          2  // Richtung (GND)

// PWM Konfiguration
#define LEDC_TIMER              LEDC_TIMER_0
#define LEDC_MODE               LEDC_LOW_SPEED_MODE
#define LEDC_CHANNEL            LEDC_CHANNEL_0
#define LEDC_DUTY_RES           LEDC_TIMER_10_BIT // Auflösung 0-1023

esp_err_t drv8871_init(int frequency_hz) {
    // 1. Timer konfigurieren
    ledc_timer_config_t ledc_timer = {
        .speed_mode       = LEDC_MODE,
        .timer_num        = LEDC_TIMER,
        .duty_resolution  = LEDC_DUTY_RES,
        .freq_hz          = frequency_hz,
        .clk_cfg          = LEDC_AUTO_CLK
    };
    ESP_ERROR_CHECK(ledc_timer_config(&ledc_timer));

    // 2. Kanal konfigurieren (für IN1)
    ledc_channel_config_t ledc_channel = {
        .speed_mode     = LEDC_MODE,
        .channel        = LEDC_CHANNEL,
        .timer_sel      = LEDC_TIMER,
        .intr_type      = LEDC_INTR_DISABLE,
        .gpio_num       = MOTOR_IN1_GPIO,
        .duty           = 0, // Startet bei 0%
        .hpoint         = 0
    };
    ESP_ERROR_CHECK(ledc_channel_config(&ledc_channel));

    // 3. IN2 als normalen Ausgang für die Richtung (0 = Vorwärts)
    gpio_reset_pin(MOTOR_IN2_GPIO);
    gpio_set_direction(MOTOR_IN2_GPIO, GPIO_MODE_OUTPUT);
    gpio_set_level(MOTOR_IN2_GPIO, 0);

    ESP_LOGI(TAG, "Motor-Treiber DRV8871 mit PWM initialisiert (GPIO %d, %d)", MOTOR_IN1_GPIO, MOTOR_IN2_GPIO);
    return ESP_OK;
}

esp_err_t drv8871_write(int speed_percent, int frequency_hz) {
    // Sicherheit: Prozentwert begrenzen
    if (speed_percent > 100) speed_percent = 100;
    if (speed_percent < 0) speed_percent = 0;

    // Prozent (0-100) in Duty-Cycle (0-1023) umrechnen
    uint32_t duty = (speed_percent * 1023) / 100;

    ESP_ERROR_CHECK(ledc_set_freq(LEDC_MODE, LEDC_TIMER, frequency_hz));
    ESP_ERROR_CHECK(ledc_set_duty(LEDC_MODE, LEDC_CHANNEL, duty));
    ESP_ERROR_CHECK(ledc_update_duty(LEDC_MODE, LEDC_CHANNEL));

    ESP_LOGD(TAG, "Motor Speed gesetzt auf %d%% (Duty: %lu)", speed_percent, duty);
    return ESP_OK;
}

int drv8871_read(void) {
    // Gibt aktuell gesetzten Duty-Cycle zurück
    return (int)ledc_get_duty(LEDC_MODE, LEDC_CHANNEL);
}
