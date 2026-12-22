// The main program: read the button, move the face, draw it, repeat.
#include <stdbool.h>
#include <stdio.h>
#include "driver/gpio.h"
#include "esp_timer.h"
#include "draw.h"
#include "face.h"
#include "screen.h"

#define PIN_BOOT 0   // the BOOT button connects this pin to ground when pressed

// Until BOOT is pressed for the first time, show every mood in turn.
// 0 = stay in idle instead.
#define DEMO_SECONDS 5

static void button_init(void)
{
    gpio_config_t cfg = {
        .pin_bit_mask = 1ULL << PIN_BOOT,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,   // reads 1 when nobody is pressing
    };
    ESP_ERROR_CHECK(gpio_config(&cfg));
}

// True once per press, however long the button is held
static bool button_pressed(void)
{
    static bool was_down = false;
    bool down = gpio_get_level(PIN_BOOT) == 0;
    bool pressed = down && !was_down;
    was_down = down;
    return pressed;
}

void app_main(void)
{
    screen_init();
    button_init();
    face_init();

    mood_t mood = MOOD_IDLE;
    int64_t last = esp_timer_get_time();   // microseconds since power-on
    int64_t report = last, drawing = 0;
    int frames = 0;
    bool demo = DEMO_SECONDS > 0;

    while (1) {
        bool pressed = button_pressed();
        if (pressed) demo = false;

        // Every few seconds, report the speed (and in the demo, move on)
        bool time_up = last - report > (demo ? DEMO_SECONDS : 5) * 1000000LL;
        if (pressed || time_up) {
            if (frames > 0)
                printf("%-10s %.1f frames a second, drawing takes %.1f ms\n", face_mood_name(mood),
                       frames * 1e6 / (last - report), drawing / 1000.0 / frames);
            report = last;
            drawing = 0;
            frames = 0;
        }
        if (pressed || (demo && time_up)) {
            mood = (mood + 1) % MOOD_COUNT;   // after the last mood, back to the first
            face_set_mood(mood);
        }

        // How long since the last frame? The springs need to know.
        int64_t now = esp_timer_get_time();
        float dt = (now - last) / 1e6f;
        last = now;
        if (dt > 0.04f) dt = 0.04f;           // after a hiccup, don't jump
        face_update(dt);

        draw_begin();
        face_draw();
        drawing += esp_timer_get_time() - now;
        draw_end();                           // waits here while the pixels go out

        frames++;
    }
}
