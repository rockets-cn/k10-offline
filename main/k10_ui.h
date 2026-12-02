/* K10 屏幕 UI：LVGL 8 版本。
 * 显示层仍是 k10_lcd 的 SPI2/ILI9341，LVGL 只负责排版与文字渲染，
 * flush 通过 k10_lcd_blit 把脏区域推到面板。
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

/* 初始化 LVGL、建好控件、启动刷新任务。必须在 k10_lcd_init 之后调用。 */
esp_err_t k10_ui_init(void);
bool k10_ui_ready(void);

/* 顶栏标题（开机时设一次即可） */
void k10_ui_title(const char *text);
/* 状态行：圆点 + 居中文字，颜色用 RGB565（K10_COLOR_*） */
void k10_ui_status(const char *text, uint16_t color565);
/* 问句区：最多两行；空串显示占位横线 */
void k10_ui_question(const char *text);
/* 回答区：最多五行；空串清空 */
void k10_ui_answer(const char *text);
/* 底部信息行：距离、耗时等 */
void k10_ui_footer(const char *text);
/* 空闲引导文案 */
void k10_ui_hint(void);

/* MADCTL 切换后重绘整屏 */
void k10_ui_redraw(void);
