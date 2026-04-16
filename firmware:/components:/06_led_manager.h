#ifndef LED_MANAGER_H
#define LED_MANAGER_H

#include <esp_err.h>

/**
 * @brief Initialize the RGB LED
 * @return ESP_OK on success
 */
esp_err_t led_manager_init(void);

/**
 * @brief Set LED color (RGB values 0-255)
 * @param red Red component (0-255)
 * @param green Green component (0-255)
 * @param blue Blue component (0-255)
 * @return ESP_OK on success
 */
esp_err_t led_set_color(uint8_t red, uint8_t green, uint8_t blue);

/**
 * @brief Turn LED off
 * @return ESP_OK on success
 */
esp_err_t led_set_off(void);

/**
 * @brief Blink LED red (3Hz)
 * @param duration_ms Duration to blink in milliseconds
 */
void led_blink_yellow(uint32_t duration_ms);

void start_carrera_ir_spoofing(int car_id);

#endif // LED_MANAGER_H
