# YU Player 双平台基线测试与问题跟踪台账

**维护分支：br_dev_dv｜初版：2026-12-29｜范围：Windows x64、Ubuntu 24.04 x86_64、独立 mpv、嵌入 libmpv、MADVR HDR210、Native/CB1 Dolby Vision 与 Windows TV-led。**

本文为持续维护的开发验收基线，不是商用发行或 Dolby Vision 认证。每次版本至少执行适用 P0 冒烟及改动相关用例；正式发行前执行完整适用矩阵。不同平台的通过不能互相替代。

## 1. 版本与状态

| 标识 | 分支及版本 | 依据 |
|---|---|---|
| R0 | 2026-12-25 br_dev_dv：mpv a4245960、libplacebo dc5d2f9、CB1 82928e34、应用 d333441a | DV-01～20 原架构、性能、并发审查版本；多数是源码发现，不全是实体复现 |
| L0 | 2026-12-25 br_dev_dv：应用 d5312774、构建仓 e9966186 | Linux 三项整改及退出问题对照 |
| W0 | feat/windows-tvled-v9-kodi：02e314c9、041ad596、aef0e2d7、dede2ef4、8bbde4d0 | 12-28 V9 实测/构建标识，**不是 Git SHA**；最后一项内置Kodi构建未实体复测 |
| U1 | 2026-12-29 br_dev_dv：mpv fef1d5d、libplacebo 71062fe、CB1 a25c947、FFmpeg b584bb5、mpv-winbuild 48bff34、应用 bc145997 | 七仓远端核对；授权HDR210 SDK来源与私有锁一致。Linux构建/实播已验；Windows同源码版本尚未重建。本文档提交不修改U1测试代码 |

完整公共源码与 tree 见 [Linux 构建锁](cb1-development.lock.json)；应用与授权SDK私有收据保留内部工作区，仅列必要短提交号供问题追踪，不发布私有源码、账号、签名、现场日志。Windows历史实验lock不改哈希冒充U1。

| 状态 | 含义 |
|---|---|
| PASS-U1 / PASS-W1 | 指定轮次实际执行通过，必须注明测试类型；W1见6.4 |
| PASS-H | 历史版本执行通过，U1仍需复测 |
| AUTO | 模拟/自动化/合成测试，不代表物理画质、听感 |
| FAIL | 当前或历史失败，写版本 |
| REVIEW | 源码发现/待核实，未必现场复现 |
| PARTIAL | 已部分修复或规避，未完整闭环 |
| PENDING | 未执行或缺环境 |
| N/A | 当前平台不支持，正确拒绝而非假报 |

P0=阻塞播放/关键恢复/数据或显示状态完整性；P1=主要功能/画质/资源/同步；P2=兼容/诊断/交付。问题开发状态另列：已关闭、已实现待复测、临时规避、部分解决、待开发、待定位、环境待验。**代码提交不是测试通过，API回读、软件呈现、UI和实际电视/音响是四种证据。**

## 2. 执行前提

- 固定各源码仓提交（现工作区含八仓）、构建选项、子模块、SDK/ABI、二进制散列、OS/驱动、显示规格、片源信息和测试时点。核对真实加载库，禁止stock/custom同SONAME混用。
- 使用合成数据或用户依法提供的可读原盘/影片；真实NAS账号需已获授权，测试报告不保存凭据/私人日志。隔离profile、独立显示、mock或null音频；新增测试目录按已定工作区规则确认。
- Windows 实体 HDMI 先在现场确认电视正常、其他播放器关闭，并获得许可；优先离屏→原图→短片→整片/恢复。未知恢复或无信号时停止后续实体测试、保留证据，不强删记录，不伪造确认。
- 性能记录CPU/GPU/VRAM/RSS、丢帧、A/V PTS、队列峰值、解码/渲染/Present/等待 P50/P95/P99、seek/退出耗时；短样片不证明稳态4K。

## 3. 共同产品功能用例（C）

Win列所有U1均待同源重建与复测，H仅历史。每行分别记录各平台结果。

| ID | 优先级 | 功能 | 执行方法与判据 | Linux U1 / Windows参考 |
|---|---|---|---|---|
| C01 | P0 | 冷启动/构建 | 指定Release启动；中文/暗色、首页、设置和真实包内引擎；切语言重启，校验SDK | Linux PASS-U1；Win H |
| C02 | P0 | SDR基础播放 | H.264 MP4/MKV含AAC/SRT，出画、进度、暂停/继续/EOF/返回 | Linux U1出画字幕返回；完整EOF待验；Win H |
| C03 | P0 | HDR10 | HEVC Main10/PQ/BT.2020，实际渲染、交换链、色彩；SDR环境明确映射 | Linux PASS-U1 SDR映射；实体HDR待验；Win H |
| C04 | P1 | 格式覆盖 | H.264/HEVC/AV1/VP9、MP4/MKV/TS/M2TS等逐个播放/seek；全codec与QA档区分 | 完整矩阵PENDING |
| C05 | P0 | 暂停/Seek | 暂停→拖动或方向键→恢复，PTS正确、旧帧不串 | Linux PASS-U1；Win H |
| C06 | P1 | EOF/连续播放 | 同片/异片重复≥3次、自然结束/下一项、无僵尸worker | 两端全量PENDING |
| C07 | P1 | 音量/音轨/静音 | 切音轨、调音量、静音、换渲染路径保持状态；无音轨正确提示 | Linux合成/AUTO；听感PENDING；Win PENDING |
| C08 | P1 | 音频直通 | PCM/支持bitstream，核对实际声卡/HDMI端点、接收机格式、声道、音画 | 实体PENDING |
| C09 | P1 | 字幕 | 内嵌强制/多语言/SDH、外挂SRT/ASS，切禁用/seek同步；专用通路边界明确 | Linux SDR字幕及引擎断言PASS-U1；Win H |
| C10 | P0 | 全屏/窗口 | 播放不主动放大，F11/Esc、缩放/最大化/还原、暂停位置保持、返回 | Linux PASS-U1；Win H |
| C11 | P0 | 退出清理 | 返回后关窗、活跃播放Alt+F4、EOF和重复关闭；rc0，无孤儿进程/显示异常 | Linux FAIL-U1 L-01（旧版同样）；Win PENDING |
| C12 | P1 | 历史续播/队列 | 播放退出→历史继续/重新播放；实际时间、不同源不串 | Linux PASS-U1历史；Win H |
| C13 | P1 | 文件/目录/蓝光 | 打开文件、目录、BDMV、不同MPLS及中文/#/%/空格；索引正确 | Linux本地/单测；整盘待验；Win H部分 |
| C14 | P1 | SMB | 账号、域、访客/密码失败/挂载隔离，播放与seek；不得写明文凭据或偷偷换访客 | Linux AUTO+界面PASS-U1；真实NAS待验；Win待验 |
| C15 | P1 | Emby | 添加登录→海报→库A/B/A、剧集/季、直连播放、进度/停止、401/迟到请求 | Linux AUTO PASS-U1，旧回环H；实际服务待验 |
| C16 | P1 | 飞牛 | 添加登录→海报→直连、切来源、HTTP Range/进度/退出；错误明确 | Linux AUTO PASS-U1、回环PASS-H；实际服务待验 |
| C17 | P1 | 来源管理 | 默认本地，未添加隐藏，设置中添加/切换/删除；仅飞牛/Emby可新增 | Linux PASS-U1；Win待验 |
| C18 | P2 | 其他网络/错误 | .strm、HTTP Range/CDN代理、断网、认证过期；若启用弹幕另测，不泄露账号 | AUTO部分，live需授权 |
| C19 | P1 | 引擎及分屏 | Native/MADVR/分屏/Native，同片同暂停位置，30/50/70%分屏，看实际引擎与截图 | Linux P5/HDR10分屏PASS-U1；完整位置矩阵待复测；Win H |
| C20 | P1 | HDR210调参 | 目标亮度、色域、档位、gamma、黑边、ICC支持项，修改效果与引擎一致、还原 | 历史及自动化部分，U1全量待验 |
| C21 | P1 | P5 Native | 单层有效RPU，Profile/状态、无EL，seek不沿用旧帧 | Linux合成PASS-U1；Win普通H |
| C22 | P0 | P7 MEL/FEL | MEL/FEL、缺EL、坏包、恢复；实际EL/FEL/RPU身份；同BL/RPU换EL的A/B | Linux PASS-U1；Win H离屏 |
| C23 | P1 | P8.1/P8.4 | 已知compat/RPU，HDR兼容/HLG正确处理；坏RPU明确 | Linux合成PASS-U1；Win待验 |
| C24 | P0 | CB1参考SDR | Native→CB1 SDR→Native，真实解码/回执、80nit条件、暂停seek/FEL参与 | Linux PASS-U1；Win H |
| C25 | P0 | CB1 HDR10 | 支持平台物理HDR下P7软硬解、实际PQ/BT.2020 RGB10A2+Present；不支持明确拒绝 | Linux N/A负例PASS；Win H短片 |
| C26 | P1 | 播放信息 | 实际profile、BL/EL/RPU、解码/传输/重建/输出、EL同步回退；未知明确未知 | Linux FEL回执PASS-U1；Win AUTO H |
| C27 | P1 | 软解/硬解/传输 | 软件、硬解优先、native/copyback，依据AVFrame/texture，不能以CPU占用猜硬解 | Linux支持项部分；Win W04 |
| C28 | P1 | 切轨/颜色状态 | HDR10→P5→P7→SDR、不同轨，清旧RPU/EL/metadata/峰值/分屏及旧回执 | Linux stress PASS-U1，完整串切待验；Win待验 |
| C29 | P1 | 帧率匹配 | 关闭不切；开启先切再播，OSD片源fps及显示Hz约10s；EOF/退出恢复；仅一种模式禁用 | Linux单模式UI PASS-U1，实际切换未验；Win H |
| C30 | P1 | 平滑插帧 | 24→60/23.976样片，开关、与刷新率匹配共存、帧时间/掉帧/效果 | 完整性能PENDING |
| C31 | P1 | 显示输出 | 读取实际模式/HDR；15秒预览、保留/取消/超时还原、热插拔不覆盖新状态 | Linux只读UI PASS-U1；实际切换待验；Win H |
| C32 | P1 | 便携升级 | 独立mpv中文/MADVR脚本，应用SDK资源、无自动升级、手动更新/回退、不覆盖原包 | Linux旧打包H、U1运行目录通过；Win待验 |
| C33 | P1 | 性能/压力 | 1080p/4K24/30/60、≥30分钟及整片，CPU/GPU、VRAM/RSS、AV、掉帧、温度、退出恢复 | 两端全矩阵待验；旧Win 6min停止 |
| C34 | P2 | 数据隐私/异常 | 日志脱敏、错误不带凭据、隔离状态，负例不修改真实用户配置 | AUTO部分，发布门槛单列 |

