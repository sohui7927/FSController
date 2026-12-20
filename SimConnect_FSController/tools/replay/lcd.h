// ファームウェアの表示(lcd_emu.h)をC++側から使うための窓口。
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void lcd_start(const char *out_dir);
void lcd_write(uint8_t *buf, uint16_t length);// PCからの書き込み
void lcd_run(uint32_t ms);// 時間を進め、画面の変化を数える
void lcd_phase(const char *name);// 次の場面へ。前の場面の集計を出力する
int lcd_errors(void);// ファームウェアが出したESP_LOGEの数

#ifdef __cplusplus
}
#endif
