# mpv-winbuild

## YU Player 双平台工作区

日常统一入口为工作区根目录的 `src/mpv-winbuild/build.py`。Windows x64 QA 已实现源码构建、应用集成与运行目录验证；请参考 [Windows QA 构建说明](hdr210/WINDOWS-WORKSPACE.md) 及 [双平台基线和问题台账](hdr210/BASELINE-TESTS-AND-ISSUES-zh.md)。下文旧 HDR210 单独构建与新工作区 QA 是不同流程，不能将旧缓存标记为当前源版本。

## HDR210 Windows x64 统一构建

在本仓库根目录用 **PowerShell 7** 运行 [hdr210/build.ps1](hdr210/build.ps1)。已有并列源码时直接运行 `.\hdr210\build.ps1`。仅检出本仓库时可用 `.\hdr210\build.ps1 -FetchSources -RestoreDeps` 从私有 Release 恢复依赖并构建。默认构建 D3D11 便携版。

### 本机需安装的工具

| 工具 | 本机验证版本 | 用途 |
| --- | --- | --- |
| PowerShell 7、Git for Windows | 7.6.9、2.56.0.windows.4 | 启动脚本，检出并核对源码 |
| x64 Python 3.14+（含 pip） | 3.14.2 | 用标准库解开 `.tar.zst`、运行回归及打包 |
| WinLibs MinGW-w64 x86_64 UCRT POSIX SEH | GCC 16.2.0、Binutils 2.47.20260726 | `gcc` 编译，`ar` 生成静态库，`windres` 编译资源，`objdump` 递归查找 DLL |
| CMake 3.20+、CTest、Ninja | CMake 4.4.3、Ninja 1.13.2 | 编译和测试 libmadvr，执行 mpv 编译 |
| Meson 1.3+ | 1.12.1 | 配置 mpv 及 CivetWeb |
| Windows x64 系统组件 | `System32\D3DCompiler_47.dll` | 两个构建目标都编译 D3D11 着色器。实播还需显卡驱动支持所选后端和片源硬解 |

