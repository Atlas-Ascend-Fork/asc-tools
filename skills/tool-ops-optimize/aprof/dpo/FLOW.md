# DPO：小范围交接与实施反馈

控制器管理阶段调度、证据身份、源码权限、完整构建和正式验收。日常任务使用当前会话。需要委派阶段时，使用获授权的宿主接入方式。

```text
任务/父源码/证据就绪 → D 直接交付压缩诊断 → P 形成可实施方案
  具体关键缺口/冲突/反证 → 原 O 针对性答复 → 原 P 只修改受影响选择
P 定案 → O 实现 → 宿主完整设备编译及最终链接
  普通构建错误 → 同一 O、同一请求修复 → 重新完整构建（默认最多 3 次）
  确需改变方案/关键约束 → 原 P 一次局部修订 → 原 O
O 构建请求同时交付说明 → 构建通过且源码/配置/计划/产物匹配 → 控制器交付并冻结
正式正确性/性能验收 → 脚本核对预测并登记事实 → 必要增量 → 下一轮 D
  新反证/预测不符/归因冲突/偏离/关键未知 → 原 P 局部复盘 → 同步 memory
```

## 知识与咨询

有来源、适用于当前平台/任务、无已知反证的知识默认可以实施。`not_measured` 表示性能收益未测，与 API 可用性、实现可行性、语义是否已知分开。缺少本机重复验证不自动成为 blocker 或探针触发器。允许普通实现不确定性通过构建、正确性与性能结果纠错。

P 每题写当前选择、具体知识缺口、答案怎样影响选择；每次最多两题，默认最多两次往返（启动前 0..4）。trigger 只能是 knowledge_gap、applicability_conflict 或 counterevidence，后两者引用具体证据。不重复提出缺口/依据均未改变的问题。

O 先用已有知识给出结论、实现路径、必要条件和引用。只有实际缺口/冲突/反证才查局部资料或请求最小探针；探针次数/超时沿用宿主任务预算。resource_cost/next_check 按需给出，不要求每题重新验证完整 SDK、全部 dtype、广播、fallback 和整套资源设计。可实施结论已经足够就结束。

P 复用 O 结论，仅修改被影响的选择/约束。adopt 自动继承该答案全部条件，`constraint_refs: [问题ID]` 可显式引用；脚本去重生成 effective-plan，O 直接收到它。exclude 不选被排除候选；resolve 引用消除具体未知的新证据。不能把真实关键未知隐去，也不把普通编译风险与性能未测塞进 blocking_unknowns。

知识出错时用 memory_delta 写具体事实、适用范围和反证 ID。保留原判断及失败记录，供后续避错和离线修订，不每轮重新证明全部知识。

## 输入和输出

每轮只有一个活动请求。当前会话按请求中的角色顺序处理，宿主委派按对应请求创建或恢复阶段。后续阶段由控制器在前序结果就绪后生成。

D 默认读取 `diagnostic-input.json`：脚本汇总 case 指标（保留单位/范围）、重复窗口、质量异常、正确性、profiler 范围和源码索引；原始证据保持原位。原始文件/哈希在 evidence-index，按 ID 查询，默认不展开日志和完整表。

predecessors 只给当前决策需要的投影：首次 P 得 D；O 咨询得本次 P 草案；恢复 P 得最近草案/答案；O 实现仅得 effective-plan；review 得最近必要决策与工具反馈。历史和完整命题留在索引。D 后续轮次引用 retained_claims，只更新变化的诊断。当前最佳、实际父源码、有效假设和失败反证保留。

每次请求携带 response_schema；公共字段为 `request_id, source_sha256, summary, memory_delta`。summary 上限 1,200 字符，memory_delta 最多八条变化。**整个 decision** 上限：D 8,000、P 12,000、O 9,000、review 4,000 字符；delta 另有固定字段和预算。明确字段投影在保存前验证，不机械截断，不接收额外报告字段或长报告文件转接；直接生成压缩决策。schema 错误返回当前请求一次具体诊断，不用反复修格式代替压缩。

| 阶段 | 决策字段 |
| --- | --- |
| D | opportunities（最多 6 项）：id、priority、object、summary、facts[{kind:fact/hypothesis,text,evidence}]、unknowns、counterevidence；共享 constraints；retained_claims；evidence |
| P 咨询 | decision:consult、candidates、questions[{id,candidate_id,current_choice,missing_knowledge,decision_impact,trigger,evidence?}] |
| O 答复 | answers[{question_id,status,basis,implementation_route,conditions,evidence,resource_cost?,next_check?,performance_status?}] |
| P 定案 | decision:final、candidates、selected_candidate、comparison、target_execution、actions、constraints、constraint_refs?、predictions、refutation_conditions、blocking_unknowns:[]、resolutions[{question_id,disposition,rationale,evidence?}]；prediction_checks[{id,case_ids,expected,min_ratio?,max_ratio?}]、interpretation_questions；任务需要时 targets/guards/measurement_windows |
| P 停止 | decision:stop、reason |
| O | status:build、implementation_map、changed_files、plan_deviations、implementation_constraints、unresolved_questions（无新增 []）；或 status:replan/failed、reason、evidence |
| P review | evidence；summary/memory_delta 只修订被真实结果影响的命题 |

