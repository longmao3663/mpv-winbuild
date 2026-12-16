# 自选片源 HDR210 实验预览

## 入口与范围

**映潮 HDR210 实验**是单独的安装包 `dev.hdr210.phone.preview`，不升级、不替换既有
`dev.hdr210.phone`。首页/播放中 →「播放实验室」→「03 自选片源 · HDR210 实验预览」。
首次可用版本测试目标是荣耀 ELI-AN00：Android 13+ ARM64、Qualcomm `c2.qti.hevc.decoder`、
Vulkan/WSI 能力和真实 P010 输出都必须通过检查。**默认未签名构建不含本地 native 引擎或保护资源。**
因此该入口只显示引擎缺失说明，不能用它试验画质或性能。普通播放器可用路径不依赖此引擎。

启用后的严格路径：本机系统 SAF 临时选取普通可随机读取的文件 → MediaExtractor 单视频轨、非 DRM、
HEVC Main10 4:2:0、BT.2020 / PQ / 限量范围、1920×1080 方形像素、无旋转 →
厂商 MediaCodec 无输出 Surface 的 P010 Image → 逐帧校验画面与时间戳 →
单 worker JNI epoch → HDR210（G8 M4）→ 384×216 SDR SurfaceView，显示区等比缩放。

- 实际解码顺序必须单调 23.976 或 24 fps：每帧间隔及相对二选一有理数的累计误差都检查。
  B 帧导致的压缩包 PTS 乱序不当作解码乱序。第一次提交用源文件名义时长，后续用实际 PTS 差。
- 约 12 秒以内的片头，静音、不跳转、无续播和实时保证。自然 MediaCodec EOS 与 12 秒主动停止明确区分。
  主动停止/离开时只结束自己的 epoch，不冒充解码 EOS；下一次从头创建新上下文，不共享运动历史。
- 输出不接入普通 Media3 的 Surface、音轨、字幕或播放时钟。失败不降位深、不自动切换，也不会启动外部
  G7/G8。可以显式选择「用系统播放器打开此文件」。此路线不支持 4K HDR、HLG、Dolby Vision、
  加密视频、在线流、非标准/缺失输入标签等；4K SDR 仍走原来的系统播放器。
- 状态里的“已提交”是 JNI 成功接收的数据，不是屏幕呈现回调、fps、面板 HDR 或画质证明。
- 日志与预览界面不输出文件路径、设备标识、字幕或原始异常，不保存测试文件，也不请求持久 URI 权限。

## 验证

```sh
gradle --offline --console=plain :phone:assembleRelease :phone:lintRelease
python3 phone/tests/verify-release.py
python3 phone/tests/preview/verify-policy.py
phone/tests/jvm/run.sh --offline
```

JVM 测试走真正的应用内入口，检查实验 Activity 非导出、无引擎时失败关闭、不触碰文件，
回归稳定播放页、历史和诊断出口；FFmpeg 自生视频验证 24/1 与 24000/1001 二者、带 B 帧、
合法 hvcC/Annex B、时序、P010 平面边界以及 8-bit/4:4:4/VFR/错误资产排除。
以上不能代替装备实际 P010 的真机端到端验收。

## 有单独授权后才进行的私有测试组装

默认构建没有组装任务，不会复制签名密钥、SMB 文件、保护资源或原生库。若另有用户授权及适用权限，
由本地操作者在**独立的私有构建副本**中准备以下文件，保持正常版本不变：

1. 核对匹配 Preview JNI 合约的 `libhdr210_preview.so` 为 ARM64，只含该路 5 个命名 JNI API，按经过
   审核的原生证据校验 SHA-256，确认 16 KiB 页面兼容。目标位置为
   `phone/src/main/jniLibs/arm64-v8a/libhdr210_preview.so`，不要放 G7 或基准测试 G8 的库。
2. 用 `phone/src/main/resources/META-INF/hdr210/preview-pins.tsv` 精确核对全部 25 个文件名、长度、
   SHA-256。放在该私有副本的 `phone/src/main/assets/owner-hdr210-preview/`；不放任何原片段、
   黄金见证、测试用视频、密钥或包。应用在输入格式通过后，还会为每个文件执行长度与 SHA-256 校验。
3. 无签名打包并确认实际包仅增加上述资产和库、入口仍非导出，再根据单独许可本地签名和安装；
   禁止把此类自用测试包当作商业发行。正常构建的 `verify-release.py` 会有意拒绝任何这类资产。
4. 首轮真机验收依次验证普通 4K SDR 不中断、用户自选短片 1080p HDR10 / 24 和 23.976
   两档真实解码到 EOS、较长影片在 12 秒停止、停止后新片重启、无 P010/非标准输入/旋转/离开时安全回收，
   最后再考虑音频、seek、同步、画质比对和性能。不要用固定 G8 基准或模拟器通过率来替代。
