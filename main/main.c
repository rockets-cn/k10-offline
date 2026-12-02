/* K10 离线参数语音问答 —— 真机交互固件
 * A 键按住说话（松开结束）→ 离线 ASR → 离线 FAQ → 离线 TTS → 板载扬声器 + 屏幕
 * B 键短按：打断播报并重置上下文；B 键长按 1.5s：内嵌音频自检（模型链路验证）
 */
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"

#include "k10_board.h"
#include "k10_faq.h"
#include "k10_lcd.h"
#include "lingasr.h"
#include "lingtts_engine.h"

extern const uint8_t pcm_start[] asm("_binary_test_zh_pcm_start");
extern const uint8_t pcm_end[] asm("_binary_test_zh_pcm_end");
extern const uint8_t reference_start[] asm("_binary_reference_answer_pcm_start");
extern const uint8_t reference_end[] asm("_binary_reference_answer_pcm_end");
extern float *dsps_fft2r_w_table_fc32_1024;

#define APP_TASK_STACK 32768
#define KEY_POLL_MS 20
#define B_LONG_PRESS_MS 1500
#define SPEECH_CAP (16000 * 8)  /* 单句合成上限 8s，PSRAM */

static lingasr_engine_t *s_asr;
static k10_faq_context s_faq;
static int16_t *s_rec;      /* LINGASR_MAX_SAMPLES 单声道缓冲，PSRAM */
static int16_t *s_speech;   /* TTS 整段合成缓冲，PSRAM */
static volatile bool s_busy;

static int normalize_pcm(int16_t *pcm, size_t n);
static size_t trim_silence(int16_t *pcm, size_t n);

/* ---------------- 屏幕 ---------------- */

#define UI_BG K10_COLOR_BG
#define UI_PANEL K10_COLOR_PANEL
#define UI_TEXT K10_COLOR_TEXT
#define UI_STATUS_Y 44
#define UI_DOT_X 208
#define UI_Q_LABEL_Y 80
#define UI_Q_TEXT_X 52
#define UI_Q_TEXT_Y 80
#define UI_Q_W (K10_LCD_W - UI_Q_TEXT_X - 8)
#define UI_A_TEXT_Y 148
#define UI_A_LINE_H 26
#define UI_FOOTER_Y 288

static void ui_frame(void) {
    if (!k10_lcd_ready()) return;
    k10_lcd_clear(UI_BG);
    k10_lcd_fill(0, 0, K10_LCD_W, 36, UI_PANEL);
    k10_lcd_fill(0, 36, K10_LCD_W, 2, K10_COLOR_ACCENT);
    k10_lcd_text(10, 6, "K10 参数问答", UI_TEXT, UI_PANEL);
    k10_lcd_text(14, UI_Q_LABEL_Y, "问", K10_COLOR_ACCENT, UI_BG);
    k10_lcd_fill(8, 136, K10_LCD_W - 16, 2, UI_PANEL);
}

/* 状态行：圆点 + 居中文字，颜色即状态色 */
static void ui_status(const char *text, uint16_t color) {
    if (!k10_lcd_ready()) return;
    k10_lcd_text(UI_DOT_X, 6, "●", color, UI_PANEL);
    k10_lcd_fill(0, UI_STATUS_Y, K10_LCD_W, 24, UI_BG);
    int w = k10_lcd_measure(text);
    int x = (K10_LCD_W - w) / 2;
    if (x < 4) x = 4;
    k10_lcd_text(x, UI_STATUS_Y, text, color, UI_BG);
}

static void ui_question(const char *text) {
    if (!k10_lcd_ready()) return;
    k10_lcd_fill(UI_Q_TEXT_X, UI_Q_TEXT_Y, UI_Q_W, 52, UI_BG);
    if (text && *text) {
        k10_lcd_text_wrap(UI_Q_TEXT_X, UI_Q_TEXT_Y, UI_Q_W, 26, text, UI_TEXT, UI_BG, 2);
    } else {
        k10_lcd_text(UI_Q_TEXT_X, UI_Q_TEXT_Y, "-", K10_COLOR_DIM, UI_BG);
    }
}

