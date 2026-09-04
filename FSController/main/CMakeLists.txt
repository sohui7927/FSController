idf_component_register(SRCS "encoder_bank.c" "battery_monitor.c" "inputs.c" "font.c" "lcd_manager.c" "display_sim_data.c" "ble_sim_data.c" "ble_battery.c" "ble_device_info.c" "ble_hid.c" "ble_manager.c" "main.c"
                    INCLUDE_DIRS ""
                    REQUIRES esp_hid esp_driver_spi esp_driver_gpio esp_adc esp_driver_pcnt
                    PRIV_REQUIRES bt nvs_flash)
