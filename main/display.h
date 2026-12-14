/**
 * @file display.h
 * @brief ST7789 240x240 + 背光 PWM + 内置 5x7 字库
 */
#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t display_init(void);

/** 整屏填充（用 esp_lcd 的 color converter 意义不大，这里直接推一帧纯色块） */
esp_err_t display_fill(uint16_t color);

/** 在 (x,y) 处画一块 RGB565 位图 */
esp_err_t display_draw_bitmap(int x, int y, int w, int h, uint16_t *data);

/** 背光亮度 0..100 */
void display_set_backlight(uint8_t percent);

/** 把逻辑 RGB565 转成这块屏实际需要的字节值（实测通道错位+反相） */
uint16_t display_color_fix(uint16_t c);

/** 开机自检：红/绿/蓝全屏 + 背光开合，用来确认屏幕链路是否通 */
void display_selftest(void);
void display_test_pattern(void);

/** 接线探针：尝试多组引脚，每组显示一个纯色 */
void display_probe(void);

/* 内部接口（display_probe.c 用） */
bool display_flush_cb(esp_lcd_panel_io_handle_t io, esp_lcd_panel_io_event_data_t *edata, void *user_ctx);
void display_attach(esp_lcd_panel_handle_t panel, esp_lcd_panel_io_handle_t io);
void display_invalidate(void);
void display_release(void);

/** 用内置 5x7 点阵画 ASCII 文本（scale 为整数放大倍数） */
void display_draw_text(int x, int y, const char *text, uint16_t fg, uint16_t bg, uint8_t scale);

/** 文本居中显示 */
void display_draw_text_center(int y, const char *text, uint16_t fg, uint16_t bg, uint8_t scale);

/** 文本宽度（像素），用于居中 */
int display_text_width(const char *text, uint8_t scale);

#ifdef __cplusplus
}
#endif
