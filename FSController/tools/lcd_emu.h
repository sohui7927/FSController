/*
 * LCDエミュレータ。display_sim_data.c と font.c を実物のままホストで動かす(Windows専用)。
 *
 * 差し替えるのはFreeRTOSと lcd_manager.c(SPI転送)だけ。emu_lcd には frame_buf ではなく
 * 「LCDへ転送された内容」が入るので、描いたのに転送し忘れた場合も分かる。
 *
 * 時間は emu_advance() で進めた分だけ進む。draw_task は実物と同じく30ms周期で、
 * その間に来た通知は1回の描画にまとめられる。
 *
 * ★ .c を直接includeするので、1つのテストからだけincludeすること。
 */
#pragma once
#define __USE_MINGW_ANSI_STDIO 1// printfの書式をmsvcrtではなくC99(ESP32側)に合わせる
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#ifndef _WIN32
#error "lcd_emu.h uses Windows fibers, and relies on long being 32 bits as on the ESP32"
#endif

// ---- ログ ---------------------------------------------------------------
static int emu_errors;// ファームウェアが出したESP_LOGEの数
static void emu_log_error(const char *tag, const char *fmt, ...){
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "E %s: ", tag);
    vfprintf(stderr, fmt, ap);
    fprintf(stderr, "\n");
    va_end(ap);
    ++emu_errors;
}
#undef ESP_LOGE
#define ESP_LOGE(tag, ...) emu_log_error(tag, __VA_ARGS__)

// ---- 実物 ---------------------------------------------------------------
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wformat"// int32_tがESP32ではlong、ホストではint(どちらも32bit)
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"
#define printf(...) ((void)0)// デバッグ出力はテスト結果に混ぜない
#include "../main/font.c"
#undef TAG
#include "../main/display_sim_data.c"
#undef printf
#pragma pack()// display_sim_data.c の pack(1) を戻す
#pragma GCC diagnostic pop

// ---- タスクと時間 -------------------------------------------------------
// windows.h は名前がぶつかるのでincludeせず、使うものだけ宣言する
__declspec(dllimport) void *__stdcall ConvertThreadToFiber(void *param);
__declspec(dllimport) void *__stdcall CreateFiber(size_t stack_size, void (__stdcall *func)(void*), void *param);
__declspec(dllimport) void __stdcall SwitchToFiber(void *fiber);

static TickType_t emu_now;
static void *emu_main_fiber, *emu_task_fiber;
static void (*emu_task_func)(void*);
static bool emu_task_waiting;// 通知待ちか(falseなら時間待ち)
static bool emu_in_task;// draw_taskを実行中か
static TickType_t emu_task_wake;// 時間待ちが終わる時刻
static bool emu_notified;
static uint32_t emu_notify_value;

static void __stdcall emu_fiber_entry(void *param){
    emu_task_func(param);
}

// ms だけ時間を進め、その間に動けるタスクを動かす
static void emu_advance(uint32_t ms){
    const TickType_t end = emu_now + ms;
    while(true){
        while(emu_task_waiting ? emu_notified : emu_now>=emu_task_wake){
            emu_in_task = true;
            SwitchToFiber(emu_task_fiber);
            emu_in_task = false;
        }
        if(emu_now==end)
            return;
        ++emu_now;
    }
}

TickType_t xTaskGetTickCount(void){
    return emu_now;
}

BaseType_t xTaskDelayUntil(TickType_t *last_wake, TickType_t increment){
    *last_wake += increment;
    if(*last_wake<=emu_now)// 既に過ぎていれば待たない
        return pdFALSE;
    emu_task_waiting = false;
    emu_task_wake = *last_wake;
    SwitchToFiber(emu_main_fiber);
    return pdTRUE;
}

TaskHandle_t xTaskCreateStatic(void (*func)(void*), const char *name, uint32_t stack_size, void *param,
                               int priority, StackType_t *stack, StaticTask_t *task){
    emu_task_func = func;
    emu_task_wake = emu_now;
    emu_main_fiber = ConvertThreadToFiber(NULL);
    emu_task_fiber = CreateFiber(0, emu_fiber_entry, param);
    return emu_task_fiber;
}

