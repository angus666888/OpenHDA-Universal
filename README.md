# OpenHDA-Universal

AI编写代码项目，人工辅助修复(绝大部分音频可感知错误由人工修复)。面向 macOS 26（x86_64）的纯 `IOAudioFamily` 单 kext 通用 HD Audio 驱动：零外部 kext 依赖、零系统分区修改、保留 SIP 与 `AppleUSBAudio`，支持 OpenCore EFI 直接注入，并附带一键 Codec 提取脚本与 AI Agent 辅助适配提示词。

---

## 为什么做 OpenHDA-Universal（核心优势）

1. **零静态依赖、零 Root Patch、完整保留 SIP 与 USB 音频**
   - 不依赖 Lilu / AppleALC，也不需要修改 `/System/Library/Extensions` 或关闭 SIP。
   - 通过运行时延迟动态绑定系统 `IOAudioFamily`，彻底避开 `BootKernelExtensions.kc` 与 `SystemKernelExtensions.kc` 的链接冲突，不影响 `AppleUSBAudio` 和外置 USB/雷电声卡。
2. **4 路独立音频引擎 + 真·同时双输出 / 双输入 + 原生热插拔**
   - `Internal Speakers`、`External Headphones`、`Internal Microphone`、`External Microphone` 各自拥有独立的 `IOAudioEngine` 与独立 HDA DMA Stream（`sd` / `tag`），支持同时双路播放与双路录音。
   - 遵循原生 `AppleHDA` 的 `'jack'` (`0x6A61636B`) `IOAudioToggleControl` 热插拔机制：耳机/外置麦仅在插入时动态挂载，拔出即彻底卸载，系统里不会残留 `0/0` 僵尸设备；支持 Realtek 3.5mm 二合一接口 TRS（纯耳机）与 TRRS（CTIA/OMTP 耳麦）自动识别。
3. **深度对齐 `AppleHDA` 的音频引擎软件层**
   - 内置 `MXCSR` 浮点防非规格化保护（`0x9FC0`）、DMA 写屏障（`sfence`）、消费即清零防 `mixBuf` 累积饱和爆音、FIFO 预取感知的回绕时间戳校正，以及 80 Hz 一阶高通/直流滤波（大幅降低笔记本内置麦底噪）。
4. **开箱通用 + 一键精准提取 + AI Agent 辅助适配**
   - **Layer-2 通用自动路由**：遇到未收录的 HDA 声卡时，驱动会自动扫描 `Pin Default (0xF1C)` 与连接矩阵枚举通路。
   - **一键提取工具 `Tools/codec2kext.py`**：将 Linux 导出的 `codec#0`（支持 `.txt` / 无后缀 / `.docx` / `.rtf` / `.json`）一条命令转成 C++ 静态配置与可编辑 JSON。
   - **内置 `helper-agentprompt.txt`**：可直接把该提示词和你的 `codec#0` / `ioreg` 日志丢给任意 AI Coding Agent，让它对照本仓库范本帮你完成精准适配和排错。

---

## 支持范围与明确边界

### 能直接支持或一键适配的范围
只要主板/笔记本走的是 **标准 Intel HD Audio 1.0 总线（PCI Class `0x0403`）**，包括 Intel PCH、AMD FCH/Azalia 控制器，搭配 **Realtek（ALC2xx/6xx/8xx/12xx）、Conexant、IDT/Tempo、VIA、Cirrus Logic** 等标准 HDA Codec：
- 驱动内置的通用路由（`HDACore::buildGenericProfile`）开机即可自动枚举并出声/录音；
- 遇到多路混音器拓扑偏差时，用 Linux 导出的 `codec#0` 跑一遍 `Tools/codec2kext.py` 即可一键生成静态配置。

### 当前明确不支持或需要额外补丁的 4 类情况
- **非 HDA 总线声卡**：较新轻薄本的 Intel SST/SOF（I2S / SoundWire / DMIC 直连 DSP）、AMD ACP PDM 阵列麦，以及 Creative 等非标准 HDA PCIe 独立声卡底层协议完全不同，本驱动无法驱动（USB/雷电声卡走系统自带 `AppleUSBAudio`，无需本驱动）。
- **带外部 Smart Amp 或私有 COEF/GPIO 的机型**：部分四扬声器本（I2C/SPI 外部功放）或特殊二合一耳麦口（例如本仓库范本 ALC257 需要 `Node 0x20` COEF 才能切换 CTIA/OMTP 并给外置麦供电），基础 HDA 链路能通，但需要在对应 JSON 的 `initVerbs` 中补充厂商私有初始化指令。
- **HDMI / DisplayPort 数字音频**：目前仅实现了模拟扬声器/耳机/内外置麦，尚未实现 HDMI/DP 数字音频输出与 ELD 解析。
- **macOS 跨大版本 ABI 依赖**：为了免去对 `IOAudioFamily` 的静态链接，`IOAudioBridge.hpp` 中的虚表槽位目前对齐 **macOS 26.7.1（`IOAudioFamily 740.1`）**；未来 macOS 大版本若改动 `IOAudioFamily` 虚表布局，需重新校对槽位偏移。

