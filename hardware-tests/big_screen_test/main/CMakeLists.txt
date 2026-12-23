idf_component_register(SRCS "big_screen_test.c"
                       INCLUDE_DIRS "."
                       REQUIRES esp_lcd esp_driver_gpio esp_driver_spi esp_driver_i2c esp_timer
                                espressif__esp_lcd_st7796)
