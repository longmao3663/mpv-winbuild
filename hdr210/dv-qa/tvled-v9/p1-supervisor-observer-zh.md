# P1 固定输出只读观察器（disarmed）

原生 TV-led 活动期不能直接复用 readComplete()：其 baseline(false) 会拒绝低 16 位 DOLBY_VISION_TIMING_STATUS 标签。此头文件将普通原状/恢复的完整读回和活动期 raw GET 连接，但不增加任何设置操作。

集成：在新候选生成的 realowner-stream-fixed-drs.inc 和 ow 命名空间别名之后 include p1-supervisor-observer.h。调用者必须在独立、已核验镜像/创建时间和私有信道的角色内运行它，并从实际 retained owner 得到绝对镜像路径；不能用观察器自己的 EXE 名、普通媒体命令或用户输入替代。GET 可能阻塞；观察器不能在媒体/urgent STOP 线程执行，超时无 ACK 由有限租约处理。

* capture_original(pinned_owner_abs_path)：先只读 DRS 校验（kodi.exe、命名 profile、实际影片 owner 完整路径都不能冲突；base VRR 枚举必须是旧准入范围，未知/访问拒绝失败），读取冻结 readComplete + 原生 raw GET，目标和所有原始字段一致才返回 Captured。记录采样开始/完成，不超过 1000ms；绑定真实目标摘要和 canonical_state(original.state)。
* target digest 同时绑定 Windows adapter LUID/target ID、NV display ID、GDI 名、monitor device path；变更任一均不能续租。状态摘要按原 sameComplete/matchBaseline/equalTimingStrict 涵盖所有色彩/HDR/时序/VRR 字段；保留原 mastering_display_data 的 memcmp 语义，不哈希任意 struct padding。
* sample(original.state, original.target, pinned_owner_abs_path)：2 个新且完全一致的 raw GET（受控读取全部 NV HDR、color、timing、OutputMode、VRR，Windows advanced-color info 和绑定 HDMI 路径）。有冲突、未知、目标变化、不可判定、VRR 非 0 或超过 1000ms -> UNKNOWN/STALE，绝不猜测/补零。活动 carrier 需要同时 mode7、受标 timing、与原相同的具体时序参数（只容许 status 改变）、HDR RGB8 Full、transport RGB8 Full、Windows SDR/8bit 且 HDR/WCG off、OutputMode SDR、VRR 四位均清零。任一项独立满足不足以宣称 TV-led。当前是保守条件，未有本次 live 样本，不自动放宽。
* 普通恢复仅 ordinary_exact(expected_target, original_digest) 才可发完整基线软件回执；活动只允许 carrier_valid(expected_target)。二者都要求 fresh(GetTickCount64())。本模块不会签发授权/MAC、执行恢复、动态修改 VRR profile 或证明物理图片/电视 OSD；实际绑定与签发必须由新 supervise 私有进程 transport 负责。
* build .\p1-supervisor-observer.ps1：使用现有 stream15 缓存及固定 adapter，生成输入若存在必须字节一致。完整 host TU disarmed 编译链接，54 合成断言覆盖真实代码分类、baseline 摘要字段、目标 identity、四 VRR 位、标签/legacy7 混淆、格式、时序和 GET 不一致/迟到；物理 CLI 拒绝 rc64。没有调用真机 GET、也没有向显卡/电视写入。实际观察器需在联合版本的真实电视测试前另行授权、获取当前基线和 activity 证据。
