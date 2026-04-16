#include "05_mqtt_handler.h"
#include "esp_log.h"
#include "mqtt_client.h"

static const char *TAG = "MQTT_HANDLER"; // Tag für Log-Ausgaben
static esp_mqtt_client_handle_t client = NULL; // Globales Handle, damit ich überall auf den MQTT-Client zugreifen kann

// --- Puffer für das Polling ---
static char last_command[32] = {0}; // Puffer für den letzten Befehl, der per MQTT reingekommen ist
static bool command_available = false; // Flag, ob ein neuer Befehl im Puffer liegt

/* -------------------------------------------------------------------------- */
/* Hilfsfunktion: Speichert reinkommende MQTT-Daten sicher im Befehlspuffer */
/* -------------------------------------------------------------------------- */
static void store_incoming_data(const char *data, int len) {
    // Prüfen, ob die Nachricht überhaupt in den Puffer passt
    if (len < sizeof(last_command)) {
        // Daten in den Puffer kopieren
        memcpy(last_command, data, len);
        last_command[len] = '\0'; // Wichtig für strcmp in der main!
        command_available = true; // Markieren, dass ein neuer Befehl da ist
        ESP_LOGI(TAG, "Befehl gepuffert: %s", last_command);
    } else {
        ESP_LOGW(TAG, "Empfangene Nachricht zu lang für Puffer!");
    }
}

/* -------------------------------------------------------------------------- */
/* Funktion, um den letzten empfangenen Befehl abzurufen (Polling für die main) */
/* -------------------------------------------------------------------------- */
const char* mqtt_handler_get_last_command(void) {
    // Wenn ein Befehl da ist, gib ihn zurück
    if (command_available) {
        return last_command;
    }
    // Sonst gib NULL zurück (kein neuer Befehl)
    return NULL;
}

/* -------------------------------------------------------------------------- */
/* Funktion, um den Befehlspuffer zu leeren, nachdem der Befehl verarbeitet wurde */
/* -------------------------------------------------------------------------- */
void mqtt_handler_clear_last_command(void) {
    command_available = false; // Flag zurücksetzen
    memset(last_command, 0, sizeof(last_command)); // Puffer komplett mit Nullen füllen
}

/* -------------------------------------------------------------------------- */
/* Der MQTT Event Handler: Reagiert auf Ereignisse während der MQTT-Kommunikation */
/* -------------------------------------------------------------------------- */
static void mqtt_event_handler(void *handler_args, esp_event_base_t base, int32_t event_id, void *event_data) {
    // Cast der Event-Daten in die spezifische MQTT-Struktur
    esp_mqtt_event_handle_t event = event_data;
    
    // Prüfung, welches Ereignis gerade eingetreten ist
    switch (event->event_id) {
        case MQTT_EVENT_CONNECTED:
            // Verbindung zum Broker (z.B. Mosquitto auf dem Laptop) erfolgreich
            ESP_LOGI(TAG, "MQTT verbunden!");
            // Topic 'cara/command' abonnieren, um Befehle zu empfangen
            esp_mqtt_client_subscribe(client, "cara/command", 0);
            ESP_LOGI(TAG, "Topic 'cara/command' abonniert");
            break;
        case MQTT_EVENT_DATA:
            // Wenn Daten auf einem abonnierten Topic reinkommen
            store_incoming_data(event->data, event->data_len); // Daten sicher im Puffer speichern
            break;
        case MQTT_EVENT_DISCONNECTED:
            // Verbindung zum Broker getrennt
            ESP_LOGI(TAG, "MQTT getrennt");
            break;
        case MQTT_EVENT_PUBLISHED:
            // Bestätigung, dass eine Nachricht erfolgreich gesendet wurde (QoS 1)
            ESP_LOGI(TAG, "MQTT Nachricht veröffentlicht (msg_id=%d)", event->msg_id);
            break;
        case MQTT_EVENT_ERROR:
            // Interner Fehler im MQTT-Client (z.B. Netzwerk weg)
            ESP_LOGE(TAG, "MQTT Fehler");
            break;
        default:
            break;
    }
}

/* -------------------------------------------------------------------------- */
/* Initialisiert und startet den MQTT-Client */
/* -------------------------------------------------------------------------- */
esp_err_t mqtt_handler_init(const char *uri) {
    // Verhindert, dass der Client mehrfach initialisiert wird
    if (client != NULL) {
        ESP_LOGW(TAG, "MQTT Client bereits initialisiert");
        return ESP_OK; // Alles okay, Client läuft schon
    }

    ESP_LOGI(TAG, "Initialisiere MQTT Client mit URI: %s", uri);

    // Konfiguration der Broker-Adresse (z.B. "mqtt://192.168.4.2")
    const esp_mqtt_client_config_t mqtt_cfg = {
        .broker.address.uri = uri,
    };

    // Client-Objekt mit der Konfiguration erstellen
    client = esp_mqtt_client_init(&mqtt_cfg);
    if (client == NULL) {
        // Prüfen, ob das Erstellen geklappt hat
        ESP_LOGE(TAG, "Fehler beim Erstellen des MQTT Clients");
        return ESP_FAIL; // Fehler beim Erstellen
    }

    // Event Handler registrieren, um über Statusänderungen informiert zu werden
    esp_mqtt_client_register_event(client, ESP_EVENT_ANY_ID, mqtt_event_handler, client);
    
    // Hintergrund-Thread für MQTT starten (Verbindungsaufbau beginnt)
    esp_err_t ret = esp_mqtt_client_start(client);
    if (ret != ESP_OK) {
        // Prüfen, ob der Start geklappt hat
        ESP_LOGE(TAG, "Fehler beim Starten des MQTT Clients");
        return ret; // Fehler beim Start
    }

    ESP_LOGI(TAG, "MQTT Client gestartet");
    return ESP_OK;
}

/* -------------------------------------------------------------------------- */
/* Funktion, um Nachrichten an ein bestimmtes Topic zu senden */
/* -------------------------------------------------------------------------- */
esp_err_t mqtt_handler_publish(const char *topic, const char *message) {
    // Sicherheitscheck: Ist der Client überhaupt bereit?
    if (client == NULL) {
        ESP_LOGE(TAG, "MQTT Client nicht initialisiert");
        return ESP_FAIL;
    }

    // Sicherheitscheck: Topic und Nachricht dürfen nicht NULL sein
    if (topic == NULL || message == NULL) {
        ESP_LOGE(TAG, "Topic oder Nachricht ist NULL");
        return ESP_FAIL;
    }

    // Nachricht veröffentlichen. Parameter: 0=Auto-Länge, 1=QoS-Level (Zustellgarantie), 0=Retain-Flag
    int msg_id = esp_mqtt_client_publish(client, topic, message, 0, 1, 0);
    
    // Wenn msg_id negativ ist, gab es einen Fehler beim Einreihen der Nachricht
    if (msg_id < 0) {
        ESP_LOGE(TAG, "Fehler beim Veröffentlichen zu '%s'", topic);
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "Nachricht veröffentlicht zu '%s': %s (msg_id=%d)", topic, message, msg_id);
    return ESP_OK;
}