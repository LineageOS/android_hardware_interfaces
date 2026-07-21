/*
 * Copyright (C) 2026 The Android Open Source Project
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

#include <VtsCoreUtil.h>
#include <aidl/Gtest.h>
#include <aidl/Vintf.h>
#include <aidl/android/hardware/wifi/supplicant/BnSupplicant.h>
#include <aidl/android/hardware/wifi/supplicant/BnSupplicantNanIfaceEventCallback.h>
#include <aidl/android/hardware/wifi/supplicant/ISupplicantNanIface.h>
#include <aidl/android/hardware/wifi/supplicant/ISupplicantNanIfaceEventCallback.h>
#include <aidl/android/hardware/wifi/supplicant/NanBootstrappingConfirmInd.h>
#include <aidl/android/hardware/wifi/supplicant/NanBootstrappingRequestInd.h>
#include <aidl/android/hardware/wifi/supplicant/NanCapabilities.h>
#include <aidl/android/hardware/wifi/supplicant/NanClusterEventInd.h>
#include <aidl/android/hardware/wifi/supplicant/NanDataPathConfirmInd.h>
#include <aidl/android/hardware/wifi/supplicant/NanDataPathRequestInd.h>
#include <aidl/android/hardware/wifi/supplicant/NanDiscoveryCommonConfig.h>
#include <aidl/android/hardware/wifi/supplicant/NanFollowupReceivedInd.h>
#include <aidl/android/hardware/wifi/supplicant/NanMatchInd.h>
#include <aidl/android/hardware/wifi/supplicant/NanPairingConfirmInd.h>
#include <aidl/android/hardware/wifi/supplicant/NanPairingRequestInd.h>
#include <aidl/android/hardware/wifi/supplicant/NanPublishRequest.h>
#include <aidl/android/hardware/wifi/supplicant/NanSchedule.h>
#include <aidl/android/hardware/wifi/supplicant/NanStatus.h>
#include <aidl/android/hardware/wifi/supplicant/NanSubscribeRequest.h>
#include <aidl/android/hardware/wifi/supplicant/NpkSecurityAssociation.h>
#include <android/binder_manager.h>
#include <android/binder_status.h>
#include <binder/IServiceManager.h>
#include <binder/ProcessState.h>
#include <cutils/properties.h>

#include <condition_variable>
#include <mutex>

#include "supplicant_test_utils.h"
#include "wifi_aidl_test_utils.h"

using aidl::android::hardware::wifi::supplicant::BnSupplicantNanIfaceEventCallback;
using aidl::android::hardware::wifi::supplicant::DebugLevel;
using aidl::android::hardware::wifi::supplicant::ISupplicant;
using aidl::android::hardware::wifi::supplicant::ISupplicantNanIface;
using aidl::android::hardware::wifi::supplicant::ISupplicantNanIfaceEventCallback;
using aidl::android::hardware::wifi::supplicant::NanBootstrappingConfirmInd;
using aidl::android::hardware::wifi::supplicant::NanBootstrappingRequestInd;
using aidl::android::hardware::wifi::supplicant::NanCapabilities;
using aidl::android::hardware::wifi::supplicant::NanClusterEventInd;
using aidl::android::hardware::wifi::supplicant::NanDataPathConfirmInd;
using aidl::android::hardware::wifi::supplicant::NanDataPathRequestInd;
using aidl::android::hardware::wifi::supplicant::NanDiscoveryCommonConfig;
using aidl::android::hardware::wifi::supplicant::NanFollowupReceivedInd;
using aidl::android::hardware::wifi::supplicant::NanMatchInd;
using aidl::android::hardware::wifi::supplicant::NanPairingConfirmInd;
using aidl::android::hardware::wifi::supplicant::NanPairingRequestInd;
using aidl::android::hardware::wifi::supplicant::NanPublishRequest;
using aidl::android::hardware::wifi::supplicant::NanSchedule;
using aidl::android::hardware::wifi::supplicant::NanStatus;
using aidl::android::hardware::wifi::supplicant::NanSubscribeRequest;
using aidl::android::hardware::wifi::supplicant::NpkSecurityAssociation;
using android::ProcessState;

class SupplicantNanIfaceEventCallback : public BnSupplicantNanIfaceEventCallback {
  public:
    SupplicantNanIfaceEventCallback() = default;

    ::ndk::ScopedAStatus eventClusterEvent(const NanClusterEventInd& /* event */) override {
        return ::ndk::ScopedAStatus::ok();
    }
    ::ndk::ScopedAStatus eventMatch(const NanMatchInd& /* event */) override {
        return ::ndk::ScopedAStatus::ok();
    }
    ::ndk::ScopedAStatus eventMatchExpired(int8_t /* discoverySessionId */,
                                           int32_t /* peerId */) override {
        return ::ndk::ScopedAStatus::ok();
    }
    ::ndk::ScopedAStatus eventPublishTerminated(int8_t /* sessionId */,
                                                const NanStatus& /* status */) override {
        return ::ndk::ScopedAStatus::ok();
    }
    ::ndk::ScopedAStatus eventSubscribeTerminated(int8_t /* sessionId */,
                                                  const NanStatus& /* status */) override {
        return ::ndk::ScopedAStatus::ok();
    }
    ::ndk::ScopedAStatus eventTransmitFollowup(int32_t /* id */,
                                               const NanStatus& /* status */) override {
        return ::ndk::ScopedAStatus::ok();
    }
    ::ndk::ScopedAStatus eventFollowupReceived(const NanFollowupReceivedInd& /* event */) override {
        return ::ndk::ScopedAStatus::ok();
    }
    ::ndk::ScopedAStatus eventBootstrappingRequest(
            const NanBootstrappingRequestInd& /* event */) override {
        return ::ndk::ScopedAStatus::ok();
    }
    ::ndk::ScopedAStatus eventBootstrappingConfirm(
            const NanBootstrappingConfirmInd& /* event */) override {
        return ::ndk::ScopedAStatus::ok();
    }
    ::ndk::ScopedAStatus eventPairingRequest(const NanPairingRequestInd& /* event */) override {
        return ::ndk::ScopedAStatus::ok();
    }
    ::ndk::ScopedAStatus eventPairingConfirm(const NanPairingConfirmInd& /* event */) override {
        return ::ndk::ScopedAStatus::ok();
    }
    ::ndk::ScopedAStatus eventPairingSecurityAssociationReceived(
            int32_t /* discoverId */, int32_t /* pairingInstanceId */,
            const NpkSecurityAssociation& /* npksa */) override {
        return ::ndk::ScopedAStatus::ok();
    }
    ::ndk::ScopedAStatus eventDataPathConfirm(const NanDataPathConfirmInd& /* event */) override {
        return ::ndk::ScopedAStatus::ok();
    }
    ::ndk::ScopedAStatus eventDataPathRequest(const NanDataPathRequestInd& /* event */) override {
        return ::ndk::ScopedAStatus::ok();
    }
    ::ndk::ScopedAStatus eventDataPathTerminated(int32_t /* ndpInstanceId */) override {
        return ::ndk::ScopedAStatus::ok();
    }
    ::ndk::ScopedAStatus eventPeerScheduleUpdated(
            const std::array<uint8_t, 6>& /* peerDiscMacAddr */,
            const std::vector<NanSchedule>& /* schedules */) override {
        return ::ndk::ScopedAStatus::ok();
    }
    ::ndk::ScopedAStatus notifyCapabilitiesResponse(int32_t /* id */, const NanStatus& status,
                                                    const NanCapabilities& capabilities) override {
        std::unique_lock<std::mutex> lock(mutex_);
        capabilities_status_ = status;
        capabilities_ = capabilities;
        capabilities_received_ = true;
        cv_.notify_all();
        return ::ndk::ScopedAStatus::ok();
    }
    ::ndk::ScopedAStatus notifyConfigResponse(int32_t /* id */,
                                              const NanStatus& /* status */) override {
        return ::ndk::ScopedAStatus::ok();
    }
    ::ndk::ScopedAStatus notifyCreateDataInterfaceResponse(int32_t /* id */,
                                                           const NanStatus& /* status */) override {
        return ::ndk::ScopedAStatus::ok();
    }
    ::ndk::ScopedAStatus notifyDeleteDataInterfaceResponse(int32_t /* id */,
                                                           const NanStatus& /* status */) override {
        return ::ndk::ScopedAStatus::ok();
    }
    ::ndk::ScopedAStatus notifyEnableResponse(int32_t /* id */,
                                              const NanStatus& /* status */) override {
        return ::ndk::ScopedAStatus::ok();
    }
    ::ndk::ScopedAStatus notifyDisableResponse(int32_t /* id */,
                                               const NanStatus& /* status */) override {
        return ::ndk::ScopedAStatus::ok();
    }
    ::ndk::ScopedAStatus notifyStartPublishResponse(int32_t /* id */, const NanStatus& status,
                                                    int8_t sessionId) override {
        std::unique_lock<std::mutex> lock(mutex_);
        publish_status_ = status;
        publish_session_id_ = sessionId;
        publish_response_received_ = true;
        cv_.notify_all();
        return ::ndk::ScopedAStatus::ok();
    }
    ::ndk::ScopedAStatus notifyStartSubscribeResponse(int32_t /* id */, const NanStatus& status,
                                                      int8_t sessionId) override {
        std::unique_lock<std::mutex> lock(mutex_);
        subscribe_status_ = status;
        subscribe_session_id_ = sessionId;
        subscribe_response_received_ = true;
        cv_.notify_all();
        return ::ndk::ScopedAStatus::ok();
    }
    ::ndk::ScopedAStatus notifyStopPublishResponse(int32_t /* id */,
                                                   const NanStatus& /* status */) override {
        return ::ndk::ScopedAStatus::ok();
    }
    ::ndk::ScopedAStatus notifyStopSubscribeResponse(int32_t /* id */,
                                                     const NanStatus& /* status */) override {
        return ::ndk::ScopedAStatus::ok();
    }
    ::ndk::ScopedAStatus notifyTransmitFollowupResponse(int32_t /* id */,
                                                        const NanStatus& /* status */) override {
        return ::ndk::ScopedAStatus::ok();
    }
    ::ndk::ScopedAStatus notifyInitiateBootstrappingResponse(
            int32_t /* id */, const NanStatus& /* status */,
            int32_t /* bootstrappingInstanceId */) override {
        return ::ndk::ScopedAStatus::ok();
    }
    ::ndk::ScopedAStatus notifyRespondToBootstrappingIndicationResponse(
            int32_t /* id */, const NanStatus& /* status */) override {
        return ::ndk::ScopedAStatus::ok();
    }
    ::ndk::ScopedAStatus notifyInitiatePairingResponse(int32_t /* id */,
                                                       const NanStatus& /* status */,
                                                       int32_t /* pairingInstanceId */) override {
        return ::ndk::ScopedAStatus::ok();
    }
    ::ndk::ScopedAStatus notifyRespondToPairingIndicationResponse(
            int32_t /* id */, const NanStatus& /* status */) override {
        return ::ndk::ScopedAStatus::ok();
    }
    ::ndk::ScopedAStatus notifyTerminatePairingResponse(int32_t /* id */,
                                                        const NanStatus& /* status */) override {
        return ::ndk::ScopedAStatus::ok();
    }
    ::ndk::ScopedAStatus notifyInitiateDataPathResponse(int32_t /* id */,
                                                        const NanStatus& /* status */,
                                                        int32_t /* ndpInstanceId */) override {
        return ::ndk::ScopedAStatus::ok();
    }
    ::ndk::ScopedAStatus notifyRespondToDataPathIndicationResponse(
            int32_t /* id */, const NanStatus& /* status */) override {
        return ::ndk::ScopedAStatus::ok();
    }
    ::ndk::ScopedAStatus notifyTerminateDataPathResponse(int32_t /* id */,
                                                         const NanStatus& /* status */) override {
        return ::ndk::ScopedAStatus::ok();
    }
    ::ndk::ScopedAStatus notifyScheduleUpdated(int32_t /* id */,
                                               const NanStatus& /* status */) override {
        return ::ndk::ScopedAStatus::ok();
    }

    bool waitForCapabilitiesResponse(int timeout_seconds = 5) {
        std::unique_lock<std::mutex> lock(mutex_);
        return cv_.wait_for(lock, std::chrono::seconds(timeout_seconds),
                            [this] { return capabilities_received_; });
    }

    bool waitForPublishResponse(int timeout_seconds = 5) {
        std::unique_lock<std::mutex> lock(mutex_);
        return cv_.wait_for(lock, std::chrono::seconds(timeout_seconds),
                            [this] { return publish_response_received_; });
    }

    bool waitForSubscribeResponse(int timeout_seconds = 5) {
        std::unique_lock<std::mutex> lock(mutex_);
        return cv_.wait_for(lock, std::chrono::seconds(timeout_seconds),
                            [this] { return subscribe_response_received_; });
    }

    void reset() {
        std::unique_lock<std::mutex> lock(mutex_);
        capabilities_received_ = false;
        publish_response_received_ = false;
        subscribe_response_received_ = false;
    }

    std::mutex mutex_;
    std::condition_variable cv_;

    NanStatus capabilities_status_;
    NanCapabilities capabilities_;
    bool capabilities_received_ = false;

    NanStatus publish_status_;
    int8_t publish_session_id_ = 0;
    bool publish_response_received_ = false;

    NanStatus subscribe_status_;
    int8_t subscribe_session_id_ = 0;
    bool subscribe_response_received_ = false;
};

