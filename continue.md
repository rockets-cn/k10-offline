# Continue — K10 屏幕与语音

## 2026-12-02 真机界面验收通过（本轮收尾）
- 用户在真机上看过 LVGL 版界面，确认「没有问题，非常完美」：字形清晰无空洞、折行与省略号正常、方向与配色正确。
- 至此 LVGL 界面这条线闭环：根因（旧点阵字库缺 38 字）→ 换 LVGL 8.3.11 → 字库扫源码生成 522 字 → 自写 wrap_cjk 中文折行 → 仿真验版式 → 真机烧录 → 真人目视确认。
- 后续改动只需记住 README / AGENT.md 里的两条：改上屏文案必须重跑 `tools/gen_lvgl_fonts.py`；改版式后发串口 `x` 自检。

## 2026-12-02 仓库化与主副本迁移
- 已发布 <https://github.com/rockets-cn/k10-offline>；主副本改为 `~/github/k10-offline`，Codex 旧目录保留但不再作为主开发位置。
- 该副本已做闭环验证：`./build.sh` 从零构建 → `app-flash` → 重启 → 串口 `t` 自检通过（ASR 4722ms / FAQ ram / TTS 28160 样点 / 播放 1629ms 未打断）；`scripts/sim_run.py` 在本目录也能跑（`sim/reloc.png`）。
- 依赖与路径已去硬编码：SDK 找 `deps/`（`get-assistant-deps.py --destination deps/lingasr-assistant-1.4.0-demo4-deps`）；串口脚本自动探测 `/dev/cu.usbmodem*`（实测会从 11201 变 11101），可用 `K10_PORT` 指定。

## 2026-12-02 文档：README 改复现向 + 新增 AGENT.md
- `tools/gen_lvgl_fonts.py` 之前没进库（只在工作区），README 却引用它 —— 别人 clone 下来根本生成不了字库。已随本次提交补上。
- 该脚本改成跨平台：字体源自动探测（Hiragino / PingFang / Noto CJK / msyh / simhei），支持 `--font` 与 `K10_FONT`，直接给 .ttf/.otf 时不再需要 fontTools；npx 缺失有明确提示。在本机重跑，字模正文与已提交版本逐字节一致（仅命令行注释里的缓存文件名不同）。
- README 重写成复现优先：三分钟复现 → 环境要求表 → 改东西怎么重跑 → 排错表 → 六步验收清单。
- 新增 `AGENT.md`：12 条硬约束（每条对应一个坑）、代码地图、命令、验收、禁区，给 AI 助手改这个仓库时先读。

## 2026-12-02 界面换 LVGL
- 起因：屏幕上的字有问题——旧的 1bpp 点阵只有 342 字，源码里 **38 个字**（依/赖/化/报/方/向/未/止/结/束/继/长/（）：；…）根本没字形，上屏是空洞；1bpp 也没有抗锯齿。
- 做法：把 LVGL 8.3.11 源码裁进 `components/lvgl`（去 demos/examples、只留 montserrat_14 与 label 等必需控件，3.6MB），`components/lv_conf.h` 配 16bit RGB565 + `LV_COLOR_16_SWAP=1` + esp_timer 计时 + `LV_USE_FONT_COMPRESSED=0`；新增 `main/k10_ui.c/.h` 做显示驱动与控件；`k10_lcd` 只留初始化和 `k10_lcd_blit`。
- 字库：`tools/gen_lvgl_fonts.py` 生成 24px/16px 4bpp `--no-compress`（压缩字体会静默不显示，这是 17b54783 记过的坑），字符集自动扫源码，现 522 字。
- 中文折行：LVGL 只按空格断行，会出「行首逗号」。`wrap_cjk()` 按像素宽度折行 + 行首禁则 + 英文词不劈开 + 超出补省略号；新增串口命令 `x` 做界面自检（不靠麦克风也能验版式）。
- 验收：仿真 `sim/lvgl9.png`、`sim/lvgl10.png`；真机烧录 1347616 字节 Hash verified，`ui_init=ESP_OK`，`t` 自检 ASR 4753ms → TTS 28160 样点 → 播放 1628ms 未打断。app 0x149020，分区余 49%。

