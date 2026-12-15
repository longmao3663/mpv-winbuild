# HDR210 Android / Sony A80K 开发决策

状态：Astra 6.3 方案基线；本页区分设计、实测、设备待验。引擎源码锚点是 hdr210-gpu f90113fb6b727c4ab49c826e92313326f3b11b86，集成参考 mpv-src 4eb69d2bd30bc28a5c15d75c87f0b876ac8322fa。独立 br_dev_android，不改变 br_dev_perf 和 Linux 构建依赖锁。

## 产品与一期范围

**HDR10 Main10 → 原 HDR210 Mode 1 逐帧动态映射 → 校准 SDR**。优先证明 1080p 正确与可靠，再测真实端 4K24/30/60。算法不改：同帧 TV2 统计、运动图、原运算顺序、时序状态、原曲线与 1024 LUT、色度及渲染。系统原生播放器、离线 LUT 和低分辨率只能作为明确标注的基线/试验，不得通过严格模式验收。路径不兼容必须报出 HDR210 未启用并提示选择系统播放；不隐式以系统算法替代。首片约束本地、无 DRM 的 HEVC HDR10 + AAC；不做编码/服务端转码、商用飞牛 APK 的逆向、流媒体保护链、插帧，DV/HLG/HDR10+/ICtCp 后续分别验。HDR 输出作为下一阶段显式产品档，不将 HDR→SDR 实测写作 HDR10 输出通过。

设备产品分场景：A80K 内装应用只渲染其面板；投影是可装 APK 的 Android 投影机，或独立 Android 盒子从 HDMI 接投影。不能把电视 eARC 当视频出接口。对于投影/映射较弱的电视，先基于实际目标亮度、gamma、gamut 校准，而非从电视规格推断峰值。A80K 是兼容性和对比参考，不承诺自研处理主观上必优于电视原有映射。

## A80K 硬件证据和探针