static void ui_answer(const char *text) {
    if (!k10_lcd_ready()) return;
    k10_lcd_fill(8, UI_A_TEXT_Y, K10_LCD_W - 16, 5 * UI_A_LINE_H, UI_BG);
    if (text && *text) {
        k10_lcd_text_wrap(12, UI_A_TEXT_Y, 204, UI_A_LINE_H, text, UI_TEXT, UI_BG, 5);
    }
}

static void ui_footer(const char *text) {
    if (!k10_lcd_ready()) return;
    k10_lcd_fill(0, UI_FOOTER_Y, K10_LCD_W, 24, UI_BG);
    k10_lcd_text(12, UI_FOOTER_Y, text, K10_COLOR_DIM, UI_BG);
}

/* 空闲引导：舞台上是给人看的，不写说明书就没人知道能问什么 */
static void ui_hint(void) {
    if (!k10_lcd_ready()) return;
    k10_lcd_fill(8, UI_A_TEXT_Y, K10_LCD_W - 16, 5 * UI_A_LINE_H, UI_BG);
    k10_lcd_text_wrap(12, UI_A_TEXT_Y, 204, UI_A_LINE_H,
                      "可以问我：内存 屏幕 芯片 摄像头 蓝牙 麦克风", 0x9CF3, UI_BG, 5);
}

/* ---------------- 提示音 ---------------- */

static void chirp(uint32_t hz, uint32_t ms) {
    const uint32_t rate = 16000;
    size_t total = rate * ms / 1000;
    int16_t block[128];
    if (k10_audio_tx_begin() != ESP_OK) return;
    float phase = 0.0f, step = 2.0f * 3.14159265f * (float)hz / (float)rate;
    for (size_t off = 0; off < total;) {
        size_t count = total - off < 128 ? total - off : 128;
        for (size_t i = 0; i < count; ++i) {
            float env = 1.0f;
            size_t pos = off + i;
            if (pos < 200) env = (float)pos / 200.0f;
            if (total - pos < 400) env = (float)(total - pos) / 400.0f;
            block[i] = (int16_t)(8000.0f * env * sinf(phase));
            phase += step;
            if (phase > 6.2831853f) phase -= 6.2831853f;
        }
        k10_audio_tx_write(block, count);
        off += count;
    }
    k10_audio_tx_end();
}

/* ---------------- TTS：先整段合成，再整段播放 ---------------- */

typedef struct {
    int16_t *buf;
    size_t len;
    size_t cap;
    int peak;
    bool overflow;
} synth_ctx_t;

static int on_synth(const int16_t *pcm, size_t n, void *user) {
    synth_ctx_t *c = user;
    if (c->len + n > c->cap) {
        c->overflow = true;
        return 1;  /* 超出单句上限，停在这里播已合成的部分 */
    }
    memcpy(c->buf + c->len, pcm, n * sizeof(int16_t));
    c->len += n;
    for (size_t i = 0; i < n; ++i) {
        int v = pcm[i] < 0 ? -pcm[i] : pcm[i];
        if (v > c->peak) c->peak = v;
    }
    return 0;
}

static bool b_pressed(void *user) {
    (void)user;
    return k10_board_poll_key() == K10_KEY_B;
}

