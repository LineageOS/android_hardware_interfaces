/*
 * Copyright (C) 2021 The Android Open Source Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */
#define LOG_TAG "VtsContextHubTest"

#include <aidl/Gtest.h>
#include <aidl/Vintf.h>

#include "VtsHalContexthubUtilsCommon.h"

#include <aidl/android/hardware/contexthub/BnContextHub.h>
#include <aidl/android/hardware/contexthub/BnContextHubCallback.h>
#include <aidl/android/hardware/contexthub/BnEndpointCallback.h>
#include <aidl/android/hardware/contexthub/IContextHub.h>
#include <aidl/android/hardware/contexthub/IContextHubCallback.h>
#include <aidl/android/hardware/contexthub/IEndpointCallback.h>
#include <aidl/android/hardware/contexthub/IEndpointCommunication.h>
#include <android/binder_auto_utils.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>

#include <android-base/unique_fd.h>
#include <fcntl.h>
#include <log/log.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <unistd.h>
#include <cerrno>
#include <cinttypes>
#include <future>
#include <optional>

#include "data_flow/host/notification_manager.h"
#include "data_flow/host/region_manager.h"
#include "data_flow/queue.h"

using ::aidl::android::hardware::contexthub::AsyncEventType;
using ::aidl::android::hardware::contexthub::BnContextHubCallback;
using ::aidl::android::hardware::contexthub::BnEndpointCallback;
using ::aidl::android::hardware::contexthub::ContextHubInfo;
using ::aidl::android::hardware::contexthub::ContextHubMessage;
using ::aidl::android::hardware::contexthub::DataFlowAlertFds;
using ::aidl::android::hardware::contexthub::DataFlowId;
using ::aidl::android::hardware::contexthub::DataFlowInfo;
using ::aidl::android::hardware::contexthub::DataFlowSinkContext;
using ::aidl::android::hardware::contexthub::DataFlowSinkRegistrationParams;
using ::aidl::android::hardware::contexthub::EndpointId;
using ::aidl::android::hardware::contexthub::EndpointInfo;
using ::aidl::android::hardware::contexthub::ErrorCode;
using ::aidl::android::hardware::contexthub::HostEndpointInfo;
using ::aidl::android::hardware::contexthub::HubInfo;
using ::aidl::android::hardware::contexthub::IContextHub;
using ::aidl::android::hardware::contexthub::IContextHubCallbackDefault;
using ::aidl::android::hardware::contexthub::IEndpointCommunication;
using ::aidl::android::hardware::contexthub::Message;
using ::aidl::android::hardware::contexthub::MessageDeliveryStatus;
using ::aidl::android::hardware::contexthub::NanoappBinary;
using ::aidl::android::hardware::contexthub::NanoappInfo;
using ::aidl::android::hardware::contexthub::NanoappRpcService;
using ::aidl::android::hardware::contexthub::NanSessionRequest;
using ::aidl::android::hardware::contexthub::NanSessionStateUpdate;
using ::aidl::android::hardware::contexthub::Reason;
using ::aidl::android::hardware::contexthub::Service;
using ::aidl::android::hardware::contexthub::Setting;
using ::aidl::android::hardware::contexthub::SharedDataRegion;
using ::aidl::android::hardware::contexthub::SharedDataRegionRequirements;
using ::android::contexthub::data_flow::AllocatorRegion;
using ::android::contexthub::data_flow::Consumer;
using ::android::contexthub::data_flow::ConsumerManager;
using ::android::contexthub::data_flow::ConsumerPolicyBuilder;
using ::android::contexthub::data_flow::DataNotifier;
using ::android::contexthub::data_flow::NotificationManager;
using ::android::contexthub::data_flow::Producer;
using ::android::contexthub::data_flow::Region;
using ::android::contexthub::data_flow::RegionManager;
using ::android::contexthub::data_flow::RemoteEndpointId;
using ::android::contexthub::data_flow::RemoteNotifyArgs;
using ::android::contexthub::data_flow::internal::ProducerBase;
using ::android::hardware::contexthub::vts_utils::kNonExistentAppId;
using ::android::hardware::contexthub::vts_utils::waitForCallback;
using ::ndk::ScopedAStatus;
using ::ndk::ScopedFileDescriptor;
using ::ndk::SharedRefBase;
using ::ndk::SpAIBinder;

// 6612b522-b717-41c8-b48d-c0b1cc64e142
constexpr std::array<uint8_t, 16> kUuid = {0x66, 0x12, 0xb5, 0x22, 0xb7, 0x17, 0x41, 0xc8,
                                           0xb4, 0x8d, 0xc0, 0xb1, 0xcc, 0x64, 0xe1, 0x42};

const std::string kName{"VtsAidlHalContextHubTargetTest"};

const std::string kEchoServiceName{"android.hardware.contexthub.test.EchoService"};

constexpr int64_t kDefaultHubId = 1;

class TestEndpointCallback : public BnEndpointCallback {
  public:
    ScopedAStatus onEndpointStarted(const std::vector<EndpointInfo>& endpointInfos) override {
        ALOGV("onEndpointStarted with %zu endpoints", endpointInfos.size());
        return ScopedAStatus::ok();
    }

    ScopedAStatus onEndpointStopped(const std::vector<EndpointId>& endpointIds,
                                    Reason reason) override {
        ALOGV("onEndpointStopped with %zu endpoints, reason: %d", endpointIds.size(),
              static_cast<int>(reason));
        return ScopedAStatus::ok();
    }

    ScopedAStatus onMessageReceived(int32_t sessionId, const Message& message) override {
        ALOGV("onMessageReceived for sessionId %d, message type %" PRId32 ", size %zu", sessionId,
              message.type, message.content.size());
        {
            std::unique_lock<std::mutex> lock(mMutex);
            mMessages.push_back(message);
        }
        mCondVar.notify_one();
        return ScopedAStatus::ok();
    }

    ScopedAStatus onMessageDeliveryStatusReceived(int32_t sessionId,
                                                  const MessageDeliveryStatus& msgStatus) override {
        ALOGV("onMessageDeliveryStatusReceived for sessionId %d, sequenceNumber %" PRId32
              ", errorCode %d",
              sessionId, msgStatus.messageSequenceNumber, static_cast<int>(msgStatus.errorCode));
        return ScopedAStatus::ok();
    }

    ScopedAStatus onEndpointSessionOpenRequest(
            int32_t sessionId, const EndpointId& destination, const EndpointId& initiator,
            const std::optional<std::string>& serviceDescriptor) override {
        ALOGV("onEndpointSessionOpenRequest: sessionId %d, destination %" PRId64 ":%" PRId64
              ", initiator %" PRId64 ":%" PRId64 ", service: %s",
              sessionId, destination.hubId, destination.id, initiator.hubId, initiator.id,
              serviceDescriptor.value_or("n/a").c_str());
        return ScopedAStatus::ok();
    }

    ScopedAStatus onCloseEndpointSession(int32_t sessionId, Reason reason) override {
        ALOGV("onCloseEndpointSession: sessionId %d, reason %d", sessionId,
              static_cast<int>(reason));
        return ScopedAStatus::ok();
    }

    ScopedAStatus onEndpointSessionOpenComplete(int32_t sessionId) override {
        ALOGV("onEndpointSessionOpenComplete for sessionId %d", sessionId);
        {
            std::unique_lock<std::mutex> lock(mMutex);
            mWasOnEndpointSessionOpenCompleteCalled = true;
        }
        mCondVar.notify_one();
        return ScopedAStatus::ok();
    }

    bool wasOnEndpointSessionOpenCompleteCalled() {
        return mWasOnEndpointSessionOpenCompleteCalled;
    }

    void resetWasOnEndpointSessionOpenCompleteCalled() {
        mWasOnEndpointSessionOpenCompleteCalled = false;
    }

    DataFlowSinkContext deepCopyDataFlowSinkContext(const DataFlowSinkContext& src) {
        DataFlowSinkContext dst;
        dst.id = src.id;

        if (src.info.has_value()) {
            dst.info.emplace();
            dst.info->region.id = src.info->region.id;
            dst.info->region.sizeBytes = src.info->region.sizeBytes;
            dst.info->debugName = src.info->debugName;

            // Deep copy SharedMemory
            if (src.info->region.sharedMemory.get() >= 0) {
                int dupFd = dup(src.info->region.sharedMemory.get());
                dst.info->region.sharedMemory = ScopedFileDescriptor(dupFd);
            }
            dst.info->region.permissions = src.info->region.permissions;
            dst.info->metadataOffsetBytes = src.info->metadataOffsetBytes;

            // Deep copy EventFDs
            auto maybeFds = ::android::contexthub::data_flow::dupEventFds(src.info->alertFds,
                                                                          /*needsHalAck=*/false);
            if (maybeFds.ok()) {
                dst.info->alertFds = std::move(*maybeFds);
            } else {
                ALOGE("onDataFlowHostSinkRegistered: failed to dup source alertFds");
            }
        }

        // Deep copy Sink Region if exists
        if (src.sinkMetadataRegion.has_value()) {
            dst.sinkMetadataRegion.emplace();
            dst.sinkMetadataRegion->id = src.sinkMetadataRegion->id;
            dst.sinkMetadataRegion->sizeBytes = src.sinkMetadataRegion->sizeBytes;
            if (src.sinkMetadataRegion->sharedMemory.get() >= 0) {
                int dupFd = dup(src.sinkMetadataRegion->sharedMemory.get());
                dst.sinkMetadataRegion->sharedMemory = ScopedFileDescriptor(dupFd);
            }
            dst.sinkMetadataRegion->permissions = src.sinkMetadataRegion->permissions;
        }

        dst.metadataOffsetBytes = src.metadataOffsetBytes;

        // Deep copy Sink EventFDs
        auto maybeFds = ::android::contexthub::data_flow::dupEventFds(src.alertFds,
                                                                      /*needsHalAck=*/true);
        if (maybeFds.ok()) {
            dst.alertFds = std::move(*maybeFds);
        } else {
            ALOGE("onDataFlowHostSinkRegistered: failed to dup sink alertFds");
        }

        return dst;
    }

