/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#ifndef NPU_TOOLS_NPU_CHECK_SRC_PROCESSOR_CHECKER_MEMORY_ANALYSIS_H
#define NPU_TOOLS_NPU_CHECK_SRC_PROCESSOR_CHECKER_MEMORY_ANALYSIS_H
#include "acl_san/aclsan_api.h"
#include "acl_san/aclsan_cbdata.h"
#include "checker/memory_state.h"
#include "checker/ub_layout.h"
#include "checker/memory_resources.h"
#include "checker/host_order.h"
#include "checker/racecheck/dependency_graph.h"
#include "checker/sync_ledger.h"
#include <set>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

namespace npucheck {
// Shared by checker adapters within one ToolManager session. No worker, polling,
// device allocation is required.
class MemoryAnalysis {
public:
    // Per-launch index over write operands. Querying a reader only visits writes that
    // overlap its read ranges instead of every access of the launch; the page commit
    // below is what keeps that filter from changing verdicts.
    struct WriteRange {
        uint64_t begin = 0;
        uint64_t end = 0;
        uint32_t access = 0;
    };
    struct StorageWrites {
        std::vector<WriteRange> ranges;     // sorted by begin
        std::vector<uint64_t> prefixMaxEnd; // running max end, for reverse pruning
        std::vector<uint32_t> validSources; // unique sources, sorted by immutable traversal rank
        std::vector<uint32_t> invalidSources;
        bool ranked = false;
    };
    // Append in fixed blocks so growing a large SIMT launch never relocates earlier operands.
    class SimtAccessLog {
        using Block = std::vector<AclsanDeviceMemoryAccessData>;
        static constexpr size_t ACCESSES_PER_BLOCK = 1024;
        std::vector<Block> blocks_;

    public:
        void push_back(const AclsanDeviceMemoryAccessData& access)
        {
            if (blocks_.empty() || blocks_.back().size() == ACCESSES_PER_BLOCK) {
                Block block;
                block.reserve(ACCESSES_PER_BLOCK);
                blocks_.push_back(std::move(block));
            }
            blocks_.back().push_back(access);
        }

        bool empty() const noexcept { return blocks_.empty(); }

        size_t size() const noexcept
        {
            return empty() ? 0 : (blocks_.size() - 1) * ACCESSES_PER_BLOCK + blocks_.back().size();
        }

        const std::vector<Block>& Blocks() const noexcept { return blocks_; }
    };

