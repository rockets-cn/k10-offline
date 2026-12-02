/* K10 板载 ILI9341 240x320 TFT（SPI2，SCLK12/MOSI21/CS14/DC13，无复位脚）
 * 只负责面板初始化、背光位和"把像素块推上去"；排版与文字渲染交给 LVGL（k10_ui.c）。
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#define K10_LCD_W 240
#define K10_LCD_H 320

/* RGB565 */
#define K10_RGB(r, g, b) ((uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)))

#define K10_COLOR_BG      0x10A2  /* 深灰蓝底 */
#define K10_COLOR_PANEL   0x1945
#define K10_COLOR_TEXT    0xE71C
#define K10_COLOR_DIM     0x8410
#define K10_COLOR_ACCENT  0x07FF
#define K10_COLOR_OK      0x07E0
#define K10_COLOR_WARN    0xFD20
#define K10_COLOR_ERR     0xF800

esp_err_t k10_lcd_init(void);
bool k10_lcd_ready(void);
/* 循环切换 MADCTL（屏幕装反时现场校正），返回当前值 */
void k10_lcd_flip(void);
int k10_lcd_madctl(void);

void k10_lcd_fill(int x, int y, int w, int h, uint16_t color);
void k10_lcd_clear(uint16_t color);

/* 直接把一块 RGB565 像素推到屏幕（给 LVGL flush 用）。
 * px 指向第一行首字节，像素按大端存放（高字节在前，与面板一致）；
 * stride_bytes 为相邻两行的字节间隔。区域必须完全在屏内。 */
void k10_lcd_blit(int x, int y, int w, int h, const uint8_t *px, int stride_bytes);
