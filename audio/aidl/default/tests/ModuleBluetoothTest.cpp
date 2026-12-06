/*
 * Copyright (C) 2025 The Android Open Source Project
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

#define LOG_TAG "ModuleBluetoothTest"

#include <android-base/logging.h>
#include <gtest/gtest.h>

#include <atomic>
#include <optional>
#include <set>

#include <ModuleConfig.h>
#include <TestUtils.h>
#include <core-impl/Configuration.h>
#include <core-impl/ModuleBluetoothBase.h>

using aidl::android::hardware::audio::core::AudioPatch;
using aidl::android::hardware::audio::core::AudioRoute;
using aidl::android::hardware::audio::core::Bluetooth;
using aidl::android::hardware::audio::core::IBluetooth;
using aidl::android::hardware::audio::core::IBluetoothA2dp;
using aidl::android::hardware::audio::core::IBluetoothLe;
using aidl::android::hardware::audio::core::IModule;
using aidl::android::hardware::audio::core::IStreamCommon;
using aidl::android::hardware::audio::core::IStreamOut;
using aidl::android::hardware::audio::core::Module;
using aidl::android::media::audio::common::AudioChannelLayout;
using aidl::android::media::audio::common::AudioDevice;
using aidl::android::media::audio::common::AudioDeviceAddress;
using aidl::android::media::audio::common::AudioDeviceDescription;
using aidl::android::media::audio::common::AudioDeviceType;
using aidl::android::media::audio::common::AudioFormatDescription;
using aidl::android::media::audio::common::AudioFormatType;
using aidl::android::media::audio::common::AudioInputFlags;
using aidl::android::media::audio::common::AudioIoFlags;
using aidl::android::media::audio::common::AudioLatencyMode;
using aidl::android::media::audio::common::AudioOutputFlags;
using aidl::android::media::audio::common::AudioPort;
using aidl::android::media::audio::common::AudioPortConfig;
using aidl::android::media::audio::common::AudioPortDeviceExt;
using aidl::android::media::audio::common::AudioPortExt;
using aidl::android::media::audio::common::AudioPortMixExt;
using aidl::android::media::audio::common::AudioProfile;
using aidl::android::media::audio::common::Boolean;
using aidl::android::media::audio::common::Int;
using aidl::android::media::audio::common::PcmType;
using android::hardware::audio::common::testing::detail::TestExecutionTracer;

using OpenInputStreamArguments =
        aidl::android::hardware::audio::core::IModule::OpenInputStreamArguments;
using OpenInputStreamReturn = aidl::android::hardware::audio::core::IModule::OpenInputStreamReturn;
using OpenOutputStreamArguments =
        aidl::android::hardware::audio::core::IModule::OpenOutputStreamArguments;
using OpenOutputStreamReturn =
        aidl::android::hardware::audio::core::IModule::OpenOutputStreamReturn;

namespace android::bluetooth::audio::aidl {

const ::aidl::android::hardware::bluetooth::audio::PcmConfiguration kDefaultMockAudioConfig = {
        .sampleRateHz = 44100,
        .channelMode = ::aidl::android::hardware::bluetooth::audio::ChannelMode::STEREO,
        .bitsPerSample = 16};

class BluetoothAudioPortMock : public BluetoothAudioPort {
  public:
    static constexpr int32_t kLatencyMs = 11;

    static std::atomic<bool> sSuspendCalled;
    static std::atomic<int> sRegisterPortCallCount;
    static ::aidl::android::hardware::bluetooth::audio::PcmConfiguration sMockAudioConfig;

    BluetoothAudioPortMock() = default;
    virtual ~BluetoothAudioPortMock() { unregisterPort(); }

    bool registerPort(const ::aidl::android::media::audio::common::AudioDeviceDescription&
                              description) override {
        sRegisterPortCallCount++;
        if (mInstances.count(description)) {
            LOG(DEBUG) << __func__ << ": Proxy for " << description << " already exists";
            return false;
        }
        mDescription = description;
        LOG(DEBUG) << __func__ << ": " << description;
        return true;
    }

    void unregisterPort() override {
        LOG(DEBUG) << __func__;
        mInstances.erase(mDescription);
    }

    bool loadAudioConfig(
            ::aidl::android::hardware::bluetooth::audio::PcmConfiguration& audio_cfg) override {
        audio_cfg = sMockAudioConfig;
        size_t intervalUs;
        getPreferredDataIntervalUs(intervalUs);
        audio_cfg.dataIntervalUs = intervalUs;
        return true;
    }

    bool standby() override { return true; }
    bool start() override { return true; }
    void stop() override {}
    bool suspend() override {
        sSuspendCalled = true;
        return true;
    }

    BluetoothStreamState getState() const override { return mState; }

    bool setState(BluetoothStreamState state) override {
        mState = state;
        return true;
    }

    bool getPresentationPosition(::aidl::android::hardware::bluetooth::audio::PresentationPosition&
                                         presentation_position) const override {
        presentation_position.remoteDeviceAudioDelayNanos = 0;
        presentation_position.transmittedOctets = 0;
        return true;
    }

    bool updateSourceMetadata(
            const ::aidl::android::hardware::audio::common::SourceMetadata& /*sourceMetadata*/)
            const override {
        return true;
    }

    bool updateSinkMetadata(
            const ::aidl::android::hardware::audio::common::SinkMetadata& /*sinkMetadata*/)
            const override {
        return true;
    }

    bool isA2dp() const override {
        return mDescription.connection ==
               ::aidl::android::media::audio::common::AudioDeviceDescription::CONNECTION_BT_A2DP;
    }
    bool isLeAudio() const override {
        return mDescription.connection ==
               ::aidl::android::media::audio::common::AudioDeviceDescription::CONNECTION_BT_LE;
    }
    bool isHfp() const override {
        return mDescription.connection ==
               ::aidl::android::media::audio::common::AudioDeviceDescription::CONNECTION_BT_SCO;
    }

    bool getPreferredDataIntervalUs(size_t& interval_us) const override {
        interval_us = kLatencyMs * 1000;
        return true;
    }

    bool getRecommendedLatencyModes(
            std::vector<::aidl::android::hardware::bluetooth::audio::LatencyMode>*) {
        return true;
    }

    std::string getSessionNameForDebug() const override { return "BluetoothAudioPortMock"; }

    void setCallbacks(const std::shared_ptr<BluetoothAudioPortCallbacks>& /*callbacks*/) override {}

    void setStreamSampleRate(uint32_t /*rate*/) override {}

  private:
    static std::set<AudioDeviceDescription> mInstances;

    AudioDeviceDescription mDescription;
    std::atomic<BluetoothStreamState> mState = BluetoothStreamState::STANDBY;
};