## 4. Windows 专项基线（W）

U1 尚未在Windows重新构建，所有用例U1待复测。先核对7仓、签名/SDK/对象，关闭旧播放器；保留既有工作区 mpv-layered-guard、FlyNarwhal-dvinfo、mpv-winbuild，目录名并非分支名。参见 [Windows构建入口](dv-qa/tvled-v9/workspace/README.md)。

在已配置工作区根执行（PowerShell ≥7.2）：

    pwsh -NoProfile -File .\qa\build-v9-windows.ps1
    & .\qa\v9-core15\yu-tvled-p1-trial.exe --p1-release-verify
    & .\FlyNarwhal-dvinfo\build\windows\x64\runner\Release\YUPlayer.exe

平日不加 -PublishPackage，只在正式发布使用。应用仓根：

    flutter test --reporter expanded
    dart run scripts/windows/verify_bundle_contract.dart x64 build/windows/x64/runner/Release
    dart run scripts/windows/verify_identity_contract.dart x64 build/windows/x64/runner/Release
    python scripts/windows/verify_dv_runtime_abi.py build/windows/x64/runner/Release
    python scripts/release/test_manual_portable.py

| ID | 级别 | 方法 | 判据/历史 |
|---|---|---|---|
| W01 | P0 | SDK/Release构建及Bundle/identity/ABI/签名 | 无独立Kodi checkout，正确闭包。旧V9内置后156文件验证；U1新收据待验 |
| W02 | P0 | Flutter全库及windows_*、tvled_*、windows_cb1_*专项 | 真实通过/条件跳过分别统计；U1待验 |
| W03 | P1 | 应用docs/hdr210-player/06-refresh-validation.md，23.976/24/25/29.97/30/50/59.94/60Hz、单模式、PCM/SPDIF | 先切后播、10s显示、停止/EOF还原；历史只读/模拟/实切分开 |
| W04 | P0 | CB1 SDR/HDR10 × SW/D3D11VA native/copyback，真实P7 FEL | BL/EL原始HW proof、传输、FEL、PQ/SDR交换链、音轨；旧HDR10 SW23/native23/copyback22帧通过，不代表4K长播 |
| W05 | P1 | Native/MADVR分屏、L5有效画面、HDR/SDR | 实际输出/几何、L5遮罩、正确回执 |
| W06 | P1 | TV-led唯一开关与不支持模式 | 设置→显示输出；P5/P8.x/MEL/远程/其他帧率走普通功能或明确拒绝，不假报DV |
| W07 | P0 | 合格P7本地MKV/M2TS，改名/换目录/盘符 | 真实BL/EL/RPU及音频条件，不固定测试文件、盘符、playlist |
| W08 | P0 | 蓝光根目录自动主片/指定MPLS、单/多PlayItem与in/out/重复片段 | 标题PTS/BL/EL/音频连续；历史单/双段及20段2880帧离屏通过，实体整片待验 |
| W09 | P0 | 原图诊断，匹配真实组态 | 灰白图+Sony DV标志+退出正常桌面。23.976/29.97历史原图H，不等同实片 |
| W10 | P0 | 同一环境常规原盘电影播放 | 实际DV标志/正常彩色/首帧及PTS/AVR与口型，历史8660帧约6分后停止，短播正常 |
| W11 | P0 | 分别SDR RGB8 Full及HDR10 422 Limited12起点 | 实际时序/HDR/WCG/VRR/编码/范围/位深前中后、恢复原桌面；历史原图部分H |
| W12 | P0 | 暂停/恢复/左右±10秒/跨章/跨段/EOF/Esc | seek实际身份及PTS、A/V一致；离屏部分H，长片seek曾失败 |
| W13 | P0 | 纯视频全屏、失焦/最小化/关闭 | 不叠Flutter/mpv OSD/字幕/透明窗；焦点或显示不满足安全退出恢复 |
| W14 | P0 | STOP/异常恢复，mock lease/owner/observer/IPC/设备丢失 | 模拟先行，实体软件恢复EXACT及用户目视；异常无信号FAIL-H |
| W15 | P0 | 历史目录与连续2次播放 | 已闭环不阻新播放；未恢复且有SET的记录不能强删，无SET闭环可安全归档 |
| W16 | P1 | A/V与长片、硬解/软解、不同音轨/seek | 记录失败帧实际delta_us及负载；3s规避不等于音画同步通过 |
| W17 | P1 | 显示器/热插拔/VRR/多屏/不同输出条件 | 先只读/模拟，设备变化安全退出；不强制重复SET；其他设备待验 |
| W18 | P2 | 独立mpv与正式便携 | 任意目录/未装播放器的新机，中文/MADVR脚本、无自动升级；实验绑定签名目录≠可移动包 |

| W19 | P0 | 双decoder证据专项，mpv/test/windows-dv-dual-hwdec.py | 实际SW/copyback、BL/EL AU/PTS、seek/live硬解偏好、禁HEVC硬解fallback、EL-off；历史离屏H，U1待验 |
| W20 | P1 | GPU source transfer专项，mpv/test/windows-dv-native-gpu.c | SW/copyback/stage/native；GPU-direct/GPU-copy/CPU-copyback-upload/software-upload按当前frame证明，stage/native禁CPU拷回；历史离屏H，U1待验 |
| W21 | P0 | V8独立FEL数值oracle，mpv/test/windows-tvled-v8-fel.ps1 | 五帧每帧512位置整数重建、全部RGB8 carrier像素和CRC/冗余，CbCr交换/相位错误拒绝；历史离屏H，U1待验 |
| W22 | P1 | WASAPI实际端点/静音输出与通路一致性，p1-audio-probe.ps1 | 指定匹配SDK和合成样片，实际初始化端点、音频格式、PTS，离屏和实际AVR分开；历史H，U1待验 |

### 4.1 具体离屏入口