    ScopedAStatus onDataFlowHostSinkRegistered(
            const DataFlowSinkRegistrationParams& params) override {
        ALOGV("onDataFlowHostSinkRegistered: sourceId %" PRId64 ":%" PRId64 ", sinkId %" PRId64
              ":%" PRId64 ", sessionId %d",
              params.sourceId.hubId, params.sourceId.id, params.sinkId.hubId, params.sinkId.id,
              params.sessionId);
        std::unique_lock<std::mutex> lock(mMutex);
        mSinkContext = deepCopyDataFlowSinkContext(params.context);
        mSourceId = params.sourceId;
        mSinkId = params.sinkId;
        mWasOnDataFlowHostSinkRegisteredCalled = true;
        mCondVar.notify_one();
        return ScopedAStatus::ok();
    }

    ScopedAStatus onDataFlowOffloadEndpointUnregistered(
            const DataFlowId& dataFlowId, const EndpointId& endpointId,
            const std::vector<EndpointId>& destinationIds) override {
        ALOGV("onDataFlowOffloadEndpointUnregistered: dataFlowId %" PRId64
              ":%d"
              ", endpointId %" PRId64 ":%" PRId64 ", %zu destinations",
              dataFlowId.hubId, dataFlowId.id, endpointId.hubId, endpointId.id,
              destinationIds.size());
        // VTS tests act as the host side and no need to implement this function.
        return ScopedAStatus::ok();
    }

    bool wasOnDataFlowHostSinkRegisteredCalled() { return mWasOnDataFlowHostSinkRegisteredCalled; }
    void resetWasOnDataFlowHostSinkRegisteredCalled() {
        mWasOnDataFlowHostSinkRegisteredCalled = false;
    }
    const DataFlowSinkContext& getSinkContext() { return mSinkContext; }
    EndpointId getSourceId() { return mSourceId; }
    EndpointId getSinkId() { return mSinkId; }

    std::mutex& getMutex() { return mMutex; }
    std::condition_variable& getCondVar() { return mCondVar; }
    std::vector<Message> getMessages() { return mMessages; }

  private:
    std::vector<Message> mMessages;
    std::mutex mMutex;
    std::condition_variable mCondVar;
    bool mWasOnEndpointSessionOpenCompleteCalled = false;
    bool mWasOnDataFlowHostSinkRegisteredCalled = false;
    DataFlowSinkContext mSinkContext;
    EndpointId mSourceId;
    EndpointId mSinkId;
};

class ContextHubAidl : public testing::TestWithParam<std::tuple<std::string, int32_t>> {
  public:
    void SetUp() override {
        const ::testing::TestInfo* const test_info =
                ::testing::UnitTest::GetInstance()->current_test_info();
        ALOGI("VTS: Starting test %s.%s", test_info->test_suite_name(), test_info->name());
        std::string serviceName = std::get<0>(GetParam());
        SpAIBinder binder(AServiceManager_waitForService(serviceName.c_str()));
        mContextHub = IContextHub::fromBinder(binder);
        ASSERT_NE(mContextHub, nullptr);
    }

    void TearDown() override {
        const ::testing::TestInfo* const test_info =
                ::testing::UnitTest::GetInstance()->current_test_info();
        ALOGI("VTS: Finished test %s.%s", test_info->test_suite_name(), test_info->name());
    }

    uint32_t getHubId() { return std::get<1>(GetParam()); }

    void testSettingChanged(Setting setting);

    std::shared_ptr<IContextHub> mContextHub;
};

class ContextHubEndpointAidl : public testing::TestWithParam<std::string> {
  public:
    void SetUp() override {
        const ::testing::TestInfo* const test_info =
                ::testing::UnitTest::GetInstance()->current_test_info();
        ALOGI("VTS: Starting test %s.%s", test_info->test_suite_name(), test_info->name());
        std::string serviceName = GetParam();
        SpAIBinder binder(AServiceManager_waitForService(serviceName.c_str()));
        mContextHub = IContextHub::fromBinder(binder);
        ASSERT_NE(mContextHub, nullptr);
        mEndpointCb = SharedRefBase::make<TestEndpointCallback>();
    }

    void TearDown() override {
        if (mHubInterface) mHubInterface->unregister();
        const ::testing::TestInfo* const test_info =
                ::testing::UnitTest::GetInstance()->current_test_info();
        ALOGI("VTS: Finished test %s.%s", test_info->test_suite_name(), test_info->name());
    }

    ScopedAStatus registerHub(int64_t id, std::shared_ptr<IEndpointCommunication>* hubInterface) {
        HubInfo info;
        info.hubId = id;
        return mContextHub->registerEndpointHub(mEndpointCb, info, hubInterface);
    }

    bool registerDefaultHub() {
        ScopedAStatus status = registerHub(kDefaultHubId, &mHubInterface);
        if (status.getExceptionCode() == EX_UNSUPPORTED_OPERATION ||
            status.getStatus() == STATUS_UNKNOWN_TRANSACTION) {
            return false;
        }
        EXPECT_EQ(status.getExceptionCode(), EX_NONE);
        EXPECT_NE(mHubInterface, nullptr);
        if (!mHubInterface) {
            return false;
        }
        return true;
    }

    std::shared_ptr<IContextHub> mContextHub;
    std::shared_ptr<TestEndpointCallback> mEndpointCb;
    std::shared_ptr<IEndpointCommunication> mHubInterface;
};

class ContextHubEndpointAidlWithTestMode : public ContextHubEndpointAidl {
  public:
    void SetUp() override {
        ContextHubEndpointAidl::SetUp();

        // Best effort enable test mode - this may not be supported on older HALS, so we
        // ignore the return value.
        mContextHub->setTestMode(/* enable= */ true);
    }

    void TearDown() override {
        mContextHub->setTestMode(/* enable= */ false);
        ContextHubEndpointAidl::TearDown();
    }
};

TEST_P(ContextHubEndpointAidl, TestGetHubs) {
    std::vector<ContextHubInfo> hubs;
    ScopedAStatus status = mContextHub->getContextHubs(&hubs);
    if (!status.isOk()) {
        ALOGE("TestGetHubs failed: %s", status.getDescription().c_str());
    }
    ASSERT_TRUE(status.isOk());

    ALOGV("System reports %zu hubs", hubs.size());

    for (const ContextHubInfo& hub : hubs) {
        ALOGV("Checking hub ID %" PRIu32, hub.id);

        EXPECT_GT(hub.name.size(), 0);
        EXPECT_GT(hub.vendor.size(), 0);
        EXPECT_GT(hub.toolchain.size(), 0);
        EXPECT_GT(hub.peakMips, 0);
        EXPECT_GT(hub.chrePlatformId, 0);
        EXPECT_GT(hub.chreApiMajorVersion, 0);
        EXPECT_GE(hub.chreApiMinorVersion, 0);
        EXPECT_GE(hub.chrePatchVersion, 0);

        // Minimum 128 byte MTU as required by CHRE API v1.0
        EXPECT_GE(hub.maxSupportedMessageLengthBytes, UINT32_C(128));
    }
}

TEST_P(ContextHubEndpointAidl, TestEnableTestMode) {
    ScopedAStatus status = mContextHub->setTestMode(true);
    if (status.getExceptionCode() == EX_UNSUPPORTED_OPERATION ||
        status.getStatus() == STATUS_UNKNOWN_TRANSACTION) {
        GTEST_SKIP() << "Not supported -> old API; or not implemented";
    } else {
        if (!status.isOk()) {
            ALOGE("TestEnableTestMode failed: %s", status.getDescription().c_str());
        }
        ASSERT_TRUE(status.isOk());
    }
}

TEST_P(ContextHubEndpointAidl, TestDisableTestMode) {
    ScopedAStatus status = mContextHub->setTestMode(false);
    if (status.getExceptionCode() == EX_UNSUPPORTED_OPERATION ||
        status.getStatus() == STATUS_UNKNOWN_TRANSACTION) {
        GTEST_SKIP() << "Not supported -> old API; or not implemented";
    } else {
        if (!status.isOk()) {
            ALOGE("TestDisableTestMode failed: %s", status.getDescription().c_str());
        }
        ASSERT_TRUE(status.isOk());
    }
}

class EmptyContextHubCallback : public BnContextHubCallback {
  public:
    ScopedAStatus handleNanoappInfo(const std::vector<NanoappInfo>& appInfo) override {
        ALOGV("EmptyContextHubCallback: handleNanoappInfo with %zu apps", appInfo.size());
        return ScopedAStatus::ok();
    }

