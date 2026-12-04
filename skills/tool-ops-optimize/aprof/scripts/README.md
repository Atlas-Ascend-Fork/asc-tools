# 执行工具

日常 Ascend C 调优通过 [当前会话入口](../dpo/FLOW.md#当前会话)推进。控制器提交阶段结果后连续执行构建、候选冻结、正式验收与记忆更新，遇到新的阶段请求才返回会话。支持委派的宿主可按 [宿主委派](../dpo/FLOW.md#宿主委派)接入。基准任务见 [Benchmark 接入](benchmark/README.md)。

## 算子支持与扩展

`correctness/native.py` 的内置参考任务覆盖 `maximum`、`sigmoid` 和 `swi_glu`。使用自定义 Ascend C 算子时，先提供对应的构建与调用方式、参考实现、容差和完整用例。沿用内置入口时，要以其实际支持的算子和工程结构为准。

已有 Tensor ABI v3 任务契约时，使用 `benchmark/cli.py` 的 `prepare`、`build`、`verify` 和 `profile`。契约描述张量、属性、输出及评估范围。仍需提供该算子的参考实现与可用的构建工具链。输入格式和适用范围见 [Benchmark 接入](benchmark/README.md) 与 [原生正确性工具](correctness/README.md)。

增量记忆已接入实际 FLOW：连续轮次复用 task_root，脚本生成短 handoff，按请求 ID 保存 P/O 往返，不覆盖前次回复。record-evaluation 保存真实工具结果并核对结构化预测；正常匹配直接更新模型、learning 和表格，具体冲突或关键未知才唤醒原 P 局部 review。记忆同步完成后才返回 complete。等待/恢复只复用已有请求及评估，不创建空转 agent。stage schema 与路径见 [RUNTIME](../runtime-memory-templates/RUNTIME.md)。run_task.py 的 memory-schema 是保留同步适配器的 schema；活动 P/O 咨询字段以 FLOW 和请求中的 memory.delta_schema 为准。

以下通用 run 参数和测量语义为保留的工具接口说明；自动传输尚未启用，不代表可从 run 启动 agent。发布包本身只需 Python 标准库；构建与运行另需目标 CANN 工具链和设备；按需 agent 派发由宿主 collaboration 工具承担。正确性模块依赖 PyTorch、NumPy、PyYAML、Pydantic 及随包冻结的 CANNBench comparator；以其 README 中的依赖说明为准。

## 任务配置

JSON 配置包含：

| 字段 | 含义 |
|---|---|
| `operator` | 内置正确性参考任务标识，取 maximum、sigmoid 或 swi_glu |
| `source` | 含 CMakeLists.txt、op_host、op_kernel 的任务工程目录 |
| `prepared` | correctness/native.py prepare 生成的目录 |
| `target_case_ids` | 必须确认 improved 的非空 ID 列表 |
| `guard_case_ids` | 不得确认 regressed 的保护 ID 列表，与目标不相交 |
| `device`、`device_lock` | 逻辑设备编号与所有工具共用的锁文件 |
| `exporter` | 当前 CANN 的 msprof 离线导出程序 |
| `contract`、`environment` | 任务语义范围与环境描述 |
| `model`、`reasoning_effort` | 默认 gpt-6-astra、max |
| `max_rounds` | 当前会话支持 1 至 3，默认 3，失败也计入。见[候选轮次](../../README.md#候选轮次) |
| `memory_mode` | full；消融专用 no_judgment 不传递跨轮解释 |
| `measurement_windows` | 可选 case ID → window/symptom、reason、evidence；格式见配对测量协议 |
| `independent_final_confirmation` | 日常默认 false；预先要求独立验收时为 true，Tensor ABI benchmark 固定 true；均使用 5+定向补测 |
| `seed_id` | 独立重复编号，不宣称控制模型随机数种子 |

省略 `correctness_case_ids` 时检查 prepared 中的全部声明范围。底层诊断工具允许显式子集，但不能将该结果称为全范围通过；native 宿主 configure 检查原 task 的完整 roster，拒绝缩小 prepared 或正确性范围。探索前固定完整范围，P 定案覆盖全部目标/保护 case。当前修改权限限定为 op_kernel，包含 kernel 与 tiling；扩展 host 或多 kernel 调用需要扩展并重新校准适配器。

采纳须正确性通过、全部目标 `improved`、保护项无 `regressed`，且目标与保护测量均无缺失、无效或未解决的质量警告。质量通过的保护 `inconclusive` 列入 `unknown_guards`，不单独阻止采纳，也不证明性能相同。`guards_classified_nonregressed` 记录分类情况；配对中位数是点估计判据，兼容字段 `guard_nonregression_proven` 保持 false，不宣称统计证明。实际决定以 `accepted` 及其目标、保护和有效性条件为准。

## 启动与恢复

`run` 当前禁用；已有完整结果可 report。新优化按 FLOW 启动和恢复。当前会话使用 start/next/submit，委派宿主使用绑定接口，任务输出目录必须是新目录。下面保留的自动 run 恢复说明不构成已启用传输。`--resume` 读取 RUN 内冻结的配置，恢复未完成流程；已完成的 agent 或工具调用不重复执行。失败回执保留为失败。只有 launch 而没有完成回执表示外部调用中断，控制器不会隐式重跑或覆盖，需保留原记录后由维护者诊断。

`--allow-draft` 仅用于发布前框架资格验证，并在任务中显式标记；正式实验禁止使用。任务复制整个发行包并绑定源码、prepared 清单、版本及快照哈希，恢复时校验身份。当前任务热修写入轮次目录，不修改复制的发行包。

## 三种验证分工

- correctness：独立运行候选，保留真实输出并经原始 golden/comparator 验证。A/B 通过 oracle 的各自输出交给配对测量，不把 A 输出直接当作 B 的正确性标准。
- profiling：独立 msprof op 采集与逐 Core CSV 解析。缺失时明确未知；活动比例不是瓶颈或实际重叠的证明。
- measurement/paired_task：完整调用中串行 device Task 耗时之和。保留共享地址、代码副本、ABBA/BAAB、冷 L2、五个初始进程及规则允许的一次追加。收益按 `exp(median(进程配对 log(A/B)))` 判定，方法版本 `paired_process_log_median_v1`；质量通过后严格大于 1.01 为 improved，严格小于 1/1.01 为 regressed，其余 inconclusive。点方向单独保存在 point_status；质量警告仍触发补测或诊断，不能因点估计改善而跳过。窗口分档、拆批和停止条件见 [配对协议](measurement/paired_task/README.md)；agent 不改写工具结论。

每个阶段和工具均保存输入、原始日志、结构化结果及身份回执。轮末评估对照运行前预测更新任务模型；日常默认复用选定候选对原始基线的有效结果；此前仅比较过非原始 incumbent 时补一次常规比较。只有预先要求正式独立验收时，锁定后重新采集同一 5+定向补测协议；不自动再跑固定 8 进程，不换候选重测直到通过。

一个任务按 FLOW 顺序创建和唤醒 D/P/O；P 定案前允许预算内 O 技术核验。多个独立任务可以同时进行 agent 分析，但 native、profile 和 measurement 各自的完整工具阶段会取得 `device_lock` 后加 `.toolchain` 的跨进程锁，覆盖编译、正确性、采集与导出。设备操作仍使用原设备锁。单独调用各模块的维护工具时也须遵守这一调度约定，避免绕过控制器并行编译或导出。

成功 run/repeat 已自动重放，控制器不再紧接一次重复显式 replay；恢复、离线审计和独立验收仍执行冻结采集器重放。CPU oracle 保留禁用 Torch 设备后端自动装载及当次内存回执复用；所有输出与绑定仍检查。

## O 内完整构建与紧凑交接

`dpo_flow.py` 请求携带阶段 schema 和整体 decision 预算；`runtime_memory.py` 明确字段投影，`diagnostic_input.py` 在 D 前汇总工具证据，原始文件按 ID 查询。`candidate_build.py` 只接受宿主固定的 native/benchmark 完整构建适配器。

O 返回 status=build 时同时提交实现说明、偏离、新约束和未解决问题。宿主 advance 执行真实构建，或由原宿主调用 `run_task.py build-candidate --flow FLOW`；源码、配置、计划、凭证有效期和二进制核验通过后自动交付冻结，delivery.json 标明控制器来源，普通成功不再请求 O 确认。真实错误回同一 O 修复。`run_task.py verify-candidate` 复用已校验产物进行正式正确性；性能协议保持原样。具体请求、条件继承和恢复见 [FLOW](../dpo/FLOW.md)。

`flow_timing.py --root FLOW` 汇总控制器区间、可观察的 bind→submit 区间、完整构建和工具元数据。嵌套区间不可相加；模型 token 未接入时明确为未知，不能从这些记录推算纯推理时间或端到端节省比例。
