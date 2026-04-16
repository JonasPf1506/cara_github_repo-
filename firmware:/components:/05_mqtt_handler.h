#ifndef MQTT_HANDLER_H
#define MQTT_HANDLER_H

#include <esp_err.h>

/**
 * @brief Initialize and connect to MQTT broker
 * @param uri MQTT broker URI
 * @return ESP_OK on success, error code otherwise
 */
esp_err_t mqtt_handler_init(const char *uri);

/**
 * @brief Publish message to MQTT topic
 * @param topic Topic name
 * @param message Message content
 * @return ESP_OK on success, error code otherwise
 */
esp_err_t mqtt_handler_publish(const char *topic, const char *message);

const char* mqtt_handler_get_last_command(void);
void mqtt_handler_clear_last_command(void);

#endif // MQTT_HANDLER_H