std::set<AudioDeviceDescription> BluetoothAudioPortMock::mInstances;
std::atomic<bool> BluetoothAudioPortMock::sSuspendCalled = false;
std::atomic<int> BluetoothAudioPortMock::sRegisterPortCallCount = 0;
::aidl::android::hardware::bluetooth::audio::PcmConfiguration
        BluetoothAudioPortMock::sMockAudioConfig = kDefaultMockAudioConfig;

}  // namespace android::bluetooth::audio::aidl

using android::bluetooth::audio::aidl::BluetoothAudioPortMock;

namespace aidl::android::hardware::audio::core {

class ModuleBluetoothMock : public ModuleBluetoothBase {
  public:
    ModuleBluetoothMock(std::unique_ptr<Configuration>&& config, bool isScoManagedByAudio = false)
        : ModuleBluetoothBase(std::move(config), isScoManagedByAudio) {}

    using ModuleBluetoothBase::connectExternalDevice;
    using ModuleBluetoothBase::getBluetooth;
    using ModuleBluetoothBase::getBluetoothA2dp;
    using ModuleBluetoothBase::getBluetoothLe;
    using ModuleBluetoothBase::getNominalLatencyMs;
    using ModuleBluetoothBase::openInputStream;
    using ModuleBluetoothBase::openOutputStream;
    using ModuleBluetoothBase::resetAudioPatch;
    using ModuleBluetoothBase::setAudioPatch;
    using ModuleBluetoothBase::setAudioPortConfig;
    using ModuleBluetoothBase::setModuleDebug;

  protected:
    std::shared_ptr<::android::bluetooth::audio::aidl::BluetoothAudioPort> createProxyInstance(
            bool /*isInput*/) override {
        return std::make_shared<BluetoothAudioPortMock>();
    }
};

}  // namespace aidl::android::hardware::audio::core

using aidl::android::hardware::audio::core::ModuleBluetoothMock;

class ModuleBluetoothTest : public ::testing::Test {
  protected:
    void SetUp() override {
        BluetoothAudioPortMock::sRegisterPortCallCount = 0;
        auto config = ::aidl::android::hardware::audio::core::internal::getConfiguration(
                Module::Type::BLUETOOTH);
        module = ndk::SharedRefBase::make<ModuleBluetoothMock>(std::move(config));
        moduleConfig = std::make_unique<ModuleConfig>(module.get());
        ASSERT_EQ(EX_NONE, moduleConfig->getStatus().getExceptionCode())
                << "ModuleConfig init error: " << moduleConfig->getError();
    }

    void TearDown() override {
        BluetoothAudioPortMock::sRegisterPortCallCount = 0;
        BluetoothAudioPortMock::sMockAudioConfig =
                android::bluetooth::audio::aidl::kDefaultMockAudioConfig;
    }

    void connectExternalDevice(const AudioPort& templatePort, AudioPort* connectedPort) {
        // Create a unique address to ensure a new connection
        AudioPort portWithAddress = templatePort;
        portWithAddress.ext.template get<AudioPortExt::Tag::device>().device.address =
                AudioDeviceAddress::make<AudioDeviceAddress::mac>(
                        std::vector<uint8_t>{1, 2, 3, 4, 5, 6});

        ASSERT_IS_OK(module->connectExternalDevice(portWithAddress, connectedPort));
        ASSERT_IS_OK(moduleConfig->onExternalDeviceConnected(module.get(), *connectedPort));
    }

    template <typename Stream>
    void closeStream(std::shared_ptr<Stream>& stream) {
        std::shared_ptr<IStreamCommon> common;
        ASSERT_IS_OK(stream->getStreamCommon(&common));
        ASSERT_IS_OK(common->prepareToClose());
        ASSERT_IS_OK(common->close());
    }

