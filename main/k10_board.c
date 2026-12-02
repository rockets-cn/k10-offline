#include "k10_board.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "driver/i2c_master.h"
#include "driver/i2s_std.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "k10";

/* ---------- 引脚（porting-notes.json） ---------- */
#define K10_I2C_PORT I2C_NUM_0
#define K10_I2C_SDA 47
#define K10_I2C_SCL 48
#define K10_I2C_HZ 100000
#define K10_EXPANDER_ADDR 0x20

#define K10_I2S_PORT I2S_NUM_0
#define K10_I2S_MCLK 3
#define K10_I2S_BCLK 0   /* 同时是 BOOT 脚：不得用 BOOT 触发录音 */
#define K10_I2S_WS 38
#define K10_I2S_DIN 39
#define K10_I2S_DOUT 45

/* ---------- XL9535/PCA9555 兼容寄存器 ---------- */
#define XL_INPUT0 0x00
#define XL_INPUT1 0x01
#define XL_OUTPUT0 0x02
#define XL_OUTPUT1 0x03
#define XL_CONFIG0 0x06
#define XL_CONFIG1 0x07

#define BIT_LCD_BL 0    /* port0 bit0 */
#define BIT_CAM_RST 1   /* port0 bit1 */
#define BIT_KEY_B 2     /* port0 bit2，低有效 */
#define BIT_KEY_A 4     /* port1 bit4，低有效 */
#define BIT_AMP_GAIN 7  /* port1 bit7，BSP eAmp_Gain；物理含义未核实，按 BSP 行为在播放前后切换 */

/* ---------- ES7243 寄存器序列（DFRobot BSP 反汇编） ---------- */
static const uint8_t codec_init_seq[][2] = {
    {0x01, 0x3a}, {0x00, 0x80}, {0xf9, 0x00}, {0x04, 0x02}, {0x04, 0x01}, {0xf9, 0x01},
    {0x00, 0x1e}, {0x01, 0x00}, {0x02, 0x00}, {0x03, 0x20}, {0x04, 0x03}, {0x0d, 0x00},
    {0x05, 0x00}, {0x06, 0x03}, {0x07, 0x00}, {0x08, 0xff}, {0x09, 0xca}, {0x0a, 0x85},
    {0x0b, 0x2c}, {0x0e, 0xff}, {0x0f, 0x80}, {0x14, 0x0c}, {0x15, 0x0c}, {0x17, 0x02},
    {0x18, 0x26}, {0x19, 0x77}, {0x1a, 0xf4}, {0x1b, 0x66}, {0x1c, 0x44}, {0x1e, 0x00},
    {0x1f, 0x0c}, {0x20, 0x1a}, {0x21, 0x1a}, {0x00, 0x80}, {0x01, 0x3a}, {0x16, 0x3f},
    {0x16, 0x00},
};

static const uint8_t codec_start_seq[][2] = {
    {0xf9, 0x00}, {0x04, 0x01}, {0x17, 0x01}, {0x20, 0x10},
    {0x21, 0x10}, {0x00, 0x80}, {0x01, 0x3a}, {0x16, 0x3f}, {0x16, 0x00},
};

static const uint8_t codec_stop_seq[][2] = {
    {0x04, 0x02}, {0x04, 0x01}, {0xf7, 0x30}, {0xf9, 0x01}, {0x16, 0xff}, {0x17, 0x00},
    {0x01, 0x38}, {0x20, 0x00}, {0x21, 0x00}, {0x00, 0x00}, {0x00, 0x1e}, {0x01, 0x30},
    {0x01, 0x00},
};

static i2c_master_bus_handle_t s_i2c_bus;
static i2c_master_dev_handle_t s_expander;
static i2c_master_dev_handle_t s_codec;
static uint8_t s_codec_addr;
static bool s_codec_ok;

static i2s_chan_handle_t s_tx;
static i2s_chan_handle_t s_rx;
static bool s_tx_enabled;
static bool s_rx_enabled;
static bool s_amp_on;

static k10_key_t s_last_key = K10_KEY_NONE;
static uint8_t s_last_raw0 = 0xff;
static uint8_t s_last_raw1 = 0xff;
static uint8_t s_stable;

#define K10_SPK_DIV 1  /* 播放增益分频；1=原始幅度，若扬声器失真再改 2 */

/* ---------------- 工具 ---------------- */