---

## 实机参考范本（Realtek ALC257 / Lenovo Y7000p-2020h）

本仓库完整收录了作者实机（Intel HDAS `8086:06c8` + Realtek ALC257 `0x10EC0257`，Subsys `0x17AA3875`）的三段式对照文件，供其他机型参考实现：

- 原始 Linux Codec Dump：[`examples/alc257_y7000p_2020h/codec#0.txt`](examples/alc257_y7000p_2020h/codec#0.txt)
- 提取出的可编辑配置：[`Tools/profiles/realtek_alc257_17aa3875.json`](Tools/profiles/realtek_alc257_17aa3875.json)
- 生成的 C++ 静态表：[`OpenHDA/Generated/CodecProfiles.inc`](OpenHDA/Generated/CodecProfiles.inc)

已实机验证通过的 4 条独立通路对照如下：

| 端点 | HDA 硬件通路 | DMA Stream / Tag | 关键配置 |
|---|---|---|---|
| **Internal Speakers** | `DAC 0x02` → `Pin 0x14` (`connIndex=0`) | `sd=7`, `tag=1` | `pinCtl=0x40`, `EAPD=true` |
| **External Headphones** | `DAC 0x03` → `Pin 0x21` (`connIndex=1`) | `sd=8`, `tag=3` | `pinCtl=0xC0`, `EAPD=true`, `unsolTag=0x01` |
| **Internal Microphone** | `Pin 0x12` → `Selector 0x24[0]` → `ADC 0x07[0]` | `sd=0`, `tag=2` | `pinCtl=0x20`, 80 Hz 高通去底噪 |
| **External Microphone** | `Pin 0x19` → `Mixer 0x23[1]` → `ADC 0x08[0]` | `sd=1`, `tag=4` | `pinCtl=0x24` (`VREF_80`), `Node 0x20` ComboJack COEF |

---

## 快速上手：3 步适配你的声卡

### 1. 导出你的 Codec Dump
在任意 Linux（Live USB 即可）中执行：

```bash
cat /proc/asound/card0/codec#0 > my_codec.txt
```

### 2. 一键生成配置（或交给 AI Agent 辅助）
- **一键脚本**（自动合并内置配置并更新 `OpenHDA/Generated/CodecProfiles.inc`）：
  ```bash
  python3 Tools/codec2kext.py my_codec.txt --export-json Tools/profiles --merge
  ```
- **AI Agent 辅助适配**：直接打开仓库根目录的 [`helper-agentprompt.txt`](helper-agentprompt.txt)，连同你的 `my_codec.txt` 一并交给 AI Coding Agent，它会按流程帮你核对通路、排查 `adcConnIndex` / `initVerbs` 与 `ioreg` 日志。

### 3. 编译与 OpenCore 注入
1. 用 Xcode 打开 `OpenHDA.xcodeproj`，选择 `OpenHDA` target（`x86_64`）编译生成 `OpenHDA.kext`。
2. 将 `OpenHDA.kext` 放入 `EFI/OC/Kexts` 并在 `config.plist -> Kernel -> Add` 启用（请禁用 `AppleALC` / `VoodooHDA` 以避免抢占设备）。
3. 重启后运行只读诊断命令确认各引擎状态：

```zsh
kextstat | grep -i openhda
ioreg -c IOAudioDevice -l | grep -E "OpenHDADiagJack|OpenHDADiagMic"
ioreg -r -c IOAudioEngine -l | grep -E "IOAudioEngineDescription|IOAudioEngineState|OpenHDADiag"
```

---

## 代码架构与启动参数

| 模块 | 职责 |
|---|---|
| `OpenHDA/HDARegs.hpp` | 纯 Intel HDA Rev 1.0a 寄存器、Verb 与格式编码定义（零 IOKit 依赖） |
| `OpenHDA/HDAOpenTransport.{hpp,cpp}` | PCI BAR0 MMIO、Intel TC0/No-Snoop 修复、CORB/RIRB、BDL-DMA 零拷贝环与 MSI/INTx 中断 |
| `OpenHDA/HDACore.{hpp,cpp}` | 静态配置查表（`Generated/CodecProfiles.inc`）+ 通用 `Pin Default` 自动路由 + Realtek ComboJack COEF 检测 |
| `OpenHDA/IOAudioBridge.{hpp,cpp}` | 零静态链接动态绑定 `IOAudioFamily 740.1` 的桥接层 |
| `OpenHDA/OpenHDAEngine.{hpp,cpp}` | 独立端点音频引擎（16/24-bit、44.1–192 kHz、软硬件增益、`clipOutputSamples` / `convertInputSamples`） |
| `OpenHDA/OpenHDADevice.{hpp,cpp}` | PCI Class `0x0403` 匹配、电源管理（D0/D3）与热插拔动态引擎启停 |

**常用 Boot-Args（免重编译调试）**
- `openhda_debug=1`：开启详细 `IOLog` 动词与路由日志
- `openhda_generic=1`：跳过静态配置，强制走通用 Pin Default 自动路由
- `openhda_noinput=1`：仅启用输出引擎（排查录音问题时使用）
