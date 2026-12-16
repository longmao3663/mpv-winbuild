# PQ Step Lab · Android 独立 PQ 输出探针

这是**自生成图样**，不是播放器、HDR210 算法、视频解码器或亮度计。
包名 `dev.hdr210.pqprobe`，与现有应用和测试结果隔离。无权限、无网络、无外部素材；
不改变系统 HDR 模式、屏幕亮度或现有播放器。手机/电视共用此诊断入口。
构建脚本只生成未签名归档，不能直接安装，不访问密钥或设备。

## 输出跟踪

1. 明确按下「仅 PQ」或「PQ + 元数据」才创建独立的 10 位 SurfaceView。
   检查当前屏幕 HDR10 类型；API 34+ 看当前模式，29–33 只能看整屏能力。
   即使屏幕缺少声明，也先报告可查询到的 Vulkan 窗口格式。
2. 检查 Android surface、VK_EXT_swapchain_colorspace、可呈现图形队列、
   VK_KHR_swapchain 和真实窗口返回的**同一对**格式/颜色空间：
   A2B10G10R10_UNORM_PACK32（64，低 10 位是 R）或
   A2R10G10B10_UNORM_PACK32（58，低 10 位是 B），且
   VK_COLOR_SPACE_HDR10_ST2084_EXT（1000104008）。
   不把某一行的 10 位与另一行的 PQ 拼接；不接受 8 位、HLG、SDR 或未指定格式。
3. 该诊断要求可复制目标及能按屏幕逻辑顺序摆放图样的交换链；
   每像素 alpha 为 1，平台若只支持 INHERIT 则遵循 Android 合成约定。
   WSI 建立后查 ANativeWindow_getBuffersDataSpace；必须已为
   ADATASPACE_BT2020_PQ（163971072，RGB full range），不自行补标签。
   提交前后再次检查。粗略能力不足、运行时获取不到证据、模式变化、窗口重建均停止；
   不把失败自动改成 SDR 后宣布 HDR 成功。STOP 只说明本条诊断路线没有通过。
4. CPU 产生**一个**小面积图样，通过 Vulkan staging 缓冲区复制到已获取的交换链图像；
   显式等待 GPU 上传栅栏后才调用 vkQueuePresentKHR。不是性能测试或逐帧方案。
   PRE/POST 出现不一致都不判成功；若 POST 才发现异常，提交可能已发生。
   停止、离开页面、显示器丢失或超时会销毁该窗口；可见图样约 8 秒。
5. 「仅 PQ」不调用 vkSetHdrMetadataEXT。「PQ + 元数据」必须同时有
   VK_EXT_hdr_metadata 和函数入口，缺失直接停止；在提交之前调用。此调用没有
   返回值，不表示电视收到或采用元数据。合成图样使用约定的 BT.2020/D65
   0–1000 nit 参考目标，按量化后各像素线性 MaxRGB 计算单帧 CLL/FALL，
   包括图样内的黑背景、不包括 Android 控件。**这些数不能复制给实际影片**。

### 图样

三行三列从左到右，单位为目标 nit，括号中为 10 位 PQ 码值：

| 左 | 中 | 右 |
|---|---|---|
| 0 (0) | 0.1 (64) | 1 (153) |
| 10 (307) | 100 (520) | 203 (594) |
| 400 (668) | 600 (712) | 1000 (769) |

下方另有三个通道识别块：RGB 码值 (520,307,153)、(153,520,307)、(307,153,520)。
色块以红、绿、蓝为主，不是满幅纯色。PQ 以 10000 nit 归一化，
不是除以图样峰值 1000，也不是有限范围 P010 的 64–940 码。
1000 nit 量化为 769 后理论反算约 998.932 nit，非面板实测。

### 怎样判读

- `PQ_PRESENT_SUBMITTED` 仅表示本次精确格式的交换链和窗口数据空间通过检查、
  图样上传成功且 Vulkan 返回提交成功。它不是逐帧呈现反馈、系统没有二次映射、
  面板进入 HDR 模式、峰值达标或算法正确的证明。
- 两种按钮应分开测试，记录返回码、三次 dataspace、屏幕模式变化、红绿蓝顺序、
  暗阶/亮阶是否合并及厂商 HDR 状态。普通截图不能证明实际 HDR；要定量结论，
  另用系统图层记录和实测仪器，并控制环境光、窗口面积、亮度限制与校准。
- 失败时回到已有播放器使用已验证的 SDR 路线或系统原生 HDR 播放。独立探针本身
  不生成任何替代影片或更改设置。
- 将来接入 HDR210 时只可从映射后的 BT.2020 线性结果进入。按实际标定目标把
  相对值换算为绝对 nit，再做一次 ST 2084；不能从 SDR 预览或已经编码的 PQ 重做。
  本探针不包含这条影片路径，也不复用图样静态元数据。

## 离线自测

从本目录运行，Linux x86_64、JDK 17、C11、Python 3、Vulkan loader 和开发头、
Android SDK 35 / Build Tools 35.0.0 / NDK 27.3.13750724：

```bash
source ../../../toolchain/env.sh
export VULKAN_INCLUDE_DIR="$HOME/code/mpv-madvr/.linux-build-cache/prefix/usr/include"
./test-host.sh
./build-local.sh
```

- CPU：UBSan；用 50 位 Decimal 反算半码边界，核对 0–10000 的 10001 个整数
  nit 与 0.1 nit；全部 1024 个编码回环；检查区域、透明度、元数据及 128 种准入组合。
- WSI：11 项桩测试复用实际 Android 交换链建立与提交函数，包含两个成功分支、
  缺元数据入口、未知/变化的数据空间、尺寸/方向异常、旧交换链等。桩不打入 APK。
- Linux Intel ADL-N：两种顺序各上传 321×187 图样；GPU 做最近邻格式变换到
  RGBA32F 再回读，每种 60027 像素的四通道均验证，交换 R/B 的反例每种命中
  660 个像素。这是**离屏**验证，不是 Android 窗口或面板验证。
- Android：API 29+，arm64-v8a、armeabi-v7a、x86_64 三个本地库，检查 JNI
  符号、16 KiB LOAD 和 zip 对齐、DEX、无权限及未签名归档。未签名、未安装、
  未连接实体手机或电视。先得到单独测试许可再进行设备验证。

## 依据

- [Android HDR 播放建议](https://developer.android.com/media/grow/hdr-playback)
- [Android 当前显示模式](https://developer.android.com/reference/android/view/Display.Mode#getSupportedHdrTypes())
- [Vulkan 色彩空间](https://docs.vulkan.org/refpages/latest/refpages/source/VkColorSpaceKHR.html)
- [Android WSI 对 PQ 的数据空间映射](https://android.googlesource.com/platform/frameworks/native/+/refs/heads/main/vulkan/libvulkan/swapchain.cpp)
- [Vulkan 静态元数据语义](https://docs.vulkan.org/refpages/latest/refpages/source/VkHdrMetadataEXT.html)
- [Vulkan 调用时机](https://docs.vulkan.org/refpages/latest/refpages/source/vkSetHdrMetadataEXT.html)
- [SMPTE ER 0997 MaxRGB/FALL](https://www.smpte.org/hubfs/er0997-2015.pdf)
