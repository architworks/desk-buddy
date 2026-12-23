#include "screen.h"
#include <stdbool.h>
#include <string.h>
#include "esp_attr.h"
#include "driver/ledc.h"
#include "driver/spi_master.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_st7796.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#define PIN_SCLK 21
#define PIN_MOSI 47
#define PIN_CS   41
#define PIN_DC   40
#define PIN_RST  39
#define PIN_BLK  42

#define SPI_MHZ 40

// The whole picture is 307,200 bytes, and sending all of it takes 61 ms. So we
// split it into small tiles, and send only the tiles that changed.

#define LCD_NOP 0x00   // the "do nothing" command

// All three are too big for the chip's own memory, so they live in PSRAM
#define IN_PSRAM EXT_RAM_BSS_ATTR __attribute__((aligned(64)))
IN_PSRAM uint16_t picture[SCREEN_H][SCREEN_W];
IN_PSRAM static uint16_t shown[SCREEN_H][SCREEN_W];    // what is on the glass now
IN_PSRAM static uint16_t outbox[SCREEN_H * SCREEN_W];  // the changed tiles, on their way out

// A run: changed tiles next to each other, sent as one rectangle
typedef struct { uint16_t x, y, w; const uint16_t *pixels; } run_t;
static run_t runs[TILES_DOWN * (TILES_ACROSS + 1) / 2];
static int run_count;

static esp_lcd_panel_io_handle_t io;
static esp_lcd_panel_handle_t panel;
static SemaphoreHandle_t full, empty;                  // is there something in the outbox?

// The backlight is either on or off. Switching it 20,000 times a second, and
// changing how long it stays on each time, looks like more or less light.
static volatile int wanted_light = 100, light_now;

static void light(void)
{
    int percent = wanted_light;
    if (percent == light_now) return;
    light_now = percent;
    uint32_t duty = 1023 * percent * percent / 10000;  // eyes notice small steps more in the dark
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, duty < 8 ? 8 : duty);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
}

void screen_brightness(int percent) { wanted_light = percent; }

static void send_task(void *unused)
{
    while (1) {
        xSemaphoreTake(full, portMAX_DELAY);
        for (int i = 0; i < run_count; i++) {
            const run_t *r = &runs[i];
            ESP_ERROR_CHECK(esp_lcd_panel_draw_bitmap(panel, r->x, r->y, r->x + r->w, r->y + TILE_H, r->pixels));
        }
        // draw_bitmap returns while pixels are still being sent. The driver sends a
        // command only once they have all gone, so an empty command makes us wait.
        ESP_ERROR_CHECK(esp_lcd_panel_io_tx_param(io, LCD_NOP, NULL, 0));
        light();                                       // now there is something to see
        xSemaphoreGive(empty);
    }
}

void screen_init(void)
{
    // 1. Backlight off for now
    ledc_timer_config_t timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = LEDC_TIMER_10_BIT,
        .timer_num = LEDC_TIMER_0,
        .freq_hz = 20000,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_ERROR_CHECK(ledc_timer_config(&timer));
    ledc_channel_config_t backlight = {
        .gpio_num = PIN_BLK,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = LEDC_CHANNEL_0,
        .timer_sel = LEDC_TIMER_0,
        .duty = 0,
    };
    ESP_ERROR_CHECK(ledc_channel_config(&backlight));

    // 2. The SPI bus
    spi_bus_config_t bus = {
        .sclk_io_num = PIN_SCLK,
        .mosi_io_num = PIN_MOSI,
        .miso_io_num = -1,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = SCREEN_W * TILE_H * 2,
    };
    ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO));

    // 3. How this screen talks
    esp_lcd_panel_io_spi_config_t io_cfg = {
        .cs_gpio_num = PIN_CS,
        .dc_gpio_num = PIN_DC,
        .spi_mode = 0,
        .pclk_hz = SPI_MHZ * 1000 * 1000,
        .trans_queue_depth = 10,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
        .flags.psram_dma_direct = 1,   // send straight from PSRAM, without a copy
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)SPI2_HOST, &io_cfg, &io));

    // 4. The ST7796 driver
    esp_lcd_panel_dev_config_t panel_cfg = {
        .reset_gpio_num = PIN_RST,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_BGR,
        .bits_per_pixel = 16,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_st7796(io, &panel_cfg, &panel));

    // 5. Wake it up
    ESP_ERROR_CHECK(esp_lcd_panel_reset(panel));
    ESP_ERROR_CHECK(esp_lcd_panel_init(panel));
    ESP_ERROR_CHECK(esp_lcd_panel_swap_xy(panel, true));    // it was made to stand up: turn the picture
    ESP_ERROR_CHECK(esp_lcd_panel_invert_color(panel, true));
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(panel, true));

    // 6. The task that does the sending. It mostly waits, so it goes before the
    // drawing (a higher priority) and leaves it nearly all of the time.
    full = xSemaphoreCreateBinary();
    empty = xSemaphoreCreateBinary();
    xSemaphoreGive(empty);
    xTaskCreatePinnedToCore(send_task, "screen", 3072, NULL, uxTaskPriorityGet(NULL) + 1, NULL,
                            xPortGetCoreID());
}

static bool tile_changed(int x, int y)
{
    for (int row = y; row < y + TILE_H; row++)
        if (memcmp(&picture[row][x], &shown[row][x], TILE_W * 2)) return true;
    return false;
}

// Copy a run into the outbox. This screen wants the high byte of each pixel
// first and our chip stores the low byte first, so swap them (two pixels at once).
static uint16_t *pack(const run_t *r, uint16_t *out)
{
    for (int row = r->y; row < r->y + TILE_H; row++) {
        memcpy(&shown[row][r->x], &picture[row][r->x], r->w * 2);
        const uint32_t *from = (const uint32_t *)&picture[row][r->x];
        uint32_t *to = (uint32_t *)out;
        for (int i = 0; i < r->w / 2; i++) {
            uint32_t two = from[i];
            to[i] = (two & 0x00FF00FF) << 8 | (two >> 8 & 0x00FF00FF);
        }
        out += r->w;
    }
    return out;
}

void screen_show(const uint16_t maybe_changed[TILES_DOWN])
{
    static bool started;                               // the glass is full of noise at power-on,
                                                       // so the first time, send everything
    xSemaphoreTake(empty, portMAX_DELAY);              // the last picture must have left
    uint16_t *out = outbox;
    run_count = 0;
    for (int row = 0; row < TILES_DOWN; row++) {
        int y = row * TILE_H;
        run_t run = { .y = y };
        for (int column = 0; column <= TILES_ACROSS; column++) {
            int x = column * TILE_W;
            if (column < TILES_ACROSS && (!started || ((maybe_changed[row] >> column & 1) && tile_changed(x, y)))) {
                if (!run.w) run.x = x;
                run.w += TILE_W;
            } else if (run.w) {
                run.pixels = out;
                out = pack(&run, out);
                runs[run_count++] = run;
                run.w = 0;
            }
        }
    }
    started = true;
    xSemaphoreGive(run_count ? full : empty);
}
