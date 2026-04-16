#include <stdio.h>
#include <string.h>
#include "nvs_flash.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "driver/gpio.h"
#include "esp_intr_alloc.h"
#include "esp_adc/adc_oneshot.h"
#include "driver/spi_master.h"
#include "driver/gpio.h"
#include "esp_now.h"      // Für ESP-NOW Steuerung
#include "esp_wifi.h"     // WiFi Basis für ESP-NOW
#include "esp_netif.h"    // Netzwerk-Interface

/* -------------------------------------------------------------------------- */
/* Eigene Projekt-Header */
/* -------------------------------------------------------------------------- */

#include "01_PAW3389.h"     // Optischer Maus-Sensor
#include "02_ADXL345.h"     // Beschleunigungssensor
#include "03_DRV8871.h"     // Motor-Treiber
#include "04_wifi_manager.h"// WLAN Setup (SoftAP)
#include "05_mqtt_handler.h"// MQTT Kommunikation
#include "06_led_manager.h" // LED Status Anzeigen
#include "07_voltage_check.h"// Spannungsüberwachung

static const char *TAG = "MAIN"; // Tag für Log-Ausgaben

/* -------------------------------------------------------------------------- */
/* FreeRTOS Objekte & State Machine Definitions */
/* -------------------------------------------------------------------------- */

// Handles für Queues und Semaphoren
QueueHandle_t motorQueue;
QueueHandle_t sensorDataQueue; // Hier landen die rohen Sensor-Daten
SemaphoreHandle_t sensorIrqSemaphore;

// Struktur für ein Sensor-Datenpaket
typedef struct {
    int x_pos;        // Aus PAW3389 (mm)
    int y_pos;        // Aus PAW3389 (ticks lateral)
    int squal;       // Surface Quality
    int shutter;      // Shutter Speed
    float x_accel;    // Aus ADXL345 (Lateral)
    float y_accel;    // Aus ADXL345 (Längs)
    float z_accel;    // Aus ADXL345 (Vertikal)
} sensor_data_t;

// Zustände für den Messablauf
typedef enum {
    STATE_IDLE,               // Wartet auf Start-Befehl
    STATE_START_READY,        // Auto ist scharfgeschaltet, wartet auf optischen Trigger
    STATE_DRIVING_MEASURING,  // Auto fährt, Daten werden erfasst
    STATE_STOPPING,           // Auto bremst, Restdaten werden gesendet
    STATE_POWER_FAIL          // Stromversorgung weg, wir leben vom Kondensator
} mess_state_t;

// Globale Variablen für den Kondensator-Test (müssen global sein für State-Wechsel)
unsigned long powerLossStartTime = 0;
unsigned long lastCapTestSend = 0;

// Start-Zustand setzen
mess_state_t aktuellerStatus = STATE_IDLE;

// Konfiguration für Fahrt & Motor
int MEASUREMENT_SPEED = 60; // Standardgeschwindigkeit für die Messfahrt (0-100%)
#define KICKSTART_SPEED 100       // Vollgas zum Anfahren
#define KICKSTART_DURATION_MS 100 // Kickstart-Dauer
int PWM_FREQUENCY = 5000; // PWM Frequenz für den Motor

// MQTT Konfiguration
#define BATCH_SIZE 40 // Wieviele Sensor-Pakete wir in einer MQTT-Nachricht bündeln
#define LED_PIN 15    // Status LED

// ADC Konfiguration (wird hier nicht direkt genutzt, evtl. Altlast?)
adc_oneshot_unit_handle_t adc1_handle;

// Variablen für Wegstrecke
static int32_t gesamt_counts_x = 0; // Totale Ticks in X
float dynamic_mm_per_count = 0.148f; // Umrechnungsfaktor (wird in app_main berechnet)

// Puffer für den letzten ESP-NOW Befehl (CMD:START, CMD:STOP etc.)
char last_espnow_cmd[32] = "";

