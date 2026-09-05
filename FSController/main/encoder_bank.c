#include "encoder_bank.h"

#include <esp_log.h>

#include "display_sim_data.h"

// バンク切り替えに使うタクトSW。read_buttons()のビット位置で指定する(bit0がSW1)。
// 天面の左側2個(エンコーダに近い側)をSW5/SW6として配線する前提で、奥のSW5が「次」。
// SW1～SW4がHIDへ公開される4個になる。
// 配線の前提は encoder_bank_implementation.md 1章(I1/I2)を参照。
#define BANK_NEXT_BUTTON_BIT 4// SW5 天面の左列 奥
#define BANK_PREV_BUTTON_BIT 5// SW6 天面の左列 手前
#define EXPOSED_BUTTON_NUM 4// HIDへ出すタクトSWの数(SW1～SW4)

// 1バンク内の並び。ボタン番号は bank*ENCODER_BANK_BUTTONS_PER_BANK + n + 1。
//   n = 0～3   タクトSW1～SW4(レベルをそのまま)
//   n = 4～11  エンコーダE1～E4の2方向。1個あたり2つが隣り合う
// MSFSの割り当て画面にはバンク単位でまとまって並ぶ(1～12がバンク1、13～24がバンク2…)。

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

// ★ 一時コード: パルス幅(Q6)を実測するための仮想回転の注入。測り終わったら取り除く。
// SW5(IO27)を押すとE1へ TEST_BURST_COUNTS カウントを積む。SW6は累計のクリア。
// この間バンク切り替えは止める(ボタン番号が動くと割り当てが壊れるため)。
// 手順は firmware_design_notes/encoder_bank_implementation.md 6-3。
// ホストテストは 0 を定義してからincludeするので、本来の動作のまま検査される。
#ifndef ENCODER_BANK_TEST_ROTATION
#define ENCODER_BANK_TEST_ROTATION 1
#endif
#define TEST_BURST_COUNTS 50

#define TAG "EncoderBank"

_Static_assert(ENCODER_BANK_BUTTON_NUM % 8 == 0,
               "ENCODER_BANK_BUTTON_NUM must be a multiple of 8 so the report needs no padding");
_Static_assert(PULSE_TICKS >= 1 && PULSE_TICKS <= 127,
               "the remaining pulse count lives in a signed byte whose sign carries the direction");
_Static_assert(GAP_TICKS >= 1,
               "consecutive counts drive the same button and merge into one press without a gap");
_Static_assert(EXPOSED_BUTTON_NUM + 4*2 == ENCODER_BANK_BUTTONS_PER_BANK,
               "the bank layout must account for every button in a bank");
_Static_assert(BANK_NEXT_BUTTON_BIT >= EXPOSED_BUTTON_NUM && BANK_PREV_BUTTON_BIT >= EXPOSED_BUTTON_NUM,
               "the bank switches are not reported to the host, so they must sit above the exposed ones");
_Static_assert(BANK_NEXT_BUTTON_BIT != BANK_PREV_BUTTON_BIT,
               "one switch cannot be both");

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

#if ENCODER_BANK_TEST_ROTATION
// ★ 一時コード: 焼き直さずに幅を変えられるようにする。SW6(IO14)で次の設定へ。
// 単位はレポート周期(20ms)。{パルス, ギャップ}
static const int8_t test_widths[][2] = {{1,1}, {2,1}, {3,2}, {4,2}, {6,3}};
static int test_width_index = 1;// 既定の40ms/20msから始める
#define ACTIVE_PULSE_TICKS (test_widths[test_width_index][0])
#define ACTIVE_GAP_TICKS (test_widths[test_width_index][1])
#else
#define ACTIVE_PULSE_TICKS PULSE_TICKS
#define ACTIVE_GAP_TICKS GAP_TICKS
#endif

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
    // 起動時からバンク1が見えるようにしておく。battery_monitorが
    // display_set_battery_alert()を押し込むのと同じ向きの依存。
    display_set_bank(current_bank);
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

#if !ENCODER_BANK_TEST_ROTATION
// deltaは+1(次)か-1(前)。端では循環する(8の次は1、1の前は8)。
static void change_bank(int delta){
    current_bank = (uint8_t)((current_bank + ENCODER_BANK_NUM + delta) % ENCODER_BANK_NUM);
    // 出している途中のパルスと、まだ出していないカウントは捨てる。
    // 残すと切り替え前の対象のカウントを新しい対象へ流し込むことになり、
    // パルスを出したままにすると古いバンクのボタンが押しっぱなしで残る。
    clear_pulses();
    display_set_bank(current_bank);// 変化した時だけ呼ぶ。50Hzで呼ぶと描画要求を出し続ける
    // 20ms周期のタスクから呼ばれるが、ここは変化した時しか通らないのでINFOでよい
    ESP_LOGI(TAG, "bank %u", current_bank+1);// 表示と揃えて1始まりで出す
}
#endif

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
            pulse_left[i] = ACTIVE_PULSE_TICKS;
        }else if(pending[i] < 0){
            ++pending[i];
            pulse_left[i] = -ACTIVE_PULSE_TICKS;
        }
    }

    // 今回のぶんを消費して、このレポートで出す向きを返す
    if(pulse_left[i] > 0){
        --pulse_left[i];
        if(pulse_left[i]==0)
            gap_left[i] = ACTIVE_GAP_TICKS;
        return 1;
    }
    if(pulse_left[i] < 0){
        ++pulse_left[i];
        if(pulse_left[i]==0)
            gap_left[i] = ACTIVE_GAP_TICKS;
        return -1;
    }
    if(gap_left[i] > 0)
        --gap_left[i];
    return 0;
}

