#include "display_sim_data.h"

#include <assert.h>
#include <esp_log.h>
#include <stdio.h>
#include <stdbool.h>
#include <string.h>
#include <math.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include "lcd_manager.h"
#include "font.h"

#define TAG "DispSimData"
// #define LOG_LOCAL_LEVEL ESP_LOG_DEBUG

#define NUM_COM_DATA 4
#define NUM_NAV_DATA 4
#define NUM_ADF_DATA 2
#define STACK_SIZE 4096

#define MAIN_AREA_WIDTH 83
#define AP_TEXT_AREA_X_OFFSET (MAIN_AREA_WIDTH+3)

// ★ ワイヤプロトコル: ここから AutoPilotVar までの enum と構造体は、PC側の
//   SimConnect_FSController/SimConnect_FSController/RequestSimVar.cpp にも同じものが手書きされている
//   (共有のヘッダは無い。CLAUDE.md「ワイヤプロトコルの結合」)。**変えたら両方を直すこと。**
//   AutoPilotVar の後のサイズの検査は、片方だけ変えたときにビルドで気付くためのもの
#pragma pack(1)

enum SendDataID{
    SEND_DATA_ID_COM_NAV_FREQ,
    SEND_DATA_ID_PROP_MIX_LEVER_POS,
    SEND_DATA_ID_WING_CONST,
    SEND_DATA_ID_WING_VAR,
    SEND_DATA_ID_AUTO_PILOT_MODE,
    SEND_DATA_ID_AUTO_PILOT_VAR
};

struct DataNames {
    uint8_t tag1;
    uint8_t tag2;
    uint8_t tag3;
    uint8_t tag4;
};
enum ComNavFreqTag1{
    COM_NAV_FREQ_TAG1_COM,
    COM_NAV_FREQ_TAG1_NAV,
    COM_NAV_FREQ_TAG1_ADF
};
//tag2はindex
enum ComNavFreqTag3{
    COM_NAV_FREQ_TAG3_ACTIVE,
    COM_NAV_FREQ_TAG3_STANBY
};
enum ComNavFreqTag4{
    COM_NAV_FREQ_TAG4_FREQUENCY,
    COM_NAV_FREQ_TAG4_AVAILABLE
};

struct ComNavFreq {
    struct DataNames comNavFreqTag;
    uint32_t value;
};
struct PropMixLeverPos {
    float propeller;
    float mixture;
};
struct WingConst {
    uint8_t flaps_num;
    float aileron_trim_max_deg;
    float aileron_trim_min_deg;
    float elevator_trim_max_deg;
    float elevator_trim_min_deg;
    float rudder_trim_max_deg;
    float rudder_trim_min_deg;
};
struct WingVar {
    uint8_t flaps_index;
    float flaps_trailing_edge_left_angle;
    float spoilers_pos_ratio;
    float aileron_trim_deg;
    float elevator_trim_deg;
    float rudder_trim_deg;
};
struct AutoPilotMode {
    uint16_t mode_flag;
};
enum ModeFlag {
    MODE_FLAG_MASTER = 0x0001,
    MODE_FLAG_ALT_MODE = 0x0002,
    MODE_FLAG_VS_MODE = 0x0004,
    MODE_FLAG_BANK_MODE = 0x0008,
    MODE_FLAG_HEADING_MODE = 0x0010,
    MODE_FLAG_NAV_MODE = 0x0020,
    MODE_FLAG_FLC_MODE = 0x0040,
    MODE_FLAG_PITCH_MODE = 0x0080,
    MODE_FLAG_RPM_MODE = 0x0100,
    MODE_FLAG_AIRSPEED_MODE = 0x0200,
    MODE_FLAG_APPROACH_MODE = 0x0400,
    MODE_FLAG_BACKCOURSE_MODE = 0x0800,
    MODE_FLAG_GLIDESLOPE_HOLD = 0x1000,
};
struct AutoPilotVar{
    int32_t alt;
    int32_t vs;
    float heading;
    uint8_t nav_selected;
    uint16_t airspeed;
};
// 上の★。PC側の構造体は先頭に id を持つので、あちらの検査の値はこれより1大きい
#define WIRE_SYNC_MSG "wire format changed: update RequestSimVar.cpp (PC side) too, then this size"
static_assert(sizeof(struct ComNavFreq)==8, WIRE_SYNC_MSG);
static_assert(sizeof(struct PropMixLeverPos)==8, WIRE_SYNC_MSG);
static_assert(sizeof(struct WingConst)==25, WIRE_SYNC_MSG);
static_assert(sizeof(struct WingVar)==21, WIRE_SYNC_MSG);
static_assert(sizeof(struct AutoPilotMode)==2, WIRE_SYNC_MSG);
static_assert(sizeof(struct AutoPilotVar)==15, WIRE_SYNC_MSG);

struct FreqPair{
    uint32_t active;
    uint32_t stanby;
};

enum ScreenLayout{
    LAYOUT_NO_CHANGE,// 通知値を読んだあとのクリア(0)と一致させるため、先頭に置く
    LAYOUT_FREQ,
    LAYOUT_PROP_MIX,
    LAYOUT_TRIM,
    LAYOUT_FLAP,
    LAYOUT_AP_VAR,
};
struct LayoutFreqParam{
    uint8_t tag1;
    uint8_t index;
    uint8_t tag3;
};
enum LayoutParamTag{
    LAYOUT_PARAM_PROP,
    LAYOUT_PARAM_MIX,
    LAYOUT_PARAM_AILERON,
    LAYOUT_PARAM_ELEVATOR,
    LAYOUT_PARAM_RUDDER,
    LAYOUT_PARAM_SPOILER,
    LAYOUT_PARAM_AP_ALT,
    LAYOUT_PARAM_AP_VS,
    LAYOUT_PARAM_AP_HEADING,
    LAYOUT_PARAM_AP_AIRSPEED,
};
struct LayoutParam{
    uint8_t screen_layout;//enum ScreenLayout
    uint8_t param[3];//struct LayoutFreqParam when FREQ, otherwise {enum LayoutParamTag, 0, 0}
};

struct FreqPair com[NUM_COM_DATA];
struct FreqPair nav[NUM_NAV_DATA];
struct FreqPair adf[NUM_ADF_DATA];
bool adf_active_available;
bool adf_stanby_available;
struct PropMixLeverPos prop_mix_lever_pos;
struct WingConst wing_const;
struct WingVar wing_var;
struct AutoPilotMode auto_pilot_mode;
struct AutoPilotVar auto_pilot_var;
#define FLAP_ANGLE_SWITCH_DEG 0.1f// フラップ画面へ切り替える角度の変化幅(表示の1桁)
static float flap_angle_on_switch;// 最後にフラップ画面へ切り替えたときの角度

TaskHandle_t draw_task_handle;
spi_device_handle_t spi;