脚本在 hdr210/dv-qa/tvled-v9，历史锁会要求匹配旧版输入，不人为放宽。以下命令从已配置工作区根执行，盘符和列表仅测试参数。

    $T = '.\mpv-winbuild\hdr210\dv-qa\tvled-v9'
    $Disc = '<已授权的测试BDMV根目录>'
    $Movie = '<本地合成P7 FEL测试文件>'
    & "$T/p1-mpls-test.ps1" -Disc $Disc -Playlist '00800','01340'
    & "$T/p1-mpls-seam.ps1" -Disc $Disc -Playlist '01340'
    & "$T/p1-joint-offscreen.ps1" -Movie $Movie -Scenario seek
    & "$T/p1-joint-offscreen.ps1" -Movie $Movie -Scenario paused-seek
    & "$T/p1-joint-offscreen.ps1" -Movie $Movie -Scenario eof
    & "$T/p1-joint-offscreen.ps1" -Movie $Movie -Scenario reject-live
    & "$T/p1-supervisor-test.ps1"
    & "$T/p1-trial-channels-test.ps1"
    & "$T/p1-owner-release-test.ps1"
    & "$T/p1-disc-replay-test.ps1"
    # 上条仅编译；下条空音频，无HDMI切换
    & .\qa\v9-core15\master\p1-disc-replay-test.exe $Disc auto controls
    & "$T/build-kodi-pattern.ps1" -MockLeaseCheck

引擎专项在匹配的mpv源码根执行，使用合成FEL与真实候选DLL；下列尖括号为须替换的本地文件/已批准目录，而不是字面命令；参数和完整前提见mpv/test/windows-dv-dual-hwdec.md、windows-dv-native-gpu.md、windows-tvled-v8-fel.md。

    python test/windows-dv-dual-hwdec.py --mpv "<candidate-mpv.exe>" --fixture "<synthetic-p7-fel.mp4>" --output "<批准的QA目录>"
    # MinGW-w64，使用实际 libmpv import library；SDK DLL优先 PATH
    gcc -std=gnu17 -O2 -Iinclude test/windows-dv-native-gpu.c "<candidate-build>/libmpv.dll.a" -ld3d11 -ldxgi -o "<QA-output>/windows-dv-native-gpu.exe"
    # 同一合成片依次进行四路
    & "<QA-output>/windows-dv-native-gpu.exe" software "<synthetic-p7.mp4>" "<software.log>"
    & "<QA-output>/windows-dv-native-gpu.exe" copyback "<synthetic-p7.mp4>" "<copyback.log>"
    & "<QA-output>/windows-dv-native-gpu.exe" stage "<synthetic-p7.mp4>" "<stage.log>"
    & "<QA-output>/windows-dv-native-gpu.exe" native "<synthetic-p7.mp4>" "<native.log>"
    ./test/windows-tvled-v8-fel.ps1 -Gcc gcc.exe -IncludeDirs @('<FFmpeg-include>','<libplacebo-include>','<generated-libplacebo-include>','<CB1-source-include>') -Libraries @('<CB1-static-library>','<LP-import>','<avformat-import>','<avcodec-import>','<avutil-import>') -RuntimeDirs @('<匹配runtime-bin>') -MainFixture '<synthetic-fel.mp4>' -AltFixture '<same-bl-and-rpu-different-el.mp4>' -OutputDir '<批准的QA目录>'

W22 另按 p1-audio-probe.ps1 参数传入匹配 -Sdk/-Out/-Movie 并区分离屏探测与真实音频接收机。实体音频设备不可无授权切换。

测试范围：MPLS时间线/接缝、双层decoder、GPU carrier/MMR、Present readiness、DRS只读、IPC/lease/owner identity/STOP/恢复协议，版本/证据否例，原图disarmed编译。完整入口见附录C；实际开启HDMI的程序不是无需许可的自动化。

### 4.2 真实TV-led规格矩阵

见 [P1正片说明](dv-qa/tvled-v9/P1-OPTICAL-ENTRY.md)。已验目标 Win11 24H2+、单活动NVIDIA HDMI/Sony及绑定音频端点、4K23.976(24000/1001)固定刷新、WCG/VRR关闭、无透明覆盖层。可读本地单角度P7 FEL，4K BL/同一M2TS内1080p EL、RPU/可用音轨。支持单/多段MPLS与in/out，6h会话上限。多角度、分文件EL、MEL、不同帧率、P5/P8.x TV-led、远程源、BD-J、字幕和叠层不属于本验收；普通mpv是另一回事。

| 组态 | 原图历史 | 正片历史 | U1 |
|---|---|---|---|
| 4K23.976 SDR RGB Full8/WCG OFF | PASS-H | 短播、正常退出H；6min停止/异常恢复FAIL | PENDING |
| 4K23.976 HDR10 YCbCr422 Limited12/WCG OFF | PASS-H | 部分进入成功，多轮失败；整片未闭环 | PENDING |
| HDR10 + WCG ON 起点 | 曾彩色无DV标志，关闭后正常；独立自动恢复H | 未完整验收 | PENDING |
| 4K29.97 SDR RGB8/WCG OFF | 原图PASS-H | 未验证电影 | PENDING |
| RGB10/12、422 8/10、50/60Hz、其他GPU/电视、多屏 | 未完整覆盖 | 未完整覆盖 | 依据能力PENDING/N/A |

实际流程：确认桌面正常→授权原图→目视DV标志与灰白→恢复真实画面→设置显示输出TV-led→正常打开本地原盘→确认彩色、声音、PTS、暂停/seek/退出。记录前/中/后HDMI格式/range/bpc/HDR/WCG/VRR/刷新率，实际屏幕和AVR证据；恢复必须软件EXACT且人眼确认。不支持的组态拒绝、不要强制重试。

## 5. Linux 专项基线（L）

在已有授权工作根 R 下执行；参见 [DV-LINUX-DEVELOPMENT.md](DV-LINUX-DEVELOPMENT.md)。源码按锁同步ports和src，选择匹配CB1修改ABI的栈，并重建授权HDR210 SDK，不向系统安装。

    # R 为现有 br_dev_dv 工作根（绝对路径）
    A="$R/src/yuplayer"; B="$A/build/linux/x64/release/bundle"
    W="$R/yu-sdk-stage/native/bin/mpv"; C="$R/src/mpv-winbuild/hdr210/dv-qa"
    source "$R/yuplayer-env.sh"
    cd "$A"
    flutter build linux --release --no-pub
    env -u LD_LIBRARY_PATH -u LD_PRELOAD python3 scripts/linux/cb1_sdk.py verify "$B" installed
    env -u LD_LIBRARY_PATH -u LD_PRELOAD python3 scripts/linux/cb1_sdk.py verify "$B/data/hdr210-vulkan" native
    # 隔离 XDG_RUNTIME_DIR/TMPDIR，live测试需已授权服务
    flutter test --no-pub --reporter expanded --concurrency=2
    "$B/fly_narwhal"

引擎使用 hdr210/build-cb1-linux.py --stage deps/core/mpv/embedded/preflight；指定隔离Vulkan和compiler SDK、匹配的HDR210源码与已批准构建目录；依赖阶段失败可 --stage libplacebo 独立重试，不重编FFmpeg。具体验证构建参数见构建文档。

    meson test -C "$R/ports/builds/mpv-cb1" --no-rebuild --print-errorlogs --num-processes 2
    ctest --test-dir "$R/ports/build-cb1-core" -N
    ctest --test-dir "$R/ports/build-cb1-core" --output-on-failure -R '^(cb1_sdk_host_contract|trim_contract|ffmpeg_port_abi|ffmpeg_port_stock_header_rejected)$'
    ctest --test-dir "$R/ports/build-cb1-core" --output-on-failure -R '^source_privacy_license_checks$'
    python3 "$R/src/mpv/test/hdr210_lua_policy.py" "$R/src/mpv"

以下实播在专用X11/XWayland DISPLAY 和 XAUTHORITY内执行；S1/S2为已批准、存在、隔离的短路径（Unix IPC<108），HDR10_SYNTH为本地合成1080p HDR10样片。

    python3 "$C/verify-fixtures.py" --mpv "$W" --fixtures "$R/qa/fixtures" --scratch "$S1" --hdr10-source "$HDR10_SYNTH"
    python3 "$C/verify-cb1-fixtures.py" --mpv "$W" --fixtures "$R/qa/repro-fixtures" --scratch "$S2"

样本来源为 dv-qa/generate-fixtures.py 等合成素材工具及本地既有测试样本。U1 CB1 8/8使用此前本地派生脚本（补截图错误日志异步等待及新Vulkan拒绝文本），原仓库脚本两处需同步（L-04），不声称原脚本通过。日常GUI打开qa/yuplayer-fixtures中的sdr-av-subtitle.mkv、cb1-p7fel-long.mp4、p5-1080-ref-long.mp4验证。