    void configureAndOpenStream(const AudioPort& connectedPort,
                                std::shared_ptr<IStreamOut>* stream) {
        auto devicePortConfig = moduleConfig->getSingleConfigForDevicePort(connectedPort);
        AudioPortConfig appliedDeviceConfig;
        bool applied = false;
        ASSERT_IS_OK(module->setAudioPortConfig(devicePortConfig, &appliedDeviceConfig, &applied));
        ASSERT_TRUE(applied);

        auto mixPorts = moduleConfig->getRoutableMixPortsForDevicePort(connectedPort,
                                                                       true /*connectedOnly*/);
        ASSERT_FALSE(mixPorts.empty()) << "No routable mix ports found";
        auto mixPort = mixPorts[0];
        auto mixPortConfig = moduleConfig->getSingleConfigForMixPort(false /*isInput*/, mixPort);
        ASSERT_TRUE(mixPortConfig.has_value());
        const int mixPortHandle = 42;
        mixPortConfig->ext.get<AudioPortExt::mix>().handle = mixPortHandle;
        AudioPortConfig appliedMixConfig;
        ASSERT_IS_OK(module->setAudioPortConfig(*mixPortConfig, &appliedMixConfig, &applied));
        ASSERT_TRUE(applied);

        AudioPatch patch;
        patch.sourcePortConfigIds = {appliedMixConfig.id};
        patch.sinkPortConfigIds = {appliedDeviceConfig.id};
        AudioPatch appliedPatch;
        ASSERT_IS_OK(module->setAudioPatch(patch, &appliedPatch));

        OpenOutputStreamArguments args;
        args.portConfigId = appliedMixConfig.id;
        args.bufferSizeFrames = 1024;
        OpenOutputStreamReturn ret;
        ASSERT_IS_OK(module->openOutputStream(args, &ret));
        ASSERT_NE(nullptr, ret.stream);
        *stream = ret.stream;
    }

    void runHfpScoManagedByAudioScenario(bool isScoManagedByAudio, bool expectSuspend);
    void runA2dpManagedByAudioScenario(bool isScoManagedByAudio, bool expectSuspend);
    void runLeAudioManagedByAudioScenario(bool isScoManagedByAudio, bool expectSuspend);

    std::shared_ptr<ModuleBluetoothMock> module;
    std::unique_ptr<ModuleConfig> moduleConfig;
};

TEST_F(ModuleBluetoothTest, CreateOutputStream) {
    // 1. Find a Bluetooth Output Device Port (e.g. Out Headset)
    auto ports = moduleConfig->getExternalDevicePorts();
    auto portIt = std::find_if(ports.begin(), ports.end(), [](const auto& p) {
        return p.ext.template get<AudioPortExt::Tag::device>().device.type.type ==
               AudioDeviceType::OUT_HEADSET;
    });
    ASSERT_NE(portIt, ports.end()) << "No OUT_HEADSET port found";

    // 2. Connect External Device
    AudioPort connectedPort;
    ASSERT_NO_FATAL_FAILURE(connectExternalDevice(*portIt, &connectedPort));

    // 3. Configure Device Port
    auto devicePortConfig = moduleConfig->getSingleConfigForDevicePort(connectedPort);
    AudioPortConfig appliedDeviceConfig;
    bool applied = false;
    ASSERT_IS_OK(module->setAudioPortConfig(devicePortConfig, &appliedDeviceConfig, &applied));
    ASSERT_TRUE(applied);

    // 4. Find and Configure Mix Port (Output)
    auto mixPorts =
            moduleConfig->getRoutableMixPortsForDevicePort(connectedPort, true /*connectedOnly*/);
    ASSERT_FALSE(mixPorts.empty()) << "No routable mix ports found";
    auto mixPort = mixPorts[0];
    auto mixPortConfig = moduleConfig->getSingleConfigForMixPort(false /*isInput*/, mixPort);
    ASSERT_TRUE(mixPortConfig.has_value());
    const int mixPortHandle = 42;
    mixPortConfig->ext.get<AudioPortExt::mix>().handle = mixPortHandle;
    AudioPortConfig appliedMixConfig;
    ASSERT_IS_OK(module->setAudioPortConfig(*mixPortConfig, &appliedMixConfig, &applied));
    ASSERT_TRUE(applied);

    // 5. Create Patch
    AudioPatch patch;
    patch.sourcePortConfigIds = {appliedMixConfig.id};
    patch.sinkPortConfigIds = {appliedDeviceConfig.id};
    AudioPatch appliedPatch;
    ASSERT_IS_OK(module->setAudioPatch(patch, &appliedPatch));

    // 6. Open Stream
    OpenOutputStreamArguments args;
    args.portConfigId = appliedMixConfig.id;
    args.bufferSizeFrames = 1024;
    OpenOutputStreamReturn ret;
    ASSERT_IS_OK(module->openOutputStream(args, &ret));
    ASSERT_NE(nullptr, ret.stream);

    // 7. Critical check: getRecommendedLatencyModes must complete successfully because
    //    the mock proxy always returns `true`, thus a failure can only occur if the stream
    //    have not received a proxy.
    std::vector<AudioLatencyMode> modes;
    ASSERT_IS_OK(ret.stream->getRecommendedLatencyModes(&modes));
}

