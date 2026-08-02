
#include "host/ble_hs.h"

extern const struct ble_gatt_svc_def battery_svc_def;

esp_err_t notify_battery_level(uint16_t conn_handle, uint8_t level);
