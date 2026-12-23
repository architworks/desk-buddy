// Tests the 3.5" screen and its touch sensor, before Buddy moves onto it.
//   1. Colour bars, then all red, all green, all blue
//   2. How many full pictures a second reach the glass
//   3. Finger painting, with a coloured square in each corner
#include <stdio.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/spi_master.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_st7796.h"
#include "esp_timer.h"

// The picture side: SPI, the same idea as the small screen
#define PIN_SCLK 21
#define PIN_MOSI 47
#define PIN_CS   41
#define PIN_DC   40
#define PIN_RST  39   // was 45 on the small screen, see the README
#define PIN_BL   42

// The touch side: a separate chip, on its own two-wire I2C bus
#define PIN_TP_SDA 17
#define PIN_TP_SCL 18
#define PIN_TP_INT 8
#define PIN_TP_RST 9

#define SPI_MHZ 40
#define INVERT  true  // if black shows as white, change this to false

#define W 480         // the screen lies on its side
#define H 320
#define ROWS 40       // we draw 40 rows at a time
#define CORNER 60     // size of the corner squares

// Red, green and blue packed into 16 bits (5 + 6 + 5). This screen wants the
// high byte first and our chip stores the low byte first, so we swap them.
#define RGB(r, g, b) __builtin_bswap16((((r) >> 3) << 11) | (((g) >> 2) << 5) | ((b) >> 3))
#define BLACK  RGB(0, 0, 0)
#define WHITE  RGB(255, 255, 255)
#define RED    RGB(255, 0, 0)
#define GREEN  RGB(0, 255, 0)
#define BLUE   RGB(0, 0, 255)
#define ORANGE RGB(255, 165, 0)

static esp_lcd_panel_io_handle_t io;
static esp_lcd_panel_handle_t panel;
static uint16_t *buf;                      // ROWS rows of pixels
static i2c_master_dev_handle_t touch;

typedef struct { int x, y; } point_t;

static void screen_init(void)
{
    gpio_config_t bl = { .pin_bit_mask = 1ULL << PIN_BL, .mode = GPIO_MODE_OUTPUT };
    ESP_ERROR_CHECK(gpio_config(&bl));
    gpio_set_level(PIN_BL, 0);

    spi_bus_config_t bus = {
        .sclk_io_num = PIN_SCLK,
        .mosi_io_num = PIN_MOSI,
        .miso_io_num = -1,                 // we never read from the screen
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = W * ROWS * 2,
    };
    ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO));

    esp_lcd_panel_io_spi_config_t io_cfg = {
        .cs_gpio_num = PIN_CS,
        .dc_gpio_num = PIN_DC,
        .spi_mode = 0,
        .pclk_hz = SPI_MHZ * 1000 * 1000,
        .trans_queue_depth = 10,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)SPI2_HOST, &io_cfg, &io));

    esp_lcd_panel_dev_config_t cfg = {
        .reset_gpio_num = PIN_RST,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_BGR,   // red and blue are wired the other way round
        .bits_per_pixel = 16,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_st7796(io, &cfg, &panel));
    ESP_ERROR_CHECK(esp_lcd_panel_reset(panel));
    ESP_ERROR_CHECK(esp_lcd_panel_init(panel));
    ESP_ERROR_CHECK(esp_lcd_panel_swap_xy(panel, true));   // it was made to stand up: turn the picture
    ESP_ERROR_CHECK(esp_lcd_panel_invert_color(panel, INVERT));
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(panel, true));

    buf = heap_caps_malloc(W * ROWS * 2, MALLOC_CAP_DMA);
    if (!buf) abort();
}

// Sending happens in the background. A command waits until all pixels have
// left, so an empty command (0) tells us that buf is free to use again.
static void wait_until_sent(void)
{
    ESP_ERROR_CHECK(esp_lcd_panel_io_tx_param(io, 0, NULL, 0));
}

static void fill(int x, int y, int w, int h, uint16_t colour)
{
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > W) w = W - x;
    if (y + h > H) h = H - y;
    if (w <= 0 || h <= 0) return;

    for (int i = 0; i < w * (h < ROWS ? h : ROWS); i++) buf[i] = colour;
    for (int done = 0; done < h; done += ROWS) {
        int rows = h - done < ROWS ? h - done : ROWS;
        ESP_ERROR_CHECK(esp_lcd_panel_draw_bitmap(panel, x, y + done, x + w, y + done + rows, buf));
    }
    wait_until_sent();
}

static void show_colours(void)
{
    const uint16_t bars[8] = { RED, ORANGE, RGB(255, 255, 0), GREEN,
                               RGB(0, 255, 255), BLUE, RGB(255, 0, 255), WHITE };
    for (int i = 0; i < 8; i++) fill(i * W / 8, 0, W / 8, H, bars[i]);
    gpio_set_level(PIN_BL, 1);
    printf("Bars: red, orange, yellow, green, cyan, blue, magenta, white\n");
    vTaskDelay(pdMS_TO_TICKS(4000));

    printf("All red\n");
    fill(0, 0, W, H, RED);
    vTaskDelay(pdMS_TO_TICKS(1500));
    printf("All green\n");
    fill(0, 0, W, H, GREEN);
    vTaskDelay(pdMS_TO_TICKS(1500));
    printf("All blue\n");
    fill(0, 0, W, H, BLUE);
    vTaskDelay(pdMS_TO_TICKS(1500));
}