// See b/463287369.
TEST_F(ModuleBluetoothTest, ReproduceConfigReuseIssue) {
    // 1. Find a Bluetooth Output Device Port
    auto ports = moduleConfig->getExternalDevicePorts();
    auto portIt = std::find_if(ports.begin(), ports.end(), [](const auto& p) {
        return p.ext.template get<AudioPortExt::Tag::device>().device.type.type ==
               AudioDeviceType::OUT_HEADSET;
    });
    ASSERT_NE(portIt, ports.end()) << "No OUT_HEADSET port found";

    // 2. Connect External Device
    AudioPort connectedPort;
    ASSERT_NO_FATAL_FAILURE(connectExternalDevice(*portIt, &connectedPort));

    // 3. Configure Device Port (Initial Creation)
    auto devicePortConfig = moduleConfig->getSingleConfigForDevicePort(connectedPort);
    AudioPortConfig appliedDeviceConfig;
    bool applied = false;
    ASSERT_IS_OK(module->setAudioPortConfig(devicePortConfig, &appliedDeviceConfig, &applied));
    ASSERT_TRUE(applied);
    int32_t originalConfigId = appliedDeviceConfig.id;

    // 4. Configure Mix Port
    auto mixPorts = moduleConfig->getRoutableMixPortsForDevicePort(connectedPort, true);
    ASSERT_FALSE(mixPorts.empty());
    auto mixPort = mixPorts[0];
    auto mixPortConfig = moduleConfig->getSingleConfigForMixPort(false, mixPort);
    ASSERT_TRUE(mixPortConfig.has_value());
    const int mixPortHandle = 42;
    mixPortConfig->ext.get<AudioPortExt::mix>().handle = mixPortHandle;
    AudioPortConfig appliedMixConfig;
    ASSERT_IS_OK(module->setAudioPortConfig(*mixPortConfig, &appliedMixConfig, &applied));
    ASSERT_TRUE(applied);

    // 5. Create Patch (Simulate Stream 1)
    AudioPatch patch;
    patch.sourcePortConfigIds = {appliedMixConfig.id};
    patch.sinkPortConfigIds = {appliedDeviceConfig.id};
    AudioPatch appliedPatch;
    ASSERT_IS_OK(module->setAudioPatch(patch, &appliedPatch));

    // 6. Open Stream 1 (This consumes the Bluetooth Proxy)
    OpenOutputStreamArguments args;
    args.portConfigId = appliedMixConfig.id;
    args.bufferSizeFrames = 1024;
    std::shared_ptr<IStreamOut> stream1;
    {
        OpenOutputStreamReturn ret;
        ASSERT_IS_OK(module->openOutputStream(args, &ret));
        ASSERT_NE(nullptr, ret.stream);
        stream1 = ret.stream;
    }

    // 7. Close Stream 1 and Release Patch (This destroys the Bluetooth Proxy)
    closeStream(stream1);
    stream1.reset();
    ASSERT_IS_OK(module->resetAudioPatch(appliedPatch.id));

    // 8. REUSE: Try to configure the device port again using the SAME ID
    // This is the critical step. We re-send the previously applied config.
    // The module should find the existing config and reuse it.
    AudioPortConfig reuseConfig = appliedDeviceConfig;
    AudioPortConfig reusedResult;
    ASSERT_IS_OK(module->setAudioPortConfig(reuseConfig, &reusedResult, &applied));
    ASSERT_TRUE(applied);
    ASSERT_EQ(originalConfigId, reusedResult.id);

    // 9. Create New Patch (Simulate Stream 2)
    // This calls checkAudioPatchEndpointsMatch. If proxy is missing, it returns OK but
    // doesn't update connections map.
    AudioPatch newPatch = patch;
    AudioPatch newAppliedPatch;
    ASSERT_IS_OK(module->setAudioPatch(newPatch, &newAppliedPatch));

    // 10. Open Stream 2
    // This calls fetchAndCheckProxy. Fails to find connection/proxy. Creates stream with null
    // proxy.
    OpenOutputStreamReturn ret2;
    ASSERT_IS_OK(module->openOutputStream(args, &ret2));

    // 11. ASSERT FAILURE: Try to use the stream.
    // getRecommendedLatencyModes checks for the proxy and returns EX_ILLEGAL_STATE if missing.
    std::vector<AudioLatencyMode> modes;
    ASSERT_IS_OK(ret2.stream->getRecommendedLatencyModes(&modes));
}

