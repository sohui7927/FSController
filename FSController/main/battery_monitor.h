#include <esp_err.h>

/**
 * バッテリー監視タスクを開始する。
 *
 * 電池電圧を定期的に読み、残量をBLEのBattery Serviceへ反映しつつ、
 * 過放電のしきい値を下回ったらLCDに警告を出し、最終的に安全に停止させる。
 *
 * 以前はhid_task内でバッテリーを読んでいたが、hid_taskはBLE購読中しか存在しないため、
 * 「電源を入れたまま放置」という過放電が最も起きやすい状況で監視が働かなかった。
 * そのため常時動く独立したタスクに分離している。
 *
 * @note inputs_init() と start_ble_hid() の後に呼ぶこと
 *       (ADCハンドルとBattery Serviceのハンドルが必要なため)
 */
esp_err_t battery_monitor_start(void);
