#include "k10_lcd.h"

#include <string.h>

#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "k10_font.h"

static const char *TAG = "lcd";

#define LCD_HOST SPI2_HOST
#define PIN_SCLK 12
#define PIN_MOSI 21
#define PIN_CS 14
#define PIN_DC 13
#define LCD_HZ (40 * 1000 * 1000)
#define LINE_PX K10_LCD_W

static spi_device_handle_t s_spi;
static SemaphoreHandle_t s_lock;
static bool s_ready;
static void lcd_lock(void);
static void lcd_unlock(void);
static uint8_t s_line[LINE_PX * 2];

/* ---------------- 底层 ---------------- */

static void lcd_send(const uint8_t *data, size_t len) {
    if (!len) return;
    spi_transaction_t t = {.length = len * 8, .tx_buffer = data};
    spi_device_polling_transmit(s_spi, &t);
}

static void lcd_cmd(uint8_t cmd) {
    gpio_set_level(PIN_DC, 0);
    lcd_send(&cmd, 1);
    gpio_set_level(PIN_DC, 1);
}

static void lcd_args(const uint8_t *args, size_t n) {
    gpio_set_level(PIN_DC, 1);
    lcd_send(args, n);
}

/* 一次事务里发命令 + 参数，减少 CS 抖动 */
static void lcd_cmd_n(uint8_t cmd, const uint8_t *args, size_t n) {
    lcd_cmd(cmd);
    if (n) lcd_args(args, n);
}

static void lcd_window(int x, int y, int w, int h) {
    uint8_t b[4];
    lcd_cmd(0x2A);
    b[0] = (uint8_t)(x >> 8); b[1] = (uint8_t)x;
    b[2] = (uint8_t)((x + w - 1) >> 8); b[3] = (uint8_t)(x + w - 1);
    lcd_args(b, 4);
    lcd_cmd(0x2B);
    b[0] = (uint8_t)(y >> 8); b[1] = (uint8_t)y;
    b[2] = (uint8_t)((y + h - 1) >> 8); b[3] = (uint8_t)(y + h - 1);
    lcd_args(b, 4);
    lcd_cmd(0x2C);
}

static inline void put_px(int i, uint16_t c) {
    s_line[2 * i] = (uint8_t)(c >> 8);
    s_line[2 * i + 1] = (uint8_t)c;
}

/* ---------------- 初始化 ---------------- */

static const uint8_t ILI_INIT[][18] = {
    /* cmd, n, args... */
    {0xEF, 3, 0x03, 0x80, 0x02},
    {0xCF, 3, 0x00, 0xC1, 0x30},
    {0xED, 4, 0x64, 0x03, 0x12, 0x81},
    {0xE8, 3, 0x85, 0x00, 0x78},
    {0xCB, 5, 0x39, 0x2C, 0x00, 0x34, 0x02},
    {0xF7, 1, 0x20},
    {0xEA, 2, 0x00, 0x00},
    {0xC0, 1, 0x23},
    {0xC1, 1, 0x10},
    {0xC5, 2, 0x3E, 0x28},
    {0xC7, 1, 0x86},
    {0x36, 1, 0x88},          /* MADCTL: MY + BGR；K10 面板倒装，实测 0x88 才是正的 */
    {0x37, 1, 0x00},
    {0x3A, 1, 0x55},          /* 16bit/像素 */
    {0xB1, 2, 0x00, 0x18},
    {0xB6, 3, 0x08, 0x82, 0x27},
    {0xF2, 1, 0x00},
    {0x26, 1, 0x01},
    {0xE0, 15, 0x0F, 0x31, 0x2B, 0x0C, 0x0E, 0x08, 0x4E, 0xF1,
              0x37, 0x07, 0x10, 0x03, 0x0E, 0x09, 0x00},
    {0xE1, 15, 0x00, 0x0E, 0x14, 0x03, 0x11, 0x07, 0x31, 0xC1,
              0x48, 0x08, 0x0F, 0x0C, 0x31, 0x36, 0x0F},
};

