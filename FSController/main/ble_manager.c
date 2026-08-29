#include "ble_manager.h"

#include "esp_log.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "esp_bt.h"
#include "host/ble_hs_adv.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

#include "ble_hid.h"
#include "ble_device_info.h"
#include "ble_battery.h"
#include "ble_sim_data.h"

#define DEVICE_NAME "esp-fsc" //ペアリング時に表示される名前
const char *TAG = "ble_manager";

static uint8_t own_addr_type;
static void (*hid_task_func)(struct hid_task_param*);
static TaskHandle_t hid_task_hdl;
static struct hid_task_param hid_task_param = {.notify_report=notify_report};
// ble_shutdown()の実行中はtrue。GAPイベントからの再広告を抑止するために見る。
static volatile bool ble_shutting_down = false;

static esp_err_t start_advertise(void);
void ble_store_config_init(void);

static int gatt_svr_init(void){
    static struct ble_gatt_svc_def svc_gatt_defs[5] = {0};
    svc_gatt_defs[0] = hid_svc_def;
    svc_gatt_defs[1] = device_info_svc_def;
    svc_gatt_defs[2] = battery_svc_def;
    svc_gatt_defs[3] = sim_data_svc_def;
    //Add service here
    int rc;
    ble_svc_gap_init();
    ble_svc_gatt_init();

    rc = ble_gatts_count_cfg(svc_gatt_defs);

    if (rc != 0) {
        return rc;
    }

    rc = ble_gatts_add_svcs(svc_gatt_defs);
    if (rc != 0) {
        return rc;
    }

    return 0;
}

// 接続パラメータ。単位は itvl が1.25ms、timeout が10ms。
// HIDレポートは20ms周期で送るので、接続間隔がそれを超えると送信が詰まる。
#define CONN_ITVL_ACCEPTABLE_MAX 16   // 20ms。これを超えていたら短縮を要求する
#define CONN_ITVL_REQ_MIN         6   // 7.5ms(BLEの下限)
#define CONN_ITVL_REQ_MAX        12   // 15ms
#define CONN_SUPERVISION_TIMEOUT 200  // 2000ms(既存の値と同じ)