static bool speak(const char *text) {
    if (!s_speech) return false;

    lingtts_engine_cfg_t cfg;
    lingtts_engine_default_cfg(&cfg);
    cfg.flags = LINGTTS_ENGINE_NO_COPY;
    cfg.speed = 1.0f;

    lingtts_engine_t *tts = NULL;
    int64_t t0 = esp_timer_get_time();
    int rc = lingtts_engine_create(&tts, &cfg);
    int64_t create_us = esp_timer_get_time() - t0;

    synth_ctx_t ctx = {.buf = s_speech, .len = 0, .cap = SPEECH_CAP};
    int64_t synth_us = 0;
    /* 合成阶段不碰 I2S：TTS 产出速度低于实时（实测 0.74x），
     * 边合成边播会让 DMA 周期性饿死，听感就是断续。 */
    if (rc == LINGTTS_OK) {
        ui_status("正在回答", K10_COLOR_OK);
        t0 = esp_timer_get_time();
        rc = lingtts_engine_speak(tts, text, on_synth, &ctx);
        synth_us = esp_timer_get_time() - t0;
    }
    if (tts) lingtts_engine_destroy(tts);

    printf("TTS CREATE=%d %lldms SYNTH=%d %lldms SAMPLES=%u PEAK=%d OVERFLOW=%d IO=%u/%u\n",
           rc == LINGTTS_OK ? 0 : rc, (long long)(create_us / 1000), rc,
           (long long)(synth_us / 1000), (unsigned)ctx.len, ctx.peak, ctx.overflow,
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    if (ctx.len == 0) {
        printf("TTS FAIL 没合成出音频 rc=%d\n", rc);
        ui_status("合成失败", K10_COLOR_ERR);
        return false;
    }

    size_t played = 0;
    bool interrupted = false;
    int64_t p0 = esp_timer_get_time();
    esp_err_t err = k10_audio_play_guarded(s_speech, ctx.len, b_pressed, NULL, &played, &interrupted);
    int64_t play_us = esp_timer_get_time() - p0;
    printf("TTS PLAY=%s %lldms PLAYED=%u/%u INTERRUPTED=%d\n", esp_err_to_name(err),
           (long long)(play_us / 1000), (unsigned)played, (unsigned)ctx.len, interrupted);

    if (err != ESP_OK) {
        ui_status("播放出错", K10_COLOR_ERR);
        return false;
    }
    return true;
}

/* ---------------- 识别 + 回答 ---------------- */

static bool answer_from_pcm(const int16_t *pcm, size_t samples) {
    if (!s_asr) { printf("ASR 尚未就绪，跳过识别\n"); return false; }
    char text[1024] = {0};
    lingasr_result_t metrics = {0};
    lingasr_request_t req = {.pcm = pcm, .samples = samples, .window_ms = 0};

    ui_status("识别中", K10_COLOR_WARN);
    ui_answer("");
    int64_t t0 = esp_timer_get_time();
    lingasr_status_t st = lingasr_transcribe(s_asr, &req, text, sizeof(text), &metrics);
    int64_t asr_ms = (esp_timer_get_time() - t0) / 1000;
    printf("ASR STATUS=%d %lldms TEXT=%s\n", st, (long long)asr_ms, st == LINGASR_OK ? text : "");
    if (st != LINGASR_OK || text[0] == '\0') {
        ui_question(st == LINGASR_OK ? "(空)" : "(识别失败)");
        ui_footer("识别失败");
        speak("没有听清，请再说一次。");
        return false;
    }
    ui_question(text);

    k10_faq_reply reply = {0};
    k10_faq_answer(&s_faq, text, &reply);
    printf("FAQ TOPIC=%s MATCHED=%d ONLINE=%d\n", reply.topic_name, reply.matched,
           reply.online_candidate);
    printf("FAQ SPEECH=%s\n", reply.speech);
    ui_answer(reply.text ? reply.text : reply.speech);

    char foot[64];
    snprintf(foot, sizeof(foot), "离线回答 · 识别 %llds", (long long)(asr_ms / 1000));
    ui_footer(foot);
    return speak(reply.speech);
}

static bool a_key_released(void *user) {
    (void)user;
    return k10_board_poll_key() != K10_KEY_A;
}

static void run_interaction(void) {
    k10_record_stats_t stats = {0};
    printf("---- 开始录音（按住 A 说话，松开结束） ----\n");
    ui_status("正在听，请说话", K10_COLOR_ACCENT);
    ui_question("");
    ui_answer("");
    ui_footer("");
    chirp(880, 70);
    size_t samples = k10_audio_record(s_rec, LINGASR_MAX_SAMPLES, a_key_released, NULL, &stats);
    chirp(660, 60);
    printf("REC samples=%u peak=%d ch=%d noise=%d speech=%d reason=%s\n", (unsigned)samples,
           stats.peak, stats.channel, stats.noise_rms, stats.speech_rms, stats.stop_reason);

    if (samples < 4800) {  /* < 0.3s */
        printf("REC 太短，忽略\n");
        ui_status("没听到，按住 A 再说", K10_COLOR_WARN);
        ui_footer("录音太短");
        return;
    }
    normalize_pcm(s_rec, samples);
    samples = trim_silence(s_rec, samples);
    normalize_pcm(s_rec, samples);
    answer_from_pcm(s_rec, samples);
    ui_status("按住 A 键说话", K10_COLOR_DIM);
}

/* ---------------- 内嵌音频自检 ---------------- */

static void run_selftest(void) {
    if (!s_asr) { printf("CMD selftest: ASR 尚未就绪\n"); return; }
    printf("==== 内嵌音频自检（不依赖麦克风） ====\n");
    ui_status("自检中", K10_COLOR_WARN);
    const int16_t *embedded = (const int16_t *)pcm_start;
    size_t embedded_samples = (pcm_end - pcm_start) / 2;
    printf("SELFTEST embedded=%u samples\n", (unsigned)embedded_samples);
    answer_from_pcm(embedded, embedded_samples);

    char ref_text[1024] = {0};
    lingasr_result_t ref_metrics = {0};
    lingasr_request_t ref_req = {
        .pcm = (const int16_t *)reference_start,
        .samples = (reference_end - reference_start) / 2,
    };
    lingasr_status_t st = lingasr_transcribe(s_asr, &ref_req, ref_text, sizeof(ref_text), &ref_metrics);
    printf("REFERENCE STATUS=%d TEXT=%s\n", st, st == LINGASR_OK ? ref_text : "");
    ui_status("按住 A 键说话", K10_COLOR_DIM);
}

/* ---------------- 串口命令（USB Serial/JTAG console） ---------------- */

static int rms_of(const int16_t *pcm, size_t n) {
    if (!n) return 0;
    double sum = 0;
    for (size_t i = 0; i < n; ++i) sum += (double)pcm[i] * (double)pcm[i];
    return (int)sqrt(sum / (double)n);
}

/* 掐掉首尾静音：PTT 录音前后都有空白，ASR 对首尾长静音不友好。原地左移，返回新长度。 */
static size_t trim_silence(int16_t *pcm, size_t n) {
    const size_t blk = 320;  /* 20ms */
    if (n < blk * 4) return n;
    size_t blocks = n / blk;
    int max_rms = 0;
    int *rms = heap_caps_malloc(blocks * sizeof(int), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!rms) return n;
    for (size_t b = 0; b < blocks; ++b) {
        double sum = 0;
        for (size_t i = 0; i < blk; ++i) sum += (double)pcm[b * blk + i] * pcm[b * blk + i];
        rms[b] = (int)sqrt(sum / (double)blk);
        if (rms[b] > max_rms) max_rms = rms[b];
    }
    int thr = max_rms / 6;
    if (thr < 150) thr = 150;
    size_t first = blocks, last = 0;
    for (size_t b = 0; b < blocks; ++b) {
        if (rms[b] >= thr) { if (first == blocks) first = b; last = b; }
    }
    free(rms);
    if (first == blocks) return n;  /* 全静音，不动 */
    size_t lead = first > 5 ? first - 5 : 0;             /* 前留 100ms */
    size_t tail = last + 5 < blocks ? last + 5 : blocks - 1;
    size_t start = lead * blk;
    size_t end = (tail + 1) * blk;
    if (end > n) end = n;
    size_t len = end - start;
    if (len < 3200) return n;
    if (start) memmove(pcm, pcm + start, len * sizeof(int16_t));
    printf("TRIM %u -> %u samples\n", (unsigned)n, (unsigned)len);
    return len;
}

/* 板载麦克风电平偏低（实测同一句话比 TTS 原始电平低约 16dB），
 * 送 ASR 前按峰值归一到约 -4dBFS，增益上限 8 倍。返回实际应用的倍数。 */
static int normalize_pcm(int16_t *pcm, size_t n) {
    int peak = 0;
    for (size_t i = 0; i < n; ++i) {
        int a = pcm[i] < 0 ? -pcm[i] : pcm[i];
        if (a > peak) peak = a;
    }
    if (peak < 200 || n == 0) return 1;
    int gain = 20000 / peak;
    if (gain < 1) gain = 1;
    if (gain > 8) gain = 8;
    if (gain == 1) return 1;
    for (size_t i = 0; i < n; ++i) {
        int v = (int)pcm[i] * gain;
        if (v > 32767) v = 32767;
        if (v < -32768) v = -32768;
        pcm[i] = (int16_t)v;
    }
    printf("GAIN x%d (peak %d -> %d)\n", gain, peak, peak * gain > 32767 ? 32767 : peak * gain);
    return gain;
}

static void play_task(void *arg) {
    speak((const char *)arg);
    vTaskDelete(NULL);
}

static void cmd_mic_asr(void) {
    /* 用 TTS 报出问题，同时录音，再拿录音去识别：验证麦克风→ASR 全链路 */
    if (!s_asr) { printf("CMD mic-asr: ASR 尚未就绪\n"); return; }
    printf("CMD mic-asr: 扬声器问 \"你有多大的内存？\"，同时录音，再识别\n");
    if (xTaskCreatePinnedToCore(play_task, "player", 16384,
                                (void *)"你有多大的内存？", 4, NULL, 0) != pdPASS) {
        printf("CMD mic-asr FAIL player\n");
        return;
    }
    vTaskDelay(pdMS_TO_TICKS(250));
    k10_record_stats_t st = {0};
    size_t n = k10_audio_record(s_rec, 5 * 16000, NULL, NULL, &st);
    printf("CMD MICREC n=%u peak=%d rms=%d speech=%d ch=%d reason=%s\n", (unsigned)n, st.peak,
           rms_of(s_rec, n), st.speech_rms, st.channel, st.stop_reason ? st.stop_reason : "-");
    vTaskDelay(pdMS_TO_TICKS(400));
    if (n < 4800) { printf("CMD mic-asr: 录音太短，跳过识别\n"); return; }
    normalize_pcm(s_rec, n);
    n = trim_silence(s_rec, n);
    char text[1024] = {0};
    lingasr_result_t m = {0};
    lingasr_request_t req = {.pcm = s_rec, .samples = n, .window_ms = 0};
    int64_t t0 = esp_timer_get_time();
    lingasr_status_t rc = lingasr_transcribe(s_asr, &req, text, sizeof(text), &m);
    printf("CMD MICASR status=%d %lldms TEXT=%s\n", rc,
           (long long)((esp_timer_get_time() - t0) / 1000), rc == LINGASR_OK ? text : "");
    if (rc == LINGASR_OK) {
        k10_faq_reply reply = {0};
        k10_faq_answer(&s_faq, text, &reply);
        printf("CMD MICASR topic=%s speech=%s\n", reply.topic_name, reply.speech);
    }
}

static void cmd_record3s(void) {
    k10_record_stats_t st = {0};
    printf("CMD record 3s ...（请在这 3 秒内对着板子说话）\n");
    ui_status("正在听，请说话", K10_COLOR_ACCENT);
    size_t n = k10_audio_record(s_rec, 3 * 16000, NULL, NULL, &st);
    printf("CMD REC n=%u peak=%d rms=%d noise=%d speech=%d ch=%d reason=%s\n",
           (unsigned)n, st.peak, rms_of(s_rec, n), st.noise_rms, st.speech_rms, st.channel,
           st.stop_reason ? st.stop_reason : "-");
    ui_status("按住 A 键说话", K10_COLOR_DIM);
}

static void cmd_play(void) {
    printf("CMD play: 提示音 + 固定句子\n");
    chirp(880, 120);
    speak("我的扩展内存有八兆。");
    ui_status("按住 A 键说话", K10_COLOR_DIM);
}

static void cmd_loopback(void) {
    printf("CMD loopback: 播报 \"我的扩展内存有八兆。\" 同时录音 4s\n");
    if (xTaskCreatePinnedToCore(play_task, "player", 16384,
                                (void *)"我的扩展内存有八兆。", 4, NULL, 0) != pdPASS) {
        printf("CMD loopback FAIL player\n");
        return;
    }
    vTaskDelay(pdMS_TO_TICKS(150));
    k10_record_stats_t st = {0};
    size_t n = k10_audio_record(s_rec, 4 * 16000, NULL, NULL, &st);
    printf("CMD LOOPBACK n=%u peak=%d rms=%d noise=%d speech=%d ch=%d reason=%s\n",
           (unsigned)n, st.peak, rms_of(s_rec, n), st.noise_rms, st.speech_rms, st.channel,
           st.stop_reason ? st.stop_reason : "-");
}

static void console_task(void *arg) {
    (void)arg;
    printf("CONSOLE 命令：r=录音3s p=播报 l=回环自测 t=内嵌音频ASR自检 k=按键原始值 h=帮助\n");
    for (;;) {
        char c = 0;
        int n = read(0, &c, 1);
        if (n != 1) { vTaskDelay(pdMS_TO_TICKS(20)); continue; }
        if (c == '\r' || c == '\n' || c == ' ') continue;
        if (s_busy) { printf("CMD BUSY\n"); continue; }
        s_busy = true;
        switch (c) {
            case 'r': cmd_record3s(); break;
            case 'p': cmd_play(); break;
            case 'l': cmd_loopback(); break;
            case 'm': cmd_mic_asr(); break;
            case 't': run_selftest(); break;
            case 'k': k10_board_dump_inputs(); break;
            case 'f':
                k10_lcd_flip();
                ui_frame();
                ui_status("按住 A 键说话", K10_COLOR_DIM);
                ui_footer("方向已切换");
                printf("CMD flip: MADCTL=0x%02x\n", k10_lcd_madctl());
                break;
            case 'h':
                printf("CONSOLE r=录音3s p=播报 l=回环自测 t=内嵌ASR自检 k=按键原始值 f=屏幕方向\n");
                break;
            default: printf("CMD unknown '%c'\n", c); break;
        }
        s_busy = false;
    }
}

/* ---------------- 主循环 ---------------- */

static void app_task(void *arg) {
    (void)arg;
    printf("==== K10 离线参数语音问答 ====\n");
    printf("BOOT codec=0x%02x ready=%d lcd=%d\n", k10_board_codec_addr(), k10_board_codec_ready(),
           k10_lcd_ready());
    printf("BOOT heap INTERNAL=%u PSRAM=%u\n",
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));

    ui_frame();
    ui_status("启动中", K10_COLOR_WARN);
    ui_footer("模型加载");

#ifdef TEST_FFT_RAM
    /* ROM 里的 FFT 旋转因子表不可写，DSPS 初始化会写它；改指向内部 RAM 副本 */
    float *table = heap_caps_aligned_alloc(16, 1024 * sizeof(float), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!table) { printf("BOOT FAIL FFT_ALLOC\n"); vTaskDelete(NULL); return; }
    dsps_fft2r_w_table_fc32_1024 = table;
    printf("BOOT FFT RAM table=%p\n", (void *)table);
#endif

    int64_t t0 = esp_timer_get_time();
    /* 固定 4s 窗口，双核与单核实测同为 ~4.7s，取单核省内部 RAM */
    lingasr_status_t st = lingasr_create_ex(NULL, LINGASR_SINGLE_CORE, &s_asr);
    printf("ASR CREATE=%d %lldms SDK=%s\n", st, (long long)((esp_timer_get_time() - t0) / 1000),
           lingasr_version());
    if (st != LINGASR_OK) {
        printf("BOOT FAIL ASR_CREATE\n");
        ui_status("ASR 加载失败", K10_COLOR_ERR);
        vTaskDelete(NULL);
        return;
    }

    k10_faq_init(&s_faq);
    printf("READY 按住 A 说话；B 停止/重置；长按 B 内嵌自检\n");
    k10_board_dump_inputs();
    printf("BOOT heap INTERNAL=%u PSRAM=%u\n",
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    ui_status("按住 A 键说话", K10_COLOR_DIM);
    ui_footer("K10 硬件参数 · 离线");
    ui_hint();

    uint32_t b_hold_ms = 0;
    bool b_handled = false;
    bool a_latched = false;
    k10_key_t prev_key = K10_KEY_NONE;

    for (;;) {
        k10_key_t key = k10_board_poll_key();
        if (key != prev_key) {
            printf("KEY %d -> %d\n", (int)prev_key, (int)key);
            prev_key = key;
        }

        if (key == K10_KEY_A) {
            b_hold_ms = 0;
            b_handled = false;
            if (!a_latched && !s_busy) {
                a_latched = true;
                s_busy = true;
                run_interaction();
                s_busy = false;
                while (k10_board_poll_key() == K10_KEY_A) vTaskDelay(pdMS_TO_TICKS(KEY_POLL_MS));
            }
        } else {
            if (a_latched) { a_latched = false; }
            if (key == K10_KEY_B) {
                if (!b_handled) {
                    b_hold_ms += KEY_POLL_MS;
                    if (b_hold_ms >= B_LONG_PRESS_MS) {
                        b_handled = true;
                        k10_faq_init(&s_faq);
                        run_selftest();
                    }
                }
            } else {
                if (!b_handled && b_hold_ms > 0 && b_hold_ms < B_LONG_PRESS_MS) {
                    printf("BTN B: 重置上下文\n");
                    k10_faq_init(&s_faq);
                    ui_footer("上下文已重置");
                }
                b_hold_ms = 0;
                b_handled = false;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(KEY_POLL_MS));
    }
}

void app_main(void) {
    printf("\n=== boot k10-parameter-voice ===\n");
    /* 读 stdin 需要 USB Serial/JTAG 驱动模式：先装驱动，再切 VFS（只切不装会递归爆栈） */
    usb_serial_jtag_driver_config_t usj_cfg = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
    usj_cfg.tx_buffer_size = 4096;
    usj_cfg.rx_buffer_size = 1024;
    esp_err_t usj = usb_serial_jtag_driver_install(&usj_cfg);
    if (usj == ESP_OK) usb_serial_jtag_vfs_use_driver();
    printf("BOOT usj_driver=%s\n", esp_err_to_name(usj));
    esp_err_t err = k10_board_init();
    printf("BOOT board_init=%s\n", esp_err_to_name(err));
    if (err != ESP_OK) {
        printf("BOOT 板级初始化失败，继续启动以便读取日志\n");
    }

    /* 屏幕依赖 I2C 扩展器的背光位，必须排在 board_init 之后 */
    esp_err_t lerr = k10_lcd_init();
    printf("BOOT lcd_init=%s\n", esp_err_to_name(lerr));
    if (lerr == ESP_OK) {
        k10_board_backlight(true);
        printf("BOOT backlight=on\n");
    }

    s_rec = heap_caps_malloc(LINGASR_MAX_SAMPLES * sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_speech = heap_caps_malloc(SPEECH_CAP * sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    printf("BOOT rec=%p speech=%p\n", (void *)s_rec, (void *)s_speech);
    if (xTaskCreatePinnedToCore(app_task, "assistant", APP_TASK_STACK, NULL, 5, NULL, 1) != pdPASS) {
        printf("BOOT FAIL TASK_ALLOC\n");
    }
    if (xTaskCreatePinnedToCore(console_task, "console", 32768, NULL, 2, NULL, 0) != pdPASS) {
        printf("BOOT FAIL CONSOLE_TASK\n");
    }
}
