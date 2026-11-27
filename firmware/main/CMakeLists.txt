idf_component_register(SRCS "box0.c" "box0_protocol.c" "box0_audio.c" "box0_power.c" "box0_ui.c" "box0_fish_motion.c" "box0_aquarium.c" INCLUDE_DIRS "."
    REQUIRES esp_codec_dev bt nvs_flash esp_adc esp_driver_gpio esp_driver_spi esp_driver_i2c esp_driver_i2s esp_lcd esp_lvgl_port lvgl)

# Explicit test image; production builds must set -DBOX0_AQUARIUM_BENCHMARK=OFF.
if(BOX0_AQUARIUM_BENCHMARK STREQUAL "UI")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE BOX0_AQUARIUM_UI_BENCHMARK=1)
elseif(BOX0_AQUARIUM_BENCHMARK)
    target_sources(${COMPONENT_LIB} PRIVATE "box0_aquarium_benchmark.c")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE BOX0_AQUARIUM_BENCHMARK=1)
endif()

# The per-pixel scene renderer needs release optimization even in a debug application.
set_source_files_properties("box0_aquarium.c" PROPERTIES COMPILE_OPTIONS "-O3")
