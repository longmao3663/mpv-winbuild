# HDR210 Windows x64

从 mpv-winbuild 根目录使用 PowerShell 7。默认目标为 D3D11、静态 Lua 5.2.4、内嵌 CivetWeb 与 V5 页面。Vulkan 目标同时编入 D3D11 和 Vulkan，并设置 Vulkan 硬解与呈现。

## 准备

使用原生 Windows x64 MinGW-w64 UCRT64 的 gcc、ar、windres 和 objdump，另需 Git、Python 3.14、CMake 3.20+、Meson 1.3+、Ninja 及 Windows 系统 D3DCompiler_47.dll。首次拉取需要能读取 longmao3663 下三个私有仓库的 GitHub 凭据。请使用 Git Credential Manager 登录。

```powershell
# 已有并列工作树时
./hdr210/build.ps1

# 只克隆了构建仓库时，按锁文件拉取到 .cache/hdr210/sources
./hdr210/build.ps1 -FetchSources

# 用其它源码根目录，目录中包含 mpv-src、hdr210-gpu 和 madvr-analysis
./hdr210/build.ps1 -SourceRoot D:\code\madvr -Backend vulkan
```

脚本核对工作树和完整提交。已有目录与锁定版本不符时，指定新的空目录并加 `-FetchSources`。升级依赖时编辑 [sources.lock.json](sources.lock.json) 中对应的提交。mpv 源码的 cinema-civetweb.wrap 提供下载地址和 Meson 补丁，修改其版本时同步锁文件。

