#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_st7789.h"
#include "esp_heap_caps.h"

// Our wiring: the same numbers as the table in step 2b
#define PIN_SCLK 21   // SCL = SPI clock
#define PIN_MOSI 47   // SDA = SPI data
#define PIN_CS   41   // chip select
#define PIN_DC   40   // data / command
#define PIN_RST  45   // reset
#define PIN_BLK  42   // backlight

#define W 240
#define H 240
#define LINES 20      // draw 20 rows at a time

// Fill the whole screen, 20 rows at a time, with copies of one row
static void draw_rows(esp_lcd_panel_handle_t panel, uint16_t *buf, const uint16_t *row)
{
    for (int y = 0; y < LINES; y++)
        for (int x = 0; x < W; x++)
            buf[y * W + x] = row[x];
    for (int y = 0; y < H; y += LINES)
        esp_lcd_panel_draw_bitmap(panel, 0, y, W, y + LINES, buf);
}

void app_main(void)
{
    // 1. Backlight pin: a plain output, off for now
    gpio_config_t bl = { .pin_bit_mask = 1ULL << PIN_BLK, .mode = GPIO_MODE_OUTPUT };
    gpio_config(&bl);
    gpio_set_level(PIN_BLK, 0);

    // 2. Start the SPI controller and route its clock and data to our pins
    spi_bus_config_t bus = {
        .sclk_io_num = PIN_SCLK,
        .mosi_io_num = PIN_MOSI,
        .miso_io_num = -1,          // the screen never talks back
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = W * LINES * 2,
    };
    ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO));

    // 3. Describe how this screen talks: CS and DC pins, speed, mode
    esp_lcd_panel_io_handle_t io;
    esp_lcd_panel_io_spi_config_t io_cfg = {
        .cs_gpio_num = PIN_CS,
        .dc_gpio_num = PIN_DC,
        .spi_mode = 0,
        .pclk_hz = 40 * 1000 * 1000, // 40 MHz clock
        .trans_queue_depth = 10,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)SPI2_HOST, &io_cfg, &io));

    // 4. Load the ST7789 driver on top of that link
    esp_lcd_panel_handle_t panel;
    esp_lcd_panel_dev_config_t panel_cfg = {
        .reset_gpio_num = PIN_RST,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .data_endian = LCD_RGB_DATA_ENDIAN_LITTLE,
        .bits_per_pixel = 16,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_st7789(io, &panel_cfg, &panel));

    // 5. Wake the screen up
    esp_lcd_panel_reset(panel);             // pulses RES low, then high
    esp_lcd_panel_init(panel);              // sends the ST7789 start-up commands
    esp_lcd_panel_invert_color(panel, true); // IPS panels need this
    esp_lcd_panel_disp_on_off(panel, true);
    gpio_set_level(PIN_BLK, 1);             // light on
    printf("Screen is on\n");

    // 6. A buffer for 20 rows, in memory the SPI hardware can read directly
    uint16_t *buf = heap_caps_malloc(W * LINES * 2, MALLOC_CAP_DMA);
    uint16_t row[W];

    // Colours in RGB565: red, orange, yellow, green, cyan, blue, magenta, white
    const uint16_t bars[8] = { 0xF800, 0xFD20, 0xFFE0, 0x07E0, 0x07FF, 0x001F, 0xF81F, 0xFFFF };
    const uint16_t solids[3] = { 0xF800, 0x07E0, 0x001F };
    const char *names[3] = { "red", "green", "blue" };

    while (1) {
        for (int x = 0; x < W; x++) row[x] = bars[x / 30];
        draw_rows(panel, buf, row);
        printf("Colour bars\n");
        vTaskDelay(pdMS_TO_TICKS(3000));

        for (int i = 0; i < 3; i++) {
            for (int x = 0; x < W; x++) row[x] = solids[i];
            draw_rows(panel, buf, row);
            printf("All %s\n", names[i]);
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
    }
}