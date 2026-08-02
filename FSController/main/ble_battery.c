#include "ble_battery.h"

#define TAG "ble_battery"
#define BATTERY_UUID16 0x180F //org.bluetooth.service.battery_service
#define CHR_BATTERY_LEVEL_UUID16 0x2A19 //org.bluetooth.characteristic.battery_level

static int chr_battery_level_access_handler(uint16_t conn_handle, uint16_t attr_handle, struct ble_gatt_access_ctxt *ctxt, void *arg);

static uint8_t battery_level = 100;//0~100 %

static uint16_t chr_battery_level_val_handle;
const struct ble_gatt_svc_def battery_svc_def = {
    .type = BLE_GATT_SVC_TYPE_PRIMARY,
    .uuid = BLE_UUID16_DECLARE(BATTERY_UUID16),
    .characteristics = (struct ble_gatt_chr_def[]){
        {
            .uuid = BLE_UUID16_DECLARE(CHR_BATTERY_LEVEL_UUID16),
            .val_handle = &chr_battery_level_val_handle,
            .access_cb = chr_battery_level_access_handler,
            .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY,
        },{
            0
        },
    },
};

void set_battery_level(uint8_t level){
    battery_level = level;
    // ble_gatts_chr_updated はCCCD(購読状態)を内部で確認し、購読中の接続にのみNotifyする。
    // 未購読・未接続なら何もしないため、呼び出し側で接続状態を管理する必要は無い。
    ble_gatts_chr_updated(chr_battery_level_val_handle);
}

static int chr_battery_level_access_handler(uint16_t conn_handle, uint16_t attr_handle, struct ble_gatt_access_ctxt *ctxt, void *arg){
    int rc;
    switch (ctxt->op) {
    case BLE_GATT_ACCESS_OP_READ_CHR:
        rc = os_mbuf_append(ctxt->om, &battery_level, sizeof(battery_level));
        return rc == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    case BLE_GATT_ACCESS_OP_WRITE_CHR:
        return BLE_ATT_ERR_WRITE_NOT_PERMITTED;
    }
    return BLE_ATT_ERR_UNLIKELY;
}
