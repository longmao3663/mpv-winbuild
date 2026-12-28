# P1 native shadow 角色传输（冻结 ABI）

不含真实硬件入口、不修改 Kodi/旧 55 秒版本或原图包。通过 p1-supervisor-native-transport.h 注入单独角色工作回调，真实 Windows 子进程与私有句柄通信，用于联合 shadow 版本。physical_authority=false。

## 接入

源文件中 include p1-supervisor-native-transport.h；链接既有 tvled-v8-p6-owner-session.obj 和 bcrypt.lib（使用其实际 suspended child 启动、继承 handle whitelist 与真实进程 identity/sha256 辅助函数）。

* 角色入口仅识别 --p1-native-shadow-role；wmain(argc,argv) 此分支构造自己的 RoleWork 实现，调用 native::role_entry(argc,argv,work)。正常传输中不能从普通媒体命令启动这个分支；验证要求 inherited mapping/event、父/子真实 PID/创建时间/会话/镜像、nonce、每个角色私有 HMAC 双向证明。外部真实镜像 SHA 必须来自已锁构建，shadow 测试唯一例外是对自身计算 hash。
* RoleWork API: initialize(const Context&) -> bool，sample(const Context&,Cmd,Purpose) -> optional<WorkSample>，committed(const Context&) -> bool，stop_requested(const Context&) -> void（均 noexcept）。WorkSample 是独立实际观察的 digest、真实单调采样时间、健康状态；模拟 fixture 使用本角色独立状态机生成摘要，正式 observer 应使用 p1-supervisor-observer.h 的完整 GET 证据；不可采用用户偏好、其他角色代填或缓存读数。sample 必须在 1s 内，传输超时 800ms；较慢工作阻塞时没有 ACK，独立急停仍有效。Context 包含角色 identity、key、私有 stop event、retained parent handle 和仅本角色观察到的 effective deadline；cancelled() 为只读。commit/release 回调本身不构成真实硬件授权，且本组件没有普通媒体控制通道。
* 协调层 NativeClock clk; native::Group group(clk); auto b=group.start(key,expected_image_sha,budget_ms); 创建固定 target pending FileJournal（CREATE_NEW，已有/未确认 pending 一律拒绝，任何测试结果不自动删除），Lease lease(*b,journal,clk)。Group::cycle(lease,true) 建立第一阶段，后续有限 heartbeat group.cycle(lease,false)，绝不可由 media seek/PTS 自动调用。Group::current_public_state(lease)/cancelled(lease) 加入真实四角色有效 release + 独立 event gate，比单独 Lease::current_public_state 更严格。owner child 的 Context.cancelled() 是另外的本地门；实际 Present 必须同时满足。
* 顺序：4 角色 challenge（仅 owner/controller/observer 参与 Lease 新健康比对） -> durable proposal -> 4 角色 proposal_ack -> 三角色 durable acknowledged -> controller/observer/watchdog 的真实 Commit HMAC -> durable owner_release -> 专门另一个 owner RELEASE HMAC（最后一步）。owner 的 committed 回调在其他角色真正 commit 和持久化 release 后发生。中途任一失败不得将新 proposal 当有效，立即 STOP。
* 独立 watcher 线程调用 group.watch(lease)，监视各 retained process 和 urgent/owner-stop event；用户 STOP、普通 IPC 失效或任何超时需先 group.stop(lease,reason)/专用 urgent event，stop latch 不依赖文本控制、日志或媒体线程。即使 parent 不运行 watcher，子进程本地到期/parent 丢失也会真正触发私有 stop event；watchdog 只发信号、不做 setter。停止前后不得使用进程 kill 或启动其他 recovery owner。
* group.restore(lease)：同一 stop token -> 原 owner 认证 CLAIM（无恢复副作用） -> Lease 一次 claim_restore -> 原 owner 恢复回调 -> 独立 observer 完整原 baseline digest -> software EXACT 或显式 UNKNOWN。若下一轮 grant 只提交 proposal 但未释放，原 owner 可能仍有上一个有效 grant；STOP 后最多一条未释放 proposal 的序号允许出现在恢复证明，不会延长 child local lease。真实恢复调用顺序仍须独立原 Kodi owner 掌控；不允许替换进程、重启后复用旧 token、自动重试 setter。owner/observer 死亡或证据不足就 UNKNOWN。物理画面始终未确认。

## 验证

现有 VS/SDK 与 qa/v9-core15 下运行 .\p1-supervisor-native-shadow.ps1（另运行 p1-supervisor-test.ps1 回归原 Lease）。测试 67 个真实进程断言，旧 32,589 项通过；所有物理命令 rc64。五轮：
1. 真实 urgent event，原 owner/observer 模拟回读 exact。
2. 父 watcher 不启动且无心跳；子进程本地 lease 计时到期自行触发 stop，mock exact。
3. 已发布后的 owner callback 故意失败/退出：UNKNOWN。
4. observer 拒绝最初 COMMIT，持久日志没有 release，实际 owner 回调 marker 不存在，UNKNOWN。
5. watchdog 拒绝第二轮 COMMIT，第二次 release/marker 不存在；旧 owner 仍执行一次模拟恢复，observer 独立回读 exact。
五份持久 journal p1-supervisor-native-shadow-2336-27488109-1.log、...27488984-2.log、...27492687-3.log、...27493359-4.log、...27493562-5.log 独立校验35条 SHA256链。路径均为已批准 QA 目录，不覆盖原证据。

未实现/未验证：真实媒体 owner 回调独立线程与普通控制 endpoint 交接、真实独立观察器 GET/HDMI/恢复、电源/驱动挂死后的物理画面；已断开电视不执行硬件测试。生产应另外确保固定 pending reservation、旧未解决记录禁止新入场以及真实 APP/owner/observer/watchdog 完整接线。不能把模拟 EXACT 当 Sony 激活或恢复。
