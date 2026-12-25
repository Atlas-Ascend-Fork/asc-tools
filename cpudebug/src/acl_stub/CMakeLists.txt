# Copyright (c) 2025 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.
cmake_minimum_required(VERSION 3.16.0)
project(cpudebug_acl_stub)

add_library(cpudebug_acl_stub SHARED
  ascendc_acl_stub.cpp
  kernel_fp16.cpp
)

if(BUILD_OPEN_PROJECT)
  target_include_directories(cpudebug_acl_stub SYSTEM PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../../include
  )
else()
  target_include_directories(cpudebug_acl_stub PRIVATE
    ${TOP_DIR}/inc/external
    ${CMAKE_CURRENT_SOURCE_DIR}/../../include
  )
endif()

target_compile_definitions(cpudebug_acl_stub PRIVATE
  ASCENDC_CPU_DEBUG=1
)

target_link_libraries(cpudebug_acl_stub PRIVATE
  $<BUILD_INTERFACE:intf_pub>
  $<BUILD_INTERFACE:acl_rt_headers>
  cpudebug_stubreg
  unified_dlog
  c_sec
)

target_link_options(cpudebug_acl_stub PRIVATE
    $<$<CONFIG:Release>:-s>
)

install(TARGETS cpudebug_acl_stub
    DESTINATION tools/cpudebug/lib64 ${INSTALL_OPTIONAL}
    PERMISSIONS OWNER_READ OWNER_EXECUTE GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE
    COMPONENT asc-tools
)

install(CODE
  "execute_process(
      COMMAND ${CMAKE_COMMAND} -E create_symlink
      libcpudebug_acl_stub.so
      libascendc_acl_stub.so
      WORKING_DIRECTORY \"\${CMAKE_INSTALL_PREFIX}/tools/cpudebug/lib64\"
  )"
  COMPONENT asc-tools
)
