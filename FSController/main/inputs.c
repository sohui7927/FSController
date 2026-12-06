#include "inputs.h"

#include <limits.h>
#include <esp_log.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "driver/pulse_cnt.h"
#include "driver/gpio.h"

#define SLIDE1_ADC_CHANNEL ADC_CHANNEL_0// PIN4 IO36
#define SLIDE2_ADC_CHANNEL ADC_CHANNEL_3// PIN5 IO39
#define BATTERY_ADC_CHANNEL ADC_CHANNEL_4// PIN8 IO32
#define BATTERY_SAMPLE_NUM 16 // 1回の読み取りで平均するサンプル数
// 電池電圧[mV] = ADC電圧[mV] × BATTERY_VOLTAGE_SCALE
// 公称値は分圧比の逆数 (R1+R2)/R2 = (10k+10k)/10k = 2.0。
// 抵抗の±5%誤差は固定のゲイン誤差なので、実機での1点校正で補正する。
// 新しい値 = 現在の値 × (テスターでの実測mV) / (ログに出るmV)。詳細は design_document.md 参照。
// 校正済み(2026-11-30): USB接続中に SYS_SW 4.62V / ログ 4718mV → 2.0 × 4620 / 4718。
// 分圧比の実測は2.009で、ずれの大半はADC側(約+2.6%)だった(KiCad/bringup_log.md)。
#define BATTERY_VOLTAGE_SCALE 1.958f
// 20ms周期なので窓は80ms。16も試したが、追従が鈍くなるだけで止めたときのふらつきは消えなかった
// (ふらつきは下の SLIDE_HYSTERESIS で抑える)
#define RAW_HISTORY_SIZE 4 // 下のマスクのために2のべき乗であること
#define RAW_HISTORY_INDEX_MASK (RAW_HISTORY_SIZE-1)
#define DIAL1_GPIO_A 34// PIN6 IO34
#define DIAL1_GPIO_B 35// PIN7 IO35
#define DIAL2_GPIO_A 13// PIN16 IO13
#define DIAL2_GPIO_B 15// PIN23 IO15 Strapping Pin注意
#define DIAL3_GPIO_A 4// PIN26 IO4
#define DIAL3_GPIO_B 5// PIN29 IO5 Strapping Pin注意
#define DIAL4_GPIO_A 18// PIN30 IO18
#define DIAL4_GPIO_B 19// PIN31 IO19
#define PCNT_HIGH_LIMIT INT16_MAX
#define PCNT_LOW_LIMIT INT16_MIN
#define BUTTON_GPIO1 GPIO_NUM_16// PIN27 IO16 データシート表2ではNC1だが実測で結線を確認済み(design_document.md参照)
#define BUTTON_GPIO2 GPIO_NUM_33// PIN9 IO33
#define BUTTON_GPIO3 GPIO_NUM_25// PIN10 IO25
#define BUTTON_GPIO4 GPIO_NUM_26// PIN11 IO26
#define BUTTON_GPIO5 GPIO_NUM_27// PIN12 IO27
#define BUTTON_GPIO6 GPIO_NUM_14// PIN13 IO14
// note: GPIO6～GPIO11はモジュール内SPIフラッシュ用に使われているため使用不可
// note: GPIO0,2,5,12,15はStrapping Pinのため起動時の電圧に注意
// note: GPIO32(PIN8, ADC1_CH4)はバッテリー電圧測定用

#define TAG "Inputs"

// ADC1はスライドボリューム(hid_task、500ms周期)とバッテリー(battery_monitor、10秒周期)の
// 2つのタスクから読まれる。ESP-IDFの adc_oneshot_read() は競合時にブロックせず
// ESP_ERR_TIMEOUT を返す実装(adc_oneshot.c の adc_lock_try_acquire)なので、
// 排他しないと読み取りが失敗する。
// タイムアウト付きで取得すること: hid_taskは切断時にvTaskDeleteされるため、
// 万一保持中に消されてもportMAX_DELAYのように永久に待たないようにする。
#define ADC_LOCK_TIMEOUT_MS 100
static SemaphoreHandle_t adc_mutex = NULL;
static StaticSemaphore_t adc_mutex_buf;

static esp_err_t adc_lock_take(void){
    if(adc_mutex==NULL)// 初期化前は排他不要(init_adcより前に読む呼び出し元は無い)
        return ESP_OK;
    if(xSemaphoreTake(adc_mutex, pdMS_TO_TICKS(ADC_LOCK_TIMEOUT_MS))!=pdTRUE){
        ESP_LOGW(TAG, "ADC lock timeout");
        return ESP_ERR_TIMEOUT;
    }
    return ESP_OK;
}

