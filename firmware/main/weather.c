#include "weather.h"
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/time.h>
#include "cJSON.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "settings.h"
#include "setup_page.h"

#define EVERY  (15 * 60)            // seconds between two fetches
#define RETRY  90                   // after one that failed
#define LONGEST 4096                // the answer is about 1,700 bytes

static const char *TAG = "weather";
static weather_t current = { .temp = UNKNOWN, .high = UNKNOWN, .low = UNKNOWN, .rain = UNKNOWN,
                             .sunrise = 6 * 60 + 30, .sunset = 18 * 60 };
static weather_t fetched;
static volatile enum { REST, BUSY, GOOD, BAD } stage;
static int64_t next_fetch;          // seconds since power-on

const weather_t *weather(void) { return &current; }

sky_t weather_sky(const char *name)
{
    static const char *NAMES[] = { "clear", "partly_cloudy", "cloudy", "fog", "drizzle", "rain", "snow", "storm" };
    for (int i = 0; i < 8; i++)
        if (strcmp(name, NAMES[i]) == 0) return i;
    return SKY_CLOUDY;
}

// ---- Reading the answer ------------------------------------------------

static int number(const cJSON *o, const char *name)
{
    const cJSON *n = cJSON_GetObjectItem(o, name);
    return cJSON_IsNumber(n) ? (int)lround(n->valuedouble) : UNKNOWN;
}

static int minutes_of_day(const cJSON *day, const char *name, int otherwise)
{
    const cJSON *n = cJSON_GetObjectItem(day, name);
    if (!cJSON_IsNumber(n)) return otherwise;
    time_t at = (time_t)n->valuedouble;
    struct tm t;
    localtime_r(&at, &t);
    return t.tm_hour * 60 + t.tm_min;
}

static void read_forecast(const cJSON *o, weather_t *w)
{
    const cJSON *hours = cJSON_GetObjectItem(o, "hours"), *days = cJSON_GetObjectItem(o, "days");
    w->hour_count = w->day_count = 0;
    for (int i = 0; i < 7; i++) {
        const cJSON *hour = cJSON_GetArrayItem(hours, i * 2), *time = cJSON_GetObjectItem(hour, "time");
        int temp = number(hour, "temp");
        if (!cJSON_IsNumber(time) || temp == UNKNOWN) break;
        time_t at = (time_t)time->valuedouble;
        struct tm t;
        localtime_r(&at, &t);
        w->hours[i].hour = t.tm_hour;
        w->hours[i].temp = temp;
        w->hour_count++;
    }
    for (int i = 0; i < 3; i++) {
        const cJSON *day = cJSON_GetArrayItem(days, i + 1);
        const char *date = cJSON_GetStringValue(cJSON_GetObjectItem(day, "date"));
        const char *sky = cJSON_GetStringValue(cJSON_GetObjectItem(day, "sky"));
        struct tm t = { .tm_hour = 12, .tm_isdst = -1 };
        if (!date || !sky || sscanf(date, "%d-%d-%d", &t.tm_year, &t.tm_mon, &t.tm_mday) != 3) break;
        t.tm_year -= 1900;
        t.tm_mon -= 1;
        mktime(&t);                            // works out the day of the week
        w->days[i].weekday = t.tm_wday;
        w->days[i].high = number(day, "high");
        w->days[i].low = number(day, "low");
        w->days[i].sky = weather_sky(sky);
        w->day_count++;
    }
}

static bool read_answer(const char *text, weather_t *w)
{
    cJSON *o = cJSON_Parse(text);
    const cJSON *now = cJSON_GetObjectItem(o, "now"), *updated = cJSON_GetObjectItem(o, "updated");
    const cJSON *today = cJSON_GetArrayItem(cJSON_GetObjectItem(o, "days"), 0);
    bool ok = cJSON_IsObject(now) && cJSON_IsNumber(updated);
    if (ok) {
        const char *sky = cJSON_GetStringValue(cJSON_GetObjectItem(now, "sky"));
        w->updated = (time_t)updated->valuedouble;
        w->sky = weather_sky(sky ? sky : "");
        w->daylight = cJSON_IsTrue(cJSON_GetObjectItem(now, "daylight"));
        w->temp = number(now, "temp");
        w->high = number(today, "high");
        w->low = number(today, "low");
        w->rain = number(today, "rain");
        w->sunrise = minutes_of_day(today, "sunrise", w->sunrise);
        w->sunset = minutes_of_day(today, "sunset", w->sunset);
        read_forecast(o, w);
    }
    cJSON_Delete(o);
    return ok;
}

// ---- Fetching ----------------------------------------------------------