static int gap_event(struct ble_gap_event *event, void *arg){
    struct ble_gap_conn_desc desc;
    int rc;

    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        /* A new connection was established or a connection attempt failed. */
        ESP_LOGI(TAG, "connection %s; status=%d",
                event->connect.status == 0 ? "established" : "failed",
                event->connect.status);
        // 接続間隔をログに出す。HIDレポートの送信周期(HID_TASK_INTERVAL_MS)より
        // 接続間隔の方が長いと、送っても実際には間引かれる。
        if(event->connect.status == 0 &&
           ble_gap_conn_find(event->connect.conn_handle, &desc) == 0){
            ESP_LOGI(TAG, "conn params: itvl=%.2fms latency=%d timeout=%dms",
                    desc.conn_itvl * 1.25f, desc.conn_latency,
                    desc.supervision_timeout * 10);
            // 接続間隔はセントラル(PC)が決める。HIDレポートの送信周期より長いと
            // 送っても届かないぶんが出るので、長い場合だけ短縮を要求する。
            // **要求であって命令ではない。** セントラルは拒否できる。
            // 結果はBLE_GAP_EVENT_CONN_UPDATEで返ってくる。
            if(desc.conn_itvl > CONN_ITVL_ACCEPTABLE_MAX){
                struct ble_gap_upd_params params = {
                    .itvl_min = CONN_ITVL_REQ_MIN,
                    .itvl_max = CONN_ITVL_REQ_MAX,
                    .latency = 0,
                    .supervision_timeout = CONN_SUPERVISION_TIMEOUT,
                };
                rc = ble_gap_update_params(event->connect.conn_handle, &params);
                ESP_LOGI(TAG, "requested faster conn interval (%.2f-%.2fms); rc=%d",
                        CONN_ITVL_REQ_MIN * 1.25f, CONN_ITVL_REQ_MAX * 1.25f, rc);
            }
        }
        return 0;
        break;
    case BLE_GAP_EVENT_DISCONNECT:
        ESP_LOGI(TAG, "disconnect; reason=%d", event->disconnect.reason);
        if(hid_task_hdl!=NULL && !ble_shutting_down){
            // シャットダウン中はble_shutdown()側が協調的に停止させるので、ここでは消さない
            vTaskDelete(hid_task_hdl);
            hid_task_hdl = NULL;
            hid_task_param.conn_handle = 0;
        }
        if(!ble_shutting_down)// シャットダウン中に再広告してしまわないようにする
            start_advertise();
        return 0;
    case BLE_GAP_EVENT_CONN_UPDATE:
        /* The central has updated the connection parameters. */
        ESP_LOGI(TAG, "connection updated; status=%d",
                event->conn_update.status);
        if(ble_gap_conn_find(event->conn_update.conn_handle, &desc) == 0){
            ESP_LOGI(TAG, "conn params: itvl=%.2fms latency=%d timeout=%dms",
                    desc.conn_itvl * 1.25f, desc.conn_latency,
                    desc.supervision_timeout * 10);
        }
        return 0;

    case BLE_GAP_EVENT_ADV_COMPLETE:
        ESP_LOGI(TAG, "advertise complete; reason=%d",
                event->adv_complete.reason);
        if(!ble_shutting_down)// シャットダウン中に再広告してしまわないようにする
            start_advertise();
        return 0;

    case BLE_GAP_EVENT_SUBSCRIBE:
        ESP_LOGI(TAG, "subscribe event; conn_handle=%d attr_handle=%d "
                "reason=%d prevn=%d curn=%d previ=%d curi=%d\n",
                event->subscribe.conn_handle,
                event->subscribe.attr_handle,
                event->subscribe.reason,
                event->subscribe.prev_notify,
                event->subscribe.cur_notify,
                event->subscribe.prev_indicate,
                event->subscribe.cur_indicate);
        if(is_chr_report_val_handle(event->subscribe.attr_handle) && hid_task_hdl==NULL){
            hid_task_param.conn_handle = event->subscribe.conn_handle;
            xTaskCreate((void (*)(void*))hid_task_func, "ble_hid_task", 3 * 1024, &hid_task_param, configMAX_PRIORITIES - 3, &hid_task_hdl);
        }
        return 0;

    case BLE_GAP_EVENT_MTU:
        ESP_LOGI(TAG, "mtu update event; conn_handle=%d cid=%d mtu=%d",
                event->mtu.conn_handle,
                event->mtu.channel_id,
                event->mtu.value);
        return 0;

    case BLE_GAP_EVENT_ENC_CHANGE:
        /* Encryption has been enabled or disabled for this connection. */
        MODLOG_DFLT(INFO, "encryption change event; status=%d ",
                event->enc_change.status);
        // if(hid_task_hdl==NULL){
        //     hid_task_param.conn_handle = event->enc_change.conn_handle;
        //     xTaskCreate((void (*)(void*))hid_task_func, "ble_hid_shifter_task", 3 * 1024, &hid_task_param, configMAX_PRIORITIES - 3, &hid_task_hdl);
        // }
        return 0;

    case BLE_GAP_EVENT_NOTIFY_TX:
        // HIDレポートは20ms周期で送るので、成功をINFOで出すと毎秒50行になる。
        // 成功はDEBUGへ落とし、失敗だけWARNで残す。
        if(event->notify_tx.status == 0){
            MODLOG_DFLT(DEBUG, "notify_tx event; conn_handle=%d attr_handle=%d "
                    "status=%d is_indication=%d",
                    event->notify_tx.conn_handle,
                    event->notify_tx.attr_handle,
                    event->notify_tx.status,
                    event->notify_tx.indication);
        }else{
            MODLOG_DFLT(WARN, "notify_tx failed; conn_handle=%d attr_handle=%d "
                    "status=%d is_indication=%d",
                    event->notify_tx.conn_handle,
                    event->notify_tx.attr_handle,
                    event->notify_tx.status,
                    event->notify_tx.indication);
        }
        return 0;

    case BLE_GAP_EVENT_REPEAT_PAIRING:
        /* We already have a bond with the peer, but it is attempting to
         * establish a new secure link.  This app sacrifices security for
         * convenience: just throw away the old bond and accept the new link.
         */

        ESP_LOGI(TAG, "BLE_GAP_EVENT_REPEAT_PAIRING");
        /* Delete the old bond. */
        rc = ble_gap_conn_find(event->repeat_pairing.conn_handle, &desc);
        assert(rc == 0);
        ble_store_util_delete_peer(&desc.peer_id_addr);

        /* Return BLE_GAP_REPEAT_PAIRING_RETRY to indicate that the host should
         * continue with the pairing operation.
         */
        return BLE_GAP_REPEAT_PAIRING_RETRY;

    default:
        ESP_LOGI(TAG, "Unhandled event:%d", event->type);
    }
    return 0;
}
static esp_err_t start_advertise(void){
    static const ble_uuid16_t svc_uuid16[] = {
            BLE_UUID16_INIT(SVC_HID_UUID16),//HIDのServiceがあることをAdvertise
            //Serviceを追加する場合はここにUUIDを追加する？
    };
    static struct ble_hs_adv_fields fields={
        // Set two flag
        // * Discoverability in forthcoming advertisement (general)
        // * BLE-only (BR/EDR unsupported).
        .flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP,

        // Indicate that the TX power level field should be included; have the stack fill this value automatically.
        // This is done by assigning the special value BLE_HS_ADV_TX_PWR_LVL_AUTO.
        .tx_pwr_lvl_is_present = 1,
        .tx_pwr_lvl = BLE_HS_ADV_TX_PWR_LVL_AUTO,

        .name = (uint8_t *)DEVICE_NAME,
        .name_len = sizeof(DEVICE_NAME)-1,
        .name_is_complete = 1,

        .uuids16 = svc_uuid16,
        .num_uuids16 = sizeof(svc_uuid16)/sizeof(ble_uuid16_t),
        .uuids16_is_complete = sizeof(svc_uuid16)/sizeof(ble_uuid16_t),
    };
    
    int rc = ble_gap_adv_set_fields(&fields);
    if (rc != 0) {
        ESP_LOGE(TAG, "ble_gap_adv_set_fields failed: %d", rc);
        return ESP_FAIL;
    }

    struct ble_gap_adv_params adv_params = {
        .conn_mode = BLE_GAP_CONN_MODE_UND,
        .disc_mode = BLE_GAP_DISC_MODE_GEN,
        .itvl_min = BLE_GAP_ADV_ITVL_MS(300),
        .itvl_max = BLE_GAP_ADV_ITVL_MS(500),
    };
    rc = ble_gap_adv_start(own_addr_type, NULL, BLE_HS_FOREVER, &adv_params, gap_event, NULL);
    if (rc != 0) {
        ESP_LOGE(TAG, "ble_gap_adv_start failed: %d", rc);
        return ESP_FAIL;
    }
    
    return ESP_OK;
}