TEST_F(ModuleBluetoothTest, SuspendOnPatchReset) {
    // 1. Find a Bluetooth Output Device Port
    auto ports = moduleConfig->getExternalDevicePorts();
    auto portIt = std::find_if(ports.begin(), ports.end(), [](const auto& p) {
        return p.ext.template get<AudioPortExt::Tag::device>().device.type.type ==
               AudioDeviceType::OUT_HEADSET;
    });
    ASSERT_NE(portIt, ports.end()) << "No OUT_HEADSET port found";

    // 2. Connect External Device
    AudioPort connectedPort;
    ASSERT_NO_FATAL_FAILURE(connectExternalDevice(*portIt, &connectedPort));

    // 3. Configure Device Port
    auto devicePortConfig = moduleConfig->getSingleConfigForDevicePort(connectedPort);
    AudioPortConfig appliedDeviceConfig;
    bool applied = false;
    ASSERT_IS_OK(module->setAudioPortConfig(devicePortConfig, &appliedDeviceConfig, &applied));
    ASSERT_TRUE(applied);

    // 4. Configure Mix Port
    auto mixPorts = moduleConfig->getRoutableMixPortsForDevicePort(connectedPort, true);
    ASSERT_FALSE(mixPorts.empty());
    auto mixPort = mixPorts[0];
    auto mixPortConfig = moduleConfig->getSingleConfigForMixPort(false, mixPort);
    ASSERT_TRUE(mixPortConfig.has_value());
    mixPortConfig->ext.get<AudioPortExt::mix>().handle = 42;
    AudioPortConfig appliedMixConfig;
    ASSERT_IS_OK(module->setAudioPortConfig(*mixPortConfig, &appliedMixConfig, &applied));
    ASSERT_TRUE(applied);

    // 5. Create Patch
    AudioPatch patch;
    patch.sourcePortConfigIds = {appliedMixConfig.id};
    patch.sinkPortConfigIds = {appliedDeviceConfig.id};
    AudioPatch appliedPatch;
    ASSERT_IS_OK(module->setAudioPatch(patch, &appliedPatch));

    // 6. Open Stream
    OpenOutputStreamArguments args;
    args.portConfigId = appliedMixConfig.id;
    args.bufferSizeFrames = 1024;
    OpenOutputStreamReturn ret;
    ASSERT_IS_OK(module->openOutputStream(args, &ret));
    ASSERT_NE(nullptr, ret.stream);

    // Clear the tracking flag before the critical operation
    BluetoothAudioPortMock::sSuspendCalled = false;

    // 7. Reset Patch (Stream is disconnected from device)
    ASSERT_IS_OK(module->resetAudioPatch(appliedPatch.id));

    // 8. Verify suspend was called
    EXPECT_TRUE(BluetoothAudioPortMock::sSuspendCalled)
            << "StreamBluetooth did not call BluetoothAudioPort::suspend upon patch reset.";

    // Cleanup
    closeStream(ret.stream);
}

TEST_F(ModuleBluetoothTest, GetNominalLatency) {
    // 1. Connect a Bluetooth device
    auto ports = moduleConfig->getExternalDevicePorts();
    auto portIt = std::find_if(ports.begin(), ports.end(), [](const auto& p) {
        return p.ext.template get<AudioPortExt::Tag::device>().device.type.type ==
               AudioDeviceType::OUT_HEADSET;
    });
    AudioPort connectedPort;
    ASSERT_NO_FATAL_FAILURE(connectExternalDevice(*portIt, &connectedPort));

    // 2. Configure Device and Mix Ports
    auto devicePortConfig = moduleConfig->getSingleConfigForDevicePort(connectedPort);
    AudioPortConfig appliedDeviceConfig;
    bool applied = false;
    ASSERT_IS_OK(module->setAudioPortConfig(devicePortConfig, &appliedDeviceConfig, &applied));
    auto mixPorts = moduleConfig->getRoutableMixPortsForDevicePort(connectedPort, true);
    auto mixPortConfig = moduleConfig->getSingleConfigForMixPort(false, mixPorts[0]);
    const int mixPortHandle = 1669;
    mixPortConfig->ext.get<AudioPortExt::mix>().handle = mixPortHandle;
    AudioPortConfig appliedMixConfig;
    ASSERT_IS_OK(module->setAudioPortConfig(*mixPortConfig, &appliedMixConfig, &applied));

    // 3. Set Audio Patch
    AudioPatch patch;
    patch.sourcePortConfigIds = {appliedMixConfig.id};
    patch.sinkPortConfigIds = {appliedDeviceConfig.id};
    AudioPatch appliedPatch;
    ASSERT_IS_OK(module->setAudioPatch(patch, &appliedPatch));
    // Verify patch created a valid buffer requirement
    ASSERT_GT(appliedPatch.minimumStreamBufferSizeFrames, 0);

    // 4. Check validity of getNominalLatencyMs before opening a stream
    int32_t actualLatencyMs = module->getNominalLatencyMs(appliedMixConfig);
    EXPECT_EQ(actualLatencyMs, BluetoothAudioPortMock::kLatencyMs);

    // 5. Open a stream with a large buffer (200 ms)
    ASSERT_TRUE(appliedMixConfig.sampleRate.has_value());
    const int32_t kLargeBufferSizeFrames = (200 * appliedMixConfig.sampleRate->value) / 1000;
    OpenOutputStreamArguments args;
    args.portConfigId = appliedMixConfig.id;
    args.bufferSizeFrames = kLargeBufferSizeFrames;
    OpenOutputStreamReturn ret;
    ASSERT_IS_OK(module->openOutputStream(args, &ret));

    // 6. Check validity of getNominalLatencyMs after opening a stream
    actualLatencyMs = module->getNominalLatencyMs(appliedMixConfig);
    EXPECT_EQ(actualLatencyMs, BluetoothAudioPortMock::kLatencyMs);
}

