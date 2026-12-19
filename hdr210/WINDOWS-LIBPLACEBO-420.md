# Windows x64：单独构建 libmpv 2.7 / libplacebo 7.420.0 SDK

这是 YU Player 的 **D3D11 应用 SDK**，不是独立 `mpv.exe`。它会从锁定版本重新编译 libplacebo、FFmpeg、HDR210 与 libmpv。默认 `build.ps1 -WithSdk`、Linux、独立播放器和 CI 的原版本锁不变。

## 输入

- Windows x64，Python 3.14+，Git，MinGW-w64 **UCRT x64**（GCC、G++、ar、objdump、NASM），本机 Meson/Ninja/CMake/CTest，MSYS2 的 `usr/bin/bash.exe` 和基础工具，VS x64 C++ 构建工具与 7-Zip。把 GCC/NASM、Git、Python、Meson、Ninja/CMake 加到 PowerShell 的 PATH。构建脚本只写指定输出/缓存目录，不安装系统软件。
- 从你有权访问的源码取得原样的 YU Player `windows-engine.lock.json`、对应的 HDR210 标签补丁及锁中两个准确提交的干净 Git 工作树。脚本校验补丁、提交、完整锁文件 SHA-256；不要自己修改 API 数字。主仓库不附带私有源码或补丁。
- 上游 libplacebo **7.420.0** 开发提交及五个子模块使用 [独立版本锁](libplacebo-420.lock.json)；FFmpeg **9.0.2**、基础 MSYS2 包锁 SHA-256 和额外工具包锁在 [Windows 配置](windows-sdk-420.lock.json)。默认自动拉取这两个公开项目；可用 `--libplacebo-source`/`--ffmpeg-source` 指向已经准备的同版本 Git 源码来省流量。
- 首次依赖缓存为空时需要网络。如果历史 MSYS2 包已下架，提供与 [旧版依赖锁](dependencies.lock.json) 匹配的本地 `--dependency-archive`，或把原始锁定包放到 `--cache` 下。构建时仍会验证所有包的 SHA-256，且不会提取旧版 FFmpeg 和 libplacebo。

## 构建

在本仓库根目录运行下例（按需替换路径，输出目录必须不存在且不要带空格）：

```powershell
$patchDir = 'D:/src/YUPlayer/third_party/hdr210_patches'
python -B -X utf8 hdr210/windows_sdk_420.py `
  --output D:/out/mpv-sdk-27-420 `
  --cache D:/out/hdr210-cache `
  --msys-bash C:/msys64/usr/bin/bash.exe `
  --engine-lock "$patchDir/windows-engine.lock.json" `
  --fly-label-patch "$patchDir/0001-vo-gpu-next-hdr210-show-labels-option.patch" `
  --mpv-source D:/src/mpv-src --hdr210-source D:/src/hdr210-gpu
```

完整重编会创建新的 UCRT 前缀；libplacebo 的 D3D11/Vulkan 能力用于 FFmpeg 和库构建，但本应用 SDK 后端是 D3D11。FFmpeg 的 frei0r 适配来自 MSYS2 的公开实现，补丁调整到 FFmpeg n9.0.2；`pathtools.c/h` 在构建时从固定 [MSYS2 源码提交](https://github.com/msys2/MINGW-packages/tree/37f57f81f7e5c0b277c8dd30560650489d926db1/mingw-w64-ffmpeg) 取得并校验。需要复用已经构好的同版本运行库时，可改用 `--prepared-prefix`，同时显式提供两个公开源码路径；这个快捷选项不会重新编译 libplacebo/FFmpeg，不要把它当作完整重编报告。

输出为 `mpv-dev-x86_64.7z`、校验文件及 `app-sdk/manifest.json`，日志在 `build.log` 和 `ffmpeg-*.log`。构建会核对 PE x64、三处直接依赖（libmpv、libmadvr、avfilter）都仅接受 `libplacebo-420.dll`，并从实际加载的库检验 API 2.7、FFmpeg/libplacebo 版本、Render 导出和 mpv 初始化。

将 YU Player 的 `FLYNARWHAL_LOCAL_LIBMPV_ARCHIVE` 指向新归档，然后在干净的应用工作树执行 `flutter pub get --enforce-lockfile`、`flutter build windows --release --no-pub`。若只复核 SDK，解压到空目录后可运行：

```powershell
python -B hdr210/dual_artifacts.py verify-sdk D:/out/SDK-extracted --engine-lock "$patchDir/windows-engine.lock.json"
```

不要将 .420 单独混进旧的 .387/2.6 包。公开仓库只提供构建配方，不发布这些私有引擎产物。