esp_err_t k10_lcd_init(void) {
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    if (!s_lock) return ESP_ERR_NO_MEM;
    gpio_config_t out = {
        .pin_bit_mask = (1ULL << PIN_DC),
        .mode = GPIO_MODE_OUTPUT,
    };
    esp_err_t err = gpio_config(&out);
    if (err != ESP_OK) return err;
    gpio_set_level(PIN_DC, 1);

    spi_bus_config_t bus = {
        .mosi_io_num = PIN_MOSI,
        .miso_io_num = -1,
        .sclk_io_num = PIN_SCLK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = LINE_PX * 2 * 16,
    };
    err = spi_bus_initialize(LCD_HOST, &bus, SPI_DMA_CH_AUTO);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "spi bus: %s", esp_err_to_name(err));
        return err;
    }
    spi_device_interface_config_t dev = {
        .clock_speed_hz = LCD_HZ,
        .mode = 0,
        .spics_io_num = PIN_CS,
        .queue_size = 4,
    };
    err = spi_bus_add_device(LCD_HOST, &dev, &s_spi);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "spi device: %s", esp_err_to_name(err));
        return err;
    }

    /* 上电时序：无硬件复位脚，靠软件复位 */
    vTaskDelay(pdMS_TO_TICKS(120));
    lcd_cmd(0x01);           /* SWRESET */
    vTaskDelay(pdMS_TO_TICKS(150));
    for (size_t i = 0; i < sizeof(ILI_INIT) / sizeof(ILI_INIT[0]); ++i) {
        lcd_cmd_n(ILI_INIT[i][0], &ILI_INIT[i][2], ILI_INIT[i][1]);
    }
    lcd_cmd(0x11);           /* SLPOUT */
    vTaskDelay(pdMS_TO_TICKS(150));
    lcd_cmd(0x29);           /* DISPON */
    vTaskDelay(pdMS_TO_TICKS(20));

    s_ready = true;
    ESP_LOGI(TAG, "ili9341 %dx%d ready (SCLK%d MOSI%d CS%d DC%d @%dMHz)", K10_LCD_W, K10_LCD_H,
             PIN_SCLK, PIN_MOSI, PIN_CS, PIN_DC, LCD_HZ / 1000000);
    return ESP_OK;
}

bool k10_lcd_ready(void) { return s_ready; }

/* 现场调方向：0x88=正、0xC8=左右镜像、0x48=180°、0x08=上下镜像（都保留 BGR 位） */
static const uint8_t k_madctl_seq[] = {0x88, 0xC8, 0x48, 0x08};
static int s_madctl_idx;

void k10_lcd_flip(void) {
    if (!s_ready) return;
    s_madctl_idx = (s_madctl_idx + 1) % (int)sizeof(k_madctl_seq);
    uint8_t v = k_madctl_seq[s_madctl_idx];
    lcd_lock();
    lcd_cmd(0x36);
    lcd_args(&v, 1);
    lcd_unlock();
    ESP_LOGI(TAG, "MADCTL=0x%02x（翻转后重绘）", v);
}

int k10_lcd_madctl(void) { return k_madctl_seq[s_madctl_idx]; }

/* ---------------- 图元 ---------------- */

/* console 任务与 assistant 任务都会刷屏，SPI 事务交错会触发
 * `spi_device_polling_end` 的 cur_cs 断言，所以公共入口统一加锁。 */
static void lcd_lock(void) {
    if (s_lock) xSemaphoreTake(s_lock, portMAX_DELAY);
}

static void lcd_unlock(void) {
    if (s_lock) xSemaphoreGive(s_lock);
}

static void fill_impl(int x, int y, int w, int h, uint16_t color) {
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > K10_LCD_W) w = K10_LCD_W - x;
    if (y + h > K10_LCD_H) h = K10_LCD_H - y;
    if (w <= 0 || h <= 0) return;

    for (int i = 0; i < w; ++i) put_px(i, color);
    lcd_window(x, y, w, h);
    size_t bytes = (size_t)w * 2;
    for (int r = 0; r < h; ++r) lcd_send(s_line, bytes);
}

void k10_lcd_fill(int x, int y, int w, int h, uint16_t color) {
    if (!s_ready) return;
    lcd_lock();
    fill_impl(x, y, w, h, color);
    lcd_unlock();
}

void k10_lcd_clear(uint16_t color) { k10_lcd_fill(0, 0, K10_LCD_W, K10_LCD_H, color); }

/* ---------------- 文本 ---------------- */

typedef struct {
    const uint8_t *bits;
    int w;
} glyph_t;

static int cn_lookup(unsigned int cp) {
    int lo = 0, hi = (int)(sizeof(k10_font_cn_cp) / sizeof(k10_font_cn_cp[0])) - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (k10_font_cn_cp[mid] == cp) return mid;
        if (k10_font_cn_cp[mid] < cp) lo = mid + 1; else hi = mid - 1;
    }
    return -1;
}

/* 解码一个 UTF-8 字符，返回字节数；非法字节按 ASCII '?' 处理 */
static int utf8_next(const char *s, unsigned int *cp) {
    const unsigned char *p = (const unsigned char *)s;
    if (p[0] < 0x80) { *cp = p[0]; return 1; }
    if ((p[0] & 0xE0) == 0xC0 && (p[1] & 0xC0) == 0x80) {
        *cp = ((unsigned)(p[0] & 0x1F) << 6) | (p[1] & 0x3F);
        return 2;
    }
    if ((p[0] & 0xF0) == 0xE0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80) {
        *cp = ((unsigned)(p[0] & 0x0F) << 12) | ((unsigned)(p[1] & 0x3F) << 6) | (p[2] & 0x3F);
        return 3;
    }
    if ((p[0] & 0xF8) == 0xF0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80 && (p[3] & 0xC0) == 0x80) {
        *cp = ((unsigned)(p[0] & 0x07) << 18) | ((unsigned)(p[1] & 0x3F) << 12) |
              ((unsigned)(p[2] & 0x3F) << 6) | (p[3] & 0x3F);
        return 4;
    }
    *cp = '?';
    return 1;
}

