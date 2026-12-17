# 自选片源 HDR210 实验预览

## 入口与范围

**映潮 G11 M2TS**是单独的安装包 `dev.hdr210.phone.preview.dual.g11m2ts`，不升级、不替换
既有系统播放器、`preview` 或 `preview.metrics`。首页/播放中 →「播放实验室」→「03 自选片源 · HDR210 实验预览」。
首次可用版本测试目标是荣耀 ELI-AN00：Android 13+ ARM64、Qualcomm `c2.qti.hevc.decoder`、
Vulkan/WSI 能力和真实 P010 输出都必须通过检查。**默认未签名构建不含本地 native 引擎或保护资源。**
因此该入口只显示引擎缺失说明，不能用它试验画质或性能。普通播放器可用路径不依赖此引擎。

启用后的严格路径：本机系统 SAF 临时选取普通可随机读取的文件 → MediaExtractor 单视频轨、非 DRM、
HEVC Main10 4:2:0、BT.2020 / PQ / 限量范围、1920×1080 方形像素、无旋转 →
厂商 MediaCodec 无输出 Surface 的 P010 Image → 逐帧校验画面与时间戳 →
单 worker JNI epoch → HDR210（G8 M4）→ 启动前所选的独立 384×216 SurfaceView，显示区等比缩放。
两种模式都以 1920×1080 处理，区别是屏幕端输出。

- 实际解码顺序必须单调 23.976 或 24 fps：每帧间隔及相对二选一有理数的累计误差都检查。
  B 帧导致的压缩包 PTS 乱序不当作解码乱序。第一次提交用源文件名义时长，后续用实际 PTS 差。
- 约 12 秒以内的片头，静音、不跳转、无续播和实时保证。自然 MediaCodec EOS 与 12 秒主动停止明确区分。
  主动停止/离开时只结束自己的 epoch，不冒充解码 EOS；下一次从头创建新上下文，不共享运动历史。
- HDR210 → SDR 不接入普通 Media3 的 Surface、音轨、字幕或播放时钟。失败不降位深、不自动切换，也不会启动外部
  G7/G8。可以显式选择「用系统播放器打开此文件」。此路线不支持 4K HDR、HLG、Dolby Vision、
  加密视频、在线流、非标准/缺失输入标签等；普通 4K SDR 与设备支持的 HDR 则走原来的系统播放器。
- 「HDR210 → HDR PQ」使用独立 10 位 Surface；400 nit 是测试 profile 的参考，不是面板实测。映射结果为
  BT.2020 显示相对线性 FP16，再转 ST 2084 一次。Android 当前模式（API34+）或该显示器（API33）需声明 HDR10，
  Vulkan 实际 Surface 需支持同一对 10 位 RGB 和 ST2084。创建、提交前后检查 producer dataspace。
  任何资格不足停止，不更改系统亮度、不发送静态元数据、不降到 SDR。可以手动选另一模式或系统播放器。
- 切换输出模式只能在旧会话退役后发生，会重建 Surface；输入 URI 可以复用，不保留映射历史。
  表面/显示模式变更自动停；返回前台从头重开。HDR 报告区分用户所选与合格的窗口提交，不借用 SDR 的反馈。
- 状态里的“已提交”是 JNI 成功接收的数据，不是屏幕呈现回调、fps、面板 HDR 或画质证明。
- 日志与预览界面不输出文件路径、设备标识、字幕或原始异常，不保存测试文件，也不请求持久 URI 权限。

## 验证

```sh
gradle --offline --console=plain :phone:assembleRelease :phone:lintRelease
python3 phone/tests/verify-release.py
python3 phone/tests/preview/verify-policy.py
phone/tests/preview/verify-telemetry.sh
phone/tests/jvm/run.sh --offline
```

JVM 测试走真正的应用内入口，检查实验 Activity 非导出、无引擎时失败关闭、不触碰文件，
回归稳定播放页、历史和诊断出口；FFmpeg 自生视频验证 24/1 与 24000/1001 二者、带 B 帧、
合法 hvcC/Annex B、时序、P010 平面边界以及 8-bit/4:4:4/VFR/错误资产排除。
以上不能代替装备实际 P010 的真机端到端验收。

## 私有 SDK 归档约定（只读验证；不运行签名、安装或分享）

