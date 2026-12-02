# K10 项目交接

## 项目位置与用户目标

本机项目根目录：
`/Users/rockets/Documents/Codex/2026-12-01/gen-x/work/k10-offline/k10-parameter-voice`

本地原生 ESP-IDF/CMake 工程，尚无 Git 仓库，没有 platformio.ini。`unihiker-k10-skills` 是技能资料库，不是本应用源码仓库。

用户希望对着 K10 问自身参数，由板载扬声器自然回答，屏幕上同步显示问答；脱离 Mac 使用，离线为主。用户已允许覆盖 K10 原厂 AI 模型区域，明确"不用备份，直接烧录"。

## 真实状态（2026-12-01 21:0x 更新）

**固件已烧录并跑通：屏幕出字、语音连贯、真人按键问答可用。**

真机实测本轮：

| 项 | 结果 |
|---|---|
| 启动 | 无 panic；`board_init=ESP_OK`、codec 在 0x11、`lcd_init=ESP_OK`、backlight=on |
| 屏幕 | ILI9341 240×320 点亮，顶栏「K10 参数问答」+ 状态圆点，问句/回答分区刷 |
| 方向 | **MADCTL 必须是 0x88**（面板倒装）；实测 0x48=180°、0xC8=左右镜像、0x08=上下镜像 |
| 语音 | 断续已修：TTS 67360 样本播 4095ms、47840 样本播 2865ms，均贴实时，用户确认"连贯了，不再断续" |
| 问答 | 用户按键问「你的屏幕是多少？」→ ASR 4.7s 正确 → FAQ display → 回答「我的屏幕二点八英寸，分辨率二四零乘三二零。」 |

## 本轮修掉的两个问题

### 1. 语音断续：TTS 边合成边播

实测 `lingtts_engine_speak` 在真机上 **2371ms 只产出 1760ms 音频（0.74× 实时）**，回调里直接写 I2S 会让 DMA 周期性饿死，`auto_clear` 填零就是听感上的断点。

改法：回调 `on_synth` 只把 PCM 累积到 PSRAM（`SPEECH_CAP = 8s`），`speak()` 返回后调 `k10_audio_play_guarded()` 整段播放，播放中每 64ms 块轮询 B 键（可打断）。同时把 I2S DMA 从 6×300 提到 **8×512**（≈256ms），写块从 128 提到 256 样本。

取舍：回答前多一段 1~2s 静默（合成期），靠屏幕"正在回答"和 chirp 提示过渡。

### 2. 屏幕：从零接入 ILI9341 + 中文点阵

- `main/k10_lcd.c/.h`：SPI2 硬件主机（SCLK12/MOSI21/CS14/DC13，40MHz），DC 用普通 GPIO 翻转（不用 esp_lcd，也不必占用 CS 做 DC 控制），手写 ILI9341 初始化序列。
- `main/k10_font.h`：`tools/gen_font.py` 生成，**342 个方块字 24×24 + 95 个 ASCII 12×24**，1bpp 共 27KB。字符集自动扫描 `k10_faq.c`、`main.c`、`k10_lcd.c` 里的可见字符串（跳过 printf/ESP_LOG 行）。
- 排版：`k10_lcd_text_wrap` 按像素贪心折行，并做**中文行首禁则**（`，。！？：；、）」` 悬挂到上一行尾，避免标点独占一行）。
- 界面：顶栏标题 + 状态圆点（颜色随状态）、居中状态行、问句区（2 行）、回答区（5 行、8 字/行）、底部耗时行；空闲时显示可问话题提示。

## 三个新踩实的坑

4. **两个任务同时刷屏会撞 SPI 断言**。console 任务与 assistant 任务都调 `ui_*`，`spi_device_polling_transmit` 交错后触发 `assert failed: spi_device_polling_end (host->cur_cs == handle->id)` 并重启。修法：LCD 公共入口加 FreeRTOS 互斥锁（`k10_lcd.c` 的 `lcd_lock/lcd_unlock`），文本折行改用加锁后的 `text_impl` 避免嵌套死锁。
5. **不能用 `spi_device_acquire_bus` 包 `spi_device_polling_transmit`**。后者内部自己取/放总线，外层再持有会让内层拿不到，同样以断言收场。去掉外层 acquire 即可。
6. **录音循环在 I2S RX 无数据时会挂死**。原代码 `if (!got) continue;` + `stop && frames >= 8000` 组合，帧数不增长就永远退不出（仿真器没有 ES7243 模型时必现）。修法：无数据累计 1.5s 退出（`reason="no rx data"`），无数据时也响应按键。

## 代码结构

- `main/k10_board.c/.h`：I2C0 + XL9535、I2S0 全双工、ES7243 序列、录音（双声道拍下后按语音段能量选声道）、流式播放、`k10_audio_play_guarded`、功放位与背光。
- `main/k10_lcd.c/.h`：ILI9341 驱动 + 点阵排版 + `k10_lcd_flip` 现场调方向。
- `main/k10_font.h`：自动生成的点阵字库，勿手改。
- `main/main.c`：按键主流程 + 屏幕状态机 + TTS 整段合成播放 + 串口命令。
- `main/k10_faq.c/.h`：离线参数卡片、同义问法、有限话题记忆、短句变体（沿用未改）。
- `tools/gen_font.py`：字库生成器（`/usr/bin/python3` + Pillow + Hiragino Sans GB）。
- `scripts/serial_log.py`、`scripts/serial_cmd.py`：抓日志、按时间注入串口命令。
- `scripts/sim_run.py`：构建 16MiB 虚拟 flash 并在 esp32sim 上跑（截图 + 音频）。

