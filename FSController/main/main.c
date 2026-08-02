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
#include "ble_battery.h"
#include "display_sim_data.h"
#include "inputs.h"

#define TAG "FSController"
#define HID_TASK_INTERVAL_MS 500
// バッテリー残量の更新間隔。電池電圧の変化は緩やかなので頻繁に読む必要は無い。
#define BATTERY_UPDATE_INTERVAL_COUNT (30000/HID_TASK_INTERVAL_MS)// 30秒

struct gamepad_report_def{
    int8_t dial_data[4];
    uint8_t slide_data[2];
    uint8_t button_data;//上位2bitは不使用
};
static struct gamepad_report_def gamepad_report = {0};

static void hid_task(struct hid_task_param *param){
    unsigned int battery_count = 0;
    uint8_t prev_battery_percent = 0xFF;// 初回は必ずNotifyされるように、取り得ない値で初期化
    while(true){
        // gamepad_report.button_data ^= 0x01;
        // gamepad_report.button_data = 0x3F & (gamepad_report.button_data+1);
        // gamepad_report.dial_data[0] ^= 1;
        // gamepad_report.dial_data[1] ^= -1;
        // gamepad_report.dial_data[2] ^= 2;
        // gamepad_report.dial_data[3] ^= -3;
        // gamepad_report.slide_data[0] += 1;
        // gamepad_report.slide_data[1] += 5;
        read_buttons(&gamepad_report.button_data);
        read_dials_relative(&gamepad_report.dial_data);
        read_slides(&gamepad_report.slide_data[0], &gamepad_report.slide_data[1]);
        esp_err_t ret = param->notify_report(param->conn_handle, (uint8_t*)&gamepad_report, sizeof(gamepad_report));

        if(battery_count==0){
            uint8_t percent;
            int battery_mv;
            if(read_battery(&percent, &battery_mv)==ESP_OK){
                ESP_LOGI(TAG, "battery: %d mV (%u%%)", battery_mv, percent);
                if(percent!=prev_battery_percent){// 変化した時だけNotifyする
                    set_battery_level(percent);
                    prev_battery_percent = percent;
                }
            }
        }
        battery_count = (battery_count+1) % BATTERY_UPDATE_INTERVAL_COUNT;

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
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);
    
    ret = display_init();
    ESP_ERROR_CHECK(ret);

    ESP_ERROR_CHECK(inputs_init());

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
    // つまみ4、スライド2、ボタン6   Reportのサイズは8*4+8*2+(6+2) = 56 bits = 7 bytes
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
                0x29, 0x06,                    //   USAGE_MAXIMUM (Button 6)
                0x15, 0x00,                    //   LOGICAL_MINIMUM (0)
                0x25, 0x01,                    //   LOGICAL_MAXIMUM (1)
                0x75, 0x01,                    //   REPORT_SIZE (1)
                0x95, 0x06,                    //   REPORT_COUNT (6)
                0x81, 0x02,                    //   INPUT (Data,Var,Abs)
                0x75, 0x02,                    //   REPORT_SIZE (2)
                0x95, 0x01,                    //   REPORT_COUNT (1)
                0x81, 0x01,                    //   INPUT (Cnst,Ary,Abs)
                0xc0                           // END_COLLECTION
            };
    start_ble_hid(hid_task, (uint8_t*)&gamepad_report, report_id, sizeof(gamepad_report), gamepad_report_map, sizeof(gamepad_report_map), interprete_rev_sim_data);
}
