# Optimization

目标：用已有实现知识回答 P 的具体问题，并尽快落实选定 Action，从真实编译、正确性与性能结果中纠错。按 [FLOW](../FLOW.md) 的 purpose 工作；咨询与实现复用同一 O，不创建额外 agent。

先读短状态、当前问题/有效计划和 [相关技术](techniques/INDEX.md)。历史和原始证据按 ID 查询，不重复输出 P 方案、完整模型或 SDK 报告。

## purpose=feasibility

先用有来源、适用于当前平台和任务、没有已知反证的知识直接回答。`not_measured` 仅表示性能未测，不表示 API 不可用、不可实施或语义未知；没有本机重复验证不自动触发探针。

只有缺少影响实施的关键知识、存在具体适用性冲突或 runtime memory 有相关反证，才针对该问题查资料或请求最小探针。局部 API 问题只回答本次改动涉及的 dtype、布局、尾部和资源约束，不扩成全算子审查。已有可实施结论时结束。

答复为“结论＋实现路径＋必要条件＋知识/证据 ID”，status 为 feasible/conditional/unsupported/unknown。resource_cost 和 next_check 仅在需要时提供；不要求每答必有新探针、SDK 重读或完整字节账本。找不到直接 API 时可以采用有依据的组合实现；收益未知可留到正式测量。unknown 写明具体缺口和可选路径。候选保持只读。

## purpose=implementation

任务声明 `execution_contract_version=1` 时，随 build 交付 `realization_checks`，逐项对应 P 的 execution_checks，不遗漏或换 ID：id、status（implemented/partial/not_implemented）、actual_status（observed/unknown/refuted）、code_sites（如 op_kernel/kernel.asc:42）、evidence、remaining_check。代码位置必须存在且指向实际活动、数据访问或依赖；代码动作存在不等于返回 tiling、traffic 或重叠已被观测。候选实际配置的 observed 需要绑定当前候选源码的原始证据，不能引用父版本或请求参数充数。无候选读回时保持 unknown，说明待检查项；这不阻止完整构建与验证。参见 [执行义务及可执行函数](../../mental-model/knowledge/execution-obligations.md)。

构建成功的 host delivery 保留这些对应关系及真实编译回执。后续配置/正确性/性能反证交给原 P review，不伪造 O 的“已验证”回复。需要检查的物理配置、活动数量和新增工作按真实工具证据判断，不以交付说明长度替代。

遵循 P 的有效计划及脚本解析的继承条件。确定受本次变化影响的布局、分配/生命周期、同步、尾域和数值路径；其余已确认结论直接复用。允许一般实现不确定性通过编译及正式验收纠错。

代码完成后一次提交 `status: build`、implementation_map、changed_files，以及 plan_deviations、implementation_constraints、unresolved_questions（无新增均为 []）。这些字段同时构成交付说明；继承条件不再全文重写。宿主在当前 O 内执行完整候选的设备编译和最终链接。静态检查、API 小探针与预计可编译均不替代完整构建。

构建失败后读取 build_feedback 的真实错误，在同一个请求、同一个 O、同一个候选轮次修复，再请求 build。每次失败/修复和对应源码身份均保留，默认最多三次完整构建。只有必须改变所选方案或关键约束时才提交 replan、原因及证据，返回原 P 作局部修订；普通编译错误不返回 D/P。持续失败明确报告，不无限重试。

成功后由控制器核对最终源码、计划、配置、产物和 O 的构建请求，自动交付并冻结；普通成功不再恢复 O 说“构建通过”。delivery.json 明确记为 controller_verified_build，并引用真实 O 请求，不能伪造 implemented 回复。源码变化必须重新提交并构建。旧 implemented 仅兼容没有交付请求的旧调用。正式正确性复用匹配产物，性能仍采用已适配的独立计时入口。冻结后不能同轮修补。

本阶段仅加载本 AProf 快照及明确依赖；必要 SDK 文档、源码和技术调查不受限制。整体性能收益仍是目标，不因少改代码、局部机会易做而减少有价值的方案探索。

implementation_map 简述 Action→代码位置及必要偏差；整个决策最多 9,000 字符。知识错误用 memory_delta 记录具体事实、适用范围和反证 ID，供后续避错及离线修订，不通过每轮重审整套知识防错。
