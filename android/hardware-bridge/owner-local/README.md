# G6 荣耀本机、自建验证入口

只为**用户本人、有权使用本地资产时**自建。不适用于分发，不上传 ChatGPT、
GitHub、网盘或公开渠道。这里保存的只是源代码及 SHA-256/长度，不含 APK、
native 二进制、恢复着色器、配置或视频。未连接、安装或运行在真实设备上。

## 最省操作的工作流

1. 在**自己的已授权开发机**上，用 `hdr210-gpu` 的 G6 原生提交
   `0d736ac6fd86656752bcc3ef04b70ae4f2c18f89`、NDK 27.3.13750724 和现有
   精确钉住的 SoftFloat 源码自建原生库。准备同一个本地 G6 合成 MP4、两个
   参考 JSON 和本地授权的 25 个着色器/配置输入；参考生成说明见
   `hdr210-gpu/tools/android-hw-codec/README.md`。必须命中固定 SHA，不能
   用相似结果替换。不带入离线解出的 `oracle.p010`。
2. 先运行 `--plan`，它只校验输入与编译 Java/D8，不做 APK、不复制素材。
   确认本地使用权限后，使用**自己掌控的本地签名**显式运行 `--build`。
   输出目录必须是新的；不填写或提交密码到脚本/仓库。可使用
   `apksigner` 安全的本地交互口令；脚本不需要接触账号。
3. 用手机**现有已允许的本地安装方式**安装自己的 APK。如系统现有策略
   不允许，不改开关、不绕过，停在本地编译验证即可。这个 APK 不是 AVD 版：
   独立包名、不可调试、带桌面入口；手机端不需要 ADB、`run-as`、开发者
   选项或广泛储存权限。授权资源随**本人本地构建**进入 APK，不经外部中转。
4. 打开「G6 本机验证」，按 **「开始厂商硬解验证」**。不会自动播放，也不读
   Intent 指令。App 在按键后把精确白名单复制到一次性的自身私有缓存，运行
   完清理，然后显示结果。本流程只试已观察到的 `c2.qti.hevc.decoder`。
   拍结果页即可，不要发 APK、资产或整机日志。

```bash
# Owner workstation, not a device. Prepare the pinned local SDK/JDK variables.
tools/android-render/build-linked.sh --window-hw arm64-v8a "$softfloat_checkout" \
  "$new_native_out" "$ANDROID_SDK_ROOT/ndk/27.3.13750724"
so="$new_native_out/arm64-v8a/libhdr210_g6.so"

# Run in this owner-local directory.
./build-owner.sh --plan "$so" "$generated_fixture_dir" "$local_stock_profile_dir" \
  "$local_sdr_window_dir" "$display_reference" "$new_plan_dir"

# Only if source provenance and local-use rights have been
# independently confirmed by the owner; output stays on the owner's devices.
HDR210_LOCAL_OWNER=LOCAL_RIGHTS_CONFIRMED ./build-owner.sh --build \
  "$so" "$generated_fixture_dir" "$local_stock_profile_dir" "$local_sdr_window_dir" \
  "$display_reference" "$new_private_output_dir" "$your_local_keystore" "$your_key_alias"
```

Only 28 fixed, SHA/length-checked bundle paths and one arm64 library enter the
locally signed archive. Extra source-directory files are never copied; extra or
missing archive/App asset entries fail. There is no network, broad storage
permission, FFmpeg fallback or raw/synthetic input. The user lane compiles a
log-only stub in place of the private lab Activity; the emulator harness and
its artifacts are separate.

`VENDOR_CODEC_SURFACE_PASS` only means this app verified the exact selected
vendor decoder, all three 1920×640 P010 frames, EOS and the corresponding
384×128 Vulkan SDR presentation against its independent reference. Any other
status is not a pass and there is no fallback. This is not a Sony/TV APK,
1080p or 4K throughput, display panel luminance, or PQ/HDR output acceptance.
