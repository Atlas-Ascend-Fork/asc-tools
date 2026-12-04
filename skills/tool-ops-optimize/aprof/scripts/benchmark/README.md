# Benchmark 接入

各命令从 AProf 技能目录运行，`scripts/` 相对于该目录。

## 公开任务与评测

只接收当前一题的公开 tar 包、已清理冻结 skill、允许的 SDK/公共依赖，以及自己的候选与过滤反馈。使用 `scripts/benchmark/cli.py export-package --archive PACKAGE --sha256 CONTROLLER_PIN --output NEW_TASK` 检查并展开原公开包；哈希必须由控制侧可信绑定提供。公开任务和 D_clean 分别绑定 package.json，不借用旧 D 的 qualification 身份。

阶段编号与公开任务 round 分开记录。使用同一 FLOW 协议，P 定案前可请求 O 技术核验；P 提交目标 execution 和绑定 Action，O 提交真实实现。每次 skill 修订后的正式验证从 D_clean 和新上下文重新生成；自己的候选迭代与跨 skill 学习分别记账。

当前没有经过验证的全工具隔离传输。用户已明确接受全宿主权限时，控制侧可使用 `propose --agent-backend host_collaboration_audited` 准备单题输入；补齐当前模型和基线证据后，用 `scripts/dpo_flow.py start` 开始按需 DPO。所有任务文件操作通过控制侧提供的 command route，记录命令与输出；O 核验只读源码，最终 P 必须在源码修改前提交。此模式始终标记 `audited_full_access_not_strict`，不声称约束了独立宿主工具。发现答案访问则作废该次尝试。严格模式和旧 host_collaboration 入口仍拒绝执行；声明字段、工作目录和 fresh context 不能成为严格隔离凭证。私有评测仅由控制侧执行，agent 只读取过滤反馈。

正式验收沿用 `benchmark_capability_median_v2`：全部 mandatory 用例和 8 copies 的原生检查、原冻结 targets/guards 与窗口、paired_task 5+规则允许的一次定向补5、ABBA/BAAB、cold L2，每个冻结性能用例 C≤1.10S。定向能力按公开 metric/op/limit 和实际执行证据判断。不增加通用 D/C 门槛，也不要求参考实现的 API。

通用算法、SDK 片段和有独立来源的完整算子示例可以收录；记录适用条件、变化时的调整项、同步/边界/资源约束、版本来源和验证范围。较长代码按需放入随 skill 冻结的 examples/ 或 references/。禁止把同题答案、历史成功 patch 或题目到参数的映射改名、拆分后收录。隔离与源码审计尚未通过的内容不能发布。
