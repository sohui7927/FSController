
#include "esp_system.h"

struct hid_task_param{
    uint16_t conn_handle;
    esp_err_t (*notify_report)(uint16_t conn_handle, uint8_t *report, uint16_t report_len);
};

esp_err_t start_ble_hid(void (*hid_task)(struct hid_task_param*), uint8_t *report, uint8_t report_id, uint16_t report_len, uint8_t *report_map, uint16_t report_map_len, uint8_t *output_report, uint8_t output_report_id, uint16_t output_report_len, void (*rev_output_report_event_cb)(uint8_t *, uint16_t));
