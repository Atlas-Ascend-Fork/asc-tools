# 可调整的矩形搬运与 16 位转置示例

入口：[实现文件](../examples/vector-layout/layout_primitives.h)、[CPU 几何账本与自检](../examples/vector-layout/check_geometry.py)。对应 O-COPY-GEOMETRY、A-BULK-MOVE/A-PARTITION；完整调用选择使用 [K-VECTOR-COMPLETE-COST](../mental-model/knowledge/vector-complete-cost.md)。

这些是按公开 API 重新编写的教学实现，没有读取任务源码，也不包含任务入口、shape 分派或调优常量。来源与 SDK SHA256 见 [来源清单](vector-layout-sources.json)。当前以 CANN 9.0.0、dav_c220/2201 的 AIV 路径为适用对象；其它架构须重新查证。32B 与 16×16 是本处 API 几何，不是推荐的 kernel tile。

## RectCopy16：独立两端行距、可变有效尾部

输入、输出各是元素连续、行间可有间隔的二维区域，payload 为 uint16_t，输出与输入不重叠。初始化一次，随后可复制多个满足上界的矩形。host 必须在调用前验证：

- 调用 Init 时 1≤maxRows≤4095、maxCols≥1、2×maxCols≤2097151；Copy 时 0≤rows≤maxRows、0≤cols≤maxCols。空区域不发 DMA；零任务跳过本 worker 的初始化，是否免 kernel 启动由调用契约决定。
- srcPitch、dstPitch、offset 均按元素；pitch≥cols；多行时 2×(pitch-cols)≤UINT32_MAX。单行 gap 无用途，代码置零；offset 和最后有效元素落在各自实际分配范围，乘加在缩窄前检查溢出。
- 每个 UB 行占 align_up(2×cols,32) 字节；预留为 slots×maxRows×align_up(2×maxCols,32)，slots 取 1 或 2，并加入同 kernel 其它缓冲后核对可用 UB 与事件资源。输入输出通过 TQueBind 共用这份物理区，不重复计为两份。
- 有效输出是 rows×cols，不含 UB padding；没有 Vector 消费 padding，所以无需全块清零。加入 Gather、归约或其它会读 padding 的阶段后，重新证明读集覆盖；不能继续套用“不清零”。

普通 DataCopyPad 的 blockLen 是有效字节，GM stride 是块尾到下一块头的字节间隔，UB stride 是额外 32B 块数。代码两次 UB stride=0，由 DMA 自行按对齐行距推进。改变为固定 UB pitch 时，应令 gap=(pitch_bytes-align_up(valid_bytes,32))/32，并相应增加分配；不能把 GM 的 pitch-cols 原样填到 UB stride。[VL-DMA-API、VL-DMA-STRUCT、VL-DMA-IMPL]

队列的 Alloc→load→EnQue→DeQue→store→Free 表达 MTE2→MTE3 与释放后的复用依赖；不需要人为 UB→UB copy 来建立同步。[VL-QUE-PRACTICE、VL-QUE-API] slots=2 只提供更多存储，不能证明小矩形已获得有效 overlap。源/目的别名或原位转置不在此示例契约中。

换 dtype 时必须重新确认对应型号对 DataCopyPad 的类型支持，并把 sizeof(T)、字节数上限、padding 及 UB 预算一起更新。原位型重解释不是浮点数值转换；不得将任意 32 位排列拆成此处的 16 位逻辑而不证明两半重组关系。反例：不规则 gather、行内有空洞、负 stride、跨核重叠输出，均不能直接套用这个矩形 copy。

## Transpose16Local / Transpose16Tile：原生重排和同步边界

Transpose16Local 处理完整 16×16 的 uint16_t 微块。两端 UB 起点 32B 对齐、互不重叠，各有至少 (15×pitch+16) 个元素，pitch≥16 且是 16 的倍数。dense pitch=16 使用双参数 Transpose；独立行距使用 TransDataTo5HD 的 16 个行 LocalTensor、repeat=1、两个 repeat stride=0。SDK 中前者落到 vtranspose，后者 b16 路径落到 scatter_vnchwconv_b16 并配置 VA；行列表生成也有 setup 成本。[VL-TRANSPOSE-API、VL-TRANSPOSE-DISPATCH、VL-TRANSPOSE-IMPL]