static esp_err_t i2c_write_reg(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t val) {
    uint8_t buf[2] = {reg, val};
    return i2c_master_transmit(dev, buf, sizeof(buf), 100);
}

static esp_err_t i2c_read_regs(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t *out, size_t n) {
    return i2c_master_transmit_receive(dev, &reg, 1, out, n, 100);
}

static esp_err_t expander_rmw_write(uint8_t out_reg, uint8_t mask, bool set) {
    uint8_t cur = 0;
    esp_err_t err = i2c_read_regs(s_expander, out_reg, &cur, 1);
    if (err != ESP_OK) return err;
    uint8_t next = set ? (uint8_t)(cur | mask) : (uint8_t)(cur & ~mask);
    if (next == cur) return ESP_OK;
    return i2c_write_reg(s_expander, out_reg, next);
}

static int isqrt64(int64_t v) {
    if (v <= 0) return 0;
    int64_t x = v, y = (x + 1) / 2;
    while (y < x) { x = y; y = (x + v / x) / 2; }
    return (int)x;
}

/* ---------------- 初始化 ---------------- */

static esp_err_t expander_init(void) {
    i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = K10_EXPANDER_ADDR,
        .scl_speed_hz = K10_I2C_HZ,
    };
    esp_err_t err = i2c_master_bus_add_device(s_i2c_bus, &cfg, &s_expander);
    if (err != ESP_OK) { ESP_LOGE(TAG, "expander add failed: %s", esp_err_to_name(err)); return err; }

    uint8_t cfg_bytes[2] = {0, 0};
    err = i2c_read_regs(s_expander, XL_CONFIG0, cfg_bytes, 2);
    if (err != ESP_OK) { ESP_LOGE(TAG, "expander read config failed: %s", esp_err_to_name(err)); return err; }

    /* 按键改输入(1)，背光/相机复位/功放改输出(0)，其余位保持原状 */
    uint8_t c0 = cfg_bytes[0];
    c0 |= (1u << BIT_KEY_B);
    c0 &= ~((1u << BIT_LCD_BL) | (1u << BIT_CAM_RST));
    uint8_t c1 = cfg_bytes[1];
    c1 |= (1u << BIT_KEY_A);
    c1 &= ~(1u << BIT_AMP_GAIN);

    if (c0 != cfg_bytes[0]) { err = i2c_write_reg(s_expander, XL_CONFIG0, c0); if (err) return err; }
    if (c1 != cfg_bytes[1]) { err = i2c_write_reg(s_expander, XL_CONFIG1, c1); if (err) return err; }

    /* BSP begin() 行为：背光 0、Amp_Gain 0 */
    uint8_t out0 = 0, out1 = 0;
    if (i2c_read_regs(s_expander, XL_OUTPUT0, &out0, 1) == ESP_OK) {
        i2c_write_reg(s_expander, XL_OUTPUT0, (uint8_t)(out0 & ~(1u << BIT_LCD_BL)));
    }
    if (i2c_read_regs(s_expander, XL_OUTPUT1, &out1, 1) == ESP_OK) {
        i2c_write_reg(s_expander, XL_OUTPUT1, (uint8_t)(out1 & ~(1u << BIT_AMP_GAIN)));
    }
    ESP_LOGI(TAG, "expander ok cfg0=0x%02x cfg1=0x%02x out0=0x%02x out1=0x%02x", c0, c1, out0, out1);
    return ESP_OK;
}

