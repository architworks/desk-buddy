#include "speaker.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "driver/i2s_std.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"
#include "link.h"
#include "settings.h"
#include "state.h"

// Same wiring as tone_test
#define PIN_DIN  7
#define PIN_BCLK 15
#define PIN_LRC  16

#define RATE 24000
#define CHUNK 240                          // samples at a time: 10 ms
#define QUEUE_BYTES (14 * RATE * 2)        // 14 seconds. The server stays 10 ahead at most
#define START_BYTES (RATE * 2 * 3 / 10)    // collect 0.3 s first, so a Wi-Fi hiccup isn't heard
#define CHIME (RATE / 5)                   // 0.2 s
#define LOUDEST 0.55f                      // volume 100: kind to a small speaker

static const char *TAG = "speaker";
static i2s_chan_handle_t tx;
static StreamBufferHandle_t queue;
static volatile int expected, finishing;   // turn numbers, 0 = none
static volatile bool stopping, ringing, chiming;
static volatile float loudness;
static volatile uint32_t played;           // samples of this answer

// Two gentle notes, then a pause. Returns sample number i of the ring.
static float ring_sample(int i)
{
    float t = (float)(i % (RATE * 2)) / RATE;               // repeats every two seconds
    float note = t < 0.25f ? 880 : 1175, since = t < 0.25f ? t : t - 0.25f;
    if (t > 1.0f) return 0;
    float fade_in = since < 0.01f ? since / 0.01f : 1;
    return 0.5f * fade_in * expf(-since * 5) * sinf(2 * (float)M_PI * note * since);
}

// Two short, quiet, rising notes
static float chime_sample(int i)
{
    float t = (float)i / RATE;
    float note = t < 0.08f ? 660 : 990, since = t < 0.08f ? t : t - 0.08f;
    float fade_in = since < 0.008f ? since / 0.008f : 1;
    return 0.3f * fade_in * expf(-since * 25) * sinf(2 * (float)M_PI * note * since);
}

static void play(const int16_t *in, int count, bool speech)
{
    static int16_t out[CHUNK * 2];                          // left, right, left, right...
    float volume = settings.volume / 100.0f;
    if (speech && settings.words_only) volume = 0;          // timers still ring
    volume = volume * volume * LOUDEST;                     // ears hear in steps, not in straight lines
    int64_t sum = 0;
    for (int i = 0; i < count; i++) {
        out[2 * i] = out[2 * i + 1] = in[i] * volume;
        sum += abs(in[i]);
    }
    loudness = volume > 0 ? fminf((float)sum / count / 5000, 1) : 0;
    size_t written;
    i2s_channel_write(tx, out, count * 4, &written, portMAX_DELAY);
}

static void speaker_task(void *unused)
{
    static int16_t samples[CHUNK];
    bool playing = false;
    int ring_at = 0, chime_at = 0;
    while (1) {
        if (stopping) {
            while (xStreamBufferReceive(queue, samples, sizeof(samples), 0)) { }
            playing = false;
            stopping = false;
        }
        size_t waiting = xStreamBufferBytesAvailable(queue);
        if (waiting >= START_BYTES || (finishing && waiting)) playing = true;

        if (playing && waiting >= 2) {
            size_t want = waiting < sizeof(samples) ? waiting & ~1 : sizeof(samples);
            int count = xStreamBufferReceive(queue, samples, want, 0) / 2;
            play(samples, count, true);
            played += count;
            continue;
        }
        if (playing && !finishing) ESP_LOGW(TAG, "Ran out of sound, waiting for more");
        playing = false;
        loudness = 0;

        if (finishing) {
            vTaskDelay(pdMS_TO_TICKS(80));                  // what the hardware still holds
            int turn = finishing;
            finishing = 0;
            if (!stopping) state_post(NOTE_PLAYED, turn);
        } else if (chiming) {
            for (int i = 0; i < CHUNK; i++) samples[i] = 32767 * chime_sample(chime_at++);
            play(samples, CHUNK, false);
            if (chime_at >= CHIME) { chiming = false; chime_at = 0; }
        } else if (ringing) {
            for (int i = 0; i < CHUNK; i++) samples[i] = 32767 * ring_sample(ring_at++);
            play(samples, CHUNK, false);
        } else {
            ring_at = chime_at = 0;
            vTaskDelay(pdMS_TO_TICKS(10));
        }
    }
}

void speaker_init(void)
{
    i2s_chan_config_t chan = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_AUTO, I2S_ROLE_MASTER);
    chan.auto_clear_after_cb = true;                        // silence when we have nothing to play
    ESP_ERROR_CHECK(i2s_new_channel(&chan, &tx, NULL));
    i2s_std_config_t cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = { .mclk = I2S_GPIO_UNUSED, .bclk = PIN_BCLK, .ws = PIN_LRC, .dout = PIN_DIN, .din = I2S_GPIO_UNUSED },
    };
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(tx, &cfg));
    ESP_ERROR_CHECK(i2s_channel_enable(tx));

    static StaticStreamBuffer_t info;
    uint8_t *space = heap_caps_malloc(QUEUE_BYTES + 1, MALLOC_CAP_SPIRAM);
    assert(space);
    queue = xStreamBufferCreateStatic(QUEUE_BYTES, 1, space, &info);
    xTaskCreatePinnedToCore(speaker_task, "speaker", 4096, NULL, 10, NULL, 0);
}

void speaker_expect(int turn)
{
    expected = turn;
    played = 0;
}

void speaker_add(int turn, const uint8_t *data, size_t bytes)
{
    bool wanted = expected == ANY_SERVER_TURN ? turn >= FIRST_SERVER_TURN : turn == expected;
    if (!wanted || !bytes) return;
    // Half a sample would turn everything after it into noise, so it's all or nothing
    if (xStreamBufferSpacesAvailable(queue) < bytes) ESP_LOGW(TAG, "Too much sound, dropped some");
    else xStreamBufferSend(queue, data, bytes, 0);
}

void speaker_finish(int turn) { finishing = turn; }

void speaker_stop(void)
{
    expected = finishing = 0;
    ringing = chiming = false;
    stopping = true;
}

void speaker_ring(bool on) { ringing = on; }
void speaker_chime(void) { chiming = true; }
float speaker_loudness(void) { return loudness; }
float speaker_played(void) { return (float)played / RATE; }
float speaker_waiting(void) { return xStreamBufferBytesAvailable(queue) / (RATE * 2.0f); }
bool speaker_has_all(void) { return finishing != 0; }