| ID | 级别 | 方法/验收 | U1结果 |
|---|---|---|---|
| L01 | P0 | builder/应用锁字节一致，源码SHA/tree、6子模块、资产hash；wrong-lock拒绝 | PASS |
| L02 | P0 | embedded/native SDK验收；clean ELF loader，libmpv2.7，6LP+2FFmpeg+1HDR210 ABI | 两套PASS |
| L03 | P0 | mpv Meson注册用例 | 45/45 PASS |
| L04 | P0 | CB1核心4项合同、全树266注册项、独立源码所有权/许可 | 4/4 PASS；源清单FAIL；全266未跑 |
| L05 | P1 | Native P5/P8.1/P8.4/P7 MEL/FEL/缺失EL/坏RPU | 7/7 PASS，真实Profile/RPU/Layer/FEL shader |
| L06 | P0 | 8次seek stress、144帧坏EL stress、HDR10 VAAPI/MADVR | 3/3 PASS；配对积压≤8、时间有界 |
| L07 | P1 | CB1 GLES P5/P81/P84/MEL/FEL/FEL-alt及HDR10/Vulkan负例 | 8/8 PASS（派生脚本）；换EL像素改变169638，同BL/RPU |
| L08 | P1 | CB1暂停像素相同、0.6s seek新epoch、窗口截图、不错误fallback | L07联合通过 |
| L09 | P0 | 实窗SDR画面/字幕→seek5s→F11/Esc→返回 | PASS；关窗另见L-01 |
| L10 | P0 | P7 Native→CB1 SDR，EL/FEL回执、seek/全屏/返回 | PASS实窗 |
| L11 | P1 | P5 Native→MADVR→50%分屏，保留暂停、gpu-next/VAAPI | PASS实窗SDR；30/70%待复测 |
| L12 | P1 | 显示输出、单模式禁止自动匹配、错传Win宏不露TV-led | PASS实窗+负测1/1；物理换挡未验 |
| L13 | P1 | 来源管理/SMB登录、隔离假挂载、Emby切库、飞牛能力 | 47/47 AUTO＋界面PASS；真实NAS未验 |
| L14 | P1 | 手工模式15秒预览vs10秒OSD，GNOME Mutter serial/拓扑、热插拔不覆盖 | 当前只读环境，实体PENDING |
| L15 | P0 | Linux CB1失确认→短时恢复/持续退出/IPC停摆，test/services/player/linux_cb1_watchdog_test.dart | U1 AUTO；L0实际1.593s恢复、4.193s退出、4.450s IPC清理；U1人工故障注入未重跑 |
| L16 | P0 | P5文件选择→分屏→返回→关闭，活跃SDR直接关闭另测 | U1/L0同样退出134 FAIL；旧139未重跑 |
| L17 | P2 | 独立Lua P8 fallback契约（不属Meson45） | L0 FAIL，U1未重跑 |
| L18 | P1 | Flutter全库、定向、Dart分析 | 16组149通过/8条件跳过、修正后40/40、错Win宏1/1、媒体来源47/47（重叠不相加）；静态0错0警告；113文件全库未跑 |
| L19 | P1 | Linux便携profile及错ABI/hash/license/解包验证，旧2.6/.415与新2.7/.420互斥 | L0 15项/201文件完整性H；U1运行目录/SDK通过，未发新包 |
| L20 | P1 | X11/XWayland/原生Wayland与XID生命期/resize/seek | U1 XWayland SDR已验；真实X11/Wayland扩展待验 |
| L21 | P1 | 真原盘/独立BL/EL/真实音频/长片/物理HDR | PENDING；Linux TV-led、CB1 HDR10/硬解当前不支持N/A |
| L22 | P2 | 六色RGB/分屏30/50/70、回Native PTS不变 | 应用scripts/linux/HDR210_NATIVE_PROOF.md旧2.6/.415历史脚本；先匹配U1 SDK再复验 |

| L23 | P0 | FFmpeg RPU原子性专项，按1/2线程分别测试5个Profile的合法/坏元数据及reuse/no-RPU，实际加载库正确 | R0 12/12 PASS-H；U1 native坏RPU实播通过，但独立decoder12项未重跑 |
| L24 | P1 | libplacebo 数值及Vulkan/OpenGL/libav适配、MMR/chroma/色调映射，原参考阈值不降 | R0 17/17 PASS-H；U1重建与ABI/实际mpv使用通过，独立LP Meson全量未重跑 |
| L25 | P1 | HDR210 资源资产、SPIR-V验证/SDK exports（按注册列表）、匹配GPU后端、实际HDR映射 | R0历史资产/SPIR-V 2/2；U1 SDK重建和实播通过，独立CTest未全部重跑 |

执行入口（已有匹配工具链及隔离测试路径）：

    bash "$C/verify-rpu.sh" "$R/ports/deps/ffmpeg" "$R/qa/fixtures" "$RPU_SCRATCH"
    meson test -C "$R/ports/build-libplacebo-cb1" --no-rebuild --print-errorlogs --num-processes 2
    ctest --test-dir "$R/ports/builds/hdr210" -N
    ctest --test-dir "$R/ports/builds/hdr210" --output-on-failure

所有已注册测试的通过数以当轮执行日志为准，未运行完整CB1/FFmpeg/libplacebo/HDR210专项不能报全通过。

已知 L0真实回环飞牛/Emby登录、海报、合成片206、记录进度/停止成功；U1只做UI/fixture回归。实际服务必须另授权。完整Flutter113测试源见附录A，不等于113断言，live测试需要独立授权服务。

## 6. 问题台账（长期跟踪）

问题ID稳定，R0/L0/W0/U1见第1节。复现版本是**实际出现或源码检查时版本**，构建标识不是commit；“源码”表示未现场复现。开发状态和补测记录分离，不把规避或历史通过标为关闭。

### 6.1 实际故障、阶段性修复及开发任务