/* -------------------------------------------------------------------------- */
/* ESP-NOW Callback: Wird bei Paket-Empfang ausgelöst */
/* -------------------------------------------------------------------------- */
void on_esp_now_receive(const esp_now_recv_info_t *esp_now_info, const uint8_t *data, int data_len) {
    // Sicheres Kopieren des empfangenen Strings in die globale Variable
    int copy_len = data_len < sizeof(last_espnow_cmd) ? data_len : sizeof(last_espnow_cmd) - 1;
    memcpy(last_espnow_cmd, data, copy_len);
    last_espnow_cmd[copy_len] = '\0'; // Null-Terminator setzen
    
    ESP_LOGI(TAG, "ESP-NOW Befehl empfangen: %s", last_espnow_cmd);
}

/* -------------------------------------------------------------------------- */
/* FreeRTOS Tasks */
/* -------------------------------------------------------------------------- */

// Task: Holt Daten aus der sensorDataQueue, bündelt sie und sendet per MQTT
void mqtt_task(void *pvParameters) {
    sensor_data_t data_item;
    sensor_data_t batch[BATCH_SIZE];
    int count = 0;

    while(1) {
        // Versuche Daten aus der Queue zu holen (Timeout 50ms)
        if (xQueueReceive(sensorDataQueue, &data_item, pdMS_TO_TICKS(50)) == pdTRUE) {
            batch[count] = data_item;
            count++;
        }

        // Wenn Batch voll ODER Timeout (uxQueueMessagesWaiting liefert 0)
        if (count > 0 && (count == BATCH_SIZE || uxQueueMessagesWaiting(sensorDataQueue) == 0)) {
            // Riesigen JSON-artigen String bauen (DATA: ...)
            char payload[12000] = "DATA:\n"; 
            for (int i = 0; i < count; i++) {
                char buffer[128];
                snprintf(buffer, sizeof(buffer), "X:%d,Y:%d,SQ:%d,SH:%d,AX:%.1f,AY:%.1f; \n",
                    batch[i].x_pos, batch[i].y_pos, batch[i].squal, batch[i].shutter,
                    batch[i].x_accel, batch[i].y_accel);
                strcat(payload, buffer); // Einzeldaten an Payload anhängen
            }
            // Batch per MQTT veröffentlichen
            mqtt_handler_publish("cara/sensors", payload);
            count = 0; // Batch-Zähler zurücksetzen
        }
        
        // Atempause für die CPU, falls nichts in der Queue war
        if (count == 0) {
            vTaskDelay(pdMS_TO_TICKS(10)); 
        }
    }
}

