/*
 * SPDX-FileCopyrightText: 2010-2022 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: CC0-1.0
 */

#include <stdio.h>
#include <inttypes.h>
#include "sdkconfig.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_chip_info.h"
#include "esp_system.h"
#include "nvs_flash.h"
#include <esp_log.h>

#include "ble_manager.h"
#include "battery_monitor.h"
#include "display_sim_data.h"
#include "inputs.h"
#include "encoder_bank.h"

#define TAG "FSController"
// HIDレポートの送信周期。
// 上限(遅すぎ): スライドVRは直近4サンプルの移動平均なので、窓は4倍になる。
//               500msだと窓が2秒でレバーが手に追従しない。20msなら80ms。
// 下限(速すぎ): タクトSWのバウンスは10ms Max(耐久試験後。初期値は5ms Max)。
//               周期がバウンスより長い限り、バウンス窓に入るサンプルは高々1個で、
//               誤ったボタンイベントは発生しない(エッジが1周期ぶんずれるだけ)。
//               **10ms以下にするならソフトウェアのデバウンスが必要になる。**
//               BLEの接続間隔(最小7.5ms)も下限になる。
#define HID_TASK_INTERVAL_MS 20

// ボタン数はバンクの構成で決まる(8バンク × 12個 = 96)。encoder_bank.h を参照。
// ディスクリプタ側では1バイトのオペランドとして埋め込むので、255を超えないこと。
_Static_assert(ENCODER_BANK_BUTTON_NUM <= 255,
               "the report descriptor embeds the button count as a single byte operand");

struct gamepad_report_def{
    int8_t dial_data[4];
    uint8_t slide_data[2];
    uint8_t button_data[ENCODER_BANK_BUTTON_BYTES];
};
// ディスクリプタとレポート構造体はバイト単位で一致している必要がある(自動生成ではない)。
// ディスクリプタ側のボタン数はENCODER_BANK_BUTTON_NUMから作るので、残る危険は構造体に
// パディングが入ることだけ。ここで捕まえる。
_Static_assert(sizeof(struct gamepad_report_def) == 4 + 2 + ENCODER_BANK_BUTTON_BYTES,
               "gamepad_report_def has padding; it must match gamepad_report_map byte for byte");
static struct gamepad_report_def gamepad_report = {0};

static void hid_task(struct hid_task_param *param){
    // このタスクはPCがReportを購読している間しか存在しないので、ここは
    // 接続のたびに通る。切断中の状態を持ち込まないよう毎回捨てる。
    // ★ PCNTはこのタスクが無い間も回り続けるので、最初の読み取りは切断中に
    //   溜まった差分をまとめて返す(±127で頭打ち)。相対軸ならダイヤルが一瞬跳ぶだけだが、
    //   ボタンのパルスにすると127回分のクリックが延々と出続ける。1回空読みして捨てる。
    int8_t discarded_dial[4];
    read_dials_relative(&discarded_dial);
    encoder_bank_reset();
    while(true){
        if(param->stop_requested){// ble_shutdown()からの協調的な停止要求
            param->stopped = true;
            vTaskDelete(NULL);
        }
        // gamepad_report.button_data ^= 0x01;
        // gamepad_report.button_data = 0x3F & (gamepad_report.button_data+1);
        // gamepad_report.dial_data[0] ^= 1;
        // gamepad_report.dial_data[1] ^= -1;
        // gamepad_report.dial_data[2] ^= 2;
        // gamepad_report.dial_data[3] ^= -3;
        // gamepad_report.slide_data[0] += 1;
        // gamepad_report.slide_data[1] += 5;
        uint8_t raw_buttons;
        read_buttons(&raw_buttons);
        // ダイヤルは相対軸としてそのまま報告し続ける(encoder_bank.md 5-2)。
        // 同じ差分をバンク側でもボタンのパルスに変換する。
        read_dials_relative(&gamepad_report.dial_data);
        encoder_bank_update(raw_buttons, &gamepad_report.dial_data, &gamepad_report.button_data);
        // ★ 一時コード(パルス幅の実測用): 軸を固定値にする。測り終わったら取り除く。
        // 試作機ではADCとエンコーダのピンが浮いていて値が変動し続けるため、MSFSの
        // 「割り当てたい操作を動かしてください」が軸のほうを先に拾ってしまう。
        for(int i=0;i<4;++i)
            gamepad_report.dial_data[i] = 0;
        gamepad_report.slide_data[0] = 128;
        gamepad_report.slide_data[1] = 128;
        // read_slides(&gamepad_report.slide_data[0], &gamepad_report.slide_data[1]);
        param->notify_report(param->conn_handle, (uint8_t*)&gamepad_report, sizeof(gamepad_report));
        // バッテリーの読み取りはbattery_monitorへ移動した。
        // このタスクはBLE購読中しか存在しないため、放置時の過放電を検出できなかった。

        vTaskDelay(HID_TASK_INTERVAL_MS / portTICK_PERIOD_MS);
    }
}

// void rev_simdata_cb(uint8_t *rev_data, uint16_t length){
//     printf("rev_simdata_cb:");
//     for(uint16_t i=0;i<length;++i){
//         printf(" %02x", rev_data[i]);
//     }
//     printf("\n");
// }