    ScopedAStatus handleContextHubMessage(
            const ContextHubMessage& msg,
            const std::vector<std::string>& msgContentPerms) override {
        ALOGV("EmptyContextHubCallback: handleContextHubMessage from nanoapp 0x%" PRIx64
              ", type %" PRIu32 ", size %zu, %zu perms",
              msg.nanoappId, msg.messageType, msg.messageBody.size(), msgContentPerms.size());
        return ScopedAStatus::ok();
    }

    ScopedAStatus handleContextHubAsyncEvent(AsyncEventType evt) override {
        ALOGV("EmptyContextHubCallback: handleContextHubAsyncEvent %d", static_cast<int>(evt));
        return ScopedAStatus::ok();
    }

    ScopedAStatus handleTransactionResult(int32_t transactionId, bool success) override {
        ALOGV("EmptyContextHubCallback: handleTransactionResult transactionId %d, success %d",
              transactionId, success);
        return ScopedAStatus::ok();
    }

    ScopedAStatus handleNanSessionRequest(const NanSessionRequest& /* request */) override {
        ALOGV("EmptyContextHubCallback: handleNanSessionRequest");
        return ScopedAStatus::ok();
    }

    ScopedAStatus handleMessageDeliveryStatus(
            char16_t hostEndPointId, const MessageDeliveryStatus& messageDeliveryStatus) override {
        ALOGV("EmptyContextHubCallback: handleMessageDeliveryStatus for hostEndPointId %d, "
              "sequenceNumber %" PRIu32 ", errorCode %d",
              static_cast<int>(hostEndPointId), messageDeliveryStatus.messageSequenceNumber,
              static_cast<int>(messageDeliveryStatus.errorCode));
        return ScopedAStatus::ok();
    }

    ScopedAStatus getUuid(std::array<uint8_t, 16>* out_uuid) override {
        *out_uuid = kUuid;
        return ScopedAStatus::ok();
    }

    ScopedAStatus getName(std::string* out_name) override {
        *out_name = kName;
        return ScopedAStatus::ok();
    }
};

TEST_P(ContextHubAidl, TestRegisterCallback) {
    std::shared_ptr<EmptyContextHubCallback> cb = SharedRefBase::make<EmptyContextHubCallback>();
    ScopedAStatus status = mContextHub->registerCallback(getHubId(), cb);
    if (!status.isOk()) {
        ALOGE("TestRegisterCallback failed: %s", status.getDescription().c_str());
    }
    ASSERT_TRUE(status.isOk());
}

// Helper callback that puts the async appInfo callback data into a promise
class QueryAppsCallback : public BnContextHubCallback {
  public:
    ScopedAStatus handleNanoappInfo(const std::vector<NanoappInfo>& appInfo) override {
        ALOGV("QueryAppsCallback: handleNanoappInfo with %zu apps", appInfo.size());
        promise.set_value(appInfo);
        return ScopedAStatus::ok();
    }

    ScopedAStatus handleContextHubMessage(
            const ContextHubMessage& msg,
            const std::vector<std::string>& msgContentPerms) override {
        ALOGV("QueryAppsCallback: handleContextHubMessage from nanoapp 0x%" PRIx64 ", type %" PRIu32
              ", size %zu, %zu perms",
              msg.nanoappId, msg.messageType, msg.messageBody.size(), msgContentPerms.size());
        return ScopedAStatus::ok();
    }

    ScopedAStatus handleContextHubAsyncEvent(AsyncEventType evt) override {
        ALOGV("QueryAppsCallback: handleContextHubAsyncEvent %d", static_cast<int>(evt));
        return ScopedAStatus::ok();
    }

    ScopedAStatus handleTransactionResult(int32_t transactionId, bool success) override {
        ALOGV("QueryAppsCallback: handleTransactionResult transactionId %d, success %d",
              transactionId, success);
        return ScopedAStatus::ok();
    }

    ScopedAStatus handleNanSessionRequest(const NanSessionRequest& /* request */) override {
        ALOGV("QueryAppsCallback: handleNanSessionRequest");
        return ScopedAStatus::ok();
    }

    ScopedAStatus handleMessageDeliveryStatus(
            char16_t hostEndPointId, const MessageDeliveryStatus& messageDeliveryStatus) override {
        ALOGV("QueryAppsCallback: handleMessageDeliveryStatus for hostEndPointId %d, "
              "sequenceNumber %" PRIu32 ", errorCode %d",
              static_cast<int>(hostEndPointId), messageDeliveryStatus.messageSequenceNumber,
              static_cast<int>(messageDeliveryStatus.errorCode));
        return ScopedAStatus::ok();
    }

    ScopedAStatus getUuid(std::array<uint8_t, 16>* out_uuid) override {
        *out_uuid = kUuid;
        return ScopedAStatus::ok();
    }

    ScopedAStatus getName(std::string* out_name) override {
        *out_name = kName;
        return ScopedAStatus::ok();
    }

    std::promise<std::vector<NanoappInfo>> promise;
};

// Calls queryApps() and checks the returned metadata
TEST_P(ContextHubAidl, TestQueryApps) {
    std::shared_ptr<QueryAppsCallback> cb = SharedRefBase::make<QueryAppsCallback>();
    ScopedAStatus statusCb = mContextHub->registerCallback(getHubId(), cb);
    if (!statusCb.isOk()) {
        ALOGE("TestQueryApps (registerCallback) failed: %s", statusCb.getDescription().c_str());
    }
    ASSERT_TRUE(statusCb.isOk());

    ScopedAStatus statusQuery = mContextHub->queryNanoapps(getHubId());
    if (!statusQuery.isOk()) {
        ALOGE("TestQueryApps (queryNanoapps) failed: %s", statusQuery.getDescription().c_str());
    }
    ASSERT_TRUE(statusQuery.isOk());

    std::vector<NanoappInfo> appInfoList;
    ASSERT_TRUE(waitForCallback(cb->promise.get_future(), &appInfoList));
    for (const NanoappInfo& appInfo : appInfoList) {
        EXPECT_NE(appInfo.nanoappId, UINT64_C(0));
        EXPECT_NE(appInfo.nanoappId, kNonExistentAppId);

        // Verify services are unique.
        std::set<uint64_t> existingServiceIds;
        for (const NanoappRpcService& rpcService : appInfo.rpcServices) {
            EXPECT_NE(rpcService.id, UINT64_C(0));
            EXPECT_EQ(existingServiceIds.count(rpcService.id), 0);
            existingServiceIds.insert(rpcService.id);
        }
    }
}

// Calls getPreloadedNanoappsIds() and verifies there are preloaded nanoapps
TEST_P(ContextHubAidl, TestGetPreloadedNanoappIds) {
    std::vector<int64_t> preloadedNanoappIds;
    ScopedAStatus status = mContextHub->getPreloadedNanoappIds(getHubId(), &preloadedNanoappIds);
    if (status.getExceptionCode() == EX_UNSUPPORTED_OPERATION ||
        status.getStatus() == STATUS_UNKNOWN_TRANSACTION) {
        GTEST_SKIP() << "Not supported -> old API; or not implemented";
    } else {
        ASSERT_TRUE(status.isOk());
    }
}

// Helper callback that puts the TransactionResult for the expectedTransactionId into a
// promise
class TransactionResultCallback : public BnContextHubCallback {
  public:
    ScopedAStatus handleNanoappInfo(const std::vector<NanoappInfo>& appInfo) override {
        ALOGV("TransactionResultCallback: handleNanoappInfo with %zu apps", appInfo.size());
        return ScopedAStatus::ok();
    }

    ScopedAStatus handleContextHubMessage(
            const ContextHubMessage& msg,
            const std::vector<std::string>& msgContentPerms) override {
        ALOGV("TransactionResultCallback: handleContextHubMessage from nanoapp 0x%" PRIx64
              ", type %" PRId32 ", size %zu, %zu perms",
              static_cast<uint64_t>(msg.nanoappId), msg.messageType, msg.messageBody.size(),
              msgContentPerms.size());
        return ScopedAStatus::ok();
    }

    ScopedAStatus handleContextHubAsyncEvent(AsyncEventType evt) override {
        ALOGV("TransactionResultCallback: handleContextHubAsyncEvent %d", static_cast<int>(evt));
        return ScopedAStatus::ok();
    }

    ScopedAStatus handleTransactionResult(int32_t transactionId, bool success) override {
        ALOGV("TransactionResultCallback: handleTransactionResult callback for transactionId %d "
              "(expecting %d) with success %d",
              transactionId, expectedTransactionId, success);
        if (transactionId == expectedTransactionId) {
            promise.set_value(success);
        }
        return ScopedAStatus::ok();
    }

    ScopedAStatus handleNanSessionRequest(const NanSessionRequest& /* request */) override {
        ALOGV("TransactionResultCallback: handleNanSessionRequest");
        return ScopedAStatus::ok();
    }

    ScopedAStatus handleMessageDeliveryStatus(
            char16_t hostEndPointId, const MessageDeliveryStatus& messageDeliveryStatus) override {
        ALOGV("TransactionResultCallback: handleMessageDeliveryStatus for hostEndPointId %d, "
              "sequenceNumber %" PRId32 ", errorCode %d",
              static_cast<int>(hostEndPointId), messageDeliveryStatus.messageSequenceNumber,
              static_cast<int>(messageDeliveryStatus.errorCode));
        return ScopedAStatus::ok();
    }

