# P1 native typed display phase RELEASE（v2 journal）

这次仅修改 P1 disarmed transport、新增 journal schema 和只读观察器，不改任何已批准旧 V9/固定 55s 包、冻结 Kodi、原始脚本或历史日志。真实物理入口继续禁用。

## 双角色阶段证明

* RoleWork::sample 的 WorkSample 在现有 observed、sample_ms、healthy 后新增 DisplayPhase phase、Digest target、uint64_t phase_epoch。owner/observer 必须填入从本角色实际观察得出的同一阶段、目标与摘要，controller/watchdog 健康证据可保留 unknown。普通 source seek/epoch 或 UI 自报不能当显示 phase。
* DisplayPhase::origin=1、ready_sdr=2、tagged_live=3，epoch 与这三阶段相同；同阶段可续期，只允许逐阶段转换。初始必须 origin（state=该 session 完整原始 baseline digest）。不允许直接跳到 tagged 或把 ordinary 当 mode7。对于当前严格 HDR42212 原始显示，observer::Snapshot.ordinary_exact(target,baseline)、ready_sdr_valid(target)、carrier_valid(target) 可作为三种**软件证据**的各自条件，且必须 fresh(now)。ready_sdr 需要非受标原时序+SDR/legacy OFF/RGB8 Full/HDR WCG off+固定 VRR；tagged 则另需受标时序 + mode7 + 已列举的软件状态。都不是物理画面认定。
* 只允许 challenge → proposal_ack → observer COMMIT 在一次序号内看到同样 phase/epoch/target/state。逐阶段转换在 owner 收到经过验证的当前 RELEASE 后由它的相应原流程完成，下一轮握手才观察变化后的阶段；不允许一次序号中变化冒充一致。
* SignedSample 的 phase/target/epoch 连同真实 process identity、Key nonce/run、grant seq/deadline、role、purpose、真实采样始终受 HMAC 保护。最后 owner RELEASE HMAC 还覆盖 owner 在本轮实际签出的 proposal_ack 原样本，以及独立 observer 本轮真实 COMMIT 的完整签名样本。父 transport 已使用各私有角色 key 验证；owner 独立检查自己的旧签名样本字段完全一致，并检查由已认证同一 supervisor 提供的 observer 样本。父不能把普通媒体控制输入当角色证据。
* owner 自己收到 RELEASE 之前 Context::phase_proof() 返回 nullptr。该 getter 只在当前精确 owner、已 HMAC 校验的本轮 release、实际有效 seq/deadline、双样本 1000ms 内、无 STOP 时有效。调用 owner 的本地独立 raw GET 取得 phase/state/target，再用 proof->matches(now,expected_phase,expected_epoch,expected_target,owner_current_state_digest)；任何不符不启动对应物理阶段。初始 ordinary/origin 不可能通过 tagged proof 核对。阶段证明只在此轮短时有效，也不允许在 STOP 后作为授权重放。
* journal 新记录以 YU-P1-LEASE 2 标识，其余基础字段保持；额外字段包含 pair SHA、phase epoch、owner/observer 采样时间、phase class；owner/observer canonical state 摘要一致。owner_release 必须在全部 non-owner 实际 COMMIT ACK 之后、owner RELEASE 之前持久化。如果 journal 写失败、晚于有效窗口、STOP 在 flush 与发送之间出现，则不发 RELEASE。缺少最终 owner 回执/回调 marker 的 release intent 不是实际发布，也不能让下一进程从旧 journal 获取授权。已有 v1 历史不改、不自动迁移或复用；生产固定 pending 已存在即拒绝，无自动回放/清理。

## 验证

原 P1 lease 32589 断言仍通过；P1 native shadow 168 真实多进程及相位/重放断言，14 场景；只读 V9 observer 58 合成断言。物理命令 rc64。
* 三阶段 origin -> ready_sdr -> tagged 的真实子进程握手模拟通过；旧 seq/session、MAC 样本字段篡改、phase/target/时间冲突、missing proof、同 seq 中 phase 漂移、origin 跳到 tagged、before-release STOP、journal fail，均拒绝。原 owner 恢复/UNKNOWN 与旧功能未退化。
* 14 份新 p1-supervisor-native-shadow-15480-*.log（历史文件原样保留），独立校验 v2 SHA 链 81 entries / 11 release 证据；正常3阶段 journal class [1,2,3]。第13例 journal fail 无 release 意图；第14例持久化 release 意图后 STOP 发生但无实际 owner release 回调 marker，恢复只为 mock。
* 由于电视断开，不调用真实 profile/driver/HDMI GET/SET。本文件/接口只是 shadow 联合版本准备，严禁据此宣称真实接通信令/电视可恢复。