class SupplicantNanIfaceAidlTest : public testing::TestWithParam<std::string> {
  public:
    void SetUp() override {
        initializeService();
        supplicant_ = getSupplicant(GetParam().c_str());
        ASSERT_NE(supplicant_, nullptr);

        if (::testing::checkSubstringInCommandOutput(
                    "/system/bin/cmd overlay lookup --user current "
                    "com.google.android.wifi.resources "
                    "com.google.android.wifi.resources:bool/config_wifiMainlineSupplicantEnabled",
                    "true")) {
            GTEST_SKIP()
                    << "Skipping ISupplicantNanIface test suite: Mainline Supplicant is enabled.";
        }

        if (::testing::checkSubstringInCommandOutput(
                    "/system/bin/cmd overlay lookup --user current "
                    "com.google.android.wifi.resources "
                    "com.google.android.wifi.resources:bool/config_wifiAwareUseSupplicant",
                    "false")) {
            GTEST_SKIP() << "Skipping ISupplicantNanIface test suite: Host-Centric Aware is not "
                            "enabled.";
        }

        ASSERT_TRUE(supplicant_->getInterfaceVersion(&interface_version_).isOk());
        if (interface_version_ < 6) {
            GTEST_SKIP()
                    << "ISupplicantNanIface is available as of Supplicant V6 (current version: "
                    << interface_version_ << ").";
        }

        ASSERT_TRUE(supplicant_->setDebugParams(DebugLevel::EXCESSIVE, true, true).isOk());

        // Register NAN interface
        ASSERT_TRUE(supplicant_->addNanInterface(getNanIfaceName(), &nan_iface_).isOk());
        ASSERT_NE(nan_iface_, nullptr);

        callback_ = ndk::SharedRefBase::make<SupplicantNanIfaceEventCallback>();
        ASSERT_NE(callback_, nullptr);
        ASSERT_TRUE(nan_iface_->registerEventCallback(callback_).isOk());
    }

