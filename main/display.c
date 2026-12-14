/**
 * @file display.c
 * @brief ST7789 240x240 驱动（esp_lcd）+ LEDC 背光 + 内置 5x8 点阵字库
 */
#include "display.h"
#include "board_config.h"

#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "driver/spi_master.h"
#include "driver/ledc.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_lcd_io_spi.h"
#include "esp_lcd_panel_st7789.h"
#include "esp_check.h"
#include "esp_heap_caps.h"

static const char *TAG = "display";

/* 自检开关在 board_config.h 的 DISPLAY_SELFTEST */

static esp_lcd_panel_io_handle_t s_io;
static esp_lcd_panel_handle_t    s_panel;
static SemaphoreHandle_t         s_flush_sem;
static bool                      s_inited;
static bool                      s_bus_up;

/* 背光 */
#define BL_LEDC_MODE    LEDC_LOW_SPEED_MODE
#define BL_LEDC_TIMER   LEDC_TIMER_0
#define BL_LEDC_CH      LEDC_CHANNEL_0
#define BL_DUTY_BITS    LEDC_TIMER_10_BIT
#define BL_DUTY_MAX     ((1 << 10) - 1)

/* ============================ 5x8 字库 ============================ */
/* 每个字符 5 列，每列 8 位；bit0 = 最上面一行。*/
typedef struct {
    char ch;
    uint8_t col[5];
} glyph_t;

static const glyph_t s_font[] = {
    { ' ', { 0x00, 0x00, 0x00, 0x00, 0x00 } },
    { ':', { 0x00, 0x36, 0x36, 0x00, 0x00 } },
    { '0', { 0x3E, 0x51, 0x49, 0x45, 0x3E } },
    { '1', { 0x00, 0x42, 0x7F, 0x40, 0x00 } },
    { '2', { 0x42, 0x61, 0x51, 0x49, 0x46 } },
    { '3', { 0x21, 0x41, 0x45, 0x4B, 0x31 } },
    { '4', { 0x18, 0x14, 0x12, 0x7F, 0x10 } },
    { '5', { 0x27, 0x45, 0x45, 0x45, 0x39 } },
    { '6', { 0x3C, 0x4A, 0x49, 0x49, 0x30 } },
    { '7', { 0x01, 0x71, 0x09, 0x05, 0x03 } },
    { '8', { 0x36, 0x49, 0x49, 0x49, 0x36 } },
    { '9', { 0x06, 0x49, 0x49, 0x29, 0x1E } },
    { 'S', { 0x46, 0x49, 0x49, 0x49, 0x31 } },
    { 'N', { 0x7F, 0x02, 0x0C, 0x02, 0x7F } },
    { 'D', { 0x7F, 0x41, 0x41, 0x22, 0x1C } },
    { 'o', { 0x1C, 0x22, 0x22, 0x22, 0x1C } },
    { 'a', { 0x20, 0x54, 0x54, 0x54, 0x78 } },
    { 't', { 0x08, 0x3E, 0x48, 0x40, 0x20 } },
    { '?', { 0x02, 0x01, 0x51, 0x09, 0x06 } },
};

static const uint8_t *font_lookup(char c)
{
    const size_t n = sizeof(s_font) / sizeof(s_font[0]);
    for (size_t i = 0; i < n; i++) {
        if (s_font[i].ch == c) {
            return s_font[i].col;
        }
    }
    return s_font[n - 1].col;   /* 最后一项是 '?' */
}

#define GLYPH_W   5
#define GLYPH_H   8
#define GLYPH_SP  1   /* 字符间距（像素，未缩放） */
#define MAX_SCALE 4

static uint16_t s_glyph_buf[GLYPH_W * MAX_SCALE * GLYPH_H * MAX_SCALE];

/* ST7789 要求每个像素「高字节先发」，而 ESP32 是小端：uint16_t 在内存里是
 * [低字节, 高字节]，直接丢给 SPI 就变成低字节先发 → 每个像素高低字节反了，
 * 表现为颜色错乱（红变蓝、绿变品红、蓝变绿）。
 * 送屏前把字节交换一次即可。用卖家 Arduino 库在同一接线下验证过：颜色正常。 */
#define LCD_COLOR_FIX 1

uint16_t display_color_fix(uint16_t c)
{
#if LCD_COLOR_FIX
    return (uint16_t)((c >> 8) | (c << 8));   /* 字节交换 */
#else
    return c;
#endif
}

