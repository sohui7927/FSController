#include "ble_hid.h"

#define TAG "HID"
#define CHR_PROTOCOL_MODE_UUID16 0x2A4E //org.bluetooth.characteristic.protocol_mode
#define CHR_REPORT_UUID16 0x2A4D //org.bluetooth.characteristic.report
#define CHR_REPORT_MAP_UUID16 0x2A4B //org.bluetooth.characteristic.report_map
#define CHR_HID_INFO_UUID16 0x2A4A //org.bluetooth.characteristic.hid_information
#define CHR_CONTROL_POINT_UUID16 0x2A4C //org.bluetooth.characteristic.hid_control_point
#define DSC_REPORT_REF_UUID16 0x2908 //org.bluetooth.descriptor.report_reference
#define DSC_EXTERNAL_REPORT_REF_UUID16 0x2907 //org.bluetooth.descriptor.external_report_reference

static int chr_protocol_mode_access_handler(uint16_t conn_handle, uint16_t attr_handle, struct ble_gatt_access_ctxt *ctxt, void *arg);
static int chr_report_access_handler(uint16_t conn_handle, uint16_t attr_handle, struct ble_gatt_access_ctxt *ctxt, void *arg);
static int chr_output_report_access_handler(uint16_t conn_handle, uint16_t attr_handle, struct ble_gatt_access_ctxt *ctxt, void *arg);
static int dsc_report_ref_access_handler(uint16_t conn_handle, uint16_t attr_handle, struct ble_gatt_access_ctxt *ctxt, void *arg);
static int dsc_output_report_ref_access_handler(uint16_t conn_handle, uint16_t attr_handle, struct ble_gatt_access_ctxt *ctxt, void *arg);
static int chr_report_map_access_handler(uint16_t conn_handle, uint16_t attr_handle, struct ble_gatt_access_ctxt *ctxt, void *arg);
static int dsc_external_report_ref_access_handler(uint16_t conn_handle, uint16_t attr_handle, struct ble_gatt_access_ctxt *ctxt, void *arg);
static int chr_hid_info_access_handler(uint16_t conn_handle, uint16_t attr_handle, struct ble_gatt_access_ctxt *ctxt, void *arg);
static int chr_hid_control_point_access_handler(uint16_t conn_handle, uint16_t attr_handle, struct ble_gatt_access_ctxt *ctxt, void *arg);

enum protocol_mode{
    HID_BOOT_PROTOCOL_MODE = 0x00,
    HID_REPORT_PROTOCOL_MODE = 0x01,
};
enum hid_report_type{
    HID_REPORT_TYPE_INPUT_REPORT = 0x01,
    HID_REPORT_TYPE_OUTPUT_REPORT = 0x02,
    HID_REPORT_TYPE_FEATURE_REPORT = 0x03,
};
struct dsc_report_ref{
    uint8_t report_id;
    uint8_t report_type;//enum hid_report_type
};
enum hid_info_flag{
    HID_INFO_REMOTE_WAKE = 0x01,
    HID_INFO_NORMALLY_CONNECTABLE = 0x02,
};
struct hid_info{
    uint16_t bcd_hid;
    uint8_t b_country_code;
    uint8_t flag;//enum hid_info_flag
};
enum hid_control_point{
    HID_CTRL_SUSPEND = 0x00,
    HID_CTRL_EXIT_SUSPEND = 0x01,
};
struct hid_report{
    uint8_t report_id;
    uint8_t *report;//pointer of array
    uint16_t report_len;
};
struct hid_chr_data{
    uint8_t protocol_mode;
    struct hid_report report;
    struct dsc_report_ref dsc_report_ref;
    uint8_t *report_map;//pointer of array
    uint16_t report_map_len;
    uint16_t dsc_external_report_ref;//characteristic UUID for externally referenced characteristic
    struct hid_info hid_info;
    uint8_t hid_control_point;//enum hid_control_point
    struct  hid_report output_report;
};

static struct hid_chr_data hid_chr_vals = {
    .protocol_mode = HID_REPORT_PROTOCOL_MODE,
    .dsc_report_ref = {.report_type = HID_REPORT_TYPE_INPUT_REPORT,},
    .hid_info = {
        .bcd_hid = 0x0111,
        .b_country_code = 0x00,
        .flag = HID_INFO_REMOTE_WAKE | HID_INFO_NORMALLY_CONNECTABLE,
    },
};
static struct hid_callback callback={0};

