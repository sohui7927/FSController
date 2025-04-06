#include "ble_device_info.h"

#define DEVICE_INFO_UUID16 0x180A //org.bluetooth.service.device_information
#define CHR_MODEL_NUMBER_UUID16 0x2A24 //org.bluetooth.characteristic.model_number_string

const char model_number_str[] = "esp32-solo-1";

static int chr_model_number_access_handler(uint16_t conn_handle, uint16_t attr_handle, struct ble_gatt_access_ctxt *ctxt, void *arg);

const struct ble_gatt_svc_def device_info_svc_def = {
    .type = BLE_GATT_SVC_TYPE_PRIMARY,
    .uuid = BLE_UUID16_DECLARE(DEVICE_INFO_UUID16),
    .characteristics = (struct ble_gatt_chr_def[]){
        {
            .uuid = BLE_UUID16_DECLARE(CHR_MODEL_NUMBER_UUID16),
            .access_cb = chr_model_number_access_handler,
            .flags = BLE_GATT_CHR_F_READ,
        },{
            0
        }
    },
};

static int chr_model_number_access_handler(uint16_t conn_handle, uint16_t attr_handle, struct ble_gatt_access_ctxt *ctxt, void *arg){
    int rc;
    switch (ctxt->op) {
    case BLE_GATT_ACCESS_OP_READ_CHR:
        rc = os_mbuf_append(ctxt->om, model_number_str, sizeof(model_number_str));
        return rc == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    case BLE_GATT_ACCESS_OP_WRITE_CHR:
        return BLE_ATT_ERR_WRITE_NOT_PERMITTED;
    }
    return BLE_ATT_ERR_UNLIKELY;
}
