# Ascend C 精度调试 Skill

`tool-precision-debug` 用于定位与修复 Ascend C 算子非预期的精度异常，提供从复现定位、约束核查到最小修复和收口验证的全流程引导。适用于：与项目预期不符的精度验证失败、数值超差、输出全零或随机漂移、NaN/Inf，以及搬运/分形/尾块/归约/同步/Cast/舍入/ACLNN 缓存相关数值异常；不用于纯性能调优、编译或崩溃故障、环境安装、正常测试设计或无精度异常的纯 API 文档与概念问答。

## 工作流与架构图

```mermaid
flowchart TB
    INPUT["用户问题、算子源码与失败用例"] --> A

    subgraph FLOW["四步调试闭环"]
        direction LR
        A["1. 复现与 op_host/op_kernel 对称通读"] --> B["2. 两跳直查 patterns/ 与约束代入"]
        B -->|修复任务| C["3. 最小方案优先与先行交付"]
        C -->|通过| D["4. 0-NPU 代入与 1 批多轴收口"]
        C -->|仍有残差| B
        D -->|确认新缺陷| C
    end

    subgraph SUPPORT["知识与工具"]
        direction LR
        EXPERIENCE["故障模式与案例"]
        METHODS["诊断方法"]
        KNOWLEDGE["CANN 架构与 API 查询"]
        TOOLS["观察与调试工具"]
    end

    EXPERIENCE -.-> B
    METHODS -.-> B
    KNOWLEDGE -.-> B
    TOOLS -.-> B
    B -->|仅定位| RESULT["根因说明、验证结果与未决问题"]
    D -->|收口完成| RESULT

    classDef flow fill:#edf5ff,stroke:#1677ff,color:#171a1d;
    classDef support fill:#eef9f4,stroke:#18a66b,color:#171a1d;
    classDef result fill:#fff7e6,stroke:#d48806,color:#171a1d;
    class A,B,C,D flow;
    class EXPERIENCE,METHODS,KNOWLEDGE,TOOLS support;
    class INPUT,RESULT result;
```

| 步骤 | 主要工作 |
| --- | --- |
| 1. 复现、`op_host`/`op_kernel` 对称通读与分流 | 不改代码复现并核对产物、比较口径与有效区，顺命中的 `TilingKey`/宏对称通读 `op_host` 与 `op_kernel`（采信 `dav_*` 头文件前按 `platform_config/*.ini` 确认生效 `__NPU_ARCH__`），反算首错坐标后按单点快通道或默认路径分流 |
| 2. 两跳直读 `patterns/`、约束代入与最小验证 | 两跳直读 `patterns/index.md` 与匹配的机制、算子或案例子卡（按 `[快速排除]` 或卡首说明与命中章节核对适用条件，与伴随知识查询互补非替代），将约束代入 `op_host`/`op_kernel` 公式并辅以短小 Python 脚本映射/舍入验算或最小有界探针；初筛无结论时转向诊断方法二分或逐层分析 |
| 3. 最小方案优先、合并修复与先行交付 | 优先实测最小常量/枚举修复（解除遮蔽后干净复测），保持核内向量化与自包含实施最小合并修复并清理探针，回放原失败与既有回归；通过后立即交付或同步指定因果结论 |
| 4. 0-NPU 代入、至多 1 批多轴核验与干净收口 | 对因果已闭合修复不做机械回退消融；先对相邻 `dtype`/模板分支与尾块公式做 0-NPU 静态与脚本核查，再仅对未覆盖的高风险改动路径运行至多 1 批最小多轴隔离核验，完成后干净收口 |

仅要求定位时，执行步骤 1—2 确认结论（或保留已证实的可疑边界）后直接交付。完整流程见 [SKILL.md](skills/tool-precision-debug/SKILL.md)。

## 知识与工具