    void TearDown() override {
        if (supplicant_ != nullptr && nan_iface_ != nullptr) {
            supplicant_->removeNanInterface(nan_iface_);
        }
        stopSupplicantService();
        startWifiFramework();
    }

  protected:
    std::shared_ptr<ISupplicant> supplicant_;
    std::shared_ptr<ISupplicantNanIface> nan_iface_;
    std::shared_ptr<SupplicantNanIfaceEventCallback> callback_;
    int interface_version_;
};

/*
 * GetCapabilities
 */
TEST_P(SupplicantNanIfaceAidlTest, GetCapabilities) {
    int32_t cmdId = 1;
    callback_->reset();
    auto status = nan_iface_->getCapabilitiesRequest(cmdId);
    ASSERT_TRUE(status.isOk());

    ASSERT_TRUE(callback_->waitForCapabilitiesResponse());
    EXPECT_EQ(callback_->capabilities_status_.status, NanStatus::NanStatusCode::SUCCESS);
    EXPECT_GT(callback_->capabilities_.maxPublishes, 0);
    EXPECT_GT(callback_->capabilities_.maxSubscribes, 0);
    EXPECT_GT(callback_->capabilities_.maxServiceNameLenBytes, 0);
}

/*
 * Publish
 */
TEST_P(SupplicantNanIfaceAidlTest, Publish) {
    int32_t cmdId = 2;
    NanPublishRequest publishReq;
    publishReq.publishType = NanPublishRequest::NanPublishType::UNSOLICITED;
    publishReq.txType = NanPublishRequest::NanTxType::BROADCAST;
    publishReq.baseConfig.sessionId = 1;
    publishReq.baseConfig.ttlSec = 0;
    std::string serviceName = "TestPublishService";
    publishReq.baseConfig.serviceName =
            std::vector<uint8_t>(serviceName.begin(), serviceName.end());

    callback_->reset();
    auto status = nan_iface_->startPublishRequest(cmdId, publishReq);
    ASSERT_TRUE(status.isOk());

    ASSERT_TRUE(callback_->waitForPublishResponse());
    EXPECT_EQ(callback_->publish_status_.status, NanStatus::NanStatusCode::SUCCESS);
    EXPECT_EQ(callback_->publish_session_id_, 1);

    status = nan_iface_->stopPublishRequest(cmdId, 1);
    ASSERT_TRUE(status.isOk());
}