// Task: Steuert den Haupt-Ablauf, State Machine, Motor und Sensoren
void messablauf_task(void *pvParameters) {
    while(1) {
        // Letzten Befehl vom Laptop holen
        const char* mqtt_cmd = mqtt_handler_get_last_command();
        
        // State Machine
        switch(aktuellerStatus) {

            case STATE_IDLE: {
                // Im Idle-Zustand prüfen wir auf Konfigurations- oder Start-Befehle
                if (mqtt_cmd != NULL) {
                    
                    // 1. Befehl: Geschwindigkeit setzen ("speed:XX")
                    if (strncmp(mqtt_cmd, "speed:", 6) == 0) {
                        int neue_geschwindigkeit = atoi(mqtt_cmd + 6); 
                        
                        if (neue_geschwindigkeit >= 0 && neue_geschwindigkeit <= 100) {
                            MEASUREMENT_SPEED = neue_geschwindigkeit; // Globale Variable setzen
                            char msg[64];
                            snprintf(msg, sizeof(msg), "STATUS: Speed erfolgreich auf %d%% gesetzt.", MEASUREMENT_SPEED);
                            mqtt_handler_publish("cara/status", msg);
                        } else {
                            mqtt_handler_publish("cara/status", "ERROR: Speed muss zwischen 0 und 100 liegen!");
                        }
                        mqtt_handler_clear_last_command();
                    }

                    // 2. Befehl: PWM Frequenz setzen ("pwm_freq:XXXX")
                    else if (strncmp(mqtt_cmd, "pwm_freq:", 9) == 0) {
                        int neue_frequenz = atoi(mqtt_cmd + 9);
                        if (neue_frequenz > 0 && neue_frequenz <= 20000) {
                            PWM_FREQUENCY = neue_frequenz; // Globale Variable setzen
                            char msg[64];
                            snprintf(msg, sizeof(msg), "STATUS: PWM Frequenz auf %d Hz gesetzt.", PWM_FREQUENCY);
                            mqtt_handler_publish("cara/status", msg);
                        } else {
                            mqtt_handler_publish("cara/status", "ERROR: PWM Frequenz muss zwischen 1 und 20000 Hz liegen!");
                        }
                        mqtt_handler_clear_last_command();
                    }

                    // 3. Befehl: Aktuelle Frequenz abfragen
                    else if (strcmp(mqtt_cmd, "get_freq") == 0) {
                        char msg[64];
                        snprintf(msg, sizeof(msg), "INFO: Aktuelle PWM Frequenz ist %d Hz", PWM_FREQUENCY);
                        mqtt_handler_publish("cara/status", msg);
                        mqtt_handler_clear_last_command();
                    }

                    // 4. Befehl: Aktuelle Geschwindigkeit abfragen
                    else if (strcmp(mqtt_cmd, "get_speed") == 0) {
                        char msg[64];
                        snprintf(msg, sizeof(msg), "INFO: Aktuelle Messgeschwindigkeit ist %d%%", MEASUREMENT_SPEED);
                        mqtt_handler_publish("cara/status", msg);
                        mqtt_handler_clear_last_command();
                    }

                    // 5. Befehl: Start-Sequenz auslösen
                    else if (strcmp(mqtt_cmd, "start") == 0) {
                        // Sicherheitscheck: Bahnspannung da? (min 2.0V am Cap gemessen)
                        if (get_voltage_v() > 2.0f) {
                            mqtt_handler_publish("cara/status", "STATUS: Bahnspannung OK. Starte Motor.");
                            
                            char voltage_msg[64];
                            sprintf(voltage_msg, "Spannung bei Start: %.2f V", get_voltage_v());
                            mqtt_handler_publish("cara/status", voltage_msg);

                            // --- KICKSTART: Vollgas zum Losreißen ---
                            drv8871_write(KICKSTART_SPEED, PWM_FREQUENCY); 
                            vTaskDelay(pdMS_TO_TICKS(KICKSTART_DURATION_MS)); // Kurz Vollgas
                            
                            // --- Dann auf Messgeschwindigkeit zurückschalten ---
                            drv8871_write(MEASUREMENT_SPEED, PWM_FREQUENCY);
                            
                            // Zum nächsten State wechseln: Scharfschalten
                            aktuellerStatus = STATE_START_READY;

                        } else {
                            mqtt_handler_publish("cara/status", "ALARM: Spannung zu niedrig fuer Start!");
                        }
                        mqtt_handler_clear_last_command();
                    }
                } 

                vTaskDelay(pdMS_TO_TICKS(50)); 
                break;
            }

            case STATE_START_READY: {
                // Scharfgeschaltet, wir warten auf den ESP-NOW Trigger vom Lichtschranken-Controller
                if (strcmp(last_espnow_cmd, "CMD:START") == 0) {
                    mqtt_handler_publish("cara/status", "STATUS: Trigger erhalten. Starte Messung.");
                    last_espnow_cmd[0] = '\0'; // Befehl löschen

                    // Wegstrecke nullen
                    gesamt_counts_x = 0;
                    // Messfahrt-Loop starten
                    aktuellerStatus = STATE_DRIVING_MEASURING;
                }
                // Manuelles Stoppen über MQTT möglich
                else if (mqtt_cmd != NULL && strcmp(mqtt_cmd, "stop") == 0){
                    mqtt_handler_publish("cara/status", "Manuell auf stop gesetzt");
                    aktuellerStatus = STATE_STOPPING;
                    mqtt_handler_clear_last_command();
                }
                // Sicherheitscheck: Spannung weg?
                else if (get_voltage_v() < 1.0f) {
                    mqtt_handler_publish("cara/status", "ALARM: Betriebsspannung im Ready-State abgefallen!");
                    aktuellerStatus = STATE_STOPPING;
                }
                
                // CPU Atempause
                vTaskDelay(pdMS_TO_TICKS(30));
                break;
            }

            case STATE_DRIVING_MEASURING: {
                // Das ist der Mess-Loop während der Fahrt.

                // 1. WICHTIGSTE PRIO: Kondensator-Test Prüfung
                // Wenn die Schiene weg ist, fällt die Spannung sofort (voltage_check liefert V)
                if (get_voltage_v() < 1.0f) {
                    // Motor sofort aus, Strom sparen
                    drv8871_write(0, PWM_FREQUENCY); 
                    
                    // Start-Zeitpunkt festhalten
                    powerLossStartTime = xTaskGetTickCount() * portTICK_PERIOD_MS;
                    lastCapTestSend = powerLossStartTime;
                    
                    mqtt_handler_publish("cara/power", "CAP_TEST: Strom weg! Leben vom Kondensator.");
                    
                    // In den Überlebens-Modus wechseln, hier abbrechen
                    aktuellerStatus = STATE_POWER_FAIL;
                    break; 
                }

                // 2. Normaler Sensor-Ablauf: Burst-Read PAW3389, Read ADXL345
                paw3389_burst_t opt_raw;
                paw3389_read_burst(&opt_raw);
                adxl_data_t accel_vector = adxl345_read();

                // Nur X-Achse Wegstrecke integrieren (PAW3389 Vorzeichen korrigieren)
                // Filter: dx > 3 ticks, Rauschen ignorieren
                if (opt_raw.dx > 3 || opt_raw.dx < -3) {
                    gesamt_counts_x -= opt_raw.dx;
                }

                // Umrechnen der totalen Ticks in gefahrene Millimeter
                float gefahrene_mm = (float)gesamt_counts_x * dynamic_mm_per_count;

                // Datenpaket packen
                sensor_data_t data = {
                    .x_pos = (int)gefahrene_mm, 
                    .y_pos = opt_raw.dy,
                    .squal = opt_raw.squal,
                    .shutter = opt_raw.shutter,
                    .x_accel = accel_vector.x, // Querbeschleunigung
                    .y_accel = accel_vector.y, // Längsbeschleunigung
                    .z_accel = accel_vector.z  // Vertikal
                };
                // Paket in die Queue werfen (mqtt_task holt es ab)
                xQueueSend(sensorDataQueue, &data, 0);

                // Manuelles Stoppen über MQTT
                if (mqtt_cmd != NULL && strcmp(mqtt_cmd, "stop") == 0){
                    mqtt_handler_publish("cara/status", "Manuell gestoppt");
                    aktuellerStatus = STATE_STOPPING;
                    mqtt_handler_clear_last_command();
                }
                // Normales Stoppen über ESP-NOW Trigger (Rundenende)
                if  (strcmp(last_espnow_cmd, "CMD:STOP") == 0) {
                    mqtt_handler_publish("cara/status", "Ablauf Erfolgreich beendet (Trigger)");
                    aktuellerStatus = STATE_STOPPING;
                    last_espnow_cmd[0] = '\0';
                }

                // WICHTIG: I2C Sensoren brauchen min. 5ms Pause für stabile 200Hz ODR
                vTaskDelay(pdMS_TO_TICKS(5));
                break;
            }

            // --- NEUER ZUSTAND: Der Überlebenskampf ---
            case STATE_POWER_FAIL: {
                // In diesem Zustand machen wir nichts anderes mehr, als zu funken
                unsigned long currentTime = xTaskGetTickCount() * portTICK_PERIOD_MS;
                
                // Im 20ms Takt ein Status-Update rausdrücken (Topic: cara/power)
                if (currentTime - lastCapTestSend >= 20) {
                    lastCapTestSend = currentTime;
                    unsigned long timeAliveMs = currentTime - powerLossStartTime;
                    
                    char msg[64];
                    // Nachricht: "ALIVE: XXX ms | V: Y.YYV"
                    snprintf(msg, sizeof(msg), "ALIVE: %lu ms | V: %.2f", timeAliveMs, get_voltage_v());
                    mqtt_handler_publish("cara/power", msg);
                }
                
                // Ganz kurze Pause, um WLAN-Task (Core 1) nicht zu blockieren
                vTaskDelay(pdMS_TO_TICKS(5));
                break;
            }

            case STATE_STOPPING: {
                // Bremszustand
                drv8871_write(0, PWM_FREQUENCY); // Motor sofort aus
    
                // Warten, bis der MQTT-Task die Queue komplett leergearbeitet hat
                while (uxQueueMessagesWaiting(sensorDataQueue) > 0) {
                    mqtt_handler_publish("cara/status", "STATUS: Sende Restdaten...");
                    vTaskDelay(pdMS_TO_TICKS(100)); // Alle 100ms prüfen
                }
    
                // Erst JETZT, wenn alles weg ist, die Erfolgsmeldung
                mqtt_handler_publish("cara/status", "Ablauf Erfolgreich beendet - Alle Daten übertragen");
    
                // Zurück in den Idle, bereit für die nächste Fahrt
                aktuellerStatus = STATE_IDLE;
                break;
            }
        }
    }
}

