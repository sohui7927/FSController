#include "ble_device_info.h"

#define DEVICE_INFO_UUID16 0x180A //org.bluetooth.service.device_information
#define CHR_MODEL_NUMBER_UUID16 0x2A24 //org.bluetooth.characteristic.model_number_string
#define CHR_SERIAL_NUMBER_UUID16 0x2A25 //org.bluetooth.characteristic.serial_number_string
#define CHR_PNP_ID_UUID16 0x2A50 //org.bluetooth.characteristic.pnp_id

const char model_number_str[] = "esp32-solo-1";
const char serial_number_str[] = "1234";
struct pnp_id_data_t{
    uint8_t vendor_id_source;
    uint16_t vendor_id;
    uint16_t product_id;
    uint16_t version;
};
struct pnp_id_data_t pnp_id = {0x02, 0x1234, 0xABCD, 0x0001};

static int chr_model_number_access_handler(uint16_t conn_handle, uint16_t attr_handle, struct ble_gatt_access_ctxt *ctxt, void *arg);
static int chr_serial_number_access_handler(uint16_t conn_handle, uint16_t attr_handle, struct ble_gatt_access_ctxt *ctxt, void *arg);
static int chr_pnp_id_access_handler(uint16_t conn_handle, uint16_t attr_handle, struct ble_gatt_access_ctxt *ctxt, void *arg);

const struct ble_gatt_svc_def device_info_svc_def = {
    .type = BLE_GATT_SVC_TYPE_PRIMARY,
    .uuid = BLE_UUID16_DECLARE(DEVICE_INFO_UUID16),
    .characteristics = (struct ble_gatt_chr_def[]){
        {
            .uuid = BLE_UUID16_DECLARE(CHR_MODEL_NUMBER_UUID16),
            .access_cb = chr_model_number_access_handler,
            .flags = BLE_GATT_CHR_F_READ,
        },{
            .uuid = BLE_UUID16_DECLARE(CHR_SERIAL_NUMBER_UUID16),
            .access_cb = chr_serial_number_access_handler,
            .flags = BLE_GATT_CHR_F_READ,
        },{
            .uuid = BLE_UUID16_DECLARE(CHR_PNP_ID_UUID16),
            .access_cb = chr_pnp_id_access_handler,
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

static int chr_serial_number_access_handler(uint16_t conn_handle, uint16_t attr_handle, struct ble_gatt_access_ctxt *ctxt, void *arg){
    int rc;
    switch (ctxt->op) {
    case BLE_GATT_ACCESS_OP_READ_CHR:
        rc = os_mbuf_append(ctxt->om, serial_number_str, sizeof(serial_number_str));
        return rc == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    case BLE_GATT_ACCESS_OP_WRITE_CHR:
        return BLE_ATT_ERR_WRITE_NOT_PERMITTED;
    }
    return BLE_ATT_ERR_UNLIKELY;
}

static int chr_pnp_id_access_handler(uint16_t conn_handle, uint16_t attr_handle, struct ble_gatt_access_ctxt *ctxt, void *arg){
    int rc;
    switch (ctxt->op) {
    case BLE_GATT_ACCESS_OP_READ_CHR:
        rc = os_mbuf_append(ctxt->om, &pnp_id, sizeof(pnp_id));
        return rc == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    case BLE_GATT_ACCESS_OP_WRITE_CHR:
        return BLE_ATT_ERR_WRITE_NOT_PERMITTED;
    }
    return BLE_ATT_ERR_UNLIKELY;
}