static void adc_lock_give(void){
    if(adc_mutex!=NULL)
        xSemaphoreGive(adc_mutex);
}

static adc_oneshot_unit_handle_t adc1_handle = NULL;
static adc_cali_handle_t battery_cali_handle = NULL;
static pcnt_unit_handle_t pcnt_units[4] = {NULL, NULL, NULL, NULL};
static pcnt_channel_handle_t pcnt_channels[4][2] = {{NULL, NULL}, {NULL, NULL}, {NULL, NULL}, {NULL, NULL}};

// スライドVRの両端のADC値(移動平均した後)。実機で測った値で決め打ちにしている(2026-12-06)。
// 2本とも同じ値になる(上下の分圧抵抗を2本で共有していて、端ではワイパーがその接続点に来るため)。
// 端で止めたときの揺れは±3程度。**基板かESP32を載せ替えたら測り直す。**
#define SLIDE_RAW_LOW 133
#define SLIDE_RAW_HIGH 2903
// 両端のデッドゾーン[ADCのカウント]。この中では0と255に張り付ける。
// 端での揺れ(±3)を吸収し、残りは温度によるADCのずれ(1%で約30)の分。
// 50では張り付きが広く感じたので20にした
#define SLIDE_DEAD_ZONE 20
// 出力のヒステリシス[ADCのカウント]。出力の1段は約11カウントで、平均値がちょうど段の境目に
// 来ると、わずかな揺れでも隣の値と行き来する(移動平均の窓を広げても、揺れが小さくなるだけで
// 境目では起きる)。そこで値を変えるのは、境目をこの幅だけ越えたときにする。
// 一度変わった値が戻るには、揺れの幅がこの2倍(16)を超える必要がある。
// 5ではVR1だけ境目でまだふらついたので8にした(VR1はVR2より揺れが大きい)。
// 代わりに、出力は動かした向きにこの幅だけ遅れる(1段未満。実機で鈍りは感じない)
#define SLIDE_HYSTERESIS 8
static uint8_t slide_value_ch1 = 0;// 前回の出力
static uint8_t slide_value_ch2 = 0;

// 移動平均を計算するために、直前4つのraw値を保存する配列
static int raw_history_ch1[RAW_HISTORY_SIZE];
static int raw_history_ch2[RAW_HISTORY_SIZE];
static int history_index_ch1 = 0;
static int history_index_ch2 = 0;

static int dial_prev_values[4];

// 電池電圧[mV](負荷時)と残量[%]の対応。電圧の降順に並べること。
// 実機の放電を記録して決めた(2026-12-03、EEMB 2000mAh、BLE接続・LCD表示で約60mA)。
// 途切れた3430mV以下は、部分充電してから止まるまで記録してつないだ(2026-12-05)。
// 記録・グラフ・数値の出し方は firmware_design_notes/battery_discharge.md。
// 0%は過放電保護が止める電圧(battery_monitor.c の BATT_SHUTDOWN_MV)に合わせてある。
struct battery_curve_point{
    int mv;
    uint8_t percent;
};
static const struct battery_curve_point battery_curve[] = {
    {4133, 100},
    {4011,  90},
    {3914,  80},
    {3816,  70},
    {3726,  60},
    {3651,  50},
    {3612,  40},
    {3585,  30},
    {3538,  20},
    {3459,  10},
    {3408,   5},
    {3200,   0},
};

