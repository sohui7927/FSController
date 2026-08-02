#include <esp_err.h>

esp_err_t inputs_init(void);
esp_err_t inputs_deinit(void);
esp_err_t read_slides(uint8_t *dst_slide1, uint8_t *dst_slide2);
/**
 * バッテリー電圧を読み取る
 * @param dst_percent 残量[%] (0-100) の格納先。不要ならNULL可。
 * @param dst_battery_mv 電池電圧[mV]の格納先。不要ならNULL可。1点校正の際に使う。
 */
esp_err_t read_battery(uint8_t *dst_percent, int *dst_battery_mv);
esp_err_t read_dials_relative(int8_t (*dst_dial)[4]);
void read_buttons(uint8_t *dst_buttons);
