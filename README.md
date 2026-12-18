# OpenHDA-Universal

面向 macOS 26（x86_64）的纯 `IOAudioFamily` 单 kext 通用 HD Audio 驱动：零外部 kext 依赖、零系统分区修改、完整保留 SIP 与 `AppleUSBAudio`，内置 Intel HDA 1.0 规范免配置自动路由，同时支持 AppleALC 参考配置导入与 Linux `codec#0` 一键提取定制。

> [!TIP]
> **官方附属音效驱动 — [OpenDolby](https://github.com/angus666888/OpenDolby)**
>
> 本项目提供专属配套的内核级 DSP 音效驱动 **`OpenDolby.kext`** 与原生 SwiftUI 控制应用 **`OpenDolbyApp`**。通过 `OpenHDA` 预留的零开销 `OpenHDADspHook` 接口直接挂载，可在不破坏 SIP 的前提下为全局音频提供底层音效增强与均衡器调节。
>
> **获取地址**：[https://github.com/angus666888/OpenDolby](https://github.com/angus666888/OpenDolby)

---

## 核心优势（为什么选择 OpenHDA-Universal）

1. **零静态依赖、零 Root Patch、完整保留 SIP 与 USB 音频**
   - 无需 Lilu / AppleALC，也无需修改 `/System/Library/Extensions` 或关闭 SIP，支持 OpenCore EFI 直接注入。
   - 通过运行时延迟动态绑定系统 `IOAudioFamily`，彻底避开 `BootKernelExtensions.kc` 与 `SystemKernelExtensions.kc` 链接冲突，完全不影响 `AppleUSBAudio` 及外置 USB/雷电声卡。
2. **默认零配置开箱即用，且无破音/回环啸叫问题**
   - 默认内置配置表为空（`CodecProfiles.inc` 默认 `0` 条），开机自动按 **Intel HDA 1.0 规范**扫描 `Pin Default (0xF1C)` 与连接矩阵建立路由，无需配置即可出声。
   - 音频引擎采用固定 48 kHz 零重采样 DMA、`HDA_SD_CTL_SRST` 流复位与空闲静音清零，且默认不开启麦克风回环监听，从根源避免爆音、电流声与啸叫。
3. **真·同时双输出 / 双输入 + 原生热插拔**
   - `Internal Speakers`、`External Headphones`、`Internal Microphone`、`External Microphone` 各自拥有独立的 `IOAudioEngine` 与 HDA DMA Stream，支持双路同时播放与录音。
   - 遵循原生 `AppleHDA` 的 `'jack'` (`0x6A61636B`) 热插拔机制，支持 Realtek 3.5mm 二合一接口 TRS / TRRS（CTIA/OMTP）自动识别。
4. **双轨制配置扩展 + `OpenDolby` DSP 挂钩**
   - 既支持转换导入 **AppleALC** 现成参考项（按 `LayoutID` 索引并继承注释），也支持从 **Linux `codec#0`** 自动提取与手工微调；并预留零开销 `OpenHDADspHook` 接口，可直接挂载附属驱动 [OpenDolby](https://github.com/angus666888/OpenDolby)（`OpenDolby.kext`）。

---

## 三种配置与适配方法

> [!NOTE]
> 默认状态下仓库和编译产物中**不包含**任何预置厂商配置（`Tools/profiles/` 为空，`OpenHDA/Generated/CodecProfiles.inc` 仅保留一段 `#if 0` 注释掉的参考写法）。你可以按需选择以下任意一条路线。

### 方法一：默认免配置自动扫描（开箱即用）

无需准备任何配置文件，直接用 Xcode 编译 `OpenHDA.xcodeproj` 并注入 OpenCore 即可：

- 当 `CodecProfiles.inc` 为空时，驱动自动调用 `HDACore::buildGenericProfile()`，基于自研 **4 跳最短路径 BFS** 扫描硬件 `AFG` 节点下的 `Pin Default (0xF1C)`、`PinCap` 模拟/数字能力位与连接列表（自动穿透多层 `Mixer/Selector` 并配置选择器），自动匹配扬声器、耳机和内外置麦克风；
- 如果你后续编译进了多套静态配置，但想临时绕过它们测试纯自动扫描，可在 OpenCore `boot-args` 中加入 `openhda_generic=1`。

### 方法二：导入 AppleALC 参考配置（按 `LayoutID` 索引，继承注释）

本仓库不包含 AppleALC 的专有布局文件，但提供了 `Tools/applealc2openhda.py`（纯 Python 3 标准库，无第三方依赖）供你本地转换：

1. **查看某个声卡在 AppleALC 中的可用 `LayoutID`**：
   ```bash
   python3 Tools/applealc2openhda.py --applealc /path/to/AppleALC/Resources --codec ALC257 --list
   ```
2. **导入单个布局或批量导入全部布局**（自动保留 `layoutId` 并继承 AppleALC 的 `Comment`）：
   ```bash
   # 导入单个 Layout（例如 ALC257 Layout 11）
   python3 Tools/applealc2openhda.py --applealc /path/to/AppleALC/Resources --codec ALC257 --layout 11 -o Tools/profiles/alc257_layout11.json

   # 或一次性批量转换 AppleALC 下全部 Codec 与 Layout 到 Tools/profiles/
   python3 Tools/applealc2openhda.py --applealc /path/to/AppleALC/Resources --all --out-dir Tools/profiles
   ```
3. **编译生效与指定 `alcid=`**：
   - Xcode 工程已内置 `Compile CodecProfiles.inc` 构建脚本，每次编译都会自动把 `Tools/profiles/*.json` 合并编译进 `OpenHDA/Generated/CodecProfiles.inc`。
   - 若同一 `CodecID` 导入了多套布局，在 OpenCore `boot-args` 中添加 `alcid=11` 即可按 `LayoutID` 精确激活对应配置。

### 方法三：Linux `codec#0` 自动提取与手工定制（`Tools/codec2kext.py`）

适合希望直接从本机硬件提取精确 `Amp` 步进、PCM 掩码并自行微调 4 路通路的用户：

1. 在任意 Linux（Live USB 即可）导出 Codec 转储文件（仓库 `examples/alc257_y7000p_2020h/codec#0.txt` 附有格式示例）：
   ```bash
   cat /proc/asound/card0/codec#0 > my_codec.txt
   ```
2. 运行一键提取并生成可编辑 JSON（支持 `.txt` / 无后缀 / `.docx` / `.rtf` / `.json`）：
   ```bash
   python3 Tools/codec2kext.py my_codec.txt --export-json Tools/profiles --merge
   ```
3. 也支持将 `helper-agentprompt.txt` 与你的 `my_codec.txt` / `ioreg` 日志一并交给 AI Coding Agent 辅助排查。

### DMA 复用与按可行链路动态创建（`dmaMode` / `openhda_dma`）

为了兼顾精简兼容与多口独立输出，驱动支持两种 DMA 分配策略（二选一）：

- **`all`（默认，全可行链路独立 DMA）**：配置表或自动扫描给出多少条有效链路，就创建多少条独立 DMA 与 `IOAudioEngine`——例如双输出+双输入创建 **4 条**，带光口 `output.spdif` 时自动扩展为 **5 条**，只有喇叭+内置麦时创建 **2 条**。
- **`mux2`（2 条 DMA 输入输出复用）**：仅占用 **1 条输出 DMA + 1 条输入 DMA**，插拔耳机/外置麦时在硬件层动态切换 `Pin/DAC/ADC` 路由，适合 DMA 通道紧张或希望精简设备列表的机器。
- **配置方式**：在 JSON 中设置 `"dmaMode": "mux2"` 或 `"all"`，或直接在 OpenCore `boot-args` 中传入 `openhda_dma=2`（强制 2 条复用）/ `openhda_dma=all`（按可行链路全创建）。

### 各路音频通路与参数定制说明（JSON / `CodecProfiles.inc`）

通过方法二或方法三生成 `Tools/profiles/*.json` 后，你可以按需微调以下 4 条独立通路与初始化指令，改完直接用 Xcode 重新编译即可自动合入驱动（也可对照 `OpenHDA/Generated/CodecProfiles.inc` 内 `#if 0` 注释里的完整结构）：

| 通路 / 字段 | 硬件链路 | 关键可定制字段 |
| :--- | :--- | :--- |
| **`output.speaker`**（内置扬声器） | `dacNid` → `pinNid` | `connIndex`（Pin 连接列表索引）、`pinCtl`（通常 `0x40` OUT）、`useEapd`（外放功放 EAPD 开关）、`amp`（音量步进） |
| **`output.headphone`**（外置耳机） | `dacNid` → `pinNid` | `connIndex`、`pinCtl`（通常 `0xC0` OUT+HP）、`useEapd`、`unsolTag`（插拔检测中断 tag，如 `0x01`，无硬件检测填 `0`） |
| **`input.internalMic`**（内置麦克风） | `pinNid` → `mixerNid` → `adcNid` | `connIndex`（Mixer/Selector 上对应 `pinNid` 的索引）、`adcConnIndex`（ADC 上对应 `mixerNid` 的索引）、`pinCtl`（通常 `0x20` IN） |
| **`input.externalMic`**（外置耳麦） | `pinNid` → `mixerNid` → `adcNid` | `connIndex`、`adcConnIndex`、`pinCtl`（通常 `0x24` IN+VREF80 给麦供电）、`unsolTag`（插拔检测 tag，如 `0x02`） |
| **`initVerbs`**（厂商私有指令） | 开机按顺序下发到 Codec | 每条格式 `{"nid": 0x20, "verb": 0x500, "param": 0x0045}`，用于写入 Realtek `COEF`、GPIO 功放使能或特殊静音开关 |

> **小提示**：若同一机型存在多个配置变体，建议把 `subsystemId` 设为 `0`（通配）并通过 `layoutId` 区分，再配合 `boot-args` 中的 `alcid=<N>` 切换。

---

## 编译、安装与补充说明

### 驱动目录结构（公共层 / HDA / SST 清晰隔离）

- `OpenHDA/Common/` — **公共音频层**：`IOAudioBridge`（运行时动态绑定 `IOAudioFamily`）、`OpenHDADevice`（PCI 启动、热插拔与 DMA 策略调度）、`OpenHDAEngine`（48 kHz DMA 引擎、音量/静音与 `OpenDolby` DSP 挂钩）。
- `OpenHDA/HDA/` — **Intel HDA 1.0 协议层**：`HDARegs`、`HDAOpenTransport`（BAR0 / CORB / RIRB / DMA 环）、`HDACore`（Codec 探测、自研 4 跳 BFS 自动路由、Realtek UAJ 与多路径切换）。
- `OpenHDA/SST/` — **Intel SST / cAVS 隔离层**：`IntelSST`（识别 `0x040100` / `0x040380`、遍历 `LLCH 0x14` 并清除 `PPCTL.GPROCEN` 解耦 DSP 为 Host-DMA 模式，以及纯 SOF 硬件诊断）。
- `OpenHDA/Generated/` — **编译期生成表**：`CodecProfiles.inc`（默认为空，由 Xcode 自动合并 `Tools/profiles/*.json` 生成）。
- `Tools/` — **配置工具链**：`applealc2openhda.py`（AppleALC 转换）与 `codec2kext.py`（Linux `codec#0` 提取与合并）。

### Intel SST 与 AMD 声卡适配说明（含唯一物理边界记录）

1. **Intel SST 绕开限制的实战方法（当主板仍有 HDA 模拟 Codec 时有效）**：
   - 许多 Windows 下显示为 “Intel SST” 的 10–13 代笔记本，主板上其实仍挂有 Realtek 等 HDA 模拟 Codec，只是 BIOS 把 PCI 控制器设为 `0x040100` / `0x040380`。
   - `OpenHDA/SST/` 会自动清除 `PPCTL.GPROCEN` 解耦 DSP 并切回 Host-DMA 模式；随后你只需按**方法二（AppleALC 导入）**或**方法三（Linux `codec#0` 提取）**补齐对应 Codec 配置，即可绕开 SST 限制直接出声。
2. **唯一无法通过提取 Codec 绕开的物理边界**：
   - 如果机身内部**完全没有 HDA 模拟 Codec**（扬声器或阵列麦全部走 I2S / SoundWire / PDM 直连 Xtensa DSP，Linux 下 `codec#0` 找不到任何模拟节点），则物理上不存在 HDA 链路与 `Verb`，必须依赖完整的 Intel SOF 固件加载器与 I2S/SoundWire 拓扑，**这是纯 HDA 架构唯一无法绕开的硬件边界**。
3. **AMD Ryzen / FCH 声卡支持（`OpenHDA/AMD/`）**：
   - `1022:15E3`（Ryzen HD Audio Controller）等模拟 HDA 控制器可直接通过默认扫描或 `codec#0` 提取驱动外放、耳机与外置麦；
   - 若笔记本同时带有 `1022:15E2`（AMD ACP 协处理器），其直连的内置 PDM 阵列麦同样不属于 HDA 总线，本驱动只接管 `1022:15E3` 上的 HDA 通路。

### 附属驱动与音效扩展：[OpenDolby](https://github.com/angus666888/OpenDolby)

- **内核级 DSP 挂钩**：`OpenHDA/Common/OpenHDADspHook.hpp` 提供了零开销的运行时 DSP 挂钩接口。未挂载 `OpenDolby.kext` 时仅执行一次原子空指针判断；挂载后自动适配当前启用的全部 DMA 通路（包括 `mux2` 复用下的耳机/外置麦切换），并自动对光口 `S/PDIF` 保持原声直通。
- **配套控制面板**：附属仓库同时包含原生 SwiftUI 应用 **`OpenDolbyApp`**，用于实时调节音效预设与均衡器参数。详细编译与安装方式请参阅 [OpenDolby 仓库](https://github.com/angus666888/OpenDolby)。

### 编译与 OpenCore 注入

1. 用 Xcode 打开 `OpenHDA.xcodeproj`，选择 `OpenHDA` target（`x86_64`）编译生成 `OpenHDA.kext`。
2. 将 `OpenHDA.kext` 放入 `EFI/OC/Kexts/` 并在 `config.plist -> Kernel -> Add` 启用（请禁用 `AppleALC` / `VoodooHDA` 以免抢占设备）。
3. 重启后可用只读命令检查加载状态：
   ```zsh
   kextstat | grep -i openhda
   ```

### 常用 `boot-args` 参数

- `alcid=<N>`：从已编译的多套配置中按 AppleALC `LayoutID` 索引匹配指定布局。
- `openhda_dma=2|all`：`2` 强制使用 2 条 DMA 输入输出复用；`all`（默认）按可行链路数全创建。
- `openhda_generic=1`：忽略已编译静态表，强制使用默认通用自动扫描。
- `openhda_uaj=0|1|2`：覆盖 Realtek 3.5mm 耳机孔模式（自动 / 强制 CTIA / 强制 OMTP）。
- `openhda_noinput=1`：禁用录音引擎（仅保留输出排错时使用）。
- `openhda_debug=1`：输出更详细的内核调试日志。

### 当前支持覆盖度与限制记录

- **已全面覆盖的控制器与 Codec**：
  - Intel PCH 标准 HDA（`8086`, `0x040300`）与 Intel cAVS/SST HDA 链路（`8086`, `0x040100` / `0x040380`）；
  - AMD Ryzen / FCH Azalia（`1022:15E3` / `1457` / `157A` / `780D`）与 ATI HDA（`1002`）；
  - 通用标准 HDA（VIA / SiS / 虚拟机 ICH6/ICH9 HDA）及 Realtek / Conexant / Senary / IDT / VIA / Cirrus Logic 模拟 + S/PDIF 光口 Codec；
  - 4 跳 BFS 自动扫描已覆盖数字/模拟 DAC 严格隔离、中间 `Audio Selector` 自动切换、台式机 `Line-Out` 回退与 `assoc=0xF` 外置麦回退。
- **当前明确限制（物理/系统边界）**：
  1. **纯无 HDA Codec 的数字总线**：Intel SOF/SST 纯 I2S / SoundWire / PDM-DMIC 机型、AMD ACP (`1022:15E2`) 直连 PDM 阵列麦、Creative PCIe 非标准独立声卡均无法通过 HDA 协议驱动（USB/雷电声卡由系统自带 `AppleUSBAudio` 负责）。
  2. **HDMI / DisplayPort 音频**：当前仅支持模拟 4 路与光口 `S/PDIF`，未实现显卡 HDMI/DP ELD 数字音频输出。
  3. **厂商私有外置功放 / 特殊 COEF**：若机型依赖 I2C/SPI 外部 Smart Amp 或特殊引脚供电（如部分四扬声器本），纯零配置自动扫描只能打通基础通路，需通过 AppleALC 导入或 `codec#0` 补充 `initVerbs`。
  4. **macOS ABI 对齐**：`IOAudioBridge.hpp` 虚表偏移对齐 macOS 26.7.1（`IOAudioFamily 740.1`），跨大版本升级系统后若 `IOAudioFamily` 变动需重新校对。

### 开源协议

本项目采用 **GPL-3.0** 协议开源；若你的本地仓库已包含 `LICENSE` 与 `NOTICE`，请保留根目录下的协议文件一并提交。
