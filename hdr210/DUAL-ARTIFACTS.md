# HDR210 双产物：独立播放器与应用动态库

FlyNarwhal 调用的是 **libmpv Client/Render API 2.6**，不能用 `mpv.exe` /
`mpv` 顶替。两种产物用同一份 [引擎源码锁](engine-master.lock.json)，同一次
构建的 libmadvr 与相同的 libplacebo；两个独立 Meson 构建目录，不将
CLI 的 Lua/可执行文件混进 Linux 应用 SDK。

| 平台 | 独立播放器 | 应用开发与运行 |
| --- | --- | --- |
| Windows x64 | `mpv.exe`、`mpv.com`、Lua 5.2.4、便携配置。D3D11 是默认后端。 | `bin/libmpv-2.dll`、`bin/libmadvr.dll`、同套 libplacebo 及所需 DLL。C 头文件和 MinGW `.dll.a`、MSVC `.lib` 在 `include/`、`lib/`。Windows SDK 保留 Lua 5.2.4 支持，但不打包 CLI 配置，也不默认加载脚本。 |
| Linux x86-64 / Ubuntu 24.04 ABI | `bin/mpv`、`run-mpv.sh`、LuaJIT、HEAD 对应的 HDR210 菜单、独立 Vulkan 配置。 | `lib/libmpv.so.2`、`lib/libmadvr.so`、`lib/libplacebo.so.415`，C 头文件、相对路径 `mpv.pc` 和 `libmpv.so` 链接名。不含 cplayer 或 Lua。保留 OpenGL Render API 供 Flutter 纹理使用。 |

HDR210 SDK 和 libplacebo 必须作为**配对动态库**使用。Windows 的系统 DLL、
Linux 的 glibc / FFmpeg 6.1 / 音视频栈、Vulkan loader/ICD、显示协议及设备驱动
仍由各自目标系统提供。不要只把单个 DLL 或 .so 复制到不同 ABI、架构的
播放器目录。不要把两个平台的文件混装。

## Windows x64：一次构建两个包