    ScopedAStatus getUuid(std::array<uint8_t, 16>* out_uuid) override {
        *out_uuid = kUuid;
        return ScopedAStatus::ok();
    }

    ScopedAStatus getName(std::string* out_name) override {
        *out_name = kName;
        return ScopedAStatus::ok();
    }

    uint32_t expectedTransactionId = 0;
    std::promise<bool> promise;
};

// Parameterized fixture that sets the callback to TransactionResultCallback
class ContextHubTransactionTest : public ContextHubAidl {
  public:
    virtual void SetUp() override {
        ContextHubAidl::SetUp();
        ASSERT_TRUE(mContextHub->registerCallback(getHubId(), cb).isOk());
    }

    std::shared_ptr<TransactionResultCallback> cb =
            SharedRefBase::make<TransactionResultCallback>();
};

TEST_P(ContextHubTransactionTest, TestSendMessageToNonExistentNanoapp) {
    ContextHubMessage message;
    message.nanoappId = kNonExistentAppId;
    message.messageType = 1;
    message.messageBody.resize(4);
    std::fill(message.messageBody.begin(), message.messageBody.end(), 0);

    ALOGV("Sending message to non-existent nanoapp");
    ASSERT_TRUE(mContextHub->sendMessageToHub(getHubId(), message).isOk());
}

TEST_P(ContextHubTransactionTest, TestLoadEmptyNanoapp) {
    cb->expectedTransactionId = 0123;
    NanoappBinary emptyApp;

    emptyApp.nanoappId = kNonExistentAppId;
    emptyApp.nanoappVersion = 1;
    emptyApp.flags = 0;
    emptyApp.targetChreApiMajorVersion = 1;
    emptyApp.targetChreApiMinorVersion = 0;

    ALOGV("Loading empty nanoapp");
    bool success = mContextHub->loadNanoapp(getHubId(), emptyApp, cb->expectedTransactionId).isOk();
    if (success) {
        bool transactionSuccess;
        ASSERT_TRUE(waitForCallback(cb->promise.get_future(), &transactionSuccess));
        ASSERT_FALSE(transactionSuccess);
    }
}

TEST_P(ContextHubTransactionTest, TestUnloadNonexistentNanoapp) {
    cb->expectedTransactionId = 1234;

    ALOGV("Unloading nonexistent nanoapp");
    bool success =
            mContextHub->unloadNanoapp(getHubId(), kNonExistentAppId, cb->expectedTransactionId)
                    .isOk();
    if (success) {
        bool transactionSuccess;
        ASSERT_TRUE(waitForCallback(cb->promise.get_future(), &transactionSuccess));
        ASSERT_FALSE(transactionSuccess);
    }
}

TEST_P(ContextHubTransactionTest, TestEnableNonexistentNanoapp) {
    cb->expectedTransactionId = 2345;

    ALOGV("Enabling nonexistent nanoapp");
    bool success =
            mContextHub->enableNanoapp(getHubId(), kNonExistentAppId, cb->expectedTransactionId)
                    .isOk();
    if (success) {
        bool transactionSuccess;
        ASSERT_TRUE(waitForCallback(cb->promise.get_future(), &transactionSuccess));
        ASSERT_FALSE(transactionSuccess);
    }
}

TEST_P(ContextHubTransactionTest, TestDisableNonexistentNanoapp) {
    cb->expectedTransactionId = 3456;

    ALOGV("Disabling nonexistent nanoapp");
    bool success =
            mContextHub->disableNanoapp(getHubId(), kNonExistentAppId, cb->expectedTransactionId)
                    .isOk();
    if (success) {
        bool transactionSuccess;
        ASSERT_TRUE(waitForCallback(cb->promise.get_future(), &transactionSuccess));
        ASSERT_FALSE(transactionSuccess);
    }
}

void ContextHubAidl::testSettingChanged(Setting setting) {
    // In VTS, we only test that sending the values doesn't cause things to blow up - GTS tests
    // verify the expected E2E behavior in CHRE
    std::shared_ptr<EmptyContextHubCallback> cb = SharedRefBase::make<EmptyContextHubCallback>();
    ASSERT_TRUE(mContextHub->registerCallback(getHubId(), cb).isOk());

    ASSERT_TRUE(mContextHub->onSettingChanged(setting, true /* enabled */).isOk());
    ASSERT_TRUE(mContextHub->onSettingChanged(setting, false /* enabled */).isOk());
}

TEST_P(ContextHubAidl, TestOnLocationSettingChanged) {
    testSettingChanged(Setting::LOCATION);
}

TEST_P(ContextHubAidl, TestOnWifiMainSettingChanged) {
    testSettingChanged(Setting::WIFI_MAIN);
}

TEST_P(ContextHubAidl, TestOnWifiScanningSettingChanged) {
    testSettingChanged(Setting::WIFI_SCANNING);
}

TEST_P(ContextHubAidl, TestOnAirplaneModeSettingChanged) {
    testSettingChanged(Setting::AIRPLANE_MODE);
}

TEST_P(ContextHubAidl, TestOnMicrophoneSettingChanged) {
    testSettingChanged(Setting::MICROPHONE);
}

TEST_P(ContextHubAidl, TestOnBtMainSettingChanged) {
    testSettingChanged(Setting::BT_MAIN);
}

TEST_P(ContextHubAidl, TestOnBtScanningSettingChanged) {
    testSettingChanged(Setting::BT_SCANNING);
}

std::vector<std::tuple<std::string, int32_t>> generateContextHubMapping() {
    std::vector<std::tuple<std::string, int32_t>> tuples;
    auto contextHubAidlNames = android::getAidlHalInstanceNames(IContextHub::descriptor);
    std::vector<ContextHubInfo> contextHubInfos;

    for (int i = 0; i < contextHubAidlNames.size(); i++) {
        auto contextHubName = contextHubAidlNames[i].c_str();
        SpAIBinder binder(AServiceManager_waitForService(contextHubName));
        auto contextHub = IContextHub::fromBinder(binder);
        if (contextHub->getContextHubs(&contextHubInfos).isOk()) {
            for (auto& info : contextHubInfos) {
                tuples.push_back(std::make_tuple(contextHubName, info.id));
            }
        }
    }

    return tuples;
}

TEST_P(ContextHubTransactionTest, TestHostConnection) {
    constexpr char16_t kHostEndpointId = 1;
    HostEndpointInfo hostEndpointInfo;
    hostEndpointInfo.type = HostEndpointInfo::Type::NATIVE;
    hostEndpointInfo.hostEndpointId = kHostEndpointId;

    ScopedAStatus status = mContextHub->onHostEndpointConnected(hostEndpointInfo);
    if (status.getExceptionCode() == EX_UNSUPPORTED_OPERATION ||
        status.getStatus() == STATUS_UNKNOWN_TRANSACTION) {
        GTEST_SKIP() << "Not supported -> old API; or not implemented";
    } else {
        ASSERT_TRUE(status.isOk());
        ASSERT_TRUE(mContextHub->onHostEndpointDisconnected(kHostEndpointId).isOk());
    }
}

TEST_P(ContextHubTransactionTest, TestInvalidHostConnection) {
    constexpr char16_t kHostEndpointId = 1;
    ScopedAStatus status = mContextHub->onHostEndpointDisconnected(kHostEndpointId);
    if (status.getExceptionCode() == EX_UNSUPPORTED_OPERATION ||
        status.getStatus() == STATUS_UNKNOWN_TRANSACTION) {
        GTEST_SKIP() << "Not supported -> old API; or not implemented";
    } else {
        ASSERT_TRUE(status.isOk());
    }
}

TEST_P(ContextHubTransactionTest, TestNanSessionStateChange) {
    NanSessionStateUpdate update;
    update.state = true;
    ScopedAStatus status = mContextHub->onNanSessionStateChanged(update);
    if (status.getExceptionCode() == EX_UNSUPPORTED_OPERATION ||
        status.getStatus() == STATUS_UNKNOWN_TRANSACTION) {
        GTEST_SKIP() << "Not supported -> old API; or not implemented";
    } else {
        ASSERT_TRUE(status.isOk());
        update.state = false;
        ASSERT_TRUE(mContextHub->onNanSessionStateChanged(update).isOk());
    }
}

TEST_P(ContextHubAidl, TestSendMessageDeliveryStatusToHub) {
    MessageDeliveryStatus messageDeliveryStatus;
    messageDeliveryStatus.messageSequenceNumber = 123;
    messageDeliveryStatus.errorCode = ErrorCode::OK;

    ScopedAStatus status =
            mContextHub->sendMessageDeliveryStatusToHub(getHubId(), messageDeliveryStatus);
    if (status.getExceptionCode() == EX_UNSUPPORTED_OPERATION ||
        status.getStatus() == STATUS_UNKNOWN_TRANSACTION) {
        GTEST_SKIP() << "Not supported -> old API; or not implemented";
    } else {
        EXPECT_TRUE(status.isOk());
    }
}