/* ============================ 内部回调 ============================ */
static bool on_color_trans_done(esp_lcd_panel_io_handle_t io, esp_lcd_panel_io_event_data_t *edata, void *user_ctx)
{
    BaseType_t hp = pdFALSE;
    if (s_flush_sem) {
        xSemaphoreGiveFromISR(s_flush_sem, &hp);
    }
    return hp == pdTRUE;
}

/* ---- 给 display_probe.c 用的内部接口 ---- */
bool display_flush_cb(esp_lcd_panel_io_handle_t io, esp_lcd_panel_io_event_data_t *edata, void *user_ctx)
{
    return on_color_trans_done(io, edata, user_ctx);
}

void display_attach(esp_lcd_panel_handle_t panel, esp_lcd_panel_io_handle_t io)
{
    s_panel = panel;
    s_io = io;
    s_inited = true;
}

/* 完整释放：panel -> io -> SPI 总线（探针需要反复建/拆） */
void display_release(void)
{
    if (s_panel) {
        esp_lcd_panel_del(s_panel);
        s_panel = NULL;
    }
    if (s_io) {
        esp_lcd_panel_io_del(s_io);
        s_io = NULL;
    }
    /* 无条件释放：探针自己建总线时 s_bus_up 并不知道，未初始化时这里返回错误，忽略即可 */
    spi_bus_free(LCD_SPI_HOST);
    s_bus_up = false;
    s_inited = false;
}

void display_invalidate(void)
{
    s_panel = NULL;
    s_io = NULL;
    s_inited = false;
}

/* ============================ 初始化 ============================ */
esp_err_t display_init(void)
{
    if (s_inited) {
        return ESP_OK;
    }

    /* 背光先关 */
    ledc_timer_config_t tcfg = {
        .speed_mode      = BL_LEDC_MODE,
        .duty_resolution = BL_DUTY_BITS,
        .timer_num       = BL_LEDC_TIMER,
        .freq_hz         = 5000,
        .clk_cfg         = LEDC_AUTO_CLK,
    };
    ESP_RETURN_ON_ERROR(ledc_timer_config(&tcfg), TAG, "ledc timer");
    ledc_channel_config_t ccfg = {
        .gpio_num   = LCD_PIN_BL,
        .speed_mode = BL_LEDC_MODE,
        .channel    = BL_LEDC_CH,
        .timer_sel  = BL_LEDC_TIMER,
        .duty       = 0,
        .hpoint     = 0,
    };
    ESP_RETURN_ON_ERROR(ledc_channel_config(&ccfg), TAG, "ledc ch");

    /* SPI 总线 */
    spi_bus_config_t bus_cfg = {
        .mosi_io_num     = LCD_PIN_MOSI,
        .miso_io_num     = -1,
        .sclk_io_num     = LCD_PIN_SCLK,
        .quadwp_io_num   = -1,
        .quadhd_io_num   = -1,
        .max_transfer_sz = LCD_H_RES * LCD_V_RES * sizeof(uint16_t),
    };
    ESP_RETURN_ON_ERROR(spi_bus_initialize(LCD_SPI_HOST, &bus_cfg, SPI_DMA_CH_AUTO), TAG, "spi bus");
    s_bus_up = true;

    s_flush_sem = xSemaphoreCreateBinary();
    ESP_RETURN_ON_FALSE(s_flush_sem, ESP_ERR_NO_MEM, TAG, "sem");

    esp_lcd_panel_io_spi_config_t io_cfg = {
        .dc_gpio_num           = LCD_PIN_DC,
        .cs_gpio_num           = LCD_PIN_CS,
        .pclk_hz               = LCD_PCLK_HZ,
        .lcd_cmd_bits          = 8,
        .lcd_param_bits        = 8,
        .spi_mode              = LCD_SPI_MODE,
        .trans_queue_depth     = 10,
        .on_color_trans_done   = on_color_trans_done,
        .user_ctx              = NULL,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)LCD_SPI_HOST, &io_cfg, &s_io),
                        TAG, "panel io");

    esp_lcd_panel_dev_config_t panel_cfg = {
        .reset_gpio_num = LCD_PIN_RST,
        .rgb_ele_order  = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = 16,
        .flags = { .reset_active_high = 0 },
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_st7789(s_io, &panel_cfg, &s_panel), TAG, "st7789");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_reset(s_panel), TAG, "reset");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_init(s_panel), TAG, "init");
#if LCD_USE_INVERT
    ESP_RETURN_ON_ERROR(esp_lcd_panel_invert_color(s_panel, true), TAG, "invert");
