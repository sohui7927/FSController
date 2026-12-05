#include "battery_monitor.h"

#include <stdio.h>
#include <stdbool.h>
#include <esp_log.h>
#include <esp_sleep.h>
#include <esp_timer.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"

#include "inputs.h"
#include "ble_battery.h"
#include "ble_manager.h"
#include "display_sim_data.h"

#define TAG "BatteryMon"

//==============================================================================
// 設定
//==============================================================================
// ★ 分圧回路(R1=10kΩ, R2=10kΩ)を実装し、1点校正を済ませるまでは 0 のままにすること。
// 0のあいだは状態遷移・ログ・LCD表示はすべて動くが、シャットダウンだけ行わない。
// IO32がフローティングの状態では読み取り値が意味を持たず、下の妥当性判定を
// すり抜けて誤ってシャットダウンする可能性があるため。
// 1点校正(2026-11-30)と、3200mVでの停止・ディープスリープ電流の確認(2026-12-05)が済んだので有効。
#define BATTERY_PROTECTION_ACTION_ENABLED 1

// 動作確認用。1にすると実際のADC値を捨てて疑似的に電圧を下げていき、
// 通常→警告→シャットダウンの遷移を数分で一巡させられる。
// ADCの読み取り自体は行うので排他やログの経路はそのまま確認できるが、
// **測定ピンに何も繋がっていなくてもテストできるよう、読み取りの失敗は無視する**。
#define BATTERY_SIM_ENABLE 0
#define BATTERY_SIM_START_MV 4200
#define BATTERY_SIM_STEP_MV 50

#define BATTERY_TASK_STACK_SIZE 3072
#define BATTERY_TASK_PRIORITY 2// draw_task(1)より上、hid_task(configMAX_PRIORITIES-3)より下

// 測定周期。全状態で固定。
#define MEASURE_INTERVAL_MS 10000
// 校正手順が依存しているログを従来通り30秒周期で出すための分周比
#define LOG_INTERVAL_COUNT (30000/MEASURE_INTERVAL_MS)

// しきい値[mV]。battery_curve[]を直しても保護の動作が変わらないよう、%ではなくmVで判定する。
// 3500mVは実測で残量約15%、止まるまで約4.8時間(firmware_design_notes/battery_discharge.md)。
#define BATT_WARN_MV 3500
#define BATT_WARN_CLEAR_MV 3600// 100mVのヒステリシス
#define BATT_SHUTDOWN_MV 3200// design_document.md/TODO.mdの既定値
// 妥当な読み値の範囲。上下で意味が違うので扱いも分けている(下記 battery_task 参照)。
// 下振れ: 分圧回路の未実装・断線・ピン浮き。誤停止しうるのでラッチして保護を切る。
// 上振れ: 分圧の上端は電池ではなく SYS_SW なので、USB接続中は約4.7Vを読む
//   (circuit_design.md「バッテリー電圧測定」)。一時停止するだけでラッチしない。
#define BATT_PLAUSIBLE_MIN_MV 1800
// 満充電4.2Vに無校正時の誤差(最悪±6%)を足しても届かない値。USB接続中の実際の読み値は
// 電源やPTCの電圧降下次第で4.1〜4.9V程度と幅があるが、この値を厳密に合わせる必要は無い。
// 上振れと判定しそこねても、その読み値はどのしきい値より高く警告も停止も起こらないため。
#define BATT_PLAUSIBLE_MAX_MV 4600

// 状態遷移に必要な連続回数。測定周期10秒 × 6回 = 60秒。
// 1回でも条件を外れるか読み取りに失敗するとカウンタは0に戻る。
#define TRIGGER_COUNT 6
#define CLEAR_COUNT 3
// 妥当性判定を外れ続けたらセンサ異常とみなす回数
#define SENSOR_INVALID_COUNT 3

// 1サイクルあたりのサンプリング。ESP32は送信時に250～300mAのバーストを引き、
// read_battery()の16サンプル平均は1ms未満で終わるのでバーストの中に丸ごと収まりうる。
// 負荷は電圧を下げる方向にしか効かないので、間隔を空けて複数回読み最大値を採る。
#define SAMPLES_PER_CYCLE 3
#define SAMPLE_INTERVAL_MS 100
#define MIN_VALID_SAMPLES 2