// ---- 全画面メッセージ / バッテリー警告表示 ----------------------------------
// 通知値はメイン領域のレイアウト専用なので、表示要求は下のフラグで渡し、draw_loopがswitchより前に見る。
#define MSG_LINE_MAX 16// 8x16フォントで128px = 16文字
// AP表示領域3行目の文字割り当て。幅42pxに8x16フォントで5文字入る。
//   1～3文字目 電池警告、無ければ推力のAPモード(SPD / RPM)
//   4文字目   空白(区切り)
//   5文字目   バンク番号。常時表示
// 警告が奪うのはAPモードの表示であってバンクではない。
// 詳細は firmware_design_notes/display_layout.md
#define ALERT_TEXT_MAX 3
#define BANK_DIGIT_X (AP_TEXT_AREA_X_OFFSET+8*4)// 5文字目の左端。8x16フォントなので1文字8px
enum MsgRequest{
    MSG_REQ_NONE = 0,
    MSG_REQ_SHOW,   // msg_linesを全画面表示する
    MSG_REQ_RESTORE,// 直前のシムデータ画面(frame_buf)へ戻す
};
static volatile uint8_t msg_request = MSG_REQ_NONE;
// trueのあいだシムデータによる再描画要求を捨てて表示を保持する(シャットダウン時に使う)
static volatile bool msg_sticky = false;
static char msg_lines[3][MSG_LINE_MAX+1];
static SemaphoreHandle_t msg_done_sem = NULL;// 描画完了を呼び出し元へ通知する
static StaticSemaphore_t msg_done_sem_buf;

// AP表示領域の3行目(本来はSPD/RPM)に重ねる常時表示の警告文字列。空文字なら非表示。
static char alert_text[ALERT_TEXT_MAX+1] = {0};
// AP表示領域3行目の5文字目に常時出すバンク番号。1桁に収まらない場合は'?'。
static char bank_digit = '1';
static volatile bool ap_area_dirty = false;// AP領域の描き直しが要るか。値を変えた後に立てる

// draw_taskへ再描画を要求する。
// 通知をメールボックスとして使っており、メイン領域のレイアウトは最新の1つだけが描かれる。
// LAYOUT_NO_CHANGEなら起こすだけで、保留中のレイアウトは上書きしない。
// https://www.freertos.org/Documentation/02-Kernel/02-Kernel-features/03-Direct-to-task-notifications/05-As-mailbox
//
// 呼び出し元はいずれもタスクコンテキストなので、ISR版(xTaskGenericNotifyFromISR)は使わない。
// この関数の呼び出し元の1つ interprete_rev_sim_data はNimBLEホストタスクから
// 同期的に呼ばれる(ble_sim_data.cのGATTアクセスハンドラ経由)。
static void notify_draw_task(struct LayoutParam param){
    const eNotifyAction action = param.screen_layout==LAYOUT_NO_CHANGE ? eNoAction : eSetValueWithOverwrite;
    xTaskGenericNotify(draw_task_handle, 0, *(uint32_t*)&param, action, NULL);
}