TEST_P(ContextHubEndpointAidlWithTestMode, RegisterHub) {
    if (!registerDefaultHub()) {
        GTEST_SKIP() << "Not supported -> old API; or not implemented";
    }

    std::shared_ptr<IEndpointCommunication> hub2;
    ScopedAStatus status = registerHub(kDefaultHubId + 1, &hub2);
    EXPECT_TRUE(status.isOk());

    std::shared_ptr<IEndpointCommunication> hub3;
    status = registerHub(kDefaultHubId + 1, &hub3);
    EXPECT_EQ(status.getExceptionCode(), EX_ILLEGAL_STATE);

    hub2->unregister();
    status = registerHub(kDefaultHubId + 1, &hub3);
    EXPECT_TRUE(status.isOk());
    hub3->unregister();
}

TEST_P(ContextHubEndpointAidlWithTestMode, RegisterEndpoint) {
    if (!registerDefaultHub()) {
        GTEST_SKIP() << "Not supported -> old API; or not implemented";
    }

    EndpointInfo endpointInfo;
    endpointInfo.id.id = 1;
    endpointInfo.id.hubId = kDefaultHubId;
    endpointInfo.type = EndpointInfo::EndpointType::NATIVE;
    endpointInfo.name = std::string("Test host endpoint 1");
    endpointInfo.version = 42;

    ScopedAStatus status = mHubInterface->registerEndpoint(endpointInfo);
    EXPECT_EQ(status.getExceptionCode(), EX_NONE);
}

TEST_P(ContextHubEndpointAidlWithTestMode, RegisterEndpointForDifferentHub) {
    if (!registerDefaultHub()) {
        GTEST_SKIP() << "Not supported -> old API; or not implemented";
    }

    EndpointInfo endpointInfo;
    endpointInfo.id.id = 1;
    endpointInfo.id.hubId = kDefaultHubId + 1;
    endpointInfo.type = EndpointInfo::EndpointType::NATIVE;
    endpointInfo.name = std::string("Test host endpoint 1");
    endpointInfo.version = 42;

    ScopedAStatus status = mHubInterface->registerEndpoint(endpointInfo);
    EXPECT_NE(status.getExceptionCode(), EX_NONE);
}

TEST_P(ContextHubEndpointAidlWithTestMode, RegisterEndpointSameNameFailure) {
    if (!registerDefaultHub()) {
        GTEST_SKIP() << "Not supported -> old API; or not implemented";
    }

    EndpointInfo endpointInfo;
    endpointInfo.id.id = 2;
    endpointInfo.id.hubId = kDefaultHubId;
    endpointInfo.type = EndpointInfo::EndpointType::NATIVE;
    endpointInfo.name = std::string("Test host endpoint 2");
    endpointInfo.version = 42;

    EndpointInfo endpointInfo2;
    endpointInfo2.id.id = 3;
    endpointInfo2.id.hubId = kDefaultHubId;
    endpointInfo2.type = EndpointInfo::EndpointType::NATIVE;
    endpointInfo2.name = std::string("Test host endpoint 2");
    endpointInfo2.version = 42;

    ScopedAStatus status = mHubInterface->registerEndpoint(endpointInfo);
    ASSERT_EQ(status.getExceptionCode(), EX_NONE);
    EXPECT_FALSE(mHubInterface->registerEndpoint(endpointInfo2).isOk());
}

TEST_P(ContextHubEndpointAidlWithTestMode, RegisterEndpointSameIdFailure) {
    if (!registerDefaultHub()) {
        GTEST_SKIP() << "Not supported -> old API; or not implemented";
    }

    EndpointInfo endpointInfo;
    endpointInfo.id.id = 4;
    endpointInfo.id.hubId = kDefaultHubId;
    endpointInfo.type = EndpointInfo::EndpointType::NATIVE;
    endpointInfo.name = std::string("Test host endpoint 4");
    endpointInfo.version = 42;

    EndpointInfo endpointInfo2;
    endpointInfo2.id.id = 4;
    endpointInfo2.id.hubId = kDefaultHubId;
    endpointInfo2.type = EndpointInfo::EndpointType::NATIVE;
    endpointInfo2.name = std::string("Test host endpoint - same ID test");
    endpointInfo2.version = 42;

    ScopedAStatus status = mHubInterface->registerEndpoint(endpointInfo);
    ASSERT_EQ(status.getExceptionCode(), EX_NONE);
    EXPECT_FALSE(mHubInterface->registerEndpoint(endpointInfo2).isOk());
}

TEST_P(ContextHubEndpointAidlWithTestMode, UnregisterEndpoint) {
    if (!registerDefaultHub()) {
        GTEST_SKIP() << "Not supported -> old API; or not implemented";
    }

    EndpointInfo endpointInfo;
    endpointInfo.id.id = 6;
    endpointInfo.id.hubId = kDefaultHubId;
    endpointInfo.type = EndpointInfo::EndpointType::NATIVE;
    endpointInfo.name = std::string("Test host endpoint 6");
    endpointInfo.version = 42;

    ScopedAStatus status = mHubInterface->registerEndpoint(endpointInfo);
    ASSERT_EQ(status.getExceptionCode(), EX_NONE);
    status = mHubInterface->unregisterEndpoint(endpointInfo);
    EXPECT_EQ(status.getExceptionCode(), EX_NONE);
}

TEST_P(ContextHubEndpointAidlWithTestMode, UnregisterEndpointNonexistent) {
    if (!registerDefaultHub()) {
        GTEST_SKIP() << "Not supported -> old API; or not implemented";
    }

    EndpointInfo endpointInfo;
    endpointInfo.id.id = 100;
    endpointInfo.id.hubId = kDefaultHubId;
    endpointInfo.type = EndpointInfo::EndpointType::NATIVE;
    endpointInfo.name = std::string("Test host endpoint 100");
    endpointInfo.version = 42;

    EXPECT_FALSE(mHubInterface->unregisterEndpoint(endpointInfo).isOk());
}

TEST_P(ContextHubEndpointAidlWithTestMode, OpenEndpointSessionInvalidRange) {
    if (!registerDefaultHub()) {
        GTEST_SKIP() << "Not supported -> old API; or not implemented";
    }

    // Register the endpoint
    EndpointInfo initiatorEndpoint;
    initiatorEndpoint.id.id = 7;
    initiatorEndpoint.id.hubId = kDefaultHubId;
    initiatorEndpoint.type = EndpointInfo::EndpointType::NATIVE;
    initiatorEndpoint.name = std::string("Test host endpoint 7");
    initiatorEndpoint.version = 42;
    ScopedAStatus status = mHubInterface->registerEndpoint(initiatorEndpoint);
    ASSERT_EQ(status.getExceptionCode(), EX_NONE);

    // Find the destination, if it exists
    std::vector<EndpointInfo> endpoints;
    EXPECT_TRUE(mContextHub->getEndpoints(&endpoints).isOk());
    const EndpointInfo* destinationEndpoint = nullptr;
    for (const EndpointInfo& endpoint : endpoints) {
        for (const Service& service : endpoint.services) {
            if (service.serviceDescriptor == kEchoServiceName) {
                destinationEndpoint = &endpoint;
                break;
            }
        }
    }
    if (destinationEndpoint == nullptr) {
        return;  // no echo service endpoint -> just return
    }

    // Request the range
    constexpr int32_t requestedRange = 100;
    std::array<int32_t, 2> range;
    status = mHubInterface->requestSessionIdRange(requestedRange, &range);
    ASSERT_EQ(status.getExceptionCode(), EX_NONE);
    EXPECT_EQ(range.size(), 2);
    EXPECT_GE(range[1] - range[0] + 1, requestedRange);

    // Open the session
    int32_t sessionId = range[1] + 10;  // invalid
    EXPECT_FALSE(mHubInterface
                         ->openEndpointSession(sessionId, destinationEndpoint->id,
                                               initiatorEndpoint.id,
                                               /* in_serviceDescriptor= */ kEchoServiceName)
                         .isOk());
}