干净构建默认仅含公开自生测试片和两个 SHA-256 清单，没有算法文件或 native 库。
合成非 DRM 证据见 G8 本地 checkout；原始图、私有资源和运行库不能随源码提交或商业外发。
若另获具名本地组装许可，只在隔离副本中准备以下严格路径，两套模式分别完整校验：

| 路径（相对 phone/src/main） | 源和约束 |
|---|---|
| assets/owner-hdr210-preview/ | preview-pins.tsv 精确 25 个文件；G8 M4 SDR 与现有 WSI，不复制候选副本的额外资产 |
| jniLibs/arm64-v8a/libhdr210_preview.so | G11 SK24 严格控制器实验版，8 个 JNI 入口（包括可选分段） |
| assets/owner-hdr210-pq-preview/ | pq-preview-pins.tsv 精确 25 个文件；FP16 linear-wide、linear identity、PQ WSI shader；排除未被实验图加载的原始 MOTION_30A6BEE4B57F965E.spv |
| jniLibs/arm64-v8a/libhdr210_hdrpreview.so | mpv-winbuild lab/android-pq-probe 4a8baec，映射图 cb113f8 / G8 260c7c7，按 android/pq-output/run-g8-local.sh 重现，6 个 JNI 入口 |

两个目录的运行时 pin 一定分开，应用逐个校验字节长度、SHA-256 并分开复制到私有临时缓存；不会去另一目录找可用模块。
新应用包名不覆盖先前版本，不用调试 keystore。Gradle 保留本地验收用原生库字节，构建前后可用下列只读校验：

    python3 phone/tests/verify-dual-inputs.py inputs PRIVATE_PHONE_SRC_MAIN NDK_LLVM_BIN
    python3 phone/tests/verify-dual-inputs.py archive PRIVATE_UNSIGNED_APK "$ANDROID_SDK_ROOT/build-tools/35.0.0"

验证 ABI、JNI、16 KiB LOAD/ZIP 对齐、两个资源清单、无签名和私有 Preview Activity。
干净构建的 verify-release.py 刻意拒绝这些私有文件，不能拿它验私有汇总包。
未签名归档不安装；如未来收到单独签名及设备验证许可，先测 Honor 普通 4K SDR，
再验证 SDR/PQ 双模式 1080p 样片、切换/前后台/失效窗口、无 HDR 支持时的拒绝，以及独立窗口证据。
真实面板、PQ/SDR 对比、校准、音频、持续速度及 Sony A80K（ARMv7）室内路线仍未通过。

## 怎样测性能

- 暂停只在已完成帧的边界生效，保留同一线程、Vulkan 会话与运动历史，不在图像暂存未提交时暂停。
  解码器可能先完成已在队列里的数据；暂停时不再喂包、取帧或提交，不主动丢帧。
  离开/切后台或 Surface 失效依旧取消；恢复前景后不会从不完整的历史继续。
- 用同一 1080p 片源、同一荣耀设备、同一应用路径及 384×216 输出先跑至少两次不暂停的预览；记录 Android
  热状态和版本。对比 G7，请选其同一字节的 288 帧合成 1080p24 Main10 片源，不要混合 23.976、不同图样、
  不同输出配置或 4K。G7 曾按 24p 截止时间安排提交，当前从头连续不限速；即使用同一片源，
  两者仍是不同界面/计时方法，不能仅凭 fps 差直接归因优化。
- 连续提交 fps = (已提交帧数−1) / (末次 nativeCommit 返回时刻 − 首次返回时刻)。首帧准备和 EOS/drain
  不进入分母；完整运行至少两次提交且未暂停才计算；暂停、失败、取消时不报可比较吞吐。
  真实用时与活动用时分别显示，包含准备/收尾，但真实用时额外包括已确认的暂停。媒体 PTS 只表示内容时间。
- Java P50/P95/P99 在成功的第 4 帧及以后计算，分解输入/输出等待、读/推送、P010 取帧暂存、
  JNI 提交和相邻提交活动时长。各项可能部分重叠，不能直接叠加。原生快照针对全部提交帧，分墙钟、
  线程 CPU、GPU 时间戳与 WSI；原生百分位是 0.25ms 量化上界。部分阶段少样本只报告覆盖数。
