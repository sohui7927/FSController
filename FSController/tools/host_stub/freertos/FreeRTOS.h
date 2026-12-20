// ホストでファームウェアのロジックをテストするためのスタブ。中身は tools/lcd_emu.h にある。
// ESP-IDFのビルドでは使われない(tools/run_host_tests.py だけが -I でこれを見る)。
#pragma once
#include <stdint.h>

typedef uint32_t TickType_t;// 1tick = 1msとして扱う
typedef int BaseType_t;
typedef uint8_t StackType_t;
typedef struct { int dummy; } StaticTask_t;
typedef void *TaskHandle_t;
typedef enum { eNoAction, eSetValueWithOverwrite } eNotifyAction;

#define pdFALSE 0
#define pdTRUE 1
#define pdFAIL pdFALSE
#define pdPASS pdTRUE
#define portMAX_DELAY UINT32_MAX
#define pdMS_TO_TICKS(ms) (ms)

TickType_t xTaskGetTickCount(void);
BaseType_t xTaskDelayUntil(TickType_t *last_wake, TickType_t increment);
TaskHandle_t xTaskCreateStatic(void (*func)(void*), const char *name, uint32_t stack_size, void *param,
                               int priority, StackType_t *stack, StaticTask_t *task);
BaseType_t xTaskGenericNotify(TaskHandle_t task, int index, uint32_t value, eNotifyAction action, uint32_t *prev);
BaseType_t xTaskGenericNotifyWait(int index, uint32_t clear_entry, uint32_t clear_exit, uint32_t *value, TickType_t timeout);