static void measure_speed(void)
{
    const int pictures = 30;
    int64_t start = esp_timer_get_time();
    for (int i = 0; i < pictures; i++) fill(0, 0, W, H, i % 2 ? RGB(0, 40, 60) : RGB(0, 60, 40));
    float seconds = (esp_timer_get_time() - start) / 1e6f;
    printf("Speed: %.1f full pictures a second at %d MHz\n", pictures / seconds, SPI_MHZ);
}

// Ask the touch chip for `count` bytes, starting at register `reg`
static esp_err_t touch_read(uint8_t reg, uint8_t *out, int count)
{
    return i2c_master_transmit_receive(touch, &reg, 1, out, count, 50);
}

static bool touch_init(void)
{
    // Hold the touch chip in reset for a moment, then give it time to start
    gpio_config_t rst = { .pin_bit_mask = 1ULL << PIN_TP_RST, .mode = GPIO_MODE_OUTPUT };
    ESP_ERROR_CHECK(gpio_config(&rst));
    gpio_set_level(PIN_TP_RST, 0);
    vTaskDelay(pdMS_TO_TICKS(10));
    gpio_set_level(PIN_TP_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(300));

    // INT rests high. The touch chip pulls it low when it feels a finger.
    gpio_config_t irq = { .pin_bit_mask = 1ULL << PIN_TP_INT, .mode = GPIO_MODE_INPUT,
                          .pull_up_en = GPIO_PULLUP_ENABLE };
    ESP_ERROR_CHECK(gpio_config(&irq));

    i2c_master_bus_config_t bus_cfg = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = PIN_TP_SDA,
        .scl_io_num = PIN_TP_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    i2c_master_bus_handle_t bus;
    ESP_ERROR_CHECK(i2c_new_master_bus(&bus_cfg, &bus));

    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = 0x38,            // every FT6336 answers to this address
        .scl_speed_hz = 100 * 1000,
    };
    ESP_ERROR_CHECK(i2c_master_bus_add_device(bus, &dev_cfg, &touch));

    if (i2c_master_probe(bus, 0x38, 50) != ESP_OK) {
        printf("Touch: NO ANSWER. Check TP_SDA, TP_SCL and TP_RST.\n");
        return false;
    }
    uint8_t chip = 0;
    ESP_ERROR_CHECK(touch_read(0xA3, &chip, 1));
    printf("Touch: found, chip id 0x%02X (0x64 is an FT6336U)\n", chip);

    // Mode 0: keep INT low for as long as a finger is down
    uint8_t mode[2] = { 0xA4, 0x00 };
    ESP_ERROR_CHECK(i2c_master_transmit(touch, mode, 2, 50));
    return true;
}

// Fills in up to two fingers and returns how many there are
static int touch_points(point_t p[2])
{
    // Register 2 is the number of fingers. Then come 6 bytes for each finger,
    // starting with x and y. Each needs 12 bits, so it's spread over two bytes.
    uint8_t d[11];
    if (touch_read(0x02, d, sizeof d) != ESP_OK) return 0;
    int n = d[0] & 0x0F;
    if (n > 2) return 0;
    for (int i = 0; i < n; i++) {
        const uint8_t *f = &d[1 + i * 6];
        p[i].x = (f[2] & 0x0F) << 8 | f[3];              // the chip counts as if the screen
        p[i].y = H - 1 - ((f[0] & 0x0F) << 8 | f[1]);    // stands up, so turn that too
    }
    return n;
}

static void draw_canvas(void)
{
    fill(0, 0, W, H, BLACK);
    fill(0, 0, CORNER, CORNER, RED);
    fill(W - CORNER, 0, CORNER, CORNER, GREEN);
    fill(0, H - CORNER, CORNER, CORNER, BLUE);
    fill(W - CORNER, H - CORNER, CORNER, CORNER, WHITE);
}

static void paint(void)
{
    printf("Paint with a finger. Red, green and blue corners pick a colour, white clears.\n");
    draw_canvas();
    uint16_t colour = ORANGE;
    bool was_down = false, int_checked = false;

    while (1) {
        point_t p[2];
        int n = touch_points(p);

        if (n && !int_checked) {
            int_checked = true;
            printf(gpio_get_level(PIN_TP_INT) == 0 ? "INT wire works\n"
                   : "Touch works, but INT stayed high. Check the TP_INT wire.\n");
        }
        if (n && !was_down) {
            printf("Touched x %d, y %d\n", p[0].x, p[0].y);
            bool left = p[0].x < CORNER, right = p[0].x >= W - CORNER;
            bool top = p[0].y < CORNER, bottom = p[0].y >= H - CORNER;
            if (left && top)     { colour = RED;   printf("Red corner\n"); }
            if (right && top)    { colour = GREEN; printf("Green corner\n"); }
            if (left && bottom)  { colour = BLUE;  printf("Blue corner\n"); }
            if (right && bottom) { draw_canvas();  printf("White corner: cleared\n"); }
        }
        for (int i = 0; i < n; i++)
            fill(p[i].x - 4, p[i].y - 4, 9, 9, i ? WHITE : colour);   // a second finger paints white

        was_down = n > 0;
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

void app_main(void)
{
    screen_init();
    show_colours();
    measure_speed();
    if (touch_init()) paint();
    fill(0, 0, W, H, RED);   // a red screen that stays: the touch chip didn't answer
}
