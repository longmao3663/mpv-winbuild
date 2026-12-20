# Windows R2 独立 mpv 中文发行 profile

## Canonical playback configuration

All standalone release entry points use [standalone-player.profile.json](standalone-player.profile.json).
Staged and modernz-zh are equivalent Windows command-line aliases, not separate defaults.
The locked Windows R2 D3D11 route and the regular Windows D3D11/Vulkan route render the same policy;
neither copies another mpv.conf. Verify the manifest's platform, policy digest, and generated configuration digest.
The SDK binary form does not install standalone configuration. Linux uses the same playback defaults, without
Windows-specific options or menu assets.

Restored from the former Windows portable release: D3D11VA zero-copy, target colorspace hint, explicit
native spline and contrast recovery, the old subtitle and OSD appearance, framing, and color controls.
Shared defaults enable fuzzy external subtitles and audio, subtitle blending, local playback-resume writes,
same-type adjacent playlists, and initial/cap volumes of 70/120. New watch-later files are written only at runtime;
do not package any machine's watch state or network/updater scripts. No change to passthrough defaults,
motion ownership, or drivers; logs remain available for diagnosis instead of suppressing all messages.

此入口仅接收锁定的 Windows R2 独立 mpv.exe 包，不处理 YU Player 的 Flutter ZIP 或嵌入式 SDK。现有 Windows D3D11、Vulkan、Linux、应用 SDK 及 RepackageFrom 的源码锁和默认命令不改。

## 运行

Windows x64、Python 3.14；准备本地 SDR H.264 与已确认 BT.2020/PQ、Main10 的 HDR10 片源（建议 1920×1080）。目录必须是新的。示例：

    ./hdr210/build.ps1 -R2StandaloneArchive 'D:/qa/trusted-standalone-win-x64.zip' -R2StandaloneLock 'D:/qa/trusted-windows-artifact.lock.json' -BuildRoot 'D:/qa/new-r2-zh' -SdrClip 'D:/qa/sdr.mp4' -HdrClip 'D:/qa/hdr10-pq.mkv'

仓内 windows-portable-zh.profile.json 只钉住公开参考 UI 文件。引擎档案来源及摘要由调用者显式提供的可信本地 artifact lock 记录：ZIP SHA 与根名、输出包名、mpv/HDR210 源提交、应用来源、本次所有补丁 SHA、依赖版本及四个关键运行文件 SHA。该锁必须来自受信构建产线的原始记录并由发行者冻结，不能从接收的任意 ZIP 自行生成；即使 ZIP 自带一份内部 BUILD-INFO.json，也必须先验证外部 SHA，然后对照其全部代码/依赖/补丁和逐文件清单。受控引擎与用户数据不进入公共仓。模板文本按 LF 摘要，字体按字节校验。新的 PACKAGE-MANIFEST.json 补记两种锁的摘要与 “重打包” 来源，且保留原构建清单。

## 文件保留、排除、兼容

- **保留**：Windows D3D11VA 的锁定独立引擎及 DLL；R2 HDR210 Lua、参数表、五个工厂预设、remote 模块（默认关闭）；旧受审核菜单后端、#menu 全部 14 个 madVR HDR210 入口、ModernZ/中文词典/字体及本地着色器。开包默认读取同级 portable_config、load-context-menu=yes、osc=no。右键菜单选项和 ModernZ 中文 UI 各由自己的资源负责，不能靠一个语言参数替代。
- **仅从本 R2 ZIP 排除，不全仓删除**：弹幕、更新器、第三方字幕、下载/浏览器触发、mpvnet 和老 interp_switch 等未随包供应的脚本及其菜单快捷键，及用户观看历史、会话、缓存。旧 interp_switch 同时写 video-sync 和插帧属性，会与 R2 独立时钟策略竞态，先不带入。任何删除共享资产的提案须先检查所有既有 profile 引用。
- **兼容**：普通 Windows/Vulkan/Linux 构建不受 opt-in 入口影响。R2 菜单保留引擎支持的 HDR210 单画面平滑；分屏避免同时混帧。时钟补偿和音频直通保护仍保持，CLI 不复制 YU Player 的 Windows 系统刷新率协商、退出恢复、10 秒弹窗或 Flutter 配置抽屉。平滑不是 MEMC。

## 门禁

1. 两套锁、ZIP 根目录、无路径越界/链接/重复条目、R2 EXE/DLL 同字节、工厂模板白名单、14 个 madVR 入口无重复与旧悬空命令。
2. 验的是最终 ZIP 重新解包的播放器，不是 staging 或用 --config-dir/--script 临时装载过的环境。开启 D3D11VA，验原生 SDR 与 HDR210，暂停时真实跳转。
3. 通过应用输入触发实际右键与选项，运行时读回菜单、ModernZ 字典加载和分屏切换。只读状态诊断用于自动化定位真实菜单行，不代替菜单动作。物理 HDR、4K60 不在此门禁。
4. 只有门禁全通过才产出本地候选 ZIP 与 SHA-256，失败留证据，不产出正式命名 ZIP，不推送、不覆盖旧版。新目录解压供试用，不整份覆盖旧 profile。
5. 单测：python -B -m unittest discover -s hdr210 -p test_windows_portable_profile.py

## 下一次引擎升级

当前锁只接受已核验的 R2 原始 ZIP，同名任意 ZIP 不会通过。下次先在固定 commit 上构建真正 CPlayer，保留 mpv.exe/mpv.com、完整 DLL、许可证，以及按文件 SHA-256 的 BUILD-INFO.json；记录 mpv/HDR210 提交、所有补丁、FFmpeg/libplacebo 版本和实际 PE 导入。先在开发 PATH 外直接解包实播并复核退出。评审时在发行侧新增一份外部可信锁并使用新输出包名：钉精确输入归档摘要和包根、引擎来源/补丁/运行库、四个关键二进制摘要；若中文皮肤版本变了另外更新模板来源与逐文件摘要。新入口应读取经代码评审纳入仓库的锁，不接受调用方随意提供任意 manifest。保留旧锁用于复现旧构建；再次执行最终 ZIP 门禁。原锁作为私有发布记录保留，不随公开构建仓推送。此变更不会把任意 SDK、旧 7.387 或新版随意 ZIP 转成可分发 Windows 包。