static void ble_on_sync(void){
    int rc;
    rc = ble_hs_util_ensure_addr(0);//Use public address if already configured
    if (rc) {
        ESP_LOGE(TAG, "ble_hs_util_ensure_addr failed: %d", rc);
        return;
    }

    // Figure out address to use while advertising (no privacy for now)
    rc = ble_hs_id_infer_auto(0, &own_addr_type);
    if (rc != 0) {
        ESP_LOGE(TAG, "error determining address type; rc=%d", rc);
        return;
    }

    /* Printing ADDR */
    uint8_t addr_val[6] = {0};
    rc = ble_hs_id_copy_addr(own_addr_type, addr_val, NULL);

    ESP_LOGI(TAG, "Device Address: %02x:%02x:%02x:%02x:%02x:%02x", addr_val[5], addr_val[4], addr_val[3], addr_val[2], addr_val[1], addr_val[0]);
    
    start_advertise();
}

static void ble_host_task(void *param){
    ESP_LOGI(TAG, "BLE Host Task Started");
    /* This function will return only when nimble_port_stop() is executed */
    nimble_port_run();

    nimble_port_freertos_deinit();
}

#define HID_TASK_STOP_TIMEOUT_MS 1000

esp_err_t ble_shutdown(void){
    ble_shutting_down = true;// これ以降GAPイベントからの再広告を止める

    // hid_taskを協調的に停止させる。
    // notify_report()の中ではNimBLEホストのミューテックスを保持しうるので、
    // そこで外部からvTaskDeleteするとnimble_port_stop()が永久にブロックしうる。
    if(hid_task_hdl!=NULL){
        hid_task_param.stop_requested = true;
        int waited_ms = 0;
        while(!hid_task_param.stopped && waited_ms<HID_TASK_STOP_TIMEOUT_MS){
            vTaskDelay(pdMS_TO_TICKS(20));
            waited_ms += 20;
        }
        if(!hid_task_param.stopped){// 期限内に止まらなければ已むを得ず強制削除する
            ESP_LOGW(TAG, "hid_task did not stop in %dms, deleting it", HID_TASK_STOP_TIMEOUT_MS);
            vTaskDelete(hid_task_hdl);
        }
        hid_task_hdl = NULL;
        hid_task_param.conn_handle = 0;
    }

    // ble_hs_stop()が全接続の切断と広告停止を内部で行うため、
    // ble_gap_terminate()やble_gap_adv_stop()を個別に呼ぶ必要は無い。
    // (conn_handleは未接続時も0で実handle 0と区別できないので、接続状態の判定に使わない)
    int rc = nimble_port_stop();
    if(rc!=0){
        ESP_LOGE(TAG, "nimble_port_stop failed: %d", rc);
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "BLE stopped");
    // nimble_port_deinit()は呼ばない。この後ディープスリープで電源ごと落ちるので不要であり、
    // ブロックしうる経路を増やすだけになる。
    return ESP_OK;
}

