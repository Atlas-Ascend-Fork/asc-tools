/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */
#include "l2_cleaner.h"
#include "l2_clean_kernel.h"
#include "npu_compute_log.h"
#include <dlfcn.h>
#include <iterator>
#include <memory>
#include <new>
#include <string>

namespace aclpti::profiling {
namespace {

using AclrtcProg = void*;
using AclrtcCreateProgFunc = aclError (*)(AclrtcProg*, const char*, const char*, int, const char**, const char**);
using AclrtcDestroyProgFunc = aclError (*)(AclrtcProg*);
using AclrtcCompileProgFunc = aclError (*)(AclrtcProg, int, const char**);
using AclrtcGetBinDataSizeFunc = aclError (*)(AclrtcProg, std::size_t*);
using AclrtcGetBinDataFunc = aclError (*)(AclrtcProg, std::vector<char>::pointer elfBuffer);

template <class T>
T Original(aclrtApiId id)
{
    return reinterpret_cast<T>(acltoolGetOriginalRuntimeApi(id));
}

bool PreparationError(const char* stage, aclError status)
{
    ASCTOOL_ERROR("[aclpti] L2 cleaner preparation error stage=%s status=%d", stage, status);
    return false;
}

struct LibraryGuard {
    void operator()(void* handle) const
    {
        if (handle != nullptr) {
            (void)dlclose(handle);
        }
    }
};

bool ReadImage(
    AclrtcProg program, AclrtcGetBinDataSizeFunc getSize, AclrtcGetBinDataFunc getData, std::vector<char>& image)
{
    std::size_t bytes = 0;
    auto status = getSize(program, &bytes);
    if (status != ACL_SUCCESS || bytes == 0 || bytes > image.max_size()) {
        ASCTOOL_ERROR("[aclpti] L2 cleaner invalid ELF size status=%d bytes=%zu", status, bytes);
        return false;
    }
    image.resize(bytes);
    status = getData(program, image.data());
    if (status != ACL_SUCCESS) {
        return PreparationError("aclrtcGetBinData", status);
    }
    return true;
}

bool Compile(std::int64_t arch, std::uint32_t tileBytes, std::vector<char>& image)
{
    void* library = dlopen("libacl_rtc.so", RTLD_LOCAL | RTLD_NOW);
    if (library == nullptr) {
        library = RTLD_DEFAULT;
    }
    const bool ownsLibrary = library != RTLD_DEFAULT;
    std::unique_ptr<void, LibraryGuard> libraryGuard(ownsLibrary ? library : nullptr);
    auto symbol = [library](const char* name) { return dlsym(library, name); };
    const auto create = reinterpret_cast<AclrtcCreateProgFunc>(symbol("aclrtcCreateProg"));
    const auto destroy = reinterpret_cast<AclrtcDestroyProgFunc>(symbol("aclrtcDestroyProg"));
    const auto compile = reinterpret_cast<AclrtcCompileProgFunc>(symbol("aclrtcCompileProg"));
    const auto getSize = reinterpret_cast<AclrtcGetBinDataSizeFunc>(symbol("aclrtcGetBinDataSize"));
    const auto getData = reinterpret_cast<AclrtcGetBinDataFunc>(symbol("aclrtcGetBinData"));
    if (create == nullptr || destroy == nullptr || compile == nullptr || getSize == nullptr || getData == nullptr) {
        ASCTOOL_ERROR("[aclpti] L2 cleaner preparation error stage=dlsym acl_rtc");
        return false;
    }
    AclrtcProg program = nullptr;
    auto status = create(&program, L2_CLEAN_SOURCE, "l2_clean.asc", 0, nullptr, nullptr);
    if (status != ACL_SUCCESS || program == nullptr) {
        return PreparationError("aclrtcCreateProg", status);
    }
    std::unique_ptr<AclrtcProg, AclrtcDestroyProgFunc> guard(&program, destroy);
    const std::string target = "--npu-arch=dav-" + std::to_string(arch);
    const std::string tileOption = "-DL2_CLEAN_TILE_BYTES=" + std::to_string(tileBytes);
    const char* options[] = {target.c_str(), tileOption.c_str()};
    ASCTOOL_DEBUG("[aclpti] L2 cleaner RTC target=%s tile_bytes=%u", target.c_str(), tileBytes);
    status = compile(program, static_cast<int>(std::size(options)), options);
    if (status != ACL_SUCCESS) {
        return PreparationError("aclrtcCompileProg", status);
    }
    return ReadImage(program, getSize, getData, image);
}

bool QueryDevice(
    aclrtGetDeviceInfoFunc info, std::int32_t device, std::int64_t& arch, std::uint32_t& blockCount,
    std::uint32_t& tileBytes)
{
    const auto id = static_cast<std::uint32_t>(device);
    std::int64_t blocks = 0;
    auto status = info(id, ACL_DEV_ATTR_NPU_ARCH, &arch);
    if (status != ACL_SUCCESS) {
        return PreparationError("ACL_DEV_ATTR_NPU_ARCH", status);
    }
    tileBytes = GetL2CleanTileBytes(arch);
    if (tileBytes == 0) {
        ASCTOOL_ERROR("[aclpti] L2 cleaner unsupported NPU arch=%lld", static_cast<long long>(arch));
        return false;
    }
    status = info(id, ACL_DEV_ATTR_VECTOR_CORE_NUM, &blocks);
    if (status != ACL_SUCCESS || blocks <= 0 || blocks > static_cast<std::int64_t>(UINT32_MAX)) {
        ASCTOOL_ERROR(
            "[aclpti] L2 cleaner invalid vector core count=%lld status=%d", static_cast<long long>(blocks), status);
        return false;
    }
    blockCount = static_cast<std::uint32_t>(blocks);
    return true;
}
} // namespace

bool L2Cleaner::Initialize(std::int32_t device)
{
    const auto info = Original<aclrtGetDeviceInfoFunc>(ACL_RT_API_aclrtGetDeviceInfo);
    const auto load = Original<aclrtBinaryLoadFromDataFunc>(ACL_RT_API_aclrtBinaryLoadFromData);
    const auto lookup = Original<aclrtBinaryGetFunctionFunc>(ACL_RT_API_aclrtBinaryGetFunction);
    const auto allocate = Original<aclrtMallocFunc>(ACL_RT_API_aclrtMalloc);
    free_ = Original<aclrtFreeFunc>(ACL_RT_API_aclrtFree);
    unload_ = Original<aclrtBinaryUnLoadFunc>(ACL_RT_API_aclrtBinaryUnLoad);
    launch_ = Original<aclrtLaunchKernelWithArgsArrayFunc>(ACL_RT_API_aclrtLaunchKernelWithArgsArray);
    if (device < 0 || info == nullptr || load == nullptr || lookup == nullptr || allocate == nullptr ||
        free_ == nullptr || unload_ == nullptr || launch_ == nullptr) {
        ASCTOOL_ERROR("[aclpti] L2 cleaner invalid device or missing Runtime API device=%d", device);
        return false;
    }
    std::int64_t arch = 0;
    std::uint32_t tileBytes = 0;
    if (!QueryDevice(info, device, arch, blocks_, tileBytes) || !Compile(arch, tileBytes, image_)) {
        return false;
    }
    aclrtBinaryLoadOption option{};
    option.type = ACL_RT_BINARY_LOAD_OPT_MAGIC;
    option.value.magic = ACL_RT_BINARY_MAGIC_ELF_AICORE;
    aclrtBinaryLoadOptions options{&option, 1};
    auto status = load(image_.data(), image_.size(), &options, &binary_);
    if (status != ACL_SUCCESS || binary_ == nullptr) {
        return PreparationError("aclrtBinaryLoadFromData", status);
    }
    status = lookup(binary_, "L2CacheClean", &function_);
    if (status != ACL_SUCCESS || function_ == nullptr) {
        return PreparationError("aclrtBinaryGetFunction", status);
    }
    status = allocate(&workspace_, WORKSPACE_BYTES, ACL_MEM_MALLOC_HUGE_FIRST);
    if (status != ACL_SUCCESS || workspace_ == nullptr) {
        return PreparationError("aclrtMalloc", status);
    }
    return true;
}

bool L2Cleaner::Prepare(std::int32_t device)
{
    if (!attempted_) {
        attempted_ = true;
        try {
            ready_ = Initialize(device);
        } catch (const std::bad_alloc&) {
            ASCTOOL_ERROR("[aclpti] L2 cleaner preparation ran out of host memory device=%d", device);
            return false;
        }
        if (ready_) {
            ASCTOOL_DEBUG(
                "[aclpti] L2 cleaner ready device=%d blocks=%u image_bytes=%zu workspace_bytes=%zu", device, blocks_,
                image_.size(), static_cast<std::size_t>(WORKSPACE_BYTES));
        }
    }
    return ready_;
}

bool L2Cleaner::Run(aclrtStream stream, aclrtSynchronizeStreamFunc synchronize)
{
    if (!ready_ || synchronize == nullptr || inFlight_) {
        ASCTOOL_ERROR(
            "[aclpti] L2 cleaner invalid run state ready=%d sync_available=%d in_flight=%d", ready_,
            synchronize != nullptr, inFlight_);
        return false;
    }
    std::uint64_t bytes = WORKSPACE_BYTES;
    void* args[] = {&workspace_, &bytes};
    inFlight_ = true;
    const auto launch = launch_(function_, blocks_, stream, nullptr, args);
    const auto sync = synchronize(stream);
    inFlight_ = sync != ACL_SUCCESS;
    if (launch != ACL_SUCCESS || inFlight_) {
        ASCTOOL_ERROR("[aclpti] L2 cleaner failed launch=%d sync=%d", launch, sync);
        return false;
    }
    ASCTOOL_DEBUG("[aclpti] L2 cleaner synchronized");
    return true;
}

L2Cleaner::~L2Cleaner()
{
    if (inFlight_) {
        ASCTOOL_WARNING("[aclpti] retaining L2 device resources after synchronization failure");
        return;
    }
    if (workspace_ != nullptr && free_(workspace_) != ACL_SUCCESS) {
        ASCTOOL_WARNING("[aclpti] L2 workspace release failed");
    }
    if (binary_ != nullptr && unload_(binary_) != ACL_SUCCESS) {
        ASCTOOL_WARNING("[aclpti] L2 binary unload failed");
    }
}
} // namespace aclpti::profiling