BaseType_t xTaskGenericNotify(TaskHandle_t task, int index, uint32_t value, eNotifyAction action, uint32_t *prev){
    if(action==eSetBits)
        emu_notify_value |= value;
    emu_notified = true;
    return pdPASS;
}

BaseType_t xTaskGenericNotifyWait(int index, uint32_t clear_entry, uint32_t clear_exit, uint32_t *value, TickType_t timeout){
    while(!emu_notified){
        emu_task_waiting = true;
        SwitchToFiber(emu_main_fiber);
    }
    emu_notified = false;
    *value = emu_notify_value;
    emu_notify_value &= ~clear_exit;
    return pdTRUE;
}

SemaphoreHandle_t xSemaphoreCreateBinaryStatic(StaticSemaphore_t *buf){
    buf->count = 0;
    return buf;
}

BaseType_t xSemaphoreTake(SemaphoreHandle_t sem, TickType_t timeout){
    for(TickType_t t=0;sem->count==0 && t<timeout;++t)
        emu_advance(1);
    if(sem->count==0)
        return pdFALSE;
    sem->count = 0;
    return pdTRUE;
}

BaseType_t xSemaphoreGive(SemaphoreHandle_t sem){
    sem->count = 1;
    return pdTRUE;
}

// ---- LCD(lcd_manager.c の代わり) ---------------------------------------
#define EMU_QUEUE_SIZE 6// 実物のキューは12で、1回の転送がコマンドとデータの2つを使う
static uint8_t emu_lcd[PAGE_NUM][LCD_WIDTH];// LCDの表示RAM
static struct { uint8_t page, x; const uint8_t *buf; size_t size; } emu_queue[EMU_QUEUE_SIZE];
static int emu_queue_count;

spi_device_handle_t lcd_init(void){
    memset(emu_lcd, 0xAA, sizeof(emu_lcd));// 電源投入直後の表示RAMは不定
    return (spi_device_handle_t)emu_lcd;
}

esp_err_t wait_trans_complete(spi_device_handle_t spi){
    if(emu_in_task && emu_queue_count>0){// 転送に1msかかるとし、その間に他のタスクが動けるようにする
        emu_task_waiting = false;
        emu_task_wake = emu_now + 1;
        SwitchToFiber(emu_main_fiber);
    }
    for(int i=0;i<emu_queue_count;++i)
        memcpy(&emu_lcd[emu_queue[i].page][emu_queue[i].x], emu_queue[i].buf, emu_queue[i].size);
    emu_queue_count = 0;
    return ESP_OK;
}

esp_err_t draw_trans_enque(spi_device_handle_t spi, uint8_t page, uint8_t x, uint8_t *buf, size_t size){
    if(page>=PAGE_NUM || x+size>LCD_WIDTH){
        ESP_LOGE("LcdEmu", "transfer outside the LCD: page=%d x=%d size=%d", page, x, (int)size);
        return ESP_ERR_INVALID_ARG;
    }
    if(emu_queue_count==EMU_QUEUE_SIZE)
        wait_trans_complete(spi);
    emu_queue[emu_queue_count].page = page;
    emu_queue[emu_queue_count].x = x;
    emu_queue[emu_queue_count].buf = buf;
    emu_queue[emu_queue_count].size = size;
    ++emu_queue_count;
    return ESP_OK;
}

static bool emu_pixel(int x, int y){
    return emu_lcd[y/8][x]>>(y%8) & 1;
}

// LCDの中身をPBM(P1)で書き出す。PNGへの変換は lcd_png.py が行う
static void emu_write_pbm(const char *path){
    FILE *f = fopen(path, "w");
    if(f==NULL){
        fprintf(stderr, "cannot open %s\n", path);
        exit(1);
    }
    fprintf(f, "P1\n%d %d\n", LCD_WIDTH, LCD_HEIGHT);
    for(int y=0;y<LCD_HEIGHT;++y){
        for(int x=0;x<LCD_WIDTH;++x)
            fputc(emu_pixel(x, y) ? '1' : '0', f);
        fputc('\n', f);
    }
    fclose(f);
}
