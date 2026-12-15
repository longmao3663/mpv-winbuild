# HDR210 Android TV 就绪检查（T1）

无权限、无联网、无视频的独立 Android 诊断 App。检查 Sony A80K 或其他 Android TV
向第三方 App 宣告的能力。不会按机型猜测芯片、系统位数或硬解能力。

## 给电视使用者的说明（经本人同意后）

1. 先只下载调试 APK，核对提供的 SHA-256。ARM64 与 ARMv7 均包含在包内，
   系统只会选一种。最低 Android API 24；x86_64 额外供模拟器验证。
2. **只有本人明确同意安装后**，才在电视上从可信的本地来源安装。此包是私人调试
   诊断包，不是正式播放器。如果系统拦截，不必为了检查强行打开调试或改安全设置；
   可先停下并确认。无需 ADB、配对、网络或登录。
3. 打开「HDR210 就绪检查」，用遥控器确认键选「开始检查」。摘要完成后，可选
   「查看 JSON」「复制 JSON」或「保存 JSON」。保存仅在你主动选择系统文件位置时
   生效；若电视没有文件选择器，可查看摘要，或使用系统支持的剪贴板/分享方式。
   App 不会自行发送结果。要分享时只分享该 JSON，不需要整机日志。
4. 要移除，正常卸载该 App 即可。首次运行与本地导出都不会启动播放器或更改显示设置。

输出只包括公开的产品型号/SoC 标签、平台 ABI、当前 App 指针位数、系统宣告的显示/
HDR 类型、HEVC MediaCodec 描述符、Vulkan 能力以及临时探针 Surface 的查询结果。
不读串号、Android ID、MAC/IP、Wi‑Fi、账户、用户素材或媒体路径。

## 判读边界

- Main10 原生 Surface 候选和显式 P010 候选分开。API33 公开的 codec 颜色格式
  54、Main10 profile 与 exact query 都通过才给出 P010 候选，不执行解码或
  任一真实缓冲区读取。Surface 直出候选并不是 HDR210 自处理候选。
- Vulkan 读取装载器/物理设备、队列、格式及临时 Surface 支持；不建立逻辑设备或
  swapchain，不提交命令，不渲染，不导入 AHB。WSI 依当前固定验证路线严格要求
  EXT maintenance1 特性、同族 graphics/compute/present 和 sRGB 色彩空间对。
- 所有实际解码、P010 输出、AHB 导入、呈现、HDR 和 4K60 项固定标为
  not_tested。公开的显示模式/HDR capability 不等于面板测量或最终信号。

核对偏好的进一步路线时，先区分 advertised（仅能力宣告）、unsupported（该项未
通过查询）、unknown（未得到结果）和 not_tested（未实际运行验证）。

## 可重复构建和模拟器检查

本目录是 clean-room 探针，没有任何 HDR210 恢复着色器、视频、FFmpeg、SoftFloat
或其它算法资产。应用清单不请求任何权限。构建使用现有隔离 SDK API35、NDK r27d
和 JDK17，无下载。生成物和临时签名密钥放在外部目录。

```bash
source "$HOME/code/mpv-madvr/android-port/toolchain/env.sh"
out="$(mktemp -d)"
./build.sh "$out/build"
export ADB="$HDR210_ANDROID_TOOLCHAIN/stage/lab-adb"
./run-emulator.sh emulator-5580 "$out/build/HDR210-TV-Readiness-debug.apk" \
  "$out/report" tv negative
```

测试脚本仅操作已经启动且已确认为模拟器的目标，拒绝覆盖已有包，验证 D-pad
启动检查与进入 JSON，比较两次报告是否字节一致，退出时卸载自己的应用。不能对
实机运行该脚本。仅在本人单独授权时，才考虑实机运行；不以模拟器数据代替电视数据。

「阻断项」是可选的本机紧凑视图，不运行新查询，不改变 JSON 或原有判定。
它把固定离屏和 SDR Surface 的已知阻断分别列出：API/P4 实测与所需值、图像角色及
VkResult、队列、范围、格式/FIFO、合成 alpha 与 EXT maintenance1 特性。未查询的
条件单列为未知。SDR Surface 继承离屏阻断，同时单独显示 WSI 自身条件。
第一次看过结果后，不必为这个界面重新安装或重新采集。
