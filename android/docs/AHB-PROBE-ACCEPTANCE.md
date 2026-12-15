# Android Vulkan / AHardwareBuffer 探针合同

目的：证明指定的 Android 系统、设备和指定 Main10 decoder 的实际接入能力，不从 API 表或 AHB 句柄推断零拷贝。第一版只做短跑与诊断，不替代 HDR210 渲染。AVD 与物理设备结果文件要写 test_environment。禁止默认访问/注册电视。每个条件必须明确写 unknown、capability_only、tested、failed 或 unsupported；成功分三级。

## A. 查能力（不提交 HDR210）

1. Build.MODEL / manufacturer / SDK_INT / release / supported ABIs / 实际进程 ABI；ARM ABI 以真实设备提供为准。Display.HdrCapabilities、当前分辨率/刷新、默认 dataspace 存下来但不是物理输出验证。
2. 装载 Vulkan loader 成功与 instance/API/device/name/driver 枚举；记录 queue family 的 graphics/compute/transfer、timestampValidBits、设备在 AHB 测试中实际启用的 extension 和 feature。区分 supported 与 enabled。要看 maxComputeWorkGroupSize[3]、maxComputeWorkGroupInvocations、maxComputeSharedMemorySize、shaderStorageImageExtendedFormats、shaderFloat64、半精度和 subgroup、timeline/foreign ownership。单独记录已查询的 P010、R16_UNORM、RG16_UNORM、RGBA16F、RGBA16_UNORM、RGB10A2 使用筛选特性：sampled、storage、color_attachment、transfer 与 modifier/外部句柄导入；R32_UINT 全局/共享原子要求归实际 compute graph 检查。
3. 列 MediaCodecList 的非别名实际 HEVC decoder、Main10 支持、必要色彩格式、尺寸、性能点、硬件/软件/secure 信息（平台 API 不提供则未知）。图像 reader 的 PUBLIC P010 常量存在不能当实测；要用真实组件配置并逐帧验证输出。样片为生成的 10-bit HSV/阶梯、近黑、限幅、U/V 双向棋盘格、分辨率及 crop 边缘图，保留颜色 range/transfer/primaries、chroma siting 和 PTS 对照。

## B. 验证读写（不宣称厂商视频硬解）

1. 受控非保护的 RGBA AHB allocation/UNORM 目标导入：实现设备局部 importer，验证 acquire→GPU→release fence 和已知像素，建立同步和基础代码路径。
2. 受控 P010 AHB allocation：区分 alloc 成功和 AHB properties；预期 10-bit 样本量化有已知值，用实际格式/gamut range/stride/crop 验一阶码阶、亮度和 U/V。先证明读取结果，不把 allocation/import 成功计作 strict input。
3. 以 vkGetAndroidHardwareBufferPropertiesANDROID 记录 AHardwareBuffer_describe 的 w/h/layers/format/usage/stride（可知才记录）、allocationSize、电路内存类型掩码、VkFormat/externalFormat/formatFeatures、建议原色转换与 swizzle/chroma offset；按用途通过外部图像属性的 handle type 与 dedicated allocate 约束择 importer。VK_FORMAT_UNDEFINED + external format 走设备-specific immutable YCbCr sampler，仅可采样结果时标成 opaque/external，不假设分平面或严格。
4. 特别处理 P010 的 Vulkan VK_FORMAT_G10X6_B10X6R10X6_2PLANE_420_UNORM_3PACK16：其平面兼容格式的 10-bit 归一化可与原 R16_UNORM 视图观察到的 16-bit 比例不同。不强改格式/signal 标志；用阶梯验证按原图需要恢复的码值和缩放（受控 P010 参照基线），支持明确可寻址的 plane / 保真解包 routes 才计作 strict candidate。

## C. 验证设备实现（申请真机测试之前可在 AVD 上运行、标为 AVD）

1. 用 MediaCodec 选中的组件解析短段未加密 HEVC Main10；先解为系统 SurfaceView 记录 first frame/elapsed PTS，不读取私有表面，也不宣称可导入。再配置独立使用同组件的 reader Surface；检查 output MediaFormat 的 profile、颜色量化与动态 PTS，AHB 实际导出 FOURCC/format 仅 API 能返回时记录。
2. 使用 acquireNextImageAsync，不默认 drop；按 frame ordinal/PTS/generation 对应已提交任务；用 acquire sync_fd（-1 表示已就绪）或已证约定等待，临时 Vulkan binary-semaphore 同步 FD 导入成功转移 FD 所有权，再用输出 release sync_fd 在 AImage_deleteAsync 返还；所有错误分支拒绝结果且关闭 FD。跨 producer 的 queue ownership/外部使用参数实测，不凭单队列 assume。用超时、重配置、循环 seek、停止/Surface 生命周期反复检查，保持 maxImages 设置与有界背压。
3. 记录帧数（decoded/acquired/imported/rendered/visible/duplicates/dropped/fallback）、约束失败、显式 8-bit 降级、pixel oracle 差异。仅性能开关跑的 VO 不能当正确性通过。像素对照、计时、图像 dump 分开运行。最终只给 direct_verified / conversion_verified / opaque_only / unsupported，另设 gpu_copy and bytes / cpu_copy and bytes / format change observed / unknown，不用一个 zero_copy=true 布尔替代。

输出建议一个 JSON JSONL 文件：session_id、test_environment（host/AVD/physical）、build/pinned commits、media_fixture_hash、device/ABI/API/driver、requested/observed codec 与格式、external_import path、fence status、pts/crop/range/chroma 和基线/实际校验、failure_reason。若信息需要电视上的调试许可则停在权限前。模拟器通过不能对外标 A80K 已验。

补充：在 Android 10 及可用的目标 SDK/codec 场景，非 View Surface 显式禁止帧丢弃（MediaFormat.KEY_ALLOW_FRAME_DROP=0），同时对队列实测计数。MediaCodec releaseOutputBuffer 可以设置输出表面的自定义纳秒 timestamp；保留 presentationTimeUs、release timestamp、AImage buffer timestamp、ordinal、generation 分开，并以关联表追踪，不能仅以图像输出 timestamp 推断原始 PTS。Media3 的 VideoSink 之前可能先跳过 seek 的 decode-only 帧；预卷完整性独立报测，不能被普通 seek 播放恢复掩盖。