[packages.json](packages.json) 锁定 130 个 MSYS2 UCRT64 归档。两种后端从同一清单安装头文件、导入库和运行库。SDK 按清单与解包脚本的哈希缓存，完整解包成功后供两种后端复用。Lua 和 native.ini 随每轮路径生成。Vulkan 另用锁定的 DXC 和 Vulkan Headers，执行 SPIR-V 校验。网络下载前优先检查 `.cache/hdr210` 内的归档，`-Cache` 可以指定另一缓存根目录。换机时建议从 [私有 Release](https://github.com/longmao3663/hdr210-gpu/releases/tag/hdr210-deps-20261211-v1) 恢复。

## 依赖恢复与更新

```powershell
# 从 GitHub 恢复全部依赖并校验，缓存完整时不联网
.\hdr210\build.ps1 -RestoreOnly
# 按锁定版本准备源码和依赖并构建
.\hdr210\build.ps1 -FetchSources -RestoreDeps -Backend vulkan
# 从本地 ZIP 恢复并使用并列源码构建
.\hdr210\build.ps1 -DependencyArchive D:\backup\hdr210-deps.zip
```

完整选项和凭据设置见 [根 README](../README.md#从私有-release-恢复依赖)。恢复目录只保存校验过的输入。CivetWeb 从 `civetweb.tar.gz` 和播放器仓库中的 Meson 补丁准备，保留已有子项目。请在切换版本时使用新的源码目录。

更新依赖时先准备与 `packages.json` 和 `sources.lock.json` 对应的完整缓存，使用含 Git 元数据且提交与源码锁一致的 CivetWeb 工作树，在构建仓库根目录执行

```powershell
python.exe -B hdr210/pack_dependencies.py .cache/hdr210 .cache/hdr210/sources/mpv-src/subprojects/cinema-civetweb out/new-deps
```

将生成的 `hdr210-deps.zip` 和 `manifest.json` 发布到 `hdr210-gpu` 的新私有 Release，保留旧标签。根据清单更新 [dependencies.lock.json](dependencies.lock.json) 中的标签、ZIP 哈希、CivetWeb 版本及源码包哈希，更新文档链接，再用空缓存验证两个后端。

## 便携包与实播

```powershell
./hdr210/build.ps1 -BuildRoot out/release-01 -HdrClip D:\clips\hdr10.m2ts -SdrClip D:\clips\sdr.mkv
./hdr210/build.ps1 -RepackageFrom out/release-01 -BuildRoot out/modernz-01 -Config modernz-zh
```

`-BuildRoot` 选用新目录，默认在 out 下使用后端及 UTC 时间。完整构建先从分析仓库编译运动测试所需的两份 DLL，执行参数与运动回归，再执行 GPU SDK 编译和 CTest、mpv 编译、便携打包、菜单与预设检查及系统 PATH 下的 mpv 启动。提供片源时，用独立配置和静音模式短播最多 120 帧，检查实际呈现后端、HDR210 映射或 SDR 回退与退出状态。D3D11 额外检查关闭零拷贝的 HDR 路径。

- `portable/mpv.exe` 为播放器，`hdr210-<后端>.zip` 为独立压缩包。
- `manifest.json` 记录源码、工具、输入和成品 SHA-256 及已实播项目。`build.log` 记录命令与编译、测试输出。实播另有 hdr.log、sdr.log 或 hdr-copy.log。
- `-RepackageFrom` 指向同一后端的完整成功构建。修改菜单、预设、Lua 和发行配置时可复用原 SDK、播放器及依赖目录。修改 V5 网页、播放器或 SDK 时执行完整构建。
- 默认 `staged` 使用 reference 内的发行配置。可选 `modernz-zh` 从锁定的 mpv.config 检出 common、modernz 及中文配置，按 build.js 同一顺序合并，再安装 HDR210 菜单与预设。优先使用源码根目录的 mpv.config，缺少时自动检出到缓存。
- 手工确认 Mode 1 与 ICtCp 切换、暂停、正反精确 seek、切源、保存和重启、V5 调参。物理 4K60 需要实机另验。

## Linux 桌面版与 Windows 兼容性

Linux x86-64 桌面版使用 `hdr210-gpu` 的 Vulkan SDK、`mpv-src` 的
Vulkan 播放器和本仓库 `reference/portable_config` 内的 ModernZ、菜单及字体。
构建与打包步骤见 [Linux 播放器构建说明](https://github.com/longmao3663/mpv-src/blob/br_dev_linux/packaging/linux/README.md)
和 [Linux Vulkan SDK 构建说明](https://github.com/longmao3663/hdr210-gpu/blob/br_dev_linux/README.md)。

| 仓库 | 改动与平台边界 |
| --- | --- |
| `mpv-src` | 增加 ELF SDK 检测、Linux Vulkan 输入上传和呈现适配、1080p Dolby Vision P5、Linux HTTP 服务适配和桌面便携打包。Windows 使用原有 DLL SDK、D3D11 和 Winsock/BCrypt 入口。 |
| `hdr210-gpu` | 增加 Linux 控制器数学实现和可链接到共享库的内嵌资产。Dolby Vision 纹理按输入尺寸创建，属于两个平台共用的 GPU 代码。 |
| `mpv-winbuild` | 记录 Linux 桌面构建，并在本分支固定播放器、GPU SDK 源码提交。Windows 打包器继续从本仓库的发行配置和 Windows Lua 生成便携目录。 |
| `mpv.config`、`madvr-analysis` | 沿用源码锁中的主题配置与回归工具。 |

Linux 文件选择器调用 Zenity、KDialog 或 Yad，Windows 继续使用平台原生
对话框。mpv.net/.NET 插件、Windows 文件关联与 DXGI 显示状态属于 Windows
环境能力。Linux 发布目录的脚本和相对 ELF RPATH 仅用于 Linux。

`br_dev_linux` 的源码锁覆盖上述改动。Windows 构建须使用与该锁一致的干净
源码，建议用 `-FetchSources` 取到独立目录。Linux 构建和本地回归已验证，
该组提交的 Windows D3D11、Windows Vulkan 编译及设备实播仍待运行。
在 Windows x64 UCRT64 环境分别执行

```powershell
./hdr210/build.ps1 -FetchSources -Backend d3d11 -BuildRoot out/linux-compat-d3d11
./hdr210/build.ps1 -FetchSources -Backend vulkan -BuildRoot out/linux-compat-vulkan
```

复核 DLL 导出与依赖、HDR10 和 4K Dolby Vision Profile 5 播放、精确跳转与
切源，以及菜单和远控。物理 HDR 输出需要 HDR 显示器和相应的系统显示设置。

## GitHub Actions

手动触发 [HDR210 Windows x64](../.github/workflows/hdr210.yml)。在构建仓库设置 secret `HDR210_READ_TOKEN`，用仅对三个依赖仓库授予 Contents 读取权限的 fine-grained token。工作流按源码锁检出各仓库，使用 Windows runner 构建、执行自动测试并启动便携包。媒体实播由本机入口完成。

公开仓库默认关闭包体上传。勾选 upload 会将便携包、清单和构建日志作为 Actions artifact 上传，能读取该公开仓库运行记录的用户可以下载。私有构建仓库默认上传。恢复步骤单独使用只读令牌，工作流不把私有归档保存到公共 Actions 缓存。