static esp_err_t audio_init(void) {
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(K10_I2S_PORT, I2S_ROLE_MASTER);
    chan_cfg.auto_clear = true;
    /* 缓冲按最坏情况留：合成偶尔卡顿 >200ms 时靠这段顶住，不让扬声器出静音缝 */
    chan_cfg.dma_desc_num = 8;
    chan_cfg.dma_frame_num = 512;
    esp_err_t err = i2s_new_channel(&chan_cfg, &s_tx, &s_rx);
    if (err != ESP_OK) { ESP_LOGE(TAG, "i2s_new_channel: %s", esp_err_to_name(err)); return err; }

    i2s_std_config_t std_cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(16000),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = K10_I2S_MCLK, .bclk = K10_I2S_BCLK, .ws = K10_I2S_WS,
            .dout = K10_I2S_DOUT, .din = K10_I2S_DIN,
            .invert_flags = {false, false, false},
        },
    };

    if ((err = i2s_channel_init_std_mode(s_tx, &std_cfg)) != ESP_OK) {
        ESP_LOGE(TAG, "tx init: %s", esp_err_to_name(err)); return err;
    }
    if ((err = i2s_channel_init_std_mode(s_rx, &std_cfg)) != ESP_OK) {
        ESP_LOGE(TAG, "rx init: %s", esp_err_to_name(err)); return err;
    }
    /* 先起时钟（MCLK 必须早于 codec 初始化） */
    if ((err = i2s_channel_enable(s_tx)) != ESP_OK) {
        ESP_LOGE(TAG, "tx enable: %s", esp_err_to_name(err)); return err;
    }
    s_tx_enabled = true;
    if ((err = i2s_channel_enable(s_rx)) != ESP_OK) {
        ESP_LOGE(TAG, "rx enable: %s", esp_err_to_name(err)); return err;
    }
    s_rx_enabled = true;
    vTaskDelay(pdMS_TO_TICKS(20));
    return ESP_OK;
}

static esp_err_t codec_init(void) {
    const uint8_t candidates[2] = {0x15, 0x11};
    s_codec_addr = 0;
    for (size_t i = 0; i < 2; ++i) {
        if (i2c_master_probe(s_i2c_bus, candidates[i], 100) == ESP_OK) {
            s_codec_addr = candidates[i];
            break;
        }
        ESP_LOGW(TAG, "codec probe 0x%02x 无 ACK", candidates[i]);
    }
    if (!s_codec_addr) { ESP_LOGE(TAG, "codec 未找到（0x15/0x11 均无 ACK）"); return ESP_ERR_NOT_FOUND; }

    i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = s_codec_addr,
        .scl_speed_hz = K10_I2C_HZ,
    };
    esp_err_t err = i2c_master_bus_add_device(s_i2c_bus, &cfg, &s_codec);
    if (err != ESP_OK) return err;

    for (size_t i = 0; i < sizeof(codec_init_seq) / 2; ++i) {
        err = i2c_write_reg(s_codec, codec_init_seq[i][0], codec_init_seq[i][1]);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "codec init reg 0x%02x failed: %s", codec_init_seq[i][0], esp_err_to_name(err));
            return err;
        }
        if (i == 3) vTaskDelay(pdMS_TO_TICKS(10));
    }
    vTaskDelay(pdMS_TO_TICKS(10));
    for (size_t i = 0; i < sizeof(codec_start_seq) / 2; ++i) {
        err = i2c_write_reg(s_codec, codec_start_seq[i][0], codec_start_seq[i][1]);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "codec start reg 0x%02x failed: %s", codec_start_seq[i][0], esp_err_to_name(err));
            return err;
        }
    }
    vTaskDelay(pdMS_TO_TICKS(10));
    s_codec_ok = true;
    ESP_LOGI(TAG, "codec 0x%02x init+start 完成", s_codec_addr);
    return ESP_OK;
}

