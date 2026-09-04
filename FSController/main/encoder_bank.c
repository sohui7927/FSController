#include "encoder_bank.h"

#include <esp_log.h>

// バンク切り替えに使うタクトSW。read_buttons()のビット位置で指定する(bit0がSW1)。
// 天面の左側2個(エンコーダに近い側)をSW5/SW6として配線する前提で、奥のSW5が「次」。
// SW1～SW4がHIDへ公開される4個になる。
// 配線の前提は encoder_bank_implementation.md 1章(I1/I2)を参照。
#define BANK_NEXT_BUTTON_BIT 4// SW5 天面の左列 奥
#define BANK_PREV_BUTTON_BIT 5// SW6 天面の左列 手前

#define TAG "EncoderBank"

_Static_assert(ENCODER_BANK_BUTTON_NUM % 8 == 0,
               "ENCODER_BANK_BUTTON_NUM must be a multiple of 8 so the report needs no padding");

static uint8_t current_bank = 0;
// 押した瞬間(0->1)だけを拾うための前回値。
static uint8_t prev_raw_buttons = 0;

esp_err_t encoder_bank_init(void){
    current_bank = 0;
    prev_raw_buttons = 0;
    ESP_LOGI(TAG, "init: %d banks x %d buttons = %d buttons",
             ENCODER_BANK_NUM, ENCODER_BANK_BUTTONS_PER_BANK, ENCODER_BANK_BUTTON_NUM);
    return ESP_OK;
}

void encoder_bank_reset(void){
    // 全ビットを「押されていた」ことにしておく。切断中に押されたままだったSWで
    // 立ち上がりを作らないため。離せば次の周期で0に落ちるので、押し直しは効く。
    prev_raw_buttons = 0xFF;
}

// deltaは+1(次)か-1(前)。端では循環する(8の次は1、1の前は8)。
static void change_bank(int delta){
    current_bank = (uint8_t)((current_bank + ENCODER_BANK_NUM + delta) % ENCODER_BANK_NUM);
    // 20ms周期のタスクから呼ばれるが、ここは変化した時しか通らないのでINFOでよい
    ESP_LOGI(TAG, "bank %u", current_bank+1);// 表示と揃えて1始まりで出す
}

void encoder_bank_update(uint8_t raw_buttons, const int8_t dial_diff[4], uint8_t *dst_buttons){
    const uint8_t rising = raw_buttons & ~prev_raw_buttons;
    prev_raw_buttons = raw_buttons;

    // 同時押しは順に処理する。次と前が相殺されて何も起きないだけなので特別扱いしない。
    // 長押しのリピートは作らない(1回押す = 1段)。
    if(rising & (1<<BANK_NEXT_BUTTON_BIT))
        change_bank(+1);
    if(rising & (1<<BANK_PREV_BUTTON_BIT))
        change_bank(-1);

    // ボタンビット列の組み立てはブロック3(パルス生成)とブロック4(ビット配置)で入れる。
    // それまでは全0を返す。
    (void)dial_diff;
    for(int i=0;i<ENCODER_BANK_BUTTON_BYTES;++i)
        dst_buttons[i] = 0;
}

uint8_t encoder_bank_get(void){
    return current_bank;
}
