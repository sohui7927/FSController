#include "ble_sim_data.h"

//da21bd9b-a938-4f3c-9cda-63c426d0548f
#define SIM_DATA_UUID128 0x8f, 0x54, 0xd0, 0x26, 0xc4, 0x63, 0xda, 0x9c, 0x3c, 0x4f, 0x38, 0xa9, 0x9b, 0xbd, 0x21, 0xda
//da21bd9c-a938-4f3c-9cda-63c426d0548f
#define CHR_DATA_WRITE_UUID128 0x8f, 0x54, 0xd0, 0x26, 0xc4, 0x63, 0xda, 0x9c, 0x3c, 0x4f, 0x38, 0xa9, 0x9c, 0xbd, 0x21, 0xda

static int chr_data_write_access_handler(uint16_t conn_handle, uint16_t attr_handle, struct ble_gatt_access_ctxt *ctxt, void *arg);

static uint8_t recv_buf[512];
static void do_nothing(uint8_t *buf, uint16_t size){}
void (*sim_data_cb)(uint8_t *buf, uint16_t size)=do_nothing;

const struct ble_gatt_svc_def sim_data_svc_def = {
    .uuid = BLE_UUID128_DECLARE(SIM_DATA_UUID128),
    .type = BLE_GATT_SVC_TYPE_PRIMARY,
    .characteristics = (struct ble_gatt_chr_def[]){
        {
            .uuid = BLE_UUID128_DECLARE(CHR_DATA_WRITE_UUID128),
            .access_cb = chr_data_write_access_handler,
            .flags = BLE_GATT_CHR_F_WRITE_NO_RSP,
        },{
            0
        },
    },
};

static int chr_data_write_access_handler(uint16_t conn_handle, uint16_t attr_handle, struct ble_gatt_access_ctxt *ctxt, void *arg){
    int rc;
    uint16_t len;
    switch (ctxt->op) {
    case BLE_GATT_ACCESS_OP_READ_CHR:
        return BLE_ATT_ERR_READ_NOT_PERMITTED;
    case BLE_GATT_ACCESS_OP_WRITE_CHR:
        rc = ble_hs_mbuf_to_flat(ctxt->om, recv_buf, sizeof(recv_buf), &len);
        if(rc)
            return rc==BLE_HS_EMSGSIZE ? BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN : BLE_ATT_ERR_UNLIKELY;
        sim_data_cb(recv_buf, len);
        return 0;
    }
    return BLE_ATT_ERR_UNLIKELY;
}