static glyph_t glyph_of(unsigned int cp) {
    if (cp >= 0x20 && cp < 0x7F) {
        return (glyph_t){k10_font_as[cp - 0x20], k10_font_as_w};
    }
    int i = cn_lookup(cp);
    if (i >= 0) return (glyph_t){k10_font_cn[i], k10_font_cn_w};
    if (cp == '\t') return (glyph_t){k10_font_as[' ' - 0x20], k10_font_as_w};
    return (glyph_t){k10_font_as['?' - 0x20], k10_font_as_w};
}

int k10_lcd_measure(const char *utf8) {
    int w = 0;
    const char *p = utf8;
    while (*p) {
        unsigned int cp;
        p += utf8_next(p, &cp);
        w += glyph_of(cp).w;
    }
    return w;
}

/* 把一行字形画到 (x,y)，宽 w 像素高 24；窗口已由调用方设定。 */
static void draw_span(int x, int y, int w, const glyph_t *g, int n, uint16_t fg, uint16_t bg) {
    const int gh = k10_font_cn_h;
    lcd_window(x, y, w, gh);
    for (int row = 0; row < gh; ++row) {
        for (int i = 0; i < w; ++i) put_px(i, bg);
        int cx = 0;
        for (int k = 0; k < n; ++k) {
            int gw = g[k].w;
            int stride = (gw + 7) / 8;
            const uint8_t *b = g[k].bits + row * stride;
            for (int bx = 0; bx < gw; ++bx) {
                if (b[bx >> 3] & (0x80 >> (bx & 7))) put_px(cx + bx, fg);
            }
            cx += gw;
        }
        lcd_send(s_line, (size_t)w * 2);
    }
}

/* 行首禁则：这些标点不该出现在行首，允许悬挂在上一行行尾 */
static bool is_cjk_punct(unsigned int cp) {
    switch (cp) {
        case 0x3002: case 0x3001: case 0xFF0C: case 0xFF01: case 0xFF1F:
        case 0xFF1A: case 0xFF1B: case 0xFF09: case 0x300D: case 0x201D:
            return true;
        default:
            return false;
    }
}

static int glyphs_of(const char *s, int max, glyph_t *out) {
    int n = 0;
    const char *p = s;
    while (*p && n < max) {
        unsigned int cp;
        p += utf8_next(p, &cp);
        out[n++] = glyph_of(cp);
    }
    return n;
}

static int text_impl(int x, int y, const char *utf8, uint16_t fg, uint16_t bg) {
    glyph_t g[48];
    int n = glyphs_of(utf8, 48, g);
    if (!n) return 0;
    int w = 0;
    for (int i = 0; i < n; ++i) w += g[i].w;
    if (x + w > K10_LCD_W) w = K10_LCD_W - x;
    if (w <= 0) return 0;
    draw_span(x, y, w, g, n, fg, bg);
    return w;
}

int k10_lcd_text(int x, int y, const char *utf8, uint16_t fg, uint16_t bg) {
    if (!s_ready || !utf8) return 0;
    lcd_lock();
    int w = text_impl(x, y, utf8, fg, bg);
    lcd_unlock();
    return w;
}

int k10_lcd_text_wrap(int x, int y, int w, int line_h, const char *utf8,
                      uint16_t fg, uint16_t bg, int max_lines) {
    if (!s_ready || !utf8 || max_lines <= 0) return 0;
    lcd_lock();
    const char *p = utf8;
    int line = 0;
    while (*p && line < max_lines) {
        /* 贪心取一行：不超过 w 像素 */
        const char *start = p;
        int used = 0;
        const char *q = p;
        while (*q) {
            unsigned int cp;
            int adv = utf8_next(q, &cp);
            int gw = glyph_of(cp).w;
            if (used + gw > w) {
                /* 标点悬挂：让句号/逗号跟在本行末尾，不要掉到下一行开头 */
                if (used > 0 && is_cjk_punct(cp) && x + used + gw <= K10_LCD_W) {
                    used += gw;
                    q += adv;
                }
                break;
            }
            used += gw;
            q += adv;
        }
        if (!used) {  /* 单字超宽，硬切一个字符（宽度由 k10_lcd_text 裁剪） */
            unsigned int cp;
            q = start + utf8_next(start, &cp);
        }
        size_t len = (size_t)(q - start);
        char buf[128];
        if (len >= sizeof(buf)) len = sizeof(buf) - 1;
        memcpy(buf, start, len);
        buf[len] = 0;
        text_impl(x, y + line * line_h, buf, fg, bg);
        line++;
        p = q;
        while (*p == ' ') p++;
    }
    lcd_unlock();
    return line;
}
