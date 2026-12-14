# Ascend C Host Runtime 调试 Skill

`tool-runtime-debug` 用于排查并修复 Ascend C Host Runtime 合同错误，引导 Agent 从最早失败的 Host 调用或数据检查出发，核验不变量、实施最小修复并完成独立回归验证。适用于 ACL/ACLNN 返回码异常、输出参数或读回数据错误、Context/Stream/Event 时序错乱、Memcpy 容量或方向不符、异步生命周期与资源释放缺陷、Kernel 包来源可疑，以及需要依据 Runtime 证据转向其他专项的场景。

## 工作流与架构图

```mermaid
flowchart TB
    INPUT["用户问题、源码与失败日志"] --> A

    subgraph FLOW["Host Runtime 调试流程"]
        direction LR
        A["1. 锁定最早失败与证据"] --> B["2. 核验四类主机不变量"]
        B --> C["3. 提出可推翻假设"]
        C -->|域外证据| G["分流交接"]
        C -->|修复任务| D["4. 最小范围修复"]
        D --> E["5. 独立构建与真机回归"]
        E -->|通过| F["6. 报告交付"]
        E -->|未通过| C
        C -->|仅定位| F
    end

    subgraph SUPPORT["知识与工具"]
        direction LR
        REFS["Runtime 专题参考"]
        KNOWLEDGE["CANN 知识与 API 查询"]
        TOOLS["静态契约与补丁守卫"]
    end

    REFS -.-> B
    KNOWLEDGE -.-> C
    TOOLS -.-> D
    F --> RESULT["runtime-result/2.0 结论与验证证据"]

    classDef flow fill:#edf5ff,stroke:#1677ff,color:#171a1d;
    classDef support fill:#eef9f4,stroke:#18a66b,color:#171a1d;
    classDef result fill:#fff7e6,stroke:#d48806,color:#171a1d;
    class A,B,C,D,E,F,G flow;
    class REFS,KNOWLEDGE,TOOLS support;
    class INPUT,RESULT result;
```

| 阶段 | 主要工作 |
| --- | --- |
| 锁定最早失败与证据 | 从最早失败的 Host 调用或数据检查切入，保留命令、原始返回值、参数、实际输出与环境版本 |
| 核验四类主机不变量 | 围绕异常/失败路径状态完备、容量/布局/对齐一致、空输入与幂等、流/上下文与所有权配对逐项核实 |
| 提出可推翻假设 | 结合实参、工程真实接口与按需查阅的专题小节提出单点假设；若证据指向编译、AI Core、纯精度或通信则停止 Runtime 修改并分流 |
| 最小范围修复 | 仅在允许修改范围内做最小局部改动，不破坏验证器、Golden 或隐藏检查，不用 sleep 替代同步 |
| 独立构建与真机回归 | 按原命令复测并在报告 PASS 前完成多次独立稳定运行；无本地执行权限时如实报告 UNVERIFIED 并按反馈分类修正 |
| 报告交付 | 按 `runtime-result/2.0` 输出根因、最小改动、验证结果、交接领域及实际查阅的证据 |

仅要求定位时，确认结论后直接交付报告。完整流程见 [SKILL.md](SKILL.md)。

## 知识与工具

| 能力 | 内容 |
| --- | --- |
| 专题参考 | 7 份按证据按需读取的 Host Runtime 专题参考文件，覆盖 9 类主题（错误分流、输出与所有权、Context/Stream/Event、Event `timeout=0`、内存与容量、`MemcpyAsync` Host 条件、异步回调可观察性、资源生命周期、Kernel 包来源追溯） |
| CANN 知识查询 | `runtime-api-knowledge-query` 查询 Host 侧 CANN Runtime/ACL/ACLNN API；`knowledge-query` 查询通用错误码、plog、环境配置与架构约束；`ascendc-api-knowledge-query` 查询 Ascend C Kernel API 与平台特有约束 |
| 只读辅助脚本 | `scripts/runtime_contract_lint.py` 确定性检查常见 `aclrt*` 契约问题；`scripts/runtime_patch_guard.py` 守卫验证器完整性与修改范围 |

## 使用指南

### 安装

安装内容包括纯净版 `tool-runtime-debug`（仅 `SKILL.md`、`references/`、`schemas/`、`scripts/runtime_contract_lint.py`、`scripts/runtime_patch_guard.py`、`evals/`，不含本 `README.md`、`CHANGELOG.md`、`tests/` 与 `install.sh`）以及 `cannbot-knowledge` 的 3 个查询 Skill（`knowledge-query`、`ascendc-api-knowledge-query`、`runtime-api-knowledge-query`）。

- **交互式引导安装（推荐）**：直接运行下方命令，脚本会在终端依次引导你选择**目标客户端**（`codex`、`gemini`、`opencode`、`claude`）与**安装位置**（当前项目 / 全局 / 自定义目录），默认使用全局共享的 `~/.cannbot/cannbot-knowledge` 并在确认摘要中明确提示：

```bash
curl -fsSL https://raw.gitcode.com/cann/asc-tools/raw/master/skills/tool-runtime-debug/scripts/install.sh | bash
```

- **非交互直装（通过参数跳过提示）**：`codex`、`gemini`、`opencode` 共用 `.agents/skills/`；`claude` 单独使用 `.claude/skills/`，与前者同选时自动建立软链共享：

