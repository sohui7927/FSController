idf_component_register(SRCS "display_sim_data.c" "ble_sim_data.c" "ble_battery.c" "ble_device_info.c" "ble_hid.c" "ble_manager.c" "main.c"
                    INCLUDE_DIRS ""
                    REQUIRES esp_hid
                    PRIV_REQUIRES bt nvs_flash)
