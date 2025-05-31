
#include "host/ble_hs.h"

extern const struct ble_gatt_svc_def sim_data_svc_def;
extern void (*sim_data_cb)(uint8_t *buf, uint16_t size);