void interprete_rev_sim_data(uint8_t *buf, uint16_t length){
    uint8_t id;
    unsigned int update_flag=0;
    struct LayoutParam layout_param={.screen_layout=LAYOUT_NO_CHANGE, .param={0xFF, 0, 0}};
    printf("interprete_rev_sim_data\n");
    while(length>0){
        id=*buf;
        buf++;
        length--;
        update_flag |= 1<<id;
        switch(id){
        case SEND_DATA_ID_COM_NAV_FREQ:{
            if(length < sizeof(struct ComNavFreq)){
                ESP_LOGE(TAG, "Sim data interprete error: id=%u len=%u", id, length);
                return;
            }
            struct ComNavFreq *d = (struct ComNavFreq*)buf;
            buf += sizeof(struct ComNavFreq);
            length -= sizeof(struct ComNavFreq);
            // printf("ComNavFreq tag:%08lx val:%08lx\n", *(uint32_t*)&d->comNavFreqTag, d->value);
            switch(d->comNavFreqTag.tag1){
            case COM_NAV_FREQ_TAG1_COM:{
                if(d->comNavFreqTag.tag2>=NUM_COM_DATA || d->comNavFreqTag.tag4!=COM_NAV_FREQ_TAG4_FREQUENCY){
                    ESP_LOGE(TAG, "ComNavFreq interprete error: tag=%08lx", *(uint32_t*)&d->comNavFreqTag);
                    return;
                }
                layout_param = (struct LayoutParam){.screen_layout=LAYOUT_FREQ, .param={d->comNavFreqTag.tag1, d->comNavFreqTag.tag2, d->comNavFreqTag.tag3}};
                switch(d->comNavFreqTag.tag3){
                case COM_NAV_FREQ_TAG3_ACTIVE:
                    com[d->comNavFreqTag.tag2].active = d->value;
                    break;
                case COM_NAV_FREQ_TAG3_STANBY:
                    com[d->comNavFreqTag.tag2].stanby = d->value;
                    break;
                default:
                    ESP_LOGE(TAG, "ComNavFreq interprete error: tag=%08lx", *(uint32_t*)&d->comNavFreqTag);
                    return;
                }
                break;
            }
            case COM_NAV_FREQ_TAG1_NAV:{
                if(d->comNavFreqTag.tag2>=NUM_NAV_DATA || d->comNavFreqTag.tag4!=COM_NAV_FREQ_TAG4_FREQUENCY){
                    ESP_LOGE(TAG, "ComNavFreq interprete error: tag=%08lx", *(uint32_t*)&d->comNavFreqTag);
                    return;
                }
                layout_param = (struct LayoutParam){.screen_layout=LAYOUT_FREQ, .param={d->comNavFreqTag.tag1, d->comNavFreqTag.tag2, d->comNavFreqTag.tag3}};
                switch(d->comNavFreqTag.tag3){
                case COM_NAV_FREQ_TAG3_ACTIVE:
                    nav[d->comNavFreqTag.tag2].active = d->value;
                    break;
                case COM_NAV_FREQ_TAG3_STANBY:
                    nav[d->comNavFreqTag.tag2].stanby = d->value;
                    break;
                default:
                    ESP_LOGE(TAG, "ComNavFreq interprete error: tag=%08lx", *(uint32_t*)&d->comNavFreqTag);
                    return;
                }
                break;
            }
            case COM_NAV_FREQ_TAG1_ADF:{
                if(d->comNavFreqTag.tag2>=NUM_ADF_DATA){
                    ESP_LOGE(TAG, "ComNavFreq interprete error: tag=%08lx", *(uint32_t*)&d->comNavFreqTag);
                    return;
                }
                switch(d->comNavFreqTag.tag4){
                case COM_NAV_FREQ_TAG4_AVAILABLE:{
                    switch(d->comNavFreqTag.tag3){
                    case COM_NAV_FREQ_TAG3_ACTIVE:
                        adf_active_available = (bool)d->value;
                        break;
                    case COM_NAV_FREQ_TAG3_STANBY:
                        adf_stanby_available = (bool)d->value;
                        break;
                    default:
                        ESP_LOGE(TAG, "ComNavFreq interprete error: tag=%08lx", *(uint32_t*)&d->comNavFreqTag);
                        return;
                    }
                    break;
                }
                case COM_NAV_FREQ_TAG4_FREQUENCY:{
                    layout_param = (struct LayoutParam){.screen_layout=LAYOUT_FREQ, .param={d->comNavFreqTag.tag1, d->comNavFreqTag.tag2, d->comNavFreqTag.tag3}};
                    switch(d->comNavFreqTag.tag3){
                    case COM_NAV_FREQ_TAG3_ACTIVE:
                        adf[d->comNavFreqTag.tag2].active = d->value;
                        break;
                    case COM_NAV_FREQ_TAG3_STANBY:
                        adf[d->comNavFreqTag.tag2].stanby = d->value;
                        break;
                    default:
                        ESP_LOGE(TAG, "ComNavFreq interprete error: tag=%08lx", *(uint32_t*)&d->comNavFreqTag);
                        return;
                    }
                    break;
                }
                default:{
                    ESP_LOGE(TAG, "ComNavFreq interprete error: tag=%08lx", *(uint32_t*)&d->comNavFreqTag);
                    return;
                }
                }
                break;
            }
            default:{
                ESP_LOGE(TAG, "ComNavFreq interprete error: tag=%08lx", *(uint32_t*)&d->comNavFreqTag);
                return;
            }
            }
            break;
        }
        case SEND_DATA_ID_PROP_MIX_LEVER_POS:{
            if(length < sizeof(struct PropMixLeverPos)){
                ESP_LOGE(TAG, "Sim data interprete error: id=%u len=%u", id, length);
                return;
            }
            if(prop_mix_lever_pos.mixture != ((struct PropMixLeverPos*)buf)->mixture)
                layout_param = (struct LayoutParam){.screen_layout=LAYOUT_PROP_MIX, .param={LAYOUT_PARAM_MIX,0,0}};
            else
                layout_param = (struct LayoutParam){.screen_layout=LAYOUT_PROP_MIX, .param={LAYOUT_PARAM_PROP,0,0}};
            prop_mix_lever_pos = *(struct PropMixLeverPos*)buf;
            buf += sizeof(struct PropMixLeverPos);
            length -= sizeof(struct PropMixLeverPos);
            // printf("mixture:%.1f propeller:%.1f\n", prop_mix_lever_pos.mixture, prop_mix_lever_pos.propeller);
            break;
        }
        case SEND_DATA_ID_WING_CONST:{
            if(length < sizeof(struct WingConst)){
                ESP_LOGE(TAG, "Sim data interprete error: id=%u len=%u", id, length);
                return;
            }
            wing_const = *(struct WingConst*)buf;
            buf += sizeof(struct WingConst);
            length -= sizeof(struct WingConst);
            // printf("FlapNum:%u AileronTrimMax:%.1f AileronTrimMin:%.1f ElevatorTrimMax:%.1f ElevatorTrimMin:%.1f RudderTrimMax:%.1f RudderTrimMin:%.1f\n", wing_const.flaps_num, wing_const.aileron_trim_max_deg, wing_const.aileron_trim_min_deg, wing_const.elevator_trim_max_deg, wing_const.elevator_trim_min_deg, wing_const.rudder_trim_max_deg, wing_const.rudder_trim_min_deg);
            break;
        }
        case SEND_DATA_ID_WING_VAR:{
            if(length < sizeof(struct WingVar)){
                ESP_LOGE(TAG, "Sim data interprete error: id=%u len=%u", id, length);
                return;
            }
            if(wing_var.aileron_trim_deg != ((struct WingVar*)buf)->aileron_trim_deg)
                layout_param = (struct LayoutParam){.screen_layout=LAYOUT_TRIM, .param={LAYOUT_PARAM_AILERON, 0, 0}};
            else if(wing_var.elevator_trim_deg != ((struct WingVar*)buf)->elevator_trim_deg)
                layout_param = (struct LayoutParam){.screen_layout=LAYOUT_TRIM, .param={LAYOUT_PARAM_ELEVATOR, 0, 0}};
            else if(wing_var.rudder_trim_deg != ((struct WingVar*)buf)->rudder_trim_deg)
                layout_param = (struct LayoutParam){.screen_layout=LAYOUT_TRIM, .param={LAYOUT_PARAM_RUDDER, 0, 0}};
            else if(wing_var.flaps_index != ((struct WingVar*)buf)->flaps_index
                    || fabsf(((struct WingVar*)buf)->flaps_trailing_edge_left_angle - flap_angle_on_switch) >= FLAP_ANGLE_SWITCH_DEG){
                layout_param = (struct LayoutParam){.screen_layout=LAYOUT_FLAP, .param={0xFF, 0, 0}};
                flap_angle_on_switch = ((struct WingVar*)buf)->flaps_trailing_edge_left_angle;
            }
            else if(wing_var.spoilers_pos_ratio != ((struct WingVar*)buf)->spoilers_pos_ratio)
                layout_param = (struct LayoutParam){.screen_layout=LAYOUT_PROP_MIX, .param={LAYOUT_PARAM_SPOILER, 0, 0}};
            wing_var = *(struct WingVar*)buf;
            buf += sizeof(struct WingVar);
            length -= sizeof(struct WingVar);
            // printf("FlapIndex:%u FlapAngle:%.1f SpoilerPos:%.3f AileronTrim:%.1f ElevatorTrim:%.1f RudderTrim:%.1f\n", wing_var.flaps_index, wing_var.flaps_trailing_edge_left_angle, wing_var.spoilers_pos_ratio, wing_var.aileron_trim_deg, wing_var.elevator_trim_deg, wing_var.rudder_trim_deg);
            break;
        }
        case SEND_DATA_ID_AUTO_PILOT_MODE:{
            if(length < sizeof(struct AutoPilotMode)){
                ESP_LOGE(TAG, "Sim data interprete error: id=%u len=%u", id, length);
                return;
            }
            auto_pilot_mode = *(struct AutoPilotMode*)buf;
            ap_area_dirty = true;
            buf += sizeof(struct AutoPilotMode);
            length -= sizeof(struct AutoPilotMode);
            printf("AP mode: %04x\n", auto_pilot_mode.mode_flag);
            break;
        }
        case SEND_DATA_ID_AUTO_PILOT_VAR:{
            if(length < sizeof(struct AutoPilotVar)){
                ESP_LOGE(TAG, "Sim data interprete error: id=%u len=%u", id, length);
                return;
            }
            if(auto_pilot_var.airspeed != ((struct AutoPilotVar*)buf)->airspeed)
                layout_param = (struct LayoutParam){.screen_layout=LAYOUT_AP_VAR, .param={LAYOUT_PARAM_AP_AIRSPEED, 0, 0}};
            else if(auto_pilot_var.alt != ((struct AutoPilotVar*)buf)->alt)
                layout_param = (struct LayoutParam){.screen_layout=LAYOUT_AP_VAR, .param={LAYOUT_PARAM_AP_ALT, 0, 0}};
            else if(auto_pilot_var.heading != ((struct AutoPilotVar*)buf)->heading)
                layout_param = (struct LayoutParam){.screen_layout=LAYOUT_AP_VAR, .param={LAYOUT_PARAM_AP_HEADING, 0, 0}};
            else if(auto_pilot_var.vs != ((struct AutoPilotVar*)buf)->vs)
                layout_param = (struct LayoutParam){.screen_layout=LAYOUT_AP_VAR, .param={LAYOUT_PARAM_AP_VS, 0, 0}};
            auto_pilot_var = *(struct AutoPilotVar*)buf;
            buf += sizeof(struct AutoPilotVar);
            length -= sizeof(struct AutoPilotVar);
            // printf("ALT:%lu VS:%ld HDG:%.1f NAV:%u SPD:%u\n", auto_pilot_var.alt, auto_pilot_var.vs, auto_pilot_var.heading, auto_pilot_var.nav_selected, auto_pilot_var.airspeed);
            break;
        }
        default:
            ESP_LOGE(TAG, "Unexpected SendDataID: %u", id);
            return;
        }
    }
    printf("screen layout:%d\n", layout_param.screen_layout);
    notify_draw_task(layout_param);
}

