# AGENT.md

给 AI 编码助手（Claude Code / Codex / Cursor / Copilot 等）的工程约束说明。人类上手请看 `README.md`，硬件细节与调试过程见 `HANDOFF.md`，当前状态见 `STATE.md`。

**项目一句话**：UNIHIKER K10（ESP32-S3，8 MB PSRAM / 16 MB flash）上的离线语音问答固件。按住 A 说话 → LingASR 识别 → 查 `k10_faq.c` 里的参数卡片 → LingTTS 合成 → 整段播放，屏幕用 LVGL 显示。全程不联网。

## 先记住这几条硬约束

动手前逐条读，每一条都对应一个真实踩过的坑，违反了会得到「不报错但功能坏掉」的结果。

1. **XL9535 的输入寄存器不支持连续读自增。** A/B 键读数必须分两次事务分别读 input0 / input1（`k10_board.c`）。一次连读两个字节会出现 A 键常按、开机反复录音。
2. **USB-Serial/JTAG 当 console 必须先装驱动。** 顺序是 `usb_serial_jtag_driver_install()` → `usb_serial_jtag_vfs_use_driver()`。只调后者会递归爆栈。
3. **麦克风在右声道。** 录音按语音段能量自动选声道（当前真实数据落在 `ch=1`），不要硬编码左声道。
4. **TTS 必须整段合成再播。** 合成速度约 0.74× 实时，边合成边写 I2S 会饿死 DMA，表现为语音断续。`on_synth` 只往 PSRAM 累积（上限 8 s），`speak()` 返回后调 `k10_audio_play_mono()` 一次性播。
5. **所有 `lv_*` 调用都要在 `k10_ui` 的互斥锁里。** 两个任务并发刷 SPI 会触发 `assert failed: spi_device_polling_end (host->cur_cs == handle->id)` 直接重启。对外接口（`k10_ui_*`）内部已加锁，写新调用时不要在锁外碰 LVGL。
6. **`spi_device_acquire_bus()` 不能包住 `spi_device_polling_transmit()`。** 后者内部自己取总线，套两层会死锁（`k10_lcd_blit` 已处理）。
7. **字库必须 `--no-compress`。** RLE 压缩字体在本工程的 LVGL 上不报错但一个字都不画。另外 `lv_font_conv` 1.5.3 会写 `.user_data`，LVGL 8.3.11 的 `lv_font_t` 没有这个字段 —— `tools/gen_lvgl_fonts.py` 会自动删掉，别手写字体文件。
8. **改了任何上屏字符串，必须重跑 `tools/gen_lvgl_fonts.py`。** 字符集是扫 `main/*.c` 的字面量自动生成的；漏跑就是新字上屏空白（历史事故：字库只有 342 字，源码用 380 个，38 字全空）。
9. **中文折行不能用 LVGL 自带逻辑。** LVGL 只按空格断行，会写出「行首是逗号」。`k10_ui.c` 的 `wrap_cjk()` 按像素宽度折行 + 行首禁则 + 英文数字不劈开 + 超行补省略号，改版式后要继续走它。
10. **录音循环要有 stall 超时。** 取不到帧时 `if (!got) continue` 会让 frames 永不增长、任务挂死；现在有 1.5 s 超时。
11. **LVGL 的双缓冲必须在内部 RAM。** SPI DMA 访问不到 PSRAM；现在每块 24 行 × 240 × 2 B = 11.5 KB，双缓冲 23 KB。想加大行数先算内部 RAM 余量。
12. **不要 `idf.py erase_flash`。** 模型资源在 `0x2a0000` 起，整片擦除后固件里没有模型，板子会变哑巴，还得重新写 6 个资源分区。

## 代码地图

