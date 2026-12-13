idf_component_register(
    SRCS
        "main.c"
        "pmu_axp2101.c"
        "imu_qmi8658.c"
        "nav_ble.c"
        "ui_nav.c"
        "font_hk_16.c"
        "moto_icon.c"
    INCLUDE_DIRS "."
    REQUIRES bt nvs_flash esp_timer esp_driver_gpio esp_driver_i2c
)