/**
 * BCD32の値を読み取り、整数部の文字列、小数部の文字列を取得する
 * @param bcd32
 * @param whole_num_str 整数部の文字列を格納するchar配列のポインタ。長さは5以上の必要あり。
 * @param frac_str 小数部の文字列を格納するchar配列のポインタ。長さは5以上の必要あり。
*/
void bcd32_to_strs(uint32_t bcd32, char *whole_num_str, char *frac_str){
    whole_num_str[0] = '0' + ((bcd32>>28)&0xF);
    whole_num_str[1] = '0' + ((bcd32>>24)&0xF);
    whole_num_str[2] = '0' + ((bcd32>>20)&0xF);
    whole_num_str[3] = '0' + ((bcd32>>16)&0xF);
    whole_num_str[4] = '\0';
    frac_str[0] = '0' + ((bcd32>>12)&0xF);
    frac_str[1] = '0' + ((bcd32>>8)&0xF);
    frac_str[2] = '0' + ((bcd32>>4)&0xF);
    frac_str[3] = '0' + (bcd32&0xF);
    frac_str[4] = '\0';
}

void clear_frame_buf_all_page(uint8_t *frame_buf, int x_start, int x_end){
    int n = x_end-(x_end-x_start)%sizeof(uint64_t);
    for(int page=0;page<PAGE_NUM;++page){
        int i=x_start;
        for(;i<n;i+=sizeof(uint64_t)){
            *(uint64_t*)(frame_buf+(LCD_WIDTH*page+i)) = 0x0000000000000000;
        }
        for(;i<x_end;++i){
            frame_buf[LCD_WIDTH*page+i]=0x00;
        }
    }
}
void clear_frame_buf(uint8_t *frame_buf, int x_start, int x_end, int page_start, int page_end){
    int n = x_end-(x_end-x_start)%sizeof(uint64_t);
    for(int page=page_start;page<page_end;++page){
        int i=x_start;
        for(;i<n;i+=sizeof(uint64_t)){
            *(uint64_t*)(frame_buf+(LCD_WIDTH*page+i)) = 0x0000000000000000;
        }
        for(;i<x_end;++i){
            frame_buf[LCD_WIDTH*page+i]=0x00;
        }
    }
}

esp_err_t enque_trans_ap_text_area(uint8_t *frame_buf){
    esp_err_t ret;
    for(int page=0;page<PAGE_NUM;++page){
        ret=draw_trans_enque(spi, page, AP_TEXT_AREA_X_OFFSET, frame_buf+(LCD_WIDTH*page+AP_TEXT_AREA_X_OFFSET), LCD_WIDTH-AP_TEXT_AREA_X_OFFSET);
        if(ret){
            return ret;
        }
    }
    return ESP_OK;
}

esp_err_t enque_trans_main_area(uint8_t *frame_buf){
    esp_err_t ret;
    for(int page=0;page<PAGE_NUM;++page){
        ret=draw_trans_enque(spi, page, 0, frame_buf+(LCD_WIDTH*page), MAIN_AREA_WIDTH);
        if(ret){
            return ret;
        }
    }
    return ESP_OK;
}

// 全幅(0～127)を転送する。
// enque_trans_main_area(0～82)とenque_trans_ap_text_area(86～127)の2つでは
// 83列と85列が転送されないため、全画面メッセージの表示と復帰の両方でこちらを使う。
// (復帰に領域転送を使うと83/85列にメッセージの残骸が残り続ける)
esp_err_t enque_trans_full(uint8_t *buf){
    esp_err_t ret;
    for(int page=0;page<PAGE_NUM;++page){
        ret=draw_trans_enque(spi, page, 0, buf+(LCD_WIDTH*page), LCD_WIDTH);
        if(ret){
            return ret;
        }
    }
    return ESP_OK;
}

// AP表示領域の3行目(page4,5)を組み立てる。draw_ap_mode()から呼ぶこと。
// 消去は呼び出し側が済ませている前提(draw_ap_modeがAP領域を毎回全消去する)。
// ★ この行の描画をここ以外に足さないこと。3つの表示が同じ行を分け合っているので、
//   別の場所で「消してから上書きする」を足すと、同じ行の他の表示まで消える。
static void draw_ap_row3(uint8_t *frame_buf){
    char text[ALERT_TEXT_MAX+1] = {0};
    if(alert_text[0]!='\0'){
        // 電池が減っている間は推力のモードが見えなくなるが、そちらを優先する
        snprintf(text, sizeof(text), "%s", alert_text);
    }else{
        const uint16_t flag = auto_pilot_mode.mode_flag;
        // SPDとRPMは排他のはずなので連結しない。両方立つことが実際に起こるのか不明なため、
        // 起きたらログに残す。draw_ap_modeはモードの変化時にしか呼ばれず周期ログにはならない。
        if((flag&MODE_FLAG_AIRSPEED_MODE) && (flag&MODE_FLAG_RPM_MODE))
            ESP_LOGW(TAG, "both airspeed and rpm mode are set, showing SPD");
        if(flag&MODE_FLAG_AIRSPEED_MODE)
            snprintf(text, sizeof(text), "SPD");
        else if(flag&MODE_FLAG_RPM_MODE)
            snprintf(text, sizeof(text), "RPM");
    }
    print_to_buf_8_16(text, ALERT_TEXT_MAX,
                      frame_buf+(LCD_WIDTH*4+AP_TEXT_AREA_X_OFFSET),
                      frame_buf+(LCD_WIDTH*5+AP_TEXT_AREA_X_OFFSET));
    // print_to_buf_8_16は長さで打ち切るので、1文字ならNUL終端は要らない
    print_to_buf_8_16(&bank_digit, 1,
                      frame_buf+(LCD_WIDTH*4+BANK_DIGIT_X),
                      frame_buf+(LCD_WIDTH*5+BANK_DIGIT_X));
}

// msg_linesをmsg_bufへ描画する。各行は8x16フォントで中央寄せする。
static void render_message(uint8_t *msg_buf){
    clear_frame_buf_all_page(msg_buf, 0, LCD_WIDTH);
    for(int i=0;i<3;++i){
        size_t len = strlen(msg_lines[i]);
        if(len==0)
            continue;
        if(len>MSG_LINE_MAX)
            len = MSG_LINE_MAX;
        // 8x16フォントは1文字8px幅なので、x + 8*len が128(画面幅)を超えないようにすること
        int x = ((MSG_LINE_MAX - (int)len)/2)*8;
        print_to_buf_8_16(msg_lines[i], len,
                          msg_buf+(LCD_WIDTH*(2*i)+x),
                          msg_buf+(LCD_WIDTH*(2*i+1)+x));
    }
}

