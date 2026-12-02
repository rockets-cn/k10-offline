# K10 离线参数语音问答

对着 UNIHIKER K10（ESP32-S3）按住 A 键问一句关于它自己的问题，板载扬声器用自然语句回答，屏幕同步显示问句与回答。**全部在板端离线完成**：识别用 LingASR，回答查固件内的参数卡片，播报用 LingTTS，不联网。

已烧录真机并做过真人按键验收：问「你有多大的内存」→ 回答「我的扩展内存有八兆。」；问「你的屏幕是多少？」→ 回答「我的屏幕二点八英寸，分辨率二四零乘三二零。」

---

## 三分钟复现

前置：一块 UNIHIKER K10、一根 USB-C 数据线、macOS/Linux（Windows 需自行调整路径写法）。

```sh
git clone https://github.com/rockets-cn/k10-offline.git
cd k10-offline

# 1) 拉语音依赖包（约 14 MB，会校验 SHA256，落在 deps/，不入库）
python3 get-assistant-deps.py --destination deps/lingasr-assistant-1.4.0-demo4-deps

# 2) 激活 ESP-IDF v5.5.x 后构建
source "$IDF_PATH/export.sh"       # 或你自己的 IDF 激活脚本（如 ~/.espressif/tools/activate_idf_v5.5.4.sh）
./build.sh                          # 产物在 build/k10_parameter_voice.bin

# 3) 首次烧录：bootloader + 分区表 + app + 6 个模型资源
idf.py -p /dev/cu.usbmodem* flash
```

三步都过了，串口会看到：

```
BOOT board_init=ESP_OK
BOOT codec=0x11
BOOT lcd ready
BOOT ui_init=ESP_OK
BOOT LVGL 8.3.11 240x320
```

屏幕出现顶栏「K10 参数问答」+ 状态「按住 A 说话」，按住 A 问「你有多大的内存」即可。

之后只改 C 代码时用 `idf.py -p /dev/cu.usbmodem* app-flash`（2 秒），**不要 `erase_flash`**：模型资源在 `0x2a0000` 起，重写整片要白等几分钟，而且固件本身不含模型，会变成没有语音的板子。

## 环境要求

| 依赖 | 版本 | 说明 |
|---|---|---|
| ESP-IDF | v5.5.x（实测 5.5.4） | 需要 `IDF_PATH` 与 `IDF_PYTHON_ENV_PATH` 在环境里 |
| Python | 3.12+ | `get-assistant-deps.py` 用了 3.12 的语法（`python3 -V` 确认；macOS 自带的 3.9 不行，用 Homebrew 的 python3） |
| Node.js | 18+ | **只有改字库时才需要**（`npx lv_font_conv`），跑固件不需要 |
| 中文字体 | 任选 | 只有重新生成字库时需要；macOS 自带 Hiragino/PingFang，Linux 装 `fonts-noto-cjk` |

`components/lvgl`（LVGL 8.3.11）已随仓库提交，**不需要联网拉组件**，也不需要 `idf.py add-dependency`。

## 硬件通路

| 部分 | 实现 |
|---|---|
| 麦克风 | I2S0 全双工 master RX，ES7243 codec（I2C 0x11 ACK），16 kHz/16 bit |
| 扬声器 | I2S0 TX → 板载功放，eAmp_Gain = 扩展器 port1 bit7 |
| 按键 | XL9535（0x20）：A = input1 bit4、B = input0 bit2，低有效 |
| 屏幕 | ILI9341 240×320，SPI2 硬件主机（40 MHz），MADCTL = 0x88；界面用 LVGL 8.3.11 渲染 |

引脚、时序与踩过的坑见 `HANDOFF.md`；给 AI 编码助手看的约束与禁区见 `AGENT.md`。

## 交互

- **按住 A 说话**，松开结束录音；说完静音 1.2 s 自动判停。
- 识别 → 查参数卡片 → 合成语音 → 整段播放；屏幕同步显示状态、问句、回答与识别耗时。
- **B 短按**：打断播报并回到就绪。**长按 B 1.5 s**：跑内嵌音频自检（不依赖麦克风）。

