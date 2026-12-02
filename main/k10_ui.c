/* K10 屏幕 UI（LVGL 8.3）。
 *
 * 分工：k10_lcd 只管 SPI2 + ILI9341 的初始化和"把一块像素推上去"，
 * 排版、折行、抗锯齿字形全部交给 LVGL。早先那张 1bpp 手写点阵只有 342 字，
 * 源码里 38 个字（依/赖/化/报/方/向/未/止/结/束/继/长 等）根本没有字形，
 * 上屏就是空洞——现在字库由 tools/gen_lvgl_fonts.py 扫源码生成，不会再缺。
 */
#include "k10_ui.h"

#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lvgl.h"

#include "k10_lcd.h"

LV_FONT_DECLARE(k10_font_24);
LV_FONT_DECLARE(k10_font_16);

static const char *TAG = "ui";

/* 每块缓冲 24 行：240*24*2 = 11.5KB，双缓冲共 23KB，放内部 RAM 给 SPI DMA 用。
 * 不用整屏缓冲：整屏 150KB 内部 RAM 拿不出来，PSRAM 又不能直接喂 DMA。 */
#define BUF_LINES 24
#define HDR_H 36
#define UI_TASK_STACK 6144
#define UI_TASK_PRIO 3

static lv_disp_draw_buf_t s_draw_buf;
static lv_color_t s_buf_a[K10_LCD_W * BUF_LINES];
static lv_color_t s_buf_b[K10_LCD_W * BUF_LINES];
static SemaphoreHandle_t s_lock;
static bool s_ready;

static lv_obj_t *s_title;
static lv_obj_t *s_dot;
static lv_obj_t *s_status;
static lv_obj_t *s_question;
static lv_obj_t *s_answer;
static lv_obj_t *s_footer;

static void ui_lock(void) {
    if (s_lock) xSemaphoreTake(s_lock, portMAX_DELAY);
}

static void ui_unlock(void) {
    if (s_lock) xSemaphoreGive(s_lock);
}

/* RGB565 -> LVGL 颜色：沿用 k10_lcd.h 里那套 565 常量，不另立一套色板 */
static lv_color_t c565(uint16_t c) {
    uint8_t r = (uint8_t)(((c >> 11) & 0x1F) * 255 / 31);
    uint8_t g = (uint8_t)(((c >> 5) & 0x3F) * 255 / 63);
    uint8_t b = (uint8_t)((c & 0x1F) * 255 / 31);
    return lv_color_make(r, g, b);
}

/* ---------------- 中文折行 ----------------
 * LVGL 8 只在空格/西文标点处断行，中文整段没有空格，标点会被甩到行首
 * （"…扩展内存 / ，运行时使用。"那样，读起来是断的）。这里自己按像素宽度
 * 折行，并把句读标点做"行首禁则"处理：标点宁可悬挂在上一行行尾。
 */
static int utf8_next(const char *s, uint32_t *cp) {
    const unsigned char *p = (const unsigned char *)s;
    if (p[0] < 0x80) { *cp = p[0]; return 1; }
    if ((p[0] & 0xE0) == 0xC0 && (p[1] & 0xC0) == 0x80) {
        *cp = ((uint32_t)(p[0] & 0x1F) << 6) | (p[1] & 0x3F);
        return 2;
    }
    if ((p[0] & 0xF0) == 0xE0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80) {
        *cp = ((uint32_t)(p[0] & 0x0F) << 12) | ((uint32_t)(p[1] & 0x3F) << 6) | (p[2] & 0x3F);
        return 3;
    }
    if ((p[0] & 0xF8) == 0xF0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80 &&
        (p[3] & 0xC0) == 0x80) {
        *cp = ((uint32_t)(p[0] & 0x07) << 18) | ((uint32_t)(p[1] & 0x3F) << 12) |
              ((uint32_t)(p[2] & 0x3F) << 6) | (p[3] & 0x3F);
        return 4;
    }
    *cp = '?';
    return 1;
}

/* 不该出现在行首的标点 */
static bool no_line_start(uint32_t cp) {
    switch (cp) {
        case 0x3002: case 0x3001: case 0xFF0C: case 0xFF01: case 0xFF1F:
        case 0xFF1A: case 0xFF1B: case 0xFF09: case 0x300D: case 0x300F:
        case 0x3009: case 0x300B: case 0x201D: case 0x2019: case 0x2026:
        case 0xFF05: case 0x00B7:
            return true;
        default:
            return false;
    }
}

static int char_w(const lv_font_t *font, uint32_t cp) {
    lv_font_glyph_dsc_t dsc;
    if (!lv_font_get_glyph_dsc(font, &dsc, cp, 0)) return 0;
    return (int)dsc.adv_w;
}

/* 返回写出的行数；超出 max_lines 时最后补省略号。
 * 逐行扫描：先取能放下的最长前缀，若断点在英文/数字中间且本行有空格，
 * 就退回到最后一个空格处断，别把 PSRAM 劈成 PS / RAM。 */
