# 任务内增量记忆与按需交接

3.7.0 的 [DPO 交接器](../scripts/dpo_flow.py) 直接调用 runtime_memory.py。每阶段默认读当前请求的 handoff.md、任务规范、实际父源码/当前最佳、最新反馈和本轮必要的 decision.json。handoff 由**当前状态摘要＋本轮增量引用＋证据索引**组成。完整历史留在磁盘，按 ID 或关键词展开；不默认读取所有旧 P、learning 和测量全文。

## 只输出本阶段决策和变化

D/P/O 和 P 的 review 用途返回 [FLOW](../dpo/FLOW.md) 对应 JSON。公共 summary 至多 1,200 字符，memory_delta 只提交新增/修订命题，没有变化为 []。D/P/O 直接输出影响下游选择或实施的新增内容；R1–R4、竞争解释等是内部分析工具，不逐项展开。decision 的明确字段和整体字符上限分别为 D 8,000、P 12,000、O 9,000、review 4,000；额外字段和嵌套报告拒绝保存，不截断正文。必要语义、同步、资源条件保留一次。

不返回整份 model_markdown、learning_markdown 或 local_hotfix_markdown。任务规则变化用 kind=rule；learning、模型视图和表格由脚本生成。

```json
{"id":"H-broadcast","kind":"hypothesis","status":"refuted","text":"该改动未改善已登记目标 case。","scope":"本轮候选的目标 case；不推及所有广播实现","evidence":["R03.feedback","R03.performance"]}
```

命题 ID 跨阶段、跨轮复用；kind 为 fact/hypothesis/plan/rule，同一 ID 不改 kind；status 为 active/supported/refuted/unknown/superseded。一次最多 8 项变化，每项正文 600 字符、范围 200 字符、证据 ID 8 个。原始测量和源码保留在真实证据中，按 ID 引用；不另写完整长报告供下游默认阅读。

证据由控制器登记；索引只列实际文件。例如 R03.parent、R03.baseline、R03.source-freeze、R03.feedback、R03.performance。supported/refuted 至少引用一项工具或源码证据，阶段自己的判断不能证明它自己。SDK/探针通过 FLOW 的 register-evidence 登记，把返回 ID 交给当前 O，不改写已派发输入。

命题绑定产生时的父/候选源码。失败候选的判断不自动成为当前最佳事实；当前最佳与本轮实际比较父源码分别保存，不能把所有 speedup 都标成相对初始基线。

## 控制器保存的文件

持续优化各轮必须使用相同 task_root、固定 memory_mode 和不同 round_id。省略 task_root 时为单 flow 独立记忆，**不会**自动读取其他 flow 的历史。旧格式任务保留原控制器恢复，不隐式迁移冻结实验。

| 文件（相对 task_root；flow 可在其他目录） | 职责 |
| --- | --- |
| memory/flow-task.json、memory/flow-state.json | 固定任务/模式，当前最佳、已完成轮次和唯一活动 flow |
| memory/parents/Rxx/、rounds/Rxx/start.json | 不可变实际父源码及身份 |
| flow/input.json、flow/inputs/ | 本轮输入副本、权限、预算、技能身份 |
| flow/state.json、NN-role-purpose.request/response.json | 唯一 pending、真实 agent ID、按序接受的不可变回执 |
| rounds/Rxx/memory-stage-index.json | 按请求顺序登记增量，保留多次 P/O，不能按角色覆盖 |
| rounds/Rxx/NN-role-purpose/response.json、memory-receipt.json、decision.json | 响应、源码绑定及不含 memory_delta 的决策投影 |
| 同目录 handoff.md、handoff.json | 有界默认阅读内容及三部分引用；派发后保持不变 |
| 同目录 claims.json、evidence-index.json | 按需查询的完整索引，不默认展开 |
| rounds/Rxx/diagnostic-input.json | 脚本在 D 前投影指标、配置、日志状态与源码 ID；原始证据按需读 |
| flow/builds/NN.json、外部 build/source 与日志 | 每次完整构建的源码、配置、实际错误和产物绑定；失败也保留 |
| flow/source-freeze.json、flow/generation.json | 冻结候选与不可变生成证明；失败候选没有 generation |
| flow/outcome.json、evaluation-receipt.json | 宿主工具的真实评估与源码/结果/证据绑定 |
| rounds/Rxx/feedback.json | 真实结果投影，保留实际比较父源码 |
| learning.md、model-after.md、任务根 task-model.md | 脚本由已提交增量生成的可读视图 |
| round_summary.csv/json、round_case_metrics.csv/json | 逐轮/逐 case 结果；失败、缺失或无效值为 NA |