TEST_P(ContextHubEndpointAidlWithTestMode, OpenEndpointSessionAndSendMessageEchoesBack) {
    if (!registerDefaultHub()) {
        GTEST_SKIP() << "Not supported -> old API; or not implemented";
    }
    std::unique_lock<std::mutex> lock(mEndpointCb->getMutex());

    // Register the endpoint
    EndpointInfo initiatorEndpoint;
    initiatorEndpoint.id.id = 8;
    initiatorEndpoint.id.hubId = kDefaultHubId;
    initiatorEndpoint.type = EndpointInfo::EndpointType::NATIVE;
    initiatorEndpoint.name = std::string("Test host endpoint 7");
    initiatorEndpoint.version = 42;
    ScopedAStatus status = mHubInterface->registerEndpoint(initiatorEndpoint);
    ASSERT_EQ(status.getExceptionCode(), EX_NONE);

    // Find the destination, if it exists
    std::vector<EndpointInfo> endpoints;
    EXPECT_TRUE(mContextHub->getEndpoints(&endpoints).isOk());
    const EndpointInfo* destinationEndpoint = nullptr;
    for (const EndpointInfo& endpoint : endpoints) {
        for (const Service& service : endpoint.services) {
            if (service.serviceDescriptor == kEchoServiceName) {
                destinationEndpoint = &endpoint;
                break;
            }
        }
    }
    if (destinationEndpoint == nullptr) {
        return;  // no echo service endpoint -> just return
    }

    // Request the range
    constexpr int32_t requestedRange = 100;
    std::array<int32_t, 2> range;
    status = mHubInterface->requestSessionIdRange(requestedRange, &range);
    ASSERT_EQ(status.getExceptionCode(), EX_NONE);
    EXPECT_EQ(range.size(), 2);
    EXPECT_GE(range[1] - range[0] + 1, requestedRange);

    // Open the session
    mEndpointCb->resetWasOnEndpointSessionOpenCompleteCalled();
    int32_t sessionId = range[0];
    status = mHubInterface->openEndpointSession(sessionId, destinationEndpoint->id,
                                                initiatorEndpoint.id,
                                                /* in_serviceDescriptor= */ kEchoServiceName);
    ASSERT_EQ(status.getExceptionCode(), EX_NONE);
    mEndpointCb->getCondVar().wait(lock);
    EXPECT_TRUE(mEndpointCb->wasOnEndpointSessionOpenCompleteCalled());

    // Send the message
    Message message;
    message.flags = 0;
    message.sequenceNumber = 0;
    message.content.push_back(42);
    status = mHubInterface->sendMessageToEndpoint(sessionId, message);
    ASSERT_EQ(status.getExceptionCode(), EX_NONE);

    // Check for echo
    mEndpointCb->getCondVar().wait(lock);
    EXPECT_FALSE(mEndpointCb->getMessages().empty());
    EXPECT_EQ(mEndpointCb->getMessages().back().content.back(), 42);
}

TEST_P(ContextHubEndpointAidlWithTestMode, TestAllocateSharedDataRegionInvalidSize) {
    if (!registerDefaultHub()) {
        GTEST_SKIP() << "Not supported -> old API; or not implemented";
    }

    // Test allocateSharedDataRegion with invalid parameter (size=0)
    SharedDataRegionRequirements badReqs;
    badReqs.sizeBytes = 0;  // Invalid size
    SharedDataRegion badRegion;
    ScopedAStatus status = mHubInterface->allocateSharedDataRegion(badReqs, &badRegion);
    if (status.getExceptionCode() == EX_UNSUPPORTED_OPERATION ||
        status.getStatus() == STATUS_UNKNOWN_TRANSACTION) {
        GTEST_SKIP() << "Not supported -> old API; or not implemented";
    }

    // Expect failure with EX_ILLEGAL_ARGUMENT
    EXPECT_FALSE(status.isOk());
    EXPECT_EQ(status.getExceptionCode(), EX_ILLEGAL_ARGUMENT);
}

TEST_P(ContextHubEndpointAidlWithTestMode, TestAllocateAndFreeSharedDataRegionSuccess) {
    if (!registerDefaultHub()) {
        GTEST_SKIP() << "Not supported -> old API; or not implemented";
    }

    // Test allocateSharedDataRegion with valid parameter
    SharedDataRegionRequirements requirements;
    constexpr int32_t kRegionSize = 4096;
    requirements.sizeBytes = kRegionSize;
    requirements.permissions = {std::string("com.android.vts.permission.TEST")};
    requirements.targetHubIds = {kDefaultHubId};

    SharedDataRegion region;
    ScopedAStatus status = mHubInterface->allocateSharedDataRegion(requirements, &region);
    if (status.getExceptionCode() == EX_UNSUPPORTED_OPERATION ||
        status.getStatus() == STATUS_UNKNOWN_TRANSACTION) {
        GTEST_SKIP() << "Not supported -> old API; or not implemented";
    }
    ASSERT_TRUE(status.isOk());

    // Checks region information.
    EXPECT_GT(region.id, 0);
    ASSERT_GE(region.sharedMemory.get(), 0);
    ASSERT_TRUE(region.permissions.has_value());
    ASSERT_EQ(region.permissions->size(), 1);
    EXPECT_EQ(region.permissions->at(0), requirements.permissions[0]);

    int32_t allocatedRegionId = region.id;

    // Validates mmap-ing the returned file descriptor.
    void* mappedAddr = mmap(NULL, requirements.sizeBytes, PROT_READ | PROT_WRITE, MAP_SHARED,
                            region.sharedMemory.get(), 0);
    ASSERT_NE(mappedAddr, MAP_FAILED) << "mmap failed: " << strerror(errno);

    // Tests mmap region read/write.
    volatile uint8_t* testPtr = static_cast<volatile uint8_t*>(mappedAddr);
    testPtr[0] = 0xAB;
    EXPECT_EQ(testPtr[0], 0xAB) << "Read-back failed at start of region";
    testPtr[kRegionSize - 1] = 0xCD;
    EXPECT_EQ(testPtr[kRegionSize - 1], 0xCD) << "Read-back failed at end of region";

    int munmap_status = munmap(mappedAddr, requirements.sizeBytes);
    EXPECT_EQ(munmap_status, 0) << "munmap failed: " << strerror(errno);

    // Test freeSharedDataRegion
    status = mHubInterface->freeSharedDataRegion(allocatedRegionId);
    EXPECT_TRUE(status.isOk());
}

TEST_P(ContextHubEndpointAidlWithTestMode, TestFreeSharedDataRegionNonExistent) {
    if (!registerDefaultHub()) {
        GTEST_SKIP() << "Not supported -> old API; or not implemented";
    }

    // Test free non-existent region.
    ScopedAStatus status = mHubInterface->freeSharedDataRegion(-999);  // non-existent region ID
    if (status.getExceptionCode() == EX_UNSUPPORTED_OPERATION ||
        status.getStatus() == STATUS_UNKNOWN_TRANSACTION) {
        GTEST_SKIP() << "Not supported -> old API; or not implemented";
    }
    EXPECT_FALSE(status.isOk());
    EXPECT_EQ(status.getExceptionCode(), EX_ILLEGAL_ARGUMENT);
}

TEST_P(ContextHubEndpointAidlWithTestMode, TestFreeSharedDataRegionDoubleFree) {
    if (!registerDefaultHub()) {
        GTEST_SKIP() << "Not supported -> old API; or not implemented";
    }

    // Allocate a valid region
    SharedDataRegionRequirements requirements;
    requirements.sizeBytes = 1024;
    requirements.targetHubIds = {kDefaultHubId};
    SharedDataRegion region;
    ScopedAStatus status = mHubInterface->allocateSharedDataRegion(requirements, &region);
    if (status.getExceptionCode() == EX_UNSUPPORTED_OPERATION ||
        status.getStatus() == STATUS_UNKNOWN_TRANSACTION) {
        GTEST_SKIP() << "Not supported -> old API; or not implemented";
    }
    ASSERT_TRUE(status.isOk());
    ASSERT_GT(region.id, 0);
    int32_t allocatedRegionId = region.id;

    // Free it the first time (should succeed)
    status = mHubInterface->freeSharedDataRegion(allocatedRegionId);
    if (status.getExceptionCode() == EX_UNSUPPORTED_OPERATION ||
        status.getStatus() == STATUS_UNKNOWN_TRANSACTION) {
        GTEST_SKIP() << "Not supported -> old API; or not implemented";
    }
    EXPECT_TRUE(status.isOk());

    // Free it the second time (should fail)
    status = mHubInterface->freeSharedDataRegion(allocatedRegionId);
    EXPECT_FALSE(status.isOk());
    EXPECT_EQ(status.getExceptionCode(), EX_ILLEGAL_ARGUMENT);
}

TEST_P(ContextHubEndpointAidlWithTestMode, TestRegisterHostSourceDataFlowBasic) {
    if (!registerDefaultHub()) GTEST_SKIP() << "Not implemented";

    // Allocate Region
    SharedDataRegionRequirements requirements;
    requirements.sizeBytes = 4096;
    requirements.targetHubIds = {kDefaultHubId};
    SharedDataRegion region;
    ScopedAStatus status = mHubInterface->allocateSharedDataRegion(requirements, &region);
    if (status.getExceptionCode() == EX_UNSUPPORTED_OPERATION ||
        status.getStatus() == STATUS_UNKNOWN_TRANSACTION) {
        GTEST_SKIP() << "Not supported -> old API; or not implemented";
    }

    // Register Data Flow
    EndpointId hostEndpoint;
    hostEndpoint.hubId = kDefaultHubId;
    hostEndpoint.id = 0xCAFE;  // Arbitrary host ID

    DataFlowInfo info;
    info.region.id = region.id;
    // Mock eventfds
    int efd = eventfd(0, 0);
    info.alertFds.waking = ScopedFileDescriptor(dup(efd));
    info.alertFds.nonWaking = ScopedFileDescriptor(dup(efd));
    info.alertFds.halAck = ScopedFileDescriptor(dup(efd));
    close(efd);

    int32_t dataFlowId = -1;
    status = mHubInterface->registerDataFlowHostSource(hostEndpoint, info, &dataFlowId);
    if (status.getExceptionCode() == EX_UNSUPPORTED_OPERATION ||
        status.getStatus() == STATUS_UNKNOWN_TRANSACTION) {
        GTEST_SKIP() << "Not supported -> old API; or not implemented";
    }
    EXPECT_TRUE(status.isOk());
    EXPECT_GE(dataFlowId, 0);

    // Unregister Data Flow
    EXPECT_TRUE(mHubInterface->unregisterDataFlowHostSource(dataFlowId).isOk());

    // Free Region
    EXPECT_TRUE(mHubInterface->freeSharedDataRegion(region.id).isOk());
}

