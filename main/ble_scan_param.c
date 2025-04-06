#include "ble_scan_param.h"

#define SCAN_PARAM_UUID16 0x1813 //org.bluetooth.service.scan_parameters
#define CHR_SCAN_INT_WINDOW_UUID16 0x2A4F //org.bluetooth.characteristic.scan_interval_window
#define CHR_SCAN_REFRESH_UUID16 0x2A31 //org.bluetooth.characteristic.scan_refresh

static int chr_scan_int_window_access_handler(uint16_t conn_handle, uint16_t attr_handle, struct ble_gatt_access_ctxt *ctxt, void *arg);

struct chr_scan_int_window_val{
    uint16_t interval;
    uint16_t window;
};
static struct chr_scan_int_window_val chr_scan_int_window = {
    .interval = 0x0640, //0x0640 = 1600 = 1000ms/0.625ms
    .window = 0x0640, //0x0640 = 1600 = 1000ms/0.625ms
};

static uint16_t chr_scan_refresh_val_handle;
const struct ble_gatt_svc_def scan_param_svc_def = {
    .uuid = BLE_UUID16_DECLARE(SCAN_PARAM_UUID16),
    .type = BLE_ATT_UUID_PRIMARY_SERVICE,
    .characteristics = (struct ble_gatt_chr_def[]){
        {
            .uuid = BLE_UUID16_DECLARE(CHR_SCAN_INT_WINDOW_UUID16),
            .access_cb = chr_scan_int_window_access_handler,
            .flags = BLE_GATT_CHR_F_WRITE_NO_RSP,
        },{
            .uuid = BLE_UUID16_DECLARE(CHR_SCAN_INT_WINDOW_UUID16),
            .val_handle = &chr_scan_refresh_val_handle,
            .flags = BLE_GATT_CHR_F_NOTIFY,
        },{
            0
        },
    },
};


static int chr_scan_int_window_access_handler(uint16_t conn_handle, uint16_t attr_handle, struct ble_gatt_access_ctxt *ctxt, void *arg){
    int rc;
    uint16_t len;
    switch (ctxt->op) {
    case BLE_GATT_ACCESS_OP_READ_CHR:
        return BLE_ATT_ERR_READ_NOT_PERMITTED;
    case BLE_GATT_ACCESS_OP_WRITE_CHR:
        rc = ble_hs_mbuf_to_flat(ctxt->om, &chr_scan_int_window, sizeof(chr_scan_int_window), &len);
        //generate callback event if necessary
        return rc==0 ? 0 : (rc==BLE_HS_EMSGSIZE ? BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN : BLE_ATT_ERR_UNLIKELY);
    }
    return BLE_ATT_ERR_UNLIKELY;
}