默认摘要最多展开 12 条有效/未知判断和 8 条反证，交替选择，总上限 12,000 **字符**。未展开数量及索引入口明确列出，原记录不删除。这不是实测 token 节省比例。

```sh
python scripts/runtime_memory.py RUN/rounds/R04/02-P-decision/claims.json --id H-broadcast
python scripts/runtime_memory.py RUN/rounds/R04/02-P-decision/claims.json --search broadcast --limit 5
python scripts/runtime_memory.py RUN/rounds/R04/02-P-decision/evidence-index.json --id R03.performance
```

## 恢复、反馈与下一轮

阶段就绪条件见 FLOW。D 等任务/源码模型/基线证据，P 等 D，O 核验等 P 草案，P 恢复等 O 答复，O 实现等 P 定案。每次仅一个活动请求，已经 bind 只返回 wait。脚本保存/修复派生视图，不创建轮询 agent。

O 内完整设备编译和最终链接成功、凭证匹配最终源码/配置后才冻结并返回 validate。普通编译失败回到同一 O、同一请求修复，每次源码快照和日志保留；默认最多三次。宿主复用匹配产物进行正式正确性，沿原协议采集机制和配对测量，把**已有评估**交给 record-evaluation；脚本先登记事实，仅具体异常或关键未知才唤醒同一个 P 做局部 review。评估保存后恢复直接复用；提交后中断按已接受 history 补记 memory，不重跑阶段。只有工具启动记录、没有完成回执时，宿主先核查真实状态，不能盲目再测。

review 仅返回 summary、memory_delta 和证据，不改源码或采纳结论。完成后脚本自动更新最佳、合并命题并生成 learning/模型/表格，返回 complete 才可启动下一轮 D。实际 review 失败由宿主记录 fail-review，保留原判断并标记 incomplete；不能伪造已修正的理解，也不能让等待/恢复重复消耗轮次。

full 保留跨轮命题；no_judgment 不传递前轮解释/判断索引，仍提供原始反馈、当前最佳和原始证据。它是输入消融，不是文件系统隔离。任务记忆不修改共享 skill。

run_task.py 保留的同步适配器已有同样的 memory 接口和 CPU 回归，但公开 run 的自动 transport 仍禁用；真实宿主交接使用 FLOW。agent 派发及设备工具执行由授权宿主负责，不把本地记忆脚本称为全自动 15 轮实验。

## 确定性事实与必要复盘

普通 O 构建请求同时交付实现说明、偏离与新增约束；控制器自动交付的 delivery.json 具有明确 origin，不是 O 的新回复。tool-assessment.json 登记绑定源码/构建/计划/工具证据的事实和结构化预测核对；这些观测不会自动升级复杂机制假设。

只有预测冲突、新反证、归因冲突、实施偏离或关键未知时恢复原 P 局部复盘。正常匹配记 review_status=not_needed；失败的实际复盘仍为 incomplete。反馈、构建失败索引、相关反证和必要 delta 同步写入后才允许下一轮 D，禁止异步复盘让后续读取旧判断。

证据索引在 flow/task 锁保护的操作内批量读写，内容绑定不变，操作结束即丢弃内存副本。immutable 回执/decision 不再因 next/bind 重写；已有内容差异仍拒绝。模型只引用 ID，脚本展开路径、哈希和条件。原始证据和全部命题始终可检索，摘要不构成硬性技术调查限额。
