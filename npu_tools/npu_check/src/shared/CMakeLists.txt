# ----------------------------------------------------------------------------------------------------------
# Copyright (c) 2026 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.
# ----------------------------------------------------------------------------------------------------------

cmake_minimum_required(VERSION 3.16.0)
project(npu_check_common LANGUAGES CXX)

find_package(Threads REQUIRED)

add_library(npu_check_common STATIC
  report_counts.cpp
  wire_protocol.cpp
  uds_transport.cpp
)
target_compile_features(npu_check_common PUBLIC cxx_std_17)
target_compile_definitions(npu_check_common PUBLIC
  _GLIBCXX_USE_CXX11_ABI=0
)
target_include_directories(npu_check_common PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
)
target_link_libraries(npu_check_common PUBLIC Threads::Threads)
set_target_properties(npu_check_common PROPERTIES
  POSITION_INDEPENDENT_CODE ON
  CXX_VISIBILITY_PRESET hidden
  VISIBILITY_INLINES_HIDDEN YES
)

# Header-only logging macros; propagate their include path and dlog dependency.
add_library(npu_sanitizer_plog INTERFACE)
target_include_directories(npu_sanitizer_plog INTERFACE
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
)
target_link_libraries(npu_sanitizer_plog INTERFACE unified_dlog)
