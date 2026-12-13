/**
 * @file usb_mode.c
 * @brief USB 模式：SD 卡通过 TinyUSB MSC 暴露成 U 盘
 *
 * 关键点：
 *  - 不做 FAT 挂载，MSC 回调直接用 sdmmc_read/write_sectors，所以即使卡是 exFAT
 *    也能被主机正常读写（FATFS 本身不认 exFAT）。
 *  - 进这个模式后不再碰屏幕和文件系统，避免和主机抢卡。
 *
 * 兼容两代 esp_tinyusb：
 *  - IDF 5.x -> esp_tinyusb 1.x：头文件 tusb_msc_storage.h，API tinyusb_msc_storage_init_sdmmc()
 *  - IDF 6.x -> esp_tinyusb 3.x：头文件 tinyusb_msc.h，API tinyusb_msc_new_storage_sdmmc()
 * 用 __has_include 判断，两份代码都能编。
 */
#include "usb_mode.h"
#include "board_config.h"
#include "sd_card.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_log.h"

#include "tinyusb.h"

#if __has_include("tinyusb_msc.h")
  #define MSC_API_V3 1
  #include "tinyusb_msc.h"
  #include "tinyusb_default_config.h"
#else
  #define MSC_API_V3 0
  #include "tusb_msc_storage.h"
#endif

static const char *TAG = "usb";

void usb_msc_run(void)
{
    /* 背光关掉：USB 模式下屏幕没意义，顺便省电 */
    gpio_set_direction(LCD_PIN_BL, GPIO_MODE_OUTPUT);
    gpio_set_level(LCD_PIN_BL, 0);

    sdmmc_card_t *card = NULL;
    esp_err_t err = sd_card_init_only(&card);
    if (err != ESP_OK || card == NULL) {
        ESP_LOGE(TAG, "SD init failed (%s), USB MSC will report no media", esp_err_to_name(err));
    } else {
        ESP_LOGI(TAG, "SD ready: %llu MB",
                 ((uint64_t)card->csd.capacity * card->csd.sector_size) / (1024 * 1024));

#if MSC_API_V3
        /* 3.x：先装 MSC 驱动，再建 SD 存储 */
        tinyusb_msc_driver_config_t drv_cfg = { 0 };
        err = tinyusb_msc_install_driver(&drv_cfg);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "tinyusb_msc_install_driver failed: %s", esp_err_to_name(err));
        }

        tinyusb_msc_storage_config_t st_cfg = { .medium.card = card };
        tinyusb_msc_storage_handle_t storage_hdl = NULL;
        err = tinyusb_msc_new_storage_sdmmc(&st_cfg, &storage_hdl);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "new_storage_sdmmc failed: %s", esp_err_to_name(err));
        }
#else
        tinyusb_msc_sdmmc_config_t msc_cfg = { .card = card };
        err = tinyusb_msc_storage_init_sdmmc(&msc_cfg);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "MSC storage init failed: %s", esp_err_to_name(err));
        }
#endif
    }

#if MSC_API_V3
    tinyusb_config_t tusb_cfg = TINYUSB_DEFAULT_CONFIG();
    err = tinyusb_driver_install(&tusb_cfg);
    /* MSC 驱动有可能已经装过 USB 栈，重复安装会返回 INVALID_STATE，不算错误 */
    if (err == ESP_ERR_INVALID_STATE) {
        ESP_LOGI(TAG, "USB stack already installed by MSC driver");
        err = ESP_OK;
    }
#else
    tinyusb_config_t tusb_cfg = { 0 };   /* 描述符全部来自 Kconfig */
    err = tinyusb_driver_install(&tusb_cfg);
#endif

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "tinyusb install failed: %s", esp_err_to_name(err));
    } else {
        ESP_LOGI(TAG, "USB MSC up, plug into PC");
    }

    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(2000));
        ESP_LOGI(TAG, "usb mode alive, free heap=%u", (unsigned)esp_get_free_heap_size());
    }
}
