# HDR210/G8 → Android PQ：独立输出尾段

这里接的是 **G8 HDR 映射结果**，不是灰阶截图或原生 HDR 旁路。
现有 SDR 与独立灰阶探针均不改。该目录有接到 Android WSI 的实验 JNI，
**尚未接入发布 App，没有 APK、签名、安装或真机证据**。

    G8 P010/BT.2020 + 原测量、运动、曲线
         ↓
    原 G8 Mode 1 → FP16 BT.2020 显示相对线性 FINAL
         ↓ 同设备、同队列、同 cmd 直接采样
    × 400 nit 试验参考 → 每通道 ST 2084 一次
         ↓
    10-bit full range RGB UNORM + HDR10_ST2084
         ↓
    原 G8 acquire / retirement → Android SurfaceView → 实机验收待做

- 400 nit 是锁定测试 **profile** 的参考，不等于面板亮度、输入 MaxCLL、
  当前场景估计峰值或动态曲线目标，不能只在末段随意换数。PQ 以 10000 nit
  归一化；不走 SDR 或第二次 PQ，不更改 DTM。校验格式、色域、profile、
  epoch、布局及 extent。
- FP16 片元读取的可见性由 G8 FINAL renderpass 的写入→片元读依赖保障。
  Android 交换链走 COLOR_ATTACHMENT，不 CPU 回读图像、不将 SDR 重打
  标签。1080p→384×216 仅同长宽比的像素中心 nearest 实验，不是量产缩放、
  全屏 4K 方案或性能目标。1080p 输出也跑过离屏验证。
- 实查同一 Surface 的**同一对** 10-bit RGB 格式＋PQ 空间且要求显示器
  声明 HDR10；API 34+ 用当下显示模式，旧 API 是整屏能力。在创建、提交前、
  提交后均确认 producer dataspace 是 Android RGB full-range BT.2020
  PQ；不自行补标签。返回错误、SUBOPTIMAL 或 display epoch 变化即停。
  Alpha always equals 1.0, and the graphics pass has no blending. Prefer OPAQUE,
  otherwise require the real Surface to advertise INHERIT (Android WindowManager
  governs composition). Do not change format, colorspace or evidence gates.
- 保持 G8 单 worker、严格帧序、acquire fence 和每图像退役 fence；需要
  Vulkan 1.2、swapchain_maintenance1 与 swapchain_colorspace。
  不能把退役 fence/提交计数当实际显示。日志区分尝试、合格提交和无显示反馈。
- **默认不发静态元数据**；源片 SEI、MaxCLL/FALL、灰阶探针 metadata
  均不能当映射后的统计。Android/OEM 可能进一步映射；信号或厂商 HDR 状态、
  普通截图均不能证明出屏亮度。需要单独验证设备 HDR 状态、码值、色调映射、
  生命周期、实际质量及持续帧率。

## 源代码与对接

- pq_output.[ch]：窗口查询、创建参数、epoch 证据和图形末段。不拥有
  VkDevice/VkQueue/Surface 或重设系统显示参数。
- pq.vert/pq.frag：自写 ST 2084 编码和 10-bit RGB 写入。NDK glslc、
  spirv-val 和运行时 SHA-256 精确 pin。
- project-g8.py：根据 G8 producer 260c7c7 和 mapped-graph cb113f8 仅
  创建新工程，不修改原始 checkout。保持 LINEAR_WIDE、FP16、400-nit
  profile 不变，工作图同一条 command 直出。
- g8/NativeHdrPreview.java：独立 JNI 接口、384×216 SurfaceView、
  Android Display 及 callback-generation 协议。不能直接覆写 SDR JNI。
  UI 必须保留 P010 preflight 与源 transfer/gamut/ROI 校验，使用新窗口
  及单 worker 运行 start/stage/commit/finish/stop。Display 变化、Surface
  变化或前后台切换要撤销当前 epoch，通知 worker 退役。失败后只能由调用者
  明确选择另建 SDR 或系统原生 HDR 窗口。

