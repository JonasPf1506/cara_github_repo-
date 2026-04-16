#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/uart.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "esp_wifi.h"
#include "esp_now.h"
#include "esp_netif.h"

#define TXD_PIN 3 // Rot (geht direkt an die Bahn)
#define RXD_PIN 4 // Orange (kommt vom Spannungsteiler)
#define UART_PORT UART_NUM_1
#define TRIGGER_PIN 6
#define BUF_SIZE 1024

// ---> HIER DIE MAC-ADRESSE DEINES FAHRZEUG-ESPs EINTRAGEN <---
uint8_t vehicle_mac[] = {0xF0, 0xF5, 0xBD, 0x0A, 0x05, 0x89};

static const char *TAG = "BAHN_ESP";

// --- UART INITIALISIERUNG ---
void init_uart() {
const uart_config_t uart_config = {
.baud_rate = 19200,
.data_bits = UART_DATA_8_BITS,
.parity = UART_PARITY_DISABLE,
.stop_bits = UART_STOP_BITS_1,
.flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
.source_clk = UART_SCLK_DEFAULT,
};
uart_param_config(UART_PORT, &uart_config);
uart_set_pin(UART_PORT, TXD_PIN, RXD_PIN, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
uart_driver_install(UART_PORT, BUF_SIZE * 2, 0, 0, NULL, 0);
}

// Das ist die "Einschreiben"-Bestätigung
void on_esp_now_send(const uint8_t *mac_addr, esp_now_send_status_t status) {
    if (status == ESP_NOW_SEND_SUCCESS) {
        ESP_LOGI(TAG, ">>> ERFOLG: Das Auto hat das Paket physisch empfangen! <<<");
    } else {
        ESP_LOGE(TAG, ">>> FEHLSCHLAG: Paket ging ins Leere (Falscher Kanal / Aus?) <<<");
    }
}

// --- ESP-NOW INITIALISIERUNG ---
// --- ESP-NOW INITIALISIERUNG (Bahn-ESP) ---
void init_esp_now() {
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    ESP_ERROR_CHECK(esp_netif_init());
    
    esp_err_t err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_ERROR_CHECK(err);
    }

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    
    // --- DIE KUGELSICHERE LÖSUNG ---
    // Wir nutzen den AP-Modus, um den Kanal 1 hart und fehlerfrei zu erzwingen
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_AP));
    
    wifi_config_t ap_config = {
        .ap = {
            .channel = 1, // <--- Hier zwingen wir ihn auf Kanal 1
            .max_connection = 4,
        },
    };
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap_config));
    ESP_ERROR_CHECK(esp_wifi_start());

    // ESP-NOW Starten
    ESP_ERROR_CHECK(esp_now_init());
    
    // NEU: Callback registrieren
    esp_now_register_send_cb((esp_now_send_cb_t)on_esp_now_send);

    esp_now_peer_info_t peer_info = {};
    memcpy(peer_info.peer_addr, vehicle_mac, 6);
    peer_info.channel = 1;      
    
    // ---> HIER IST DER MAGISCHE BEFEHL <---
    peer_info.ifidx = WIFI_IF_AP; // Sag ESP-NOW, dass es das AP-Interface nutzen soll!
    
    peer_info.encrypt = false;  
    
    if (esp_now_add_peer(&peer_info) != ESP_OK) {
        ESP_LOGE(TAG, "Fehler beim Hinzufuegen des Fahrzeug-Peers!");
    } else {
        ESP_LOGI(TAG, "Fahrzeug-Peer erfolgreich hinzugefuegt.");
    }
}

