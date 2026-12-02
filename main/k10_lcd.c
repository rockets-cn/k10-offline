#include "k10_lcd.h"

#include <string.h>

#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"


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

/* LVGL 的 flush 只推变化区域，且总在屏内；这里不做裁剪，越界直接丢弃。 */
void k10_lcd_blit(int x, int y, int w, int h, const uint8_t *px, int stride_bytes) {
    if (!s_ready || !px || w <= 0 || h <= 0) return;
    if (x < 0 || y < 0 || x + w > K10_LCD_W || y + h > K10_LCD_H) return;
    size_t row = (size_t)w * 2;
    lcd_lock();
    lcd_window(x, y, w, h);
    for (int r = 0; r < h; ++r) {
        lcd_send(px + (size_t)r * (size_t)stride_bytes, row);
    }
    lcd_unlock();
}
