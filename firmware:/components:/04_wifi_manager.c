#include <string.h>
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "04_wifi_manager.h" // Eigenen Header einbinden

// Globale Variable, um den Verbindungsstatus zu speichern
static bool s_sta_is_connected = false;
static const char *TAG = "WIFI_AP_CARA"; // Log-Tag für WLAN Ausgaben

// WLAN Konfiguration (SoftAP)
#define AP_SSID      "CARA_AGENT_NET" // Name des WLANs
#define AP_PASS      "agent1234"      // Passwort (min. 8 Zeichen)
#define MAX_CONN     4                // Wieviele Geräte gleichzeitig verbinden dürfen

/* -------------------------------------------------------------------------- */
/* WLAN Event Handler: Reagiert auf Verbindungen/Trennungen */
/* -------------------------------------------------------------------------- */
static void wifi_event_handler(void* arg, esp_event_base_t event_base,
                                    int32_t event_id, void* event_data) {
    if (event_id == WIFI_EVENT_AP_STACONNECTED) {
        // Ein Gerät (z.B. Laptop) hat sich erfolgreich verbunden
        s_sta_is_connected = true;
        wifi_event_ap_staconnected_t* event = (wifi_event_ap_staconnected_t*) event_data;
        ESP_LOGI(TAG, "Gerät verbunden! MAC: %02x:%02x:%02x:%02x:%02x:%02x",
                 event->mac[0], event->mac[1], event->mac[2],
                 event->mac[3], event->mac[4], event->mac[5]);
    } else if (event_id == WIFI_EVENT_AP_STADISCONNECTED) {
        // Verbindung zu einem Gerät wurde getrennt
        s_sta_is_connected = false;
        wifi_event_ap_stadisconnected_t* event = (wifi_event_ap_stadisconnected_t*) event_data;
        ESP_LOGI(TAG, "Gerät getrennt! MAC: %02x:%02x:%02x:%02x:%02x:%02x",
                 event->mac[0], event->mac[1], event->mac[2],
                 event->mac[3], event->mac[4], event->mac[5]);
    }
}

/* -------------------------------------------------------------------------- */
/* Getter-Funktion für den Verbindungsstatus */
/* -------------------------------------------------------------------------- */
bool wifi_is_sta_connected(void) {
    return s_sta_is_connected;
}

/* -------------------------------------------------------------------------- */
/* Initialisierung des ESP32 als Access Point (SoftAP) */
/* -------------------------------------------------------------------------- */
void wifi_init_softap(void) {
    ESP_LOGI(TAG, "Initialisiere WiFi AP...");
    
    // 1. Netzwerk-Interface initialisieren
    ESP_ERROR_CHECK(esp_netif_init());
    
    // 2. Default Event Loop erstellen (für WiFi Events)
    // Hinweis: Falls der Loop schon in main.c gestartet wurde, kann das hier Fehler werfen.
    // Wir ignorieren den Rückgabewert hier bewusst, falls er schon existiert.
    esp_event_loop_create_default();
    
    // 3. Standard-Konfiguration für WiFi Access Point erstellen
    esp_netif_create_default_wifi_ap();

    // 4. WiFi Treiber initialisieren
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    // 5. Eigenen Event Handler registrieren
    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT,
                                                        ESP_EVENT_ANY_ID,
                                                        &wifi_event_handler,
                                                        NULL,
                                                        NULL));

    // 6. WiFi Access Point Parameter setzen
    wifi_config_t wifi_config = {
        .ap = {
            .ssid = AP_SSID,
            .ssid_len = strlen(AP_SSID),
            .channel = 1,              // WLAN Kanal 1
            .password = AP_PASS,
            .max_connection = MAX_CONN,
            .authmode = WIFI_AUTH_WPA2_PSK // WPA2 Verschlüsselung
        },
    };

    // Sicherheitscheck: Falls kein Passwort gesetzt ist, WLAN offen lassen
    if (strlen(AP_PASS) == 0) {
        wifi_config.ap.authmode = WIFI_AUTH_OPEN;
    }

    // 7. Modus auf AP setzen, Konfiguration anwenden und WiFi starten
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_AP));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &wifi_config));
    ESP_ERROR_CHECK(esp_wifi_start());

    ESP_LOGI(TAG, "Access Point bereit! SSID: %s Passwort: %s", AP_SSID, AP_PASS);
}

/* -------------------------------------------------------------------------- */
/* Funktion um die eigene MAC-Adresse als String auszulesen */
/* -------------------------------------------------------------------------- */
void wifi_get_own_mac_str(char *mac_str_out) {
    uint8_t mac[6];
    // Wir holen die MAC des Access Point Interfaces (da wir im AP-Modus sind)
    esp_wifi_get_mac(WIFI_IF_AP, mac);
    
    // Formatieren als XX:XX:XX:XX:XX:XX
    sprintf(mac_str_out, "%02X:%02X:%02X:%02X:%02X:%02X",
            mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}