TEST_P(ContextHubEndpointAidlWithTestMode, TestHostSourceDataFlowInvalidRegion) {
    if (!registerDefaultHub()) GTEST_SKIP() << "Not implemented";

    EndpointId hostEndpoint;
    hostEndpoint.hubId = kDefaultHubId;
    hostEndpoint.id = 0xCAFE;

    DataFlowInfo info;
    info.region.id = 99999;  // Invalid Region ID
    int efd = eventfd(0, 0);
    info.alertFds.waking = ScopedFileDescriptor(dup(efd));
    info.alertFds.nonWaking = ScopedFileDescriptor(dup(efd));
    info.alertFds.halAck = ScopedFileDescriptor(dup(efd));
    close(efd);

    int32_t dataFlowId = -1;
    ScopedAStatus status =
            mHubInterface->registerDataFlowHostSource(hostEndpoint, info, &dataFlowId);
    if (status.getExceptionCode() == EX_UNSUPPORTED_OPERATION ||
        status.getStatus() == STATUS_UNKNOWN_TRANSACTION) {
        GTEST_SKIP() << "Not supported -> old API; or not implemented";
    }
    EXPECT_EQ(status.getExceptionCode(), EX_ILLEGAL_ARGUMENT);
}

// VtsEpollWaiter for NotificationManager
class VtsEpollWaiter : public NotificationManager::EpollWaiter {
  public:
    VtsEpollWaiter() { mEpollFd = epoll_create1(EPOLL_CLOEXEC); }
    ~VtsEpollWaiter() {
        if (mEpollFd >= 0) close(mEpollFd);
    }

    void addFd(int fd) override {
        ALOGV("VTS: Adding FD %d to epoll", fd);
        epoll_event ev{};
        ev.events = EPOLLIN;
        ev.data.fd = fd;
        epoll_ctl(mEpollFd, EPOLL_CTL_ADD, fd, &ev);
    }

    void removeFd(int fd) override { epoll_ctl(mEpollFd, EPOLL_CTL_DEL, fd, nullptr); }

    void waitAndDispatch(int timeoutMs) {
        epoll_event events[4];
        int nfds = epoll_wait(mEpollFd, events, 4, timeoutMs);
        for (int i = 0; i < nfds; i++) {
            handleNotification(events[i].data.fd, false);
        }
    }

  private:
    int mEpollFd = -1;
};

class ContextHubDataFlowEchoTest : public ContextHubEndpointAidlWithTestMode {
  public:
    void SetUp() override {
        ContextHubEndpointAidlWithTestMode::SetUp();
        mRegionManager = std::make_unique<RegionManager>();
        auto waiter = std::make_unique<VtsEpollWaiter>();
        mWaiterPtr = waiter.get();

        mNotificationManager = NotificationManager::create(
                std::move(waiter), [this](DataFlowId flowId, bool /*waking*/) {
                    std::lock_guard<std::mutex> lock(mEventMutex);
                    mReceivedEvents.push_back(flowId);
                });
    }

    void TearDown() override { ContextHubEndpointAidlWithTestMode::TearDown(); }

    std::unique_ptr<RegionManager> mRegionManager;
    std::shared_ptr<NotificationManager> mNotificationManager;
    VtsEpollWaiter* mWaiterPtr;

    std::mutex mEventMutex;
    std::vector<DataFlowId> mReceivedEvents;
};

class RegisterOffloadSinkCallback : public IEndpointCommunication::BnRegisterOffloadSinkCallback {
  public:
    explicit RegisterOffloadSinkCallback(AllocatorRegion& hostRegion, RegionManager* regionManager,
                                         EndpointId halEndpointId, int32_t flowId,
                                         Producer<uint8_t>* producer)
        : mHostRegion(&hostRegion),
          mRegionManager(regionManager),
          mHalEndpointId(halEndpointId),
          mFlowId(flowId),
          mProducer(producer) {}

    ScopedAStatus addSinkInRegion(const std::optional<SharedDataRegion>& region,
                                  int64_t* _aidl_return) override {
        AllocatorRegion* sinkRegion = mHostRegion;
        if (region.has_value()) {
            auto metadataRegionRes = mRegionManager->mapOffloadConsumerRegion(
                    region.value(), mHalEndpointId, mFlowId);
            if (!metadataRegionRes.ok()) {
                ALOGE("VTS: mRegionManager->mapOffloadConsumerRegion failed with status: %s",
                      metadataRegionRes.status().str());
                return ScopedAStatus::fromExceptionCode(EX_ILLEGAL_STATE);
            }
            sinkRegion = &metadataRegionRes.value();
        }

        ConsumerPolicyBuilder policy;
        policy.setStreaming();
        RemoteEndpointId sinkId = {
                .aidlId = {.hubId = mHalEndpointId.hubId, .endpointId = mHalEndpointId.id}};
        pw::Result<uint32_t> consDescOffsetRes;
        consDescOffsetRes = mProducer->getConsumerManager().addConsumer(sinkId, policy, sinkRegion);
        if (!consDescOffsetRes.ok()) {
            ALOGE("VTS: mProducer->getConsumerManager().addConsumer() failed with status: %s",
                  consDescOffsetRes.status().str());
        }

        ALOGV("VTS: Sink Descriptor Added at offset: %u", consDescOffsetRes.value());

        *_aidl_return = consDescOffsetRes.value();

        return ScopedAStatus::ok();
    }

  private:
    AllocatorRegion* mHostRegion;
    RegionManager* mRegionManager;
    EndpointId mHalEndpointId;
    int32_t mFlowId;
    Producer<uint8_t>* mProducer;
};

