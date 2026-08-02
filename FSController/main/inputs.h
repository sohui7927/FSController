#include <esp_err.h>

esp_err_t inputs_init(void);
esp_err_t inputs_deinit(void);
esp_err_t read_slides(uint8_t *dst_slide1, uint8_t *dst_slide2);
esp_err_t read_dials_relative(int8_t (*dst_dial)[4]);
void read_buttons(uint8_t *dst_buttons);
