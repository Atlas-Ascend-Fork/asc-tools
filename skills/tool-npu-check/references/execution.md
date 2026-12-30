# 运行 npu-check

选择检查类型后读取本参考。保留应用原有的工作目录、环境、NPU 设备选择、参数和测试超时时间。不要编造应用
参数。如果项目已有 CANN 环境加载命令，运行前检查和 `npu-check` 必须复用该命令。否则将 `<CANN-install-dir>`
替换为实际安装目录，再加载环境。

```bash
cann_install_dir="<CANN-install-dir>"
source "${cann_install_dir}/cann/set_env.sh"
```

## 运行前检查

运行前确认已安装工具和目标应用：

```bash
command -v npu-check
npu-check --help
application="<application>"
test -x "${application}"
```

以当前工具的帮助输出作为命令行契约的权威依据。运行前还要确认：

- 应用属于[能力范围与限制](capability-boundaries.md)列出的已验证运行配置；
- 不使用 npu-check 时，应用能够在相同工作目录、参数和 NPU 设备下正常运行，并执行到需要检查的算子；
- 需要源码行号时，算子已按项目现有构建方式保留行号信息。

超出已验证运行配置时，将对应能力标记为不支持或未知，不把运行结果解释为有效检查结论。环境或命令异常时，
保留原始报错并按[故障排查](troubleshooting.md)处理。

## 标准调用

使用已有应用命令替换 `<application>` 及其参数。下面是 Bash 模板，使用数组保存参数，避免带空格的参数被错误
拆分。模板统一添加 `--` 分隔符；当应用路径或参数以 `-` 开头时，该分隔符不可省略。

```bash
# 创建本次运行专用的临时目录，避免覆盖已有日志。
capture_dir="$(mktemp -d)"
raw_log="${capture_dir}/npu-check.log"
application="<application>"
application_args=(<existing arguments>)
filter_args=()

# 在条件中捕获退出状态，避免触发调用者的 errexit。
if npu-check --tool memcheck "${filter_args[@]}" \
  -- "${application}" "${application_args[@]}" >"${raw_log}" 2>&1; then
  run_status=0
else
  run_status=$?
fi

printf 'npu-check exit status: %s\n' "${run_status}"
printf 'npu-check log: %s\n' "${raw_log}"
```

这里的“原始捕获日志”是未经修改的终端输出，可能同时包含 `npu-check` 检查报告和被测应用自身的输出；它不是一份
只包含检查报告的文件。

仅检查同步问题时，将检查类型参数替换为：

```bash
npu-check --tool synccheck
```

用户选择同时检查内存访问和同步时，检查类型参数使用：

```bash
npu-check --tool memcheck --tool synccheck
```

检查初始化或内存访问竞争时，分别使用 `--tool initcheck` 或 `--tool racecheck`；需要四种检查时使用：

```bash
npu-check --tool memcheck --tool synccheck --tool initcheck --tool racecheck
```

只启用用户选择的检查类型，重复指定同一工具不会重复检查。

所有变体都必须保留相同的应用命令、终端重定向和退出状态捕获。不要改写、摘录后覆盖或手工拼接原始日志；如果
需要摘录诊断，保留原始文件并在回答中注明摘录位置。

### 启动筛选

筛选参数必须放在 `--` 之前，应用自己的同名参数必须放在 `--` 之后。使用 Bash 数组保留参数边界，例如：

```bash
filter_args=( -k "$kernel" -s 2 -c 3 )
npu-check --tool memcheck "${filter_args[@]}" -- ./sample
```

筛选只支持单流应用；窗口、名称匹配和占位语义见[检查能力](check-capabilities.md#kernel-启动筛选)。记录完整的筛选参数以及应用实际执行的启动数量。

精确 `-k` 需要应用实际加载的设备 ELF 原始入口符号。不要把源码函数名、反修饰签名或 Host 可执行文件符号直接传给 `-k`。可用以下命令确认带 Kernel 元数据的入口：

```bash
readelf -Ws device.o | awk '$4 == "FUNC" && $5 == "GLOBAL" && $7 != "UND" {print $8}'
readelf -SW device.o | grep -F '.ascend.meta.'
```

`regex:` 匹配 Runtime 完整注册名。按单个 MIX 成员筛选时只启用 `memcheck`，要检查整个 MIX 启动则匹配完整注册名。精确模式入口无法关联或隔离无法验证时，工具保留原始启动并标记筛选分析不完整，不能把该启动计入实际完成检查的数量。

被测应用在 NPU 核函数下发后必须调用 `aclrtSynchronizeStream` 或
`aclrtSynchronizeStreamWithTimeout`。工具会在这些流同步接口调用时导出并处理当前流的检测数据；应用只下发
核函数而不调用任一接口时，不能把没有诊断解释为检查通过。

指定 `--log-file <path>` 后，文件仅保存检查报告与工具消息，报告不再打屏；应用 stdout/stderr 只输出到终端，
不写入该文件。分别保留工具日志文件和终端原始捕获，并关联同一次执行的命令与退出状态。工具提示可能同时出现
在两处，不应重复计为独立证据。

## 超时结果

`npu-check` 在应用正常退出时汇总检查报告。应用被外部超时或信号终止而未执行正常退出流程时，工具可能收不到
完整报告；缺少完整报告时，工具不能给出有效检查结论。应保留原始捕获日志、
`npu-check` 退出状态以及超时或信号信息，将本次检查判定为未完成。终止前的应用输出只能说明应用执行状态，不能
代替 `npu-check` 检查报告，也不能据此声明检查通过或已发现检查问题。只有工具已经输出完整报告时，才按
[报告阅读](result-interpretation.md)判断其可信度。

## 结果判定规范

进程退出状态只能说明命令如何结束，不能单独代表检查结论。应共同保留：

- 未使用 `--log-file` 时，未经改写的原始捕获日志；
- 使用 `--log-file` 时，工具日志文件和终端原始捕获；
- 完整执行命令、工作目录、检查类型、CANN/NPU 环境和工具版本；
- `run_status`，以及外层超时或信号终止信息；

根据这些原始证据判断诊断可信度，不使用固定文字或字段是否存在进行机械校验。报告来源不明、被手工
拼接、跨版本混用，或关键信息相互冲突时，应说明具体疑点并判断为不可靠。工具已完整发送报告并明确标记
`report_truncated=true` 时，其中上下文充分的明确诊断可判断为部分可靠并予以保留，但不能据此声明完整通过；
应用被终止且工具未收到完整报告时，本次检查没有有效结论。