TEST_F(ModuleBluetoothTest, PopulateConnectedDevicePort_24000Hz) {
    // Verifies that when the Bluetooth stack supports 24000 Hz,
    // the HAL exposes 16000 Hz and 48000 Hz as supported sample rates.
    BluetoothAudioPortMock::sMockAudioConfig.sampleRateHz = 24000;

    // 1. Find a Bluetooth Output Device Port
    auto ports = moduleConfig->getExternalDevicePorts();
    auto portIt = std::find_if(ports.begin(), ports.end(), [](const auto& p) {
        return p.ext.template get<AudioPortExt::Tag::device>().device.type.type ==
               AudioDeviceType::OUT_HEADSET;
    });
    ASSERT_NE(portIt, ports.end()) << "No OUT_HEADSET port found";

    // 2. Connect External Device
    AudioPort connectedPort;
    ASSERT_NO_FATAL_FAILURE(connectExternalDevice(*portIt, &connectedPort));

    // 3. Verify sample rates include 24000, 16000, and 48000
    ASSERT_FALSE(connectedPort.profiles.empty());
    const auto& sampleRates = connectedPort.profiles[0].sampleRates;

    EXPECT_NE(std::find(sampleRates.begin(), sampleRates.end(), 24000), sampleRates.end())
            << "24000 Hz should be present";
    EXPECT_NE(std::find(sampleRates.begin(), sampleRates.end(), 16000), sampleRates.end())
            << "16000 Hz should be present when 24000 Hz is supported";
    EXPECT_NE(std::find(sampleRates.begin(), sampleRates.end(), 48000), sampleRates.end())
            << "48000 Hz should be present when 24000 Hz is supported";
}

TEST_F(ModuleBluetoothTest, PopulateConnectedDevicePort_16000Hz) {
    // Verifies that when the Bluetooth stack supports 16000 Hz,
    // the HAL exposes 32000 Hz and 48000 Hz as supported sample rates.
    BluetoothAudioPortMock::sMockAudioConfig.sampleRateHz = 16000;

    auto ports = moduleConfig->getExternalDevicePorts();
    auto portIt = std::find_if(ports.begin(), ports.end(), [](const auto& p) {
        return p.ext.template get<AudioPortExt::Tag::device>().device.type.type ==
               AudioDeviceType::OUT_HEADSET;
    });
    ASSERT_NE(portIt, ports.end()) << "No OUT_HEADSET port found";

    AudioPort connectedPort;
    ASSERT_NO_FATAL_FAILURE(connectExternalDevice(*portIt, &connectedPort));

    ASSERT_FALSE(connectedPort.profiles.empty());
    const auto& sampleRates = connectedPort.profiles[0].sampleRates;

    EXPECT_NE(std::find(sampleRates.begin(), sampleRates.end(), 16000), sampleRates.end())
            << "16000 Hz should be present";
    EXPECT_NE(std::find(sampleRates.begin(), sampleRates.end(), 32000), sampleRates.end())
            << "32000 Hz should be present when 16000 Hz is supported";
    EXPECT_NE(std::find(sampleRates.begin(), sampleRates.end(), 48000), sampleRates.end())
            << "48000 Hz should be present when 16000 Hz is supported";
}

TEST_F(ModuleBluetoothTest, PopulateConnectedDevicePort_8000Hz) {
    // Verifies that when the Bluetooth stack supports 8000 Hz,
    // the HAL exposes 32000 Hz and 48000 Hz as supported sample rates.
    BluetoothAudioPortMock::sMockAudioConfig.sampleRateHz = 8000;

    auto ports = moduleConfig->getExternalDevicePorts();
    auto portIt = std::find_if(ports.begin(), ports.end(), [](const auto& p) {
        return p.ext.template get<AudioPortExt::Tag::device>().device.type.type ==
               AudioDeviceType::OUT_HEADSET;
    });
    ASSERT_NE(portIt, ports.end()) << "No OUT_HEADSET port found";

    AudioPort connectedPort;
    ASSERT_NO_FATAL_FAILURE(connectExternalDevice(*portIt, &connectedPort));

    ASSERT_FALSE(connectedPort.profiles.empty());
    const auto& sampleRates = connectedPort.profiles[0].sampleRates;

    EXPECT_NE(std::find(sampleRates.begin(), sampleRates.end(), 8000), sampleRates.end())
            << "8000 Hz should be present";
    EXPECT_NE(std::find(sampleRates.begin(), sampleRates.end(), 32000), sampleRates.end())
            << "32000 Hz should be present when 8000 Hz is supported";
    EXPECT_NE(std::find(sampleRates.begin(), sampleRates.end(), 48000), sampleRates.end())
            << "48000 Hz should be present when 8000 Hz is supported";
}

