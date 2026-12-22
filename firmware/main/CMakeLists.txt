idf_component_register(SRCS "buddy.c" "face.c" "moods.c" "props.c" "shapes.c" "draw.c" "screen.c"
                       INCLUDE_DIRS "."
                       REQUIRES esp_lcd esp_driver_gpio esp_driver_spi esp_timer esp_hw_support)

# Let the compiler take shortcuts with decimal numbers in the drawing code.
# The results differ by far less than a pixel, and it runs faster.
set_source_files_properties(draw.c PROPERTIES COMPILE_OPTIONS -ffast-math)
