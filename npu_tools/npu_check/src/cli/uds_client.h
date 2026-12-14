/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#ifndef NPU_TOOLS_NPU_CHECK_SRC_CLI_UDS_CLIENT_H
#define NPU_TOOLS_NPU_CHECK_SRC_CLI_UDS_CLIENT_H

#include "uds_transport.h"

#include <cstdint>
#include <string>
#include <vector>

namespace npucheck::ipc {

class UdsClient {
public:
    UdsClient() = default;
    ~UdsClient();
    UdsClient(const UdsClient&) = delete;
    UdsClient& operator=(const UdsClient&) = delete;

    // Takes ownership of an accepted descriptor after the listener has authenticated the peer.
    bool ConfigureAccepted(
        int fd, uint64_t sessionId, uint32_t peerPid, DeadlineMs deadline, const ConfigureRequest& configure,
        std::string& error);
    // 采集阶段读取后续帧。deadline 传 npucheck::ipc::NO_DEADLINE 表示不设超时 —— 应用可能跑数小时。
    npucheck::ipc::IoStatus Receive(
        npucheck::ipc::Frame& frame, npucheck::ipc::DeadlineMs deadline, std::string& error,
        bool includeOptional = false);
    void Close();

    // 与对端协商出的 minor，取双方较小值。V1 恒为 0，供维测日志记录。
    uint16_t NegotiatedMinor() const { return negotiatedMinor_; }

private:
    bool ExchangeHandshake(
        uint64_t sessionId, uint32_t peerPid, DeadlineMs deadline, const ConfigureRequest& configure,
        std::string& error);
    bool ConfigureServer(DeadlineMs deadline, const ConfigureRequest& configure, std::string& error);
    bool WaitReady(DeadlineMs deadline, std::string& error);
    bool CheckServerIdentity(uint32_t childPid, npucheck::ipc::DeadlineMs deadline, std::string& error);
    bool Send(
        npucheck::ipc::MessageType type, const std::vector<uint8_t>& payload, npucheck::ipc::DeadlineMs deadline,
        std::string& error);

    int fd_ = -1;
    uint16_t negotiatedMinor_ = npucheck::ipc::PROTOCOL_MINOR;
    uint64_t sessionId_ = 0;
    uint64_t sendSequence_ = 1;
    uint64_t receiveSequence_ = 1;
};

} // namespace npucheck::ipc

#endif // NPU_TOOLS_NPU_CHECK_SRC_CLI_UDS_CLIENT_H