[Sony US XR-55A80K](https://www.sony.com/electronics/support/televisions-projectors-oled-tvs-android-/xr-55a80k/specifications)、[Sony 日本 XRJ-A80K](https://www.sony.jp/bravia/products/XRJ-A80K/spec.html) 均确认 Google TV/Android TV、4K OLED、支持 HDR10/HLG/DV；HDMI 120Hz 是接口接收能力，不是 App 的 DTM 吞吐。公开规格不决定实际固件 API、App ABI、SoC/GPU 执行能力或解码器可导出平面。真机时先记录型号/固件、ro.product.cpu.abilist、ro.build.version.sdk、Display.HdrCapabilities、MediaCodecList 的实际组件/硬软解/尺寸与 profile、实际 Vulkan 驱动/扩展/工作组/格式。arm64-v8a 优先，x86_64 给 AVD。仅当设备确认只露 32 位 ABI 再加 armeabi-v7a 及独立资源/性能门槛；不能说 ARMv8 芯片等于装得上 arm64 APK。

Android [ImageFormat.YCBCR_P010](https://developer.android.com/reference/android/graphics/ImageFormat#YCBCR_P010) 是 API 31 的公有常量，[HardwareBuffer.YCBCR_P010](https://developer.android.com/reference/android/hardware/HardwareBuffer#YCBCR_P010) 是 API 33 的公有常量；符号出现不等于该解码器能把可采样的 P010 导出给第三方。低 API 设备要避免静态调用高 API 新符号压垮整包。用 [Media3 SurfaceView](https://developer.android.com/media/media3/ui/surface) 在 A80K 分别试系统 SDR、HDR10、DV P5/P8.1（P8.1 回落仍可能只是 HDR10，不证明 DV），与自定义链的测试结果不得混写。

## 软件架构

手机和 TV 共用 Kotlin 接口及 **一套 JNI/NDK HDR210 内核**，分别提供触控/旋转/SAF 和 Leanback/遥控焦点/返回键；不同包 ID、同一版本和 ABI 标签。Sol 的阶段基线是 SDK/NDK/Gradle/AVD 与系统播放/诊断，不写 DTM。首个可跑的基线可以选本地小样并列出真实 renderer、媒体库和 HDR210 未启用的原因。严格功能的 JNI 核、验证数据合同归一，不复制两个 DTM 引擎。

**选定方案：**默认由 Media3 保持音视频时钟、demux、用户播放状态；系统播放走 SurfaceView。自定义试验先接 Media3 renderer 的 [VideoSink](https://developer.android.com/reference/androidx/media3/exoplayer/video/MediaCodecVideoRenderer.Builder)，以实测选定锁定版本、可配置 Input Surface、保留原始时间轴及 no-drop 语义；不满足则转专用 NDK MediaCodec+ImageReader 原型，做生产整合时只保留一套时钟和播放器。FFmpeg/mpv 用作公开解封装和兼容选项，界定是否替换时钟/容器层，不能与 Media3 双跑争资源。mpv 自带 androidvk 及 MediaCodec，但 [现有 ImageReader](https://github.com/longmao3663/mpv-src/blob/4eb69d2bd30bc28a5c15d75c87f0b876ac8322fa/video/out/hwdec/hwdec_aimagereader.c) 用 GL external RGB + acquireLatestImage，会丢历史帧；[HDR210 平台构建](https://github.com/longmao3663/mpv-src/blob/4eb69d2bd30bc28a5c15d75c87f0b876ac8322fa/meson.build#L339) 也没给 Android 放行。保留 Windows/Linux 原路径；为 Android 显式区别 __ANDROID__/__linux__、C/交叉工具链、依赖、loader 和平台格式。

**选定 GPU 数据链：**解码器→ImageReader→AHardwareBuffer（AHB）/acquire sync_file→具体 plane 格式的 Vulkan 图像→原预处理、统计与运动图→顺序 CPU 控制器→同帧 LUT→原 Mode 1 图像→SurfaceView/系统合成器。先做自控线性 P010 软件输入验证 shader，后做私有 decoder buffer。用 [AImageReader_acquireNextImageAsync/AImage_deleteAsync](https://developer.android.com/ndk/reference/group/media) + release fence；帧以 ordinal、PTS、duration、generation 对齐；控制有限 buffer 数和解码背压。Seek/flush/暂停与重建 Surface 以代际区分和 drain，拒绝陈旧提交及资源复用后仍在读。回错必须贯穿 Vulkan 到 UI、ABI 功能探针不能把 GPU 空跑记成高 FPS。

- 按 [Vulkan AHB 规则](https://docs.vulkan.org/refpages/latest/refpages/source/VK_ANDROID_external_memory_android_hardware_buffer.html) 查询真实 VkFormat 或 externalFormat、采样/存储/色度/usage/内存属性、crop/stride/color aspects、queue family 与同步。支持标准 P010 plane 才保持现有色度链；packed 10-bit 仅当可保真解包时用；opaque external-format 常要求不可从独立原始 Y/UV 平面访问的 sampler Y′CbCr conversion，不能把厂商 RGB/8-bit 输出认作严格输入。同步文件按设备实际类型和外部 ownership 正确 import/export。汇报“一个 AHB handle”不代替隐式 copy/格式转换的排查。必须记录格式采样/附件/原子、shaderStorageImageExtendedFormats、FP16/FP64、workgroup、9376 B TV2 shared、timestamp 能力；TV2 P4 是 512、旧版 1024 invocation；仅缩线程组不改逻辑清空/归约不可验收。
- 首先出正常 BT.709 SDR，明确 range/gamma 及实际可见像素尺寸；再单独开发 BT.2020/PQ 的格式、[Android dataspace](https://developer.android.com/ndk/reference/group/a-native-window)、合成器识别、HDR 元数据、峰值和 HDMI/面板实测。A80K 物理模式指示不是亮度实测，应用请求/合成应用/物理信号三层要拆开。当前 Linux filter 对 Vulkan linear-output 的拒绝不能靠 RGBA64 修改标志绕过。

## CPU：保持算法和精度的实现合同

[Android NDK ABI](https://developer.android.com/ndk/guides/abis) 明确 Android arm64-v8a **和 x86_64** 的 long double 是 IEEE binary128，不是 Linux x86 的扩展 80 位；32 位 NDK 是 binary64。默认 NDK 不可能原样编过 x87 版，不能强改 bionic/powl ABI。保留 x86 原图为 oracle；建立 per-controller/thread 的精度、异常和舍入数据，在便携层明确 x87 PC24/53/64、RN-even、FSTP m64/m80、溢出和状态。CRT FSQRT 会查 sticky precision 并在特定模式回存 binary64；直接替换 sqrt/quad long double 不同。可评估 [SoftFloat 3e](https://www.jhauser.us/arithmetic/SoftFloat-3/doc/SoftFloat.html) extF80 的 32/64/80 精度选项（有效 24/53/64 位），但不能假定 CRT wrapper 或 libc fallback 等价。SSE2 pow 的正常正值图用同常量、原序 binary64，禁止 FMA/fast-math；只在确实进入未恢复原分支时使用已记录的 fallback 域。

已实现一份 HRP1 固定小端 replay：从同一代 raw TV2 293 words、raw 64×36 uint16、PTS/时长/ordinal/generation/门控重现归一化、动态状态推进、两个目标和 1024 LUT，不拿本机 struct 作为跨 ABI 序列。CPU Linux 对已有 IT68 七帧逐项相同。也已编译纯 C binary64 窄 shim，于 x86 和原 SSE2 做大样本位级验证；它不是整套控制器成功、Android 部署或 bionic 特殊值相同的证据。后续覆盖冷启动、长序列、黑场、字幕高光、切镜、读取连续证据、重复 PTS、播控、代际、seek/时序平滑和有限的 checkpoint 重建，先查最早不一致的 primitive。不用视觉近似标准替代目标/LUT 数值门槛。

## 开发、模拟器和发布门槛

| 阶段 | 通过条件 | 不推断 |
| --- | --- | --- |
| AVD 基线 | 两包安装和启动，系统解码小样，通过暂停/seek/遥控/旋转；记录 SDK、实际 decoder/Vulkan/显示性质。 | AVD 未跑 HDR210 图就不叫 HDR210；软件解码/Virtual display 不是 A80K。 |
| 可移植控制器 | 原始输入到 293 各项、运动 scalar、早/晚目标和 1024 LUT 在两 ABI 上逐项对照；记录所有错误和回退。 | 单叶通过不算全链。 |
| AVD 严格图 | 先用明确 10-bit 软件帧（避免厂商 surface 变量），真实启动 Vulkan、读取实际检测、输出关键阶段与正/负例；处理代际有序且显示有效结果。 | 不能据此判断真机 OEM 硬解、零拷贝、物理 HDR 或速度。 |
| ARM/A80K | 用户允许后做真机 API/ABI/decoder/图形探针；对同片测原生基线、严格 HDR210、稳定输出；先 1080p，再独立测试 4K24/30/60。 | 模拟器超过60 fps 或电视刷新60Hz并不代表完整60唯一帧。 |
| Release | 新分支固定版本；同一引擎的手机/TV 两包，写明支持 ABI/功能和回退，带验收、签名管理、SHA-256；单独审查开源依赖、原始资产及授权。 | 开发预览不冒充最终 Release；不提交原日志/媒体/敏感签名。 |

N100 IT68 实测不是 A80K 的 FPS。GPU 留 20% 余量门槛：4K24 33.33ms，4K60 13.33ms；整条路径须同片测 P50/95/99、掉帧/重复、首次出图、温度/频率、实际呈现并稳定至少30分钟。首轮分别对比硬解直出、同帧预生成 LUT 的真实输出链、完整在线图；只有仍有预算才冲 4K60。优先复用导入/descriptor、去额外裁切/平面复制；严格 motion 37×69 改固定偏移表与共享采样（次序/平局保持），两条16-tap缩放共享源不合并系数。P6 的 ADL-N UNORM16 舍入不可照搬，在目标驱动用真中间图/同像素 subpass A/B，对齐量化再优化全幅读写。P8 不更改同帧控制或历史前置。未经真机数据不报 FPS。

## 07｜运行时组件定案：VideoSink 能试，但不是完整 seek 实现

1. **AVD 系统基线：**单一 Media3 播放器 + SurfaceView。暂停继续、普通 seek、TV D-pad、手机旋转仅在已运行且有日志/截图时标通过；测试尚未启动或因工具链/AVD环境阻塞则逐项标未知，不能从任务配置猜通过。M0 允许用已知 SDR/H.264 + AAC；Media3 播 4K/HDR 素材仅作原生兼容性记录，不算严格 HDR 处理。
2. **严格阶段：**独立小模块 Vulkan/C 核先用合成 P010 图验算法，再接 Media3 的自定义 renderer 控制解码和播放时钟。因当前基线固定的 [Media3 1.6.1 renderer 实现](https://github.com/androidx/media/blob/1.6.1/libraries/exoplayer/src/main/java/androidx/media3/exoplayer/video/MediaCodecVideoRenderer.java#L1685-L1710) 会在 VideoSink 之前丢弃部分 decode-only 帧，**不使用 VideoSink 默认 seek 路径作为正式严格版**；VideoSink 可快速验证连续输入/消费。如果锁定的 Media3 renderer 钩子无法可靠保留预卷、隐藏帧顺序或恢复 checkpoint，严格路径就改为 NDK MediaCodec 适配、上层用一套 demux/时间轴，不靠重复解码或换上一帧 LUT。严格 seek 应处理必要预卷只抑制显示，复现与 x86 按相同重置策略的 PTS/阶段对拍；任何不连续都可观测。
3. **禁止自动丢分析输入：**对允许此设置的非 View 解码 Surface 使用 [KEY_ALLOW_FRAME_DROP=0](https://developer.android.com/reference/android/media/MediaFormat#KEY_ALLOW_FRAME_DROP)，并验证厂商确实遵守。保留播放器 PTS 和输出 Surface 缓冲时间戳分别映射的有界表，不等同 renderTimestampNs、AImage 时间戳、解码次序和播放时钟；重复 PTS 用 ordinal 区分，seek 用 generation。实时处理来不及时，不在 GPU/CPU 状态入队前静默丢帧；保持 DTM 历史或明确告知不支持所请求配置，并提供用户可选系统回退。
4. **发布形态：**pinned Gradle/Media3、APK 与依赖的 native库检查 [Android 16 KiB 页面兼容](https://developer.android.com/guide/practices/page-sizes)，区分 x86_64 AVD、ARM 真机、临时开发签名和正式签名；开发包不以厂家设备的认证 APK 命名。在 [Android 兼容媒体转码](https://developer.android.com/media/platform/transcoding) 可介入的 input URI 路径，应记录收到的实际 profile/transfer/range，不把系统先转成 SDR/8-bit 的文件计作原样 Main10 通过。