// シャットダウン手順がどこかで固まっても必ず眠るための保険
#define SHUTDOWN_WATCHDOG_US (8*1000*1000)

//==============================================================================
enum BatteryState{
    BATT_OK,
    BATT_WARN,
    BATT_SENSOR_INVALID,// ラッチする(その起動中は保護を行わない)
};

static StaticTask_t task_buffer;
static StackType_t task_stack[BATTERY_TASK_STACK_SIZE];

/**
 * 1サイクル分の測定を行う。
 * SAMPLE_INTERVAL_MS間隔でSAMPLES_PER_CYCLE回読み、成功したサンプルの最大値を返す。
 * @return 成功したサンプルがMIN_VALID_SAMPLES未満ならfalse(このサイクルは無効)
 */
static bool measure_battery(int *dst_mv, uint8_t *dst_percent){
    int max_mv = 0;
    uint8_t percent_at_max = 0;
    int valid = 0;
    for(int i=0;i<SAMPLES_PER_CYCLE;++i){
        if(i>0)
            vTaskDelay(pdMS_TO_TICKS(SAMPLE_INTERVAL_MS));
        int mv;
        uint8_t percent;
        if(read_battery(&percent, &mv)!=ESP_OK)
            continue;// ADCの排他に負けた場合など。カウンタは進めない
        ++valid;
        if(mv>max_mv){
            max_mv = mv;
            percent_at_max = percent;
        }
    }
    if(valid<MIN_VALID_SAMPLES)
        return false;
    *dst_mv = max_mv;
    *dst_percent = percent_at_max;
    return true;
}

#if BATTERY_PROTECTION_ACTION_ENABLED
static void shutdown_watchdog_cb(void *arg){
    // ここに来た時点で手順のどこかが固まっている。表示が途中でも眠る方が、
    // 残量の少ない電池を60～100mAで消費し続けるよりましなため。
    esp_deep_sleep_start();
}
#endif

static void enter_shutdown(int mv){
    ESP_LOGE(TAG, "battery critical: %d mV, shutting down", mv);

#if !BATTERY_PROTECTION_ACTION_ENABLED
    ESP_LOGE(TAG, "BATTERY_PROTECTION_ACTION_ENABLED=0: not actually shutting down");
    return;
#else
    // 以降がハングしても必ず眠るように、何よりも先に保険を武装する
    const esp_timer_create_args_t args = {
        .callback = shutdown_watchdog_cb,
        .name = "batt_shutdown_wd",
    };
    esp_timer_handle_t wd;
    if(esp_timer_create(&args, &wd)==ESP_OK)
        esp_timer_start_once(wd, SHUTDOWN_WATCHDOG_US);
    else
        ESP_LOGE(TAG, "Failed to arm shutdown watchdog");

    // 最終メッセージ。stickyにして以後シムデータで上書きされないようにする。
    // ディープスリープ中もST7565が表示RAMを保持するため、この表示は残り続ける。
    display_show_message("BATTERY EMPTY", "SHUTTING DOWN", "TURN POWER OFF", true, 1000);
    vTaskDelay(pdMS_TO_TICKS(2000));// 表示を確実に見せる

    ble_shutdown();

    // ディープスリープ移行時にLCDのSPIピンはハイインピーダンスになる。
    // CSはAE-AQM1248変換基板上のR1(10kΩ)でプルアップ済みなので誤書き込みの心配は小さいが、
    // 念のためピンの状態を保持する(保険であり、これが無くても動く想定)。
    gpio_hold_en(GPIO_NUM_21);// LCD CS
    gpio_hold_en(GPIO_NUM_22);// LCD SCLK
    gpio_hold_en(GPIO_NUM_23);// LCD SDI
    gpio_hold_en(GPIO_NUM_2);// LCD RS
    gpio_deep_sleep_hold_en();

    // 起床要因を持たせない。復帰は電源スイッチの操作(電源再投入)のみ。
    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);
    ESP_LOGI(TAG, "entering deep sleep");
    esp_deep_sleep_start();// 戻らない
