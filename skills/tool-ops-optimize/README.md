# AProf 算子性能分析与持续优化技能

本目录由 `tool-ops-optimize` 入口调用 AProf。技能以共享任务模型串联诊断、并行规划、优化实施和验证反馈。规划知识包含 Matmul 分区、ScatterAdd 索引更新与 AddRMSNorm 提前加载的候选比较方法。

- [仓库技能入口](SKILL.md)调用 [AProf 技能](aprof/SKILL.md)。
- [交付校验清单](release.json)记录 `aprof/` 中的文件和 SHA-256。安装时保留整个 `tool-ops-optimize/` 目录。

## 加载 skill

在支持按路径加载技能的宿主中使用仓库的 `SKILL.md`。在 Linux 上，可从本目录运行下列命令安装到 Codex，再输入 `$tool-ops-optimize`。符号链接保留了技能文件和校验清单的相对位置。

```bash
TOOL_OPS_OPTIMIZE="$(pwd -P)"
mkdir -p "$HOME/.agents/skills"
ln -sT "$TOOL_OPS_OPTIMIZE" "$HOME/.agents/skills/tool-ops-optimize"
```

调优 Ascend C 算子时，提供起始工程、参考实现、目标与保护用例、可修改范围和任务目录。日常使用当前会话推进 [D/P/O 流程](aprof/dpo/FLOW.md#当前会话)，即可完成阶段交接。任务目录放在技能目录之外。

## 候选轮次

启动前在任务配置 `task.json` 中设置 `max_rounds`。支持 1 至 3，默认 3。用户也可以在调用技能时直接指定，例如“只尝试 1 轮”或“尝试 3 轮”，由宿主写入任务配置。

```json
{
  "max_rounds": 2
}
```

上例选择两个候选轮次，编号为 `R01` 和 `R02`。单轮适合快速核验，更多轮次为比较其他方案留下预算，也会增加构建和实测开销。候选失败计入轮次，同轮内的编译修复共用独立的重试预算。宿主按启动时的轮次推进，控制器会拒绝超出预算的轮次。

## 算子支持

内置正确性参考入口覆盖 Maximum、Sigmoid 和 SwiGLU。扩展算子时需要提供匹配的构建入口、参考实现、容差和完整工作负载。已有 Tensor ABI v3 契约的任务可以使用相应的构建与验证入口。支持范围和扩展方式见 [执行工具说明](aprof/scripts/README.md#算子支持与扩展)。

## 检查本地入口

下面的命令在本目录运行，使用 Linux 与 Python 3.11。原生构建、正确性和性能验证的依赖见[执行工具说明](aprof/scripts/README.md)。

```bash
APROF_SKILL="$(pwd -P)/aprof"
python3 -B "$APROF_SKILL/scripts/run_task.py" verify-release
python3 -B "$APROF_SKILL/scripts/dpo_flow.py" --help
python3 -B "$APROF_SKILL/scripts/host_controller.py" --help
```

## 来源与授权

本技能（AProf）的优化流程、共享任务模型和规划知识维护于本仓库 `skills/tool-ops-optimize/`。
[交付校验清单](release.json)记录了 `aprof/` 下全部文件及内容 SHA-256，供安装与交付校验。
算子正确性工具中的输入生成器、参考实现和比较器来自 [CANN-Bench](https://gitcode.com/cann/cann-bench)，
[第三方清单](aprof/scripts/correctness/vendor/MANIFEST.json)记录了来源提交、原版文件校验值及接入版校验值。
