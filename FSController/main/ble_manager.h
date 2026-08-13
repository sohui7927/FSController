
#include "esp_system.h"

#include <stdbool.h>

struct hid_task_param{
    uint16_t conn_handle;
    esp_err_t (*notify_report)(uint16_t conn_handle, uint8_t *report, uint16_t report_len);
    // trueになったらhid_taskはstoppedを立ててからvTaskDelete(NULL)で終了すること。
    // シャットダウン時にhid_taskを外部からvTaskDeleteすると、NimBLEホストの
    // ミューテックスを保持したまま消えてnimble_port_stop()が永久にブロックしうるため、
    // 協調的に停止させる。
    volatile bool stop_requested;
    volatile bool stopped;
};

esp_err_t start_ble_hid(void (*hid_task)(struct hid_task_param*), uint8_t *report, uint8_t report_id, uint16_t report_len, const uint8_t *report_map, uint16_t report_map_len, void (*rev_simdata_cb)(uint8_t*, uint16_t));

/**
 * BLEを停止する。過放電時のシャットダウン手順から呼ぶ。
 * hid_taskを協調的に止め、再広告を抑止した上で nimble_port_stop() を呼ぶ。
 * 接続中であれば ble_hs_stop() が内部で切断するので、個別の切断処理は不要。
 * @note NimBLEホストタスク以外から呼ぶこと(ホストタスクから呼ぶと自己デッドロックする)
 */
esp_err_t ble_shutdown(void);