void ModuleBluetoothTest::runHfpScoManagedByAudioScenario(bool isScoManagedByAudio,
                                                          bool expectSuspend) {
    BluetoothAudioPortMock::sMockAudioConfig.sampleRateHz = 16000;
    BluetoothAudioPortMock::sMockAudioConfig.channelMode =
            ::aidl::android::hardware::bluetooth::audio::ChannelMode::MONO;
    BluetoothAudioPortMock::sMockAudioConfig.bitsPerSample = 16;

    auto config = ::aidl::android::hardware::audio::core::internal::getBluetoothConfiguration(
            true /*enableExtraPorts*/);
    module = ndk::SharedRefBase::make<ModuleBluetoothMock>(std::move(config), isScoManagedByAudio);
    moduleConfig = std::make_unique<ModuleConfig>(module.get());
    ASSERT_EQ(EX_NONE, moduleConfig->getStatus().getExceptionCode());

    // Find HFP SCO Device Port
    auto ports = moduleConfig->getExternalDevicePorts();
    auto portIt = std::find_if(ports.begin(), ports.end(), [](const auto& p) {
        return p.ext.template get<AudioPortExt::Tag::device>().device.type.connection ==
               AudioDeviceDescription::CONNECTION_BT_SCO;
    });
    ASSERT_NE(portIt, ports.end()) << "HFP SCO device port not found in configuration";

    AudioPort connectedPort;
    ASSERT_NO_FATAL_FAILURE(connectExternalDevice(*portIt, &connectedPort));

    std::shared_ptr<IStreamOut> stream;
    ASSERT_NO_FATAL_FAILURE(configureAndOpenStream(connectedPort, &stream));

    // Get IBluetooth HFP instance
    std::shared_ptr<IBluetooth> btHfp;
    ASSERT_IS_OK(module->getBluetooth(&btHfp));
    ASSERT_NE(nullptr, btHfp);

    BluetoothAudioPortMock::sSuspendCalled = false;

    // Trigger parameter update by disabling SCO in HFP profile
    Bluetooth::ScoConfig scoConfig;
    scoConfig.isEnabled = Boolean{false};
    Bluetooth::ScoConfig updatedScoConfig;
    ASSERT_IS_OK(btHfp->setScoConfig(scoConfig, &updatedScoConfig));

    if (expectSuspend) {
        EXPECT_TRUE(BluetoothAudioPortMock::sSuspendCalled)
                << "Proxy suspend NOT called when isScoManagedByAudio is false";
    } else {
        EXPECT_FALSE(BluetoothAudioPortMock::sSuspendCalled)
                << "Proxy suspend called when isScoManagedByAudio is true";
    }

    closeStream(stream);
}

void ModuleBluetoothTest::runA2dpManagedByAudioScenario(bool isScoManagedByAudio,
                                                        bool expectSuspend) {
    auto config = ::aidl::android::hardware::audio::core::internal::getBluetoothConfiguration(
            false /*enableExtraPorts*/);
    module = ndk::SharedRefBase::make<ModuleBluetoothMock>(std::move(config), isScoManagedByAudio);
    moduleConfig = std::make_unique<ModuleConfig>(module.get());
    ASSERT_EQ(EX_NONE, moduleConfig->getStatus().getExceptionCode());

    // Find A2DP Device Port (OUT_DEVICE with CONNECTION_BT_A2DP)
    auto ports = moduleConfig->getExternalDevicePorts();
    auto portIt = std::find_if(ports.begin(), ports.end(), [](const auto& p) {
        const auto& deviceExt = p.ext.template get<AudioPortExt::Tag::device>();
        return deviceExt.device.type.type == AudioDeviceType::OUT_DEVICE &&
               deviceExt.device.type.connection == AudioDeviceDescription::CONNECTION_BT_A2DP;
    });
    ASSERT_NE(portIt, ports.end()) << "No A2DP OUT_DEVICE port found";

    AudioPort connectedPort;
    ASSERT_NO_FATAL_FAILURE(connectExternalDevice(*portIt, &connectedPort));

    std::shared_ptr<IStreamOut> stream;
    ASSERT_NO_FATAL_FAILURE(configureAndOpenStream(connectedPort, &stream));

    // Get IBluetoothA2dp instance
    std::shared_ptr<IBluetoothA2dp> btA2dp;
    ASSERT_IS_OK(module->getBluetoothA2dp(&btA2dp));
    ASSERT_NE(nullptr, btA2dp);

    BluetoothAudioPortMock::sSuspendCalled = false;

    // Trigger parameter update by disabling A2DP
    ASSERT_IS_OK(btA2dp->setEnabled(false));

    if (expectSuspend) {
        EXPECT_TRUE(BluetoothAudioPortMock::sSuspendCalled)
                << "Proxy suspend NOT called when isScoManagedByAudio is false";
    } else {
        EXPECT_FALSE(BluetoothAudioPortMock::sSuspendCalled)
                << "Proxy suspend called when isScoManagedByAudio is true";
    }

    closeStream(stream);
}

void ModuleBluetoothTest::runLeAudioManagedByAudioScenario(bool isScoManagedByAudio,
                                                           bool expectSuspend) {
    auto config = ::aidl::android::hardware::audio::core::internal::getBluetoothConfiguration(
            false /*enableExtraPorts*/);
    module = ndk::SharedRefBase::make<ModuleBluetoothMock>(std::move(config), isScoManagedByAudio);
    moduleConfig = std::make_unique<ModuleConfig>(module.get());
    ASSERT_EQ(EX_NONE, moduleConfig->getStatus().getExceptionCode());

    // Find LE Device Port (OUT_HEADSET with CONNECTION_BT_LE)
    auto ports = moduleConfig->getExternalDevicePorts();
    auto portIt = std::find_if(ports.begin(), ports.end(), [](const auto& p) {
        const auto& deviceExt = p.ext.template get<AudioPortExt::Tag::device>();
        return deviceExt.device.type.type == AudioDeviceType::OUT_HEADSET &&
               deviceExt.device.type.connection == AudioDeviceDescription::CONNECTION_BT_LE;
    });
    ASSERT_NE(portIt, ports.end()) << "No LE OUT_HEADSET port found";

    AudioPort connectedPort;
    ASSERT_NO_FATAL_FAILURE(connectExternalDevice(*portIt, &connectedPort));

    std::shared_ptr<IStreamOut> stream;
    ASSERT_NO_FATAL_FAILURE(configureAndOpenStream(connectedPort, &stream));

    // Get IBluetoothLe instance
    std::shared_ptr<IBluetoothLe> btLe;
    ASSERT_IS_OK(module->getBluetoothLe(&btLe));
    ASSERT_NE(nullptr, btLe);

    BluetoothAudioPortMock::sSuspendCalled = false;

    // Trigger parameter update by disabling LE Audio
    ASSERT_IS_OK(btLe->setEnabled(false));

    if (expectSuspend) {
        EXPECT_TRUE(BluetoothAudioPortMock::sSuspendCalled)
                << "Proxy suspend NOT called when isScoManagedByAudio is false";
    } else {
        EXPECT_FALSE(BluetoothAudioPortMock::sSuspendCalled)
                << "Proxy suspend called when isScoManagedByAudio is true";
    }

    closeStream(stream);
}

