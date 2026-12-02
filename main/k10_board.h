#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

/* K10 板载硬件：I2C0 + XL9535 扩展器、I2S0 全双工、ES7243 麦克风 codec、NS4168 功放。
 * 引脚与寄存器序列来自 k10-device/porting-notes.json（DFRobot BSP 源 + libmodules.a 反汇编）。 */

typedef enum { K10_KEY_NONE = 0, K10_KEY_A, K10_KEY_B } k10_key_t;

typedef struct {
    size_t samples;        /* 采到的单声道样本数 */
    int peak;              /* 单声道峰值绝对值 */
    int rms;               /* 单声道 RMS */
    int noise_rms;         /* 起录前底噪 RMS */
    int speech_rms;        /* 语音段 RMS */
    int channel;           /* 选用的声道：0=L 1=R */
    const char *stop_reason;
} k10_record_stats_t;

typedef bool (*k10_stop_fn)(void *user);

/* I2C 总线 + 扩展器 + I2S + codec，一次完成；失败返回错误码并留下 ESP_LOGE。 */
esp_err_t k10_board_init(void);
int k10_board_codec_addr(void);
bool k10_board_codec_ready(void);

/* 读一次扩展器输入寄存器，返回当前按住（低有效）的键，A 优先。 */
k10_key_t k10_board_poll_key(void);
/* 打印扩展器输入/配置/输出原始字节，供按键排查。 */
void k10_board_dump_inputs(void);

esp_err_t k10_board_amp(bool on);
esp_err_t k10_board_backlight(bool on);
/* 关掉麦克风 codec（收工/省电用），与 init 时的 start 序列对称。 */
esp_err_t k10_board_codec_stop(void);

/* 录音到 dst（单声道 16k），最多 max_samples；stop 返回 true 时提前结束。
 * 返回实际样本数，stats 可传 NULL。 */
size_t k10_audio_record(int16_t *dst, size_t max_samples, k10_stop_fn stop, void *user,
                        k10_record_stats_t *stats);

/* 扬声器流式播放：begin -> write(多次) -> end。write 接收单声道 16k。 */
esp_err_t k10_audio_tx_begin(void);
esp_err_t k10_audio_tx_write(const int16_t *mono, size_t samples);
esp_err_t k10_audio_tx_end(void);

/* 内嵌自检音播放（板载自检用，不经过 TTS）。 */
esp_err_t k10_audio_play_mono(const int16_t *mono, size_t samples);

/* 整段播放，播放中每块轮询 stop（用于 B 键打断）；played 返回实际送出的样本数。
 * TTS 合成速度低于实时（实测 0.74x），必须整段合成后再走这里，否则 DMA 会饿出断续。 */
esp_err_t k10_audio_play_guarded(const int16_t *mono, size_t samples, k10_stop_fn stop,
                                 void *user, size_t *played, bool *interrupted);