// --- HAUPTPROGRAMM ---
void app_main(void) {
ESP_LOGI(TAG, "=== Carrera System startet ===");
init_uart();
init_esp_now();

// In app_main:
gpio_config_t io_conf = {
.pin_bit_mask = (1ULL << TRIGGER_PIN),
.mode = GPIO_MODE_INPUT,
.pull_up_en = GPIO_PULLUP_ENABLE, // Wichtig!
.pull_down_en = GPIO_PULLDOWN_DISABLE,
.intr_type = GPIO_INTR_DISABLE
};
gpio_config(&io_conf);

uint8_t *data = (uint8_t *) malloc(BUF_SIZE);
char payload[64];

ESP_LOGI(TAG, "Warte auf Carrera CU an RX:%d, TX:%d ...", RXD_PIN, TXD_PIN);

// Variablen für den Status und die Entprellung
bool is_measuring = false;
uint32_t last_button_press = 0;

while (1) {
// 1. Wir senden das Abfrage-Signal an die Bahn
uart_write_bytes(UART_PORT, "\"?", 2);

// 2. Auf Antwort warten (Timeout wieder 100ms wie bei dir)
int len = uart_read_bytes(UART_PORT, data, BUF_SIZE - 1, pdMS_TO_TICKS(100));

// ---------------------------------------------------------
// A) MANUELLER AUSLÖSER (BOOT-BUTTON)
// ---------------------------------------------------------
if (gpio_get_level(TRIGGER_PIN) == 0) {
uint32_t now = xTaskGetTickCount() * portTICK_PERIOD_MS;
// 500ms Entprellung
if (now - last_button_press > 500) {
last_button_press = now;
is_measuring = !is_measuring; // Status wechseln

if (is_measuring) {
ESP_LOGI("SYSTEM", ">>> MANUELLER START (Button) <<<");
snprintf(payload, sizeof(payload), "CMD:START");
} else {
ESP_LOGI("SYSTEM", ">>> MANUELLER STOPP (Button) <<<");
snprintf(payload, sizeof(payload), "CMD:STOP");
}

// Sende den Befehl an das Auto
esp_now_send(vehicle_mac, (uint8_t *)payload, strlen(payload) + 1);
}
}

// ---------------------------------------------------------
// B) AUTOMATISCHER AUSLÖSER (BAHN-DATEN)
// ---------------------------------------------------------
if (len > 0) {
data[len] = '\0';

// HIER GEÄNDERT: Wieder ESP_LOGI, damit es immer im Terminal auftaucht!
// ESP_LOGI(TAG, "Bahn meldet: %s", (char*)data);
// (Tipp: Wenn dir das zu sehr spammt, kommentier die Zeile oben aus
// und nutze das ESP_LOGI im Fall 1 unten)

if (data[0] == '?') {
// Fall 1: Normaler Status (Regler/Ampel) -> Doppelpunkt
if (data[1] == ':') {
// Zeige an, dass die normale Kommunikation läuft
ESP_LOGI(TAG, "Status-Paket: %s", (char*)data);
}
// Fall 2: ZIELDURCHFAHRT (Eine Ziffer statt Doppelpunkt)
else if (data[1] >= '1' && data[1] <= '8') {
// WENN AUTO 1 ÜBER DIE ZIELLINIE FÄHRT:
if (data[1] == '1') {
ESP_LOGW("SYSTEM", ">>> SENSOR START/STOP ERKANNT (Bahn) <<<");
is_measuring = !is_measuring;
if (is_measuring) {
snprintf(payload, sizeof(payload), "CMD:START");
} else {
snprintf(payload, sizeof(payload), "CMD:STOP");
}
esp_now_send(vehicle_mac, (uint8_t *)payload, strlen(payload) + 1);
// 1 Sekunde blockieren, damit das Auto beim Überfahren nicht doppelt auslöst
vTaskDelay(pdMS_TO_TICKS(1000));
// Den RX-Buffer leeren, damit keine alten Daten aus der 1-Sekunde-Pause stören
uart_flush_input(UART_PORT);
}
}
}
}
// Konstante Abfrage-Frequenz
vTaskDelay(pdMS_TO_TICKS(100));
}
}