| 能力 | 内容 |
| --- | --- |
| 诊断方法 | 错误分布分析、观察点设计、语义二分、逐层误差分析、数值对照与设备探针 |
| 经验知识 | 覆盖 Cube（`Fixpipe`/`Mmad`）、非对齐搬运与分形转置、尾块/跨 tile 状态、`Arch 3510` 精度/FTZ/饱和与 `Select`、SIMT/DCache、同步/多核、`Sort32`/`MrgSort` 及 ACLNN L2 缓存等跨代机制与案例 |
| CANN 知识查询 | `knowledge-query` 查询架构、示例和类似算子；`ascendc-api-knowledge-query` 查询 Ascend C API；`runtime-api-knowledge-query` 查询 Host 侧 CANN Runtime API |
| 调试工具指引 | DumpTensor、show_kernel_debug_data、msobjdump、msSanitizer 等工具的选用与操作方法 |

## 使用指南

### 安装

安装内容包括纯净版 `tool-precision-debug`（仅 `SKILL.md`、`references/`、`evals/`，不含本 `README.md` 与 `install.sh`）以及 `cannbot-knowledge` 的 3 个查询 Skill（`knowledge-query`、`ascendc-api-knowledge-query`、`runtime-api-knowledge-query`）。

- **交互式引导安装（推荐）**：直接运行下方命令，脚本会在终端依次引导你选择**目标客户端**（`codex`、`gemini`、`opencode`、`claude`）与**安装位置**（当前项目 / 全局 / 自定义目录），默认使用全局共享的 `~/.cannbot/cannbot-knowledge` 并在确认摘要中明确提示：

```bash
curl -fsSL https://raw.gitcode.com/cann/asc-tools/raw/master/skills/tool-precision-debug/scripts/install.sh | bash
```

- **非交互直装（通过参数跳过提示）**：`codex`、`gemini`、`opencode` 共用 `.agents/skills/`；`claude` 单独使用 `.claude/skills/`，与前者同选时自动建立软链共享：

```bash
# 默认装入当前项目 ./.agents/skills/（跳过提示）
curl -fsSL https://raw.gitcode.com/cann/asc-tools/raw/master/skills/tool-precision-debug/scripts/install.sh | bash -s -- --yes

# 仅安装到 Claude Code（直装 ./.claude/skills/，不建 .agents/skills/）
curl -fsSL https://raw.gitcode.com/cann/asc-tools/raw/master/skills/tool-precision-debug/scripts/install.sh | bash -s -- --clients claude

# 同时适配全部 4 个客户端（codex / gemini / opencode / claude）
curl -fsSL https://raw.gitcode.com/cann/asc-tools/raw/master/skills/tool-precision-debug/scripts/install.sh | bash -s -- --clients all
```

- **安装到其他项目目录或自定义目录**：

```bash
# 指定目标项目目录
curl -fsSL https://raw.gitcode.com/cann/asc-tools/raw/master/skills/tool-precision-debug/scripts/install.sh | bash -s -- --project /path/to/project

# 安装到自定义目录
curl -fsSL https://raw.gitcode.com/cann/asc-tools/raw/master/skills/tool-precision-debug/scripts/install.sh | bash -s -- --target /path/to/my-skills
```

本地已有文件时，在本 README 所在目录执行：

```bash
bash scripts/install.sh
```

### 全局安装

需要在当前用户的所有项目中使用时，添加 `--global`：

```bash
# 全局安装到 ~/.agents/skills/（支持 Codex、Gemini CLI、OpenCode）
curl -fsSL https://raw.gitcode.com/cann/asc-tools/raw/master/skills/tool-precision-debug/scripts/install.sh | bash -s -- --global

# 全局安装并同时适配 Claude Code（~/.agents/skills/ + ~/.claude/skills/ 软链）
curl -fsSL https://raw.gitcode.com/cann/asc-tools/raw/master/skills/tool-precision-debug/scripts/install.sh | bash -s -- --global --clients all

# 仅全局安装到 Claude Code（~/.claude/skills/）
curl -fsSL https://raw.gitcode.com/cann/asc-tools/raw/master/skills/tool-precision-debug/scripts/install.sh | bash -s -- --global --clients claude
```