| 问题ID / 优先级 | 平台、复现分支/版本 | 现象和原因分析 | 开发状态与修复提交/修改点 | 出问题的用例、补测结果及遗留 |
|---|---|---|---|---|
| W-01 P0 | Win V9 feat/windows-tvled-v9-kodi，12-28前版，随后02e314c9 | HDR→SDR采样跨越转场，不同时刻双读分类；把瞬态误判非法（高可信），首帧0、未向DV SET | 已实现待U1：统一同次quality/phase/reason；现期限内重读但不续租；mpv-winbuild 256012c | W10/W11/W14；277离屏断言H，后版通过准备态；HDR组态实体多轮待验 |
| W-02 P0 | Win V9 02e314c9 | 已进入mode7仍0帧，首帧前错误将12s准备许可缩3s，下一轮临近截止stop11（有日志） | 已实现待U1：15s绝对deadline，首帧后才3s滚动，STOP优先；256012c（041ad596构建） | W10/W14；280入口+32616 lease断言H，后版越过入场实际9帧；U1待验 |
| W-03 P0 | Win V9 041ad596 | 9帧后sink rejected texture：已认证tagged cache超过1000ms，新release未完成（高可信，旧日志未唯一定位子项） | 临时缓解：首帧后已认证cache 10s，新证据认证1s、独立lease3s不变；细化拒绝日志；256012c（aef0e2d7构建） | W10/W12/W14；57边界模拟H，后版8660帧；长片与退出未闭环 |
| W-04 P0 | Win V9 aef0e2d7，后dede2ef4 | 8660帧约6min，video missed audio deadline。旧delta<-125ms直接停止；实际迟到原因GPU/解码/I/O/PTS/音频时钟待定位 | 临时规避：p1-joint-film.h仅连续播放阈值125ms→3000ms，增加delta_us；mpv-winbuild 2280c46；seek/EOF仍125ms，不是重同步 | W12/W16/C33；历史两次337/413帧短播及正常退出成功，3s版构建通过；长播、音画质量未闭环。需实际迟到帧和时钟分析、丢帧/有界重同步 |
| W-05 P0 | Win V9 aef0e2d7 同一异常会话 | A/V停止后恢复UNKNOWN，用户确认无信号；Group::restore在drain_cancelled/Cmd::claim/claim_restore某条件失败，未到Cmd::recover，具体子项待定位 | 待定位/开发，未最终修复；原Kodi恢复、独立检查不放宽 | W14/W15/W16；实体FAIL，软件UNKNOWN；两次正常短播软件和实际桌面PASS-H不能替代异常。细化STOP/owner/音频stop/恢复握手，并离屏、授权实体测试 |
| W-06 P0 | Win V9 db3cb2fc及后续 | 预检旧pending/consumed误拦截普通新会话，PGS stderr曾被当协议失败；未恢复真实硬件状态必须拦截 | 部分解决：自动会话、协议stderr区分、检查闭环/无SET、真实状态；mpv-winbuild 256012c，应用d10c3f1、cd52799 | W07/W15；入场离屏H，正片可开；UNKNOWN不能强清，反复播放需U1实测 |
| W-07 P1 | Win V9原图，SDR/不同组态 | 固定HDR42212专用原图在SDR基线拒绝；WCG开启原图曾彩色无DV标志 | 部分解决：根据组态选诊断脚本，关闭/恢复WCG曾成功；内置Kodi mpv fef1d5d；通用原图矩阵待完善 | W09/W11；23.976 HDR关闭WCG、29.97 SDR原图H，独立WCG恢复H；U1未验 |
| W-08 P1 | Win早期V9，构建标识待查 | DRS -175：NVIDIA应用配置更新拒绝，历史同错误仍播放360帧，非可证解码故障；具体driver拒绝项未唯一确认 | 部分解决：只读DRS核验与诊断，V9 public 4b5f003；细项历史commit需私有收据核对，不写/强改profile | W09/W10/W17；历史原图/短播通过；权限、VRR等组合U1待验 |
| W-09 P1 | Win早期 br_dev_dv/V8 | CB1 HDR10菜单灰、软硬解不能播；以HDMI wire8bit错误否决真实RGB10A2 PQ交换链 | 已实现待U1：mpv a3537c1、5a7bdb1（PQ交换链接受）；应用623789e（准入和盘信息） | W04/C25；历史SW23/native23/copyback22帧，Present S_OK；4K全屏长播未验 |
| W-10 P1 | Win V9旧版通用P7 | 固定文件/盘符/playlist、一次性试验入口误限制正常电影；早期单段限制 | 已实现待复测：真实文件/原盘Probe，单角度单/多段MPLS，自动会话；4b5f003，应用d7a0203、d10c3f1、cd52799 | W06/W07/W08；单/双/20段2880帧离屏H，真实整片/任意源矩阵未验。保留6h及设备/真实数据条件 |
| W-11 P1 | Win V9外置Kodi源码依赖 | 分散checkout删除后构建异常，重复维护来源 | 已实现待U1：mpv fef1d5d内置最小冻结Kodi源码/manifest；构建2d81537 | W01/W09，旧8bbde4d0无原目录构建及156文件签名通过，Win U1重建及实体待验 |
| W-12 P1 | Win V8/V9历史构建 | PowerShell将media_kit stderr警告误作错误；构建与运行版本不一致风险 | 已维护：构建入口和锁见2d81537及workspace模板，确切旧stderr修复独立SHA待历史收据核对 | W01，旧V9构建成功H；U1未构建 |
| L-01 P0 | Linux br_dev_dv L0 d5312774/U1 bc145997 | P5文件选择→分屏→返回关窗，新旧均134，FlutterEngineRemoveView kInvalidArguments+g_mutex_clear；旧12/25活跃SDR Alt+F4曾139。候选media_kit_video 2.0.1 dispose/mutex/未取消idle回调和异步资源释放竞态，缺native栈，不定论 | 待定位/开发，无解决提交；不是V9独有引入证据；返回首页不保证规避 | C11/L16，L0/U1同错误FAIL134，等待后关闭U1仍134；旧139未重跑。GDB取SIGABRT/SEGV栈，串行释放。补正常/活跃/多路/重复退出 |
| L-02 P1 | Linux U1 br_dev_dv | Meson静态glslang探测不读取指定隔离SDK -L，实际库存在却找不到 | 已关闭构建故障：LIBRARY_PATH、刷新Meson探测缓存、--stage libplacebo；48bff34 | L01-L04，LP26/26编译安装，随后引擎/两套SDK/Flutter PASS-U1 |
| L-03 P1 | Linux U1合并9d07fabf | Windows试验宏错传会使共享设置露TV-led入口 | 已关闭：应用 bc145997显式平台隔离，增负例 | C17/L12，修正后40/40，错误宏1/1，Linux实窗无TV-led PASS |
| L-04 P2 | Linux L0/U1 CB1脚本 | 仓库截图日志读存在异步竞态，旧Vulkan拒绝文本与新实现漂移 | 待开发，无仓库解决提交；派生QA脚本只修等待与文本 | L07/L08，U1派生8/8，仓库原版待同步并重跑，不降功能阈值 |
| L-05 P2 | Linux U1初跑媒体来源套件 | 在真实FUSE gvfs创建合成挂载失败；非业务故障 | 环境规避已闭环，隔离XDG_RUNTIME_DIR，未改源码 | C14/L13，初次46通过1失败，隔离47/47 PASS-U1；以后固定隔离执行 |

### 6.2 原架构审查20项（R0）逐项状态

R0 为2026-12-25 br_dev_dv源码审查基线；如未明确实测则注明“源码”。部分修改不代表原问题完全关闭。原DV-01～DV-20优先级保留，DV-20 P3为性能优化。

| 编号/级别 | 平台/复现版本 | 原因与现象 | 当前开发状态、修改点及提交 | 补测用例与结果 |
|---|---|---|---|---|
| DV-01 P1 | Win DXGI / Linux类似；R0源码 | CB1成功回执早于真实Present；API接受不等于光学显示 | Win已实现待U1：5e882ea、5a7bdb1、f037bd2；Linux GLES/EGL回执完整语义未闭环 | C24/W04/L07，Win历史Present通过，U1 GLES截图通过不证明每帧物理present |
| DV-02 P1 | Win R0源码 | 退出早销毁viewport丢全屏快照 | 已实现待U1：应用16cbff3先恢复全屏再retire | C10/W13，旧会话切换回归H；实体最大化、异常退出、多屏待验 |
| DV-03 P1 | 共享 R0源码，U1仍见 | 满EL队列给BL回退时pop未来EL，后续匹配丢失 | 待开发：ff60c26双decoder同步reset并非修复满队列 | C22/L06；U1缺EL/stress通过未覆盖BL100缺EL、EL101~108满列后BL101匹配专例 |
| DV-04 P1 | 共享 R0源码 | 独立轨packet corrupt传播不完整，仅split AU tag明确；独立层靠frame flags | 待开发/部分：ff60c26增加decode proof未解决独立坏包完整传播 | C22/W04/L06；一般坏RPU/EL通过，独立轨packet坏但frame成功、重排/flush待验 |
| DV-05 P1 | Win D3D11，Linux GLES/Vulkan分别；R0/U1源码 | 无界GPU等待、pl_gpu_finish/Vulkan UINT64_MAX fence，退出和长帧风险 | 待开发：45ac311 checked GPU lease不是全面有界等待；HDR210 Vulkan仍无界 | C33/W14/L15；需驱动挂起模拟/真实P95/P99、资源存活验证 |
| DV-06 P1 | Win/Linux类似 R0源码 | 停止超时仍销毁HWND；Linux最终等待可能无截止 | Win部分：应用16cbff3 stopped viewport、V9独立停止；普通路径及Linux总预算未闭环 | C11/W13/W14/L15/L16；部分watchdog通过，L-01仍FAIL；不提前回收被占用句柄 |
| DV-07 P1 | Linux R0实测版本错配 | builder/SDK/Dart pin漂移导致回落 | 已关闭：e996618、ddad64b；应用323f7da、d531277、71a0709统一锁 | L01/L02 PASS-U1，历史错锁拒绝H |
| DV-08 P2 | 共享CB1 R0/U1实际FAIL | 新D3D11文件未登记ownership/license，源清单检查失败 | 待开发，无修复提交；核实归属并补hash，不禁用门禁 | L04 U1 source_privacy_license_checks FAIL；其余4项PASS不能覆盖 |
| DV-09 P2 | 两端Lua R0/L0 FAIL | P8缺metadata legacy fallback旧断言不匹配当前Native策略 | 待开发，对齐策略和正反例，无修复提交 | L17 L0失败、U1未重跑；不计入45项 |
| DV-10 P2 | 共享 R0源码 | 日志+属性拼接非同一帧/代，成功语义弱 | Win部分帧/几何回执5e882ea、5a7bdb1、f037bd2；Linux共享结构化快照待完善 | C26/C28/W04/L15；U1基本回执通过，不证明所有帧原子，需session/generation/frame/PTS/geometry/stage |
| DV-11 P2 | 共享 R0源码 | epoch新不说明对应哪次seek，resize/seek并发乱序 | 部分：应用16cbff3窗口/会话，a3f246e Linux watchdog；全事务id/目标PTS未完成证据 | C05/C10/C28/W12/L06；U1 8次seek通过，新增交错seek/resize及迟到旧响应 |
| DV-12 P2 | 共享 R0源码 | 配对器≤1µs与CB1精确double容差不同 | 待复核/开发：ff60c26、45ac311 actual frame/transfer并非匹配合同统一 | C22/W04/L07 FEL A/B通过，独立track timebase/边界/B帧/重复PTS待验 |
| DV-13 P2 | 共享 R0源码 | layered+P5矛盾情况下先处理P5缺metadata，再保护层意图 | 待复核：66ce672、501ecb1是既有保护非此顺序解决证明 | C21/C28/L05，合法合成通过；矛盾layer/无RPU负例待验 |
| DV-14 P2 | 共享 R0源码 | 单轨split P7在filter/VO/Lua来源分类不同 | 部分已有51ef329、501ecb1保护，统一分类待复核 | C22/C28/L05-L06；U1合成通过，真实切轨metadata隔离待验 |
| DV-15 P2 | Win R0源码 | bd://longest探测和实际播放选择差异 | 部分：应用623789e蓝光信息，4b5f003 V9解析，d7a0203、cd52799真实候选共享入口 | C13/W07-W08 离屏多段PASS-H；真实多角度/各路续播待验；Linux专用UI扩展另做 |
| DV-16 P2 | 共享 R0源码 | CB1首次100音量、换路未完整继承mute/音轨 | 部分已保pause/position/volume；375488d解码策略并非完整会话修复 | C07/C24/W12；U1基本切换，音量静音音轨及失败回滚待验 |
| DV-17 P2 | Linux R0源码 | CB1已确认后持续失效无界 | 已实现：应用a3f246e 4秒有界恢复、合法pause/EOF不误判 | L15；L0 1.593/4.193/4.450s故障测试H，U1自动化通过、人工故障待重跑 |
| DV-18 P2 | Win R0源码 | SDK能力与Dart define分离 | 部分：375488d、V9签名/能力门禁、bc145997平台隔离；新Windows构建未验证 | W01/W02/C25，历史门禁H，U1需错ABI/无SDK/能力否例 |
| DV-19 P2 | Linux R0实际 | portable仅旧2.6/.415，新2.7/.420 QA合同缺失 | 已实现：应用468c809、1de546f、d531277 独立profile，保旧稳定 | L19 L0 15项合同/201文件H；U1运行目录/SDK过，正式打包未执行 |
| DV-20 P3 | Win D3D11 R0/U1源码 | 截图host_readable staging纹理常驻，显存/拷贝开销 | 待性能优化，未找到明确按需分配的解决commit | C33/W04；显存/读回性能测量及截图准确性，不直接删缓存 |