## Last action
本轮加屏幕、修断续，仿真验完再上真机，均已通过：
- **语音断续已修**：TTS 合成 0.74× 实时，旧代码边合成边写 I2S 会 DMA 饿死。改成回调只累积到 PSRAM，`speak()` 返回后整段播（`k10_audio_play_guarded`，B 键可打断），DMA 提到 8×512。真机 67360 样本播 4095ms、47840 样本播 2865ms，用户确认连贯。
- **屏幕已亮**：新增 `k10_lcd.c/.h`（SPI2 硬件主机 + 手写 ILI9341 序列）+ `k10_font.h`（`tools/gen_font.py` 生成 342 字 24×24 + 95 ASCII 12×24，27KB）。MADCTL 实测 **0x88** 才正（0x48=180°、0xC8=左右镜像、0x08=上下镜像）。
- 真人验收：问「你的屏幕是多少？」→ FAQ display → 播报正确，屏幕排版正常。

## Next action
可选优化，非阻塞：
- 回答区固定 5 行、顶部对齐，短回答下半屏空；若要收紧，可按实际行数动态偏移（注意保持局部刷新）。
- 识别偶发不准（「你有没有天赋干」→ unknown），属 ASR 短句/远场不稳，暂无可调参数。
- 联网补充仍是空位（`reply.online_candidate` 已留标记，未接云）。

## 仿真方法（本轮建立）
```sh
/usr/bin/python3 scripts/sim_run.py --tag boot --exit-on "READY"          # 启动 + 截图
printf '5.0 serial t\n' > sim/selftest.script
/usr/bin/python3 scripts/sim_run.py --tag ui --script sim/selftest.script --exit-on "TTS PLAY"
```
- `--board unihiker-k10` 已建模 ILI9341 与 XL9535（`press btnA`），`--tft-png` 出截图、`--wav` 出音频。
- 已知限制：没有 ES7243 模型、`--mic-wav` 注入后 I2S RX 仍取不到帧 → **录音只能真机验**；仿真 TTS 合成 545ms，复现不了真机断续。
- `--serial` 在启动时注入，早于 ASR 创建 → 会得到 `LINGASR_INVALID_ARG`；定时注入用 `--script`。

## 已做的电平处理
- 板载麦克风比 TTS 原始电平低约 16dB。录音后按峰值归一到约 -4dBFS（上限 8 倍，`normalize_pcm`），再掐首尾静音（`trim_silence`）。
- 扬声器自放自录（命令 m/l）识别不准属测试手段局限，不能据此判定人工语音也不行。

## 调参点（有据可查）
- 屏幕方向：串口 `f` 循环 0x88→0xC8→0x48→0x08；改默认值在 `k10_lcd.c` 的 ILI_INIT `{0x36, 1, 0x88}`。
- 颜色偏红蓝：同一条 MADCTL 去掉/加上 0x08（BGR 位）。
- 字库缺字显示为 `?`：往 `tools/gen_font.py` 的 UI_TEXT 补词后重新生成（脚本也会自动扫三个 .c 的可见字符串）。
- 麦克风太小声：`normalize_pcm` 已自动补增益（上限 8 倍），真人语音实测只需 x2。
- 扬声器失真：`K10_SPK_DIV` 由 1 改 2。
- 回答前静默长：合成期无声音（1~2s），若要填，可在合成前放一段提示音。
- 识别太慢：ASR 固定 4s 窗口，4.7s 是下限；双核实测无提速，别在这上面花时间。

## Open threads
- XL9535（0x20）**不支持连续读自增**：读 input0/input1 必须分两次事务，否则 input1 会拿到 input0 的值，导致 A 键被判为常按。
- 两个任务同时刷屏会撞 `spi_device_polling_end` 的 cur_cs 断言（已用互斥锁解决）；也不能用 `spi_device_acquire_bus` 包 `spi_device_polling_transmit`。
- 录音循环必须在 I2S RX 无数据时超时退出（已加 1.5s stall 判据），否则帧数不增长会挂死。
- 真实麦克风在**右声道（ch=1）**：录音必须按语音段能量选声道。
- ASR 对容量单位「兆」回听仍写成「招/丈」，独立参考语音同错，不能改写错字凑通过。

## Do not
- 不再备份；不要把部分备份说成完整备份。
- 不要把内嵌自检或声学回环当成"用户语音问答已验收"。
- 不要抹掉 FAQ 安全边界、不要删回听失败检查。
- 原厂 AI 区域覆盖已获授权；不必再问。