/*
 * Subscribe
 */
TEST_P(SupplicantNanIfaceAidlTest, Subscribe) {
    int32_t cmdId = 3;
    NanSubscribeRequest subscribeReq;
    subscribeReq.subscribeType = NanSubscribeRequest::NanSubscribeType::PASSIVE;
    subscribeReq.baseConfig.sessionId = 2;
    subscribeReq.baseConfig.ttlSec = 0;
    std::string serviceName = "TestSubscribeService";
    subscribeReq.baseConfig.serviceName =
            std::vector<uint8_t>(serviceName.begin(), serviceName.end());

    callback_->reset();
    auto status = nan_iface_->startSubscribeRequest(cmdId, subscribeReq);
    ASSERT_TRUE(status.isOk());

    ASSERT_TRUE(callback_->waitForSubscribeResponse());
    EXPECT_EQ(callback_->subscribe_status_.status, NanStatus::NanStatusCode::SUCCESS);
    EXPECT_EQ(callback_->subscribe_session_id_, 2);

    status = nan_iface_->stopSubscribeRequest(cmdId, 2);
    ASSERT_TRUE(status.isOk());
}

GTEST_ALLOW_UNINSTANTIATED_PARAMETERIZED_TEST(SupplicantNanIfaceAidlTest);
INSTANTIATE_TEST_SUITE_P(
        SupplicantNanIface, SupplicantNanIfaceAidlTest,
        testing::ValuesIn(android::getAidlHalInstanceNames(ISupplicant::descriptor)),
        android::PrintInstanceNameToString);

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    ProcessState::self()->setThreadPoolMaxThreadCount(1);
    ProcessState::self()->startThreadPool();
    return RUN_ALL_TESTS();
}
