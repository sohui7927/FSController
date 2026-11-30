#include "ble_battery.h"

#define TAG "ble_battery"
#define BATTERY_UUID16 0x180F //org.bluetooth.service.battery_service
#define CHR_BATTERY_LEVEL_UUID16 0x2A19 //org.bluetooth.characteristic.battery_level
//da21bd9d-a938-4f3c-9cda-63c426d0548f(独自)
// 電池電圧[mV]。uint16リトルエンディアン、READ/NOTIFY。放電カーブの記録(tools/battery_log.py)用。
#define CHR_BATTERY_VOLTAGE_UUID128 0x8f, 0x54, 0xd0, 0x26, 0xc4, 0x63, 0xda, 0x9c, 0x3c, 0x4f, 0x38, 0xa9, 0x9d, 0xbd, 0x21, 0xda

static int chr_battery_level_access_handler(uint16_t conn_handle, uint16_t attr_handle, struct ble_gatt_access_ctxt *ctxt, void *arg);
static int chr_battery_voltage_access_handler(uint16_t conn_handle, uint16_t attr_handle, struct ble_gatt_access_ctxt *ctxt, void *arg);

static uint8_t battery_level = 100;//0~100 %
static uint16_t battery_voltage_mv = 0;// 未測定の間は0

static uint16_t chr_battery_level_val_handle;
static uint16_t chr_battery_voltage_val_handle;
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
            .uuid = BLE_UUID128_DECLARE(CHR_BATTERY_VOLTAGE_UUID128),
            .val_handle = &chr_battery_voltage_val_handle,
            .access_cb = chr_battery_voltage_access_handler,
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
    switch(ctxt->op){
    case BLE_GATT_ACCESS_OP_READ_CHR:
        rc = os_mbuf_append(ctxt->om, &battery_level, sizeof(battery_level));
        return rc == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    case BLE_GATT_ACCESS_OP_WRITE_CHR:
        return BLE_ATT_ERR_WRITE_NOT_PERMITTED;
    }
    return BLE_ATT_ERR_UNLIKELY;
}

void set_battery_voltage(int mv){
    if(mv<0)
        mv = 0;
    if(mv>UINT16_MAX)
        mv = UINT16_MAX;
    battery_voltage_mv = (uint16_t)mv;
    // set_battery_level() と同じく、購読中の接続にだけNotifyされる
    ble_gatts_chr_updated(chr_battery_voltage_val_handle);
}

static int chr_battery_voltage_access_handler(uint16_t conn_handle, uint16_t attr_handle, struct ble_gatt_access_ctxt *ctxt, void *arg){
    int rc;
    uint8_t buf[2];
    switch(ctxt->op){
    case BLE_GATT_ACCESS_OP_READ_CHR:
        buf[0] = (uint8_t)(battery_voltage_mv & 0xFF);
        buf[1] = (uint8_t)(battery_voltage_mv >> 8);
        rc = os_mbuf_append(ctxt->om, buf, sizeof(buf));
        return rc == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    case BLE_GATT_ACCESS_OP_WRITE_CHR:
        return BLE_ATT_ERR_WRITE_NOT_PERMITTED;
    }
    return BLE_ATT_ERR_UNLIKELY;
}