Transpose16Tile 的两个 GM pitch 均须≥16，2×(pitch-16)≤UINT32_MAX，offset 与最后有效元素落在各自分配内。它演示完整 load→input queue→原生重排→output queue→store 链，默认 dense UB，也接受独立且合法的两端 UB pitch。两份预留分别是 16×srcUbPitch×2 与 16×dstUbPitch×2 字节（默认各 512B），必须联合检查容量与乘法范围；FreeTensor 保留最后消费者到后续复用的事件。Local helper 本身不提供 DMA 同步，不能裸插在异步 DataCopyPad 之后。若连续 Vector 操作互相依赖，按目标 API 补 V 管线依赖，不把 PIPE_V 当成 MTE 交接。

较大的二维矩阵可先选宏 tile，再在片上遍历完整微块；输入区域 (r,c,h,w) 的转置输出归属为 (c,r,w,h)，两端 pitch 分别推导。宏 tile 的 DMA 批量、微块列表构造、输出布局和 owner 数必须共同计价，不能因为单次微块指令原生就认定整算子快。

**该实现不处理不足 16 的转置边缘。** 当 h 或 w 不足时，单纯缩短 DMA 并不能缩短固定指令读集：需提供完整合法 staging 并定义被读取的剩余位置，随后只写真实转置区域；或使用另一个已经验证的 tail 路径。初始化、边缘搬运和排空应计入最慢 owner。不得用 GM 越界读取“补齐”。copy 的任意短尾支持不意味着 transpose 也支持。

反例：B8/B32 元素、不同格式的 NZ、任意多轴排列、原位重叠，不能直接使用这组地址表。SDK 某个 TransposeParamsExt 分支与双参数 Transpose 的 dtype 检查也不同；同名 API 不能代替具体重载核验。参数或架构改变后重新核对 API，而不是只调整模板 T。

## 几何账本、验证范围与组合方法

CPU 脚本输出每 owner 的有效字节、UB 行跨度累计、源码 DMA 调用数、完整/尾块数，供 D/P 对齐工作账本。它不猜测带宽、周期或“最优核数”；UB 行跨度不是 GM 实际物理事务流量，源码两次 API 也不是 PMU 两条指令的保证。

tiles 的 block-cyclic 分配是一个公开通用候选：tile j 属于 j mod B。kernel 可用 j=GetBlockIdx(); j<J; j+=GetBlockNum() 实现；host 保证 blockDim 与 B 相同、每个输出唯一所有者、边缘尺寸有效。连续区间分配有更好的地址邻近性时可保留；block-cyclic 也可能让某些 owner 集中接到同类尾块。用完整逐 owner 账本比较，不把 job 数均衡视为字节或时间均衡。

运行 python -B examples/vector-layout/check_geometry.py：240 个纯 CPU 矩形组合验证独立 GM pitch、四种元素宽度、所有权无重叠/遗漏、短尾、UB 未定义填充不会写入 GM、输出间隙及末端哨兵不变；另含两组转置地址映射及四项非法描述符检查。它没有执行 C++ 或模拟 Ascend 指令，同步正确性和类型编译仍须由目标工具链验证。

设备检查须绑定源码及编译对象：先编译本 header 的独立测试入口，再用 sentinel/bit pattern 验证 copy 与 full transpose；转置须比较全部 uint16 位型并覆盖独立 pitch。随后由任务执行者将适用片段组合进真实任务，检查完整尾部、所有输出和每 owner 生命周期。独立性能仍覆盖 host/kernel 全调用，不能用这个微块示例的时间或 CPU 自检推定候选已通过。

当前状态：CPU 地址模型已通过；控制侧独立 TU 用 CANN 9.0.0 bisheng --npu-arch=dav-2201 编译通过。动态参数覆盖 RectCopy16::Init/Copy、Transpose16Tile::Init/Run 和两个 transpose 分支，生成非空 device functions（rect 1532B、transpose 2308B）。被检 header SHA256 为 d1b89ee1e3b3d56302a7cf47cb5bf5484e5b3fbaaa293ddae5a4e2c2e7997d55；改变源码后须重建验证。该回执只证明编译，未执行 NPU 正确性或性能。
