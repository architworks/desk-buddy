#include <stdio.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/i2s_std.h"

// Our wiring, from step 3a
#define PIN_WS  4
#define PIN_SCK 5
#define PIN_SD  6

#define RATE 16000          // samples per second
#define N    (RATE / 10)    // 100 ms of sound per reading

static int32_t buf[N];

void app_main(void)
{
    // 1. Ask for an I2S controller, as master (we drive the clocks), receive only
    i2s_chan_handle_t rx;
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    ESP_ERROR_CHECK(i2s_new_channel(&chan_cfg, NULL, &rx));

    // 2. Describe the conversation: speed, sample format, pins
    i2s_std_config_t cfg = {
        .clk_cfg  = I2S_STD_CLK_DEFAULT_CONFIG(RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_MONO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,   // the INMP441 needs no master clock
            .bclk = PIN_SCK,
            .ws   = PIN_WS,
            .dout = I2S_GPIO_UNUSED,   // nothing to send
            .din  = PIN_SD,
        },
    };
    cfg.slot_cfg.slot_mask = I2S_STD_SLOT_LEFT;  // L/R is tied to GND = left slot
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(rx, &cfg));

    // 3. Start the clocks
    ESP_ERROR_CHECK(i2s_channel_enable(rx));
    printf("Mic running. Stay quiet, then talk, then clap.\n");

    while (1) {
        // 4. Wait for 100 ms of samples
        size_t got = 0;
        ESP_ERROR_CHECK(i2s_channel_read(rx, buf, sizeof(buf), &got, 1000));
        int n = got / sizeof(int32_t);
        if (n == 0) continue;

        // 5. Each 32-bit slot holds a 24-bit sample at the top: shift it down
        int64_t sum = 0;
        for (int i = 0; i < n; i++) { buf[i] >>= 8; sum += buf[i]; }
        int32_t mean = sum / n;            // the mic's small fixed offset

        // 6. Loudness = average distance from that offset
        int64_t dev = 0;
        for (int i = 0; i < n; i++) dev += llabs((int64_t)buf[i] - mean);
        int level = dev / n;

        int bars = level / 25000;
        if (bars > 50) bars = 50;
        printf("level %7d |%.*s\n", level, bars,
               "##################################################");
    }
}