/**
 * @file display_probe.c
 * @brief 颜色校正确认：用正常绘制路径（display_fill，带 ror5 修正）刷 白/红/绿/蓝，
 *        每色 3 秒，然后返回，程序继续进入播放流程。
 *
 * 打开方式：board_config.h 里 DISPLAY_PROBE = 1。
 */
#include "display.h"
#include "board_config.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"

static const char *TAG = "probe";

void display_probe(void)
{
    ESP_LOGW(TAG, "===== color check via display_fill (ror5 applied) =====");

    const struct { uint16_t c; const char *n; } steps[] = {
        { 0xFFFF, "WHITE" },
        { 0xF800, "RED"   },
        { 0x07E0, "GREEN" },
        { 0x001F, "BLUE"  },
        { 0x0000, "BLACK" },
    };

    for (size_t i = 0; i < sizeof(steps) / sizeof(steps[0]); i++) {
        ESP_LOGW(TAG, "-> %s", steps[i].n);
        display_fill(steps[i].c);
        vTaskDelay(pdMS_TO_TICKS(3000));
    }

    ESP_LOGW(TAG, "===== color check done, entering player =====");
}
