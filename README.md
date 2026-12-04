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