新机器可按以下 [WinGet 软件包清单](https://github.com/microsoft/winget-pkgs/tree/master/manifests) 安装。WinGet 默认选择当前可用版本，表中记录的是已验证环境。

```powershell
winget install -e --id Microsoft.PowerShell
winget install -e --id Git.Git
winget install -e --id Python.Python.3.14
winget install -e --id BrechtSanders.WinLibs.POSIX.UCRT
```

安装后重新打开 PowerShell 7。确认 Python 的 `Scripts` 和 WinLibs 的 `mingw64\bin` 在 PATH 中。本机 WinLibs 已带 CMake、CTest 和 Ninja。缺少时分别运行 `winget install -e --id Kitware.CMake` 和 `python.exe -m pip install ninja`。

```powershell
python.exe -m pip install meson==1.12.1
Get-Command git,python.exe,gcc,ar,windres,objdump,cmake,ctest,ninja,meson | Select-Object Name,Source
python.exe --version
gcc -dumpmachine  # 应为 x86_64-w64-mingw32
Test-Path "$env:SystemRoot\System32\D3DCompiler_47.dll"
```

### 源码和构建命令

[源码锁](hdr210/sources.lock.json) 固定三个私有仓库的完整提交。`mpv-src` 提供播放器、滤镜和内嵌网页，`hdr210-gpu` 提供 libmadvr，`madvr-analysis` 提供回归测试及测试 DLL 源码。**无需 `madvr-analysis\tmp`**。首次拉取需用 Git Credential Manager 登录有读取权限的 GitHub 账号。

```powershell
# 在 mpv-winbuild 根目录执行，以下命令按需选择
# 三个源码仓库与 mpv-winbuild 并列时
.\hdr210\build.ps1

# 只有构建仓库时，按锁文件检出到 .cache\hdr210\sources，后续也沿用 -FetchSources
.\hdr210\build.ps1 -FetchSources

# Vulkan 版同时编入 D3D11 和 Vulkan，默认启用 Vulkan 硬解与呈现
.\hdr210\build.ps1 -FetchSources -Backend vulkan

# 自定义源码父目录、输出目录及可选实播片源，路径按本机修改
.\hdr210\build.ps1 -SourceRoot D:\code\madvr -BuildRoot out\release-01 -HdrClip D:\clips\hdr10.m2ts -SdrClip D:\clips\sdr.mkv

# 只更换菜单、Lua、预设或发行配置时，可复用上一条完整构建的二进制
.\hdr210\build.ps1 -RepackageFrom out\release-01 -Config modernz-zh -BuildRoot out\modernz-01
```

- 源码工作树必须干净且提交与锁文件一致。已有版本不匹配时用 `-SourceRoot D:\code\hdr210-clean -FetchSources` 指向新的空目录。`-FetchSources` 只补齐缺失仓库，不会覆盖本地修改。
- The staged and modernz-zh options are compatibility aliases for the same [canonical Chinese standalone policy](hdr210/standalone-player.profile.json). Repackage using the original backend; new binaries or SDK require a full build.
- 完整构建依次运行参数与运动回归、CMake 编译和安装 libmadvr SDK、CTest、Meson/Ninja 编译 mpv、收集 DLL、检查菜单和预设，并仅用系统 PATH 启动播放器。传入片源后另用隔离配置静音短播，检查 HDR 映射或 SDR 回退。D3D11 的 HDR 测试还覆盖关闭零拷贝。
- 每次使用新的输出目录，默认是 `out\<后端>-<UTC时间>\`。运行 `portable\mpv.exe`，分发 `hdr210-d3d11.zip` 或 `hdr210-vulkan.zip`。`build.log` 记录命令和测试，`manifest.json` 记录版本、SHA-256 和实播项目。

### 自动下载的安装包与 libplacebo 缓存

[packages.json](hdr210/packages.json) 锁定 130 个 [MSYS2 UCRT64 归档](https://repo.msys2.org/mingw/ucrt64/) 的文件名、版本、大小和 SHA-256，包含 FFmpeg 9.0.2-3、libass 0.17.5-1、**libplacebo 7.387.0-1**、pkgconf、shaderc、SPIR-V Tools、Vulkan Loader 及传递依赖。脚本解包到本地 SDK，无需另装 MSYS2。查看完整清单可运行

```powershell
Get-Content -Raw .\hdr210\packages.json | ConvertFrom-Json | Select-Object name,version,file,sha256
```

两个后端共用预编译的 libplacebo。**首次下载后保留归档和解包的 SDK，后续构建直接复用**。以下路径相对仓库根目录，`-Cache` 可替换默认的 `.cache\hdr210`。

| 内容 | 位置 |
| --- | --- |
| libplacebo 原始安装包 | `.cache\hdr210\packages\mingw-w64-ucrt-x86_64-libplacebo-7.387.0-1-any.pkg.tar.zst` |
| 头文件、导入库与 pkg-config 文件 | `.cache\hdr210\sdk\<缓存键>\` 下的 `include\libplacebo\`、`lib\libplacebo.dll.a`、`lib\pkgconfig\libplacebo.pc` |
| 运行库 | 同一 SDK 的 `bin\libplacebo-387.dll`，打包时复制到 `portable\` |
| 静态 Lua 和 Vulkan 额外输入 | `.cache\hdr210\` 下的 `lua-5.2.4.tar.gz`，Vulkan 另需 `dxc_2026_11_26.zip` 和 Vulkan Headers `1~1.4.363.0-1` 归档，哈希见源码锁 |
| 内嵌 CivetWeb | Meson 按 `mpv-src\subprojects\cinema-civetweb.wrap` 准备在 `mpv-src\subprojects\cinema-civetweb\` |

SDK 缓存键由 `packages.json` 和 `fetch_mpv_sdk.py` 的哈希生成。命中时直接使用已有 SDK。重建 SDK 时先使用本地归档，仅下载缺失文件，校验失败会停止。更新播放器版本不会自动升级 libplacebo。

### 从私有 Release 恢复依赖

[hdr210-gpu 私有 Release](https://github.com/longmao3663/hdr210-gpu/releases/tag/hdr210-deps-20261211-v1) 保存 `hdr210-deps.zip` 和逐文件校验清单 `manifest.json`。ZIP 共 134 项，包含 130 个 UCRT64 包、Lua、DXC、Vulkan Headers 和 CivetWeb 构建源码。Windows 工具链仍按上文安装，三个私有 Git 工作树 另行检出。

```powershell
# 新机器首次构建。检出锁定源码，并从私有 Release 恢复两个后端的依赖
.\hdr210\build.ps1 -FetchSources -RestoreDeps

# 仅下载并校验依赖，无需先检出其他仓库。可选 -Cache 指定缓存根目录
.\hdr210\build.ps1 -RestoreOnly -Cache D:\hdr210-cache

# 使用同一缓存编译 Vulkan 版，假定源码与构建仓库并列
.\hdr210\build.ps1 -Cache D:\hdr210-cache -Backend vulkan -RestoreDeps

# 已下载 ZIP 时本地恢复，不访问 Release。去掉 -RestoreOnly 可直接继续构建
.\hdr210\build.ps1 -DependencyArchive D:\backup\hdr210-deps.zip -RestoreOnly
```

- 下载需要对 `longmao3663/hdr210-gpu` 的 Contents 读取权限。脚本依次使用环境变量 `HDR210_READ_TOKEN`、`GH_TOKEN` 或 Git Credential Manager。`-FetchSources` 仍使用 Git 自身的凭据。不要把令牌写入仓库或命令行。
- `-RestoreDeps` 和 `-RestoreOnly` 校验全部缓存。完整命中时无需联网。缺失或损坏时下载整份 ZIP，按 [Release 锁](hdr210/dependencies.lock.json) 校验 SHA-256 和文件列表，再按 [安装包清单](hdr210/packages.json) 与 [源码锁](hdr210/sources.lock.json) 等逐件验证，只补齐或替换有问题的归档。已解包的 SDK 继续复用。恢复失败会停止，不会静默切换版本。
- 默认构建保持原行为，先复用 SDK 和缓存，缺包时访问上游。若上游已移除旧包，加 `-RestoreDeps`。离线构建先备好工具、Git 工作树和 ZIP，在并列源码下用 `-DependencyArchive`。缺少 CivetWeb 时自动从缓存恢复并应用 mpv 自带的 Meson 补丁。
- 本仓库公开，`.cache` 和 `out` 不入 Git。GitHub Actions 通过 `HDR210_READ_TOKEN` 从私有 Release 恢复，不向公共 Actions 缓存写入依赖。更多设置见 [HDR210 构建与 GitHub Actions](hdr210/README.md)。
- 随仓配置不含 ASSRT、TMDB 或弹弹play 的预填密钥。如需相关联网功能，可在个人 `portable_config/script-opts/sub-assrt.conf` 设置 `api_token`，在 `uosc_danmaku.conf` 设置经过 Base64 编码的 `tmdb_api_key`。如使用弹弹play 官方接口，可在同一文件填写自己的 `dandanplay_app_id` 和 `dandanplay_app_secret`。

## 上游常规 mpv 构建

[![GitHub Workflow Status](https://img.shields.io/github/actions/workflow/status/zhongfly/mpv-winbuild/mpv.yml?branch=main&cacheSeconds=1800)](https://github.com/zhongfly/mpv-winbuild/actions)
[![releases](https://img.shields.io/github/v/release/zhongfly/mpv-winbuild?cacheSeconds=1800)](https://github.com/zhongfly/mpv-winbuild/releases/latest)
[![downloads](https://img.shields.io/github/downloads/zhongfly/mpv-winbuild/total?cacheSeconds=1800)](https://github.com/zhongfly/mpv-winbuild/releases)

Use Github Action to build mpv for Windows with latest commit.

Based on <https://github.com/shinchiro/mpv-winbuild-cmake>.

## Auto-Builds

Checks the mpv repository every hour for updates. If there is an update and it is relevant to the windows build, it will automatically run the compilation and **release it on success**.

This repo only provides 64-bit version. If you need a 32-bit version, you can fork this repo and run `MPV` workflow by yourself.

> [!NOTE]
> `mpv-dev-xxxx.7z` is libmpv, including the `libmpv-2.dll` file.
>
> Some media players based on libmpv use `libmpv-2.dll` or `mpv-2.dll`.You can upgrade their libmpv by overwriting this dll.
>
> `mpv-dev-lgpl-xxxx.7z` is libmpv under LGPLv2.1+ license, which disables LGPLv2.1+ incompatible packages and statically links to ffmpeg under LGPLv3.
> 
> I'm not a lawyer and can't guarantee that I've disabled all LGPL-incompatible packages, use at your own risk.

### Release Retention Policy

-   The last 30 days of builds will be retained.

## Information about packages

same as [shinchiro](https://github.com/shinchiro/mpv-winbuild-cmake/blob/master/README.md#information-about-packages) [![](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgithub%2Fshinchiro%2Fmpv-winbuild-cmake&cacheSeconds=1800)](https://github.com/shinchiro/mpv-winbuild-cmake)

-   Git/Hg
    -   amf-headers [![amf-headers](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgithub%2FGPUOpen-LibrariesAndSDKs%2FAMF&cacheSeconds=1800)](https://github.com/GPUOpen-LibrariesAndSDKs/AMF/tree/master/amf/public/include)
    -   ANGLE [![ANGLE](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgithub%2Fgoogle%2Fangle%2Fmain&cacheSeconds=1800)](https://github.com/google/angle)
    -   aom [![aom](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgithub%2Fm-ab-s%2Faom&cacheSeconds=1800)](https://aomedia.googlesource.com/aom)
    -   avisynth-headers [![avisynth-headers](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgithub%2FAviSynth%2FAviSynthPlus&cacheSeconds=1800)](https://github.com/AviSynth/AviSynthPlus)
    -   bzip2 [![bzip2](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgitlab%2Fgitlab.com%2Fbzip2%2Fbzip2&cacheSeconds=1800)](https://gitlab.com/bzip2/bzip2)
    -   curl (with [c-ares](https://github.com/c-ares/c-ares), [libpsl](https://github.com/rockdaboot/libpsl), [nghttp2](https://github.com/nghttp2/nghttp2), [nghttp3](https://github.com/ngtcp2/nghttp3), [ngtcp2](https://github.com/ngtcp2/ngtcp2)) [![curl](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgithub%2Fcurl%2Fcurl&cacheSeconds=1800)](https://github.com/curl/curl)
    -   dav1d [![dav1d](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgitlab%2Fcode.videolan.org%2Fvideolan%2Fdav1d&cacheSeconds=1800)](https://code.videolan.org/videolan/dav1d/)
    -   davs2 [![davs2](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgithub%2Fsaindriches%2Fdavs2&cacheSeconds=1800)](https://github.com/saindriches/davs2)
    -   FFmpeg [![FFmpeg](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgithub%2FFFmpeg%2FFFmpeg&cacheSeconds=1800)](https://github.com/FFmpeg/FFmpeg)
    -   fontconfig [![fontconfig](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgitlab%2Fgitlab.freedesktop.org%2Ffontconfig%2Ffontconfig&cacheSeconds=1800)](https://gitlab.freedesktop.org/fontconfig/fontconfig)
    -   freetype2 [![freetype2](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgithub%2Ffreetype%2Ffreetype&cacheSeconds=1800)](https://github.com/freetype/freetype)
    -   fribidi [![fribidi](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgithub%2Ffribidi%2Ffribidi&cacheSeconds=1800)](https://github.com/fribidi/fribidi)
    -   harfbuzz [![harfbuzz](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgithub%2Fharfbuzz%2Fharfbuzz%2Fmain&cacheSeconds=1800)](https://github.com/harfbuzz/harfbuzz)
    -   lame [![lame](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgitlab%2Fgitlab.com%2Fshinchiro%2F%2Flame&cacheSeconds=1800)](https://gitlab.com/shinchiro/lame)
    -   lcms2 [![lcms2](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgithub%2Fmm2%2FLittle-CMS&cacheSeconds=1800)](https://github.com/mm2/Little-CMS)
    -   libarchive [![libarchive](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgithub%2Flibarchive%2Flibarchive&cacheSeconds=1800)](https://github.com/libarchive/libarchive)
    -   libaribcaption [![libaribcaption](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgithub%2Fxqq%2Flibaribcaption&cacheSeconds=1800)](https://github.com/xqq/libaribcaption)
    -   libass [![libass](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgithub%2Flibass%2Flibass&cacheSeconds=1800)](https://github.com/libass/libass)
    -   libbluray [![libbluray](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgitlab%2Fcode.videolan.org%2Fvideolan%2Flibbluray&cacheSeconds=1800)](https://code.videolan.org/videolan/libbluray)
    -   libbs2b [![libbs2b](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgithub%2Falexmarsev%2Flibbs2b&cacheSeconds=1800)](https://github.com/alexmarsev/libbs2b)
    -   libdvdcss [![libdvdcss](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgitlab%2Fcode.videolan.org%2Fvideolan%2Flibdvdcss&cacheSeconds=1800)](https://code.videolan.org/videolan/libdvdcss)
    -   libdvdnav [![libdvdnav](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgitlab%2Fcode.videolan.org%2Fvideolan%2Flibdvdnav&cacheSeconds=1800)](https://code.videolan.org/videolan/libdvdnav)
    -   libdvdread [![libdvdread](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgitlab%2Fcode.videolan.org%2Fvideolan%2Flibdvdread&cacheSeconds=1800)](https://code.videolan.org/videolan/libdvdread)
    -   libjpeg [![libjpeg](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgithub%2Flibjpeg-turbo%2Flibjpeg-turbo%2Fmain&cacheSeconds=1800)](https://github.com/libjpeg-turbo/libjpeg-turbo)
    -   libjxl (with [brotli](https://github.com/google/brotli), [highway](https://github.com/google/highway)) [![libjxl](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgithub%2Flibjxl%2Flibjxl%2Fmain&cacheSeconds=1800)](https://github.com/libjxl/libjxl)
    -   libmodplug [![libmodplug](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgithub%2FKonstanty%2Flibmodplug&cacheSeconds=1800)](https://github.com/Konstanty/libmodplug)
    -   libmysofa [![libmysofa](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgithub%2Fhoene%2Flibmysofa%2Fmain&cacheSeconds=1800)](https://github.com/hoene/libmysofa)
    -   libplacebo (with [glad](https://github.com/Dav1dde/glad), [fast_float](https://github.com/fastfloat/fast_float), [xxhash](https://github.com/Cyan4973/xxHash)) [![libplacebo](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgithub%2Fhaasn%2Flibplacebo&cacheSeconds=1800)](https://github.com/haasn/libplacebo)
    -   libpng [![libpng](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgithub%2Fglennrp%2Flibpng&cacheSeconds=1800)](https://github.com/glennrp/libpng)
    -   libsdl2 [![libpng](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgithub%2Flibsdl-org%2FSDL%2FSDL2&style=flat-square&cacheSeconds=1800)](https://github.com/libsdl-org/SDL)
    -   libsoxr [![libsoxr](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgitlab%2Fgitlab.com%2Fshinchiro%2Fsoxr&cacheSeconds=1800)](https://gitlab.com/shinchiro/soxr)
    -   libsrt [![libsrt](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgithub%2FHaivision%2Fsrt&cacheSeconds=1800)](https://github.com/Haivision/srt)
    -   libssh [![libssh](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgitlab%2Fgitlab.com%2Flibssh%2Flibssh-mirror&cacheSeconds=1800)](https://git.libssh.org/projects/libssh.git)
    -   libudfread [![libdvdcss](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgitlab%2Fcode.videolan.org%2Fvideolan%2Flibudfread&cacheSeconds=1800)](https://code.videolan.org/videolan/libudfread)
    -   libunibreak [![libunibreak](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgithub%2Fadah1972%2Flibunibreak&cacheSeconds=1800)](https://github.com/adah1972/libunibreak)
    -   libva [![libva](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgithub%2Fintel%2Flibva&cacheSeconds=1800)](https://github.com/intel/libva)
    -   libvpl [![libvpl](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgithub%2Fintel%2Flibvpl&cacheSeconds=1800)](https://github.com/intel/libvpl)
    -   libvpx [![libvpx](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgithub%2Fwebmproject%2Flibvpx%2Fmain&cacheSeconds=1800)](https://chromium.googlesource.com/webm/libvpx)
    -   libwebp [![libwebp](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgithub%2Fwebmproject%2Flibwebp%2Fmain&cacheSeconds=1800)](https://chromium.googlesource.com/webm/libwebp)
    -   libxml2 [![libxml2](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgitlab%2Fgitlab.gnome.org%2FGNOME%2Flibxml2&cacheSeconds=1800)](https://gitlab.gnome.org/GNOME/libxml2)
    -   libzimg (with [graphengine](https://github.com/sekrit-twc/graphengine)) [![libzimg](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgithub%2Fsekrit-twc%2Fzimg&cacheSeconds=1800)](https://github.com/sekrit-twc/zimg)
    -   libzvbi [![libzvbi](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgithub%2Fzapping-vbi%2Fzvbi%2Fmain&cacheSeconds=1800)](https://github.com/zapping-vbi/zvbi)
    -   luajit [![luajit](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgithub%2Fopenresty%2Fluajit2%2Fv2.1-agentzh&cacheSeconds=1800)](https://github.com/openresty/luajit2)
    -   mpv [![mpv](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgithub%2Fmpv-player%2Fmpv&cacheSeconds=1800)](https://github.com/mpv-player/mpv)
    -   mujs [![mujs](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fcodeberg%2Fccxvii%2Fmujs&cacheSeconds=1800)](https://codeberg.org/ccxvii/mujs)
    -   nvcodec-headers [![nvcodec-headers](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgithub%2FFFmpeg%2Fnv-codec-headers&cacheSeconds=1800)](https://git.videolan.org/?p=ffmpeg/nv-codec-headers.git)
    -   ogg [![ogg](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgithub%2Fxiph%2Fogg&cacheSeconds=1800)](https://github.com/xiph/ogg)
    -   openal-soft [![openal-soft](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgithub%2Fkcat%2Fopenal-soft&cacheSeconds=1800)](https://github.com/kcat/openal-soft)
    -   openssl [![openssl](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgithub%2Fopenssl%2Fopenssl&cacheSeconds=1800)](https://github.com/openssl/openssl)
    -   opus [![opus](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgithub%2Fxiph%2Fopus&cacheSeconds=1800)](https://github.com/xiph/opus)
    -   rubberband (with [libsamplerate](https://github.com/libsndfile/libsamplerate.git)) [![rubberband](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgithub%2Fbreakfastquay%2Frubberband%2Fdefault&cacheSeconds=1800)](https://github.com/breakfastquay/rubberband)
    -   shaderc (with [spirv-headers](https://github.com/KhronosGroup/SPIRV-Headers), [spirv-tools](https://github.com/KhronosGroup/SPIRV-Tools), [glslang](https://github.com/KhronosGroup/glslang)) [![shaderc](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgithub%2Fgoogle%2Fshaderc%2Fmain&cacheSeconds=1800)](https://github.com/google/shaderc)
    -   speex [![speex](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgithub%2Fxiph%2Fspeex&cacheSeconds=1800)](https://github.com/xiph/speex)
    -   spirv-cross [![spirv-cross](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgithub%2FKhronosGroup%2FSPIRV-Cross%2Fmain&cacheSeconds=1800)](https://github.com/KhronosGroup/SPIRV-Cross)
    -   subrandr [![subrandr](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgithub%2Fafishhh%2Fsubrandr%2Fmaster&cacheSeconds=1800)](https://github.com/afishhh/subrandr)
    -   svtav1 [![svtav1](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgithub%2FAOMediaCodec%2FSVT-AV1&cacheSeconds=1800)](https://github.com/AOMediaCodec/SVT-AV1)
    -   uavs3d [![uavs3d](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgithub%2Fuavs3%2Fuavs3d&cacheSeconds=1800)](https://github.com/uavs3/uavs3d)
    -   uchardet [![uchardet](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgitlab%2Fgitlab.freedesktop.org%2Fuchardet%2Fuchardet&cacheSeconds=1800)](https://gitlab.freedesktop.org/uchardet/uchardet)
    -   vorbis [![vorbis](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgithub%2Fxiph%2Fvorbis&cacheSeconds=1800)](https://github.com/xiph/vorbis) 
    -   vulkan [![Vulkan](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgithub%2FKhronosGroup%2FVulkan-Loader%2Fmain&cacheSeconds=1800)](https://github.com/KhronosGroup/Vulkan-Loader) 
    -   vulkan-header [![Vulkan-Headers](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgithub%2FKhronosGroup%2FVulkan-Headers%2Fmain&cacheSeconds=1800)](https://github.com/KhronosGroup/Vulkan-Headers)
    -   x264 [![x264](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgitlab%2Fcode.videolan.org%2Fvideolan%2Fx264&cacheSeconds=1800)](https://code.videolan.org/videolan/x264)
    -   x265 (multilib) [![x265](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fbitbucket%2Fmulticoreware%2Fx265_git&cacheSeconds=1800)](https://bitbucket.org/multicoreware/x265_git)
    -   xz [![xz](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgithub%2Ftukaani-project%2Fxz&cacheSeconds=1800)](https://github.com/tukaani-project/xz)
    -   zlib [![zlib](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgithub%2Fzlib-ng%2Fzlib-ng&cacheSeconds=1800)](https://github.com/zlib-ng/zlib-ng)
    -   zstd [![zstd](https://img.shields.io/endpoint?url=https%3A%2F%2Flatest-commit-badgen.vercel.app%2Fgithub%2Ffacebook%2Fzstd%2Fdev&cacheSeconds=1800)](https://github.com/facebook/zstd)

-   Zip
    -   [lzo](https://fossies.org/linux/misc/) (2.10)
    -   [libopenmpt](https://lib.openmpt.org/libopenmpt/download/) (0.8.10)
    -   [libiconv](https://ftp.gnu.org/pub/gnu/libiconv/) (1.19.1)
    -   [vapoursynth](https://github.com/vapoursynth/vapoursynth)  ![](https://img.shields.io/github/v/release/vapoursynth/vapoursynth?style=flat-square&cacheSeconds=1800)