evidence 使用登记的 ID，包括 `K.techniques.<文件名>`、`K.knowledge.<文件名>`。宿主可提交旧 path/sha256 引用，脚本统一登记并转成 ID，模型无需手写哈希。查询用 `runtime_memory.py INDEX --id ID` 或 `--search TEXT --limit 5`。诊断对象定位使用文件名/符号/行，证据引用使用 ID。

## 当前会话

日常调优配置使用 `mode: current_session`。阅读控制器返回的 `respond` 请求，按其阶段说明完成工作，再提交对应的响应文件。控制器根据请求登记阶段，无需输入 agent ID。

以下命令从 `aprof/` 目录运行。flow-config.json 中的示例路径替换为当前任务的实际位置。

```json
{
  "candidate": "/absolute/current-task/rounds/R01/candidate",
  "task_root": "/absolute/current-task",
  "round_id": "R01",
  "memory_mode": "full",
  "inputs": {"task":"/absolute/current-task/task.json", "model":"/absolute/current-task/initial-model.md", "baseline_evidence":"/absolute/current-task/input-evidence.json"},
  "allowed_paths": ["op_kernel/"],
  "consultation_budget": 2,
  "build_config": {"backend":"native", "sdk":"/usr/local/Ascend/cann-9.0.0", "timeout_seconds":600, "max_attempts":3},
  "mode": "current_session"
}
```

完整构建使用固定 native 或 tensors-v3 benchmark 适配器，构建目录在 candidate 外。build_config 在启动时绑定；O 不能提供任意命令或自行认证凭证。

```sh
python scripts/dpo_flow.py start --root FLOW --config CONFIG.json
python scripts/dpo_flow.py next --root FLOW
# respond：读取当前请求和它引用的 STAGE，再提交响应文件
python scripts/dpo_flow.py submit --root FLOW --response RESPONSE.json
# 收到 build 后执行完整构建
python scripts/run_task.py build-candidate --flow FLOW
# 或 dpo_flow.py build --root FLOW；两者执行相同完整构建
```

build 成功后控制器自动核验 O 构建请求所绑定的源码、方案、配置及产物，写 controller_verified_build 的 delivery.json 和 freeze，直接返回 validate，不恢复 O、不伪造回复。只有失败返回 resume（原 O、原 request_id）及短 build_feedback。完整凭证、依赖哈希和全部错误日志保留在索引，宿主只把具体失败行送回同一 O 修复，再次提交 build。失败没有进入正式验收、不产生新候选轮次、不重跑 D/P；预算耗尽 stopped 并保存每次真实错误。需要改方案时 replan 只回原 P，最多一次局部修订。

自动交付及旧 implemented 兼容入口的门槛由控制器验证：当前完整源码、P 有效计划、构建配置、工具链/配方和二进制须匹配宿主保存的成功凭证；小探针、静态检查、过期凭证和文字声明无效。源码/配置变化必须重新构建。凭证有效期由启动时的 max_receipt_age_seconds 固定（默认 86400 秒，至少覆盖构建超时），过期或未来时间戳同样拒绝交付/验收。成功后生成 source-freeze.json 与稳定 generation.json，冻结后不可修补。validate 仅表示生成/构建完成，未证明正确或加速。

正式正确性可直接复用通过校验的产物：

```sh
python scripts/run_task.py verify-candidate --flow FLOW --root TASK_ROOT --task TASK.json --output CORRECTNESS_DIR
```

宿主也可调用 `run_task.native_from_flow`。正式性能沿原 paired_task 协议、冻结源码和既定目标/保护范围执行；配对采集需要不同 runner/多份产物时按对应配方构建，不能把不同配置误当同一构建。`generation_result` 和正式评估入口再次验证凭证。

## 证据、评估和恢复

```sh
python scripts/dpo_flow.py register-evidence --root FLOW --id R01.api --path /absolute/probe.json
python scripts/dpo_flow.py record-evaluation --root FLOW --result /absolute/evaluation.json
```

宿主从真实工具结果构造 evaluation：candidate_source_sha256、parent_source_sha256、evidence（工具文件绑定）、outcome（status、accepted；已测时 performance_results、performance_results_sha256，及 regressions/invalid/unknown_guards）。generation_stopped 只能 accepted=false。模型不决定 accepted。保留源码身份的不同摘要算法边界，不把旧适配器摘要当 flow canonical 摘要。