## 串口命令

`r`=录音3s `p`=播报固定句 `l`=回环自测 `t`=内嵌音频 ASR 自检 `m`=麦克风→ASR `k`=扩展器原始值 `f`=屏幕方向循环（0x88→0xC8→0x48→0x08） `h`=帮助

## 仿真（esp32sim）

板型 `unihiker-k10` **已建模** ILI9341 面板（SCLK12/MOSI21/CS14/DC13 + MADCTL 反变换）与 XL9535（`press btnA`/`btnB` 改输入位），所以屏幕和按键能在仿真里验：

```sh
# 启动并截图
/usr/bin/python3 scripts/sim_run.py --tag boot --exit-on "READY"
# 延时注入自检命令（不能启动即注入：会早于 ASR 创建，返回 INVALID_ARG）
printf '5.0 serial t\n' > sim/selftest.script
/usr/bin/python3 scripts/sim_run.py --tag ui --script sim/selftest.script --exit-on "TTS PLAY"
```

限制（据实记录）：

- **无 ES7243 模型**，codec 探测 0x15/0x11 均 NACK，`board_init=ESP_ERR_NOT_FOUND`；`--mic-wav` 注入后 `i2s_channel_read` 仍取不到帧（录音 n=0）。所以**麦克风采集只能在真机验**。
- 仿真里 TTS 合成只要 545ms（真机 2371ms），**复现不出真机的断续**；仿真只能证明结构正确（播放期无合成插入、无静音缺口）。
- `--serial` 在启动时注入，比 `app_main` 创建 ASR 还早；需要定时就用 `--script`。

## 依赖与构建

- **主副本现为 `~/github/k10-offline`**（GitHub 仓库克隆），SDK 放在 `deps/`，构建目录 `./build`（都在 .gitignore 里）
- 原开发目录 `/Users/rockets/Documents/Codex/2026-12-01/gen-x/work/k10-offline/k10-parameter-voice` 保留为历史现场，两边同源，改代码前先确认在哪一份上改
- ESP-IDF `/Users/rockets/.espressif/v5.5.4/esp-idf`，激活脚本 `/Users/rockets/.espressif/tools/activate_idf_v5.5.4.sh`（只设环境变量和 alias，`idf.py` 不是独立命令）
- **构建必须绕过沙盒**（cmake 删临时文件会被安全规则拦）

```sh
cd ~/github/k10-offline
source /Users/rockets/.espressif/tools/activate_idf_v5.5.4.sh
./build.sh                       # SDK 自动找 deps/，构建到 ./build
# 只改 app：加 -p /dev/cu.usbmodem11101 app-flash（端口会变，见下）
```

串口会变：同一块板不同次枚举出现 11201、11101，因此 `scripts/` 下的脚本自动探测 `/dev/cu.usbmodem*`，或用 `K10_PORT` 指定。

app 分区 0x280000，当前 0x110e00（约 1.07MB），余 57%。

分区：factory app 0x20000；ASR model 0x2a0000、front 0x9b1000、tokens 0x9c7000、decoder 0x9c9000；TTS 0xce2000；共享词典 0xea2000。

## 板载引脚

- I2C0：SDA47、SCL48、100kHz；codec 先探 0x15 再 0x11，实测 0x11 ACK。
- I2S0：16k/16bit/stereo/Philips，master RX+TX；MCLK3、BCLK0、WS38、DIN39、DOUT45。BOOT 与 BCLK 同为 GPIO0，不用 BOOT 触发录音。
- XL9535 0x20：A=input1 bit4、B=input0 bit2，低有效；**不支持连续读自增，必须分两次事务读**。
- LCD ILI9341 240×320：CLK12/MOSI21/CS14/DC13/RST=-1（软件复位），背光 port0 bit0 高有效，**MADCTL=0x88**。
- eAmp_Gain = port1 bit7，播放前置 1、结束置 0。

## 性能基线

- ASR 固定 4s 窗口，真机单次恒约 4.7s；双核实测无提速，已回退单核。
- TTS：创建 794ms + 合成 0.74× 实时（1.76s 音频约 2.36s）。
- 播放：整段写 I2S，实测贴实时（67360 样本 4095ms）。
- 一轮问答端到端约 8~9s，瓶颈是 ASR 的 4.7s。

## 录音电平处理

- 板载麦克风比 TTS 原始电平低约 16dB；`normalize_pcm` 按峰值归一到约 -4dBFS（上限 8×），`trim_silence` 掐首尾静音（各留 100ms）。
- 真实麦克风在**右声道 ch=1**（实测），声道选择必须按语音段能量判定。
- 扬声器自放自录（命令 `m`/`l`）识别不准属测试手段局限，不能据此否定人工语音。

## 待办

- 回答区固定 5 行、顶部对齐，短回答时下半屏空；可视化上还能再收紧。
- 未接联网补充；没做长时间多轮压测。
- 识别偶发不准（如「你有没有天赋干」→ unknown），属 ASR 对短句/远场不稳，未见可调参数收益。