static int wrap_cjk(const lv_font_t *font, int max_w, int max_lines, const char *src,
                    char *out, size_t cap) {
    size_t o = 0;
    int lines = 0;
    const char *p = src;
    out[0] = 0;

    while (*p && lines < max_lines) {
        while (*p == ' ') p++;
        if (!*p) break;

        const char *q = p, *brk = p, *last_space = NULL, *prev_brk = p;
        int used = 0;
        while (*q) {
            uint32_t cp;
            int n = utf8_next(q, &cp);
            if (cp == '\n') { brk = q; last_space = NULL; break; }
            int w = char_w(font, cp);
            if (used + w > max_w && used > 0) {
                if (no_line_start(cp)) {
                    /* 行首禁则：标点挤不下就把上一个字一起挪到下一行，
                     * 绝不让标点自己开头，也不让行尾越界。 */
                    brk = (prev_brk > p) ? prev_brk : q;
                } else if (last_space && last_space > p &&
                           ((cp >= '0' && cp <= '9') || (cp >= 'A' && cp <= 'Z') ||
                            (cp >= 'a' && cp <= 'z'))) {
                    /* 正卡在英文单词/数字中间：退回空格处断，别把 PSRAM 劈开 */
                    brk = last_space;
                } else {
                    brk = q;
                }
                break;
            }
            if (cp == ' ') last_space = q; /* 断行点候选（本行内） */
            prev_brk = brk;
            used += w;
            q += n;
            brk = q;
        }

        size_t len = (size_t)(brk - p);
        while (len && p[len - 1] == ' ') len--;
        if (o + len + 6 >= cap) break;
        memcpy(out + o, p, len);
        o += len;
        lines++;
        p = brk;
        if (*p == '\n') p++;
        if (*p && lines < max_lines) out[o++] = '\n';
    }

    if (*p) { /* 还有内容没放下，收成省略号 */
        /* 行尾若是标点，先摘掉再接省略号，免得出现 "，…" 这种怪组合 */
        static const char *k_tail_punct[] = {"。", "，", "、", "；", "：", "？", "！",
                                             "”", "）", " ", ",", ".", ";", ":"};
        for (size_t k = 0; k < sizeof(k_tail_punct) / sizeof(k_tail_punct[0]); ++k) {
            size_t pl = strlen(k_tail_punct[k]);
            if (o >= pl && memcmp(out + o - pl, k_tail_punct[k], pl) == 0) {
                o -= pl;
                break;
            }
        }
        memcpy(out + o, "…", 3);
        o += 3;
    }
    out[o] = 0;
    return lines;
}

static void flush_cb(lv_disp_drv_t *drv, const lv_area_t *area, lv_color_t *px) {
    int w = (int)(area->x2 - area->x1) + 1;
    int h = (int)(area->y2 - area->y1) + 1;
    /* LV_COLOR_16_SWAP=1：缓冲里已是大端字节序，和面板要的顺序一致，直接发 */
    k10_lcd_blit((int)area->x1, (int)area->y1, w, h, (const uint8_t *)px, w * 2);
    lv_disp_flush_ready(drv);
}

static lv_obj_t *mk_box(lv_obj_t *parent, int x, int y, int w, int h, uint16_t color) {
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_color(o, c565(color), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}

/* 字号必须在 set_text 之前设：LVGL 先按当前字体量尺寸，反了就裁字 */
static lv_obj_t *mk_label(lv_obj_t *parent, const lv_font_t *font, uint16_t color,
                          int x, int y, int w) {
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, c565(color), 0);
    lv_obj_set_style_pad_all(l, 0, 0);
    lv_obj_set_pos(l, x, y);
    if (w > 0) {
        lv_obj_set_width(l, w);
        lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    }
    lv_label_set_text(l, "");
    return l;
}