TEST_F(ModuleBluetoothTest, HfpScoNotManagedByAudio) {
    ASSERT_NO_FATAL_FAILURE(
            runHfpScoManagedByAudioScenario(false /*isScoManagedByAudio*/, true /*expectSuspend*/));
}

TEST_F(ModuleBluetoothTest, HfpScoManagedByAudio) {
    ASSERT_NO_FATAL_FAILURE(
            runHfpScoManagedByAudioScenario(true /*isScoManagedByAudio*/, false /*expectSuspend*/));
}

TEST_F(ModuleBluetoothTest, A2dpNotManagedByAudio) {
    ASSERT_NO_FATAL_FAILURE(
            runA2dpManagedByAudioScenario(false /*isScoManagedByAudio*/, true /*expectSuspend*/));
}

TEST_F(ModuleBluetoothTest, A2dpManagedByAudio) {
    ASSERT_NO_FATAL_FAILURE(
            runA2dpManagedByAudioScenario(true /*isScoManagedByAudio*/, false /*expectSuspend*/));
}

TEST_F(ModuleBluetoothTest, LeAudioNotManagedByAudio) {
    ASSERT_NO_FATAL_FAILURE(runLeAudioManagedByAudioScenario(false /*isScoManagedByAudio*/,
                                                             true /*expectSuspend*/));
}

TEST_F(ModuleBluetoothTest, LeAudioManagedByAudio) {
    ASSERT_NO_FATAL_FAILURE(runLeAudioManagedByAudioScenario(true /*isScoManagedByAudio*/,
                                                             false /*expectSuspend*/));
}

TEST_F(ModuleBluetoothTest, SimulateDeviceConnectionsNoBtProxy) {
    ASSERT_IS_OK(module->setModuleDebug(::aidl::android::hardware::audio::core::ModuleDebug{
            .simulateDeviceConnections = true}));
    BluetoothAudioPortMock::sRegisterPortCallCount = 0;

    // 1. Connect a Bluetooth device with simulation enabled
    auto ports = moduleConfig->getExternalDevicePorts();
    auto portIt = std::find_if(ports.begin(), ports.end(), [](const auto& p) {
        return p.ext.template get<AudioPortExt::Tag::device>().device.type.type ==
               AudioDeviceType::OUT_HEADPHONE;
    });
    ASSERT_NE(portIt, ports.end()) << "No OUT_HEADPHONE port found";
    AudioPort connectedPort;
    ASSERT_NO_FATAL_FAILURE(connectExternalDevice(*portIt, &connectedPort));

    // 2. Configure Device and Mix Ports
    auto devicePortConfig = moduleConfig->getSingleConfigForDevicePort(connectedPort);
    AudioPortConfig appliedDeviceConfig;
    bool applied = false;
    ASSERT_IS_OK(module->setAudioPortConfig(devicePortConfig, &appliedDeviceConfig, &applied));

    auto mixPorts = moduleConfig->getRoutableMixPortsForDevicePort(connectedPort, true);
    ASSERT_FALSE(mixPorts.empty()) << "No routable mix ports found";
    auto mixPortConfig = moduleConfig->getSingleConfigForMixPort(false, mixPorts[0]);
    const int mixPortHandle = 1671;
    mixPortConfig->ext.get<AudioPortExt::mix>().handle = mixPortHandle;
    AudioPortConfig appliedMixConfig;
    ASSERT_IS_OK(module->setAudioPortConfig(*mixPortConfig, &appliedMixConfig, &applied));

    // 3. Set Audio Patch
    AudioPatch patch;
    patch.sourcePortConfigIds = {appliedMixConfig.id};
    patch.sinkPortConfigIds = {appliedDeviceConfig.id};
    AudioPatch appliedPatch;
    ASSERT_IS_OK(module->setAudioPatch(patch, &appliedPatch));

    // 4. Open an output stream
    OpenOutputStreamArguments args;
    args.portConfigId = appliedMixConfig.id;
    args.bufferSizeFrames = appliedPatch.minimumStreamBufferSizeFrames;
    OpenOutputStreamReturn ret;
    ASSERT_IS_OK(module->openOutputStream(args, &ret));
    ASSERT_NE(nullptr, ret.stream);

    // 5. Verify that Bluetooth proxy was never registered/contacted
    EXPECT_EQ(0, BluetoothAudioPortMock::sRegisterPortCallCount.load());
}

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    ::testing::UnitTest::GetInstance()->listeners().Append(new TestExecutionTracer());
    android::base::SetMinimumLogSeverity(::android::base::DEBUG);
    return RUN_ALL_TESTS();
}