准备 [Windows 工具与缓存](README.md#准备)，另需 7-Zip 和 x64 MSVC 工具（用于生成
`.lib`；内核仍由 UCRT64 MinGW 编译）。`-WithSdk` 使用新引擎锁，传统不带该
参数的 CLI 构建仍用原有 `sources.lock.json`，原菜单、重打包和既有工作流不变。
必须使用新输出目录；需要拉取时必须能访问锁定的源仓库。

```powershell
# 同一盘符运行，避免 Meson 的跨盘相对路径限制。
./hdr210/build.ps1 -WithSdk -FetchSources -RestoreDeps `
  -SourceRoot D:/code/engine-master -BuildRoot D:/code/out/dual-d3d11
# 使用已准备好的相同锁源码，不联网重新获取源代码：
./hdr210/build.ps1 -WithSdk -SourceRoot D:/code/engine-master `
  -Cache D:/code/deps/hdr210 -BuildRoot D:/code/out/dual-d3d11-02
```

默认得到 `hdr210-d3d11.zip` 和 `mpv-sdk-win-x64-d3d11.7z`。`-Backend vulkan`
可选且保留独立 CLI 的 Vulkan 路径。FlyNarwhal 目前依赖 Win32 HWND + D3D11，
其应用专用覆盖层要求可关闭引擎自绘标签，以免重复分屏标识。提供已固定哈希的
`0001-vo-gpu-next-hdr210-show-labels-option.patch` **仅**作用于应用 SDK 的隔离
源码副本，不修改主工作树或 CLI。这个项目的补丁不在本仓库重复分发：

```powershell
./hdr210/build.ps1 -WithSdk -SourceRoot D:/code/engine-master `
  -BuildRoot D:/code/out/dual-fly -FlyLabelPatch `
  D:/code/FlyNarwhal/third_party/hdr210_patches/0001-vo-gpu-next-hdr210-show-labels-option.patch
$env:FLYNARWHAL_LOCAL_LIBMPV_ARCHIVE = 'D:/code/out/dual-fly/mpv-dev-x86_64.7z'
# 在 FlyNarwhal x64 工作树重建；核对 CMake 只加载上面的私有本地包。
flutter build windows --release
```

SDK 工具验证 PE x64、`libmpv→libmadvr→libplacebo`、递归 DLL
依赖、实际模块加载路径、API 2.6、Render 导出与 Create/Initialize；
Fly 专用选项也经实际设置验证。可配置真实 HDR / SDR 片源的 CLI 仍用
已有 `-HdrClip` / `-SdrClip`。本机命令只生成文件，不上传 SDK 或私有二进制。

## Linux x86-64：一次构建两个包

用 **Ubuntu 24.04 ABI** 的 GCC/CMake/Meson/Ninja/Python 3.12、pkg-config、
patchelf、FFmpeg 6.1 开发库、LuaJIT、Vulkan 头、DXC、SPIR-V Tools，和同一份
Vulkan-enabled **libplacebo 7.415.0 / .415**。HDR210 需 VAAPI/DRM/X11 依赖，
Wayland CLI 默认需要 **1.23 以上**的 scanner/client/cursor 和所需 protocols，
可另设 `--wayland disabled`。先配置受信的依赖 `PATH`、`PKG_CONFIG_PATH`；
确认 `wayland-scanner --version` 和 libplacebo pkg-config 都指向选定的 SDK。
若使用非系统 sysroot，设置正确的 CFLAGS/LDFLAGS，确保编译器找得到 FFmpeg 等头文件
及链接名。`--libplacebo-sdk` 是含 `include/libplacebo` 和 `lib/libplacebo.so` 的 SDK
目录，多架构安装可用指向真实 include/lib 的本地独立视图。准备固定 CivetWeb
子项目（含上游 wrapper 的 `meson.build`），构建脚本不自动下载：

```bash
git -C /path/to/sources/mpv-src rev-parse HEAD
git -C /path/to/sources/hdr210-gpu rev-parse HEAD
(cd /path/to/sources/mpv-src && meson subprojects download cinema-civetweb)
python3 -B hdr210/build-linux.py \
  --source-root /path/to/sources --output "$PWD/out/linux-dual" \
  --libplacebo-sdk /path/to/placebo-sdk --libplacebo-license /path/to/libplacebo/LICENSE \
  --vulkan-headers /path/to/Vulkan-Headers/include \
  --dependency-notices /path/to/checked-runtime-notices \
  --clip /path/to/short-HDR10.mkv --jobs 4
```

可选 `--lua-include` 为非系统 LuaJIT 提供头路径。可重复传入
`--runtime-search-dir` 添加目标机器没有的指定运行库（如 LuaJIT、Wayland、
XPresent、libdisplay-info），不要把整个开发 sysroot 加入；最终验证会拦截开发机路径泄漏。两个包为
`mpv-hdr210-linux-x64-standalone.tar.gz` 和 `mpv-hdr210-linux-x64-app-sdk.tar.gz`，
都带 SHA-256 摘要。ELF 依赖通过相对 RPATH 搜索私有 GPU 依赖，并使用目标系统库。
`app-sdk/fly-perf-mpv.json` 是 FlyNarwhal Linux 的 SDK 清单，应用打包脚本设置
`FLY_MPV_PROFILE=hdr2-master` 并传入提取后的 `app-sdk`（其 `--sdk` 用法不变）。
一般 C/C++ 消费者可用 `PKG_CONFIG_PATH=<app-sdk>/lib/pkgconfig` 和
`pkg-config --cflags --libs mpv`；应用部署时仍应按其安装结构选择正确的动态库路径。
Linux Flutter 当前 Render API / OpenGL 纹理不是独立 mpv 的 Vulkan 呈现路径，
不等于应用内已启用 HDR210 增强、分屏或实体 HDR 输出。

## 门槛和回退

- `manifest.json` 与归档摘要记录完整引擎提交、后端、模式、工具与文件哈希；
  `app-sdk/manifest.json` 与独立播放器分开。Windows Fly patch 有单独哈希。
- 解包后，目标系统执行 `python -B hdr210/dual_artifacts.py verify-sdk /path/to/app-sdk`
  核对库来源、符号和初始化。可以用随构建器提供的 `sdk-client-smoke.c` 从 SDK
  头和 import library / `mpv.pc` 直接编译独立 C 客户端。这些检查不等于
  画质、实时性能或实体 HDR 验证。
- Windows D3D11/Vulkan 与 Linux Vulkan 的构建保留 SDK CTest。Linux 默认
  P3/P4，并验证两个包的 libmadvr 字节一致。实体 HDR、Windows ARM64、
  Linux ARM64、Android 和实时 4K30 不在本轮的验收项。
- 保持旧发布包与现装版本不动；老包继续使用它自己的完整库集合。未明确商用许可和
  运行库版权材料前，包只作本地验证，不上传公开仓库、Actions 或 Release。

For the optional Windows 7.420.0 source checkout, see [Windows libplacebo 7.420.0](WINDOWS-LIBPLACEBO-420.md).
