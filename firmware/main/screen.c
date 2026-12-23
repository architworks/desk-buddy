#include "screen.h"
#include "esp_attr.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_st7789.h"

// Same wiring as lcd_test
#define PIN_SCLK 21
#define PIN_MOSI 47
#define PIN_CS   41
#define PIN_DC   40
#define PIN_RST  45
#define PIN_BLK  42

#define LCD_NOP 0x00   // the ST7789's "do nothing" command

// 240 x 240 x 2 = 115,200 bytes. That is a third of the chip's own memory, which
// Wi-Fi and the wake word need more, so the picture lives in PSRAM.
EXT_RAM_BSS_ATTR __attribute__((aligned(64))) uint16_t picture[SCREEN_H][SCREEN_W];

static esp_lcd_panel_io_handle_t io;
static esp_lcd_panel_handle_t panel;

// The same five steps as lcd_test
void screen_init(void)
{
    // 1. Backlight off for now
    gpio_config_t bl = { .pin_bit_mask = 1ULL << PIN_BLK, .mode = GPIO_MODE_OUTPUT };
    ESP_ERROR_CHECK(gpio_config(&bl));
    gpio_set_level(PIN_BLK, 0);

    // 2. The SPI bus. The driver cuts the picture into 40-row pieces for us.
    spi_bus_config_t bus = {
        .sclk_io_num = PIN_SCLK,
        .mosi_io_num = PIN_MOSI,
        .miso_io_num = -1,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = SCREEN_W * 40 * 2,
    };
    ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO));

    // 3. How this screen talks
    esp_lcd_panel_io_spi_config_t io_cfg = {
        .cs_gpio_num = PIN_CS,
        .dc_gpio_num = PIN_DC,
        .spi_mode = 0,
        .pclk_hz = 40 * 1000 * 1000,
        .trans_queue_depth = 10,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
        .flags.psram_dma_direct = 1,   // send straight from PSRAM, without a copy
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)SPI2_HOST, &io_cfg, &io));

    // 4. The ST7789 driver
    esp_lcd_panel_dev_config_t panel_cfg = {
        .reset_gpio_num = PIN_RST,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .data_endian = LCD_RGB_DATA_ENDIAN_LITTLE,
        .bits_per_pixel = 16,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_st7789(io, &panel_cfg, &panel));

    // 5. Wake it up
    ESP_ERROR_CHECK(esp_lcd_panel_reset(panel));
    ESP_ERROR_CHECK(esp_lcd_panel_init(panel));
    ESP_ERROR_CHECK(esp_lcd_panel_invert_color(panel, true));
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(panel, true));
}

void screen_show(int top, int bottom)
{
    // The PSRAM's cache works in blocks of 64 bytes, and two rows are 15 blocks
    top &= ~1;
    bottom |= 1;
    ESP_ERROR_CHECK(esp_lcd_panel_draw_bitmap(panel, 0, top, SCREEN_W, bottom + 1, picture[top]));

    // draw_bitmap returns while pixels are still being sent. The driver sends a
    // command only once they have all gone, so an empty command makes us wait.
    // Without it, we could start changing the picture while it is still leaving.
    ESP_ERROR_CHECK(esp_lcd_panel_io_tx_param(io, LCD_NOP, NULL, 0));

    gpio_set_level(PIN_BLK, 1);   // light on once there is something to see
}
