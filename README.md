# OpenHDA-Universal
通用版本OpenHDA



能直接支持或一键适配的范围

只要主板/笔记本走的是 标准 Intel HD Audio 1.0 总线（PCI Class 0x0403），包括 Intel PCH、AMD FCH/Azalia 控制器，搭配 Realtek（ALC2xx/6xx/8xx/12xx）、Conexant、IDT/Tempo、VIA、Cirrus Logic 等标准 HDA Codec，驱动内置的通用路由（buildGenericProfile）开机即可自动枚举并出声/录音；如果遇到多路混音器拓扑偏差，用 Linux 导出的 codec#0 跑一遍 Tools/codec2kext.py 就能一键生成静态配置。

限制如下

非 HDA 总线声卡：近几年很多轻薄本改用 Intel SST/SOF（I2S / SoundWire / DMIC 直连 DSP）或 AMD ACP PDM 阵列麦，以及 Creative 等非标准 HDA PCIe 独立声卡，这类硬件底层协议完全不同，OpenHDA 无法驱动（USB/雷电声卡走系统自带 AppleUSBAudio，无需本驱动）。

带外部 Smart Amp 或私有 COEF/GPIO 的机型：部分四扬声器本（I2C/SPI 功放芯片）或特殊二合一耳麦口（就像你这台 ALC257 需要 Node 0x20 COEF 才能切换 CTIA/OMTP 并给外置麦供电），基础 HDA 链路能通，但需要在对应 JSON 的 initVerbs 里补充厂商私有初始化指令才能出声或识别耳麦。

HDMI / DisplayPort 音频：目前只实现了模拟扬声器/耳机/内外置麦，尚未实现 HDMI/DP 数字音频输出与 ELD 解析。

macOS 跨大版本 ABI 依赖：为了免去对 IOAudioFamily 的静态链接，当前虚表槽位是对齐 macOS 26.7.1（IOAudioFamily 740.1）的；如果未来 macOS 大版本改动了 IOAudioFamily 的类虚表布局，需要重新校对一次 IOAudioBridge.hpp 中的槽位偏移。