| 文件 | 职责 | 关键入口 |
|---|---|---|
| `main/main.c` | 交互主流程：按键轮询、状态机、采集/识别/回答/播报编排、串口命令分发 | `app_main`、`speak()`、`cmd_*` |
| `main/k10_board.c/.h` | 板级：I2C0 + XL9535、I2S0 全双工、ES7243 上电序列、录音、受控播放 | `k10_board_init`、`k10_board_poll_key`、`k10_audio_record`、`k10_audio_play_guarded` |
| `main/k10_lcd.c/.h` | ILI9341 面板：手写初始化序列、区域填充、像素块推送 | `k10_lcd_init`、`k10_lcd_blit`、`k10_lcd_flip` |
| `main/k10_ui.c/.h` | LVGL 显示驱动与版式：双缓冲、flush 回调、控件、中文折行、刷新任务 | `k10_ui_init`、`k10_ui_status/question/answer/footer/hint/redraw` |
| `main/k10_faq.c/.h` | 离线问答：主题判别、事实卡片、多轮上下文 | `k10_faq_answer` |
| `main/fonts/*.c` | **生成物，不要手改** | — |
| `components/lvgl/` | LVGL 8.3.11 源码，已裁剪 | — |
| `components/lv_conf.h` | LVGL 配置：16 bit RGB565、`LV_COLOR_16_SWAP=1`、esp_timer 计时 | — |
| `tools/gen_lvgl_fonts.py` | 字库生成：扫源码 → 抽 ttf → `lv_font_conv` | — |
| `scripts/serial_*.py` | 串口抓日志 / 定时注入命令，自动探测端口 | — |
| `scripts/sim_run.py` | esp32sim 仿真运行与抓图 | — |
| `tests/` | FAQ 回归用例，不需要硬件 | `pytest tests/test_faq.py` |

`components/lvgl` 被裁剪过，改 LVGL 源码前注意两点：`src/extra` 必须整目录保留（`lv_extra.h` 无条件 include `libs/` 与 `others/` 的头文件，只删 `.c` 会编译失败）；`env_support/cmake/esp.cmake` 里的 `INCLUDE_DIRS` 已去掉 examples/demos，别还原。

## 常用命令

```sh
# 构建（需要 IDF_PATH；idf.py 不在 PATH 时 build.sh 会用 IDF venv 的 python 跑 tools/idf.py）
source ~/.espressif/tools/activate_idf_v5.5.4.sh
./build.sh

# 烧录
idf.py -p /dev/cu.usbmodem* app-flash     # 只改 app
idf.py -p /dev/cu.usbmodem* flash         # 首次/改了分区表

# 串口（端口号会漂，脚本自动探测，K10_PORT 可覆盖）
python3 scripts/serial_log.py 30 evidence/boot.log
python3 scripts/serial_cmd.py 50 evidence/run.log 14:t

# 字库（改了上屏文案才需要）
python3 tools/gen_lvgl_fonts.py

# 逻辑测试
python3 -m pytest tests/test_faq.py -q

# 仿真（需要 esp32sim 的 unihiker-k10 板型）
K10_SIM=/path/to/esp32sim ./scripts/sim_run.py --tag ui --script sim/selftest.script --exit-on "TTS PLAY"
```

## 验收流程（改完必须走一遍）

1. `./build.sh` 零 error、零 warning；记下 app 大小与分区余量（基线 `0x149020` / 2.5 MB 分区余 49%）。
2. `app-flash` 输出 `Hash of data verified.`。
3. 串口日志含 `board_init=ESP_OK`、`codec=0x11`、`lcd ready`、`ui_init=ESP_OK`。
4. 串口发 `t`：内嵌音频 → ASR 出文本 → TTS 出样点 → 播放 `ESP_OK` 且未打断。
5. 串口发 `x`：界面自检，两行问句与五行回答均以「…」收尾、无行首标点、无越界、无缺字。
6. 真人按住 A 问一句，屏幕与语音同时正确，无重启。

**仿真通过 ≠ 真机验收。** 仿真器没有 ES7243 模型（codec 全 NACK，麦克风只能真机验），仿真 TTS 也远快于真机（复现不出断续）。任何涉及录音或语音连贯性的结论，必须在真机上确认后才能写进文档。

## 禁区

- 不要手改 `main/fonts/*.c`、不要手写点阵字库（旧的自制 1bpp 方案已废弃并删除）。
- 不要在 `k10_ui` 之外直接调 `lv_*`，也不要往 `main.c` 里塞 LVGL 代码。
- 不要把 `k10_lcd_text` / `k10_lcd_measure` 加回来（排版已全部交给 LVGL）。
- 不要为了「跑通」改写答案文本或放宽断言；识别不准属识别侧限制，如实记录在 README 的已知限制里。
- 不要在文档里写没跑过的结论。改了行为就同步 `README.md` / `STATE.md` / `continue.md`。

## 已知限制（不要试图在 UI 层绕过）

- ASR 固定 4 s 窗口，单次识别约 4.7 s，一轮问答约 8 s；双核无提速。
- 麦克风比 TTS 原始电平低约 16 dB，送识别前做峰值归一（≤8×）与首尾静音裁剪。
- ASR 对容量单位「兆」不稳定（会写成「招/丈」），独立参考语音同错。
- 回答区固定 5 行顶部对齐，短回答下半屏留白（版式取舍，不是 bug）。
- 只覆盖预设参数领域，不做开放域推理。