static uint16_t chr_protocol_mode_val_handle;
static uint16_t chr_report_val_handle;
static uint16_t chr_output_report_val_handle;
static uint16_t chr_report_map_val_handle;
static uint16_t chr_hid_info_val_handle;
static uint16_t chr_hid_control_point_val_handle;
const struct ble_gatt_svc_def hid_svc_def = (struct ble_gatt_svc_def){
    .type = BLE_GATT_SVC_TYPE_PRIMARY,
    .uuid = BLE_UUID16_DECLARE(SVC_HID_UUID16),
    .characteristics = (struct ble_gatt_chr_def[]){
        {//Protocol Mode
            .uuid = BLE_UUID16_DECLARE(CHR_PROTOCOL_MODE_UUID16),
            .access_cb = chr_protocol_mode_access_handler,
            .val_handle = &chr_protocol_mode_val_handle,
            .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_WRITE_NO_RSP,
        }, {//Report
            .uuid = BLE_UUID16_DECLARE(CHR_REPORT_UUID16),
            .access_cb = chr_report_access_handler,
            .val_handle = &chr_report_val_handle,
            .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_NOTIFY,
            .descriptors = (struct ble_gatt_dsc_def[]){
                /*{// Client Characteristic Configuration Descriptor (CCCD)は自動的に設定されるので記述不要 (CCCDはNotify,Indicateを許可するために使われるもの)
#define DSC_CLIENT_CHARA_CONF_UUID16 0x2902 //org.bluetooth.descriptor.gatt.client_characteristic_configuration
                    .uuid = BLE_UUID16_DECLARE(DSC_CLIENT_CHARA_CONF_UUID16),
                }, */{
                    .uuid = BLE_UUID16_DECLARE(DSC_REPORT_REF_UUID16),
                    .access_cb = dsc_report_ref_access_handler,
                    .att_flags = BLE_ATT_F_READ,
                }, {
                    0, // No more descriptor
                }
            },
        }, {//Output Report
            .uuid = BLE_UUID16_DECLARE(CHR_REPORT_UUID16),
            .access_cb = chr_output_report_access_handler,
            .val_handle = &chr_output_report_val_handle,
            .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP,
            .descriptors = (struct ble_gatt_dsc_def[]){
                {
                    .uuid = BLE_UUID16_DECLARE(DSC_REPORT_REF_UUID16),
                    .access_cb = dsc_output_report_ref_access_handler,
                    .att_flags = BLE_ATT_F_READ,
                }, {
                    0, // No more descriptor
                }
            },
        }, {//Report Map
            .uuid = BLE_UUID16_DECLARE(CHR_REPORT_MAP_UUID16),
            .access_cb = chr_report_map_access_handler,
            .val_handle = &chr_report_map_val_handle,
            .flags = BLE_GATT_CHR_F_READ,
            .descriptors = (struct ble_gatt_dsc_def[]){
                {// External Report Reference Characteristic Descriptor  必要あるか？
                    .uuid = BLE_UUID16_DECLARE(DSC_EXTERNAL_REPORT_REF_UUID16),
                    .att_flags = BLE_ATT_F_READ,
                    .access_cb = dsc_external_report_ref_access_handler,
                }, {
                    0, // No more descriptor
                }
            },
        }, {//HID Information
            .uuid = BLE_UUID16_DECLARE(CHR_HID_INFO_UUID16),
            .access_cb = chr_hid_info_access_handler,
            .val_handle = &chr_hid_info_val_handle,
            .flags = BLE_GATT_CHR_F_READ,
        }, {//HID Control Point
            .uuid = BLE_UUID16_DECLARE(CHR_CONTROL_POINT_UUID16),
            .access_cb = chr_hid_control_point_access_handler,
            .val_handle = &chr_hid_control_point_val_handle,
            .flags = BLE_GATT_CHR_F_WRITE_NO_RSP,
        }, {
            0, // No more characteristics
        }
    },
};

void init_hid(uint8_t *report, uint8_t report_id, uint16_t report_len, uint8_t *report_map, uint16_t report_map_len, struct hid_callback *hid_callback, uint8_t *output_report, uint8_t output_report_id, uint16_t output_report_len){
    hid_chr_vals.report = (struct hid_report){
        .report = report,
        .report_id = report_id,
        .report_len = report_len,
    };
    hid_chr_vals.report_map = report_map;
    hid_chr_vals.report_map_len = report_map_len;
    hid_chr_vals.dsc_report_ref.report_id = report_id;
    if(hid_callback!=NULL)
        callback = *hid_callback;
    hid_chr_vals.output_report.report = output_report;
    hid_chr_vals.output_report.report_id = output_report_id;
    hid_chr_vals.output_report.report_len = output_report_len;
}

esp_err_t notify_report(uint16_t conn_handle, uint8_t *report, uint16_t report_len){
    struct os_mbuf *om = ble_hs_mbuf_from_flat(report, report_len);
    if(om==NULL){
        ESP_LOGE(TAG, "ble_hs_mbuf_from_flat failed");
        return ESP_FAIL;
    }
    int rc = ble_gatts_notify_custom(conn_handle, chr_report_val_handle, om);
    if(rc){
        ESP_LOGE(TAG, "ble_gatts_notify_custom failed: %d", rc);
        return ESP_FAIL;
    }
    return ESP_OK;
}

