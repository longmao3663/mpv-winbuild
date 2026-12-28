# P1 持续播放监督租约（离屏开发）

独立 C++ 监督组件，不替换现有 V9 固定 55s owner，不接实际 HDMI，不能用作实物验收。四角色进程/通信实验只有 mock 健康状态和恢复回读，**physical_authority=false**；不得将模型/仿真结果当成电视成功。

## 接口与时序

- p1-supervisor-lease.h（Lease）：一次经外部明确授权并消费的 Binding，含随机 nonce/run、实际 HDMI target digest、完整初始状态 digest、授权 digest；owner、controller、observer、watchdog 四个互异且同 Windows 会话的真实 PID、创建时间、镜像 digest。新会话不得继承上次未完成的 journal、随机 nonce、grant 或 owner 句柄。
- 所有 arm/renew/poll/finish 由单协调事件循环调用；独立急停线程、解码/IO worker 仅用 urgent_stop / current_public_state / cancelled。Auth 必须从固定身份、专用私有信道和会话认证得出判断，不能相信普通播放器控制输入的 PID、状态位或调用方自报权限。Clock 是单调 GetTickCount64，绝非视频 PTS。 Journal 必须先独占创建并 FlushFileBuffers；已存在 pending 必须阻止任何自动重入、跨进程恢复或重放。这里不清除任何旧证据，也无重启自动恢复授权。
- arm / renew：3 个新认证回执确认同一 nonce、run、target、上一 grant 的 seq+deadline，owner/独立 observer 的实际同一输出摘要，健康、时间不过期。写入 proposed lease 后，把 proposal 发送给三角色。必须再收到三角色真实 grant ACK 调用 acknowledge_grant，且 ACK 日志持久化完成，才能发布 effective deadline；过期、时钟回退、写入失败、信号冲突等一律停止。初始未 ACK 不允许 Present，续期未 ACK 时只保留旧 deadline。即使在 Flush 阻塞中超过旧期限也绝不延长。
- 每次租约 TTL 3s，建议 250~500ms 心跳；每份采样 1s 内，延长最早间隔 250ms，独立读超时/过期检查。会话硬上限 6h，必须在一次外部批准的实际范围内（不是本模块自动批准 6h）；用户暂停和 media seek epoch 不会隐式延长有效期。窗口失焦、大小/设备条件改变，不完整 observer 读数必须触发停止，不允许隐式重入。
- current_public_state(now,boundOwner,target) 只读原子快照；cancelled 同样只读，不会续租。执行 Present 前后、任何设备调用及 IO 阻塞都要遵守；它不保证已经阻塞的驱动操作能被强制中止。独立 urgent event / 角色退出或原生 watcher 超时优先于媒体管道，普通 STOP 文本只是额外幂等取消；不允许一条普通控制命令获取物理权限。
- urgent_stop 不依赖日志、媒体循环或显示器读数。原 owner 独自 claim_restore，证明当前 caller 就是原 owner（不是其 PID 字面量），一次 claim，不允许第三方或新进程接管 setter。原有恢复顺序由原 owner 执行，不在此模块。owner 死亡、恢复读数不完整或超时 -> UNKNOWN，人工处理，不自动重试/切换。恢复完成必须收到 owner + 独立 observer 新认证回执，均对应完整原 baseline、STOP token 和当前租约；EXACT 仅软件比对，不会声称电视图像成功。物理确认永远为 false。

## 独立编译

在本目录执行 .\p1-supervisor-test.ps1 与 .\p1-supervisor-ipc-mock.ps1（固定 MSVC 14.44.35207 和 SDK 10.0.26100.0，使用此前批准的 qa/v9-core15，现有 tvled-v8-p6-owner-session.obj 供 mock 启动工具复用，不改源文件）。

- 32,589 本地断言：3 小时虚拟时间、10,800 次两阶段续租；无心跳、到期、硬上限、迟到 ACK、读数篡改/目标漂移、过期样本、时间回退、journal 失败、中断、重复停止、owner 退出、observer 失效、原 owner/错误恢复权、恢复读回不匹配、独立 Win32 event 等。测试具备标准物理请求的拒绝（rc64）。
- 92 原生进程断言：每轮实际启动 4 个角色，使用原 P6 的 suspended spawn + 精确继承句柄 whitelist、真实进程出生时间和镜像 SHA；每角色独立匿名映射和事件、随机私有 key、请求/回执 HMAC 绑定所有数据和实际角色。正常 STOP、旧序号导致 owner 自然退出、续租过期三个用例。每次真实 grant ACK 后才提升租期；mock STOP/timeout 可软件 EXACT（原 owner+observer 回读），owner 死亡 UNKNOWN。新 watcher 在 supervisor 中独立于解码/UI，等待私有急停事件和各角色 retained process handle；它不运行显示控制。
- 三份真实增量 journal 由 FileJournal CREATE_NEW、单一 writer、write-through+显式 flush、逐条 SHA256 链，独立核验 20 条记录。状态顺序：armed/proposal, ACK, renewed/proposal, ACK, STOP, claim+exact 或 UNKNOWN。
- mock journal 文件名 p1-supervisor-ipc-19096-26610359-0.log、p1-supervisor-ipc-19096-26611062-1.log、p1-supervisor-ipc-19096-26611656-2.log。可重新生成不同名字，历史日志不覆写、不自动清理。生产必须使用固定 target pending 文件、已有 pending 拒绝；任何准备/ACK 中途终止，旧记录作为未处理事件保留，不由新进程读取为授权。
- 未验证生产级独立 guardian 进程的权限认证/共享 stop 传输；fixture transport 与真实 owner/observer 对接、固定目标 journal 封存规则、独立 watchdog、运行时与媒体/UI 接线及真实显卡、电视显示恢复仍需联合验收，不是旧物理候选的替代。
