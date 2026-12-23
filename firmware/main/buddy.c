// The main program: start everything, then keep the screen moving.
// What the buddy does is decided in state.c.
#include <stdbool.h>
#include <string.h>
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "draw.h"
#include "face.h"
#include "screen.h"
#include "settings.h"
#include "show.h"
#include "speaker.h"
#include "state.h"
#include "text.h"
#include "touch.h"

#define PIN_BOOT 0        // the BOOT button connects this pin to ground when pressed
#define HOLD_SECONDS 5    // hold it this long to set up Wi-Fi again

static const char *TAG = "buddy";

// ---- What to show. Other tasks change this while we draw, so take turns ----

typedef struct { mood_t mood; char big[16], small[64], page[160]; } picture_t;
static picture_t wanted;
static SemaphoreHandle_t lock;

static void copy(char *to, const char *text, size_t size)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    strlcpy(to, text, size);
    xSemaphoreGive(lock);
}

void show_mood(mood_t mood) { wanted.mood = mood; }
void show_page(const char *text) { copy(wanted.page, text, sizeof(wanted.page)); }

void show_words(const char *big, const char *small)
{
    copy(wanted.big, big, sizeof(wanted.big));
    copy(wanted.small, small, sizeof(wanted.small));
}

// ---- The button --------------------------------------------------------

static void button_init(void)
{
    gpio_config_t cfg = {
        .pin_bit_mask = 1ULL << PIN_BOOT,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,   // reads 1 when nobody is pressing
    };
    ESP_ERROR_CHECK(gpio_config(&cfg));
}

static void button_check(float dt)
{
    static float held;                      // seconds, -1 = already dealt with
    if (gpio_get_level(PIN_BOOT) == 0) {
        if (held >= 0) held += dt;
        if (held > HOLD_SECONDS) { held = -1; state_post(NOTE_BUTTON_HELD, 0); }
    } else {
        if (held > 0.03f) state_post(NOTE_BUTTON, 0);    // shorter is just the contacts bouncing
        held = 0;
    }
}

// ------------------------------------------------------------------------

void app_main(void)
{
    lock = xSemaphoreCreateMutex();
    screen_init();
    touch_init();
    button_init();
    face_init();
    settings_load();
    state_start();

    // For now, the small screen's picture made bigger: a square in the middle.
    // This changes once the layout for this screen is agreed.
    draw_view((SCREEN_W - SCREEN_H) / 2, 0, (float)SCREEN_H / FACE_SIZE);

    static const colour_t WORDS = { 230, 242, 255 }, NUMBERS = { 116, 224, 255 };
    mood_t mood = MOOD_IDLE;
    int64_t last = esp_timer_get_time(), report = last;   // microseconds since power-on
    int frames = 0;

    while (1) {
        int64_t now = esp_timer_get_time();
        float real_dt = (now - last) / 1e6f;
        float dt = real_dt > 0.04f ? 0.04f : real_dt;     // after a hiccup, don't jump
        last = now;
        button_check(real_dt);
        touch_t touch = touch_check(real_dt);
        if (touch.gesture != NO_TOUCH)        // nothing uses these yet
            ESP_LOGI(TAG, "Gesture %d at %d, %d", touch.gesture, touch.x, touch.y);

        picture_t p;
        xSemaphoreTake(lock, portMAX_DELAY);
        p = wanted;
        xSemaphoreGive(lock);
        if (p.mood != mood) face_set_mood(mood = p.mood);
        face_talk(speaker_loudness(), dt);
        face_update(dt);

        draw_begin();
        if (p.page[0]) {
            text_draw(p.page, SCREEN_W / 2, 6, SMALL, WORDS);
        } else {
            face_draw();
            if (p.big[0]) text_draw(p.big, SCREEN_W / 2, SCREEN_H - (p.small[0] ? 88 : 60), BIG, NUMBERS);
            if (p.small[0]) text_draw(p.small, SCREEN_W / 2, SCREEN_H - 4 - text_height(p.small, SMALL), SMALL, WORDS);
        }
        draw_end();                           // waits here while the pixels go out
        vTaskDelay(1);                        // let quieter tasks on this core have a turn

        frames++;
        if (now - report > 30 * 1000000LL) {
            ESP_LOGI(TAG, "%s, %.1f frames a second", face_mood_name(mood), frames * 1e6 / (now - report));
            report = now;
            frames = 0;
        }
    }
}