### 6.3 能力缺口及验收欠账（不把所有未实现能力称为缺陷）

| ID/级别 | 平台/版本 | 原因与开发状态 | 修改提交及补测 |
|---|---|---|---|
| G-01 P1 | Win U1 | P5/P8.1/P8.3/P8.4 TV-led未完整实现，P5 IPT-PQ、P8兼容层/RPU需独立实现，不硬套P7 FEL | 待开发，无最终commit；C21/C23/W06及各Profile实测 |
| G-02 P1 | Win V9/U1 | 多角度、分文件EL、其他帧率、其他GPU/TV、多屏、字幕/OSD叠图非当前TV-led正片范围；6h会话上限 | 4b5f003已做单角度多段；W08/W11/W13/W17，整片PENDING |
| G-03 P1 | Linux U1 | 原生Wayland HDR210 Vulkan、实体HDR/PQ、CB1 HDR10/硬解、TV-led当前未有完整产品路径/实测 | 无新实现；L12/L20/L21，TV-led N/A |
| G-04 P1 | 双平台历史/U1 | MADVR HDR210 CPU软帧输入限制；核对输入格式/上传/准入，GPU带宽、NV12/P010、420/422/444等 | 待开发，无最终commit；C19-C20/C27软解正反例 |
| G-05 P1 | 双平台 U1 | 显示输出full/limited、RGB/YUV420/422和位深可调能力独立于渲染参数；需OS/驱动实读和适配 | 待开发；C31/W11/L14，不能推定所有参数均可切 |
| G-06 P1 | 双平台 U1 | 真NAS/原盘、音频接收机直通、4K24/30/60长播、格式覆盖、热插拔恢复未全验 | 环境待验；C04/C07-C08/C13-C16/C33，合成/fixture不代替 |
| G-07 P2 | 双平台 U1 | 正式公开发布（含独立mpv/应用可移动闭包、许可证、安装/升级回退）未全部完成 | 待验L19/W18/DV-08；当前未发包 |
| G-08 P1 | Win U1 | 全量同源重新构建、签名与实体复测 | W01-W18 PENDING，不重新署名旧SDK冒充U1 |
| G-09 P2 | 双平台 U1 | libmpv离屏Render API Vulkan是后续研究；Linux worker与嵌入不同路径 | 未交付新接口；L20，不能宣称已接入上游Vulkan Render API |

### 6.4 Windows 统一构建进展（2026-12-29）

W1 基线：br_dev_dv mpv fef1d5d9、FFmpeg b584bb59、libplacebo 71062feb、CB1 a25c9470。构建框架 5b4cc2e 从源码编译了 FFmpeg、libplacebo、HDR210、CB1、mpv，然后使用授权 SDK 编译 Flutter 并在独立目录集成新引擎。以下是新一轮明确的离屏证据，旧版本的实体/实际 UI 播放用例仍保持各自状态。

| ID | 开发状态、修改点及补测 |
|---|---|
| G-08 / W18 P1 | Windows QA 入口已实现；5b4cc2e 修正 MSYS 工具链路径，bd9dc4d 增加手动更新运行目录验收约束。初始化 12/12、凭证 7/7、共享回归 8/8；新引擎142文件、应用505文件，10个源编译 DLL 与本次产物完全匹配，x64、ABI/provider、mpv_create PASS-W1/AUTO。仍缺 FULL/完整依赖重建、签名与物理验收。 |
| W1 编译/播放回归 | HDR210 3/3，mpv 5/5，Flutter 定向 27/27。两秒 Main10 HEVC/AAC 合成 MKV 软件解码至 EOF（null VO/AO）；不是物理上屏或真实 Dolby Vision 测试。 |
| 新依赖、开发任务限制 | libbluray 最新源码已锁定，但 Windows 仍链接既有1.5.0 DLL；其他外部依赖和授权 Flutter SDK 编译输入复用。Windows 自动 task/create/list/clean 仍待开发；Linux入口除Windows分派外字节一致，不冒充本轮 Linux E2E 测试。 |

具体步骤和运行目录、构建产物与收据的边界见 [Windows QA 指南](WINDOWS-WORKSPACE.md)。W1 不关闭既有 HDR/DV、恢复、真实 NAS/原盘或 UI 问题；不发布本机日志、隐私锁、二进制或证据文件。


### 6.5 Windows W2 同源构建及基础验收（2026-12-29）

W1 的记录保留为历史，不覆写其收据。W2 实际编译的公开构建器为
`97fbd14`，mpv 为 `c183c06f14`，FFmpeg、libplacebo、CB1 保持
`b584bb5`、`71062fe`、`a25c947`；应用及授权私有源码的准确修订、
树对象和依赖锁记录于对应私有仓及本地收据，不发布私有源码或现场日志。
本节后续提交只记录验证及修复验证工具，不改写已经完成的实际构建源码身份。

