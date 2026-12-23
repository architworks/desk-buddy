#include "settings.h"
#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"

// NVS is a small part of the flash that stores names with values.
// It isn't encrypted: someone holding the board could read it out.
static const char *TAG = "settings";
static nvs_handle_t store;

settings_t settings;

static void read_text(const char *name, char *text, size_t size)
{
    if (nvs_get_str(store, name, text, &size) != ESP_OK) text[0] = 0;
}

void settings_load(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "The saved settings can't be read, starting empty");
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
    ESP_ERROR_CHECK(nvs_open("buddy", NVS_READWRITE, &store));

    read_text("wifi_name", settings.wifi_name, sizeof(settings.wifi_name));
    read_text("wifi_password", settings.wifi_password, sizeof(settings.wifi_password));
    read_text("server", settings.server, sizeof(settings.server));
    read_text("token", settings.token, sizeof(settings.token));
    read_text("clock_rule", settings.clock_rule, sizeof(settings.clock_rule));
    int32_t volume = 60;
    nvs_get_i32(store, "volume", &volume);
    settings.volume = volume;
    int32_t brightness = 100, mic_off = 0, words_only = 0;
    nvs_get_i32(store, "brightness", &brightness);
    nvs_get_i32(store, "mic_off", &mic_off);
    nvs_get_i32(store, "words_only", &words_only);
    settings.brightness = brightness < 10 ? 10 : brightness > 100 ? 100 : brightness;
    settings.mic_off = mic_off;
    settings.words_only = words_only;
}

void settings_save(void)
{
    ESP_ERROR_CHECK(nvs_set_str(store, "wifi_name", settings.wifi_name));
    ESP_ERROR_CHECK(nvs_set_str(store, "wifi_password", settings.wifi_password));
    ESP_ERROR_CHECK(nvs_set_str(store, "server", settings.server));
    ESP_ERROR_CHECK(nvs_set_str(store, "token", settings.token));
    ESP_ERROR_CHECK(nvs_set_str(store, "clock_rule", settings.clock_rule));
    ESP_ERROR_CHECK(nvs_set_i32(store, "volume", settings.volume));
    ESP_ERROR_CHECK(nvs_set_i32(store, "brightness", settings.brightness));
    ESP_ERROR_CHECK(nvs_set_i32(store, "mic_off", settings.mic_off));
    ESP_ERROR_CHECK(nvs_set_i32(store, "words_only", settings.words_only));
    ESP_ERROR_CHECK(nvs_commit(store));
}

bool settings_complete(void)
{
    return settings.wifi_name[0] && settings.server[0] && settings.token[0];
}

size_t settings_read_blob(const char *name, void *data, size_t size)
{
    return nvs_get_blob(store, name, data, &size) == ESP_OK ? size : 0;
}

void settings_write_blob(const char *name, const void *data, size_t size)
{
    esp_err_t err = size ? nvs_set_blob(store, name, data, size) : nvs_erase_key(store, name);
    if (err == ESP_OK) err = nvs_commit(store);
    if (err != ESP_OK && err != ESP_ERR_NVS_NOT_FOUND) ESP_LOGE(TAG, "Couldn't save %s: %s", name, esp_err_to_name(err));
}