void app_main(void){
    printf("Hello world!\n");

    esp_err_t ret = nvs_flash_init();
    if(ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND){
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);
    
    ret = display_init();
    ESP_ERROR_CHECK(ret);

    ESP_ERROR_CHECK(inputs_init());

    ESP_ERROR_CHECK(encoder_bank_init());

    const uint8_t report_id = 1;// REPORT_ID (1)
    // デバイスの操作報告のレポートの中身について。
    // レポートデータは1バイトのみ。MSBはPadding。その次のビットはButton 7、LSBがButton 1
    // static const uint8_t gamepad_report_map[] = {
    //         0x05, 0x01,                    // USAGE_PAGE (Generic Desktop)
    //         0x09, 0x05,                    // USAGE (Game Pad)
    //         0xa1, 0x01,                    // COLLECTION (Application)
    //         0x85, report_id,                    //   REPORT_ID
    //         0x05, 0x09,                    //   USAGE_PAGE (Button)
    //         0x19, 0x01,                    //   USAGE_MINIMUM (Button 1)
    //         0x29, 0x07,                    //   USAGE_MAXIMUM (Button 7)
    //         0x15, 0x00,                    //   LOGICAL_MINIMUM (0)
    //         0x25, 0x01,                    //   LOGICAL_MAXIMUM (1)
    //         0x75, 0x01,                    //   REPORT_SIZE (1)
    //         0x95, 0x07,                    //   REPORT_COUNT (7)
    //         0x81, 0x02,                    //   INPUT (Data,Var,Abs)
    //         0x75, 0x01,                    //   REPORT_SIZE (1)
    //         0x95, 0x01,                    //   REPORT_COUNT (1)
    //         0x81, 0x01,                    //   INPUT (Cnst,Ary,Abs)
    //         0xc0                           // END_COLLECTION
    // };
    
    //https://hardwaretester.com/gamepad
    // つまみ4、スライド2、ボタン96   Reportのサイズは8*4+8*2+96 = 144 bits = 18 bytes
    // 既定のATT MTU 23でのNotifyの上限は20バイトなので2バイト余る。
    // (Report IDはReport Referenceディスクリプタ側にあり、Notifyには乗らない)
    // ★ ディスクリプタを変えるとPCが別デバイスと認識し、再ペアリングと
    //    MSFSの全再割り当てが発生する。変更は1回で済ませること。
    static const uint8_t gamepad_report_map[] = {
                0x05, 0x01,                    // USAGE_PAGE (Generic Desktop)
                0x09, 0x05,                    // USAGE (Game Pad)
                0xa1, 0x01,                    // COLLECTION (Application)
                0x85, report_id,               //   REPORT_ID (1)
                0x15, 0x81,                    //   LOGICAL_MINIMUM (-127)
                0x25, 0x7f,                    //   LOGICAL_MAXIMUM (127)
                0x75, 0x08,                    //   REPORT_SIZE (8)
                0x95, 0x04,                    //   REPORT_COUNT (4)
                0x09, 0x37,                    //   USAGE (Dial)
                0x0a, 0x38, 0x01,              //   USAGE (0x0138)
                0x0a, 0x39, 0x01,              //   USAGE (0x0139)
                0x0a, 0x3a, 0x01,              //   USAGE (0x013a)
                0x81, 0x06,                    //   INPUT (Data,Var,Rel)
                0x15, 0x00,                    //   LOGICAL_MINIMUM (0)
                0x26, 0xff, 0x00,              //   LOGICAL_MAXIMUM (255)
                0x75, 0x08,                    //   REPORT_SIZE (8)
                0x95, 0x02,                    //   REPORT_COUNT (2)
                0x09, 0x36,                    //   USAGE (Slider)
                0x0a, 0x3b, 0x01,              //   USAGE (0x013b)
                0x81, 0x02,                    //   INPUT (Data,Var,Abs)
                0x05, 0x09,                    //   USAGE_PAGE (Button)
                0x19, 0x01,                    //   USAGE_MINIMUM (Button 1)
                0x29, ENCODER_BANK_BUTTON_NUM, //   USAGE_MAXIMUM (Button 96)
                0x15, 0x00,                    //   LOGICAL_MINIMUM (0)
                0x25, 0x01,                    //   LOGICAL_MAXIMUM (1)
                0x75, 0x01,                    //   REPORT_SIZE (1)
                0x95, ENCODER_BANK_BUTTON_NUM, //   REPORT_COUNT (96)
                0x81, 0x02,                    //   INPUT (Data,Var,Abs)
                                               //   96bitは8の倍数なのでパディングは要らない
                0xc0                           // END_COLLECTION
            };
    ret = start_ble_hid(hid_task, (uint8_t*)&gamepad_report, report_id, sizeof(gamepad_report), gamepad_report_map, sizeof(gamepad_report_map), interprete_rev_sim_data);
    if(ret!=ESP_OK)
        ESP_LOGE(TAG, "start_ble_hid failed: %d", ret);

    // BLEの初期化に失敗しても、過放電の保護は動かしておきたいので続行する
    ESP_ERROR_CHECK(battery_monitor_start());
}
