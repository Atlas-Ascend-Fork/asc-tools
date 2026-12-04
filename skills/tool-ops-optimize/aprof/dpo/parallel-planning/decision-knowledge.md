# P：分解机制与比较完整调用

范围：CANN 9.0.0、dav2201/A2 类执行路径；具体容量与返回 tiling 仍由当前平台确定。按相关 family 读取本节。精确来源、版本、行号与 SHA256 见 [来源登记](decision-sources.json)。来源事实支持可实施性，以下成本推断帮助选择，均不保证当前任务获益；不迁移示例参数、历史胜参或 shape 答案。

## 矩阵分区

**来源事实。** 安装 SDK 的 normal K iterator 分别计算迭代次数、tailK 和末次 tileShape（M-KLOOP）。[SetOrgShape](https://www.hiascend.com/doc_center/source/en/CANNCommunityEdition/900/API/ascendcopapi/atlasascendc_api_07_0680.html) 的 Ka/Kb 描述实际搬运布局；改变它们须与真实数据布局一致（M-LAYOUT）。固定版本 [CATLASS](https://gitcode.com/cann/catlass) 的 Split-K 路径同时处理任务分配、部分和工作区、等待与归并（M-CATLASS）。内部 SDK 头文件用于理解当前分支，不是要求 O 依赖内部接口扩展。

**决策推断。** 较短分块即使最大循环数相同，也可能减少末次搬运或关键块工作；更多分块也可能增加总循环控制、输入服务、partial 和 merge。比较最长有效/对齐块、各核累计工作、波次及完整收尾，而非单一 ceil 计数。先明确保持布局的分区方案是否可行，再判断 packing 是否必要或只是附加优化。

**成本与反例。** 固定满块执行、padding、共享通路竞争或短 K 的 merge 主导都可抹去局部节省。packing 需计转换/补零、读写、workspace、同步和所有 launch；不能只测 partial。内建 [EnableMultiCoreSplitK](https://www.hiascend.com/doc_center/source/en/CANNCommunityEdition/900/API/ascendcopapi/atlasascendc_api_07_0682.html) 的清零、GM atomic、无 bias 限制属于该 API，不等于显式有序部分和方案的限制。

**待验假设。** 当前瓶颈是否随最长块缩短、packing 是否改善实际服务、额外归并能否被覆盖，由实现检查及完整配对测量判断。循环更少的失败组合不能否定所有分区机制。

## 归一化提前加载

**来源事实。** [ops-nn v9.0.0 的 AddRmsNorm](https://gitcode.com/cann/ops-nn/blob/0413e303e6cd1986b592c3e039f2579ac0f10b62/norm/add_rms_norm/op_kernel/add_rms_norm_single_n.h) FP32 single-N 路径使用分开的平方区域，在统计前发起 gamma、消费前等待，同时保护 sum store；它仍可使用标量因子与 Muls（N-NORM）。因此提前 gamma 不逻辑依赖向量倒数或 Brcb。官方同步文档规定跨 pipe 的 ready/reuse 依赖；源码发射时序不等于已测得重叠（N-SYNC/N-EVENT）。

**决策推断。** 当统计和 gamma 加载独立、共享存储冲突可用有界区域解决时，保留原后处理的提前加载是完整候选。独立平方/预取区是必要配套；倒数/广播替换另行比较。buffer 容量由存活区间推导，而非机械增加整行份数。

**成本与反例。** 新区域可能挤出整行驻留、缩小 tile 或增加尾段；提前加载可能与输入搬运竞争，短行没有足够覆盖窗口，已驻留 gamma 没有相同机会。Brcb 有真实源范围、块尺寸和初始化义务（N-BRCB），减少标量交接不能忽略新增向量/同步工作。保留统计顺序、epsilon、舍入点与所有 sum/rstd/y 输出。

**待验假设。** 有效重叠及两种后处理的净成本仍未知。组合无收益只反驳该组合预测；不能据此断言提前加载无益，也不能借不同背景下的控制推定最小候选会获胜。

## 索引更新

**来源事实。** CANN 9 的 [DataCopyPad](https://www.hiascend.com/doc_center/source/en/CANNCommunityEdition/900/API/ascendcopapi/atlasascendc_api_07_0265.html) 及 dav_c220 实现支持参数化搬运，并有局部对齐/范围约束（S-COPY）。[GatherMask](https://www.hiascend.com/doc_center/source/en/CANNCommunityEdition/900/API/ascendcopapi/atlasascendc_api_07_0071.html) 自定义 pattern 涉及真实位图和 mask 状态（S-GATHER）；索引转换须查匹配 dtype/rounding 的支持范围（S-CAST）。官方 sorted scatter 实现展示分段驻留与发布边界，但依赖排序输入和其自身算术契约（S-SORTED）。

**决策推断。** 沿原始 update ID 有序的 scalar scan、稳定列表或压缩索引流，都可识别连续 run；长 copy 不必绑定向量过滤。统一等待多个不连续 copy 与合并连续 copy 是不同机制。owner 负载比较需包括最长有序链、行状态容量和每 owner 重复 index 扫描；单热行不会因整行换 owner 而变短。

**成本与反例。** 随机稀疏匹配可能没有长 run；向量过滤新增位置生成、转换、padding、predicate/compact、V→S 同步与 scratch。共享索引结构新增建立/发布/同步，排序也不是免费。减少 owner 可少做索引准备，却增加状态和最长块；切列复制索引工作，拆更新链可能违反补偿次序。保留 x 恰一次、更新恰一次、未更新行及全部输出。

**待验假设。** transfer-only、metadata-only 与组合哪个覆盖当前目标更好，须在原预算内选择并测量。构建失败只更新接口与实现成本判断，不能写成性能失败；组合覆盖理由充分时可以优先组合，不设简单方案的普遍偏好。
