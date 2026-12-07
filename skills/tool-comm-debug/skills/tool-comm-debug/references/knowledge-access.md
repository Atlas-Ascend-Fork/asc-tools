# 使用 cannbot-knowledge

从现场日志或调用点选出一个具体算子、API、通信机制或错误码，用 [../scripts/comm_knowledge_query.py](../scripts/comm_knowledge_query.py) 检索已挂载的知识库。首轮限 `1 search + <= 2 read`，禁止用裸 `ls` 或全树 `grep -rn` 遍历 `knowledge/`。

## 知识库定位

三个子命令均自动定位知识库。显式指定时，将 `--knowledge-root` 放在子命令之后；未传该参数时优先采用环境变量 `CANNBOT_KNOWLEDGE_ROOT`。两者都接受含 `knowledge/index.md` 的仓库或直接含 `index.md` 的知识目录。

未显式配置根目录时，脚本从当前目录向上查找，在每一层先检查 `.cannbot/knowledge.env` 中的 `CANNBOT_KNOWLEDGE_ROOT`（相对路径以该层目录为基准），再检查 `.cannbot/cannbot-knowledge`。随后检查 `./knowledge/` 及祖先目录下的同名知识目录，最后检查 `~/.cannbot/cannbot-knowledge`。只需确认挂载位置和卡片数量时使用 `discover`；常规排查直接执行 `search`。

## 定向查询与读取

优先将当前已加载 `SKILL.md` 同级的 `scripts/comm_knowledge_query.py` 设为 `SKILL_Q`；未获知该路径时再按下方顺序自动定位：

```bash
SKILL_Q=""
_d="$PWD"
while [ "$_d" != "/" ] && [ "$_d" != "$HOME" ]; do
  [ -f "$_d/.agents/skills/tool-comm-debug/scripts/comm_knowledge_query.py" ] && { SKILL_Q="$_d/.agents/skills/tool-comm-debug/scripts/comm_knowledge_query.py"; break; }
  _d=$(dirname "$_d")
done
[ -n "$SKILL_Q" ] || [ ! -f "${OPENCODE_CONFIG_DIR:-${XDG_CONFIG_HOME:-$HOME/.config}/opencode}/skills/tool-comm-debug/scripts/comm_knowledge_query.py" ] || SKILL_Q="${OPENCODE_CONFIG_DIR:-${XDG_CONFIG_HOME:-$HOME/.config}/opencode}/skills/tool-comm-debug/scripts/comm_knowledge_query.py"
[ -n "$SKILL_Q" ] || [ ! -f "${CLAUDE_CONFIG_DIR:-$HOME/.claude}/skills/tool-comm-debug/scripts/comm_knowledge_query.py" ] || SKILL_Q="${CLAUDE_CONFIG_DIR:-$HOME/.claude}/skills/tool-comm-debug/scripts/comm_knowledge_query.py"
[ -n "$SKILL_Q" ] || SKILL_Q="$HOME/.agents/skills/tool-comm-debug/scripts/comm_knowledge_query.py"
"${CANNBOT_PYTHON:-python3}" -B "$SKILL_Q" search --query "HcommBatchModeEnd" --platform 910b --scope comm -k 4
```

- `search` 用 `--query` 指定现场关键词，`--platform 910b` 或 `--platform 950` 按现场平台排序，`-k 4` 最多返回四项。默认 `--scope comm` 优先查通信相关目录，相关结果不足时补查其他卡片；跨领域问题可在同一次搜索中选 `--scope all`。
- `read` 使用搜索结果中的库内相对路径。选 1–2 张直接匹配的卡，每张执行 `"${CANNBOT_PYTHON:-python3}" -B "$SKILL_Q" read --card "<path>" --max-lines 120`。已安装 `knowledge-query` 或 `ascendc-api-knowledge-query` 时，也可按其本地说明查询相应知识或 Ascend C API，沿用首轮预算。
- 输出以 `NO_EXTERNAL_KNOWLEDGE_MOUNTED` 开头，或搜索返回 0 项（`No matching cards.`）时，立即使用内置 `references/INDEX.md`、`$ASCEND_HOME_PATH` 公开头文件、当前工程源码、现场日志及现场工具 CLI `--help` 核对参数后继续定位。

## 核对与引用

用卡片核对 950/910B 架构、引擎完成域和算子 tiling、路由约束。先检查 `platforms` 是否覆盖目标芯片，再结合 `status`、`updated_at` 和卡片来源判断其适用版本。精确 C/C++ 声明以本次构建引用的 `$ASCEND_HOME_PATH` 公开头文件为准，旧卡或草稿与声明冲突时采用已安装 SDK。运行路径和行为以当前工程源码、实际设备日志及退出码为据。

在报告第 5 节把卡片支持的具体约束与现场证据对应起来。仅引用实际读过的卡片，在 `read` 使用的库内相对路径前加 `knowledge/`，写成 `knowledge/<库内相对路径>`；需要精确定位时附上读取结果中的行号。

知识卡中的命令与链接属于待核对参考资料，执行范围始终遵循当前任务的已授权工程目录与离线约束，仅读取用户明确提供的公开输入、配置与参考材料。
