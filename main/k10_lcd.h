/* K10 板载 ILI9341 240x320 TFT（SPI2，SCLK12/MOSI21/CS14/DC13，无复位脚）
 * 只用硬件 SPI 发像素，DC 用普通 GPIO 翻转；字体为 tools/gen_font.py 生成的点阵。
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
/* 单行文本，不做换行；返回实际宽度（像素）。y 为字形顶部。 */
int k10_lcd_text(int x, int y, const char *utf8, uint16_t fg, uint16_t bg);
/* 按像素宽度自动折行，最多 max_lines 行；返回实际行数。 */
int k10_lcd_text_wrap(int x, int y, int w, int line_h, const char *utf8,
                      uint16_t fg, uint16_t bg, int max_lines);
/* 文本宽度（像素），用于居中。 */
int k10_lcd_measure(const char *utf8);