- 只有严格有序、每帧各有一次的 WSI 实际反馈可独立计算呈现 fps；旧库或不支持时标不可用，
  绝不拿提交 fps 填成实际呈现。PQ 路径只提供合格窗口提交，避免将 SDR 反馈填入 PQ。
  即使有反馈，也不等于面板物理刷新状态、亮度或 HDR 成像。
- 完成或停止后可保存本次 JSON；缺失值是 null。不含片名、时间戳原点、文件路径、设备标识、字幕、账号、
  端点或原始异常，不自动上传。转交时单独说明是否 12 秒上限、真片尾或中途停止。


## 1.3.1 · 荣耀实机初始化失败如何定位

已知 1.3.0 的 HDR_OUTPUT_UNSUPPORTED + setup/decode 时间为空表示
nativeStart 未通过，不能据此判定是首帧解码失败、DTM 慢或设备不支持 HDR10。
系统播放正常也不保证自定义 Vulkan 窗口支持对应格式。

修正 Android 合成兼容性：当实际 Surface 只报告 INHERIT 时使用该模式；
图样仍全像素 alpha=1。严格保留真实 10 位 RGB + BT.2020/PQ 格式对、producer
dataspace、图像格式、维护 fence 条件，失败不会切换 SDR。该修正经过
Android 15 模拟器真实交换链创建和 dataspace 检查，未验证荣耀上屏。

在「播放实验室」→「自选片源」→「HDR210 → HDR PQ」用相同 1080p HDR10 文件复测。
若仍失败，可点「查看并保存测试报告」，给出 hdr_output_diagnostic 段即可。
它区分实例/设备扩展、统一队列、HDR 映射图格式、Surface 格式对与合成能力、
交换链、dataspace 和提交等阶段，含必要的 VkResult/数值，不包括片名、路径、
设备标识或其他内容。显示器否决且未开始 JNI 时，页面直接显示 HDR10 闸门结果。
旧引擎未提供明细时不要把原有 cleanup=true 误当作原生启动清理确认。

### 可选 SDR 控制器分段

默认构建不采集四段额外数据，PQ 路径完全不参与。仅在已匹配有额外
JNI 接口的 SDR 原生库时，诊断构建可通过
`-Phdr210ControllerPhases=true` 请求每次 SDR 预览计时。旧库缺少接口
不影响播放。分享报告中的 `native.controller_phases_v1` 只包含曲线
草稿、阴影调整、场景统计和 LUT 定稿的墙钟/线程 CPU 分位值。未启用
时整个节点省略；原 v1 提交/呈现口径不变。比较优化前后必须使用
同样的配置，不能把额外计时开销当性能结果。

## 1.4.1-g11-m2ts · 独立本地候选

本机可并存 **映潮 G11 M2TS**（`dev.hdr210.phone.preview.dual.g11m2ts`）
与原 G11（`dev.hdr210.phone.preview.dual.g11`）、1.3（`dev.hdr210.phone.preview.dual`），不要求卸载旧包。普通播放新增 BDAV 兼容读取；
HDR210 的输入约束及 JNI Java 命名空间不变。普通干净构建仍无本地 SDK 资源或库。

本次本机汇总：

- **SDR**：SK24 / G11 `490475b` 开启两项已逐位验证的控制器改进（shadow
  不变量和精确 k/1023），使用原来的 25 个 SDR 资产；八个 JNI 入口包含
  原六项及两项可选分段诊断。该性能实验仅适用于 SDR。
- **PQ**：固定使用已验证的 PQ 初始化诊断库 `4a8baec` 与既有 25 个 PQ
  资源及六个 JNI 入口；不带 G11 或分段采样，也不把 PQ 中间图回归当真机
  WSI 证据。未加入任何近似算法或最终栅栏重叠原型。
- 此次本机未签候选开启 SDR 的可选 G10 四段探针；普通构建默认为关闭。
  用户不必发送任何原始片源或私有日志，便可从程序导出仅含数值的报告。

`phone/tests/prepare-g11-owner-unsigned.sh` 在全新隔离目录里分别做干净构建
和具名本地候选。严格比对两套 SHA、16 KiB 等级对齐、JNI、包名和权限。
流程停在未签归档，不接触签名、安装、共享或远程服务。
