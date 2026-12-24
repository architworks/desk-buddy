#include "ears.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "driver/i2s_std.h"
#include "esp_afe_sr_models.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "link.h"
#include "model_path.h"
#include "settings.h"
#include "state.h"

// Same wiring as mic_test
#define PIN_WS  4
#define PIN_SCK 5
#define PIN_SD  6

#define RATE 16000
#define MIC_SHIFT 14               // the mic is quiet, so keep it four times louder than plain 16 bits

// All in milliseconds
#define PAUSE_ENDS_IT   1000       // this much silence means you have finished
#define REAL_SPEECH      350       // less than this is a cough, or the end of "Hey Buddy"
#define LONGEST        15000
#define NOTHING_YET      800       // "Hey Buddy", then a pause: time to show we're listening
#define CHIME_TIME       350       // our own chime isn't you talking
#define NO_QUESTION     8000       // "Hey Buddy", and then nothing
#define NO_FOLLOW_UP   10000
#define VAD_SPEECH_MS    128       // how long the speech detector needs to be sure
#define VAD_NOISE_MS     200       // and to be sure you've stopped
// After an answer, our own voice is still in the room and in the listening software.
// Follow-ups count only after a short silence, or we would answer ourselves for ever.
#define VOICE_GONE       250
#define VOICE_GONE_LATEST 1500     // still no silence? Then it's you, already talking
#define VOICE_LASTS      600       // never send anything from this soon after the answer
#define LOOK_BACK       (300 + VAD_SPEECH_MS)   // so the first word of a follow-up isn't clipped

static const char *TAG = "ears";
static i2s_chan_handle_t rx;
static volatile float loudness;
static const esp_afe_sr_iface_t *afe;      // Espressif's listening software
static esp_afe_sr_data_t *afe_data;

typedef enum { REST, FOLLOW_UP, SEND } job_t;
static portMUX_TYPE guard = portMUX_INITIALIZER_UNLOCKED;
static struct { job_t job; int turn; bool fresh; } wanted;

// The last two seconds, so we can go back a little. Never sent unless asked for.
#define KEPT 64
static int16_t *kept;                      // KEPT pieces, each `piece` samples long
static int piece, piece_ms;
static unsigned newest;                    // counts pieces for ever
static volatile unsigned mark;             // where the question starts

// ---- From the microphone to the listening software ---------------------

#if CONFIG_BUDDY_TEST_MIC
// Swap the microphone's samples for the recording in the "assets" partition.
// We still read the microphone, because that keeps us running at the right speed.
static void test_recording(int16_t *samples, int count)
{
    static const esp_partition_t *part;
    static uint32_t length, at;
    if (!part) {
        part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "assets");
        ESP_ERROR_CHECK(esp_partition_read(part, 0, &length, 4));
        assert(length > 0 && length + 4 <= part->size);
        ESP_LOGW(TAG, "TEST BUILD: the microphone is ignored, playing a recording of %lu s", length / (RATE * 2));
    }
    if (at + count * 2 > length) {
        at = 0;
        ESP_LOGW(TAG, "TEST: the recording starts again");
    }
    ESP_ERROR_CHECK(esp_partition_read(part, 4 + at, samples, count * 2));
    at += count * 2;
}
#endif

static void feed_task(void *unused)
{
    int count = afe->get_feed_chunksize(afe_data);
    int32_t *raw = heap_caps_malloc(count * 4, MALLOC_CAP_INTERNAL);
    int16_t *samples = heap_caps_malloc(count * 2, MALLOC_CAP_INTERNAL);
    assert(raw && samples);
    while (1) {
        size_t got;
        ESP_ERROR_CHECK(i2s_channel_read(rx, raw, count * 4, &got, portMAX_DELAY));
        for (int i = 0; i < count; i++) {
            int32_t s = raw[i] >> MIC_SHIFT;
            samples[i] = s > 32767 ? 32767 : s < -32768 ? -32768 : s;
        }
#if CONFIG_BUDDY_TEST_MIC
        test_recording(samples, count);
#endif
        if (settings.mic_off) memset(samples, 0, count * 2);     // from here on, nobody hears anything
        int64_t sum = 0;
        for (int i = 0; i < count; i++) sum += abs(samples[i]);
        // Ears hear steps, not amounts: from 100 (a quiet room) to 6,000 (talking up close)
        loudness = fminf(fmaxf(log10f((sum / count + 1) / 100.0f) / 1.8f, 0), 1);
        afe->feed(afe_data, samples);
    }
}

// ---- What was that? ----------------------------------------------------

