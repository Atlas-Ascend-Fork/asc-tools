# 通用实现片段与检查

`vector_primitives.h` 包含 float32 的 Brcb 八行微块和 Compare→Select 选择，完整前提写在各函数上。它们没有宏 tile/分派、GM 所有权或内存分配，调用者负责这些对象；不能直接当完整算子。源 API 为 CANN 9.0.0 dav-2201。核验状态记录在 [来源账本](../../references/implementation-audit.md)。

`compile_probe.cpp` 用真实队列和 GM 读写实例化这两个片段，并分别实例化 NORMAL/DISABLE cache hint。原版使用 CANN 9.0.0 bisheng 和 `--npu-arch=dav-2201 --cce-aicore-only -O2` 编译验证这一探针。它没有 host launcher；编译产物不代表已运行 NPU，也不支持超出注释约定的输入分配。

`python -B check_algorithms.py` 在 CPU 上对照独立语义：16位分段的 int64 精确有序比较与原生整数比较，在线/分段 attention 与稳定 dense softmax，split-K 的最终化位置。随机输入固定种子，边界包含全 int64 范围、相邻大整数、空/全遮罩/短尾和空分段。测试不依赖 NumPy/设备，也不实现完整 AscendC kernel；不证明 float32 实际舍入、同步或性能。

知识条目中的片段按当前任务 shape/dtype/允许精度实例化后，还需当前工具链编译、完整原生正确性、资源/同步与正式性能检查。已有来源和适用条件足够时直接实施；not_measured 不要求重新跑本目录探针。只有关键知识缺口/冲突/反证才作局部核验。完整候选在 O 内真实编译/链接；成功后冻结，再进行正式验收。
