#!/bin/bash
# ----------------------------------------------------------------------------------------------------------
# Copyright (c) 2026 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.
# ----------------------------------------------------------------------------------------------------------

# ============================================================================
# Ascend C Kernel 直调运行脚本
# 编译 → 生成测试数据 → 运行 → 精度验证
#
# 用法：
#   bash run.sh              # 完整流程（含编译）
#   bash run.sh --skip-build # 跳过编译，复用已有产物（代码审查阶段使用）
#   bash run.sh --torch      # 跳过可执行文件通路，只跑 PyTorch 通路
#
# 可选环境变量（默认与 CMakeLists.txt / register.cpp 保持一致）：
#   OP_NAME     算子名与可执行文件名（默认 add_custom）
#   OP_SO_NAME  PyTorch 扩展库文件名（默认 lib${OP_NAME}_ops.so）
#
# 退出码：
#   0  全部步骤成功
#   1  某步骤失败（stderr 有具体说明）
# ============================================================================
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BUILD_DIR="${SCRIPT_DIR}/build"
cd "${SCRIPT_DIR}"

# [MODIFY] 替换为实际的算子名称（默认与 CMakeLists.txt / register.cpp 对齐，支持环境变量覆盖）
export OP_NAME="${OP_NAME:-add_custom}"
export OP_SO_NAME="${OP_SO_NAME:-lib${OP_NAME}_ops.so}"

SKIP_BUILD=0
TORCH_ONLY=0
for arg in "$@"; do
    case "$arg" in
        --skip-build) SKIP_BUILD=1 ;;
        --torch)      TORCH_ONLY=1 ;;
    esac
done

# 统一错误输出函数
die() { echo "ERROR: $*" >&2; exit 1; }

# 统一 PyTorch 通路验证：固定在工程根目录执行并校验前置产物
run_torch_verify() {
    cd "${SCRIPT_DIR}"
    [ -d "${BUILD_DIR}" ] || die "build 目录不存在（${BUILD_DIR}），请先去掉 --torch 执行 bash run.sh 完成编译"
    [ -f "${BUILD_DIR}/${OP_SO_NAME}" ] || die "动态库 ${BUILD_DIR}/${OP_SO_NAME} 不存在（OP_NAME=${OP_NAME}），请先完成编译或检查 OP_NAME/OP_SO_NAME 是否与 CMakeLists.txt 扩展库产物一致"
    echo "=== PyTorch 通路验证 ==="
    python3 "${SCRIPT_DIR}/scripts/test_torch.py" || die "PyTorch 通路验证失败（test_torch.py 返回非零）"
}

echo "=== [1/4] 设置 CANN 环境 ==="
[ -n "${ASCEND_HOME_PATH:-}" ] || die "ASCEND_HOME_PATH 未设置，请先配置 CANN 环境"
source "${ASCEND_HOME_PATH}/set_env.sh" || die "set_env.sh 执行失败"

if [ "${TORCH_ONLY}" -eq 1 ]; then
    run_torch_verify
    echo "=== 完成 ==="
    exit 0
fi

if [ "${SKIP_BUILD}" -eq 1 ]; then
    [ -f "${BUILD_DIR}/${OP_NAME}" ] || die "--skip-build 指定但 ${BUILD_DIR}/${OP_NAME} 不存在，请先完整编译"
    echo "=== [2/4] 跳过编译（复用已有产物）==="
else
    echo "=== [2/4] 编译 ==="
    mkdir -p "${BUILD_DIR}"
    cd "${BUILD_DIR}"
    cmake "${SCRIPT_DIR}" || die "cmake 配置失败"
    make -j4 || die "make 编译失败"
fi

echo "=== [3/4] 生成测试数据 ==="
cd "${BUILD_DIR}"
python3 "${SCRIPT_DIR}/scripts/gen_data.py" || die "gen_data.py 执行失败"

echo "=== [4/4] 运行 Kernel ==="
rm -f "${BUILD_DIR}/output/output.bin"
"${BUILD_DIR}/${OP_NAME}" || die "Kernel 运行失败（exit code $?）"
[ -f "${BUILD_DIR}/output/output.bin" ] || die "Kernel 运行后 output.bin 不存在（静默失败）"

echo "=== 精度验证 ==="
python3 "${SCRIPT_DIR}/scripts/verify_result.py" "${BUILD_DIR}/output/output.bin" "${BUILD_DIR}/output/golden.bin" \
    || die "精度验证失败（verify_result.py 返回非零）"

run_torch_verify

echo "=== 完成 ==="
exit 0