static void listen_task(void *unused)
{
    job_t job = REST;
    int turn = 0;
    int speech = 0, silence = 0, total = 0;    // milliseconds
    bool heard = false, told = false;
    bool followup = false;                     // the question came without "Hey Buddy"
    int chimed = 0;                            // when we said we're listening. 0 = not yet
    bool voice_gone = false;
    bool marked = false;                       // mark belongs to the question about to start
    unsigned earliest = 0;                     // a follow-up never starts before this piece
    unsigned next = 0;                         // the next piece to send

    while (1) {
        afe_fetch_result_t *r = afe->fetch(afe_data);
        if (!r || r->ret_value == ESP_FAIL) continue;
        memcpy(kept + (newest % KEPT) * piece, r->data, piece * 2);
        newest++;

        bool fresh;
        taskENTER_CRITICAL(&guard);
        fresh = wanted.fresh;
        wanted.fresh = false;
        job = fresh ? wanted.job : job;
        turn = wanted.turn;
        taskEXIT_CRITICAL(&guard);
        if (fresh) {
            // After a follow-up's first word we know that someone is talking
            heard = job == SEND && speech >= VAD_SPEECH_MS && told;
            followup = heard;
            speech = silence = total = chimed = 0;
            told = voice_gone = false;
            earliest = newest + VOICE_LASTS / piece_ms;
            next = job == SEND && marked ? mark : newest;    // BOOT: nothing from before the press
            marked = false;
            if (newest - next > KEPT) next = newest - KEPT;
        }

        if (r->wakeup_state == WAKENET_DETECTED && job != SEND) {
            mark = newest;
            marked = true;
            state_post(NOTE_WAKE, 0);
        }
        if (job == REST || told) continue;

        bool talking = r->vad_state == VAD_SPEECH;
        total += piece_ms;
        if (talking) { speech += piece_ms; silence = 0; }
        else silence += piece_ms;

        if (job == FOLLOW_UP) {
            if (!voice_gone) {
                if (silence >= VOICE_GONE) {
                    voice_gone = true;
                    earliest = newest - silence / piece_ms;
                } else if (total >= VOICE_GONE_LATEST) {
                    voice_gone = true;
                }
            }
            if (talking && voice_gone) {
                unsigned back = LOOK_BACK / piece_ms;
                mark = newest - back > earliest ? newest - back : earliest;
                marked = told = true;
                speech = VAD_SPEECH_MS;
                state_post(NOTE_SPEECH, 0);
            } else if (total >= NO_FOLLOW_UP) {
                told = true;
                speech = 0;
                state_post(NOTE_NO_SPEECH, 0);
            }
            continue;
        }

        while (next != newest) link_send_sound(turn, kept + (next++ % KEPT) * piece, piece);
        if (chimed && total - chimed < CHIME_TIME) speech = 0;
        if (speech >= REAL_SPEECH) heard = true;
        if (!heard && !followup && !chimed && silence >= NOTHING_YET) {
            chimed = total;
            state_post(NOTE_NOTHING_YET, 0);
        }
        if (heard && silence + VAD_NOISE_MS >= PAUSE_ENDS_IT) {
            told = true;
            state_post(NOTE_SPEECH_DONE, 0);
        } else if (total >= LONGEST) {
            told = true;
            state_post(NOTE_SPEECH_DONE, 1);
        } else if (!heard && total >= NO_QUESTION) {
            told = true;
            state_post(NOTE_NO_SPEECH, 0);
        }
        if (told) {
            ESP_LOGI(TAG, "Listened for %d ms: %d of speech since the last pause, then %d of silence", total, speech, silence);
            speech = 0;
        }
    }
}

static void ask(job_t job, int turn)
{
    taskENTER_CRITICAL(&guard);
    wanted.job = job;
    wanted.turn = turn;
    wanted.fresh = true;
    taskEXIT_CRITICAL(&guard);
}

float ears_loudness(void) { return loudness; }

void ears_rest(void)      { ask(REST, 0); }
void ears_follow_up(void) { ask(FOLLOW_UP, 0); }
void ears_send(int turn)  { ask(SEND, turn); }

void ears_init(void)
{
    i2s_chan_config_t chan = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_AUTO, I2S_ROLE_MASTER);
    ESP_ERROR_CHECK(i2s_new_channel(&chan, NULL, &rx));
    i2s_std_config_t cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_MONO),
        .gpio_cfg = { .mclk = I2S_GPIO_UNUSED, .bclk = PIN_SCK, .ws = PIN_WS, .dout = I2S_GPIO_UNUSED, .din = PIN_SD },
    };
    cfg.slot_cfg.slot_mask = I2S_STD_SLOT_LEFT;             // L/R is tied to GND = left
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(rx, &cfg));
    ESP_ERROR_CHECK(i2s_channel_enable(rx));

    srmodel_list_t *models = esp_srmodel_init("model");     // from the "model" partition
    assert(models);
    afe_config_t *config = afe_config_init("M", models, AFE_TYPE_FD, AFE_MODE_LOW_COST);   // M = one mic
    assert(config);
    config->aec_init = false;                               // needs to know what the speaker plays: later
    config->vad_min_speech_ms = VAD_SPEECH_MS;
    config->vad_min_noise_ms = VAD_NOISE_MS;
    config->memory_alloc_mode = AFE_MEMORY_ALLOC_MORE_PSRAM;
    config->afe_perferred_core = 0;              // core 1 draws
    config->afe_perferred_priority = 5;
    config = afe_config_check(config);
    if (!config->wakenet_init || !config->wakenet_model_name) ESP_LOGE(TAG, "No wake word in the model partition");
    afe = esp_afe_handle_from_config(config);
    afe_data = afe->create_from_config(config);
    assert(afe_data);
    afe->print_pipeline(afe_data);
    afe_config_free(config);

    piece = afe->get_fetch_chunksize(afe_data);
    piece_ms = piece * 1000 / RATE;
    kept = heap_caps_calloc(KEPT, piece * 2, MALLOC_CAP_SPIRAM);
    assert(kept);
    xTaskCreatePinnedToCore(feed_task, "ears_feed", 6144, NULL, 8, NULL, 0);
    xTaskCreatePinnedToCore(listen_task, "ears_listen", 6144, NULL, 7, NULL, 0);
}