/* -------------------------------------------------------------------------- */
/* app_main: Eintrittspunkt des Programms */
/* -------------------------------------------------------------------------- */

void app_main(void) {
    // 1. Initialisierung: sensorDataQueue erstellen (Puffer für ca. 10 Sekunden)
    sensorDataQueue = xQueueCreate(2000, sizeof(sensor_data_t));

    // Atempause zum Booten
    vTaskDelay(pdMS_TO_TICKS(2000));
    ESP_LOGI(TAG, "CARA System bootet...");

    // LED initialisieren
    gpio_reset_pin(LED_PIN);
    gpio_set_direction(LED_PIN, GPIO_MODE_OUTPUT);
    gpio_set_level(LED_PIN, 0); // Aus

    // 2. PAW3389 Maus-Sensor initialisieren
    bool sensor_ok = false;
    if (paw3389_init() == ESP_OK) {
        ESP_LOGI(TAG, "PAW3389 Initialisierung erfolgreich!");
        sensor_ok = true;
    } else {
        ESP_LOGE(TAG, "PAW3389 Initialisierung fehlgeschlagen!");
    }

    // 3. NVS Flash initialisieren (für WLAN Settings)
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    // 4. LED Manager initialisieren
    ESP_ERROR_CHECK(led_manager_init());
    
    // --- WICHTIG: WLAN Setup als SoftAP (Der wifi_manager macht wifi_init_softap) ---
    // Der ESP32 baut das WLAN 'CARA_AGENT_NET' auf.
    wifi_init_softap();
    ESP_LOGI(TAG, "Access Point gestartet. Warte auf Laptop...");

    // Blinken, solange wir auf den Laptop warten (wifi_is_sta_connected liefert TRUE)
    int blink_state = 0;
    while (!wifi_is_sta_connected()) {
        blink_state = !blink_state;
        gpio_set_level(LED_PIN, blink_state);
        vTaskDelay(pdMS_TO_TICKS(300)); 
    }

    ESP_LOGI(TAG, "Laptop verbunden!");
    gpio_set_level(LED_PIN, 1); // LED anlassen
    vTaskDelay(pdMS_TO_TICKS(2000));
    
    // --- NEU: ESP-NOW Starten (Nachdem WLAN läuft!) ---
    // Wir registrieren den Callback, um Trigger-Signale zu empfangen
    if (esp_now_init() == ESP_OK) {
        ESP_LOGI(TAG, "ESP-NOW erfolgreich initialisiert!");
        esp_now_register_recv_cb(on_esp_now_receive);
    } else {
        ESP_LOGE(TAG, "ESP-NOW Initialisierung fehlgeschlagen!");
    }
    // --------------------------------------------------

    // 5. MQTT Verbindung zum Laptop aufbauen (Laptop ist 192.168.4.2)
    if (mqtt_handler_init("mqtt://192.168.4.2:1883") != ESP_OK) {
        ESP_LOGE(TAG, "MQTT Fehler - Läuft Mosquitto am Laptop?");
    } else {
        ESP_LOGI(TAG, "MQTT Verbindung zum Laptop steht!");
    }

    // Erste Status-Meldung funken
    mqtt_handler_publish("cara/status", "DEBUG: System bootet...");

    // Eigene MAC-Adresse als Identität funken
    char my_mac[20];
    wifi_get_own_mac_str(my_mac);
    mqtt_handler_publish("carrera/car/identity", my_mac);

    // 6. ADXL345 initialisieren
    if (adxl345_init() != ESP_OK) {
        mqtt_handler_publish("cara/status","ERROR: ADXL345 fehlgeschlagen");
    } else {
        mqtt_handler_publish("cara/status","OK: ADXL345 bereit");
    }

    // 7. PAW3389 PID prüfen und bestätigen
    if (sensor_ok == true) {
        uint8_t pid = adns_read_reg(0x00);
        char buf[64];
        snprintf(buf, sizeof(buf), "OK: PAW3389 bereit. PID: 0x%02X", pid);
        mqtt_handler_publish("cara/status", buf);
    }

    // 8. PAW3389 CPI berechnen: Multiplier lesen (Reg 4F/4E) -> aktuelle_cpi = M*50 -> dynamic_mm = 25.4/cpi
    uint16_t multiplier = (uint16_t)(adns_read_reg(0x4F) << 8) | adns_read_reg(0x4E);
    uint32_t aktuelle_cpi = multiplier * 50;
    dynamic_mm_per_count = 25.4f / (float)aktuelle_cpi;

    // Kalibrierungs-Info funken
    char info_msg[128];
    snprintf(info_msg, sizeof(info_msg), "CALIB: CPI=%lu | Factor=%.6f mm/tick", aktuelle_cpi, dynamic_mm_per_count);
    mqtt_handler_publish("cara/status", info_msg);
    mqtt_handler_publish("cara/status","INFO: ADXL345 kalibriert");

    // 9. DRV8871 Motortreiber initialisieren
    if (drv8871_init(PWM_FREQUENCY) != ESP_OK) {
        mqtt_handler_publish("cara/status","ERROR: DRV8871 fehlgeschlagen");
    } else {
        mqtt_handler_publish("cara/status","OK: DRV8871 bereit");
    }

    // 10. Spannungsüberwachung initialisieren
    if (voltage_check_init() != ESP_OK) {
        mqtt_handler_publish("cara/status", "ERROR: Voltage Check Init fehlgeschlagen");
    } else {
        mqtt_handler_publish("cara/status", "OK: Voltage Check bereit");
    }

    // Finales Bereit-Signal
    mqtt_handler_publish("cara/status", "STATUS: Alle Systeme bereit. Warte auf 'start'.");

    // IR-Spoofing starten (Fake Carrera Protokoll ID 1)
    start_carrera_ir_spoofing(1); 

    // 11. Tasks starten
    // messablauf_task auf Core 0, Prio 20 (hoch)
    xTaskCreate(messablauf_task, "Sensor Task", 4096, NULL, 20, NULL);
    // mqtt_task auf Core 1 (implicit), Prio 10 (niedriger)
    xTaskCreate(mqtt_task, "MQTT Task", 16384, NULL, 10, NULL);
}