# 固定的第三方组件

`esp_codec_dev/` 来自 Espressif 官方组件仓库 1.3.4，保留原始源码和 Apache-2.0 LICENSE，只保留下述必要兼容补丁。该版本与本机 ESP-IDF ES8311 示例的依赖下限一致。

- 来源：https://components.espressif.com/components/espressif/esp_codec_dev/versions/1.3.4
- 压缩包 SHA-256：`c260abb0ce67716b7dabedd2d3c2a6cfdbc4d209d910065999f6eea261f1849b`
- 上游提交：`60054d26e02b358de2ac3db0d2b631a46ae240b8`，路径 `components/esp_codec_dev`。
- 使用本地源码固定版本，可继续以 `IDF_COMPONENT_MANAGER=0` 编译；不要求构建时动态下载。

仅编译依赖不会初始化音频。当前固件仍保持 GPIO14 codec 电源关闭，未调用音频读写；提示音驱动现已接入，但默认调试禁声构建不调用音频初始化/播放。

ESP-IDF 6.1 的 SPI/I2C/I2S/GPIO 拆分依赖由项目根 CMakeLists.txt 显式链接补齐；1.3.4 只声明旧 driver 汇总依赖，单独使用该声明会缺少 driver/spi_common.h。此兼容调整位于项目层，除下述一行补丁外，上游文件保持原样。

兼容补丁：`platform/audio_codec_ctrl_spi.c` 显式包含 `esp_idf_version.h`。其版本分支使用 ESP_IDF_VERSION_VAL，旧版依赖 SPI 头间接提供该宏，IDF 6 已不再提供。保留上游版权与许可证，未改变驱动行为。原始包的 81 文件初始一致性检查仍可用于追溯补丁前内容。