static void build_screen(void) {
    lv_obj_t *scr = lv_scr_act();
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(scr, c565(K10_COLOR_BG), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(scr, 0, 0);
    lv_obj_set_style_border_width(scr, 0, 0);

    mk_box(scr, 0, 0, K10_LCD_W, HDR_H, K10_COLOR_PANEL);
    mk_box(scr, 0, HDR_H, K10_LCD_W, 2, K10_COLOR_ACCENT);
    s_dot = mk_box(scr, 212, 12, 12, 12, K10_COLOR_DIM);
    lv_obj_set_style_radius(s_dot, 6, 0);

    s_title = mk_label(scr, &k10_font_24, K10_COLOR_TEXT, 10, 6, 0);
    lv_label_set_text(s_title, "K10 参数问答");

    s_status = mk_label(scr, &k10_font_24, K10_COLOR_DIM, 0, 44, K10_LCD_W);
    lv_obj_set_style_text_align(s_status, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(s_status, "");

    lv_obj_t *qmark = mk_label(scr, &k10_font_24, K10_COLOR_ACCENT, 14, 80, 0);
    lv_label_set_text(qmark, "问");

    /* 问句：两行 27*2=54，80..134，正好压在分隔线上面 */
    s_question = mk_label(scr, &k10_font_24, K10_COLOR_TEXT, 52, 80, K10_LCD_W - 60);
    lv_obj_set_height(s_question, 54);
    lv_label_set_long_mode(s_question, LV_LABEL_LONG_CLIP);

    mk_box(scr, 8, 136, K10_LCD_W - 16, 2, K10_COLOR_PANEL);

    /* 回答：148..286，五行 27*5=135 */
    s_answer = mk_label(scr, &k10_font_24, K10_COLOR_TEXT, 12, 148, K10_LCD_W - 24);
    lv_obj_set_height(s_answer, 137);
    lv_label_set_long_mode(s_answer, LV_LABEL_LONG_CLIP);

    s_footer = mk_label(scr, &k10_font_16, K10_COLOR_DIM, 12, 290, K10_LCD_W - 24);
}

static void ui_task(void *arg) {
    (void)arg;
    for (;;) {
        ui_lock();
        uint32_t idle = lv_timer_handler();
        ui_unlock();
        if (idle < 5) idle = 5;
        if (idle > 30) idle = 30;
        vTaskDelay(pdMS_TO_TICKS(idle));
    }
}

esp_err_t k10_ui_init(void) {
    if (s_ready) return ESP_OK;
    if (!k10_lcd_ready()) {
        ESP_LOGE(TAG, "LCD 未初始化，UI 起不来");
        return ESP_ERR_INVALID_STATE;
    }
    s_lock = xSemaphoreCreateMutex();
    if (!s_lock) return ESP_ERR_NO_MEM;

    lv_init();
    lv_disp_draw_buf_init(&s_draw_buf, s_buf_a, s_buf_b, K10_LCD_W * BUF_LINES);

    static lv_disp_drv_t drv;
    lv_disp_drv_init(&drv);
    drv.hor_res = K10_LCD_W;
    drv.ver_res = K10_LCD_H;
    drv.flush_cb = flush_cb;
    drv.draw_buf = &s_draw_buf;
    if (lv_disp_drv_register(&drv) == NULL) return ESP_ERR_NO_MEM;

    build_screen();
    s_ready = true;
    if (xTaskCreate(ui_task, "k10_ui", UI_TASK_STACK, NULL, UI_TASK_PRIO, NULL) != pdPASS) {
        s_ready = false;
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "LVGL %d.%d.%d，%dx%d，双缓冲 %d 行",
             LVGL_VERSION_MAJOR, LVGL_VERSION_MINOR, LVGL_VERSION_PATCH,
             K10_LCD_W, K10_LCD_H, BUF_LINES);
    return ESP_OK;
}

bool k10_ui_ready(void) { return s_ready; }

void k10_ui_title(const char *text) {
    if (!s_ready || !text) return;
    ui_lock();
    lv_label_set_text(s_title, text);
    ui_unlock();
}

void k10_ui_status(const char *text, uint16_t color565) {
    if (!s_ready) return;
    ui_lock();
    lv_obj_set_style_bg_color(s_dot, c565(color565), 0);
    lv_obj_set_style_text_color(s_status, c565(color565), 0);
    lv_label_set_text(s_status, text ? text : "");
    ui_unlock();
}

void k10_ui_question(const char *text) {
    if (!s_ready) return;
    char buf[256];
    ui_lock();
    if (text && *text) {
        wrap_cjk(&k10_font_24, K10_LCD_W - 64, 2, text, buf, sizeof(buf));
        lv_obj_set_style_text_color(s_question, c565(K10_COLOR_TEXT), 0);
        lv_label_set_text(s_question, buf);
    } else {
        lv_obj_set_style_text_color(s_question, c565(K10_COLOR_DIM), 0);
        lv_label_set_text(s_question, "-");
    }
    ui_unlock();
}

void k10_ui_answer(const char *text) {
    if (!s_ready) return;
    char buf[512];
    ui_lock();
    buf[0] = 0;
    if (text && *text) wrap_cjk(&k10_font_24, K10_LCD_W - 28, 5, text, buf, sizeof(buf));
    lv_obj_set_style_text_color(s_answer, c565(K10_COLOR_TEXT), 0);
    lv_label_set_text(s_answer, buf);
    ui_unlock();
}

void k10_ui_footer(const char *text) {
    if (!s_ready) return;
    ui_lock();
    lv_label_set_text(s_footer, text ? text : "");
    ui_unlock();
}

void k10_ui_hint(void) {
    if (!s_ready) return;
    char buf[512];
    wrap_cjk(&k10_font_24, K10_LCD_W - 28, 5,
             "可以问我：内存 屏幕 芯片 摄像头 蓝牙 麦克风", buf, sizeof(buf));
    ui_lock();
    lv_obj_set_style_text_color(s_answer, c565(0x9CF3), 0);
    lv_label_set_text(s_answer, buf);
    ui_unlock();
}

void k10_ui_redraw(void) {
    if (!s_ready) return;
    ui_lock();
    lv_obj_invalidate(lv_scr_act());
    ui_unlock();
}