| 跟踪项 | 本轮实际工作及结果 | 状态 / 后续 |
| --- | --- | --- |
| G-08 / P0 依赖迁移 | 新工程外部开发工具/依赖收据 12,439 个文件逐字节 SHA256 验证；10 份必需 pkg-config 元数据重定位，14 项真实 pkgconf 探测成功。Windows 使用锁定源码 libbluray 1.5.2 + 内嵌 libudfread，而非旧 1.5.0 DLL。 | 开发输入迁移通过；不声称全外部依赖 clean-room 重编。 |
| G-08 / P3 同源 native | 首轮从源码完成 FFmpeg、libplacebo、libbluray、HDR210、CB1、mpv 和 SDK（中断后同 generation 恢复，原记录留存）。最终 W2 仅导入本次已通过且源/工具/配置相符的三组件，271 个文件校验和重定位；HDR210、CB1、mpv、独立 P1 音频 DLL 及辅助程序重新编译。143 个 stage 文件、339 份 SDK 清单，真实 ABI 2.7、provider、mpv_create、同源 ffprobe/dovi_split、libbluray 实际加载通过。 | 基础 QA PASS，零旧 V8 对象；导入三组件不是宣称在后一 job 重新编译。 |
| DV-18 / 真实 helper | 最终同一 native receipt，真实 P1 trial/独立音频提供者、CB1 Master、原 Kodi GPU carrier 经编译、PE/延迟导入核对；null 音频 EOF 和双 epoch FEL 6/4 帧通过，物理入口禁用。 | QA 离屏通过；正式签名/TV-led HDMI 与退出恢复未验证，签名许可不变。 |
| 新构建问题：长路径 | 首版 MSVC C1083；失败的插件头真实存在，旧构建路径长达 266 字符。修正为任务绑定的实际短目录（同类头约 228 字符），不屏蔽插件；最终 Flutter 运行目录编译/直接 SDK 链接和实际 ABI/字节闭包验收通过。原失败收据保留。 | 已修复：构建器 `9ad8aed`。禁止用关闭插件或复制旧V8 DLL回避。 |
| 新验收问题：环境变量键 | Python Windows 字典的 SYSTEMROOT 大小写导致两份验收脚本拒绝，不是解码或 UI 故障。构建验收修复 `3c46450`、`04019d6`，应用验证器使用独立修复后的可信版本；保留实际编译源码和原失败收据。 | 修复后同一实际候选 basic-retry-02 六项全部通过；原静态 Dart 身份和真实 Python QA 验证器通过，原完整两条 Dart QA wrappers 本轮未再次运行。 |
| C02 / W01 基础 / W05 合成原盘 / W19 部分证据 | 合成 SDR 音画 null、FEL 六组 BL/EL 配对、合成未加密 BDMV 实际解封装/短解码均 PASS；原盘 source build smoke 24 帧到 EOF。真实应用使用隔离 profile 启动 8 秒，主窗口、隔离标记正常并正常退出。 | 仅基础和离屏范围。W01完整pause/seek/出屏、W05真实电影/电视、W19全HW矩阵不是本轮PASS。 |
| W02/W04/W12/W14/W15/W16/W20/W21、W-04/W-05 | 不进行实体输出切换、真实电影、双层性能/恢复及完整数值oracle矩阵。原 A/V 期限和 HDMI 恢复问题未因构建优化修复。 | 保持原问题开放，按对应失败版本/用例继续补测；未知物理恢复不降级安全要求。 |
| P4 构建效率 | 默认 jobs<=2，支持受测量预算的显式调整；FFmpeg LD/LDXX 真实互斥、CMake/Meson 链接池、Flutter native 阶段串行；FFmpeg 配置实际文件受控验证、Meson generation 试验、内容寻址 ccache 及 175 shader 冷/热/单改试验有独立证据。实现失效/pending拒用和精确无变更 no-op 合同。 | 增量子项已开发/验证；完整冷/改单文件/空跑全链耗时与实际 2C/8GB 无 OOM/交换未验。用户本次仅要求基础验证。 |
| C32 / W18 / P5 正式发布 | Windows适用便携合同专项11/11、独立发布资格合成用例9/9；开发运行目录独立，未生成ZIP。跨OS便携全测试历史有POSIX权限相关失败/错误；真实新机、正式签名、完整FULL、正式升级回退未验。 | 明确延后全量 W/P5 与正式发布。静态/合成通过不等于正式发布。 |
| 旧工程迁移 | W2实际构建配置、工具链、Meson/CMake及应用日志中未发现旧根路径引用；旧根因系统共享占用未能可逆隔离，未删除。 | 实际旧根不可访问的独立复核、清理仍待完成。不得用文本零引用替代隔离验证。 |

最终基础资格为独立补充收据中的 basic-retry-02 + isolated startup，不重写初始
失败 cohort。后续每次更新相同问题ID并注明真实复测结果；未重新执行的 Linux
基线、L-01 及全量 Windows 测试状态保持不变。

## 7. 每轮问题闭环记录模板

截至本次汇总共有 **81个功能基线（共同34、Windows22、Linux25）**、**46个问题/能力欠账（Windows12、Linux5、历史审查20、能力缺口9）**。附录另外列出全部113个应用自动化文件、U1 Linux实际执行45个Meson测试名、Windows V9 QA脚本索引。整理本文件未重新运行测试，结果引用U1或注明历史版本；以后每轮新增/更新执行记录并随提交同步。

| 字段 | 必填说明 |
|---|---|
| 问题ID/级别/开发状态 | 复用本文件ID，不重复新建；标已关闭/已实现待测/部分/规避/待开发/待定位/环境待验 |
| 首次复现版本 | 平台、分支、源码SHA、构建或签名ID、日期、触发用例、片源类型与输出/设备条件；未知可注明 |
| 现象/根因 | 具体步骤、错误、日志/验证证据；区分确定、高可信、候选、未知 |
| 修复方案/修改点 | 文件或模块、行为变化、范围、回退方式、临时措施撤销条件 |
| 修复提交 | 仓库/分支/commit，多仓分别列；构建标识不充当commit |
| 补测记录 | 原失败用例＋相关影响回归，执行版本/测试方法/正负例/实际结果；未测注明原因 |
| 最终结论 | 通过门槛、遗留和下一步。真实HDMI须软件EXACT和物理恢复双证据。 |

建议优先 W-05异常退出恢复→W-04 A/V调度→L-01退出生命周期→DV-03/04/05/06正确性和有界资源→DV-08/09源码与测试契约→其余能力扩展。每次迭代修复并补测后更新相同问题ID，而不是仅附新提交号。

## 附录A：应用自动化测试源文件清单