// HIDのボタンはレポート内でLSBファーストに並ぶ。indexは0始まり(ボタン番号-1)。
static void set_button(uint8_t (*dst)[ENCODER_BANK_BUTTON_BYTES], int index){
    (*dst)[index/8] |= (uint8_t)(1 << (index%8));
}

void encoder_bank_update(uint8_t raw_buttons, const int8_t (*dial_diff)[4],
                         uint8_t (*dst_buttons)[ENCODER_BANK_BUTTON_BYTES]){
    const uint8_t rising = raw_buttons & ~prev_raw_buttons;
    prev_raw_buttons = raw_buttons;

#if ENCODER_BANK_TEST_ROTATION
    // ★ 一時コード。SW5でE1へカウントを積む。バンクは動かさない。
    _Static_assert(TEST_BURST_COUNTS <= 127, "the backlog is a signed byte");
    static unsigned test_injected = 0;
    static int test_remaining = 0;
    if(rising & (1<<BANK_NEXT_BUTTON_BIT)){
        if(test_remaining != 0)// 前回を出し切る前に押した。累計と実際がずれるので気付けるようにする
            ESP_LOGW(TAG, "test: previous burst still has %d counts left", test_remaining);
        test_remaining = TEST_BURST_COUNTS;
        test_injected += TEST_BURST_COUNTS;
        ESP_LOGI(TAG, "test: +%d counts, total %u, pulse %dms gap %dms",
                 TEST_BURST_COUNTS, test_injected, ACTIVE_PULSE_TICKS*20, ACTIVE_GAP_TICKS*20);
    }
    if(rising & (1<<BANK_PREV_BUTTON_BIT)){
        // 幅を次の設定へ進め、累計と出しかけを捨てる。1周すると元に戻る
        test_width_index = (test_width_index+1) % (int)(sizeof(test_widths)/sizeof(test_widths[0]));
        test_injected = 0;
        test_remaining = 0;
        clear_pulses();
        ESP_LOGI(TAG, "test: now pulse %dms gap %dms (%dms per count), total cleared",
                 ACTIVE_PULSE_TICKS*20, ACTIVE_GAP_TICKS*20,
                 (ACTIVE_PULSE_TICKS+ACTIVE_GAP_TICKS)*20);
    }
    // ★ 保留が空いた時だけ1カウントずつ渡す。まとめて積むとstep_pulseの飽和
    //   (PENDING_MAX)に切り詰められ、出るのは8カウントだけになる。
    //   この形なら保留は常に1以下で飽和に触れず、排出の速さはPULSE+GAPが決める。
    if(test_remaining > 0 && pending[0] == 0){
        pending[0] = 1;
        --test_remaining;
    }
#else
    // 同時押しは順に処理する。次と前が相殺されて何も起きないだけなので特別扱いしない。
    // 長押しのリピートは作らない(1回押す = 1段)。
    if(rising & (1<<BANK_NEXT_BUTTON_BIT))
        change_bank(+1);
    if(rising & (1<<BANK_PREV_BUTTON_BIT))
        change_bank(-1);
#endif

    // 毎回ゼロから組み直す。バンクが変わるとビット位置が1バンクぶんずれるので、
    // 前回の内容を残すと古いバンクのボタンが押しっぱなしで残る。
    for(int i=0;i<ENCODER_BANK_BUTTON_BYTES;++i)
        (*dst_buttons)[i] = 0;

    const int base = current_bank * ENCODER_BANK_BUTTONS_PER_BANK;
    // タクトSWはレベルのまま渡す。押したままバンクを切り替えると、古いバンクの
    // ビットが0になり新しいバンクのビットが1になる(離して押し直したように見える)。
    for(int n=0;n<EXPOSED_BUTTON_NUM;++n){
        if(raw_buttons & (1<<n))
            set_button(dst_buttons, base + n);
    }
    // ★ step_pulseはパルスとギャップの残り周期を進めるので、ビットを立てるかどうかに
    //   関わらず毎周期4本すべてで呼ぶこと。ここに早期continueを足すとパルスが止まる。
    for(int i=0;i<4;++i){
#if ENCODER_BANK_TEST_ROTATION
        const int diff = 0;// ★ 一時コード。浮いたピンのノイズを混ぜない
#else
        const int diff = (*dial_diff)[i];
#endif
        const int dir = step_pulse(i, diff);
        if(dir > 0)
            set_button(dst_buttons, base + EXPOSED_BUTTON_NUM + i*2);
        else if(dir < 0)
            set_button(dst_buttons, base + EXPOSED_BUTTON_NUM + i*2 + 1);
    }
}