评估必须先同步登记到 memory。prediction_checks 只核对指定 case 的分类及可选比值区间，覆盖完整 targets/guards；性能与机制分别保留，匹配观测不升级机制命题。正确性范围不完整、测量无效、未结构化预测、预测不符、新反证、实施偏离、归因冲突及关键未知触发原 P 局部 review；否则 review_status=not_needed 并直接 complete。evaluation 可携带 correctness 文件绑定、review_signals[{kind,summary,evidence}]，kind 为 counterevidence/attribution_conflict/unknown/implementation_deviation。complete 后才允许下一轮。复用同一 task_root，脚本自动生成模型/learning/表格；完整历史不丢失。next 幂等恢复已接受阶段/评估；实际派发后、bind 前中断时查宿主已有 agent ID，不能盲目重复创建。已派发 review 真实失败用 fail-review 保存 error/evidence，标记 incomplete 并保留原命题。没有完成证据时先查原工具状态，不以等待代替失败或盲目重测。构建中断且缺少完成凭证时返回 build_incomplete；检查原进程和日志后，以同一 O 的 failed 及实际证据记录终止，不自动再构建。已有完整构建凭证而状态保存中断时 next 自动恢复，避免重复编译。

## 可复用宿主与计时

`host_controller.py` 可连续推进普通 native 任务的构建、验收与记忆合并。当前会话读取 `respond` 请求并提交响应。委派宿主收到 `create` 或 `resume` 时，负责派发并登记工具返回的实际 ID。

在 D 派发前配置，所有路径沿用当前任务存储位置：

```json
{
  "task": "/absolute/current-task/runtime-task.json",
  "parent_source": "/absolute/current-task/parent",
  "parent_correctness": "/absolute/current-task/parent-tools/correctness/results.json",
  "original_source": "/absolute/current-task/original",
  "original_correctness": "/absolute/current-task/original-tools/correctness/results.json",
  "output": "/absolute/current-task/artifacts",
  "profile": true
}
```

```sh
python scripts/host_controller.py configure --root FLOW --config HOST.json
python scripts/host_controller.py advance --root FLOW --response REPLY.json
# 无 response 时恢复已保存工作；不重建、不重测、不重复提交。
python scripts/host_controller.py advance --root FLOW
# 完成预定全部轮次后，对锁定最佳版本执行新的直接原始基线比较：
python scripts/host_controller.py final --root LAST_FLOW
```

HOST task 固定完整 prepared case 范围、device_lock、exporter 等；P 只能将完整范围分为 targets/guards，窗口证据 ID 由脚本展开。本入口保持每轮对实际父版本和必要的直接原始基线比较，最后独立确认，不改变已有频率或阈值。comparison-bindings 用 A/B 源码哈希明确标记比较对象，绝不把相邻比值连乘标为直接 R0 GM。tensors-v3 继续使用其原 benchmark evaluator，不以 native 验收替代能力验收。

父版本已优化且不同于原始版本时，HOST 配置同时提供 `parent_generation`，指向该父版本的 generation.json。脚本核对其源码/方案绑定。最后一轮若未采纳，最终确认沿用保留父版本原有的目标/保护与窗口契约，不能用失败候选的方案覆盖它；final-selection.json 明确记录实际选中源码及验收范围。

每个外部工具阶段先保存 intent，完成后保存结果与证据绑定。恢复可复用完整凭证；缺少完成证据时返回 tool_incomplete，检查原进程和日志，不盲目重跑。构建使用已有 device_lock.toolchain；正确性和采集继续使用原设备锁。

`timing.jsonl` 为追加事件，controller/host 计时从前置校验之前开始，包含锁等待；memory.sync、完整构建、正确性、机制、性能为独立带父 ID 的区间。agent.observed_turn 是 bind 到 submit 的可观察墙钟，包含工具和宿主等待，不是纯推理时间；精确模型 token/turn 元数据由真实 agent API 日志提供，缺失不估算。嵌套时间不得直接相加。构建回执另含完整 snapshot/校验/编译链接总时间，采集器保留常规和定向补测记录。

memory 的证据索引在持锁的一次操作中读取一次，在发布引用它的持久记录前批量落盘，结束即丢弃；已存在的 immutable 阶段凭证与投影核对后复用，不重写。没有按路径/mtime 信任内容，也没有跨进程缓存。完整 skill 内容在宿主必要边界核验，不在 bind 的固定调度中重复遍历。

## 宿主委派

具备阶段委派能力且获授权的宿主可设置 `mode: audited_full_access_not_strict`。宿主收到 `create` 或 `resume` 请求后，从派发工具获取实际 agent ID 并登记，再提交响应文件。这些标识由宿主管理。

```sh
python scripts/dpo_flow.py bind --root FLOW --request-id REQUEST --agent-id AGENT
python scripts/dpo_flow.py submit --root FLOW --request-id REQUEST --agent-id AGENT --response RESPONSE.json
```

使用原生宿主控制器时，沿用同样的标识调用 `host_controller.py bind` 和 `host_controller.py advance`。只有与当前请求和已登记角色匹配的响应才能提交。