以下按应用U1 git ls-files 'test/*_test.dart' 生成；文件数不是断言数，完整套件使用 flutter test --reporter expanded。真实服务 integration 应在独立授权环境执行。
- test/core/error/error_handler_test.dart
- test/core/network/api_result_test.dart
- test/core/network/quark_cdn_proxy/cdn_http_range_source_test.dart
- test/core/network/quark_cdn_proxy/cdn_proxy_service_test.dart
- test/core/utils/log/talker_log_sanitizer_test.dart
- test/data/mappers/media_mapper_test.dart
- test/data/storage/player_settings_store_test.dart
- test/data/storage/preferences_manager_language_test.dart
- test/domain/usecases/media_usecases_test.dart
- test/file_media_info_dialog_test.dart
- test/frosted_playback_details_test.dart
- test/integration/danmu_source_config_live_test.dart
- test/integration/legacy_server_compat_live_test.dart
- test/playback_details_morph_test.dart
- test/playback_details_panel_test.dart
- test/providers/danmaku_disabled_test.dart
- test/providers/fly_narwhal_server_capabilities_test.dart
- test/providers/fly_narwhal_server_update_available_notifier_test.dart
- test/providers/manual_portable_release_gate_test.dart
- test/services/player/dolby_vision_decode_preference_test.dart
- test/services/player/dolby_vision_info_panel_test.dart
- test/services/player/dolby_vision_info_test.dart
- test/services/player/dolby_vision_mode_test.dart
- test/services/player/dolby_vision_policy_test.dart
- test/services/player/dolby_vision_session_switch_test.dart
- test/services/player/hdr210_asset_bootstrapper_test.dart
- test/services/player/hdr210_player_bootstrap_test.dart
- test/services/player/isolated_launch_profile_test.dart
- test/services/player/linux_cb1_watchdog_test.dart
- test/services/player/linux_dolby_vision_probe_test.dart
- test/services/player/linux_hdr210_catalog_test.dart
- test/services/player/linux_vulkan_hdr210_test.dart
- test/services/player/native_dv_enhancement_controller_test.dart
- test/services/player/native_player_property_hub_test.dart
- test/services/player/playback_refresh_test.dart
- test/services/player/refresh_matcher_test.dart
- test/services/player/refresh_probe_test.dart
- test/services/player/refresh_rank_test.dart
- test/services/player/windows_cb1_active_area_test.dart
- test/services/player/windows_cb1_route_test.dart
- test/services/player/windows_color_management_test.dart
- test/services/player/windows_dolby_vision_preference_test.dart
- test/services/player/windows_motion_management_test.dart
- test/services/player/windows_tvled_film_experiment_test.dart
- test/services/player/windows_tvled_p1_candidate_test.dart
- test/services/player/windows_tvled_p1_control_test.dart
- test/services/player/windows_tvled_p1_outer_ffi_test.dart
- test/services/player/windows_tvled_p1_trial_test.dart
- test/services/player/windows_tvled_v9_test.dart
- test/services/watch_time_tracker_test.dart
- test/services/window/hdr210_viewport_channel_test.dart
- test/services/window/main_window_lifecycle_controller_test.dart
- test/tooling/windows_bundle_contract_test.dart
- test/ui/cinema_settings_test.dart
- test/ui/display_output_capabilities_test.dart
- test/ui/emby/emby_catalog_test.dart
- test/ui/emby/emby_controls_test.dart
- test/ui/emby/emby_hierarchy_test.dart
- test/ui/emby/emby_library_switch_test.dart
- test/ui/emby/emby_session_expiry_test.dart
- test/ui/features/player/controllers/desktop_pseudo_fullscreen_controller_test.dart
- test/ui/local_media/local_history_bluray_resume_test.dart
- test/ui/local_media/local_library_test.dart
- test/ui/local_media/local_sources_test.dart
- test/ui/local_media/tvled_p1_candidate_test.dart
- test/ui/local_media/tvled_p1_preference_semantics_test.dart
- test/ui/local_media/tvled_p1_trial_test.dart
- test/ui/local_media/tvled_replay_test.dart
- test/ui/local_media/tvled_v9_stream_test.dart
- test/ui/player/direct_linux_controls_test.dart
- test/ui/player/direct_player_hdr210_e2e_test.dart
- test/ui/player/direct_subtitle_clearance_test.dart
- test/ui/player/dolby_vision_policy_panel_test.dart
- test/ui/player/hdr210_config_controller_test.dart
- test/ui/player/hdr210_dark_surface_style_test.dart
- test/ui/player/hdr210_settings_drawer_test.dart
- test/ui/player/hdr210_split_divider_overlay_test.dart
- test/ui/player/playback_source_controller_test.dart
- test/ui/player/player_danmaku_disabled_ui_test.dart
- test/ui/player/player_device_context_service_test.dart
- test/ui/player/player_initialization_lifecycle_test.dart
- test/ui/player/player_progress_builder_test.dart
- test/ui/player/player_screen_hidden_rebuild_test.dart
- test/ui/player/player_session_coordinator_test.dart
- test/ui/player/player_settings_menu_test.dart
- test/ui/player/refresh_diagnostics_test.dart
- test/ui/player/refresh_readout_test.dart
- test/ui/player/strm_direct_play_ui_test.dart
- test/ui/player/subtitle_control_flyout_test.dart
- test/ui/player/video_player_progress_bar_interaction_test.dart
- test/ui/player/video_viewport_adapter_test.dart
- test/ui/player/windows_cb1_alpha_test.dart
- test/ui/player/windows_cb1_fullscreen_test.dart
- test/ui/server_address_prefill_test.dart
- test/ui/settings/app_language_test.dart
- test/ui/settings/app_localizations_test.dart
- test/ui/settings/danmu_dandan_source_dialog_test.dart
- test/ui/settings/danmu_fallback_servers_dialog_test.dart
- test/ui/settings/danmu_relay_probe_test.dart
- test/ui/settings/font_scale_anchor_test.dart
- test/ui/settings/font_scale_row_identity_test.dart
- test/ui/settings/server_version_check_test.dart
- test/ui/settings/smart_skip_localization_test.dart
- test/ui/settings/tag_language_routing_test.dart
- test/ui/settings/ui_font_scale_test.dart
- test/ui/shared/celebration_simulation_test.dart
- test/ui/shared/cinema_catalog_contrast_test.dart
- test/ui/shared/donate_dialog_test.dart
- test/ui/shared/filter_box_default_test.dart
- test/ui/shared/gif_info_test.dart
- test/ui/shared/yu_workspace_icon_test.dart
- test/ui/widgets/window_caption_refresh_button_test.dart
- test/widget_test.dart

## 附录B：U1 Linux mpv Meson 45个实际执行用例

本名单来自匹配CB1 SDK构建；Windows Meson配置不同，不直接套用。
- mpv:chmap
- mpv:gl-video
- mpv:json
- mpv:linked-list
- mpv:timer
- mpv:format
- mpv:hdr210-dovi
- mpv:dovi-pair-identity
- mpv:cb1-placement
- mpv:language
- mpv:codepoint-width
- mpv:paths
- mpv:avio-crypto
- mpv:swresample
- libmpv - mpv:libmpv-test-file-loading
- libmpv - mpv:libmpv-test-options
- libmpv - mpv:libmpv-test-aes-ctr
- libmpv - mpv:libmpv-test-eng_default.mkv
- libmpv - mpv:libmpv-test-eng_default_forced.mkv
- libmpv - mpv:libmpv-test-eng_forced_matching_audio.mkv
- libmpv - mpv:libmpv-test-eng_forced_matching_audio_region.mkv
- libmpv - mpv:libmpv-test-eng_forced_no_matching_audio.mkv
- libmpv - mpv:libmpv-test-eng_forced_always_audio.mkv
- libmpv - mpv:libmpv-test-eng_no_default.mkv
- libmpv - mpv:libmpv-test-locale.mkv
- libmpv - mpv:libmpv-test-locale_forced.mkv
- libmpv - mpv:libmpv-test-locale_complex.mkv
- libmpv - mpv:libmpv-test-multilang.mkv
- libmpv - mpv:libmpv-test-multilang2.mkv
- libmpv - mpv:libmpv-test-multiprogram.ts
- libmpv - mpv:libmpv-test-sdh_default
- libmpv - mpv:libmpv-test-sdh_default_harder
- libmpv - mpv:libmpv-test-sdh_mixed
- libmpv - mpv:libmpv-test-sdh_mixed_harder
- libmpv - mpv:libmpv-test-sdh_all
- libmpv - mpv:libmpv-test-sdh_all_harder
- libmpv - mpv:libmpv-test-sdh_mismatch
- libmpv - mpv:libmpv-test-sdh_mismatch_harder
- libmpv - mpv:libmpv-test-sdh_null
- libmpv - mpv:libmpv-test-sdh_null_harder
- libmpv - mpv:libmpv-test-sdh_null_text
- libmpv - mpv:libmpv-test-sdh_null_text_harder
- libmpv - mpv:libmpv-encode
- libmpv - mpv:libmpv-test-lavfi-complex
- libmpv - mpv:libmpv-lifetime

## 附录C：Windows V9 QA 源文件入口索引

此索引不是实际执行清单。路径相对于 hdr210/dv-qa/tvled-v9，按各脚本注释/README明确其只读/离屏/实体模式和参数。**不要一键运行全部脚本**，实际显示切换须现场授权。
- Invoke-V8NativeLogged.ps1
- build-app.ps1
- build-candidate-locked.ps1
- build-fixed-drs-audit.ps1
- build-kodi-pattern.ps1
- build-movie-locked.ps1
- build-retained-locked.ps1
- build-stream-locked.ps1
- build-stream15-locked.ps1
- build.ps1
- p1-app-preflight-native.ps1
- p1-app-trial-launch-test.cpp
- p1-archive-local.ps1
- p1-audio-probe.ps1
- p1-control-test.cpp
- p1-disc-replay-test.cpp
- p1-disc-replay-test.ps1
- p1-entry-gate-test.cpp
- p1-joint-offscreen.ps1
- p1-joint-realhost-audit.ps1
- p1-mpls-seam.ps1
- p1-mpls-test.cpp
- p1-mpls-test.ps1
- p1-owner-lifetime-test.cpp
- p1-owner-release-test.cpp
- p1-owner-release-test.ps1
- p1-publish-offline.ps1
- p1-shadow-native-optical.ps1
- p1-shadow-optical-test.ps1
- p1-shadow-optical.ps1
- p1-supervisor-ipc-mock.ps1
- p1-supervisor-native-shadow.ps1
- p1-supervisor-observer.ps1
- p1-supervisor-test.cpp
- p1-supervisor-test.ps1
- p1-trial-build.ps1
- p1-trial-channels-test.cpp
- p1-trial-channels-test.ps1
- p1-trial-reply-pump-test.cpp
- run-candidate-once.ps1
- verify-candidate-preflight.py
- verify-movie-bridge.py
- verify-retained-clip.py
- verify-stream-preflight.py
- verify-stream15-preflight.py
- verify.py
- workspace/qa/build-v9-windows.ps1
