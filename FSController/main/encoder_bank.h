#include <stdint.h>
#include <esp_err.h>

// 仮想ロータリーエンコーダのバンク切り替え。
// 物理エンコーダは4個しかないが、割り当てたい対象はもっと多いので、
// タクトSW2個で「バンク」を前後に切り替えてエンコーダとタクトSWを使い回す。
// バンクはESP32内部で保持し、HIDへは「どのボタン番号を報告するか」で表現する。
// 検討と根拠は firmware_design_notes/encoder_bank.md、
// 実装の分割は同 encoder_bank_implementation.md を参照。
#define ENCODER_BANK_NUM 8// バンク数
#define ENCODER_BANK_BUTTONS_PER_BANK 12// タクトSW4個 + エンコーダ4個×2方向
#define ENCODER_BANK_BUTTON_NUM (ENCODER_BANK_NUM*ENCODER_BANK_BUTTONS_PER_BANK)// 96
#define ENCODER_BANK_BUTTON_BYTES (ENCODER_BANK_BUTTON_NUM/8)// 12

/** 状態を初期化する。バンクは常に0(表示上は1)から始まる */
esp_err_t encoder_bank_init(void);

/**
 * 蓄積した状態を捨てる。hid_taskの開始時(=PCがReportを購読するたび)に呼ぶ。
 * 切断中に押されていたSWや、溜まったエンコーダのカウントを持ち込まないようにする。
 */
void encoder_bank_reset(void);

/**
 * 20ms周期で呼び、HIDのボタンビット列を組み立てる。
 * @param raw_buttons read_buttons()の値。bit0がSW1、bit5がSW6
 * @param dial_diff read_dials_relative()の値。エンコーダ4個の今周期の差分
 * @param dst_buttons 出力先。ENCODER_BANK_BUTTON_BYTES バイト
 */
void encoder_bank_update(uint8_t raw_buttons, const int8_t dial_diff[4], uint8_t *dst_buttons);

/** 現在のバンク(0～ENCODER_BANK_NUM-1)。表示は1始まりにすること */
uint8_t encoder_bank_get(void);
