idf_component_register(
    SRCS "app_main.c"
    INCLUDE_DIRS "."
    REQUIRES xuos_kernel nvs_flash esp_psram esp_timer esp_driver_gpio
)
