#include "encoder_bank.h"

#include <esp_log.h>

// バンク切り替えに使うタクトSW。read_buttons()のビット位置で指定する(bit0がSW1)。
// 天面の左側2個(エンコーダに近い側)をSW5/SW6として配線する前提で、奥のSW5が「次」。
// SW1～SW4がHIDへ公開される4個になる。
// 配線の前提は encoder_bank_implementation.md 1章(I1/I2)を参照。
#define BANK_NEXT_BUTTON_BIT 4// SW5 天面の左列 奥
#define BANK_PREV_BUTTON_BIT 5// SW6 天面の左列 手前

// エンコーダの1カウントをボタンのパルスとして出す。単位はレポート周期(20ms)。
// パルスとギャップの両方が要る: 連続する2カウントは同じボタンなので、間にLowを
// 挟まないとMSFSからは1回の長押しに見えて2カウント目が消える。
// したがって1カウントの所要時間は PULSE_TICKS + GAP_TICKS。
// ★ この2つの値は実機で決める(encoder_bank.md Q6)。
//   測る前に同 5-6 を読むこと。MSFSの Input repetition がONのままだと
//   取りこぼしと重複が混ざって結果を解釈できない。
#define PULSE_TICKS 2// 40ms
#define GAP_TICKS 1// 20ms
// ダイヤルごとの保留カウントの上限。速く回すと出力が追いつかず必ず遅れが積み上がるので、
// 頭打ちにして超過は捨てる。手を止めた後もクリックが延々と続くのを防ぐため。
#define PENDING_MAX 8

#define TAG "EncoderBank"

_Static_assert(ENCODER_BANK_BUTTON_NUM % 8 == 0,
               "ENCODER_BANK_BUTTON_NUM must be a multiple of 8 so the report needs no padding");
_Static_assert(PULSE_TICKS >= 1 && PULSE_TICKS <= 127,
               "the remaining pulse count lives in a signed byte whose sign carries the direction");
_Static_assert(GAP_TICKS >= 1,
               "consecutive counts drive the same button and merge into one press without a gap");

static uint8_t current_bank = 0;
// 押した瞬間(0->1)だけを拾うための前回値。
static uint8_t prev_raw_buttons = 0;

// ダイヤル4個ぶんのパルス生成の状態。
// ★ 符号はPCNTが増える向きというだけで、実際にどちらへ回すと正になるかは未確認。
//   ずれていても、MSFS側で2つのボタンの割り当てを入れ替えれば済む。
static int8_t pending[4];// まだ出していないカウント
static int8_t pulse_left[4];// パルスの残り周期。符号が向き、絶対値が残り数。0なら出していない
static uint8_t gap_left[4];// ギャップの残り周期
static unsigned dropped[4];// 飽和して捨てたカウント数。出し切った時にまとめてログへ

static void clear_pulses(void){
    for(int i=0;i<4;++i){
        pending[i] = 0;
        pulse_left[i] = 0;
        gap_left[i] = 0;
        dropped[i] = 0;
    }
}

esp_err_t encoder_bank_init(void){
    current_bank = 0;
    prev_raw_buttons = 0;
    clear_pulses();
    ESP_LOGI(TAG, "init: %d banks x %d buttons = %d buttons, pulse %dms gap %dms",
             ENCODER_BANK_NUM, ENCODER_BANK_BUTTONS_PER_BANK, ENCODER_BANK_BUTTON_NUM,
             PULSE_TICKS*20, GAP_TICKS*20);
    return ESP_OK;
}

void encoder_bank_reset(void){
    // 全ビットを「押されていた」ことにしておく。切断中に押されたままだったSWで
    // 立ち上がりを作らないため。離せば次の周期で0に落ちるので、押し直しは効く。
    prev_raw_buttons = 0xFF;
    // 切断した時点で出し切れずに残っていたカウントを、再接続後へ持ち越さない。
    // 切断中に回されたぶんはここには入っていない(この関数が呼ばれないため)。
    // そちらはPCNTに溜まっているので、呼び出し元がこの直前に差分を1回空読みして捨てる。
    clear_pulses();
}

// deltaは+1(次)か-1(前)。端では循環する(8の次は1、1の前は8)。
static void change_bank(int delta){
    current_bank = (uint8_t)((current_bank + ENCODER_BANK_NUM + delta) % ENCODER_BANK_NUM);
    // 出している途中のパルスと、まだ出していないカウントは捨てる。
    // 残すと切り替え前の対象のカウントを新しい対象へ流し込むことになり、
    // パルスを出したままにすると古いバンクのボタンが押しっぱなしで残る。
    clear_pulses();
    // 20ms周期のタスクから呼ばれるが、ここは変化した時しか通らないのでINFOでよい
    ESP_LOGI(TAG, "bank %u", current_bank+1);// 表示と揃えて1始まりで出す
}

// ダイヤル1個を1周期ぶん進め、今回のレポートで出す向きを返す(0なら出さない)。
static int step_pulse(int i, int diff){
    int p = pending[i] + diff;
    if(p > PENDING_MAX){
        dropped[i] += p - PENDING_MAX;
        p = PENDING_MAX;
    }else if(p < -PENDING_MAX){
        dropped[i] += -PENDING_MAX - p;
        p = -PENDING_MAX;
    }
    pending[i] = (int8_t)p;

    if(pending[i]==0 && dropped[i]>0){
        // 周期的には出ない。取りこぼした一連の回転を出し切った時だけ通る
        ESP_LOGW(TAG, "dial %d: dropped %u counts, turned faster than the pulse rate", i+1, dropped[i]);
        dropped[i] = 0;
    }

    // パルス中でもギャップ中でもなければ、次のカウントを1つ取り出して出し始める
    if(pulse_left[i]==0 && gap_left[i]==0){
        if(pending[i] > 0){
            --pending[i];
            pulse_left[i] = PULSE_TICKS;
        }else if(pending[i] < 0){
            ++pending[i];
            pulse_left[i] = -PULSE_TICKS;
        }
    }

    // 今回のぶんを消費して、このレポートで出す向きを返す
    if(pulse_left[i] > 0){
        --pulse_left[i];
        if(pulse_left[i]==0)
            gap_left[i] = GAP_TICKS;
        return 1;
    }
    if(pulse_left[i] < 0){
        ++pulse_left[i];
        if(pulse_left[i]==0)
            gap_left[i] = GAP_TICKS;
        return -1;
    }
    if(gap_left[i] > 0)
        --gap_left[i];
    return 0;
}

void encoder_bank_update(uint8_t raw_buttons, const int8_t (*dial_diff)[4],
                         uint8_t (*dst_buttons)[ENCODER_BANK_BUTTON_BYTES]){
    const uint8_t rising = raw_buttons & ~prev_raw_buttons;
    prev_raw_buttons = raw_buttons;

    // 同時押しは順に処理する。次と前が相殺されて何も起きないだけなので特別扱いしない。
    // 長押しのリピートは作らない(1回押す = 1段)。
    if(rising & (1<<BANK_NEXT_BUTTON_BIT))
        change_bank(+1);
    if(rising & (1<<BANK_PREV_BUTTON_BIT))
        change_bank(-1);

    int dir[4];
    for(int i=0;i<4;++i)
        dir[i] = step_pulse(i, (*dial_diff)[i]);

    // ビット配置(タクトSW4個 + dir[] をバンクの位置へ)はブロック4で入れる。
    // それまでは全0を返す。
    (void)dir;
    for(int i=0;i<ENCODER_BANK_BUTTON_BYTES;++i)
        (*dst_buttons)[i] = 0;
}
