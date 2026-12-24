#include "touch.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "screen.h"

#define PIN_SDA 17
#define PIN_SCL 18
#define PIN_INT 8
#define PIN_RST 9

#define ADDRESS     0x38    // every FT6336 answers to this
#define REG_FINGERS 0x02    // how many fingers, followed by where the first one is
#define REG_MODE    0xA4    // how the INT pin behaves

#define HOLD_TIME   0.6f    // seconds
#define SWIPE_FAR   50      // pixels: 8 mm on this screen
#define TAP_WOBBLE  15      // a finger never lands perfectly still
#define TURN_FAR    10      // going back this far is a turn

static const char *TAG = "touch";
static i2c_master_dev_handle_t chip;

void touch_init(void)
{
    // Restart the touch chip, and give it time to wake up
    gpio_config_t rst = { .pin_bit_mask = 1ULL << PIN_RST, .mode = GPIO_MODE_OUTPUT };
    ESP_ERROR_CHECK(gpio_config(&rst));
    gpio_set_level(PIN_RST, 0);
    vTaskDelay(pdMS_TO_TICKS(10));
    gpio_set_level(PIN_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(300));

    // INT rests high. The chip pulls it low while a finger is down.
    gpio_config_t irq = { .pin_bit_mask = 1ULL << PIN_INT, .mode = GPIO_MODE_INPUT,
                          .pull_up_en = GPIO_PULLUP_ENABLE };
    ESP_ERROR_CHECK(gpio_config(&irq));

    i2c_master_bus_config_t bus_cfg = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = PIN_SDA,
        .scl_io_num = PIN_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    i2c_master_bus_handle_t bus;
    ESP_ERROR_CHECK(i2c_new_master_bus(&bus_cfg, &bus));
    if (i2c_master_probe(bus, ADDRESS, 50) != ESP_OK) {
        ESP_LOGW(TAG, "The touch chip doesn't answer, so touch is off");
        i2c_del_master_bus(bus);
        return;
    }
    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = ADDRESS,
        .scl_speed_hz = 400 * 1000,
    };
    ESP_ERROR_CHECK(i2c_master_bus_add_device(bus, &dev_cfg, &chip));
    uint8_t mode[2] = { REG_MODE, 0 };       // 0 = keep INT low for as long as a finger is down
    if (i2c_master_transmit(chip, mode, 2, 50) != ESP_OK) ESP_LOGW(TAG, "Couldn't set the touch mode");
}

// Where is the finger? false = there is none
static bool finger(int *x, int *y)
{
    if (!chip || gpio_get_level(PIN_INT)) return false;    // don't bother the chip for nothing
    uint8_t reg = REG_FINGERS, d[5];
    if (i2c_master_transmit_receive(chip, &reg, 1, d, sizeof(d), 10) != ESP_OK) return false;
    int fingers = d[0] & 0x0F;
    if (fingers < 1 || fingers > 2) return false;

    // Each number has 12 bits, so it's spread over two bytes
    int across = (d[1] & 0x0F) << 8 | d[2], down = (d[3] & 0x0F) << 8 | d[4];
    *x = down;                               // the chip counts as if the screen stands up
    *y = SCREEN_H - 1 - across;
    return true;
}

bool touch_works(void) { return chip != NULL; }

// One direction of the finger's path: across, or down
typedef struct {
    int low, high;                           // how far it has been
    int far, way;                            // the furthest it got this way: 1 = up in number, -1 = down
} path_t;

// Move the path on. true = the finger just went back the way it came.
static bool turned(path_t *p, int v)
{
    if (v < p->low)  p->low = v;
    if (v > p->high) p->high = v;
    bool turn = false;
    if ((p->way >= 0 && v < p->far - TURN_FAR) || (p->way <= 0 && v > p->far + TURN_FAR)) {
        turn = p->way != 0;
        p->way = v < p->far ? -1 : 1;
        p->far = v;
    } else if ((p->way > 0 && v > p->far) || (p->way < 0 && v < p->far)) {
        p->far = v;
    }
    return turn;
}

touch_t touch_check(float dt)
{
    static touch_t t;
    static bool was_down, held_long;
    static float held;                       // for how long
    static path_t across, down;

    t.gesture = NO_TOUCH;
    int x, y;
    t.down = finger(&x, &y);
    if (!t.down) {
        if (was_down && !held_long && !t.turns) {
            int dx = t.now_x - t.x, dy = t.now_y - t.y;
            if (abs(dx) >= SWIPE_FAR && abs(dx) > abs(dy))  t.gesture = dx > 0 ? SWIPE_RIGHT : SWIPE_LEFT;
            else if (abs(dy) >= SWIPE_FAR)                  t.gesture = dy > 0 ? SWIPE_DOWN : SWIPE_UP;
            else if (abs(dx) <= TAP_WOBBLE && abs(dy) <= TAP_WOBBLE) t.gesture = TAP;
        }
        was_down = false;
        return t;
    }
    t.now_x = x;
    t.now_y = y;
    if (!was_down) {
        t.x = x;
        t.y = y;
        t.turns = 0;
        across = (path_t){ x, x, x, 0 };
        down = (path_t){ y, y, y, 0 };
        held = 0;
        held_long = false;
        was_down = true;
        return t;
    }

    // Rubbing works both ways. Only the longer direction counts, because a sideways
    // swipe also goes up and down a little.
    bool turn_x = turned(&across, x), turn_y = turned(&down, y);
    bool wide = across.high - across.low >= down.high - down.low;
    if (wide ? turn_x : turn_y) t.turns++;

    held += dt;
    if (!held_long && held > HOLD_TIME && !t.turns && abs(x - t.x) <= TAP_WOBBLE && abs(y - t.y) <= TAP_WOBBLE) {
        held_long = true;
        t.gesture = HOLD;
    }
    return t;
}