串口（USB-Serial/JTAG，115200）命令：

| 命令 | 作用 |
|---|---|
| `r` | 录 3 s 音频 |
| `p` | 播报一句固定样例 |
| `l` | 声学回环（录 → 播） |
| `t` | 内嵌 ASR 自检（不碰麦克风，验识别+TTS+播放全链路） |
| `m` | 麦克风 → ASR 闭环 |
| `k` | 读扩展器原始值（查按键） |
| `f` | 切换屏幕方向（MADCTL） |
| `x` | 界面自检：渲染超长问句 + 超长回答，验折行与省略号 |

## 目录

```
main/
  main.c          交互主流程：按键、状态机、屏幕刷新调度
  k10_board.c/.h  板级：I2C/XL9535、I2S、ES7243 序列、录音、受控播放
  k10_lcd.c/.h    ILI9341 驱动：面板初始化 + k10_lcd_blit 推像素块（不做排版）
  k10_ui.c/.h     LVGL 界面：显示驱动、控件版式、中文折行与行首禁则
  fonts/          自动生成的字库：24px / 16px，4bpp 抗锯齿，覆盖源码全部用字
  k10_faq.c/.h    离线参数问答：主题判别、事实卡片、上下文
components/
  lvgl/           LVGL 8.3.11 源码（已裁：去 demos/examples，内置字只留 14 号）
  lv_conf.h       LVGL 配置：16bit RGB565、SPI 字节序交换、esp_timer 计时
scripts/          serial_log.py / serial_cmd.py（串口）、sim_run.py（仿真）
tools/            gen_lvgl_fonts.py 字库生成器
tests/            FAQ 回归用例（test_faq.py / cases.json）
partitions.csv    app 与 6 个模型资源的分区表
evidence/         真机与仿真的实测日志
sim/              仿真截图与日志
deps/             本地依赖包（不入库，首次构建前用 get-assistant-deps.py 拉取）
build/            构建产物（不入库）
```

## 改东西之后怎么重跑

**改问答内容**（最常见）：编辑 `main/k10_faq.c` 里的字符串 → 重新生成字库 → `./build.sh` → `app-flash`。字库不能跳过，否则新出现的字会上屏成空白。

```sh
python3 tools/gen_lvgl_fonts.py                    # 自动扫 main/*.c 的全部字符串
./build.sh && idf.py -p /dev/cu.usbmodem* app-flash
```

脚本会打印字符集大小（当前 522 个：CJK/全角 427 + ASCII 95）。字体源自动探测，换机器时可用 `--font` 或 `K10_FONT` 指定：

```sh
python3 tools/gen_lvgl_fonts.py --check                                  # 只看字符集，不生成
python3 tools/gen_lvgl_fonts.py --font /path/to/NotoSansCJK-Regular.ttc  # 指定字体
```

**改版式**：`main/k10_ui.c` 里每个控件都有 `x/y/w/h` 常量，改完 `app-flash` 后发 `x` 自检即可看折行效果，不必对着板子说话。

**只跑逻辑测试**（不需要硬件）：

```sh
python3 -m pytest tests/test_faq.py -q
```

## 烧录与串口

首次写 `flash`，之后写 `app-flash`：

```sh
idf.py -p /dev/cu.usbmodem* flash        # 首次
idf.py -p /dev/cu.usbmodem* app-flash    # 只改 app（约 2 s）
```

USB-Serial/JTAG 的端口号会变（实测出现过 `11201`、`11101`），所以 `scripts/` 下脚本**自动探测** `/dev/cu.usbmodem*`，也可用 `K10_PORT` 指定：

```sh
python3 scripts/serial_log.py 30 evidence/boot.log       # 复位并抓 30 s 日志
python3 scripts/serial_cmd.py 50 evidence/run.log 14:t   # 第 14 秒注入命令 t
```

## 仿真

`esp32sim` 的 `unihiker-k10` 板型已建模 ILI9341 与 XL9535，屏幕与按键能在仿真里验；TTS 音频可导出成 wav 分析。

