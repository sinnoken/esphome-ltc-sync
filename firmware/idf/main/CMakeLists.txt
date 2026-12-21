idf_component_register(
    SRCS "main.cpp" "nvs_store.cpp" "config.cpp" "settings_file.cpp" "console.cpp" "../../../components/ltc_gen/ltc_device.cpp" "../../../components/ltc_gen/ltc_device_radio.cpp" "../../../components/ltc_gen/ltc_device_sched.cpp" "../../../components/ltc_gen/ltc_device_settings.cpp" "../../../components/ltc_gen/ltc_device_status.cpp" "../../../components/ltc_gen/ltc_audio.cpp"
    INCLUDE_DIRS "." "../../../components/ltc_gen"
    REQUIRES console nvs_flash esp_wifi esp_hw_support esp_driver_usb_serial_jtag esp_driver_rmt esp_driver_gpio esp_driver_tsens esp_adc esp_timer esp_event esp_netif esp_driver_i2s
)

# ESP-IDF 5.5 預設已是 gnu++23（gnu++2b），高於 C++17；這行保證不會被降到更低。
# 共用 header 只需要 C++17。
target_compile_options(${COMPONENT_LIB} PRIVATE -std=gnu++17)
