idf_component_register(SRCS "esp_lvgl_mipi_spi.c" "esp_lvgl_mipi_spi_lock.c"
    REQUIRES lvgl esp_driver_spi esp_driver_gpio esp_driver_ledc esp_timer
    INCLUDE_DIRS "include")