void draw_ap_mode(uint8_t *frame_buf){
    char str[16]={0};
    int len=0;
    uint16_t flag = auto_pilot_mode.mode_flag;
    // clear AP text area of frame_buf
    clear_frame_buf_all_page(frame_buf, AP_TEXT_AREA_X_OFFSET, LCD_WIDTH);

    if(flag&MODE_FLAG_ALT_MODE){
        str[len++]='A';
        str[len++]='L';
        str[len++]='T';
    }
    if(flag&MODE_FLAG_VS_MODE){
        str[len++]='V';
        str[len++]='S';
    }
    if(flag&MODE_FLAG_FLC_MODE){
        str[len++]='F';
        str[len++]='L';
        str[len++]='C';
    }
    if(flag&MODE_FLAG_PITCH_MODE){
        str[len++]='P';
        str[len++]='I';
        str[len++]='T';
        str[len++]='C';
        str[len++]='H';
    }
    if(flag&MODE_FLAG_GLIDESLOPE_HOLD){
        str[len++]='G';
        str[len++]='S';
    }
    str[5] = '\0';
    // print AP mode controlling altitude
    print_to_buf_8_16(str, 5, frame_buf+AP_TEXT_AREA_X_OFFSET, frame_buf+(LCD_WIDTH+AP_TEXT_AREA_X_OFFSET));
    len=0;
    if(flag&MODE_FLAG_NAV_MODE){
        str[len++]='N';
        str[len++]='A';
        str[len++]='V';
    }
    if(flag&MODE_FLAG_HEADING_MODE){
        str[len++]='H';
        str[len++]='D';
        str[len++]='G';
    }
    if(flag&MODE_FLAG_BANK_MODE){
        str[len++]='B';
        str[len++]='N';
        str[len++]='K';
    }
    if(flag&MODE_FLAG_APPROACH_MODE){
        str[len++]='A';
        str[len++]='P';
        str[len++]='R';
    }
    if(flag&MODE_FLAG_BACKCOURSE_MODE){
        str[len++]='B';
        str[len++]='C';
        str[len++]='K';
    }
    str[len]='\0';
    str[5]='\0';
    // print AP mode controlling heading
    print_to_buf_8_16(str, 5, frame_buf+(LCD_WIDTH*2+AP_TEXT_AREA_X_OFFSET), frame_buf+(LCD_WIDTH*3+AP_TEXT_AREA_X_OFFSET));
    len=0;
    // 3行目は推力のAPモードだけではなく、電池警告とバンク番号も同居する。
    // 組み立ては1か所にまとめてある。
    draw_ap_row3(frame_buf);
}

esp_err_t draw_freq_active_stanby(uint8_t *frame_buf, uint32_t bcd32_active, uint32_t bcd32_stanby){
    char str[10];
    esp_err_t ret = ESP_OK;
    bcd32_to_strs(bcd32_active, str, str+5);
    str[8] = '\0';
    if(str[0]!='0'){
        ESP_LOGE(TAG, "Cannot display active frequency: %s.%s", str, str+5);
        ret = ESP_FAIL;
    }
    print_to_buf_12_24(str+1, 3, frame_buf+8, frame_buf+(LCD_WIDTH+8), frame_buf+(LCD_WIDTH*2+8));
    print_to_buf_12_24(str+5, 3, frame_buf+47, frame_buf+(LCD_WIDTH+47), frame_buf+(LCD_WIDTH*2+47));
    clear_frame_buf(frame_buf, 44, 47, 0, 2);
    frame_buf[LCD_WIDTH*2+44]=0x00;
    frame_buf[LCD_WIDTH*2+45]=0x60;// ドット描画
    frame_buf[LCD_WIDTH*2+46]=0x00;
    bcd32_to_strs(bcd32_stanby, str, str+5);
    str[8] = '\0';
    if(str[0]!='0'){
        ESP_LOGE(TAG, "Cannot display stanby frequency: %s.%s", str, str+5);
        ret = ESP_FAIL;
    }
    print_to_buf_12_24(str+1, 3, frame_buf+(LCD_WIDTH*3+8), frame_buf+(LCD_WIDTH*4+8), frame_buf+(LCD_WIDTH*5+8));
    print_to_buf_12_24(str+5, 3, frame_buf+(LCD_WIDTH*3+47), frame_buf+(LCD_WIDTH*4+47), frame_buf+(LCD_WIDTH*5+47));
    clear_frame_buf(frame_buf, 44, 47, 3, 5);
    frame_buf[LCD_WIDTH*5+44]=0x00;
    frame_buf[LCD_WIDTH*5+45]=0x60;// ドット描画
    frame_buf[LCD_WIDTH*5+46]=0x00;
    return ret;
}
esp_err_t draw_freq(uint8_t *frame_buf, struct LayoutFreqParam layout_freq_param){
    char index_str[2];
    index_str[0] = '0' + layout_freq_param.index;
    index_str[1] = '\0';
    switch(layout_freq_param.tag1){
    case COM_NAV_FREQ_TAG1_COM:
        print_to_buf_8_16("C", 1, frame_buf, frame_buf+LCD_WIDTH);
        print_to_buf_8_16(index_str, 1, frame_buf+LCD_WIDTH*2, frame_buf+LCD_WIDTH*3);
        clear_frame_buf(frame_buf, 0, 8, 4, PAGE_NUM);
        draw_freq_active_stanby(frame_buf, com[layout_freq_param.index].active, com[layout_freq_param.index].stanby);
        break;
    case COM_NAV_FREQ_TAG1_NAV:
        print_to_buf_8_16("N", 1, frame_buf+(LCD_WIDTH*2), frame_buf+(LCD_WIDTH*3));
        print_to_buf_8_16(index_str, 1, frame_buf+(LCD_WIDTH*4), frame_buf+(LCD_WIDTH*5));
        clear_frame_buf(frame_buf, 0, 8, 0, 2);
        draw_freq_active_stanby(frame_buf, nav[layout_freq_param.index].active, nav[layout_freq_param.index].stanby);
        break;
    case COM_NAV_FREQ_TAG1_ADF:
        print_to_buf_8_16("A", 1, frame_buf+(LCD_WIDTH*4), frame_buf+(LCD_WIDTH*5));
        print_to_buf_8_16(index_str, 1, frame_buf, frame_buf+LCD_WIDTH);
        clear_frame_buf(frame_buf, 0, 8, 2, 4);
        draw_freq_active_stanby(frame_buf, adf[layout_freq_param.index].active, adf[layout_freq_param.index].stanby);
        break;
    default:
        ESP_LOGE(TAG, "Unknown ComNavFreqTag1(%d) in draw_freq", layout_freq_param.tag1);
        return ESP_FAIL;
    }
    return ESP_OK;
}

