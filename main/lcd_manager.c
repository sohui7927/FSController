#include "lcd_manager.h"

#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include "esp_system.h"
#include "driver/spi_master.h"
#include "driver/gpio.h"

#define TAG "LcdManager"
#define LCD_HOST SPI2_HOST

#define PIN_NUM_SDI 23
#define PIN_NUM_CLK 22
#define PIN_NUM_CS 21 //使わない場合は-1
#define PIN_NUM_RS 2 // PIN24 IO2 Strapping Pin注意(pull-upすると書き込みに失敗する？)
//#define PIN_NUM_RST 18 //使わない場合はこの行をコメントアウト

#define TRANS_QUEUE_SIZE 12

spi_transaction_t trans_queue[TRANS_QUEUE_SIZE];
uint8_t queue_count=0;

//Place data into DRAM. Constant data gets placed into DROM by default, which is not accessible by DMA.
DRAM_ATTR static const uint8_t lcd_init_cmds1[] = {
    0xAE, //Display = OFF
    0xA0, //ADC = normal
    0xC8, //Common output = revers
    0xA3, //bias = 1/7
    //--内部レギュレータを順番にＯＮする--//
    0x2C //power control 1
};
DRAM_ATTR static const uint8_t lcd_init_cmds2[] = {
    0x2E //power control 2
};
DRAM_ATTR static const uint8_t lcd_init_cmds3[] = {
    0x2F, //power control 3
    //--コントラスト設定--//
    0x23, //Vo voltage resistor ratio set
    0x81, //Electronic volume mode set
    0x1C, //Electronic volume value set
    //--表示設定--//
    0xA4, //display all point = normal（全点灯しない）
    0x40, //display start line = 0
    0xA6, //Display normal/revers = normal(白黒反転しない）
    0xAF //Display = ON
};

esp_err_t wait_trans_complete(spi_device_handle_t spi){
    esp_err_t ret;
    esp_err_t this_ret=ESP_OK;
    spi_transaction_t *rtrans;
    for(int i=0;i<queue_count;++i){
        ret = spi_device_get_trans_result(spi, &rtrans, portMAX_DELAY);
        if(ret!=ESP_OK){
            if(ret==ESP_ERR_NOT_SUPPORTED)//No result because SPI_DEVICE_NO_RETURN_RESULT is set
                continue;
            ESP_LOGE(TAG, "spi_device_get_trans_result failed: %d", ret);
            this_ret = ESP_FAIL;
        }
    }
    queue_count = 0;
    return this_ret;
}

// 指定ページの指定列xから描画する
esp_err_t draw_trans_enque(spi_device_handle_t spi, uint8_t page, uint8_t x, uint8_t *buf, size_t size){
    esp_err_t ret;
    if(queue_count+2>TRANS_QUEUE_SIZE){
        ret = wait_trans_complete(spi);
        if(ret!=ESP_OK)
            return ret;
    }
    trans_queue[queue_count] = (spi_transaction_t){
            .tx_data = {
                0x10 | (x>>4),//Set upper 4 bit of colum address
                x & 0x0F,//Set lower 4 bit of colum address
                0xB0 | page,//Set page address (0 <= page <= 7)
                0x00},
            .length = 8*3,
            .user = (void*)0,//Command
            .flags = SPI_TRANS_USE_TXDATA
            };
    ret = spi_device_queue_trans(spi, &trans_queue[queue_count], portMAX_DELAY);
    if(ret!=ESP_OK){
        ESP_LOGE(TAG, "spi_device_queue_trans failed: %d", ret);
        return ret;
    }
    ++queue_count;

    trans_queue[queue_count] = (spi_transaction_t){
            .tx_buffer = buf,
            .length = 8*size,
            .user = (void*)1,//Data
            };
    ret = spi_device_queue_trans(spi, &trans_queue[queue_count], portMAX_DELAY);
    if(ret!=ESP_OK){
        ESP_LOGE(TAG, "spi_device_queue_trans failed: %d", ret);
        return ret;
    }
    ++queue_count;
    return ESP_OK;
}

/* Send a command to the LCD. Uses spi_device_polling_transmit, which waits
 * until the transfer is complete.
 *
 * Since command transactions are usually small, they are handled in polling
 * mode for higher speed. The overhead of interrupt transactions is more than
 * just waiting for the transaction to complete.
 */
esp_err_t lcd_cmd(spi_device_handle_t spi, const uint8_t cmd, bool keep_cs_active){
    spi_transaction_t t={0};
    t.length = 8;                   //Command is 8 bits
    // t.tx_buffer = &cmd;             //The data is the cmd itself
    t.tx_data[0] = cmd;
    t.flags = SPI_TRANS_USE_TXDATA;
    // t.user = (void*)0;              //D/C needs to be set to 0
    if (keep_cs_active) {
        t.flags |= SPI_TRANS_CS_KEEP_ACTIVE;   //Keep CS active after data transfer
    }
    return spi_device_polling_transmit(spi, &t); //Transmit!
}