esp_err_t init_adc(void){
    esp_err_t ret;
    if(adc1_handle!=NULL){
        ESP_LOGW(TAG, "inputs_init is called but adc1_handle is already initialized");
        return ESP_OK;
    }
    if(adc_mutex==NULL){
        adc_mutex = xSemaphoreCreateMutexStatic(&adc_mutex_buf);
        if(adc_mutex==NULL){
            ESP_LOGE(TAG, "Failed to create ADC mutex");
            return ESP_ERR_NO_MEM;
        }
    }
    //ADC Init
    adc_oneshot_unit_init_cfg_t init_config1 = {
        .unit_id = ADC_UNIT_1,
    };
    if((ret = adc_oneshot_new_unit(&init_config1, &adc1_handle)) != ESP_OK){
        ESP_LOGE(TAG, "Failed to initialize ADC1: %d", ret);
        return ret;
    }

    //ADC Config
    adc_oneshot_chan_cfg_t config = {
        .atten = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_12,
    };
    if((ret = adc_oneshot_config_channel(adc1_handle, SLIDE1_ADC_CHANNEL, &config)) != ESP_OK){
        ESP_LOGE(TAG, "Failed to configure ADC channel for slide 1: %d", ret);
        return ret;
    }
    if((ret = adc_oneshot_config_channel(adc1_handle, SLIDE2_ADC_CHANNEL, &config)) != ESP_OK){
        ESP_LOGE(TAG, "Failed to configure ADC channel for slide 2: %d", ret);
        return ret;
    }
    if((ret = adc_oneshot_config_channel(adc1_handle, BATTERY_ADC_CHANNEL, &config)) != ESP_OK){
        ESP_LOGE(TAG, "Failed to configure ADC channel for battery: %d", ret);
        return ret;
    }

    // バッテリー電圧は絶対値が必要なため、eFuseの校正値を使って生値をmVに変換する。
    // スライドボリュームは相対位置しか使わないので校正は不要。
    adc_cali_line_fitting_efuse_val_t efuse_val;
    if(adc_cali_scheme_line_fitting_check_efuse(&efuse_val) == ESP_OK){
        switch(efuse_val){
        case ADC_CALI_LINE_FITTING_EFUSE_VAL_EFUSE_TP:
            ESP_LOGI(TAG, "ADC calibration: eFuse Two Point");
            break;
        case ADC_CALI_LINE_FITTING_EFUSE_VAL_EFUSE_VREF:
            ESP_LOGI(TAG, "ADC calibration: eFuse Vref");
            break;
        default:
            ESP_LOGW(TAG, "ADC calibration: default Vref (1100mV), battery voltage accuracy is reduced");
            break;
        }
    }
    adc_cali_line_fitting_config_t cali_config = {
        .unit_id = ADC_UNIT_1,
        .atten = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_12,
        .default_vref = 1100,// eFuseに校正値が無い場合のみ使われる
    };
    if((ret = adc_cali_create_scheme_line_fitting(&cali_config, &battery_cali_handle)) != ESP_OK){
        ESP_LOGE(TAG, "adc_cali_create_scheme_line_fitting failed: %d", ret);
        battery_cali_handle = NULL;
        return ret;
    }

    for(int i=0;i<RAW_HISTORY_SIZE;++i){// 移動平均の配列の初期値はrawの範囲の中間にする
        raw_history_ch1[i] = (SLIDE_RAW_LOW + SLIDE_RAW_HIGH) / 2;
        raw_history_ch2[i] = (SLIDE_RAW_LOW + SLIDE_RAW_HIGH) / 2;
    }

    return ESP_OK;
}

esp_err_t deinit_adc(void){
    esp_err_t ret;
    if(battery_cali_handle!=NULL){
        if((ret = adc_cali_delete_scheme_line_fitting(battery_cali_handle)) != ESP_OK){
            ESP_LOGE(TAG, "adc_cali_delete_scheme_line_fitting failed: %d", ret);
            return ret;
        }
        battery_cali_handle = NULL;
    }
    if(adc1_handle!=NULL){
        if((ret = adc_oneshot_del_unit(adc1_handle)) != ESP_OK){
            ESP_LOGE(TAG, "Failed to delete ADC1 unit: %d", ret);
            return ret;
        }
        adc1_handle = NULL;
    }
    return ESP_OK;
}

esp_err_t deinit_pcnt(void){
    esp_err_t ret;
    for(int i=0;i<4;++i){
        for(int j=0;j<2;++j){
            if(pcnt_channels[i][j]!=NULL){
                if((ret = pcnt_del_channel(pcnt_channels[i][j])) != ESP_OK){
                    ESP_LOGE(TAG, "Failed to delete PCNT channel for dial %d, channel %d: %d", i+1, j, ret);
                    return ret;
                }
                pcnt_channels[i][j] = NULL;
            }
        }
        if(pcnt_units[i]!=NULL){
            if((ret = pcnt_del_unit(pcnt_units[i])) != ESP_OK){
                ESP_LOGE(TAG, "Failed to delete PCNT unit for dial %d: %d", i+1, ret);
                return ret;
            }
            pcnt_units[i] = NULL;
        }
    }
    return ESP_OK;
}