esp_err_t draw_prop_mix(uint8_t *frame_buf, uint8_t layout_param_tag){
    char str[8];
    float percent;
    switch(layout_param_tag){
    case LAYOUT_PARAM_PROP:
        percent = prop_mix_lever_pos.propeller;
        print_to_buf_8_16("PRP", 3, frame_buf+(LCD_WIDTH*4), frame_buf+(LCD_WIDTH*5));
        break;
    case LAYOUT_PARAM_MIX:
        percent = prop_mix_lever_pos.mixture;
        print_to_buf_8_16("MIX ", 3, frame_buf+(LCD_WIDTH*4), frame_buf+(LCD_WIDTH*5));
        break;
    case LAYOUT_PARAM_SPOILER:
        percent = wing_var.spoilers_pos_ratio;
        print_to_buf_8_16("SPO ", 3, frame_buf+(LCD_WIDTH*4), frame_buf+(LCD_WIDTH*5));
        break;
    default:
        ESP_LOGE(TAG, "Unknown LayoutParamTag(%d) in draw_prop_mix", layout_param_tag);
        return ESP_FAIL;
    }
    snprintf(str, sizeof(str), "%5.2f%%", percent);
    int i=0;
    for(;i<sizeof(str)-1 && str[i]!='.';++i);
    if(str[i]!='.'){
        ESP_LOGE(TAG, "Unexpected value(%s) is returned by snprintf", str);
        return ESP_FAIL;
    }
    if(i==3){// 100.00% -> 100.0%
        str[5]='%';
        str[6]='\0';
    }
    str[i]='\0';
    print_to_buf_16_32(str, 3, frame_buf, frame_buf+LCD_WIDTH, frame_buf+(LCD_WIDTH*2), frame_buf+(LCD_WIDTH*3));
    clear_frame_buf(frame_buf, 16*i, 16*i+3, 0, 3);
    frame_buf[LCD_WIDTH*3+16*i] = 0x00;
    frame_buf[LCD_WIDTH*3+16*i+1] = 0xe0;// ドット描画
    frame_buf[LCD_WIDTH*3+16*i+2] = 0x00;
    print_to_buf_16_32(str+(i+1), 3, frame_buf+(16*i+3), frame_buf+(LCD_WIDTH+16*i+3), frame_buf+(LCD_WIDTH*2+16*i+3), frame_buf+(LCD_WIDTH*3+16*i+3));
    
    // draw progress bar mergin
    frame_buf[LCD_WIDTH*4+24] = 0x00;
    frame_buf[LCD_WIDTH*4+25] = 0x00;
    frame_buf[LCD_WIDTH*4+26] = 0x00;
    frame_buf[LCD_WIDTH*4+80] = 0x00;
    frame_buf[LCD_WIDTH*4+81] = 0x00;
    frame_buf[LCD_WIDTH*4+82] = 0x00;
    frame_buf[LCD_WIDTH*5+24] = 0x00;
    frame_buf[LCD_WIDTH*5+25] = 0x00;
    frame_buf[LCD_WIDTH*5+26] = 0x00;
    frame_buf[LCD_WIDTH*5+80] = 0x00;
    frame_buf[LCD_WIDTH*5+81] = 0x00;
    frame_buf[LCD_WIDTH*5+82] = 0x00;
    // draw progress bar left side and right side
    frame_buf[LCD_WIDTH*4+27] = 0xf8;
    frame_buf[LCD_WIDTH*5+27] = 0x1f;
    frame_buf[LCD_WIDTH*4+79] = 0xf8;
    frame_buf[LCD_WIDTH*5+79] = 0x1f;
    // draw progress bar inside
    int bar_width = (int)(percent/100.0 * 51.0);
    for(i=0;i<bar_width;++i){
        frame_buf[LCD_WIDTH*4+28+i] = 0xf8;
        frame_buf[LCD_WIDTH*5+28+i] = 0x1f;
    }
    for(;i<51;++i){
        frame_buf[LCD_WIDTH*4+28+i] = 0x08;
        frame_buf[LCD_WIDTH*5+28+i] = 0x10;
    }
    return ESP_OK;
}

esp_err_t draw_trim(uint8_t *frame_buf, uint8_t layout_param_tag){
    float degree, deg_min, deg_max;
    char str[6];
    printf("draw trim\n");
    switch(layout_param_tag){
    case LAYOUT_PARAM_AILERON:
        print_to_buf_8_16("A", 1, frame_buf, frame_buf+LCD_WIDTH);
        clear_frame_buf(frame_buf, 0, 8, 2, 6);
        degree = wing_var.aileron_trim_deg;
        deg_min = wing_const.aileron_trim_min_deg;
        deg_max = wing_const.aileron_trim_max_deg;
        break;
    case LAYOUT_PARAM_ELEVATOR:
        print_to_buf_8_16("E", 1, frame_buf+(LCD_WIDTH*2), frame_buf+(LCD_WIDTH*3));
        clear_frame_buf(frame_buf, 0, 8, 0, 2);
        clear_frame_buf(frame_buf, 0, 8, 4, 6);
        degree = wing_var.elevator_trim_deg;
        deg_min = wing_const.elevator_trim_min_deg;
        deg_max = wing_const.elevator_trim_max_deg;
        break;
    case LAYOUT_PARAM_RUDDER:
        print_to_buf_8_16("R", 1, frame_buf+(LCD_WIDTH*4), frame_buf+(LCD_WIDTH*5));
        clear_frame_buf(frame_buf, 0, 8, 0, 4);
        degree = wing_var.rudder_trim_deg;
        deg_min = wing_const.rudder_trim_min_deg;
        deg_max = wing_const.rudder_trim_max_deg;
        break;
    default:
        ESP_LOGE(TAG, "Unknown LayoutParamTag(%d) in draw_trim", layout_param_tag);
        return ESP_FAIL;
    }
    // 数字は4文字分。小数2桁で収まらなければ小数1桁("-12.3")で描く
    if(snprintf(str, sizeof(str), "%5.2f", degree)!=5 && snprintf(str, sizeof(str), "%5.1f", degree)!=5){
        ESP_LOGE(TAG, "Unexpected degree str. degree:%f, str:%s", degree, str);
        return ESP_FAIL;
    }
    char *dot = strchr(str, '.');
    const int int_len = dot - str;// 2か3
    const int dot_x = 8 + 16*int_len;
    *dot = '\0';
    print_to_buf_16_32(str, int_len, frame_buf+8, frame_buf+(LCD_WIDTH+8), frame_buf+(LCD_WIDTH*2+8), frame_buf+(LCD_WIDTH*3+8));
    clear_frame_buf(frame_buf, dot_x, dot_x+3, 0, 3);
    frame_buf[LCD_WIDTH*3+dot_x] = 0x00;
    frame_buf[LCD_WIDTH*3+dot_x+1] = 0xe0;// ドット描画
    frame_buf[LCD_WIDTH*3+dot_x+2] = 0x00;
    print_to_buf_16_32(dot+1, 4-int_len, frame_buf+(dot_x+3), frame_buf+(LCD_WIDTH+dot_x+3), frame_buf+(LCD_WIDTH*2+dot_x+3), frame_buf+(LCD_WIDTH*3+dot_x+3));
    *(uint64_t*)(frame_buf+75) = 0x001c1c6363631c1c;// draw °   little endian
    clear_frame_buf(frame_buf, 75, 83, 1, 4);

    clear_frame_buf(frame_buf, 8, 13, 4, 6);
    snprintf(str, sizeof(str), "%4.1f", deg_max);
    if(str[2]!='.'){
        ESP_LOGE(TAG, "Unexpected deg_max str. deg_max:%f, str:%s", deg_max, str);
        return ESP_FAIL;
    }
    str[2] = '\0';
    print_to_buf_8_16(str, 2, frame_buf+(LCD_WIDTH*4+13), frame_buf+(LCD_WIDTH*5+13));
    frame_buf[LCD_WIDTH*4+29]=0x00;
    frame_buf[LCD_WIDTH*4+30]=0x00;
    frame_buf[LCD_WIDTH*4+31]=0x00;
    frame_buf[LCD_WIDTH*5+29]=0x00;
    frame_buf[LCD_WIDTH*5+30]=0x18;// ドット描画
    frame_buf[LCD_WIDTH*5+31]=0x00;
    print_to_buf_8_16(str+3, 1, frame_buf+(LCD_WIDTH*4+32), frame_buf+(LCD_WIDTH*5+32));
    clear_frame_buf(frame_buf, 40, 48, 4, 6);
    snprintf(str, sizeof(str), "%5.1f", deg_min);
    if(str[3]!='.'){
        ESP_LOGE(TAG, "Unexpected deg_min str. deg_min:%f, str:%s", deg_min, str);
        return ESP_FAIL;
    }
    str[3] = '\0';
    print_to_buf_8_16(str, 3, frame_buf+(LCD_WIDTH*4+48), frame_buf+(LCD_WIDTH*5+48));
    frame_buf[LCD_WIDTH*4+72]=0x00;
    frame_buf[LCD_WIDTH*4+73]=0x00;
    frame_buf[LCD_WIDTH*4+74]=0x00;
    frame_buf[LCD_WIDTH*5+72]=0x00;
    frame_buf[LCD_WIDTH*5+73]=0x18;// ドット描画
    frame_buf[LCD_WIDTH*5+74]=0x00;
    print_to_buf_8_16(str+4, 1, frame_buf+(LCD_WIDTH*4+75), frame_buf+(LCD_WIDTH*5+75));
    return ESP_OK;
}