## 本地验收

    source ../../../toolchain/env.sh
    ./run-g8-local.sh G8_REPO MAPPER_REPO MAPPER_MIXED_PROOF_DIR PINNED_SOFTFLOAT \
        NDK27_3_PATH VULKAN_HEADERS NEW_OUTPUT_DIR

精确定位 mapped graph 已验证的自生成 3 帧（亮→合法黑→亮），对照
所有 FP16、3,072 LUT、TV2/运动和帧序，不把独立灰阶图当 G8。
Linux Intel ADL-N 两种不同的 10 位布局拆包等价；独立 float64
反算半码边界校验：

| 模式 | 两种格式的 RGB 通道总数 | 误差 | 错投 100 nit / 交换 R/B 的反例（单格式） |
|---|---:|---|---:|
| 1920×1080 | 37,324,800 | ≤ 1 码 | 11,697,657 / 8,282,771 |
| 384×216 | 1,492,992 | ≤ 1 码 | 467,976 / 331,304 |

全黑帧最大码 0，两亮帧最大码 668，仅编码量化结果。通过 WSI
准入、源格式、capability/extent 和故障 epoch 单元测试。Android
ARM64/x86_64 NDK API29 JNI 6 个入口、16 KiB LOAD 以及 Java/C
签名一致。**不是 Android ARMv7 映射输出验收**，索尼 A80K API31 的
32 位环境不能借用独立灰阶探针的 ABI 成绩。Android/Honor WSI、
面板、带音频文件播放、UI 切换和发布仍待专门验收。


## Startup diagnostics (2026-12-16)

1.3.0 set both setup and decode timing only **after** nativeStart returned.
A failed report with HDR_OUTPUT_UNSUPPORTED, zero submitted frames and both
fields null identifies the native startup umbrella code, not a frame rate or
an HDR210 tone-mapping fault. That code covered the Vulkan instance/selected
device, graph feature/allocation gates, exact Surface formats/caps, and initial
dataspace verification. The Java UI HDR declaration failure had its own
reason code; a race invalidating the epoch just before JNI still used -77.

AOSP [Android WSI capabilities](https://android.googlesource.com/platform/frameworks/native/+/58bca588b79f339a2ae26f4348b88ac93084e038/vulkan/libvulkan/swapchain.cpp#1051)
explicitly reports INHERIT only for window composition. Old PQ code rejected
that even if the exact packed 10-bit + PQ pair was available. Accept only
advertised OPAQUE or INHERIT now, with unchanged opaque pixel writes,
render-fence safety, capabilities and dataspace checks. Honor's own earlier
first failing gate was not observed, so a second gate may still block it.

The versioned nativeOutputDiagnostic snapshot identifies the exact failing
phase, optional VkResult, exact 10-bit/PQ pair count, selected alpha,
available capability masks, extent, producer dataspace pre/post, and whether
early native cleanup was confirmed. Instance extension mask bits 0..4 are
KHR_surface, KHR_android_surface, KHR_get_surface_capabilities2,
EXT_surface_maintenance1, EXT_swapchain_colorspace. Device mask bits 0..1
are KHR_swapchain, EXT_swapchain_maintenance1. Numeric fields not measured
are null in the app report. This wire contains no paths, raw GPU identity,
frame timestamps or internal epoch values.

On a dedicated booted x86_64 AVD, tests/query-avd.sh checks actual Android WSI
capability bits and swapchain creation on an offscreen SurfaceTexture, plus the real display-false
startup rejection via JNI without installing/signing anything. It cannot
demonstrate Android HDR output or physical brightness. Observed API35 test:
alpha mask 8; 67 pairs, one exact RGB10 + PQ pair; native swapchain accepted
VkFormat 64, colorspace 1000104008, alpha=8; ANativeWindow format=43 and
BT.2020/PQ dataspace 163971072. No queue present. The JNI display-false
case exported only the appropriate rejection stage and did not load assets.
