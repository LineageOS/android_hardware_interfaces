/*
 * Copyright 2024 The Android Open Source Project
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

#include "bluetooth_channel_sounding_algorithm.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include "aidl/android/hardware/bluetooth/ranging/ChannelSoudingRawData.h"
#include "aidl/android/hardware/bluetooth/ranging/ChannelSoundingProcedureData.h"
#include "aidl/android/hardware/bluetooth/ranging/Config.h"
#include "aidl/android/hardware/bluetooth/ranging/ModeData.h"
#include "aidl/android/hardware/bluetooth/ranging/ModeTwoData.h"
#include "aidl/android/hardware/bluetooth/ranging/ModeType.h"
#include "aidl/android/hardware/bluetooth/ranging/PctIQSample.h"
#include "aidl/android/hardware/bluetooth/ranging/ProcedureEnableConfig.h"
#include "aidl/android/hardware/bluetooth/ranging/SubeventResultData.h"

namespace aidl::android::hardware::bluetooth::ranging {

class ChannelSoundingAlgorithmTest : public ::testing::Test {
  protected:
    void SetUp() override { algo_ = std::make_unique<ChannelSoundingAlgorithm>(); }

    std::unique_ptr<ChannelSoundingAlgorithm> algo_;
};

TEST_F(ChannelSoundingAlgorithmTest, TestInitAndReset) {
    ASSERT_NE(algo_, nullptr);
    algo_->ResetVariables();
    EXPECT_DOUBLE_EQ(algo_->GetConfidenceLevel(), 0.0);
    EXPECT_DOUBLE_EQ(algo_->GetVelocity(), 0.0);
    EXPECT_DOUBLE_EQ(algo_->GetRawDistance(), 999.0);
}

TEST_F(ChannelSoundingAlgorithmTest, TestConfigUpdate) {
    Config config;
    config.tFcsTimeUs = 15;
    config.tPmTimeUs = 20;
    config.tIp1TimeUs = 10;
    config.tIp2TimeUs = 10;
    config.tSwTimeUsSupportedByLocal = 4;
    config.tSwTimeUsSupportedByRemote = 4;
    algo_->UpdateChannelSoundingConfig(config);

    ProcedureEnableConfig enable_config;
    enable_config.toneAntennaConfigSelection = 1;  // 2 AP
    algo_->UpdateProcedureEnableConfig(enable_config);

    EXPECT_EQ(algo_->GetCsConfig().tFcsTimeUs, 15);
    EXPECT_EQ(algo_->GetProcedureEnableConfig().toneAntennaConfigSelection, 1);
}

TEST_F(ChannelSoundingAlgorithmTest, TestEmptyProcedureData) {
    ChannelSoundingProcedureData empty_data;
    double dist = algo_->EstimateDistance(empty_data);
    EXPECT_GE(dist, 0.0);
}

TEST_F(ChannelSoundingAlgorithmTest, TestInlinePctToggle) {
    algo_->SetInlinePCT(true);
    algo_->SetInlinePCT(false);
    EXPECT_DOUBLE_EQ(algo_->GetConfidenceLevel(), 0.0);
}

}  // namespace aidl::android::hardware::bluetooth::ranging