esp_err_t draw_flap(uint8_t *frame_buf){
    char str[6];
    clear_frame_buf(frame_buf, 0, 20, 0, 3);
    snprintf(str, sizeof(str), "%4.1f", wing_var.flaps_trailing_edge_left_angle);
    if(str[2]!='.'){
        ESP_LOGE(TAG, "Unexpected flap angle str. angle:%f, str:%s", wing_var.flaps_trailing_edge_left_angle, str);
        return ESP_FAIL;
    }
    str[2] = '\0';
    print_to_buf_12_24(str, 2, frame_buf+20, frame_buf+(LCD_WIDTH+20), frame_buf+(LCD_WIDTH*2+20));
    clear_frame_buf(frame_buf, 44, 47, 0, 2);
    frame_buf[LCD_WIDTH*2+44]=0x00;
    frame_buf[LCD_WIDTH*2+45]=0x60;// ドット描画
    frame_buf[LCD_WIDTH*2+46]=0x00;
    print_to_buf_12_24(str+3, 1, frame_buf+47, frame_buf+(LCD_WIDTH+47), frame_buf+(LCD_WIDTH*2+47));
    *(uint64_t*)(frame_buf+59) = 0x001c1c6363631c1c;// draw °   little endian
    *(uint64_t*)(frame_buf+(LCD_WIDTH+59)) = 0x0000000000000000;
    *(uint64_t*)(frame_buf+(LCD_WIDTH*2+59)) = 0x0000000000000000;
    clear_frame_buf(frame_buf, 67, 83, 0, 3);
    clear_frame_buf(frame_buf, 0, 13, 3, 6);
    if(snprintf(str, sizeof(str), "%2d/%-2d", wing_var.flaps_index, wing_const.flaps_num)!=5){
        ESP_LOGE(TAG, "Unexpected flap str. index:%d, num:%d, str:%s", wing_var.flaps_index, wing_const.flaps_num, str);
        return ESP_FAIL;
    }
    print_to_buf_12_24(str, 5, frame_buf+(LCD_WIDTH*3+13), frame_buf+(LCD_WIDTH*4+13), frame_buf+(LCD_WIDTH*5+13));
    clear_frame_buf(frame_buf, 73, 83, 3, 6);
    return ESP_OK;
}

esp_err_t draw_ap_var(uint8_t *frame_buf, uint8_t layout_param_tag){
    char str[13];
    switch(layout_param_tag){
    case LAYOUT_PARAM_AP_AIRSPEED:
        print_to_buf_8_16("AP AIRSPD", 9, frame_buf, frame_buf+LCD_WIDTH);
        clear_frame_buf(frame_buf, 72, 83, 0, 2);
        snprintf(str, sizeof(str), "%5d", auto_pilot_var.airspeed);
        break;
    case LAYOUT_PARAM_AP_ALT:
        print_to_buf_8_16("AP ALT", 6, frame_buf, frame_buf+LCD_WIDTH);
        clear_frame_buf(frame_buf, 48, 83, 0, 2);
        snprintf(str, sizeof(str), "%5ld", auto_pilot_var.alt);
        break;
    case LAYOUT_PARAM_AP_HEADING:
        print_to_buf_8_16("AP HEADING", 10, frame_buf, frame_buf+LCD_WIDTH);
        clear_frame_buf(frame_buf, 80, 83, 0, 2);
        snprintf(str, sizeof(str), "%5.1f", auto_pilot_var.heading);
        break;
    case LAYOUT_PARAM_AP_VS:
        print_to_buf_8_16("AP VS", 5, frame_buf, frame_buf+LCD_WIDTH);
        clear_frame_buf(frame_buf, 40, 83, 0, 2);
        if(auto_pilot_var.vs<100000 && auto_pilot_var.vs>-10000){
            snprintf(str, sizeof(str), "%5ld", auto_pilot_var.vs);
        }else{
            snprintf(str, sizeof(str), "%4ldk", auto_pilot_var.vs/1000);
        }
        break;
    default:
        ESP_LOGE(TAG, "Unknown LayoutParamTag(%d) in draw_ap_var", layout_param_tag);
        return ESP_FAIL;
    }
    clear_frame_buf(frame_buf, 0, 3, 2, 6);
    print_to_buf_16_32(str, 5, frame_buf+(LCD_WIDTH*2+3), frame_buf+(LCD_WIDTH*3+3), frame_buf+(LCD_WIDTH*4+3), frame_buf+(LCD_WIDTH*5+3));
    return ESP_OK;
}

