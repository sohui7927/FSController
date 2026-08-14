
#include "host/ble_hs.h"

#define SVC_HID_UUID16 0x1812

struct hid_callback{
    void (*enter_suspend_event_cb)(void);
    void (*exit_suspend_event_cb)(void);
};

extern const struct ble_gatt_svc_def hid_svc_def;

void init_hid(uint8_t *report, uint8_t report_id, uint16_t report_len, const uint8_t *report_map, uint16_t report_map_len, struct hid_callback *hid_callback);
esp_err_t notify_report(uint16_t conn_handle, uint8_t *report, uint16_t report_len);
bool is_chr_report_val_handle(uint16_t att_handle);