#endif
}

static void battery_task(void *arg){
    enum BatteryState state = BATT_OK;
    uint8_t prev_percent = 0xFF;// 初回は必ずNotifyされるように、取り得ない値で初期化
    unsigned int log_count = 0;
    int warn_count = 0, clear_count = 0, shutdown_count = 0, invalid_count = 0;
    bool paused = false;// USB接続による一時停止中。状態ではなくログの重複を抑えるためのフラグ
#if BATTERY_SIM_ENABLE
    int sim_mv = BATTERY_SIM_START_MV;
#endif

    // 警告表示で5秒待つサイクルがあっても測定周期を保てるよう、xTaskDelayUntilを使う
    TickType_t last_wake_time = xTaskGetTickCount();
    while(true){
        xTaskDelayUntil(&last_wake_time, pdMS_TO_TICKS(MEASURE_INTERVAL_MS));

        int mv = 0;
        uint8_t percent = 0;
        bool measured = measure_battery(&mv, &percent);
#if BATTERY_SIM_ENABLE
        // 測定ピンが未接続でもテストできるよう、読み取りの成否によらず疑似値で上書きする。
        // percentは実測が成功していればその値を使う(BLE通知の経路確認のため)。
        mv = sim_mv;
        sim_mv -= BATTERY_SIM_STEP_MV;
        measured = true;
        ESP_LOGW(TAG, "BATTERY_SIM_ENABLE: using simulated voltage %d mV", mv);
#endif
        if(!measured){
            ESP_LOGW(TAG, "battery measurement failed, skipping this cycle");
            warn_count = clear_count = shutdown_count = 0;// 失敗はどのカウンタも進めない
            continue;
        }

        set_battery_voltage(mv);// 放電カーブの記録用(tools/battery_log.py)。USB接続中も送る

        // 校正手順(design_document.md)がこのログに依存しているので、文言と30秒周期を変えないこと
        if(log_count==0)
            ESP_LOGI(TAG, "battery: %d mV (%u%%)", mv, percent);
        log_count = (log_count+1) % LOG_INTERVAL_COUNT;

        if(percent!=prev_percent){// 変化した時だけNotifyする
            set_battery_level(percent);
            prev_percent = percent;
        }

        if(state==BATT_SENSOR_INVALID)
            continue;// ラッチ済み。以後は残量の通知のみ続ける

        // 妥当性の判定。上振れと下振れは原因も対処も違うので分けて扱う。

        // 上振れ = USB接続中。分圧の上端は電池ではなくSYS_SWなので、USBを繋ぐと
        // 電池電圧ではなく約4.7Vを読む。充電中で過放電保護が不要な期間でもあるため、
        // 判定を休むだけにしてラッチはしない。USBを抜けば次のサイクルで自動的に再開する。
        if(mv>BATT_PLAUSIBLE_MAX_MV){
            warn_count = clear_count = shutdown_count = 0;
            invalid_count = 0;// 下振れの「連続」が切れる
            if(!paused){
                ESP_LOGI(TAG, "battery voltage %d mV: assuming USB is connected, pausing over-discharge protection", mv);
                paused = true;
                // 電池について何も言えなくなるので、残っている警告表示は消す。
                // 充電で回復していればUSBを抜いた後もそのまま解除された状態が続き、
                // まだ低ければTRIGGER_COUNT回(60秒)後に再び警告が出る。
                state = BATT_OK;
                display_set_battery_alert(NULL);
            }
            continue;
        }

        // 下振れ = 分圧回路の未実装・断線・ピン浮き。読み値が信用できないまま保護を
        // 働かせると誤って停止するため、続いたらラッチして保護を無効化する。
        if(mv<BATT_PLAUSIBLE_MIN_MV){
            warn_count = clear_count = shutdown_count = 0;
            if(++invalid_count>=SENSOR_INVALID_COUNT){
                ESP_LOGE(TAG, "battery voltage %d mV is implausible. the divider may be unpopulated "
                              "or open, so over-discharge protection is disabled", mv);
                state = BATT_SENSOR_INVALID;
                display_set_battery_alert(NULL);
            }
            continue;
        }

        if(paused){
            ESP_LOGI(TAG, "battery voltage %d mV: resuming over-discharge protection", mv);
            paused = false;
        }
        invalid_count = 0;

        // 常時表示は残量%の3文字。電圧より「あとどれくらい保つか」が読み取れる。
        // サイズは -Wformat-truncation が通る最小値(mvの範囲は狭められないので型で決まる)。
        char alert[5];
        char alert_full[19];// 全画面メッセージの3行目は16文字使えるので電圧も併記する
        switch(state){
        case BATT_OK:
            if(mv<=BATT_WARN_MV){
                if(++warn_count>=TRIGGER_COUNT){
                    ESP_LOGW(TAG, "battery low: %d mV", mv);
                    state = BATT_WARN;
                    warn_count = 0;
                    // 遷移した瞬間だけ全画面で知らせる。以後はAP表示領域の常時表示に任せる。
                    // 表示中にシムデータで上書きされないよう、一時的にstickyにしてから
                    // display_restore()で解除する。
                    snprintf(alert, sizeof(alert), "%u%%", percent);
                    snprintf(alert_full, sizeof(alert_full), "%u%% %d.%02dV", percent, mv/1000, (mv%1000)/10);
                    display_show_message("BATTERY LOW", "CHARGE SOON", alert_full, true, 1000);
                    vTaskDelay(pdMS_TO_TICKS(5000));
                    display_restore(1000);// stickyを解除して直前の画面へ戻す
                    display_set_battery_alert(alert);
                }
            }else{
                warn_count = 0;
            }
            break;
        case BATT_WARN:
            // AP表示領域3行目の残量を更新し続ける
            snprintf(alert, sizeof(alert), "%u%%", percent);
            display_set_battery_alert(alert);
            // USB接続による上昇は手前の一時停止で処理済みなので、ここに来るのは
            // 電池のまま電圧が戻った場合(負荷が軽くなった、サグから回復した等)。
            // 復帰と低下を往復しないようヒステリシスを付ける。
            if(mv>=BATT_WARN_CLEAR_MV){
                if(++clear_count>=CLEAR_COUNT){
                    ESP_LOGI(TAG, "battery recovered: %d mV", mv);
                    state = BATT_OK;
                    clear_count = 0;
                    display_set_battery_alert(NULL);
                }
            }else{
                clear_count = 0;
            }
            break;
        default:
            break;
        }

        // シャットダウン判定は状態によらず行う(急激な低下や、起動時点で既に空の場合も拾う)。
        // 上の警告判定より後に置いてあるのは、警告を経ずにいきなり停止しないようにするため。
        // 同じサイクルで両方の条件が揃った場合は、警告表示の後に最終表示へ進む。
        if(mv<=BATT_SHUTDOWN_MV){
            if(++shutdown_count>=TRIGGER_COUNT){
                enter_shutdown(mv);
                shutdown_count = 0;// BATTERY_PROTECTION_ACTION_ENABLED=0で戻ってきた場合
            }
        }else{
            shutdown_count = 0;
        }
    }
}

esp_err_t battery_monitor_start(void){
    TaskHandle_t h = xTaskCreateStatic(battery_task, "battery_task", BATTERY_TASK_STACK_SIZE,
                                       NULL, BATTERY_TASK_PRIORITY, task_stack, &task_buffer);
    if(h==NULL){
        ESP_LOGE(TAG, "xTaskCreateStatic returned NULL");
        return ESP_FAIL;
    }
#if !BATTERY_PROTECTION_ACTION_ENABLED
    ESP_LOGW(TAG, "over-discharge protection is disabled (BATTERY_PROTECTION_ACTION_ENABLED=0). "
                  "enable it after the divider is populated and calibrated");
#endif
    return ESP_OK;
}