esp_err_t k10_board_init(void) {
    i2c_master_bus_config_t bus_cfg = {
        .i2c_port = K10_I2C_PORT,
        .sda_io_num = K10_I2C_SDA,
        .scl_io_num = K10_I2C_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    esp_err_t err = i2c_new_master_bus(&bus_cfg, &s_i2c_bus);
    if (err != ESP_OK) { ESP_LOGE(TAG, "i2c bus: %s", esp_err_to_name(err)); return err; }

    /* 总线扫描留证 */
    for (uint8_t addr = 0x08; addr < 0x78; ++addr) {
        if (i2c_master_probe(s_i2c_bus, addr, 20) == ESP_OK) ESP_LOGI(TAG, "i2c found 0x%02x", addr);
    }

    if ((err = expander_init()) != ESP_OK) return err;
    if ((err = audio_init()) != ESP_OK) return err;
    return codec_init();
}

int k10_board_codec_addr(void) { return s_codec_addr; }
bool k10_board_codec_ready(void) { return s_codec_ok; }

esp_err_t k10_board_codec_stop(void) {
    if (!s_codec) return ESP_ERR_INVALID_STATE;
    for (size_t i = 0; i < sizeof(codec_stop_seq) / 2; ++i) {
        esp_err_t err = i2c_write_reg(s_codec, codec_stop_seq[i][0], codec_stop_seq[i][1]);
        if (err != ESP_OK) return err;
    }
    s_codec_ok = false;
    ESP_LOGI(TAG, "codec stop 完成");
    return ESP_OK;
}

/* ---------------- 按键 / 输出位 ---------------- */

k10_key_t k10_board_poll_key(void) {
    if (!s_expander) return K10_KEY_NONE;
    uint8_t in0 = 0xff, in1 = 0xff;
    /* 分开两次读，不依赖寄存器指针自增；读失败保持上一次状态，避免误判成“松手” */
    if (i2c_read_regs(s_expander, XL_INPUT0, &in0, 1) != ESP_OK) return s_last_key;
    if (i2c_read_regs(s_expander, XL_INPUT1, &in1, 1) != ESP_OK) return s_last_key;
    s_last_raw0 = in0;
    s_last_raw1 = in1;

    k10_key_t raw = K10_KEY_NONE;
    if (!(in1 & (1u << BIT_KEY_A))) raw = K10_KEY_A;
    else if (!(in0 & (1u << BIT_KEY_B))) raw = K10_KEY_B;

    if (raw == s_last_key) {
        if (s_stable < 255) s_stable++;
    } else {
        s_last_key = raw;
        s_stable = 0;
    }
    /* 连续 2 次一致才认，滤掉 I2C 瞬态 */
    return s_stable >= 1 ? s_last_key : K10_KEY_NONE;
}

void k10_board_dump_inputs(void) {
    if (!s_expander) { printf("expander 未初始化\n"); return; }
    uint8_t in0 = 0xff, in1 = 0xff, cfg0 = 0, cfg1 = 0, out0 = 0, out1 = 0;
    i2c_read_regs(s_expander, XL_INPUT0, &in0, 1);
    i2c_read_regs(s_expander, XL_INPUT1, &in1, 1);
    i2c_read_regs(s_expander, XL_CONFIG0, &cfg0, 1);
    i2c_read_regs(s_expander, XL_CONFIG1, &cfg1, 1);
    i2c_read_regs(s_expander, XL_OUTPUT0, &out0, 1);
    i2c_read_regs(s_expander, XL_OUTPUT1, &out1, 1);
    printf("EXP in0=0x%02x in1=0x%02x cfg0=0x%02x cfg1=0x%02x out0=0x%02x out1=0x%02x A=%d B=%d\n",
           in0, in1, cfg0, cfg1, out0, out1,
           (in1 & (1u << BIT_KEY_A)) ? 0 : 1,
           (in0 & (1u << BIT_KEY_B)) ? 0 : 1);
}

esp_err_t k10_board_amp(bool on) {
    if (!s_expander) return ESP_ERR_INVALID_STATE;
    esp_err_t err = expander_rmw_write(XL_OUTPUT1, 1u << BIT_AMP_GAIN, on);
    if (err == ESP_OK) s_amp_on = on;
    return err;
}

esp_err_t k10_board_backlight(bool on) {
    if (!s_expander) return ESP_ERR_INVALID_STATE;
    return expander_rmw_write(XL_OUTPUT0, 1u << BIT_LCD_BL, on);
}

/* ---------------- 录音 ---------------- */

#define REC_FRAMES 256  /* 每块 16ms */

static void read_block(int16_t *stereo, size_t frames, size_t *got_frames) {
    size_t bytes = 0;
    *got_frames = 0;
    if (!s_rx_enabled) return;
    if (i2s_channel_read(s_rx, stereo, frames * 2 * sizeof(int16_t), &bytes, 200) != ESP_OK) return;
    *got_frames = bytes / (2 * sizeof(int16_t));
}

size_t k10_audio_record(int16_t *dst, size_t max_samples, k10_stop_fn stop, void *user,
                        k10_record_stats_t *stats) {
    if (stats) memset(stats, 0, sizeof(*stats));
    if (!s_rx_enabled || !dst || max_samples == 0) return 0;

    /* 双声道交错暂存：录完再按语音段能量挑声道，不靠底噪猜 */
    static int16_t *s_stereo;
    static size_t s_stereo_cap;
    if (s_stereo_cap < max_samples) {
        free(s_stereo);
        s_stereo = heap_caps_malloc(max_samples * 2 * sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        s_stereo_cap = s_stereo ? max_samples : 0;
    }
    if (!s_stereo) { ESP_LOGE(TAG, "录音缓冲分配失败"); return 0; }

    int16_t block[REC_FRAMES * 2];

    /* 1. 排掉旧 DMA 数据（约 400ms），同时测底噪 */
    int64_t noise_sq[2] = {0, 0};
    size_t noise_n[2] = {0, 0};
    const int64_t start_us = esp_timer_get_time();
    while (esp_timer_get_time() - start_us < 400000) {
        size_t got = 0;
        read_block(block, REC_FRAMES, &got);
        for (size_t i = 0; i < got; ++i) {
            int v0 = block[2 * i], v1 = block[2 * i + 1];
            noise_sq[0] += (int64_t)v0 * v0; noise_n[0]++;
            noise_sq[1] += (int64_t)v1 * v1; noise_n[1]++;
        }
    }
    int noise_rms[2] = {
        noise_n[0] ? isqrt64(noise_sq[0] / (int64_t)noise_n[0]) : 0,
        noise_n[1] ? isqrt64(noise_sq[1] / (int64_t)noise_n[1]) : 0,
    };
    int floor_rms = noise_rms[0] > noise_rms[1] ? noise_rms[0] : noise_rms[1];
    /* 板载麦克风电平偏低，阈值取宽松些，只用于判断"有没有在说话" */
    int speech_thr = floor_rms * 2 + 150;
    if (speech_thr < 200) speech_thr = 200;
    if (speech_thr > 3000) speech_thr = 3000;
    ESP_LOGI(TAG, "录音起：noise L=%d R=%d thr=%d", noise_rms[0], noise_rms[1], speech_thr);

    size_t frames = 0;
    uint32_t stall_ms = 0;
    int64_t voice_sq[2] = {0, 0};
    size_t voice_n = 0;
    uint32_t speech_ms = 0, silence_ms = 0, total_ms = 0;
    const char *reason = "max length";

    while (frames < max_samples) {
        size_t got = 0;
        read_block(block, REC_FRAMES, &got);
        if (!got) {
            /* RX 没有新帧（codec 停了、或没接麦克风）：不能原地死等，
             * 否则 frames 不增长，按键松开也退不出来。 */
            stall_ms += 20;
            if (stop && stop(user)) { reason = "key released"; break; }
            if (stall_ms >= 1500) { reason = "no rx data"; break; }
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }
        stall_ms = 0;
        if (frames + got > max_samples) got = max_samples - frames;

        int64_t blk_sq[2] = {0, 0};
        int blk_peak = 0;
        for (size_t i = 0; i < got; ++i) {
            int v0 = block[2 * i], v1 = block[2 * i + 1];
            s_stereo[2 * (frames + i)] = (int16_t)v0;
            s_stereo[2 * (frames + i) + 1] = (int16_t)v1;
            blk_sq[0] += (int64_t)v0 * v0;
            blk_sq[1] += (int64_t)v1 * v1;
            int a = v0 < 0 ? -v0 : v0; if (a > blk_peak) blk_peak = a;
            a = v1 < 0 ? -v1 : v1; if (a > blk_peak) blk_peak = a;
        }
        frames += got;
        int blk_rms = isqrt64((blk_sq[0] > blk_sq[1] ? blk_sq[0] : blk_sq[1]) / (int64_t)got);
        uint32_t blk_ms = (uint32_t)(got * 1000 / 16000);
        total_ms += blk_ms;

        if (blk_rms >= speech_thr) {
            speech_ms += blk_ms;
            silence_ms = 0;
            voice_sq[0] += blk_sq[0];
            voice_sq[1] += blk_sq[1];
            voice_n += got;
        } else {
            silence_ms += blk_ms;
        }

        if (stop && stop(user) && frames >= 4800) { reason = "key released"; break; }
        if (speech_ms >= 500 && silence_ms >= 1200) { reason = "silence"; break; }
        if (speech_ms < 100 && total_ms >= 5000) { reason = "no speech"; break; }
    }

    if (frames == 0) return 0;

    /* 2. 语音段里能量更大的那个声道作为单声道输出；两路都没声音时退 L */
    int ch = 0;
    if (voice_n) {
        ch = voice_sq[1] > voice_sq[0] ? 1 : 0;
    } else {
        int64_t l = 0, r = 0;
        for (size_t i = 0; i < frames; ++i) {
            l += (int64_t)s_stereo[2 * i] * s_stereo[2 * i];
            r += (int64_t)s_stereo[2 * i + 1] * s_stereo[2 * i + 1];
        }
        ch = r > l ? 1 : 0;
    }

    size_t n = frames;
    int64_t out_sq = 0;
    int peak = 0;
    for (size_t i = 0; i < n; ++i) {
        int16_t v = s_stereo[2 * i + ch];
        dst[i] = v;
        out_sq += (int64_t)v * v;
        int a = v < 0 ? -v : v;
        if (a > peak) peak = a;
    }

    if (stats) {
        stats->samples = n;
        stats->peak = peak;
        stats->rms = isqrt64(out_sq / (int64_t)n);
        stats->noise_rms = noise_rms[ch];
        stats->speech_rms = voice_n ? isqrt64(voice_sq[ch] / (int64_t)voice_n) : 0;
        stats->channel = ch;
        stats->stop_reason = reason;
    }
    ESP_LOGI(TAG, "录音结束：%u 样点(%.2fs) peak=%d rms=%d speech=%d ch=%d reason=%s",
             (unsigned)n, (double)n / 16000.0, peak, stats ? stats->rms : -1,
             stats ? stats->speech_rms : -1, ch, reason);
    return n;
}

/* ---------------- 播放 ---------------- */

esp_err_t k10_audio_tx_begin(void) {
    if (!s_tx_enabled) return ESP_ERR_INVALID_STATE;
    esp_err_t err = k10_board_amp(true);
    if (err != ESP_OK) ESP_LOGW(TAG, "amp on failed: %s", esp_err_to_name(err));
    vTaskDelay(pdMS_TO_TICKS(20));
    return ESP_OK;
}

esp_err_t k10_audio_tx_write(const int16_t *mono, size_t samples) {
    if (!s_tx_enabled || !mono) return ESP_ERR_INVALID_STATE;
    int16_t stereo[512];
    for (size_t off = 0; off < samples;) {
        size_t count = samples - off;
        if (count > 256) count = 256;
        for (size_t i = 0; i < count; ++i) {
            int16_t v = (int16_t)(mono[off + i] / K10_SPK_DIV);
            stereo[2 * i] = v;
            stereo[2 * i + 1] = v;
        }
        size_t bytes = count * 2 * sizeof(int16_t);
        size_t written = 0;
        esp_err_t err = i2s_channel_write(s_tx, stereo, bytes, &written, 2000);
        if (err != ESP_OK || written != bytes) {
            ESP_LOGE(TAG, "tx write failed: %s (%u/%u)", esp_err_to_name(err),
                     (unsigned)written, (unsigned)bytes);
            return err == ESP_OK ? ESP_FAIL : err;
        }
        off += count;
    }
    return ESP_OK;
}

esp_err_t k10_audio_tx_end(void) {
    if (s_tx_enabled) {
        int16_t silence[128] = {0};
        size_t written = 0;
        i2s_channel_write(s_tx, silence, sizeof(silence), &written, 500);
    }
    vTaskDelay(pdMS_TO_TICKS(60));
    esp_err_t err = k10_board_amp(false);
    if (s_amp_on) ESP_LOGW(TAG, "amp 未关闭");
    return err;
}

esp_err_t k10_audio_play_mono(const int16_t *mono, size_t samples) {
    esp_err_t err = k10_audio_tx_begin();
    if (err != ESP_OK) return err;
    err = k10_audio_tx_write(mono, samples);
    k10_audio_tx_end();
    return err;
}

esp_err_t k10_audio_play_guarded(const int16_t *mono, size_t samples, k10_stop_fn stop,
                                 void *user, size_t *played, bool *interrupted) {
    if (played) *played = 0;
    if (interrupted) *interrupted = false;
    if (!mono || !samples) return ESP_ERR_INVALID_ARG;

    esp_err_t err = k10_audio_tx_begin();
    if (err != ESP_OK) return err;

    const size_t chunk = 1024;  /* 64ms 一块：够细以便按键及时打断，又不至于事务过频 */
    size_t off = 0;
    while (off < samples) {
        size_t n = samples - off < chunk ? samples - off : chunk;
        err = k10_audio_tx_write(mono + off, n);
        if (err != ESP_OK) break;
        off += n;
        if (played) *played = off;
        if (stop && stop(user)) {
            if (interrupted) *interrupted = true;
            ESP_LOGI(TAG, "播放被按键打断，已送 %u/%u", (unsigned)off, (unsigned)samples);
            break;
        }
    }
    k10_audio_tx_end();
    return err;
}