| 客户端 | 项目级目录 | 全局目录 |
| --- | --- | --- |
| Codex / Gemini CLI / OpenCode | `./.agents/skills/` | `~/.agents/skills/` |
| Claude Code | `./.claude/skills/` | `~/.claude/skills/`（支持 `CLAUDE_CONFIG_DIR`） |

### 安装选项与检查

| 常用选项 | 用途 |
| --- | --- |
| `--clients <list\|all>` | 指定目标客户端：`codex,gemini,opencode,claude` 或 `all`（默认 `codex,gemini,opencode`） |
| `--project <dir>` | 指定项目目录（默认当前目录） |
| `--global` | 为当前用户全局安装，与 `--project`、`--target` 互斥 |
| `--target <dir>` | 直接安装到自定义目录 |
| `--python <bin>` | 指定 Python >= 3.10 解释器（默认自动探测或读取 `CANNBOT_PYTHON`） |
| `--knowledge-root <dir>` | 复用已有本地完整 `cannbot-knowledge` 仓库（默认 `~/.cannbot/cannbot-knowledge`） |
| `--without-knowledge` | 仅安装 `tool-precision-debug`，不准备知识库与查询 Skill |
| `--offline` | 离线模式：仅复用已有本地文件与 Python 依赖，不联网更新 |
| `--force` | 覆盖目标目录中已存在但非本 Skill 的同名目录 |
| `-y, --yes` | 非交互模式：直接按默认值安装，不弹出选择提示 |

这些选项同样支持 `curl ... | bash -s --` 命令。完整参数见 `bash scripts/install.sh --help`。

> **关于更新与 `cannbot-knowledge` 共享目录**：
> - **安装与更新使用同一条命令**：后续 `tool-precision-debug` 或 `cannbot-knowledge` 有新版本时，直接重跑安装命令（不加 `--offline`）即可自动拉取最新 Skill、fast-forward 更新共享知识仓，并在卡片变化时自动重建检索索引（耗时步骤自带动态进度与计时提示）。
> - 知识仓默认存放于全局共享目录 **`~/.cannbot/cannbot-knowledge`**，多项目通过软链共用同一份知识库与索引；任一项目触发更新后，本机所有项目共享的知识库同步生效。如需按项目隔离或复用本地已有知识仓，可通过 `--knowledge-root` 指定。

安装或更新后，在目标项目中重新打开客户端，确认可以使用 `tool-precision-debug`。需要确认知识查询是否可用时，可以让 Agent 执行：

```text
使用 ascendc-api-knowledge-query，查询当前目标平台上 DataCopyPad 的使用约束，并给出依据。
```

### 触发方式

可以直接点名 Skill，也可以描述需要排查的精度问题，例如：

```text
使用 tool-precision-debug，定位这个算子的精度失败。
这个 Ascend C 算子单跑通过但批跑失败，或输出全零/随机漂移，请帮助定位原因。
这个 Matmul/归约/排序算子的误差超出项目阈值，请检查计算链和跨代参数约束。
```

### 调试前提供什么

- 算子源码，以及构建、运行和测试入口。
- 失败输入或可复现步骤，相关 shape、dtype 和属性。
- 参考结果或 reference 实现，以及项目的精度判据。
- 实际使用的设备、CANN 版本和已有错误输出。
- 本次目标：只定位原因，还是允许修改并验证。

### 使用示例

定位并修复：

```text
使用 tool-precision-debug 排查当前算子的精度问题。
先按项目现有测试复现，确认根因后进行最小修复，
最后回放失败用例并完成相关回归，给出实际测试结果。
```

只定位，不修改正式实现：

```text
使用 tool-precision-debug 定位这个算子的输出异常。
可以做必要的观察和区分实验，暂不修改正式实现。
请说明问题位置、触发条件、证据和仍未确认的部分。
```

复核已有修复：

```text
检查当前精度修复是否完整。
按原输入和比较器回放失败，核对受影响路径及关键边界，
说明哪些结果已经验证、还有哪些缺口。
```

### 结果交付

根据任务目标，Agent 会交付根因分析、相关代码位置、修复说明和测试结果；无法确认的原因或尚未完成的验证会单独列出。需要保存报告时，可以在任务中指定输出目录。