bool is_chr_report_val_handle(uint16_t att_handle){
    return chr_report_val_handle==att_handle;
}

static int chr_protocol_mode_access_handler(uint16_t conn_handle, uint16_t attr_handle, struct ble_gatt_access_ctxt *ctxt, void *arg){
    int rc;
    switch (ctxt->op) {
    case BLE_GATT_ACCESS_OP_READ_CHR:
        rc = os_mbuf_append(ctxt->om, &hid_chr_vals.protocol_mode, sizeof(hid_chr_vals.protocol_mode));
        return rc == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    case BLE_GATT_ACCESS_OP_WRITE_CHR:
        uint8_t val;
        rc = ble_hs_mbuf_to_flat(ctxt->om, &val, sizeof(uint8_t), NULL);
        if(rc != 0)
            return rc==BLE_HS_EMSGSIZE ? BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN : BLE_ATT_ERR_UNLIKELY;
        if(val==HID_BOOT_PROTOCOL_MODE || val==HID_REPORT_PROTOCOL_MODE){
            hid_chr_vals.protocol_mode = val;
            //generate callback event if necessary
            if(val==HID_BOOT_PROTOCOL_MODE){
                ESP_LOGE(TAG, "Unsupported operation: Receive request to set Boot Protocol Mode");
            }
            return 0;
        }
        return BLE_ATT_ERR_UNLIKELY;
    }
    return BLE_ATT_ERR_UNLIKELY;
}
static int chr_report_access_handler(uint16_t conn_handle, uint16_t attr_handle, struct ble_gatt_access_ctxt *ctxt, void *arg){
    int rc;
    uint8_t buf[BLE_ATT_ATTR_MAX_LEN];
    uint16_t len;
    switch (ctxt->op) {
    case BLE_GATT_ACCESS_OP_READ_CHR:
        if(os_mbuf_append(ctxt->om, &hid_chr_vals.report.report_id, sizeof(hid_chr_vals.report.report_id)))
            return BLE_ATT_ERR_INSUFFICIENT_RES;
        rc = os_mbuf_append(ctxt->om, hid_chr_vals.report.report, hid_chr_vals.report.report_len);
        return rc == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    case BLE_GATT_ACCESS_OP_WRITE_CHR:
        rc = ble_hs_mbuf_to_flat(ctxt->om, buf, sizeof(buf), &len);
        //generate callback event if necessary
        ESP_LOGE(TAG, "Unsupported operation: Receive write operation to report");
        return rc==0 ? 0 : (rc==BLE_HS_EMSGSIZE ? BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN : BLE_ATT_ERR_UNLIKELY);
    }
    return BLE_ATT_ERR_UNLIKELY;
}

