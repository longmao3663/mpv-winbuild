# P1 original owner FINALIZE（离屏）

原 Kodi 退出恢复可持续数秒。P1 原先普通角色消息 800ms 限制不能充当恢复总时限，也不能在 owner 还执行时宣布已经复原。此版本仅新增受 STOP token 绑定的恢复协议，不触碰真实 HDMI，不扩大已有 build/physical gate。

## 时间与原 owner 生命周期

* 所有普通 challenge / proposal / commit / release 保留 800ms 上限。
* claim、recover、finalize、verify_final 共用同一个绝对 monotonic STOP_time+8000ms 恢复窗口；每次等待只用剩余时间，既不续租，也不为下一阶段重新计时。Context::recovery_deadline() 仅在已经认证 STOP 绑定的该几个回调中暴露这一绝对截止，普通/未认证 stop_requested 为0。原 owner 每一步恢复和等待应检查此值，迟到时不启动新的 setter。驱动调用已经阻塞时不能声称可取消；父超时明确 UNKNOWN，不发补救/跨 owner setter，也不杀进程。
* 原 owner 收到 claim 同一 STOP+session nonce+target+scope，唯一 claim_restore。Cmd::recover 返回本角色实际完整原 baseline 读回；独立 observer 单独原 baseline GET 返回另一个 HMAC 证明。两份恢复回执应填 WorkSample 的 phase=origin,target=actual observed target,phase_epoch=1，state=完整实际原 baseline，timestamp 实际读取时间；claim 可以只返回准备态的证明。
* Group::restore 先严格验证上述双回读，持久化一次 Kind::finalize_ready 的 recovery pair SHA、同样 baseline digest、两份 sample 时间、scope。若任何证明无效或写入失败，绝不发送 FINALIZE。AFTER actual owner+observer confirmation，才发送 HMAC 认证的 FINALIZE（携带两份完整原值证明）；owner 核对自己的真实前次 recover sample 字节完全一致，验证 parent 认证 observer 证明、nonce、seq/STOP、target、baseline、freshness。Context::recovery_proof() 仅在同 owner 的 FINALIZE callback 中存在，默认 RoleWork::finalize(context) 返回 false。实际 owner 要在函数内先做自己的 fresh readback 并 proof.matches(now,actual_target,actual_state,stop_word) 确认，再执行明确通过原 owner 约束的 teardown；不允许替换或借助其他进程。
* FINALIZE callback 后 owner 的 sample(Cmd::finalize,Purpose::restore) 必须再读完整原 baseline，然后 observer 的 Cmd::verify_final 独立重读；检查仍处于绝对恢复时间内。Lease::finish_finalized 仅在持久 finalize checkpoint 和两份新认证的 exact readback 均成立时报告 software EXACT。不能将初次恢复 proof 重放为最终结果。都不保证 Sony 的实际画面，此协议不把任何软件确认升级为物理。
* 同一 owner 的回调一次性、重复 FINALIZE/错 scope/失效 MAC/逾期请求都拒绝；UNKNOWN 保留 journal，绝不自动重试、清除旧 pending 或制造新的恢复 authority。

## 模拟测试

固定已批准 QA 缓存，.\p1-supervisor-native-shadow.ps1 与 .\p1-supervisor-test.ps1。Native 角色实际用同一程序子进程，mock only，角色实际执行 synthetic callback（包含 finalize marker），不操作 NVIDIA/Windows 显示、音频或外部设备。旧 32,589 租约断言保持通过。新增负例为第一 observer baseline 错、final observer 错、owner FINALIZE 拒绝、整个8秒绝对窗口超时、FINALIZE durable journal 写失败、证明篡改/重放/迟到；通过的长恢复示例 mock 2200ms，旧 800ms 普通限制保持。在实际屏连接并获得独立批准前一律物理入口禁用。

最终实际离屏执行：280 项 native real-process 断言，20 场景；最新 QA p1-supervisor-native-shadow-18220-*.log 20 个 journal，140 条 v2 SHA 链独立校验、其中11个完整双回读 finalize checkpoint，所有软件 EXACT 均包含 checkpoint，错误 final 回读与 FINALIZE 拒绝均 UNKNOWN。无 HDMI、DRS、声音操作；物理请求 rc64。