void draw_loop(void *xParam){
    struct LayoutParam param;
    TickType_t xLastWakeTime;
    static uint8_t frame_buf[LCD_WIDTH*PAGE_NUM] = {0};
    // 全画面メッセージ用。frame_buf(シムデータ画面)を壊さないため別バッファに描く。
    // これにより復帰はenque_trans_full(frame_buf)だけで済み、レイアウトの再計算が要らない。
    static uint8_t msg_buf[LCD_WIDTH*PAGE_NUM] = {0};
    esp_err_t ret;
    for(int i=0;i<PAGE_NUM;++i)
        frame_buf[(AP_TEXT_AREA_X_OFFSET-2)+i*LCD_WIDTH] = 0xFF;
    while(true){
        if(xTaskGenericNotifyWait(0, 0, UINT32_MAX, (uint32_t*)&param, portMAX_DELAY)==pdFAIL)
            continue;
        xLastWakeTime = xTaskGetTickCount();
        const bool ap_redraw = ap_area_dirty;
        if(ap_redraw){// メッセージ表示中でもframe_bufには描いておき、復帰時の全画面転送で出す
            ap_area_dirty = false;// 描く前に下ろす(描いている間の変更を次で拾う)
            draw_ap_mode(frame_buf);// 3行目(警告とバンク番号)もこの中で描かれる
        }

        // メッセージ要求はシムデータの描画より優先して処理する。
        // 同時に来たシムデータの1回分は描かれないが、次の更新で描き直されるので対策していない。
        if(msg_request==MSG_REQ_SHOW){
            render_message(msg_buf);
            ret=enque_trans_full(msg_buf);
            if(ret){
                ESP_LOGE(TAG, "Fail to enque trans(message):%d", ret);
            }
        }else if(msg_request==MSG_REQ_RESTORE){
            ret=enque_trans_full(frame_buf);
            if(ret){
                ESP_LOGE(TAG, "Fail to enque trans(restore):%d", ret);
            }
        }else if(msg_sticky){
            // シャットダウン時の最終表示を保持するため、シムデータの描画要求は捨てる
        }else{
            printf("Get notify in draw_loop:%d, %d\n", param.screen_layout, param.param[0]);
            //Drawing process
            if(ap_redraw){
                ret=enque_trans_ap_text_area(frame_buf);
                if(ret){
                    ESP_LOGE(TAG, "Fail to enque trans:%d", ret);
                }
            }
            switch(param.screen_layout){
            case LAYOUT_FREQ:
                draw_freq(frame_buf, *(struct LayoutFreqParam*)param.param);
                ret=enque_trans_main_area(frame_buf);
                if(ret){
                    ESP_LOGE(TAG, "Fail to enque trans:%d", ret);
                }
                break;
            case LAYOUT_PROP_MIX:
                draw_prop_mix(frame_buf, param.param[0]);
                ret=enque_trans_main_area(frame_buf);
                if(ret){
                    ESP_LOGE(TAG, "Fail to enque trans:%d", ret);
                }
                break;
            case LAYOUT_TRIM:
                draw_trim(frame_buf, param.param[0]);
                ret=enque_trans_main_area(frame_buf);
                if(ret){
                    ESP_LOGE(TAG, "Fail to enque trans:%d", ret);
                }
                break;
            case LAYOUT_FLAP:
                draw_flap(frame_buf);
                ret=enque_trans_main_area(frame_buf);
                if(ret){
                    ESP_LOGE(TAG, "Fail to enque trans:%d", ret);
                }
                break;
            case LAYOUT_AP_VAR:
                draw_ap_var(frame_buf, param.param[0]);
                ret=enque_trans_main_area(frame_buf);
                if(ret){
                    ESP_LOGE(TAG, "Fail to enque trans:%d", ret);
                }
                break;
            case LAYOUT_NO_CHANGE:
                break;
            default:
                ESP_LOGE(TAG, "Unknown screen layout(%d) in draw_loop", param.screen_layout);
                break;
            }
        }
        // 転送完了待ちと待機は共通。キューが空なら wait_trans_complete は何もしないので、
        // 何も描かなかった場合(msg_sticky時など)もそのまま通してよい。
        ret = wait_trans_complete(spi);
        if(ret){
            ESP_LOGE(TAG, "Fail to wait trans:%d", ret);
        }
        if(msg_request!=MSG_REQ_NONE){// 転送が完了してから呼び出し元を起こす
            msg_request = MSG_REQ_NONE;
            xSemaphoreGive(msg_done_sem);
        }
        xTaskDelayUntil(&xLastWakeTime, pdMS_TO_TICKS(30));//33.333 FPS
    }
}

// draw_taskへ要求を出し、SPI転送が完了するまで待つ。
// 完了を待つのは、シャットダウン時に「メッセージが実際にLCDへ書き込まれたこと」を
// 確認してから次(BLE停止→ディープスリープ)へ進む必要があるため。
// 待たずに眠ると転送がキューに残ったままになり、画面が途中までしか描かれない、
// あるいは何も出ないまま眠ることになり、この機能の目的を果たせない。
// 警告表示でも、5秒の表示時間を実際に表示された時点から数えられる利点がある。
static esp_err_t request_and_wait(uint8_t request, uint32_t timeout_ms){
    if(draw_task_handle==NULL || msg_done_sem==NULL){
        ESP_LOGE(TAG, "display is not initialized");
        return ESP_ERR_INVALID_STATE;
    }
    xSemaphoreTake(msg_done_sem, 0);// 前回タイムアウトした際の取り残しを捨てる
    msg_request = request;
    struct LayoutParam p = {.screen_layout=LAYOUT_NO_CHANGE, .param={0, 0, 0}};
    notify_draw_task(p);
    if(xSemaphoreTake(msg_done_sem, pdMS_TO_TICKS(timeout_ms))!=pdTRUE){
        ESP_LOGE(TAG, "display request(%u) timeout", request);
        return ESP_ERR_TIMEOUT;
    }
    return ESP_OK;
}

esp_err_t display_show_message(const char *line1, const char *line2, const char *line3,
                               bool sticky, uint32_t timeout_ms){
    const char *src[3] = {line1, line2, line3};
    for(int i=0;i<3;++i)
        snprintf(msg_lines[i], sizeof(msg_lines[i]), "%s", src[i]!=NULL ? src[i] : "");
    msg_sticky = sticky;
    return request_and_wait(MSG_REQ_SHOW, timeout_ms);
}

esp_err_t display_restore(uint32_t timeout_ms){
    msg_sticky = false;
    return request_and_wait(MSG_REQ_RESTORE, timeout_ms);
}

esp_err_t display_set_battery_alert(const char *text){
    if(draw_task_handle==NULL){
        ESP_LOGE(TAG, "display is not initialized");
        return ESP_ERR_INVALID_STATE;
    }
    snprintf(alert_text, sizeof(alert_text), "%s", text!=NULL ? text : "");
    // AP領域を描き直させる。draw_ap_modeは保持しているauto_pilot_modeから再構成するので、
    // NULLで解除した場合は本来のSPD/RPM表示に戻る。
    ap_area_dirty = true;
    struct LayoutParam p = {.screen_layout=LAYOUT_NO_CHANGE, .param={0, 0, 0}};
    notify_draw_task(p);
    return ESP_OK;
}

esp_err_t display_set_bank(uint8_t bank){
    if(draw_task_handle==NULL){
        ESP_LOGE(TAG, "display is not initialized");
        return ESP_ERR_INVALID_STATE;
    }
    // 表示は1始まり。5文字目の1桁に収まらない場合は'?'を出す
    if(bank < 9){
        bank_digit = (char)('1' + bank);
    }else{
        ESP_LOGW(TAG, "bank %u does not fit in one digit", bank);
        bank_digit = '?';
    }
    ap_area_dirty = true;
    struct LayoutParam p = {.screen_layout=LAYOUT_NO_CHANGE, .param={0, 0, 0}};
    notify_draw_task(p);
    return ESP_OK;
}

esp_err_t lcd_init_draw(void){
    esp_err_t ret;
    uint8_t buf[LCD_WIDTH] = {0};
    buf[AP_TEXT_AREA_X_OFFSET-2] = 0xFF;
    for(int page=0;page<PAGE_NUM;++page){
        ret = draw_trans_enque(spi, page, 0, buf, sizeof(buf));
        if(ret!=ESP_OK)
            return ret;
    }
    ret = wait_trans_complete(spi);
    if(ret!=ESP_OK)
        return ret;
    return ESP_OK;
}

esp_err_t display_init(void){
    static StaticTask_t xTaskBuffer;
    static StackType_t xStack[STACK_SIZE];
    spi = lcd_init();
    if(spi==NULL)
        return ESP_FAIL;
    if(lcd_init_draw()!=ESP_OK)
        return ESP_FAIL;
    msg_done_sem = xSemaphoreCreateBinaryStatic(&msg_done_sem_buf);// タスク生成より前に用意する
    if(msg_done_sem==NULL){
        ESP_LOGE(TAG, "xSemaphoreCreateBinaryStatic returned NULL");
        return ESP_FAIL;
    }
    draw_task_handle = xTaskCreateStatic(draw_loop, "draw_task", STACK_SIZE, NULL, 1, xStack, &xTaskBuffer);
    if(draw_task_handle==NULL){
        ESP_LOGE(TAG, "xTaskCreateStatic returned NULL");
        return ESP_FAIL;
    }
    return ESP_OK;
}