    struct Launch {
        void* stream = nullptr;
        bool registered = false;
        uint32_t expectedAicCount = 0;
        uint32_t expectedAivCount = 0;
        UbLayout ubLayout{};
        bool ubLayoutWarningLogged = false;
        std::vector<AclsanDeviceMemoryAccessData> memory;
        // SIMT bounds checks share launch/resource lifetime evidence, but do not
        // enter the SIMD dependency graph used by initcheck and racecheck.
        SimtAccessLog simtMemory;
        // Per launch, (physical core, invocation) identifies exactly one scalar SIMT_CALL.
        std::map<std::pair<uint32_t, uint64_t>, uint64_t> simtParents;
        std::vector<AclsanDeviceSimtUbRaceAccessData> simtEvents;
        void AddSimtEvent(const AclsanDeviceSimtUbRaceAccessData& event);
        size_t SimtEventCount() const { return simtParents.size() + simtEvents.size(); }
        std::vector<AclsanDeviceMemoryAccessData> dependencyOnly;
        std::map<race::Domain, uint64_t> registerMasks;
        std::vector<AclsanDeviceSyncData> sync;
        std::vector<AclsanDeviceRegisterStateData> registers;
        std::vector<AclsanDeviceVfData> vfs;
        std::vector<AclsanDeviceBarrierData> localBarriers;
        std::map<race::Instruction, std::set<uint32_t>> skippedFragments;
        std::set<std::string> reasons;
        bool inexactMemory = false;
        bool ingressIncomplete = false;
        uint64_t unsupportedUbEvents = 0; // excluded by managed support policy, not missing transport
        size_t initializationQueryWork = 0;
        size_t initializationSourcesPruned = 0; // deferred storage sources; overlap/HB work not asserted
        size_t initializationSourcesVisited = 0;
        size_t initializationQueryBatches = 0;
        size_t initializationPageTimings = 0;
        std::unique_ptr<race::DependencyGraph> dependency;
        std::optional<race::Limits> dependencyLimits;
        bool storageIndexReady = false;
        std::vector<uint8_t> accessValid; // 0 unknown, 1 usable source, 2 invalid
        std::map<race::Storage, StorageWrites> writesByStorage;
        std::map<size_t, std::vector<uint32_t>> accessesByNode;
        std::set<race::Storage> pageCommitted;
    };
    std::shared_ptr<MemoryState> state = std::make_shared<MemoryState>();
    explicit MemoryAnalysis(bool managed = false, race::Limits limits = {}, bool checkHostAccesses = true)
        : managed_(managed),
          checkHostAccesses_(checkHostAccesses),
          limits_(limits),
          rangeBudget_(std::make_shared<race::RangeStorageBudget>(limits.LiveRangeIntervalBudget()))
    {}
    const race::Limits& AnalysisLimits() const { return limits_; }
    void RegisterUbLayout(const AclsanLaunchData& launch);
    const UbLayout* FindUbLayout(uint64_t launchId) const;
    RangeResult ClassifyUbRange(const AclsanDeviceMemoryAccessData& access, uint64_t address, uint64_t bytes);
    bool Managed() const { return managed_; }
    Launch& Get(uint64_t id) { return launches_[id]; }
    const std::set<uint64_t>& Closing() const { return closing_; }
    bool BeginCallback(AclsanCallbackDomain domain, AclsanCallbackId id, const void* data);
    bool RecordSynchronization(const AclsanSynchronizeData& sync, std::thread::id thread);
    void EndCallback();
    // Managed sessions always use their immutable AnalysisLimits; the argument
    // supplies the policy only for standalone graph consumers.
    static void PrepareSimtEvents(Launch& launch);
    race::DependencyGraph& Graph(uint64_t id, const race::Limits& limits, std::set<std::string>& reasons);
    race::HappensBeforeGraph::Relation CompareLaunches(uint64_t previous, uint64_t current);
    bool HasUnfinishedPredecessor(uint64_t launchId) const;
    bool HasPendingLaunches(const void* stream, uint64_t frontier) const;
    void RecordInitialization(uint64_t launchId, uint32_t device, uint64_t address, uint64_t bytes);
    std::vector<race::Interval> InitializationsBefore(
        uint64_t launchId, uint32_t device, const std::vector<race::Interval>& reads, std::set<std::string>& reasons);
    size_t GraphBuilds() const { return graphBuilds_; }
    size_t ResourceRecordsScanned() const { return resources_.RecordsScanned(); }
    size_t InitializationCandidates() const { return initializationCandidates_; }
    const auto& Ambiguities() const { return ambiguities_; }
    bool Complete() const { return complete_ && synchronization_->ObservationComplete(); }
    RangeResult Classify(uint64_t launchId, const MemoryLocation& location);
    RangeResult ClassifyAccessRange(const AclsanDeviceMemoryAccessData& access, uint64_t address, uint64_t bytes);
    AllocationUpdateStatus ResourceUpdate() const { return resourceUpdate_; }
    bool HostWriteRecorded() const { return hostWriteRecorded_; }
    std::shared_ptr<SyncLedger> Synchronization() const { return synchronization_; }
    const std::vector<NpuCheckSynccheckReport>& SynchronizationReports() const { return synchronizationReports_; }
    bool HasInvalidSynchronization(uint64_t launchId) const { return invalidSynchronization_.count(launchId) != 0; }
    void ObserveStandaloneSynchronization(AclsanCallbackDomain domain, AclsanCallbackId id, const void* data)
    {
        if (!managed_) {
            synchronizationReports_.clear();
            ObserveSynchronization(domain, id, data);
        }
    }
    // A sufficient union of proven initialization for this node's reads, not an
    // enumeration of all writers. Invalid candidates remain relevant even when covered.
    enum class AtomicReadGroup { None, Representative, Peer };
    std::vector<race::Interval> PrecedingWrites(
        uint64_t launchId, size_t readerNode, const race::Storage& storage, std::set<std::string>& reasons,
        AtomicReadGroup* group = nullptr);
    struct HostAccess {
        HostAccessEvidence evidence;
        RangeResult resource;
    };
    const std::vector<HostAccess>& HostOperations() const { return hostOperations_; }
    bool IsLegacyMemcpy(AclsanCallbackId id, const AclsanCallbackCommonData& common) const;
    void CommitLaunch(uint64_t launchId);
    std::vector<NpuCheckRacecheckReport> CrossLaunchConflicts(
        uint64_t launchId, const race::Limits& limits, std::set<std::string>& reasons);

private:
    bool managed_;
    bool checkHostAccesses_;
    const race::Limits limits_;
    std::shared_ptr<race::RangeStorageBudget> rangeBudget_;
    std::vector<race::DependencyGraph::AmbiguousNotification> ambiguities_;
    bool complete_ = true;
    std::set<std::string> incompleteReasons_;
    HostOrder order_;
    std::map<const void*, size_t> eventNodes_;
    bool RecordEventOrder(const AclsanEventData& data);
    std::map<uint64_t, std::pair<size_t, size_t>> boundaries_;
    std::map<uint64_t, const void*> boundaryStreams_;
    std::map<const void*, uint64_t> streamLaunches_;
    std::map<const void*, std::map<uint64_t, size_t>> h2dNodes_;
    bool SubmitH2D(const AclsanMemoryAsyncWriteData& data);
    void JoinH2D(const AclsanSynchronizeData& sync, HostOrder::ActorId actor);
    std::map<uint64_t, Launch> launches_;
    std::set<uint64_t> closing_;
    size_t graphBuilds_ = 0;
    size_t currentHostNode_ = 0;
    struct Initialization {
        race::Interval range;
        size_t node;
    };
    struct InitializationIndex {
        std::vector<Initialization> writes;
        std::vector<uint64_t> prefixMaxEnd;
        bool sorted = true;
    };
    using InitializationKey = std::pair<uint32_t, uint64_t>;
    std::map<InitializationKey, InitializationIndex> initializations_;
    size_t initializationCount_ = 0;
    size_t initializationCandidates_ = 0;
    void AddInitialization(uint32_t device, race::Interval range, size_t node, uint64_t allocationSequence);
    std::vector<const Initialization*> OverlappingInitializations(
        uint32_t device, uint64_t allocationSequence, const std::vector<race::Interval>& reads);
    MemoryResources resources_;
    AllocationUpdateStatus resourceUpdate_ = AllocationUpdateStatus::NOT_FOUND;
    bool hostWriteRecorded_ = false;
    std::shared_ptr<SyncLedger> synchronization_ = std::make_shared<SyncLedger>();
    std::vector<NpuCheckSynccheckReport> synchronizationReports_;
    std::set<uint64_t> invalidSynchronization_;
    std::vector<HostAccess> hostOperations_;
    void HostOperand(uint32_t device, uint64_t address, uint64_t bytes, uint32_t mode, const char* apiName);
    struct InitializationQuery {
        Launch& launch;
        race::DependencyGraph& dependency;
        const race::Storage& storage;
        size_t readerNode;
        const race::DependencyGraph::Access* atomicReader = nullptr;
        bool hasEarlierPeer = false;
        std::vector<race::Interval> reads, preceding, unordered;
        std::vector<uint32_t> candidates;
        const StorageWrites* indexed = nullptr;
        size_t rankSplit = 0;
        InitializationQuery(Launch& state, race::DependencyGraph& graph, const race::Storage& owner, size_t reader)
            : launch(state), dependency(graph), storage(owner), readerNode(reader)
        {}
    };
    void PrepareInitializationQuery(uint64_t launchId, InitializationQuery& query, std::set<std::string>& reasons);
    void CollectInitializationEvidence(InitializationQuery& query, std::set<std::string>& reasons);
    bool VisitInitializationSource(InitializationQuery& query, uint32_t index, std::set<std::string>& reasons);
    bool CollectRankedInitializationRange(
        InitializationQuery& query, size_t begin, size_t end, bool reverse, std::set<std::string>& reasons);
    void BuildStorageIndex(uint64_t launchId, Launch& launch, const race::DependencyGraph& dependency);
    static void CollectOverlappingWrites(
        const StorageWrites& writes, uint64_t begin, uint64_t end, std::vector<uint32_t>& output);
    void CommitWritePage(uint64_t launchId, Launch& launch, const race::Storage& storage);
    bool HostTransfer(const AclsanMemoryTransferData& transfer);
    bool HostWrite(const AclsanMemoryWriteData& write);
    void ObserveSynchronization(AclsanCallbackDomain domain, AclsanCallbackId id, const void* data);
    bool HostEvent(AclsanCallbackDomain domain, AclsanCallbackId id, const void* data);
    bool HandleOperatorCompletion(AclsanCallbackId id, const AclsanCallbackCommonData& common, const void* data);
    bool DeviceEvent(AclsanCallbackId id, const void* data);
    static void StoreDeviceMemory(Launch& launch, const AclsanDeviceMemoryAccessData& access);
    bool RegisterLaunch(const AclsanLaunchData& launch);
    bool ResourceEvent(AclsanCallbackId id, const AclsanResourceData& resource);
    HostOrder::NodeId HostNode();
};
} // namespace npucheck
#endif // NPU_TOOLS_NPU_CHECK_SRC_PROCESSOR_CHECKER_MEMORY_ANALYSIS_H
