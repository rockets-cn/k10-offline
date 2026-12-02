# STATE — K10 离线参数语音问答

- 目标：K10 脱离 Mac 日常使用；离线回答自身参数，自然语音播报，屏幕上同步显示；联网仅可选。
- 固件：**已烧录并验收**（2026-12-02 11:3x 换 LVGL 界面后 `app-flash`，1347616 字节，Hash verified；模型分区未动）。11:51 用户在真机目视确认新界面「非常完美」，LVGL 界面视觉验收通过。
- 交互：A 键按住说话、松开结束；B 短按打断播报并重置上下文；B 长按 1.5s 内嵌音频自检。串口命令 r/p/l/t/m/k/f/x/h。
- 硬件已通：I2C 0x11(codec)/0x19/0x20/0x38；XL9535 按键 A/B 正常；I2S 全双工 MCLK3/BCLK0/WS38/DIN39/DOUT45；**ILI9341 240×320 点亮，MADCTL=0x88**，背光经扩展器 port0 bit0 打开。
- 屏幕：**LVGL 8.3.11**（`components/lvgl` 随仓库，`k10_ui.c` 做显示驱动与版式）。k10_lcd 退化为面板初始化 + `k10_lcd_blit` 推像素块；双缓冲各 24 行（240×24×2，内部 RAM），flush 走 SPI2 40MHz。
- 字库：`tools/gen_lvgl_fonts.py` 扫 `main/*.c` 全部字符串 → 从 Hiragino Sans GB 抽 ttf → lv_font_conv 生成 24px/16px、4bpp、`--no-compress`，现覆盖 522 字（427 汉字/全角 + 95 ASCII），**取代原先 342 字 1bpp 点阵**。
- 折行：LVGL 自带的西文断行不懂中文，会写出「行首是，」。`k10_ui.c` 里的 `wrap_cjk()` 按像素宽度自定义折行，实现行首禁则（标点挤不下就把上一个字一起挪下去）、英文数字不劈开、超行补省略号。
- 语音断续已修：TTS 合成只有 0.74× 实时，旧代码边合成边写 I2S 会 DMA 饿死。改整段合成到 PSRAM 再整段播放（B 键可打断），DMA 提到 8×512。真机实测 67360 样本播 4095ms、47840 样本播 2865ms，贴实时，**用户确认连贯、不再断续**。
- 真人验收（本轮）：用户按 A 问「你的屏幕是多少？」→ ASR 4.7s 正确 → FAQ display → 「我的屏幕二点八英寸，分辨率二四零乘三二零。」；用户确认屏幕方向正、语音连贯。
- 关键事实：真实麦克风在**右声道（ch=1）**，按语音段能量选声道；屏幕面板倒装，**0x48=180°、0xC8=左右镜像、0x88=正、0x08=上下镜像**。
- 已知限制：ASR 固定 4s 窗口，单次约 4.7s；TTS 创建 794ms + 合成 0.74× 实时，一轮约 8~9s。短句/远场偶发识别不准。回答区固定 5 行、短回答时下半屏空。
- 仿真：`scripts/sim_run.py` 可跑 `--board unihiker-k10`（ILI9341 与 XL9535 已建模，可截图出音频），但**无 ES7243 模型、I2S RX 取不到帧**，录音只能在真机验；仿真里 TTS 合成 545ms，复现不了真机断续。
- 版本控制：仓库 <https://github.com/rockets-cn/k10-offline>（public），**主副本 `~/github/k10-offline`**；`deps/`（SDK 14MB）与 `build/` 不入库。原开发目录 Codex/…/k10-parameter-voice 已于 2026-12-02 按用户指示移入废纸篓（`~/.Trash/k10-offline-codex-20261202`），全机只有这一份工作副本。
- 2026-12-02 迁移验证：在 `~/github/k10-offline` 从零构建（0x110e00，余 57%）→ `app-flash` 写入 → 重启 `board_init=ESP_OK`、codec 0x11、lcd ready、backlight on → 串口 `t` 自检：ASR 4722ms 识别「你有多大的内存」→ FAQ ram → TTS 28160 样点 → 播放 1629ms `ESP_OK` 未打断。与旧目录产物仅差 app 版本串（`v5.5.4-dirty` vs `549292c-dirty`）与镜像尾部哈希。
- 2026-12-02 换 LVGL：构建 0x149020（2.5MB 分区余 49%，内部堆 ASR 后 97KB 余量）；仿真 `sim/lvgl9.png`（界面自检）与 `sim/lvgl10.png`（自检问答）确认无缺字、无行首标点、无越界；真机 `ui_init=ESP_OK`、`t` 自检 ASR 4753ms → TTS 28160 样点 → 播放 1628ms 未打断。
- 2026-12-02 文档：`tools/gen_lvgl_fonts.py` 补进库（此前漏提交，README 引用了不存在的文件）；脚本改为跨平台字体探测 + `--font`/`K10_FONT`；README 重写为复现优先，新增 `AGENT.md`（硬约束/代码地图/验收/禁区）。
- 2026-12-02 11:51 真机界面验收：用户确认 LVGL 版界面在板上显示正常（无缺字、无行首标点、方向与配色正确），本轮界面任务闭环。