//This function is called (in irq context!) just before a transmission starts. It will
//set the D/C line to the value indicated in the user field.
void lcd_spi_pre_transfer_callback(spi_transaction_t *t){
    int dc = (int)t->user;
    gpio_set_level(PIN_NUM_RS, dc);
}

//Initialize the display
spi_device_handle_t lcd_init(void){
    esp_err_t ret;
    spi_device_handle_t spi;
    spi_bus_config_t buscfg = {
        .miso_io_num = -1,
        .mosi_io_num = PIN_NUM_SDI,
        .sclk_io_num = PIN_NUM_CLK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = LCD_WIDTH
    };
    spi_device_interface_config_t devcfg = {
        .clock_speed_hz = 10 * 1000 * 1000,     //SPI clock 10 MHz  電源電圧が3.3Vより低い場合はクロック速度を下げること(st7565のデータシート参照)
        .mode = 3,                              //SPI mode: 0b11 = (Clock Polarity=1, Clock Phase=1) SCLKアイドル時H SCLK立ち上がりで読み込み
        .spics_io_num = PIN_NUM_CS,             //CS pin
        .queue_size = TRANS_QUEUE_SIZE,         //We want to be able to queue TRANS_QUEUE_SIZE transactions at a time
        .pre_cb = lcd_spi_pre_transfer_callback, //Specify pre-transfer callback to handle D/C line
    };
    //Initialize the SPI bus
    ret = spi_bus_initialize(LCD_HOST, &buscfg, SPI_DMA_CH_AUTO);
    if(ret!=ESP_OK){
        ESP_LOGE(TAG, "spi_bus_initialize failed: %d", ret);
        return NULL;
    }
    //Attach the LCD to the SPI bus
    ret = spi_bus_add_device(LCD_HOST, &devcfg, &spi);
    if(ret!=ESP_OK){
        ESP_LOGE(TAG, "spi_bus_add_device failed: %d", ret);
        return NULL;
    }

    //Initialize non-SPI GPIOs
    gpio_config_t io_conf = {};
#ifdef PIN_NUM_RST
    io_conf.pin_bit_mask = ((1ULL << PIN_NUM_RS) | (1ULL << PIN_NUM_RST));
#else
    io_conf.pin_bit_mask = (1ULL << PIN_NUM_RS);
#endif
    io_conf.mode = GPIO_MODE_OUTPUT;
    io_conf.pull_up_en = true;
    ret = gpio_config(&io_conf);
    if(ret!=ESP_OK){
        ESP_LOGE(TAG, "gpio_config failed: %d", ret);
        return NULL;
    }

#ifdef PIN_NUM_RST
    //Reset the display
    ret = gpio_set_level(PIN_NUM_RST, 0);
    if(ret!=ESP_OK){
        ESP_LOGE(TAG, "gpio_set_level failed: %d", ret);
        return NULL;
    }
    vTaskDelay(pdMS_TO_TICKS(100));
    ret = gpio_set_level(PIN_NUM_RST, 1);
    if(ret!=ESP_OK){
        ESP_LOGE(TAG, "gpio_set_level failed: %d", ret);
        return NULL;
    }
    vTaskDelay(pdMS_TO_TICKS(100));
#endif

    //Send all the init commands
    for(int i=0;i<sizeof(lcd_init_cmds1)/sizeof(uint8_t);++i){
        ret = lcd_cmd(spi, lcd_init_cmds1[i], false);//TODO: keep_cs_activeをtrueにしても問題ないか確認
        if(ret!=ESP_OK){
            ESP_LOGE(TAG, "lcd_cmd failed: %d", ret);
            return NULL;
        }
    }
    vTaskDelay(pdMS_TO_TICKS(2) > 0 ? pdMS_TO_TICKS(2) : 1);
    for(int i=0;i<sizeof(lcd_init_cmds2)/sizeof(uint8_t);++i){
        ret = lcd_cmd(spi, lcd_init_cmds2[i], false);
        if(ret!=ESP_OK){
            ESP_LOGE(TAG, "lcd_cmd failed: %d", ret);
            return NULL;
        }
    }
    vTaskDelay(pdMS_TO_TICKS(2) > 0 ? pdMS_TO_TICKS(2) : 1);
    for(int i=0;i<sizeof(lcd_init_cmds3)/sizeof(uint8_t);i++){
        ret = lcd_cmd(spi, lcd_init_cmds3[i], false);
        if(ret!=ESP_OK){
            ESP_LOGE(TAG, "lcd_cmd failed: %d", ret);
            return NULL;
        }
    }
    return spi;
}