static int chr_output_report_access_handler(uint16_t conn_handle, uint16_t attr_handle, struct ble_gatt_access_ctxt *ctxt, void *arg){
    int rc;
    uint8_t buf[BLE_ATT_ATTR_MAX_LEN];
    uint16_t len;
    switch (ctxt->op) {
    case BLE_GATT_ACCESS_OP_READ_CHR:
        if(os_mbuf_append(ctxt->om, &hid_chr_vals.output_report.report_id, sizeof(hid_chr_vals.output_report.report_id)))
            return BLE_ATT_ERR_INSUFFICIENT_RES;
        rc = os_mbuf_append(ctxt->om, hid_chr_vals.output_report.report, hid_chr_vals.output_report.report_len);
        return rc == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    case BLE_GATT_ACCESS_OP_WRITE_CHR:
        rc = ble_hs_mbuf_to_flat(ctxt->om, buf, sizeof(buf), &len);
        if(rc)
            return rc==BLE_HS_EMSGSIZE ? BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN : BLE_ATT_ERR_UNLIKELY;
        //generate callback event if necessary
        // ESP_LOGE(TAG, "Unsupported operation: Receive write operation to report");
        if(len!=hid_chr_vals.output_report.report_len){
            ESP_LOGE(TAG, "Unexpected length of received output report: %d", len);
        }else{
            memcpy(hid_chr_vals.output_report.report, buf, len);
            callback.rev_output_report_event_cb(hid_chr_vals.output_report.report, len);
        }
        return 0;
    }
    return BLE_ATT_ERR_UNLIKELY;
}
static int dsc_report_ref_access_handler(uint16_t conn_handle, uint16_t attr_handle, struct ble_gatt_access_ctxt *ctxt, void *arg){
    int rc;
    switch (ctxt->op) {
    case BLE_GATT_ACCESS_OP_READ_DSC:
        rc = os_mbuf_append(ctxt->om, &hid_chr_vals.dsc_report_ref, sizeof(hid_chr_vals.dsc_report_ref));
        return rc == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    case BLE_GATT_ACCESS_OP_WRITE_DSC:
        return BLE_ATT_ERR_WRITE_NOT_PERMITTED;
    }
    return BLE_ATT_ERR_UNLIKELY;
}
static int dsc_output_report_ref_access_handler(uint16_t conn_handle, uint16_t attr_handle, struct ble_gatt_access_ctxt *ctxt, void *arg){
    static struct dsc_report_ref output_report_ref = {.report_id=0x02, .report_type=HID_REPORT_TYPE_OUTPUT_REPORT};//TODO: move to init_hid
    int rc;
    switch (ctxt->op) {
    case BLE_GATT_ACCESS_OP_READ_DSC:
        rc = os_mbuf_append(ctxt->om, &output_report_ref, sizeof(output_report_ref));
        return rc == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    case BLE_GATT_ACCESS_OP_WRITE_DSC:
        return BLE_ATT_ERR_WRITE_NOT_PERMITTED;
    }
    return BLE_ATT_ERR_UNLIKELY;
}
static int chr_report_map_access_handler(uint16_t conn_handle, uint16_t attr_handle, struct ble_gatt_access_ctxt *ctxt, void *arg){
    int rc;
    switch (ctxt->op) {
    case BLE_GATT_ACCESS_OP_READ_CHR:
        rc = os_mbuf_append(ctxt->om, hid_chr_vals.report_map, hid_chr_vals.report_map_len);
        return rc == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    case BLE_GATT_ACCESS_OP_WRITE_CHR:
        return BLE_ATT_ERR_WRITE_NOT_PERMITTED;
    }
    return BLE_ATT_ERR_UNLIKELY;
}
static int dsc_external_report_ref_access_handler(uint16_t conn_handle, uint16_t attr_handle, struct ble_gatt_access_ctxt *ctxt, void *arg){
    int rc;
    switch (ctxt->op) {
    case BLE_GATT_ACCESS_OP_READ_DSC:
        rc = os_mbuf_append(ctxt->om, &hid_chr_vals.dsc_external_report_ref, sizeof(hid_chr_vals.dsc_external_report_ref));
        return rc == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    case BLE_GATT_ACCESS_OP_WRITE_DSC:
        return BLE_ATT_ERR_WRITE_NOT_PERMITTED;
    }
    return BLE_ATT_ERR_UNLIKELY;
}
static int chr_hid_info_access_handler(uint16_t conn_handle, uint16_t attr_handle, struct ble_gatt_access_ctxt *ctxt, void *arg){
    int rc;
    switch (ctxt->op) {
    case BLE_GATT_ACCESS_OP_READ_CHR:
        rc = os_mbuf_append(ctxt->om, &hid_chr_vals.hid_info, sizeof(hid_chr_vals.hid_info));
        return rc == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    case BLE_GATT_ACCESS_OP_WRITE_CHR:
        return BLE_ATT_ERR_WRITE_NOT_PERMITTED;
    }
    return BLE_ATT_ERR_UNLIKELY;
}
static int chr_hid_control_point_access_handler(uint16_t conn_handle, uint16_t attr_handle, struct ble_gatt_access_ctxt *ctxt, void *arg){
    //suspendがPCによって書き込まれた場合はボタン操作のスキャンの頻度を下げるなどしてよい。exit suspendが書き込まれたら元に戻す。
    int rc;
    switch (ctxt->op) {
    case BLE_GATT_ACCESS_OP_READ_CHR:
        return BLE_ATT_ERR_READ_NOT_PERMITTED;
    case BLE_GATT_ACCESS_OP_WRITE_CHR:
        uint8_t val;
        rc = ble_hs_mbuf_to_flat(ctxt->om, &val, sizeof(uint8_t), NULL);
        if(rc != 0)
            return rc==BLE_HS_EMSGSIZE ? BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN : BLE_ATT_ERR_UNLIKELY;
        if(val==HID_CTRL_SUSPEND || val==HID_CTRL_EXIT_SUSPEND){
            hid_chr_vals.protocol_mode = val;
            switch(val){
            case HID_CTRL_SUSPEND:
                if(callback.enter_suspend_event_cb!=NULL)
                    callback.enter_suspend_event_cb();
                break;
            case HID_CTRL_EXIT_SUSPEND:
                if(callback.exit_suspend_event_cb!=NULL)
                    callback.exit_suspend_event_cb();
                break;
            }
            return 0;
        }
        return BLE_ATT_ERR_UNLIKELY;
    }
    return BLE_ATT_ERR_UNLIKELY;
}
