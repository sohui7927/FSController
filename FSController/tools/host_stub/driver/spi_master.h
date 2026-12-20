// ホストでファームウェアのロジックをテストするためのスタブ。SPIの代わりは tools/lcd_emu.h にある。
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <esp_err.h>

typedef struct spi_device_t *spi_device_handle_t;
