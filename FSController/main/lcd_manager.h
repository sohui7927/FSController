#include "driver/spi_master.h"

#define LCD_WIDTH 128
#define LCD_HEIGHT 48
#define PAGE_NUM LCD_HEIGHT/8

spi_device_handle_t lcd_init(void);
esp_err_t draw_trans_enque(spi_device_handle_t spi, uint8_t page, uint8_t x, uint8_t *buf, size_t size);
esp_err_t wait_trans_complete(spi_device_handle_t spi);
