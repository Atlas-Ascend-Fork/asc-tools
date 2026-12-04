# A-WINDOW-QUANT

依据 [P-WINDOW-QUANT](../families/window-and-quantization/FAMILY.md)，实现见 [O-WINDOW-QUANT](../../optimization/techniques/window-and-quantization.md)。

- A-HALO-REUSE：将输出窗口集合的重复 GM 读取替换为一次有效输入矩形加载、多个局部消费者。绑定输出区域、输入覆盖公式、边界、分母、所有者和最后消费。物理 allocation 可容纳所有中间区，输出无漏算/重叠写，完整流量与指令证据验证复用。
- A-PARAM-REUSE：将相同 scale/offset 区域的多次 load 替换为局部驻留跨多行消费。绑定 axis、参数映射、精确消费范围、参数保持区与释放时点；参数变化时必须重载。维持乘加、舍入、饱和、cast 顺序，完整输出及全部尾部正确。

两项 Action 的共有判据是实际减少了同一数据区域的重复移动；仅变更 tile 名或扩大 buffer 不够。收益还需扣除新增索引、搬移和任务粒度成本。来源及不适用反例见 [K-WINDOW-QUANT](../../../mental-model/knowledge/window-and-quantization.md)。
