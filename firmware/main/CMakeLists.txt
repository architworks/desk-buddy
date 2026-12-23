idf_component_register(SRCS "buddy.c" "state.c" "settings.c" "wifi.c" "setup_page.c" "link.c"
                            "ears.c" "speaker.c" "timers.c" "weather.c"
                            "ui.c" "icons.c" "sky.c" "acts.c" "controls.c" "face.c" "moods.c" "props.c" "shapes.c" "draw.c" "text.c" "font.c" "screen.c" "touch.c"
                       INCLUDE_DIRS "."
                       EMBED_TXTFILES "setup.html"
                       REQUIRES esp_lcd esp_driver_gpio esp_driver_ledc esp_driver_spi esp_driver_i2c esp_driver_i2s esp_timer esp_hw_support
                                esp_wifi esp_netif esp_event nvs_flash esp_http_server esp_http_client esp_app_format
                                esp_partition esp_ringbuf mbedtls app_update
                                espressif__esp_lcd_st7796 espressif__esp-sr espressif__esp_websocket_client espressif__cjson)

# Let the compiler take shortcuts with decimal numbers in the drawing code.
# The results differ by far less than a pixel, and it runs faster.
set_source_files_properties(draw.c PROPERTIES COMPILE_OPTIONS -ffast-math)
