#include "wifi.h"
#include <string.h>
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "settings.h"
#include "state.h"

static const char *TAG = "wifi";
static volatile bool up;
static int failures;
static esp_timer_handle_t retry_timer;

static void retry(void *unused) { esp_wifi_connect(); }

static void on_event(void *unused, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        wifi_event_sta_disconnected_t *e = data;
        up = false;
        // Wait 1, 2, 4, 8, 16 and then 30 seconds between tries
        int wait = failures < 5 ? 1 << failures : 30;
        failures++;
        ESP_LOGW(TAG, "Not connected (reason %d). Trying again in %d s", e->reason, wait);
        esp_timer_stop(retry_timer);
        esp_timer_start_once(retry_timer, wait * 1000000LL);
        state_post(NOTE_WIFI_DOWN, e->reason);
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        up = true;
        failures = 0;
        ESP_LOGI(TAG, "Connected");
        state_post(NOTE_WIFI_UP, 0);
    }
}

static void start(void)
{
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    // We keep the details in our own settings, so the driver needn't save them too
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
}

void wifi_join(void)
{
    start();
    esp_netif_create_default_wifi_sta();
    const esp_timer_create_args_t args = { .callback = retry, .name = "wifi_retry" };
    ESP_ERROR_CHECK(esp_timer_create(&args, &retry_timer));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL));

    wifi_config_t cfg = { 0 };
    // These two fields may be completely full, with no zero at the end
    memcpy(cfg.sta.ssid, settings.wifi_name, strnlen(settings.wifi_name, sizeof(cfg.sta.ssid)));
    memcpy(cfg.sta.password, settings.wifi_password, strnlen(settings.wifi_password, sizeof(cfg.sta.password)));
    cfg.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;      // pick the strongest, not the first
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &cfg));
    ESP_ERROR_CHECK(esp_wifi_start());
    // Dozing between messages saves power but makes replies stutter. We have a plug.
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));

    // Ask the internet for the time, now and every hour
    esp_sntp_config_t clock = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
    ESP_ERROR_CHECK(esp_netif_sntp_init(&clock));
}

bool wifi_is_up(void) { return up; }

void wifi_host(const char *name, const char *password)
{
    start();
    esp_netif_create_default_wifi_ap();
    esp_netif_create_default_wifi_sta();              // only used to look for networks
    wifi_config_t cfg = {
        .ap = { .max_connection = 2, .authmode = WIFI_AUTH_WPA2_PSK, .channel = 6 },
    };
    strlcpy((char *)cfg.ap.ssid, name, sizeof(cfg.ap.ssid));
    strlcpy((char *)cfg.ap.password, password, sizeof(cfg.ap.password));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &cfg));
    ESP_ERROR_CHECK(esp_wifi_start());
}

void wifi_nearby(char *names, size_t size)
{
    names[0] = 0;
    if (esp_wifi_scan_start(NULL, true) != ESP_OK) return;
    static wifi_ap_record_t found[16];
    uint16_t count = 16;
    if (esp_wifi_scan_get_ap_records(&count, found) != ESP_OK) return;
    for (int i = 0; i < count; i++) {
        const char *name = (const char *)found[i].ssid;
        if (strlen(names) + strlen(name) + 2 > size) break;
        strlcat(names, name, size);
        strlcat(names, "\n", size);
    }
}
