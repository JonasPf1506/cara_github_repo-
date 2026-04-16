#include "06_led_manager.h"
#include "esp_log.h"
#include "led_strip.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/ledc.h"

static const char *TAG = "LED_MANAGER";
static led_strip_handle_t led_strip = NULL;

#define BLINK_GPIO 8
#define IR_LED_PIN 21 
#define LED_MAX_BRIGHTNESS 255

esp_err_t led_manager_init(void) {
    if (led_strip != NULL) {
        ESP_LOGW(TAG, "LED already initialized");
        return ESP_OK;
    }

    led_strip_config_t strip_config = {
        .strip_gpio_num = BLINK_GPIO,
        .max_leds = 1, // Nur eine LED auf dem Board
    };

    led_strip_rmt_config_t rmt_config = {
        .resolution_hz = 10 * 1000 * 1000, // 10MHz
    };

    esp_err_t ret = led_strip_new_rmt_device(&strip_config, &rmt_config, &led_strip);
    if (ret == ESP_OK) {
        ESP_LOGI(TAG, "LED initialized successfully");
        led_strip_clear(led_strip);
    } else {
        ESP_LOGE(TAG, "Failed to initialize LED: %s", esp_err_to_name(ret));
    }

    return ret;
}

esp_err_t led_set_color(uint8_t red, uint8_t green, uint8_t blue) {
    if (led_strip == NULL) {
        ESP_LOGE(TAG, "LED not initialized");
        return ESP_FAIL;
    }

    esp_err_t ret = led_strip_set_pixel(led_strip, 0, red, green, blue);
    if (ret == ESP_OK) {
        ret = led_strip_refresh(led_strip);
    }

    return ret;
}

esp_err_t led_set_off(void) {
    if (led_strip == NULL) {
        ESP_LOGE(TAG, "LED not initialized");
        return ESP_FAIL;
    }

    return led_strip_clear(led_strip);
}

void led_blink_yellow(uint32_t duration_ms) {
    if (led_strip == NULL) {
        ESP_LOGE(TAG, "LED not initialized");
        return;
    }

    uint32_t blink_interval = 333; // 3Hz = 333ms on/off
    uint32_t end_time = esp_log_timestamp() + duration_ms;

    while (esp_log_timestamp() < end_time) {
        // Gelb einschalten
        led_set_color(LED_MAX_BRIGHTNESS, LED_MAX_BRIGHTNESS, 0);
        vTaskDelay(pdMS_TO_TICKS(blink_interval / 2));

        // Aus
        led_set_off();
        vTaskDelay(pdMS_TO_TICKS(blink_interval / 2));
    }
}


// Funktion, um das Carrera-Signal im Hintergrund zu starten
void start_carrera_ir_spoofing(int car_id) {
    if (car_id < 1 || car_id > 6) car_id = 1; // Fallback auf Auto 1

    // Frequenz berechnen: 15.600 Hz für Auto 1
    uint32_t freq = 15600 / car_id;

    // 1. Hardware-Timer konfigurieren
    ledc_timer_config_t timer_conf = {
        .speed_mode       = LEDC_LOW_SPEED_MODE,
        .duty_resolution  = LEDC_TIMER_8_BIT, // 0 bis 255
        .timer_num        = LEDC_TIMER_1,
        .freq_hz          = freq,
        .clk_cfg          = LEDC_AUTO_CLK
    };
    ledc_timer_config(&timer_conf);

    // 2. Den Pin an den Timer koppeln und Signal starten
    ledc_channel_config_t ch_conf = {
        .gpio_num       = (gpio_num_t)IR_LED_PIN, // Dein neuer Pin!
        .speed_mode     = LEDC_LOW_SPEED_MODE,
        .channel        = LEDC_CHANNEL_1,
        .timer_sel      = LEDC_TIMER_1,
        .intr_type      = LEDC_INTR_DISABLE,
        .duty           = 128, // Exakt 50% Einschaltdauer
        .hpoint         = 0
    };
    ledc_channel_config(&ch_conf);

    printf("IR-Spoofing auf Pin %d gestartet! Auto-ID: %d mit %lu Hz\n", IR_LED_PIN, car_id, freq);
}