```sh
K10_SIM=/path/to/esp32sim ./scripts/sim_run.py --tag ui --script sim/selftest.script --exit-on "TTS PLAY"
```

**仿真边界**（据实说明，别把仿真通过当验收）：

- 仿真器没有 ES7243 模型，codec 探测全 NACK，`--mic-wav` 注入后 `i2s_channel_read` 仍取不到帧 → **麦克风采集只能真机验**。
- 仿真里 TTS 合成远快于真机 → **复现不出真机的播报断续**，语音连贯性只能真机试听。
- `--serial` 在启动时注入早于 ASR 任务创建会返回 INVALID_ARG，需用 `--script` 定时注入。

## 排错

| 现象 | 原因与处理 |
|---|---|
| `找不到 SDK：…` | 依赖包没拉或路径不对。跑 `get-assistant-deps.py` 到 `deps/`，或多个仓库并存时用 `LING_SDK_DIR` 显式指定 |
| `找不到 idf.py` | `idf.py` 只是 IDF 的 alias，不会被脚本继承。先 `source export.sh`，确保 `IDF_PATH`、`IDF_PYTHON_ENV_PATH` 已导出（`build.sh` 会退回用 venv 的 python 直接跑 `tools/idf.py`） |
| 烧录报 `Failed to connect` | 端口号漂了。`ls /dev/cu.usbmodem*` 看真实端口，或 `K10_PORT` 指定；个别情况需按一下复位 |
| 屏幕白屏 / 镜像 / 上下颠倒 | MADCTL 不对。串口发 `f` 循环切换（0x88 正常、0x48 180°、0xC8 左右镜像、0x08 上下镜像） |
| 某些字显示成空白 | 字库没跟着文案更新。重跑 `tools/gen_lvgl_fonts.py` 再构建（旧版本就是因为只收 342 字、漏了 38 字才全屏缺字） |
| 界面出现「行首是逗号」 | LVGL 只按空格断行，中文要自己折。`k10_ui.c` 的 `wrap_cjk()` 负责禁则，改动宽度常量后发 `x` 复验 |
| 烧完没有任何反应 | 可能只写了 app 而分区表/模型缺失。首次务必用 `flash`，不要 `erase_flash` |
| `spi_device_polling_end` 断言重启 | 两个任务并发刷屏，LVGL 调用没走 `k10_ui` 的互斥锁 |
| 语音断断续续 | TTS 合成慢于实时，边合成边喂 I2S 会饿死 DMA。必须整段合成到 PSRAM 再播（`on_synth` 只累积） |

## 验收清单

改完固件按这个顺序过一遍，都过才算完成：

1. `./build.sh` 零 error、零 warning，记下 app 大小与分区余量（当前 `0x149020`，2.5 MB 分区余 49%）。
2. `app-flash` 输出 `Hash of data verified.`。
3. 串口日志有 `board_init=ESP_OK`、`codec=0x11`、`lcd ready`、`ui_init=ESP_OK`。
4. 发 `t`：ASR 出文本 → TTS 出样点 → 播放 `ESP_OK` 且未被打断。
5. 发 `x`：两行问句以「…」收尾、五行回答以「…」收尾、无行首标点、无越界。
6. 真人按住 A 问一句，屏幕与语音同时正确，无重启。

## 已知限制

- ASR 固定 4 s 窗口，单次识别恒约 4.7 s，一轮问答约 8 s；双核实测无提速。
- 板载麦克风比 TTS 原始电平低约 16 dB，送识别前做峰值归一（≤8×）与首尾静音裁剪。
- ASR 对容量单位「兆」不稳定（回听会写成「招/丈」），独立参考语音同错，属识别侧问题，未改写答案凑通过。
- 回答区固定 5 行顶部对齐，短回答时下半屏留白。
- 只能回答预设参数领域（芯片、频率、内存、Flash、屏幕、摄像头、无线、传感器、麦克风、扬声器、彩灯、TF 卡、供电），不做开放域推理。

参数来源：<https://www.unihiker.com/wiki/K10/HardwareReference/hardwarereference_specs/>
