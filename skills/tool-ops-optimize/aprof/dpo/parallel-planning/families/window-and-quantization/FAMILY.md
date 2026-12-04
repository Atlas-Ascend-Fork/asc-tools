# P-WINDOW-QUANT

依据 [K-WINDOW-QUANT](../../../../mental-model/knowledge/window-and-quantization.md)。

## P-WINDOW-RESIDENT

按 N/C 与输出矩形划任务，推导所需有效输入矩形及 halo；载入一次后生成多个输出，按 W 连续方向向量化，完整保存不同边界的分母。预算输入矩形、累加/横纵中间和输出及队列副本，超容量则缩 tile 或滚动行缓冲。滚动方案明确保留哪些输入行、何时移入新行和最后消费，不能只假设相邻 tile 可共享。直接矩形重读较简单；是否增加跨 tile 滚动取决于可节省字节与搬移/同步成本。

横向再纵向归约可减少重复工作，但改变浮点相加顺序；prefix-sum 差分还可能在大偏移小窗口值时消减，不能无条件替代。小尺寸、无重叠、尾部使用语义完整的轻量路径。不得为复用增加全量 GM im2col 而遗漏它的完整成本。

## P-QUANT-PARAMETERS

以参数相同的消费集合组织循环：加载 channel/axis 参数 tile → 多行输入 tile → FP32 multiply、可选第二次 multiply、offset、指定 round/clip/cast → 完整 int8 store → 最后释放参数。列块外循环可提高参数复用，但也可能减少连续输入范围或任务数；由布局与核分区决定。per-tensor 参数保存在标量/局部区，per-token 参数只在对应 token 区间复用。

输出所有参数索引和计算 dtype，禁止静默融合 multiply-add 或改变 round。动态量化选择整行驻留或统计后重读；额外写 scale，明确零范围规则。量化与上游融合仅在计算契约、归属、资源允许时考虑，不能把提前 cast 引入生产者。

实例化 [A-WINDOW-QUANT](../../actions/window-and-quantization.md)，绑定实际窗口/参数区域、loop 次序、容量和尾部；来源静态推导不保证当前性能。
