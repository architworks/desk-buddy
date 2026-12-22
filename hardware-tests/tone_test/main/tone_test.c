#include <stdio.h>
#include <math.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/i2s_std.h"

// Our wiring, from step 4a
#define PIN_DIN  7
#define PIN_BCLK 15
#define PIN_LRC  16

#define RATE   16000     // samples per second
#define FRAMES 256       // samples per write (16 ms of sound)
#define VOLUME 6000      // out of 32767, about 20%: gentle on the speaker

static i2s_chan_handle_t tx;
static int16_t buf[FRAMES * 2];   // left, right, left, right...
static float phase = 0;

// Play one frequency for some milliseconds (freq 0 = silence)
static void play(float freq, int ms)
{
    float step = 2.0f * (float)M_PI * freq / RATE;   // how far round the wave each sample moves
    int writes = (RATE * ms / 1000) / FRAMES;
    for (int w = 0; w < writes; w++) {
        for (int i = 0; i < FRAMES; i++) {
            int16_t s = (freq > 0) ? (int16_t)(VOLUME * sinf(phase)) : 0;
            phase += step;
            if (phase > 2.0f * (float)M_PI) phase -= 2.0f * (float)M_PI;
            buf[2 * i]     = s;   // left slot
            buf[2 * i + 1] = s;   // right slot
        }
        size_t written;
        i2s_channel_write(tx, buf, sizeof(buf), &written, 1000);
    }
}

void app_main(void)
{
    // 1. Ask for an I2S controller, as master, transmit only
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    chan_cfg.auto_clear_after_cb = true;   // send silence if we ever run out of data
    ESP_ERROR_CHECK(i2s_new_channel(&chan_cfg, &tx, NULL));

    // 2. Speed, sample format, pins
    i2s_std_config_t cfg = {
        .clk_cfg  = I2S_STD_CLK_DEFAULT_CONFIG(RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,   // the MAX98357A needs no master clock
            .bclk = PIN_BCLK,
            .ws   = PIN_LRC,
            .dout = PIN_DIN,
            .din  = I2S_GPIO_UNUSED,   // nothing to receive
        },
    };
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(tx, &cfg));
    ESP_ERROR_CHECK(i2s_channel_enable(tx));

    const float scale[8] = { 261.6f, 293.7f, 329.6f, 349.2f, 392.0f, 440.0f, 493.9f, 523.3f };

    while (1) {
        printf("440 Hz\n");  play(440, 1000);  play(0, 500);
        printf("880 Hz\n");  play(880, 1000);  play(0, 500);
        printf("Scale\n");
        for (int i = 0; i < 8; i++) play(scale[i], 300);
        play(0, 1500);
    }
}