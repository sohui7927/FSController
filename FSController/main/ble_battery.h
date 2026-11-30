
#include "host/ble_hs.h"

extern const struct ble_gatt_svc_def battery_svc_def;

/**
 * バッテリー残量を更新し、購読中のクライアントへNotifyする
 * @param level 残量[%] (0-100)
 */
void set_battery_level(uint8_t level);

/**
 * 電池電圧を更新し、購読中のクライアントへNotifyする
 * @param mv 電池電圧[mV]。0〜65535に丸める(USB接続中は SYS_SW の約4.7Vになる)
 */
void set_battery_voltage(int mv);