esp_err_t init_pcnt(void){
    esp_err_t ret;
    pcnt_unit_config_t unit_config = {
        .high_limit = PCNT_HIGH_LIMIT,
        .low_limit = PCNT_LOW_LIMIT,
    };
    pcnt_glitch_filter_config_t filter_config = {
        .max_glitch_ns = 1000,
    };
    
    pcnt_chan_config_t chan_config[4][2] = {{{
        .edge_gpio_num = DIAL1_GPIO_A,
        .level_gpio_num = DIAL1_GPIO_B,
    },{
        .edge_gpio_num = DIAL1_GPIO_B,
        .level_gpio_num = DIAL1_GPIO_A,
    }},{{
        .edge_gpio_num = DIAL2_GPIO_A,
        .level_gpio_num = DIAL2_GPIO_B,
    },{
        .edge_gpio_num = DIAL2_GPIO_B,
        .level_gpio_num = DIAL2_GPIO_A,
    }},{{
        .edge_gpio_num = DIAL3_GPIO_A,
        .level_gpio_num = DIAL3_GPIO_B,
    },{
        .edge_gpio_num = DIAL3_GPIO_B,
        .level_gpio_num = DIAL3_GPIO_A,
    }},{{
        .edge_gpio_num = DIAL4_GPIO_A,
        .level_gpio_num = DIAL4_GPIO_B,
    },{
        .edge_gpio_num = DIAL4_GPIO_B,
        .level_gpio_num = DIAL4_GPIO_A,
    }}};

    for(int i=0;i<4;++i){
        if((ret = pcnt_new_unit(&unit_config, &pcnt_units[i])) != ESP_OK){
            ESP_LOGE(TAG, "Failed to create PCNT unit for dial %d: %d", i+1, ret);
            deinit_pcnt();
            return ret;
        }
        if((ret = pcnt_unit_set_glitch_filter(pcnt_units[i], &filter_config)) != ESP_OK){
            ESP_LOGE(TAG, "Failed to set glitch filter for PCNT unit of dial %d: %d", i+1, ret);
            deinit_pcnt();
            return ret;
        }
        for(int j=0;j<2;++j){
            if((ret = pcnt_new_channel(pcnt_units[i], &chan_config[i][j], &pcnt_channels[i][j])) != ESP_OK){
                ESP_LOGE(TAG, "Failed to create PCNT channel for dial %d, channel %d: %d", i+1, j, ret);
                deinit_pcnt();
                return ret;
            }
        }

        if((ret = pcnt_channel_set_edge_action(pcnt_channels[i][0], PCNT_CHANNEL_EDGE_ACTION_HOLD, PCNT_CHANNEL_EDGE_ACTION_INCREASE)) != ESP_OK){
            ESP_LOGE(TAG, "Failed to set edge action for PCNT channel A of dial %d: %d", i+1, ret);
            deinit_pcnt();
            return ret;
        }
        if((ret = pcnt_channel_set_level_action(pcnt_channels[i][0], PCNT_CHANNEL_LEVEL_ACTION_KEEP, PCNT_CHANNEL_LEVEL_ACTION_INVERSE)) != ESP_OK){
            ESP_LOGE(TAG, "Failed to set level action for PCNT channel A of dial %d: %d", i+1, ret);
            deinit_pcnt();
            return ret;
        }
        if((ret = pcnt_channel_set_edge_action(pcnt_channels[i][1], PCNT_CHANNEL_EDGE_ACTION_HOLD, PCNT_CHANNEL_EDGE_ACTION_HOLD)) != ESP_OK){
            ESP_LOGE(TAG, "Failed to set edge action for PCNT channel B of dial %d: %d", i+1, ret);
            deinit_pcnt();
            return ret;
        }
        if((ret = pcnt_channel_set_level_action(pcnt_channels[i][1], PCNT_CHANNEL_LEVEL_ACTION_KEEP, PCNT_CHANNEL_LEVEL_ACTION_HOLD)) != ESP_OK){
            ESP_LOGE(TAG, "Failed to set level action for PCNT channel B of dial %d: %d", i+1, ret);
            deinit_pcnt();
            return ret;
        }

        if((ret = pcnt_unit_enable(pcnt_units[i])) != ESP_OK){
            ESP_LOGE(TAG, "Failed to enable PCNT unit for dial %d: %d", i+1, ret);
            deinit_pcnt();
            return ret;
        }
        if((ret = pcnt_unit_clear_count(pcnt_units[i])) != ESP_OK){
            ESP_LOGE(TAG, "Failed to clear count for PCNT unit of dial %d: %d", i+1, ret);
            deinit_pcnt();
            return ret;
        }
        if((ret = pcnt_unit_start(pcnt_units[i])) != ESP_OK){
            ESP_LOGE(TAG, "Failed to start PCNT unit for dial %d: %d", i+1, ret);
            deinit_pcnt();
            return ret;
        }
    }
    for(int i=0;i<4;++i){
        dial_prev_values[i] = 0;
    }

    return ESP_OK;
}