TEST_P(ContextHubDataFlowEchoTest, TestDataFlowEchoVerifyContent) {
    ALOGV("VTS: Starting TestDataFlowEchoVerifyContent");
    if (!registerDefaultHub()) GTEST_SKIP() << "Not implemented";

    std::unordered_set<int64_t> dataFlowSupportedHubs;
    std::vector<HubInfo> hubs;
    ASSERT_TRUE(mContextHub->getHubs(&hubs).isOk());
    bool dataFlowsSupported = false;
    for (const auto& hub : hubs) {
        if (hub.sharedDataCapabilities.has_value() &&
            hub.sharedDataCapabilities->dataFlowsSupported) {
            dataFlowSupportedHubs.insert(hub.hubId);
        }
    }

    std::vector<EndpointInfo> endpoints;
    mContextHub->getEndpoints(&endpoints);
    if (endpoints.empty()) {
        GTEST_SKIP() << "No endpoints returned by HAL";
    }
    EndpointId halEndpointId;
    bool foundSupportedEchoEndpoint = false;
    for (const auto& endpoint : endpoints) {
        for (const auto& service : endpoint.services) {
            if (service.serviceDescriptor == "android.hardware.contexthub.test.EchoService" &&
                dataFlowSupportedHubs.find(endpoint.id.hubId) != dataFlowSupportedHubs.end()) {
                halEndpointId = endpoint.id;
                foundSupportedEchoEndpoint = true;
                break;
            }
        }
    }
    if (!foundSupportedEchoEndpoint) {
        GTEST_SKIP() << "Endpoint supporting data flow with echo service not implemented.";
        return;
    }
    ALOGV("VTS: Using Echo Endpoint %" PRId64 ":%" PRId64, halEndpointId.hubId, halEndpointId.id);

    // 1. Allocate shared data region and act as source.
    SharedDataRegionRequirements reqs;
    reqs.sizeBytes = 16384;  // 16KB
    reqs.targetHubIds = {kDefaultHubId, halEndpointId.hubId};

    SharedDataRegion regionInfo;
    ALOGV("VTS: Allocating shared data region of size %" PRId64, reqs.sizeBytes);
    auto status = mHubInterface->allocateSharedDataRegion(reqs, &regionInfo);
    if (status.getExceptionCode() == EX_UNSUPPORTED_OPERATION ||
        status.getStatus() == STATUS_UNKNOWN_TRANSACTION) {
        GTEST_SKIP() << "Not supported -> old API; or not implemented";
    }
    ASSERT_TRUE(status.isOk()) << "Allocation failed: " << status.getDescription();

    // Save region ID for later usage.
    auto regionId = regionInfo.id;
    ALOGV("VTS: Region allocated with ID %d", regionId);

    // 2. Map Region
    pw::Result<AllocatorRegion> hostProdRegionRes =
            mRegionManager->mapHostProducerRegion(std::move(regionInfo));
    ASSERT_TRUE(hostProdRegionRes.ok())
            << "mapHostProducerRegion failed: " << hostProdRegionRes.status().str();
    AllocatorRegion& hostRegion = hostProdRegionRes.value();
    ALOGV("VTS: Region mapped successfully");

    // 3. Create source
    EndpointId hostEndpoint{.id = 0x1234, .hubId = kDefaultHubId};
    RemoteEndpointId remoteEndpointId = {
            .aidlId = {.hubId = hostEndpoint.hubId, .endpointId = hostEndpoint.id}};
    DataNotifier dataNotifier;
    constexpr size_t kQueueBlockCapacity = 1024;
    auto producerRes = Producer<uint8_t>::createRemote(
            hostRegion, kQueueBlockCapacity,
            16,  // max blocks
            1,   // min blocks
            dataNotifier,
            RemoteNotifyArgs{.fn = [](const RemoteEndpointId&) {}, .id = remoteEndpointId});
    ASSERT_TRUE(producerRes.ok()) << "Producer createRemote failed with status: "
                                  << producerRes.status().str();
    std::optional<Producer<uint8_t>> producerOpt;
    producerOpt.emplace(std::move(producerRes.value()));
    size_t queueOffset = producerOpt->getQueueOffset();
    ALOGV("VTS: Producer created, Queue allocated at offset: %zu", queueOffset);

    // 4. Setup Notifications
    auto prepRes = mNotificationManager->prepareHostProducerDataFlowInfo();
    ASSERT_TRUE(prepRes.ok());
    auto [dfInfo, notifyHandle] = std::move(prepRes.value());
    // Only set region ID and leave other fields null according to the API description.
    dfInfo.region.id = regionId;
    dfInfo.metadataOffsetBytes = queueOffset;

    // 5. Register source
    int32_t flowIdVal = -1;
    ASSERT_TRUE(mHubInterface->registerDataFlowHostSource(hostEndpoint, dfInfo, &flowIdVal).isOk());
    ALOGV("VTS: Host Source Registered (FlowID=%d)", flowIdVal);

    ASSERT_TRUE(mNotificationManager->activateHostProducerDataFlow(flowIdVal, notifyHandle).ok());
    ASSERT_TRUE(mRegionManager->linkHostProducerDataFlowToRegion(regionId, flowIdVal).ok());
    ALOGV("VTS: Host Producer Activated and Linked");

    // 6. Register Sink (HAL)
    ALOGV("VTS: Attempting to add sink for halEndpointId %" PRId64 ":%" PRId64, halEndpointId.hubId,
          halEndpointId.id);
    pw::Result<DataFlowSinkContext> halSinkContextRes =
            mNotificationManager->addOffloadConsumerAndCreateHandle(flowIdVal, halEndpointId);
    ASSERT_TRUE(halSinkContextRes.ok());
    halSinkContextRes.value().id.hubId = kDefaultHubId;
    halSinkContextRes.value().id.id = flowIdVal;

    mEndpointCb->resetWasOnDataFlowHostSinkRegisteredCalled();
    auto callback = SharedRefBase::make<RegisterOffloadSinkCallback>(
            hostRegion, mRegionManager.get(), halEndpointId, flowIdVal, &producerOpt.value());
    DataFlowSinkRegistrationParams params;
    params.context = std::move(halSinkContextRes).value();
    params.sinkId = halEndpointId;
    params.sourceId = hostEndpoint;
    params.sessionId = -1;
    ASSERT_TRUE(mHubInterface->registerDataFlowOffloadSink(params, callback).isOk());

    // 7. Wait for Echo Setup
    ALOGV("VTS: Waiting for Echo Callback...");
    {
        std::unique_lock<std::mutex> lock(mEndpointCb->getMutex());
        bool signaled = mEndpointCb->getCondVar().wait_for(lock, std::chrono::seconds(5), [&] {
            return mEndpointCb->wasOnDataFlowHostSinkRegisteredCalled();
        });
        ASSERT_TRUE(signaled) << "Timeout waiting for HAL to register echo sink";
    }
    ALOGV("VTS: Received Echo Callback");

    // Setup sink
    const DataFlowSinkContext& echoHandle = mEndpointCb->getSinkContext();
    ASSERT_TRUE(echoHandle.info.has_value());

    ALOGV("VTS: FDs Check - ConsWake: %d, ConsNonWake: %d, Ack: %d, ProdWake: %d, ProdNonWake: %d",
          echoHandle.alertFds.waking.get(), echoHandle.alertFds.nonWaking.get(),
          echoHandle.alertFds.halAck.get(), echoHandle.info->alertFds.waking.get(),
          echoHandle.info->alertFds.nonWaking.get());

    RegionManager::RegionToMap regionToMap;
    regionToMap.id = echoHandle.info->region.id;
    regionToMap.size = echoHandle.info->region.sizeBytes;
    regionToMap.fd = ScopedFileDescriptor(dup(echoHandle.info->region.sharedMemory.get()));

    auto mapConsRes = mRegionManager->mapHostConsumerRegions(std::move(regionToMap), std::nullopt,
                                                             echoHandle.id);
    ASSERT_TRUE(mapConsRes.ok());
    auto [echoRegion, _] = std::move(mapConsRes.value());

    // Enables host sink on the echo data flow.
    ASSERT_TRUE(mNotificationManager->enableHostConsumerFromHandle(echoHandle).ok());

    auto consumerRes = Consumer<uint8_t>::createRemote(
            echoRegion, std::nullopt, echoHandle.info->metadataOffsetBytes,
            echoHandle.metadataOffsetBytes,
            RemoteNotifyArgs{.fn = [](const RemoteEndpointId&) {}, .id = remoteEndpointId});
    ASSERT_TRUE(consumerRes.ok()) << "failed to create remote consumer: "
                                  << consumerRes.status().str();
    std::optional<Consumer<uint8_t>> consumerOpt;
    consumerOpt.emplace(std::move(consumerRes.value()));

    // 8. Verify Echo
    uint8_t testVal = 0x42;
    ALOGV("VTS: Pushing test value 0x%02x to producer", testVal);
    producerOpt->push(testVal);
    mNotificationManager->notifyOffloadConsumer(halEndpointId, true);

    bool received = false;
    ALOGV("VTS: Waiting for echo notification...");
    mWaiterPtr->waitAndDispatch(5000);
    std::lock_guard<std::mutex> lock(mEventMutex);
    for (auto& ev : mReceivedEvents) {
        ALOGV("VTS: Received Event for Flow ID: %d", ev.id);
        if (ev.id == echoHandle.id.id) {
            received = true;
            break;
        }
    }
    ASSERT_TRUE(received) << "Did not receive echo notification";

    auto popRes = consumerOpt->pop();
    ASSERT_TRUE(popRes.ok());
    EXPECT_EQ(popRes.value(), testVal);
    ALOGV("VTS: Successfully popped test value 0x%02x from consumer", testVal);

    // Cleanup
    ALOGV("VTS: Cleaning up data flow");
    consumerOpt->disable();
    // Reset the std::optional to explicitly deconstruct sink and source.
    // This should happen before the queue deallocation, or else if will have segmentation fault.
    consumerOpt.reset();
    producerOpt.reset();

    mNotificationManager->disableHostConsumer(echoHandle.id);
    mRegionManager->unlinkHostConsumerDataFlow(echoHandle.id);
    mHubInterface->unregisterDataFlowHostSink(hostEndpoint, echoHandle.id);
    mNotificationManager->removeHostProducerDataFlow(flowIdVal);
    mHubInterface->unregisterDataFlowHostSource(flowIdVal);
    mRegionManager->unmapHostProducerRegion(regionId);
    mHubInterface->freeSharedDataRegion(regionId);
    ALOGV("VTS: TestDataFlowEchoVerifyContent finished successfully");
}

std::string PrintGeneratedTest(const testing::TestParamInfo<ContextHubAidl::ParamType>& info) {
    return std::string("CONTEXT_HUB_ID_") + std::to_string(std::get<1>(info.param));
}

GTEST_ALLOW_UNINSTANTIATED_PARAMETERIZED_TEST(ContextHubAidl);
INSTANTIATE_TEST_SUITE_P(ContextHub, ContextHubAidl, testing::ValuesIn(generateContextHubMapping()),
                         PrintGeneratedTest);

GTEST_ALLOW_UNINSTANTIATED_PARAMETERIZED_TEST(ContextHubEndpointAidl);
INSTANTIATE_TEST_SUITE_P(
        ContextHub, ContextHubEndpointAidl,
        testing::ValuesIn(android::getAidlHalInstanceNames(IContextHub::descriptor)),
        android::PrintInstanceNameToString);

GTEST_ALLOW_UNINSTANTIATED_PARAMETERIZED_TEST(ContextHubEndpointAidlWithTestMode);
INSTANTIATE_TEST_SUITE_P(
        ContextHub, ContextHubEndpointAidlWithTestMode,
        testing::ValuesIn(android::getAidlHalInstanceNames(IContextHub::descriptor)),
        android::PrintInstanceNameToString);

GTEST_ALLOW_UNINSTANTIATED_PARAMETERIZED_TEST(ContextHubDataFlowEchoTest);
INSTANTIATE_TEST_SUITE_P(
        ContextHub, ContextHubDataFlowEchoTest,
        testing::ValuesIn(android::getAidlHalInstanceNames(IContextHub::descriptor)),
        android::PrintInstanceNameToString);

GTEST_ALLOW_UNINSTANTIATED_PARAMETERIZED_TEST(ContextHubTransactionTest);
INSTANTIATE_TEST_SUITE_P(ContextHub, ContextHubTransactionTest,
                         testing::ValuesIn(generateContextHubMapping()), PrintGeneratedTest);

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    ABinderProcess_setThreadPoolMaxThreadCount(2);
    ABinderProcess_startThreadPool();
    return RUN_ALL_TESTS();
}
