idf_component_register(
    SRCS "main.cpp" "native_host.cpp" "nvs_store.cpp" "config.cpp" "settings_file.cpp" "console.cpp" "../../../components/ltc_gen/ltc_device.cpp" "../../../components/ltc_gen/ltc_device_radio.cpp" "../../../components/ltc_gen/ltc_device_sched.cpp" "../../../components/ltc_gen/ltc_device_window.cpp" "../../../components/ltc_gen/ltc_device_power.cpp" "../../../components/ltc_gen/ltc_device_base.cpp" "../../../components/ltc_gen/ltc_device_settings.cpp" "../../../components/ltc_gen/ltc_device_status.cpp" "../../../components/ltc_gen/ltc_audio.cpp"
    INCLUDE_DIRS "." "../../../components/ltc_gen"
    REQUIRES console nvs_flash esp_wifi esp_hw_support esp_driver_usb_serial_jtag esp_driver_rmt esp_driver_gpio esp_driver_tsens esp_adc esp_timer esp_event esp_netif lwip esp_driver_i2s
)

# ESP-IDF 5.5 already defaults to gnu++23 (gnu++2b), above C++17; this line makes sure it is never lowered.
# The shared headers only need C++17.
target_compile_options(${COMPONENT_LIB} PRIVATE -std=gnu++17)
