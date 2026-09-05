#include <stdint.h>
#include <stdbool.h>
#include <esp_err.h>

void interprete_rev_sim_data(uint8_t *buf, uint16_t length);
esp_err_t display_init(void);

/**
 * 全画面にメッセージを表示する。描画はdraw_taskが行い、SPI転送の完了まで呼び出し元をブロックする。
 * 現在のシムデータ画面は破棄されないので、sticky=falseならdisplay_restore()で完全に復帰できる。
 * @param line1,line2,line3 ASCII(0x20-0x7E)のみ。各16文字まで。NULL可(空行)。
 * @param sticky trueなら以後シムデータによる再描画を無視して表示を保持する(復帰しない)
 * @param timeout_ms 転送完了を待つ最大時間
 * @return ESP_OK / ESP_ERR_TIMEOUT / ESP_ERR_INVALID_STATE(display_init前)
 * @note 呼び出し元は1タスクのみを想定(再入不可)
 */
esp_err_t display_show_message(const char *line1, const char *line2, const char *line3,
                               bool sticky, uint32_t timeout_ms);

/** display_show_message(sticky=false)の表示を消し、直前のシムデータ画面を再転送する */
esp_err_t display_restore(uint32_t timeout_ms);

/**
 * AP表示領域の3行目の左3文字(本来はSPD/RPM)に常時表示する警告文字列を設定する。
 * 電池残量の警告のように、シムデータ画面を見ているあいだ出し続けたい情報に使う。
 * 同じ行の5文字目のバンク番号とは競合しない。奪うのはAPモードの表示のほう。
 * @param text 3文字まで。NULLまたは空文字で解除し、本来のSPD/RPM表示に戻る。
 * @note ブロックしない(描画はdraw_taskが非同期に行う)
 */
esp_err_t display_set_battery_alert(const char *text);

/**
 * AP表示領域の3行目の5文字目に常時表示するバンク番号を設定する。
 * @param bank 0始まり。表示は1始まりで、1桁に収まらなければ'?'を出す。
 * @note ブロックしない(描画はdraw_taskが非同期に行う)。変化した時だけ呼ぶこと
 */
esp_err_t display_set_bank(uint8_t bank);
