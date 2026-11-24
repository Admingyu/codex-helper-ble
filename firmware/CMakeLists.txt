cmake_minimum_required(VERSION 3.22)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(box0_ble_probe)

# esp_codec_dev 1.3.4 使用旧 driver 汇总依赖；IDF 6 将驱动分拆为独立组件。
# 在项目层补充真实依赖，保留固定第三方源码不变；验证示例：idf.py -C firmware build。
idf_component_get_property(box0_codec_library esp_codec_dev COMPONENT_LIB)
target_link_libraries(${box0_codec_library} PRIVATE
    idf::esp_driver_spi idf::esp_driver_i2c idf::esp_driver_i2s idf::esp_driver_gpio)