```bash
# 默认装入当前项目 ./.agents/skills/（跳过提示）
curl -fsSL https://raw.gitcode.com/cann/asc-tools/raw/master/skills/tool-runtime-debug/scripts/install.sh | bash -s -- --yes

# 仅安装到 Claude Code（直装 ./.claude/skills/，不建 .agents/skills/）
curl -fsSL https://raw.gitcode.com/cann/asc-tools/raw/master/skills/tool-runtime-debug/scripts/install.sh | bash -s -- --clients claude

# 同时适配全部 4 个客户端（codex / gemini / opencode / claude）
curl -fsSL https://raw.gitcode.com/cann/asc-tools/raw/master/skills/tool-runtime-debug/scripts/install.sh | bash -s -- --clients all
```

- **安装到其他项目目录或自定义目录**：

```bash
# 指定目标项目目录
curl -fsSL https://raw.gitcode.com/cann/asc-tools/raw/master/skills/tool-runtime-debug/scripts/install.sh | bash -s -- --project /path/to/project

# 安装到自定义目录
curl -fsSL https://raw.gitcode.com/cann/asc-tools/raw/master/skills/tool-runtime-debug/scripts/install.sh | bash -s -- --target /path/to/my-skills
```

本地已有文件时，在本 README 所在目录执行：

```bash
bash scripts/install.sh
```

### 全局安装

需要在当前用户的所有项目中使用时，添加 `--global`：

```bash
# 全局安装到 ~/.agents/skills/（支持 Codex、Gemini CLI、OpenCode）
curl -fsSL https://raw.gitcode.com/cann/asc-tools/raw/master/skills/tool-runtime-debug/scripts/install.sh | bash -s -- --global

# 全局安装并同时适配 Claude Code（~/.agents/skills/ + ~/.claude/skills/ 软链）
curl -fsSL https://raw.gitcode.com/cann/asc-tools/raw/master/skills/tool-runtime-debug/scripts/install.sh | bash -s -- --global --clients all

# 仅全局安装到 Claude Code（~/.claude/skills/）
curl -fsSL https://raw.gitcode.com/cann/asc-tools/raw/master/skills/tool-runtime-debug/scripts/install.sh | bash -s -- --global --clients claude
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
| `--without-knowledge` | 仅安装 `tool-runtime-debug`，不准备知识库与查询 Skill |
| `--offline` | 离线模式：仅复用已有本地文件与 Python 依赖，不联网更新 |
| `--force` | 覆盖目标目录中已存在但非本 Skill 的同名目录 |
| `-y, --yes` | 非交互模式：直接按默认值安装，不弹出选择提示 |

这些选项同样支持 `curl ... | bash -s --` 命令。完整参数见 `bash scripts/install.sh --help`。

> **关于更新与 `cannbot-knowledge` 共享目录**：
> - **安装与更新使用同一条命令**：后续 `tool-runtime-debug` 或 `cannbot-knowledge` 有新版本时，直接重跑安装命令（不加 `--offline`）即可自动拉取最新 Skill、fast-forward 更新共享知识仓，并在卡片变化时自动重建检索索引（耗时步骤自带动态进度与计时提示）。
> - 知识仓默认存放于全局共享目录 **`~/.cannbot/cannbot-knowledge`**，多项目通过软链共用同一份知识库与索引；任一项目触发更新后，本机所有项目共享的知识库同步生效。如需按项目隔离或复用本地已有知识仓，可通过 `--knowledge-root` 指定。

安装或更新后，在目标项目中重新打开客户端，确认可以使用 `tool-runtime-debug`。需要确认知识查询是否可用时，可以让 Agent 执行：

```text
使用 runtime-api-knowledge-query，查询 aclrtMemcpyAsync 对 Host 内存分配方式与同步边界的约束，并给出依据。
```

### 触发方式

可以直接点名 Skill，也可以描述需要排查的 Host Runtime 问题，例如：

```text
使用 tool-runtime-debug，排查这个 aclrtMemcpy 返回 107000 的原因。
这个 ACLNN 调用返回成功，但读回 Host 的结果偶尔错乱，请检查同步边界和输出所有权。
这个异步回调与 Event 等待在退出阶段报错，请排查生命周期和 Context 恢复逻辑。
```

### 调试前提供什么

- Host 调用代码（C++/Python 绑定或测试入口）及构建、运行命令。
- 完整的原始报错日志、返回码、实际输出与预期差异。
- 实际使用的设备型号、CANN 版本与运行环境信息。
- 允许修改的文件范围，以及本次目标：只定位原因，还是允许修改并验证。

### 使用示例

定位并修复：

```text
使用 tool-runtime-debug 排查当前 Host Runtime 异常。
先根据失败日志和源码定位最早失败点并确认根因，再在允许范围内实施最小修复，
最后按原命令复测至少三次并给出 runtime-result/2.0 结构化结论。
```

只定位，不修改正式实现：

```text
使用 tool-runtime-debug 定位这个 aclrtStreamWaitEvent / 资源释放异常。
只读分析源码与日志，暂不修改正式实现，说明根因假设、代码位置、证据和仍待核实的缺口。
```

复核已有修复：

```text
检查当前 Host Runtime 补丁是否完整。
对照四类主机不变量和受影响路径核对失败分支、容量边界与同步释放顺序，
说明已验证的检查项与剩余风险。
```

### 结果交付

Agent 会按 `runtime-result/2.0` 输出根因摘要、最小改动说明、验证器/构建/NPU 运行结果、域外交接建议（如需要）以及实际查阅的证据；无法确认的原因或尚未执行的验证会明确标为 `UNRESOLVED` 或 `UNVERIFIED`。
