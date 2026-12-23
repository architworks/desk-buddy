// The main program: start everything, then keep the screen moving.
// What the buddy does is decided in state.c, and how it looks in ui.c.
#include <stdbool.h>
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "screen.h"
#include "settings.h"
#include "state.h"
#include "touch.h"
#include "ui.h"

#define PIN_BOOT 0        // the BOOT button connects this pin to ground when pressed
#define HOLD_SECONDS 5    // hold it this long to set up Wi-Fi again

static const char *TAG = "buddy";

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
    screen_init();
    touch_init();
    button_init();
    ui_init();
    settings_load();
    screen_brightness(settings.brightness);
    state_start();

    int64_t last = esp_timer_get_time(), report = last;   // microseconds since power-on
    int frames = 0;

    while (1) {
        int64_t now = esp_timer_get_time();
        float real_dt = (now - last) / 1e6f;
        last = now;
        button_check(real_dt);
        touch_t touch = touch_check(real_dt);
        if (touch.gesture != NO_TOUCH) ESP_LOGI(TAG, "Gesture %d at %d, %d", touch.gesture, touch.x, touch.y);
        ui_touch(&touch, real_dt);

        ui_frame(real_dt > 0.08f ? 0.08f : real_dt);      // after a hiccup, don't jump
        vTaskDelay(1);                        // let quieter tasks on this core have a turn

        frames++;
        if (now - report > 30 * 1000000LL) {
            ESP_LOGI(TAG, "%.1f frames a second", frames * 1e6 / (now - report));
            report = now;
            frames = 0;
        }
    }
}