#endif
#if (LCD_MIRROR_X || LCD_MIRROR_Y)
    /* 分光棱镜会把画面镜像，这里预先翻转补偿 */
    ESP_RETURN_ON_ERROR(esp_lcd_panel_mirror(s_panel, LCD_MIRROR_X, LCD_MIRROR_Y), TAG, "mirror");
#endif
#if (LCD_Y_GAP)
    ESP_RETURN_ON_ERROR(esp_lcd_panel_set_gap(s_panel, 0, LCD_Y_GAP), TAG, "gap");
#endif
    ESP_RETURN_ON_ERROR(esp_lcd_panel_disp_on_off(s_panel, true), TAG, "disp on");

    s_inited = true;
    display_set_backlight(LCD_BACKLIGHT_PERCENT);
    return ESP_OK;
}

/* ============================ 基础绘制 ============================ */
/* 软件上下翻转：面板块状 MADCTL 镜像在部分模块上会绕 GRAM 边界折行，
 * 所以不用硬件镜像，改成送屏前把整幅画面按行倒序 + 换算目标 y。
 * 缓冲区归调用方所有且每帧重建，所以可以就地翻转。 */
#if LCD_FLIP_Y
static void flip_rows_inplace(uint16_t *buf, int w, int h)
{
    for (int r = 0; r < h / 2; r++) {
        uint16_t *a = buf + (size_t)r * w;
        uint16_t *b = buf + (size_t)(h - 1 - r) * w;
        for (int i = 0; i < w; i++) {
            uint16_t tmp = a[i];
            a[i] = b[i];
            b[i] = tmp;
        }
    }
}
#endif

#if LCD_FLIP_X
static void flip_cols_inplace(uint16_t *buf, int w, int h)
{
    for (int r = 0; r < h; r++) {
        uint16_t *row = buf + (size_t)r * w;
        for (int i = 0; i < w / 2; i++) {
            uint16_t tmp = row[i];
            row[i] = row[w - 1 - i];
            row[w - 1 - i] = tmp;
        }
    }
}
#endif

