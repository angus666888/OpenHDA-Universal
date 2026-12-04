# OpenHDA-Universal

面向 macOS 26（x86_64）的纯 `IOAudioFamily` 单 KEXT 通用 HD Audio 驱动。零外部依赖、零系统分区修改，完整保留 SIP 与 `AppleUSBAudio`。内置 Intel HDA 1.0 规范免配置自动路由，同时支持 AppleALC 配置导入与 Linux `codec#0` 一键提取定制。

**衍生项目（DSP 音效扩展）：** [OpenDolby](https://github.com/angus666888/OpenDolby.git)

---

## 核心特性

1. **零静态依赖与系统完整性保留**
   * 无需 `Lilu`、`AppleALC` 或修改 `/System/Library/Extensions`，无需关闭 SIP，支持通过 OpenCore EFI 直接注入。
   * 运行时延迟动态绑定系统 `IOAudioFamily`，规避 `BootKernelExtensions.kc` 与 `SystemKernelExtensions.kc` 链接冲突，完全不影响 `AppleUSBAudio` 及外置 USB / 雷电声卡。
2. **默认零配置开箱即用**
   * 默认内置配置表为空（`CodecProfiles.inc` 默认为 `0` 条），开机自动按 **Intel HDA 1.0 规范**扫描 `Pin Default (0xF1C)` 与连接矩阵并建立路由。
   * 音频引擎采用固定 48 kHz 零重采样 DMA、`HDA_SD_CTL_SRST` 流复位与空闲静音清零，且默认关闭麦克风回环监听，从根源避免爆音、底噪与啸叫。
3. **独立双输出 / 双输入与原生热插拔**
   * `Internal Speakers`、`External Headphones`、`Internal Microphone`、`External Microphone` 各自拥有独立的 `IOAudioEngine` 与 HDA DMA Stream，支持双路并发播放与录音。
   * 遵循原生 `AppleHDA` 的 `'jack'` (`0x6A61636B`) 热插拔机制，支持 Realtek 3.5mm 二合一接口 TRS / TRRS（CTIA / OMTP）自动识别。
4. **双轨制配置扩展与 DSP 挂钩**
   * 支持转换导入 AppleALC 现成配置（保留 `LayoutID` 与注释），也支持从 Linux `codec#0` 提取并手动微调。
   * 预留零开销 `OpenHDADspHook` 接口，可直接挂载 `OpenDolby.kext`。

---

## 配置与适配方法

> [!NOTE]
> 默认状态下，仓库与编译产物不包含任何预置厂商配置（`Tools/profiles/` 为空，`OpenHDA/Generated/CodecProfiles.inc` 仅保留 `#if 0` 示例结构）。可按需选择以下任意方案。

### 方法一：默认免配置自动扫描

无需准备配置文件，直接使用 Xcode 编译 `OpenHDA.xcodeproj` 并注入 OpenCore：

* 当 `CodecProfiles.inc` 为空时，驱动自动调用 `HDACore::buildGenericProfile()`，基于 4 跳最短路径 BFS 扫描硬件 `AFG` 节点下的 `Pin Default (0xF1C)`、`PinCap` 模拟/数字能力位与连接列表（自动穿透多层 `Mixer/Selector` 并配置选择器），匹配扬声器、耳机与内外置麦克风。
* 若已编译多套静态配置，需临时测试纯自动扫描，可在 OpenCore `boot-args` 中添加 `openhda_generic=1`。

### 方法二：导入 AppleALC 参考配置

本仓库不包含 AppleALC 布局文件，但提供纯 Python 3 标准库工具 `Tools/applealc2openhda.py` 用于本地转换：

1. **查询指定声卡在 AppleALC 中的可用 `LayoutID`：**
   ```bash
   python3 Tools/applealc2openhda.py --applealc /path/to/AppleALC/Resources --codec ALC257 --list
   ```

2. **导出单个布局或批量导出全部布局**（自动保留 `layoutId` 并继承 `Comment`）：
   ```bash
   # 导入单个 Layout（例如 ALC257 Layout 11）
   python3 Tools/applealc2openhda.py --applealc /path/to/AppleALC/Resources --codec ALC257 --layout 11 -o Tools/profiles/alc257_layout11.json

   # 批量转换 AppleALC 下全部 Codec 与 Layout 至 Tools/profiles/
   python3 Tools/applealc2openhda.py --applealc /path/to/AppleALC/Resources --all --out-dir Tools/profiles
   ```

3. **编译并指定 `alcid=`：**
   * Xcode 工程已内置 `Compile CodecProfiles.inc` 构建脚本，编译时会自动将 `Tools/profiles/*.json` 合并生成至 `OpenHDA/Generated/CodecProfiles.inc`。
   * 若同一 `CodecID` 导入了多套布局，在 OpenCore `boot-args` 中添加 `alcid=11` 即可按 `LayoutID` 精确匹配。

### 方法三：Linux `codec#0` 提取与手工定制

适用于需要直接从本机硬件提取精确 `Amp` 步进、PCM 掩码并手动微调 4 路通路的场景：

1. 在 Linux（Live USB 即可）导出 Codec 转储文件（格式参考 `examples/alc257_y7000p_2020h/codec#0.txt`）：
   ```bash
   cat /proc/asound/card0/codec#0 > my_codec.txt
   ```

2. 运行 `Tools/codec2kext.py` 提取并生成可编辑 JSON（支持 `.txt` / 无后缀 / `.docx` / `.rtf` / `.json`）：
   ```bash
   python3 Tools/codec2kext.py my_codec.txt --export-json Tools/profiles --merge
   ```

3. 如需辅助排查，可将 `helper-agentprompt.txt` 与 `my_codec.txt`、`ioreg` 日志一并提交给 AI Coding Agent 分析。

---

## 高级配置

### DMA 分配策略（`dmaMode` / `openhda_dma`）

驱动支持两种 DMA 分配策略：

* **`all`（默认，按可行链路独立分配）**：根据配置表或自动扫描结果，为每条有效链路创建独立的 DMA 与 `IOAudioEngine`（例如双输出 + 双输入为 4 条，含光口 `output.spdif` 为 5 条，仅扬声器 + 内置麦为 2 条）。
* **`mux2`（2 条 DMA 复用）**：仅占用 1 条输出 DMA 与 1 条输入 DMA，插拔耳机或外置麦时在硬件层动态切换 `Pin/DAC/ADC` 路由，适合 DMA 通道受限或希望精简设备列表的机型。
* **配置方式**：在 JSON 中设置 `"dmaMode": "mux2"` 或 `"all"`，或在 OpenCore `boot-args` 中传入 `openhda_dma=2` / `openhda_dma=all`。

### 音频通路与 JSON 字段说明

通过方法二或方法三生成 `Tools/profiles/*.json` 后，可按需微调以下字段并重新编译（完整结构可对照 `OpenHDA/Generated/CodecProfiles.inc` 中的 `#if 0` 注释）：

| 通路 / 字段 | 硬件链路 | 关键可定制字段 |
| :--- | :--- | :--- |
| **`output.speaker`**（内置扬声器） | `dacNid` → `pinNid` | `connIndex`（Pin 连接索引）、`pinCtl`（通常 `0x40` OUT）、`useEapd`（功放 EAPD 开关）、`amp`（音量步进） |
| **`output.headphone`**（外置耳机） | `dacNid` → `pinNid` | `connIndex`、`pinCtl`（通常 `0xC0` OUT+HP）、`useEapd`、`unsolTag`（插拔检测中断 tag，如 `0x01`，无硬件检测填 `0`） |
| **`input.internalMic`**（内置麦克风） | `pinNid` → `mixerNid` → `adcNid` | `connIndex`（Mixer/Selector 对应 `pinNid` 索引）、`adcConnIndex`（ADC 对应 `mixerNid` 索引）、`pinCtl`（通常 `0x20` IN） |
| **`input.externalMic`**（外置耳麦） | `pinNid` → `mixerNid` → `adcNid` | `connIndex`、`adcConnIndex`、`pinCtl`（通常 `0x24` IN+VREF80）、`unsolTag`（插拔检测 tag，如 `0x02`） |
| **`initVerbs`**（厂商私有指令） | 开机按序下发至 Codec | 格式 `{"nid": 0x20, "verb": 0x500, "param": 0x0045}`，用于写入 Realtek `COEF`、GPIO 功放使能或静音开关 |

> [!NOTE]
> 若同一机型存在多个配置变体，建议将 `subsystemId` 设为 `0`（通配）并通过 `layoutId` 区分，再配合 `boot-args` 中的 `alcid=<N>` 切换。

---

## 架构与平台说明

### 目录结构

* `OpenHDA/Common/` — **公共音频层**：`IOAudioBridge`（运行时动态绑定 `IOAudioFamily`）、`OpenHDADevice`（PCI 启动、热插拔与 DMA 调度）、`OpenHDAEngine`（48 kHz DMA 引擎、音量/静音与 `OpenDolby` DSP 挂钩）。
* `OpenHDA/HDA/` — **Intel HDA 1.0 协议层**：`HDARegs`、`HDAOpenTransport`（BAR0 / CORB / RIRB / DMA 环）、`HDACore`（Codec 探测、4 跳 BFS 自动路由、Realtek UAJ 与多路径切换）。
* `OpenHDA/SST/` — **Intel SST / cAVS 隔离层**：`IntelSST`（识别 `0x040100` / `0x040380`、遍历 `LLCH 0x14` 并清除 `PPCTL.GPROCEN` 解耦 DSP 为 Host-DMA 模式，以及纯 SOF 硬件诊断）。
* `OpenHDA/Generated/` — **编译期生成表**：`CodecProfiles.inc`（默认为空，由 Xcode 自动合并 `Tools/profiles/*.json` 生成）。
* `Tools/` — **配置工具链**：`applealc2openhda.py`（AppleALC 转换）与 `codec2kext.py`（Linux `codec#0` 提取与合并）。

### Intel SST 与 AMD 平台适配

1. **Intel SST 绕过机制（主板保留 HDA 模拟 Codec 时有效）**
   * 部分 10–13 代笔记本在 Windows 下显示为 Intel SST，但主板仍挂载 Realtek 等 HDA 模拟 Codec，仅 BIOS 将 PCI 控制器设为 `0x040100` / `0x040380`。
   * `OpenHDA/SST/` 会自动清除 `PPCTL.GPROCEN` 解耦 DSP 并切回 Host-DMA 模式；随后按方法二或方法三补齐对应 Codec 配置即可正常发声。
2. **纯数字总线的物理边界**
   * 若设备内部完全没有 HDA 模拟 Codec（扬声器或阵列麦全部通过 I2S / SoundWire / PDM 直连 Xtensa DSP，Linux 下 `codec#0` 无任何模拟节点），则物理上不存在 HDA 链路与 `Verb`，必须依赖完整的 Intel SOF 固件加载器与对应拓扑，超出纯 HDA 驱动能力范围。
3. **AMD Ryzen / FCH 声卡支持（`OpenHDA/AMD/`）**
   * `1022:15E3`（Ryzen HD Audio Controller）等模拟 HDA 控制器可直接通过默认扫描或 `codec#0` 提取驱动外放、耳机与外置麦。
   * 若笔记本同时配备 `1022:15E2`（AMD ACP 协处理器），其直连的内置 PDM 阵列麦不属于 HDA 总线，本驱动仅接管 `1022:15E3` 上的 HDA 通路。

### 搭配 `OpenDolby.kext`

`OpenHDA/Common/OpenHDADspHook.hpp` 提供零开销运行时 DSP 挂钩接口：未挂载 `OpenDolby` 时仅执行一次原子空指针判断；挂载后自动适配当前启用的全部 DMA 通路（含 `mux2` 模式下的动态切换），并对光口 `S/PDIF` 保持原声直通。

---

## 编译、注入与调试

### 编译与 OpenCore 注入

1. 使用 Xcode 打开 `OpenHDA.xcodeproj`，选择 `OpenHDA` target（`x86_64`）编译生成 `OpenHDA.kext`。
2. 将 `OpenHDA.kext` 放入 `EFI/OC/Kexts/`，并在 `config.plist` → `Kernel` → `Add` 中启用（请禁用 `AppleALC` 与 `VoodooHDA` 以免冲突）。
3. 重启后运行以下命令验证加载状态：
   ```zsh
   kextstat | grep -i openhda
   ```

### 常用 `boot-args`

| 参数 | 说明 |
| :--- | :--- |
| `alcid=<N>` | 从已编译的多套配置中按 AppleALC `LayoutID` 匹配指定布局 |
| `openhda_dma=2\|all` | `2` 强制使用 2 条 DMA 复用；`all`（默认）按可行链路全创建 |
| `openhda_generic=1` | 忽略已编译静态配置表，强制使用默认自动扫描 |
| `openhda_uaj=0\|1\|2` | 覆盖 Realtek 3.5mm 耳机孔模式（`0` 自动 / `1` 强制 CTIA / `2` 强制 OMTP） |
| `openhda_noinput=1` | 禁用录音引擎（仅保留输出，用于排错） |
| `openhda_debug=1` | 输出详细内核调试日志 |

---

## 支持范围与已知限制

### 已覆盖的控制器与 Codec

* **Intel**：PCH 标准 HDA（`8086`, `0x040300`）与 cAVS/SST HDA 链路（`8086`, `0x040100` / `0x040380`）。
* **AMD / ATI**：Ryzen / FCH Azalia（`1022:15E3` / `1457` / `157A` / `780D`）与 ATI HDA（`1002`）。
* **通用与 Codec**：VIA / SiS / 虚拟机 ICH6 & ICH9 HDA；Realtek / Conexant / Senary / IDT / VIA / Cirrus Logic 模拟及 S/PDIF 光口 Codec。
* **自动路由**：4 跳 BFS 扫描已覆盖数字/模拟 DAC 隔离、中间 `Audio Selector` 自动切换、台式机 `Line-Out` 回退与 `assoc=0xF` 外置麦回退。

### 已知限制

1. **非 HDA 数字总线**：Intel SOF/SST 纯 I2S / SoundWire / PDM-DMIC 机型、AMD ACP（`1022:15E2`）直连 PDM 阵列麦、Creative PCIe 非标准独立声卡无法通过 HDA 协议驱动（USB / 雷电声卡由系统 `AppleUSBAudio` 接管）。
2. **HDMI / DisplayPort 音频**：当前仅支持模拟 4 路与光口 `S/PDIF`，未实现显卡 HDMI / DP ELD 数字音频输出。
3. **私有外置功放与特殊 COEF**：依赖 I2C / SPI 外部 Smart Amp 或特殊引脚供电的机型（如部分四扬声器笔记本），默认扫描仅能打通基础通路，需通过 AppleALC 导入或 `codec#0` 补充 `initVerbs`。
4. **macOS ABI 对齐**：`IOAudioBridge.hpp` 虚表偏移对齐 macOS 26.7.1（`IOAudioFamily 740.1`），跨大版本升级后若 `IOAudioFamily` 发生变动需重新校对。

---

## License

本项目采用 **GPL-3.0** 协议开源，详见根目录下的 `LICENSE` 与 `NOTICE` 文件。
