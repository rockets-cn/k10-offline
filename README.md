# K10 离线参数语音问答

对着 UNIHIKER K10（ESP32-S3）按住 A 键问一句关于它自己的问题，板载扬声器用自然语句回答，屏幕同步显示问句与回答。**全部在板端离线完成**：识别用 LingASR，回答查固件内的参数卡片，播报用 LingTTS，不联网。

已烧录到真机并通过真人按键验收：问「你有多大的内存」→ 识别正确 → 回答「我的扩展内存有八兆。」；问「你的屏幕是多少？」→ 回答「我的屏幕二点八英寸，分辨率二四零乘三二零。」

## 硬件通路

| 部分 | 实现 |
|---|---|
| 麦克风 | I2S0 全双工 master RX，ES7243 codec（I2C 0x11 ACK），16 kHz/16 bit |
| 扬声器 | I2S0 TX → 板载功放，eAmp_Gain = 扩展器 port1 bit7 |
| 按键 | XL9535（0x20）：A = input1 bit4、B = input0 bit2，低有效 |
| 屏幕 | ILI9341 240×320，SPI2 硬件主机，MADCTL = 0x88；界面用 LVGL 8.3.11 渲染 |

引脚与坑点见 `HANDOFF.md`。

## 交互

- **按住 A 说话**，松开结束录音；自动判停（说完静音 1.2 s 即结束）。
- 识别 → 查参数卡片 → 合成语音 → 整段播放；屏幕同步显示状态、问句、回答与识别耗时。
- **B 短按**：打断播报并回到就绪。**长按 B**：跑内嵌音频自检（不依赖麦克风）。
- 串口（USB-Serial/JTAG）命令：`r` 录 3 s、`p` 播报样例、`l` 声学回环、`t` 内嵌 ASR 自检、`m` 麦克风→ASR 闭环、`k` 读扩展器原始值、`f` 切屏幕方向、`x` 界面自检（超长问句+超长回答，验折行与省略号）。

## 目录

```
main/
  main.c          交互主流程：按键、状态机、屏幕刷新
  k10_board.c/.h  板级：I2C/XL9535、I2S、ES7243 序列、录音、流式播放
  k10_lcd.c/.h    ILI9341 驱动：面板初始化 + k10_lcd_blit 推像素块（排版不在这里）
  k10_ui.c/.h     LVGL 界面：显示驱动、控件版式、中文折行与行首禁则
  fonts/          自动生成的字库：24px / 16px，4bpp 抗锯齿，覆盖源码全部用字
  k10_faq.c/.h    离线参数问答：主题判别、事实卡片、上下文
partitions.csv    app 与 6 个模型资源的分区表
components/lvgl/  LVGL 8.3.11 源码（裁掉 demos/examples、只留 14 号内置字与必需控件）
components/lv_conf.h  LVGL 配置：16bit RGB565、SPI 字节序交换、esp_timer 计时
scripts/          serial_log.py / serial_cmd.py（串口）、sim_run.py（仿真）
tools/gen_lvgl_fonts.py 字库生成器：扫源码上屏字符串 → 抽 Hiragino → lv_font_conv
evidence/         真机与仿真的实测日志
sim/              仿真截图与日志
deps/             本地依赖包（不入库，首次构建前用 get-assistant-deps.py 拉取）
build/            构建产物（不入库）
```

## 构建

依赖 ESP-IDF v5.5.x（LVGL 已随仓库放在 `components/lvgl`，不需要联网拉组件）、LingASR 1.4.0 + LingTTS 0.4.0 配套包（`get-assistant-deps.py` 拉取，约 14 MB，落在 `deps/`，已被 .gitignore 排除）。

```sh
python3 get-assistant-deps.py --destination deps/lingasr-assistant-1.4.0-demo4-deps
source "$IDF_PATH/export.sh"        # 或你自己的 IDF 激活脚本
./build.sh
```

`build.sh` 依次找 SDK：`LING_SDK_DIR` → `deps/` → 仓库同级目录；构建目录默认 `./build`。`idf.py` 不在 PATH 时会自动退回用 IDF venv 的 python 直接跑 `tools/idf.py`，所以只要 `IDF_PATH` 和 `IDF_PYTHON_ENV_PATH` 在环境里就行。

## 烧录

首次要写 bootloader、分区表、app 和 6 个模型资源，之后只改 app 用 `app-flash`：

```sh
idf.py -p /dev/cu.usbmodem* flash        # 首次
idf.py -p /dev/cu.usbmodem* app-flash    # 只改 app
```

不要 `erase_flash`：模型资源在 0x2a0000 起，重写整片会白等几分钟。分区布局与引脚见 `HANDOFF.md`。

USB-Serial/JTAG 的端口号会变（实测出现过 11201、11101），`scripts/` 下的串口脚本因此**自动探测** `/dev/cu.usbmodem*`，也可以用 `K10_PORT` 指定：

```sh
python3 scripts/serial_log.py 30 evidence/boot.log    # 复位并抓日志
python3 scripts/serial_cmd.py 50 evidence/run.log 14:t # 第 14 秒注入命令 t
```

## 仿真

`esp32sim` 的 `unihiker-k10` 板型已建模 ILI9341 与 XL9535，屏幕和按键能在仿真里验；TTS 音频可导出成 wav 分析。

```sh
K10_SIM=/path/to/esp32sim ./scripts/sim_run.py --tag ui --script sim/selftest.script --exit-on "TTS PLAY"
```

**仿真边界**（据实说明）：仿真器没有 ES7243 模型，codec 探测全 NACK，`--mic-wav` 注入后 `i2s_channel_read` 仍取不到帧，**麦克风采集只能真机验**；仿真里 TTS 合成远快于真机，**复现不出真机的播报断续**，语音连贯性的判据只能是真机试听。

## 已知限制

- ASR 固定 4 s 窗口，单次识别恒约 4.7 s，一轮问答约 8 s；双核实测无提速。
- 板载麦克风比 TTS 原始电平低约 16 dB，送识别前做峰值归一（≤8×）与首尾静音裁剪。
- ASR 对容量单位「兆」不稳定（回听会写成「招/丈」），独立参考语音同错，属识别侧问题，未改写答案凑通过。
- 回答区固定 5 行顶部对齐，短回答时下半屏留白。
- 只能回答预设参数领域（芯片、频率、内存、Flash、屏幕、摄像头、无线、传感器、麦克风、扬声器、彩灯、TF 卡、供电），不做开放域推理。

参数来源：<https://www.unihiker.com/wiki/K10/HardwareReference/hardwarereference_specs/>