esp_err_t read_dials_relative(int8_t (*dst_dial)[4]){// PCNTの値を読み取って、前回の値との差分を計算する
    for(int i=0;i<4;++i){
        int count;
        esp_err_t ret;
        if((ret = pcnt_unit_get_count(pcnt_units[i], &count)) != ESP_OK){
            ESP_LOGE(TAG, "Failed to get count for PCNT unit of dial %d: %d", i+1, ret);
            return ret;
        }
        int diff = count - dial_prev_values[i];
        if(-(INT_MIN/2) < diff){// pcntカウンタがオーバーフローしている場合は、差分を正しく計算できるように補正する
            diff += INT_MIN;
            --diff;
        }else if(diff < -(INT_MAX/2)){
            diff += INT_MAX;
            ++diff;
        }
        if(diff < -128){
            ESP_LOGW(TAG, "Large negative diff for dial %d: %d.", i+1, diff);
            diff = -128;
        }else if(diff > 127){
            ESP_LOGW(TAG, "Large positive diff for dial %d: %d.", i+1, diff);
            diff = 127;
        }
        (*dst_dial)[i] = (int8_t)diff;
        dial_prev_values[i] = count;
    }
    return ESP_OK;
}

esp_err_t init_buttons(void){
    gpio_config_t io_conf = {
        .pin_bit_mask = ((1ULL << BUTTON_GPIO1) | (1ULL << BUTTON_GPIO2) | (1ULL << BUTTON_GPIO3) | (1ULL << BUTTON_GPIO4) | (1ULL << BUTTON_GPIO5) | (1ULL << BUTTON_GPIO6)),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    return gpio_config(&io_conf);
}

esp_err_t inputs_init(void){
    esp_err_t ret;
    if((ret = init_adc()) != ESP_OK)
        return ret;
    if((ret = init_pcnt()) != ESP_OK)
        return ret;
    if((ret = init_buttons()) != ESP_OK)
        return ret;
    return ESP_OK;
}

esp_err_t inputs_deinit(void){
    esp_err_t ret;
    if((ret = deinit_adc()) != ESP_OK)
        return ret;
    if((ret = deinit_pcnt()) != ESP_OK)
        return ret;
    return ESP_OK;
}

// 移動平均したADC値を0-255に変換する。両端のデッドゾーンでは0と255に張り付ける
static uint8_t slide_raw_to_value(int raw){
    const int lo = SLIDE_RAW_LOW + SLIDE_DEAD_ZONE;
    const int hi = SLIDE_RAW_HIGH - SLIDE_DEAD_ZONE;
    if(raw <= lo)
        return 0;
    if(raw >= hi)
        return 255;
    return (uint8_t)((raw - lo) * 255 / (hi - lo));
}

// 前回の出力prevから、ヒステリシスを掛けて次の出力を決める
static uint8_t slide_update(int raw, uint8_t prev){
    const uint8_t v = slide_raw_to_value(raw);
    if(v > prev){
        const uint8_t v_h = slide_raw_to_value(raw - SLIDE_HYSTERESIS);
        return v_h > prev ? v_h : prev;
    }
    if(v < prev){
        const uint8_t v_h = slide_raw_to_value(raw + SLIDE_HYSTERESIS);
        return v_h < prev ? v_h : prev;
    }
    return prev;
}

esp_err_t read_slides(uint8_t *dst_slide1, uint8_t *dst_slide2){
    if(adc1_handle==NULL){
        ESP_LOGE(TAG, "ADC not initialized");
        return ESP_ERR_INVALID_STATE;
    }
    int raw1, raw2;
    esp_err_t ret;
    if((ret = adc_lock_take()) != ESP_OK)
        return ret;
    if((ret = adc_oneshot_read(adc1_handle, SLIDE1_ADC_CHANNEL, &raw1)) != ESP_OK){
        adc_lock_give();
        ESP_LOGE(TAG, "Failed to read ADC for slide 1: %d", ret);
        return ret;
    }
    if((ret = adc_oneshot_read(adc1_handle, SLIDE2_ADC_CHANNEL, &raw2)) != ESP_OK){
        adc_lock_give();
        ESP_LOGE(TAG, "Failed to read ADC for slide 2: %d", ret);
        return ret;
    }
    adc_lock_give();
    // 生の値を履歴に保存
    raw_history_ch1[history_index_ch1] = raw1;
    raw_history_ch2[history_index_ch2] = raw2;
    history_index_ch1 = (history_index_ch1 + 1) & RAW_HISTORY_INDEX_MASK;
    history_index_ch2 = (history_index_ch2 + 1) & RAW_HISTORY_INDEX_MASK;
    // 履歴の平均を計算
    int raw1_sum = 0;
    int raw2_sum = 0;
    for(int i=0;i<RAW_HISTORY_SIZE;++i){
        raw1_sum += raw_history_ch1[i];
        raw2_sum += raw_history_ch2[i];
    }
    int raw1_ave = raw1_sum / RAW_HISTORY_SIZE;
    int raw2_ave = raw2_sum / RAW_HISTORY_SIZE;
    slide_value_ch1 = slide_update(raw1_ave, slide_value_ch1);
    slide_value_ch2 = slide_update(raw2_ave, slide_value_ch2);
    *dst_slide1 = slide_value_ch1;
    *dst_slide2 = slide_value_ch2;
    return ESP_OK;
}

static uint8_t battery_mv_to_percent(int mv){
    const int n = sizeof(battery_curve)/sizeof(battery_curve[0]);
    if(mv >= battery_curve[0].mv)
        return battery_curve[0].percent;
    if(mv <= battery_curve[n-1].mv)
        return battery_curve[n-1].percent;
    for(int i=1;i<n;++i){
        if(mv >= battery_curve[i].mv){// battery_curve[i].mv <= mv < battery_curve[i-1].mv の区間を線形補間
            int mv_range = battery_curve[i-1].mv - battery_curve[i].mv;
            int percent_range = battery_curve[i-1].percent - battery_curve[i].percent;
            return battery_curve[i].percent + (mv - battery_curve[i].mv) * percent_range / mv_range;
        }
    }
    return 0;// ここには到達しない
}

esp_err_t read_battery(uint8_t *dst_percent, int *dst_battery_mv){
    if(adc1_handle==NULL){
        ESP_LOGE(TAG, "ADC not initialized");
        return ESP_ERR_INVALID_STATE;
    }
    if(battery_cali_handle==NULL){
        ESP_LOGE(TAG, "ADC calibration not initialized");
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t ret;
    int raw_sum = 0;
    if((ret = adc_lock_take()) != ESP_OK)
        return ret;
    for(int i=0;i<BATTERY_SAMPLE_NUM;++i){
        int raw;
        if((ret = adc_oneshot_read(adc1_handle, BATTERY_ADC_CHANNEL, &raw)) != ESP_OK){
            adc_lock_give();
            ESP_LOGE(TAG, "Failed to read ADC for battery: %d", ret);
            return ret;
        }
        raw_sum += raw;
    }
    adc_lock_give();
    int adc_mv;
    if((ret = adc_cali_raw_to_voltage(battery_cali_handle, raw_sum/BATTERY_SAMPLE_NUM, &adc_mv)) != ESP_OK){
        ESP_LOGE(TAG, "adc_cali_raw_to_voltage failed: %d", ret);
        return ret;
    }
    int battery_mv = (int)(adc_mv * BATTERY_VOLTAGE_SCALE);
    if(dst_battery_mv!=NULL)
        *dst_battery_mv = battery_mv;
    if(dst_percent!=NULL)
        *dst_percent = battery_mv_to_percent(battery_mv);
    return ESP_OK;
}

void read_buttons(uint8_t *dst_buttons){
    *dst_buttons = 0;
    *dst_buttons |= (gpio_get_level(BUTTON_GPIO1) == 0 ? 1 : 0) << 0;
    *dst_buttons |= (gpio_get_level(BUTTON_GPIO2) == 0 ? 1 : 0) << 1;
    *dst_buttons |= (gpio_get_level(BUTTON_GPIO3) == 0 ? 1 : 0) << 2;
    *dst_buttons |= (gpio_get_level(BUTTON_GPIO4) == 0 ? 1 : 0) << 3;
    *dst_buttons |= (gpio_get_level(BUTTON_GPIO5) == 0 ? 1 : 0) << 4;
    *dst_buttons |= (gpio_get_level(BUTTON_GPIO6) == 0 ? 1 : 0) << 5;
}
