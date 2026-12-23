#include "link.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_app_desc.h"
#include "esp_crt_bundle.h"
#include "esp_log.h"
#include "esp_websocket_client.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/ringbuf.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "settings.h"
#include "setup_page.h"
#include "speaker.h"
#include "state.h"

#define QUEUE_BYTES (600 * 1024)   // more than the 15 seconds of the longest question
#define LONGEST_TEXT 8192
#define TEXT 't'
#define SOUND 's'

static const char *TAG = "link";
static esp_websocket_client_handle_t client;
static SemaphoreHandle_t lock;     // held while sending, and while opening or closing
static RingbufHandle_t outbox;     // each item: TEXT or SOUND, then the message
static volatile bool ready;        // the server has said hello
static volatile bool said_down;    // report a lost connection only once

// ---- Receiving ---------------------------------------------------------

// A message can arrive in several pieces. offset says where this piece belongs.
static void on_text(const esp_websocket_event_data_t *e)
{
    static char *text;
    if (e->payload_offset == 0) {
        free(text);
        text = NULL;
        if (e->payload_len <= LONGEST_TEXT) text = malloc(e->payload_len + 1);
    }
    if (!text || e->payload_offset + e->data_len > e->payload_len) return;
    memcpy(text + e->payload_offset, e->data_ptr, e->data_len);
    if (e->payload_offset + e->data_len < e->payload_len) return;

    text[e->payload_len] = 0;
    if (!ready) {                  // the first message is always the server's hello
        ready = true;
        state_post(NOTE_LINK_UP, 0);
    }
    state_post_text(NOTE_MESSAGE, text);
    text = NULL;
}

static void on_sound(const esp_websocket_event_data_t *e)
{
    static int turn;
    const uint8_t *data = (const uint8_t *)e->data_ptr;
    int length = e->data_len;
    if (e->payload_offset == 0) {
        turn = 0;
        if (length < 4 || data[0] != 2) return;      // 2 = sound for the speaker
        turn = data[2] | data[3] << 8;
        data += 4;
        length -= 4;
    }
    if (turn) speaker_add(turn, data, length);
}

static void on_event(void *unused, esp_event_base_t base, int32_t id, void *data)
{
    const esp_websocket_event_data_t *e = data;
    switch (id) {
    case WEBSOCKET_EVENT_CONNECTED: {
        char hello[200];
        int n = snprintf(hello, sizeof(hello), "{\"type\":\"hello\",\"protocol\":1,\"firmware\":\"%.30s\",\"screens\":[\"weather\",\"timers\",\"home\"]}",
                         esp_app_get_description()->version);
        esp_websocket_client_send_text(e->client, hello, n, pdMS_TO_TICKS(2000));
        break;
    }
    case WEBSOCKET_EVENT_DATA:
        if (e->payload_len == 0) break;
        if (e->op_code == 1) on_text(e);
        if (e->op_code == 2) on_sound(e);
        break;
    case WEBSOCKET_EVENT_DISCONNECTED:
    case WEBSOCKET_EVENT_CLOSED:
    case WEBSOCKET_EVENT_ERROR:
        ready = false;
        if (!said_down) {
            said_down = true;
            ESP_LOGW(TAG, "Connection lost (HTTP status %d)", e->error_handle.esp_ws_handshake_status_code);
            state_post(NOTE_LINK_DOWN, 0);
        }
        break;
    }
}

// ---- Sending -----------------------------------------------------------

static void put(char kind, const void *head, size_t head_size, const void *body, size_t body_size)
{
    char *item;
    if (xRingbufferSendAcquire(outbox, (void **)&item, 1 + head_size + body_size, 0) != pdTRUE) {
        ESP_LOGW(TAG, "The queue to the server is full");
        return;
    }
    item[0] = kind;
    if (head_size) memcpy(item + 1, head, head_size);
    memcpy(item + 1 + head_size, body, body_size);
    xRingbufferSendComplete(outbox, item);
}

void link_send(const char *json) { put(TEXT, NULL, 0, json, strlen(json)); }

void link_send_sound(int turn, const int16_t *samples, int count)
{
    uint8_t head[4] = { 1, 0, turn & 255, turn >> 8 };   // 1 = sound from the mic
    put(SOUND, head, sizeof(head), samples, count * sizeof(int16_t));
}

static void send_task(void *unused)
{
    while (1) {
        while (!ready) vTaskDelay(pdMS_TO_TICKS(10));
        size_t size;
        char *item = xRingbufferReceive(outbox, &size, pdMS_TO_TICKS(100));
        if (!item) continue;
        xSemaphoreTake(lock, portMAX_DELAY);
        if (client && ready) {
            int sent = item[0] == TEXT
                ? esp_websocket_client_send_text(client, item + 1, size - 1, pdMS_TO_TICKS(3000))
                : esp_websocket_client_send_bin(client, item + 1, size - 1, pdMS_TO_TICKS(3000));
            if (sent < 0) ESP_LOGW(TAG, "A message couldn't be sent");
        }
        xSemaphoreGive(lock);
        vRingbufferReturnItem(outbox, item);
    }
}

// ---- Opening and closing -----------------------------------------------

static void empty_outbox(void)
{
    size_t size;
    void *item;
    while ((item = xRingbufferReceive(outbox, &size, 0))) vRingbufferReturnItem(outbox, item);
}

static void close_locked(void)
{
    ready = false;
    said_down = true;              // we are leaving on purpose
    if (client) {
        esp_websocket_client_close(client, pdMS_TO_TICKS(500));
        esp_websocket_client_destroy(client);
        client = NULL;
    }
    empty_outbox();
}

void link_open(void)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    close_locked();
    said_down = false;

    if (!setup_address_ok(settings.server)) {
        ESP_LOGE(TAG, "The server address isn't safe to use");
        state_post(NOTE_LINK_DOWN, 0);
    } else {
        static char headers[180];
        snprintf(headers, sizeof(headers), "Authorization: Bearer %s\r\n", settings.token);
        esp_websocket_client_config_t cfg = {
            .uri = settings.server,
            .headers = headers,
            .disable_auto_reconnect = true,          // state.c decides when to connect
            .network_timeout_ms = 6000,
            .ping_interval_sec = 15,
            .pingpong_timeout_sec = 45,
            .buffer_size = 4096,
            .task_stack = 6144,
            .task_prio = 6,
            .task_core_id_set = true,
            .task_core_id = 0,
            .crt_bundle_attach = strncmp(settings.server, "wss:", 4) == 0 ? esp_crt_bundle_attach : NULL,
        };
        client = esp_websocket_client_init(&cfg);
        if (client) {
            esp_websocket_register_events(client, WEBSOCKET_EVENT_ANY, on_event, NULL);
            esp_websocket_client_start(client);
        } else {
            state_post(NOTE_LINK_DOWN, 0);
        }
    }
    xSemaphoreGive(lock);
}

void link_close(void)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    close_locked();
    xSemaphoreGive(lock);
}

bool link_is_open(void) { return client && !said_down; }

void link_init(void)
{
    lock = xSemaphoreCreateMutex();
    outbox = xRingbufferCreateWithCaps(QUEUE_BYTES, RINGBUF_TYPE_NOSPLIT, MALLOC_CAP_SPIRAM);
    assert(lock && outbox);
    xTaskCreatePinnedToCore(send_task, "link_send", 4096, NULL, 6, NULL, 0);
}