esp_err_t start_ble_hid(void (*hid_task)(struct hid_task_param*), uint8_t *report, uint8_t report_id, uint16_t report_len, const uint8_t *report_map, uint16_t report_map_len, void (*rev_simdata_cb)(uint8_t*, uint16_t)){
    esp_err_t ret;
    if(hid_task==NULL){
        ESP_LOGE(TAG, "start_ble_hid is called with NULL");
        return ESP_ERR_INVALID_ARG;
    }
    hid_task_func = hid_task;
    init_hid(report, report_id, report_len, report_map, report_map_len, NULL);
    sim_data_cb = rev_simdata_cb;
    
    if((ret=nimble_port_init())!=ESP_OK){
        ESP_LOGE(TAG, "nimble_port_init failed: %d", ret);
        return ret;
    }
    // esp_bt_controller_config_t bt_cfg = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
    // bt_cfg.mode = ESP_BT_MODE_BLE;
    // ret = esp_bt_controller_mem_release(ESP_BT_MODE_CLASSIC_BT);//Release memory of classic BT we won't use
    // if (ret) {
    //     ESP_LOGE(TAG, "esp_bt_controller_mem_release failed: %d", ret);
    //     return ret;
    // }
    // ret = esp_bt_controller_init(&bt_cfg);
    // if (ret) {
    //     ESP_LOGE(TAG, "esp_bt_controller_init failed: %d", ret);
    //     return ret;
    // }
    // ret = esp_bt_controller_enable(bt_cfg.mode);
    // if (ret) {
    //     ESP_LOGE(TAG, "esp_bt_controller_enable failed: %d", ret);
    //     return ret;
    // }
    // ret = esp_nimble_init();
    // if (ret) {
    //     ESP_LOGE(TAG, "esp_nimble_init failed: %d", ret);
    //     return ret;
    // }
    
    // Initialize the security configuration (Bluetooth Core Spec ver.6.0 Vol.3 Sec.3.5 p.1667)
    // https://www.silex.jp/library/blog/20150930-1
    ble_hs_cfg.sm_io_cap = BLE_SM_IO_CAP_NO_IO;//デバイスの認証方式(Bluetooth Core Spec ver.6.0 p.1638): デバイスの入出力無し→認証無し
    ble_hs_cfg.sm_bonding = 1;
    ble_hs_cfg.sm_mitm = 1;
    ble_hs_cfg.sm_sc = 1;
    //Key distributionはSec.2.4.3、Sec.3.6も参照   IRKじゃなくてCSRKを配布するのではないのか
    ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ID | BLE_SM_PAIR_KEY_DIST_ENC;//Distribute Identity Resolving Key (IRK)とDistribute Long Term Key (LTK)をDistribute
    ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ID | BLE_SM_PAIR_KEY_DIST_ENC;//Distribute Identity Resolving Key (IRK)とDistribute Long Term Key (LTK)をDistribute

    ble_hs_cfg.sync_cb = ble_on_sync;
    ble_hs_cfg.store_status_cb = ble_store_util_status_rr;

    ret = gatt_svr_init();
    if (ret) {
        ESP_LOGE(TAG, "gatt_svr_init failed: %d", ret);
        return ESP_FAIL;
    }

    ret = ble_svc_gap_device_name_set(DEVICE_NAME);
    if (ret) {
        ESP_LOGE(TAG, "ble_svc_gap_device_name_set failed: %d", ret);
        return ESP_FAIL;
    }

    ble_store_config_init();

    if(ble_att_set_preferred_mtu(BLE_ATT_MTU_MAX))
        ESP_LOGE(TAG, "Fail to ble_att_set_preferred_mtu");

    nimble_port_freertos_init(ble_host_task);

    return ESP_OK;
}
