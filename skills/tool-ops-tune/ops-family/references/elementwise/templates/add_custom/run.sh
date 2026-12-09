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

# Unified error output helper
die() { echo "ERROR: $*" >&2; exit 1; }

# Unified PyTorch-path verification: run from the project root and check prerequisites
run_torch_verify() {
    cd "${SCRIPT_DIR}"
    [ -d "${BUILD_DIR}" ] || die "build directory does not exist (${BUILD_DIR}); run bash run.sh without --torch first to build"
    [ -f "${BUILD_DIR}/${OP_SO_NAME}" ] || die "shared library ${BUILD_DIR}/${OP_SO_NAME} does not exist (OP_NAME=${OP_NAME}); finish the build first or check that OP_NAME/OP_SO_NAME match the CMakeLists.txt extension target"
    echo "=== PyTorch path verification ==="
    python3 "${SCRIPT_DIR}/scripts/test_torch.py" || die "PyTorch path verification failed (test_torch.py returned non-zero)"
}

echo "=== [1/4] Set up the CANN environment ==="
[ -n "${ASCEND_HOME_PATH:-}" ] || die "ASCEND_HOME_PATH is not set; configure the CANN environment first"
source "${ASCEND_HOME_PATH}/set_env.sh" || die "set_env.sh failed"

if [ "${TORCH_ONLY}" -eq 1 ]; then
    run_torch_verify
    echo "=== Done ==="
    exit 0
fi

if [ "${SKIP_BUILD}" -eq 1 ]; then
    [ -f "${BUILD_DIR}/${OP_NAME}" ] || die "--skip-build given but ${BUILD_DIR}/${OP_NAME} does not exist; run a full build first"
    echo "=== [2/4] Skip the build (reuse existing artifacts) ==="
else
    echo "=== [2/4] Build ==="
    mkdir -p "${BUILD_DIR}"
    cd "${BUILD_DIR}"
    cmake "${SCRIPT_DIR}" || die "cmake configure failed"
    make -j4 || die "make build failed"
fi

echo "=== [3/4] Generate test data ==="
cd "${BUILD_DIR}"
python3 "${SCRIPT_DIR}/scripts/gen_data.py" || die "gen_data.py failed"

echo "=== [4/4] Run the kernel ==="
rm -f "${BUILD_DIR}/output/output.bin"
"${BUILD_DIR}/${OP_NAME}" || die "kernel run failed (exit code $?)"
[ -f "${BUILD_DIR}/output/output.bin" ] || die "output.bin missing after the kernel run (silent failure)"

echo "=== Precision verification ==="
python3 "${SCRIPT_DIR}/scripts/verify_result.py" "${BUILD_DIR}/output/output.bin" "${BUILD_DIR}/output/golden.bin" \
    || die "precision verification failed (verify_result.py returned non-zero)"

run_torch_verify

echo "=== Done ==="
exit 0