esp_err_t display_draw_bitmap(int x, int y, int w, int h, uint16_t *data)
{
    if (!s_inited || w <= 0 || h <= 0) {
        return ESP_ERR_INVALID_STATE;
    }
    if (x >= LCD_H_RES || y >= LCD_V_RES || x + w <= 0 || y + h <= 0) {
        return ESP_OK;   /* 完全在屏幕外 */
    }
#if LCD_FLIP_Y
    flip_rows_inplace(data, w, h);
    y = LCD_V_RES - (y + h);
#endif
#if LCD_FLIP_X
    flip_cols_inplace(data, w, h);
    x = LCD_H_RES - (x + w);
#endif
    /* 不做裁剪（调用方保证在屏内），直接推 */
    xSemaphoreTake(s_flush_sem, 0);   /* 清掉上一次可能残留的令牌 */
    esp_err_t err = esp_lcd_panel_draw_bitmap(s_panel, x, y, x + w, y + h, data);
    if (err != ESP_OK) {
        return err;
    }
    if (xSemaphoreTake(s_flush_sem, pdMS_TO_TICKS(1000)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    return ESP_OK;
}

esp_err_t display_fill(uint16_t color)
{
    if (!s_inited) {
        return ESP_ERR_INVALID_STATE;
    }
    const int strip_h = 16;
    const size_t n = (size_t)LCD_H_RES * strip_h;
    uint16_t *buf = heap_caps_malloc(n * sizeof(uint16_t), MALLOC_CAP_DMA | MALLOC_CAP_8BIT);
    if (!buf) {
        return ESP_ERR_NO_MEM;
    }
    const uint16_t fixed = display_color_fix(color);
    for (size_t i = 0; i < n; i++) {
        buf[i] = fixed;
    }
    esp_err_t err = ESP_OK;
    for (int y = 0; y < LCD_V_RES; y += strip_h) {
        err = display_draw_bitmap(0, y, LCD_H_RES, strip_h, buf);
        if (err != ESP_OK) {
            break;
        }
    }
    free(buf);
    return err;
}

void display_set_backlight(uint8_t percent)
{
    if (percent > 100) {
        percent = 100;
    }
    uint32_t duty = (uint32_t)percent * BL_DUTY_MAX / 100;
    ledc_set_duty(BL_LEDC_MODE, BL_LEDC_CH, duty);
    ledc_update_duty(BL_LEDC_MODE, BL_LEDC_CH);
}


void display_selftest(void)
{
    ESP_LOGI(TAG, "selftest: RED");
    display_fill(0xF800);
    vTaskDelay(pdMS_TO_TICKS(700));

    ESP_LOGI(TAG, "selftest: backlight off/on (看屏幕有没有闪)");
    display_set_backlight(0);
    vTaskDelay(pdMS_TO_TICKS(500));
    display_set_backlight(LCD_BACKLIGHT_PERCENT);
    vTaskDelay(pdMS_TO_TICKS(500));

    ESP_LOGI(TAG, "selftest: GREEN");
    display_fill(0x07E0);
    vTaskDelay(pdMS_TO_TICKS(700));

    ESP_LOGI(TAG, "selftest: BLUE");
    display_fill(0x001F);
    vTaskDelay(pdMS_TO_TICKS(700));

    ESP_LOGI(TAG, "selftest: TEXT");
    display_fill(0x0000);
    display_draw_text_center(LCD_V_RES / 2 - 16, "TEST", 0xFFFF, 0x0000, 4);
    vTaskDelay(pdMS_TO_TICKS(1200));

    ESP_LOGI(TAG, "selftest: done");
}
/* 四角色块测试图（逻辑坐标系）：左上红 / 右上绿 / 左下蓝 / 右下白。
 * 经过 display_draw_bitmap 的翻转后，物理看到的顺序会不同——用来确认旋转是否生效。 */
void display_test_pattern(void)
{
    static const struct { int x, y; uint16_t color; } q[4] = {
        {   0,   0, 0xF800 },   /* 左上 红 */
        { 120,   0, 0x07E0 },   /* 右上 绿 */
        {   0, 120, 0x001F },   /* 左下 蓝 */
        { 120, 120, 0xFFFF },   /* 右下 白 */
    };
    uint16_t *buf = heap_caps_malloc(120 * 16 * sizeof(uint16_t), MALLOC_CAP_DMA | MALLOC_CAP_8BIT);
    if (!buf) {
        return;
    }
    for (int k = 0; k < 4; k++) {
        const uint16_t c = display_color_fix(q[k].color);
        for (size_t i = 0; i < (size_t)120 * 16; i++) {
            buf[i] = c;
        }
        for (int yy = 0; yy < 120; yy += 16) {
            display_draw_bitmap(q[k].x, q[k].y + yy, 120, 16, buf);
        }
    }
    free(buf);
}

/* ============================ 文本 ============================ */
int display_text_width(const char *text, uint8_t scale)
{
    if (!text || scale == 0) {
        return 0;
    }
    int n = (int)strlen(text);
    if (n == 0) {
        return 0;
    }
    return (n * (GLYPH_W + GLYPH_SP) - GLYPH_SP) * scale;
}

void display_draw_text(int x, int y, const char *text, uint16_t fg, uint16_t bg, uint8_t scale)
{
    if (!s_inited || !text || scale == 0) {
        return;
    }
    if (scale > MAX_SCALE) {
        scale = MAX_SCALE;
    }
    int cx = x;
    for (const char *p = text; *p; p++) {
        const uint8_t *g = font_lookup(*p);
        int gw = GLYPH_W * scale;
        int gh = GLYPH_H * scale;
        /* 生成一个字符的位图 */
        for (int gy = 0; gy < gh; gy++) {
            int row = gy / scale;
            for (int gx = 0; gx < gw; gx++) {
                int col = gx / scale;
                uint8_t bits = g ? g[col] : 0;
                bool on = (bits >> row) & 0x01;
                s_glyph_buf[gy * gw + gx] = display_color_fix(on ? fg : bg);
            }
        }
        display_draw_bitmap(cx, y, gw, gh, s_glyph_buf);
        cx += (GLYPH_W + GLYPH_SP) * scale;
    }
}

void display_draw_text_center(int y, const char *text, uint16_t fg, uint16_t bg, uint8_t scale)
{
    int w = display_text_width(text, scale);
    int x = (LCD_H_RES - w) / 2;
    if (x < 0) {
        x = 0;
    }
    display_draw_text(x, y, text, fg, bg, scale);
}
