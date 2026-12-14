/**
 * @file app_main.c
 * @brief 入口：上电选模式（USB / 显示）后进入对应流程
 *
 * 模式选择：上电后 BOOT_MODE_WINDOW_MS 内持续按住 GPIO1（对 GND）→ USB 模式。
 *
 * 按键放在 GPIO1 而不是 GPIO0：GPIO0 是 strapping 脚，上电瞬间按住会让芯片进入
 * UART 下载模式（固件根本不跑）。GPIO1 没有这个限制，所以「按住再上电」也能
 * 可靠地进 USB 模式。
 */
#include <string.h>
#include <strings.h>
#include "board_config.h"
#include "display.h"
#include "library.h"
#include "player.h"
#include "sd_card.h"
#include "usb_mode.h"

#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "main";

#define BG_COLOR 0x0000

/* 跨总线检查：TFT / SD / 按键 用了同一组 GPIO 就是接线或配置写错了。
 * （同一总线内部的重复已经在 board_config.h 里编译期断言过了） */
static void pins_check(void)
{
    const struct {
        const char *name;
        int         pin;
    } used[] = {
        { "LCD.SCL", LCD_PIN_SCLK }, { "LCD.SDA", LCD_PIN_MOSI },
        { "LCD.RES", LCD_PIN_RST },  { "LCD.DC",  LCD_PIN_DC   },
        { "LCD.BLK", LCD_PIN_BL   },
        { "SD.SCK",  SD_PIN_SCLK  }, { "SD.MOSI", SD_PIN_MOSI  },
        { "SD.MISO", SD_PIN_MISO  }, { "SD.CS",   SD_PIN_CS    },
        { "BTN",     PIN_BUTTON   },
    };
    const int n = sizeof(used) / sizeof(used[0]);
    int bad = 0;
    for (int i = 0; i < n; i++) {
        if (used[i].pin < 0) {
            continue;   /* LCD CS = -1，属于正常 */
        }
        for (int j = i + 1; j < n; j++) {
            if (used[i].pin == used[j].pin) {
                ESP_LOGE(TAG, "PIN CONFLICT: %s 和 %s 都是 GPIO%d",
                         used[i].name, used[j].name, used[i].pin);
                bad++;
            }
        }
    }
    if (bad == 0) {
        ESP_LOGI(TAG, "pins: LCD=%d/%d/%d/%d/%d  SD=%d/%d/%d/%d  BTN=%d",
                 LCD_PIN_SCLK, LCD_PIN_MOSI, LCD_PIN_RST, LCD_PIN_DC, LCD_PIN_BL,
                 SD_PIN_SCLK, SD_PIN_MOSI, SD_PIN_MISO, SD_PIN_CS, PIN_BUTTON);
        ESP_LOGI(TAG, "display flip: X=%d Y=%d mirror(X=%d Y=%d) walk=%dpx",
                 LCD_FLIP_X, LCD_FLIP_Y, LCD_MIRROR_X, LCD_MIRROR_Y, WALK_SPEED_PX);
    }
}

static bool boot_button_held(void)
{
    gpio_config_t io = {
        .pin_bit_mask = 1ULL << PIN_BUTTON,
        .mode         = GPIO_MODE_INPUT,
        .pull_up_en   = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type    = GPIO_INTR_DISABLE,
    };
    gpio_config(&io);

    int low = 0;
    int total = 0;
    const int64_t end = esp_timer_get_time() + (int64_t)BOOT_MODE_WINDOW_MS * 1000;
    while (esp_timer_get_time() < end) {
        if (gpio_get_level(PIN_BUTTON) == 0) {
            low++;
        }
        total++;
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    const int pct = total ? (low * 100 / total) : 0;
    ESP_LOGI(TAG, "boot button: %d%% low in %d ms", pct, BOOT_MODE_WINDOW_MS);
    return pct >= 70;
}

static void show_text_and_idle(const char *text)
{
    display_fill(BG_COLOR);
    display_draw_text_center(LCD_V_RES / 2 - 32, text, 0xFFFF, BG_COLOR, 4);
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

void app_main(void)
{
    pins_check();
    ESP_LOGI(TAG, "=== ESP32 EFC player ===");
    ESP_LOGI(TAG, "free heap: %u, psram: %u",
             (unsigned)esp_get_free_heap_size(),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));

    if (boot_button_held()) {
        ESP_LOGW(TAG, "-> USB MSC mode");
        usb_msc_run();
    }

    ESP_LOGI(TAG, "-> display mode");
    esp_err_t err = display_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "display init failed: %s", esp_err_to_name(err));
        return;
    }
    display_fill(BG_COLOR);

#if DISPLAY_PROBE
    display_probe();
#elif DISPLAY_SELFTEST
    display_selftest();
#endif

#if DISPLAY_TEST_PATTERN
    ESP_LOGI(TAG, "test pattern: logical TL=RED TR=GREEN BL=BLUE BR=WHITE (4 s)");
    display_test_pattern();
    vTaskDelay(pdMS_TO_TICKS(4000));
#endif

    err = sd_card_mount();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "SD mount failed: %s", sd_card_last_error());
        show_text_and_idle("No SD");
    }

    library_t lib;
    err = library_scan(&lib);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "library scan failed: %s", esp_err_to_name(err));
        show_text_and_idle("No Data");
    }
    library_dump(&lib);

    /* 测试模式：只跑行走（<角色>/Move.efc），位移 2px/帧。
     * 从库索引里找第一个带 "Move" 动作的角色。 */
    const char *walk_path = NULL;
    for (int i = 0; i < lib.n_chars && !walk_path; i++) {
        for (int j = 0; j < lib.chars[i].n_actions; j++) {
            if (strcasecmp(lib.chars[i].actions[j].action, WALK_ACTION_NAME) == 0) {
                walk_path = lib.chars[i].actions[j].path;
                ESP_LOGI(TAG, "walk mode: char '%s' action %s -> %s",
                         lib.chars[i].name, lib.chars[i].actions[j].action, walk_path);
                break;
            }
        }
    }
    if (!walk_path) {
        ESP_LOGE(TAG, "no '%s' action found under any character", WALK_ACTION_NAME);
        show_text_and_idle("No Move");
    }

    for (;;) {
        if (player_run_walk(walk_path)) {
            ESP_LOGI(TAG, "walk exited by button -> re-enter walk mode");
            continue;
        }
        ESP_LOGE(TAG, "walk mode: cannot load %s", walk_path);
        show_text_and_idle("No Move");
    }

    while (1) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}
