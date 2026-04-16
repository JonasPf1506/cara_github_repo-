#ifndef ADXL345_H
#define ADXL345_H

#include <esp_err.h>

typedef struct {
    float x;
    float y;
    float z;
} adxl_data_t;

/**
 * @brief Initialize ADXL345 accelerometer
 * @return ESP_OK on success, error code otherwise
 */
esp_err_t adxl345_init(void);

/**
 * @brief Read ADXL345 acceleration data
 * @return Sensor reading or error code
 */
adxl_data_t adxl345_read(void);

/**
 * @brief Calibrate ADXL345 by calculating offsets
 * @return ESP_OK on success, error code otherwise
 */
void adxl345_calibrate(void);

/**
 * @brief Write/control ADXL345
 * @param value Control value
 * @return ESP_OK on success, error code otherwise
 */
void adxl345_write(int value);




#endif // ADXL345_H
