idf_component_register(SRCS "box0.c" "box0_protocol.c" "box0_audio.c" "box0_power.c" "box0_ui.c" "box0_fish_motion.c" INCLUDE_DIRS "."
    REQUIRES esp_codec_dev bt nvs_flash esp_adc esp_driver_gpio esp_driver_spi esp_driver_i2c esp_driver_i2s esp_lcd esp_lvgl_port lvgl)
