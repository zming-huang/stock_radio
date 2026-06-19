idf_component_register(
    SRCS "epaper_driver.c" "font_8x16_data.c" "chinese_16x16_data.c"
    INCLUDE_DIRS "."
    REQUIRES driver
)
