# Windows V9 手测版

将本目录内的 `qa` 文件按原有相对路径放在已配置好依赖的 V9 工作区根目录。保留已有 SDK、固定版本的原生对象和本地密钥管理流程。Kodi 参考源码由 mpv 内置，不需要独立检出。构建入口为 `pwsh -NoProfile -File .\qa\build-v9-windows.ps1`。重新签名会产生新的版本标识。

## 离屏回归

在工作区的 `qa/v9-core15/master` 下准备 12.012 秒、23.976 fps 的合成双层样本 `title23976.mp4`，依次运行同目录中的 `make-bdmv-fixture.py` 和 `make-mpls.py`。脚本会重写该目录的测试码流及 FEL-双层 子目录中的测试播放列表。单段、双段以及 20 段连续播放已通过，20 段合计 2880 帧。

## 已知问题

在已配置工作区中用上一级的 `p1-disc-replay-test.ps1` 编译独立离屏程序，再从工作区根目录执行 `& .\qa\v9-core15\master\p1-disc-replay-test.exe 'E:\' auto controls`。该程序使用空音频输出，不切换 HDMI。

长片暂停后定位到片中可能触发 video missed audio deadline。仍需实测整片播放和实体设备恢复。


## Vendored Kodi TV-led source

The current V9 build reads the minimal frozen Kodi TV-led source from mpv-layered-guard/third_party/kodi-tvled (mpv V9 commit fef1d5d). No separate Kodi checkout is required. The source manifest pins each original Git blob and SHA-256; build-kodi-pattern.ps1 compiles an independent disarmed pattern and does not replace the signed runtime input. Historical exact build locks are retained as historical evidence, not rewritten for later commits. This is a source-only snapshot, not a new physical HDMI validation.

## br_dev_dv integration

The same V9 workspace layout and `qa/build-v9-windows.ps1` entry point apply
when the checkouts use the integrated `br_dev_dv`. Folder names such as
`mpv-layered-guard` and `FlyNarwhal-dvinfo` describe workspaces, not required
Git branch names. Keep the original pinned inputs and verification in the
provisioned Windows build; do not relabel old SDKs or relax hashes.
The `candidate`, `movie`, `retained` and `stream*` build locks identify
historical experiments, not the new Linux SDK or a new Windows qualification.
A new Windows build and display test need their own receipts.
