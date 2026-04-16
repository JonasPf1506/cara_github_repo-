#ifndef DRV8871_H
#define DRV8871_H

#include <esp_err.h>

/**
 * @brief Initialize DRV8871 motor driver
 * @param frequency_hz PWM frequency in Hz (e.g. 5000 for 5kHz)
 * @return ESP_OK on success, error code otherwise
 */
esp_err_t drv8871_init(int frequency_hz);

/**
 * @brief Read DRV8871 status
 * @return Status reading or error code
 */
int drv8871_read(void);

/**
 * @brief Control DRV8871 motor (PWM speed)
 * @param value Motor speed value (0-100)
 * @return ESP_OK on success, error code otherwise
 */
esp_err_t drv8871_write(int speed_percent, int frequency_hz);

#endif // DRV8871_H