// ws://my-mac.local:8000/ws becomes http://my-mac.local:8000/weather
static bool make_address(char *to, size_t size)
{
    if (!setup_address_ok(settings.server)) return false;
    const char *host = strstr(settings.server, "://");
    if (!host) return false;
    host += 3;
    int n = snprintf(to, size, "%s://%.*s/weather", strncmp(settings.server, "wss:", 4) == 0 ? "https" : "http",
                     (int)strcspn(host, "/"), host);
    return n > 0 && n < size;
}

// Every web server says what time it is: "Date: Wed, 23 Dec 2026 16:06:39 GMT".
// The internet's time servers sometimes take minutes to answer. Until they do, use this.
static esp_err_t on_header(esp_http_client_event_t *e)
{
    static const char MONTHS[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
    if (e->event_id != HTTP_EVENT_ON_HEADER || strcasecmp(e->header_key, "date") != 0) return ESP_OK;
    if (time(NULL) > 1700000000) return ESP_OK;            // we know the time already

    int day, year, hour, minute, second;
    char name[4];
    if (sscanf(e->header_value, "%*[^,], %d %3s %d %d:%d:%d", &day, name, &year, &hour, &minute, &second) != 6) return ESP_OK;
    const char *at = strstr(MONTHS, name);
    if (!at || year < 2024) return ESP_OK;
    int month = (at - MONTHS) / 3 + 1;

    // Days since 1970, counting each year from 1 March so that a leap day comes last
    int y = month > 2 ? year : year - 1, m = month > 2 ? month - 3 : month + 9;
    int64_t days = 365LL * y + y / 4 - y / 100 + y / 400 + (153 * m + 2) / 5 + day - 1 - 719468;
    struct timeval now = { .tv_sec = days * 86400 + hour * 3600 + minute * 60 + second };
    settimeofday(&now, NULL);
    ESP_LOGI(TAG, "Set the clock from the server");
    return ESP_OK;
}

static bool fetch(char *answer)
{
    char address[160], token[140];
    if (!make_address(address, sizeof(address))) return false;
    snprintf(token, sizeof(token), "Bearer %s", settings.token);
    esp_http_client_config_t cfg = {
        .url = address,
        .timeout_ms = 8000,
        .event_handler = on_header,
        .disable_auto_redirect = true,         // never take the token anywhere else
        .crt_bundle_attach = strncmp(address, "https:", 6) == 0 ? esp_crt_bundle_attach : NULL,
    };
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) return false;
    esp_http_client_set_header(client, "Authorization", token);
    int length = 0, status = 0;
    if (esp_http_client_open(client, 0) == ESP_OK && esp_http_client_fetch_headers(client) >= 0) {
        status = esp_http_client_get_status_code(client);
        length = esp_http_client_read_response(client, answer, LONGEST - 1);
    }
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    if (status != 200 || length <= 0) {
        ESP_LOGW(TAG, "No weather (HTTP status %d)", status);
        return false;
    }
    answer[length] = 0;
    return true;
}

// Lives only as long as one fetch. Its scratch memory is in PSRAM, which means
// it must not write to the flash: weather_tick does the saving.
static void fetch_task(void *unused)
{
    char *answer = heap_caps_malloc(LONGEST, MALLOC_CAP_SPIRAM);
    bool ok = answer && fetch(answer) && read_answer(answer, &fetched);
    free(answer);
    stage = ok ? GOOD : BAD;
    vTaskDeleteWithCaps(NULL);
}

// ------------------------------------------------------------------------

typedef struct { int16_t sunrise, sunset; } sun_t;

void weather_init(void)
{
    sun_t sun;
    if (settings_read_blob("sun", &sun, sizeof(sun)) == sizeof(sun)) {
        current.sunrise = sun.sunrise;
        current.sunset = sun.sunset;
    }
}

bool weather_tick(bool may_fetch)
{
    int64_t now = esp_timer_get_time() / 1000000;
    if (stage == GOOD) {
        stage = REST;
        next_fetch = now + EVERY;
        // It moves by a minute a day or less. Flash wears out, so don't save every minute of it.
        if (abs(fetched.sunrise - current.sunrise) > 3 || abs(fetched.sunset - current.sunset) > 3) {
            sun_t sun = { fetched.sunrise, fetched.sunset };
            settings_write_blob("sun", &sun, sizeof(sun));
        }
        current = fetched;
        ESP_LOGI(TAG, "%d degrees, sky %d, sunrise %02d:%02d, sunset %02d:%02d", current.temp, current.sky,
                 current.sunrise / 60, current.sunrise % 60, current.sunset / 60, current.sunset % 60);
        return true;
    }
    if (stage == BAD) {
        stage = REST;
        next_fetch = now + RETRY;
    }
    if (stage == REST && may_fetch && now >= next_fetch) {
        fetched = current;
        stage = BUSY;
        if (xTaskCreatePinnedToCoreWithCaps(fetch_task, "weather", 8192, NULL, 3, NULL, 0, MALLOC_CAP_SPIRAM) != pdPASS)
            stage = BAD;
    }
    return false;
}
