/*
 * Copyright 2025 The Android Open Source Project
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

#include "bluetooth_hal/util/power/wakelock_watchdog.h"
#include "com_android_bluetooth_bluetooth_hal_flags.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <chrono>
#include <thread>

#include "bluetooth_hal/hal_types.h"
#include "bluetooth_hal/test/mock/mock_debug_central.h"
#include "bluetooth_hal/test/mock/mock_system_call_wrapper.h"

namespace bluetooth_hal::util::power {

using ::bluetooth_hal::debug::MockDebugCentral;
using ::bluetooth_hal::util::MockSystemCallWrapper;
using ::testing::_;
using ::testing::NiceMock;
using ::testing::Return;
using ::testing::StrEq;

class WakelockWatchdogTest : public ::testing::Test {
  protected:
    void SetUp() override {
        mock_system_call_wrapper_ = std::make_unique<NiceMock<MockSystemCallWrapper>>();
        MockSystemCallWrapper::SetMockWrapper(mock_system_call_wrapper_.get());
        mock_debug_central_ = std::make_unique<NiceMock<MockDebugCentral>>();
        MockDebugCentral::SetMockDebugCentral(mock_debug_central_.get());
    }

    void TearDown() override {
        // Stop all possible sources to clean up the singleton state
        WakelockWatchdog::GetWatchdog().Stop(WakeSource::kTx);
        WakelockWatchdog::GetWatchdog().Stop(WakeSource::kRx);
        WakelockWatchdog::GetWatchdog().Stop(WakeSource::kHciBusy);
        WakelockWatchdog::GetWatchdog().Stop(WakeSource::kRouterTask);
        WakelockWatchdog::GetWatchdog().Stop(WakeSource::kTransport);
        WakelockWatchdog::GetWatchdog().Stop(WakeSource::kInitialize);
        WakelockWatchdog::GetWatchdog().Stop(WakeSource::kClose);
        WakelockWatchdog::GetWatchdog().Resume();
        set_com_android_bluetooth_bluetooth_hal_flags_vnd_snoop_logger_evict_mode(false);
        MockSystemCallWrapper::SetMockWrapper(nullptr);
        MockDebugCentral::SetMockDebugCentral(nullptr);
    }

    std::unique_ptr<NiceMock<MockSystemCallWrapper>> mock_system_call_wrapper_;
    std::unique_ptr<NiceMock<MockDebugCentral>> mock_debug_central_;
};

TEST_F(WakelockWatchdogTest, StartCapturesTid) {
    pid_t test_tid = 12345;
    EXPECT_CALL(*mock_system_call_wrapper_, Gettid()).WillRepeatedly(Return(test_tid));

    WakelockWatchdog::GetWatchdog().Start(WakeSource::kTx);
    // Success if no crash and mock was called.
}

TEST_F(WakelockWatchdogTest, PauseAndResume) {
    WakelockWatchdog::GetWatchdog().Pause();
    WakelockWatchdog::GetWatchdog().Resume();
    // Success if no crash.
}

TEST_F(WakelockWatchdogTest, StopWatchdog) {
    WakelockWatchdog::GetWatchdog().Start(WakeSource::kTx);
    WakelockWatchdog::GetWatchdog().Stop(WakeSource::kTx);
    // Success if no crash.
}

TEST_F(WakelockWatchdogTest, BiteTriggersCrash) {
    pid_t test_tid = 12345;
    WakeSource test_source = WakeSource::kTx;
    std::string expected_message = "wakelock watchdog BITE due to TX timeout!";

    EXPECT_CALL(*mock_system_call_wrapper_, SetAbortMessage(StrEq(expected_message)));
    EXPECT_CALL(*mock_system_call_wrapper_, Getpid()).WillRepeatedly(Return(100));
    EXPECT_CALL(*mock_system_call_wrapper_, Getuid()).WillRepeatedly(Return(1000));
    EXPECT_CALL(*mock_system_call_wrapper_, RtTgsigqueueinfo(100, test_tid, SIGABRT, _))
            .WillOnce(Return(0));

    WakelockWatchdog::GetWatchdog().Bite(test_source, test_tid);
}

TEST_F(WakelockWatchdogTest, BiteHciBusyDoesNotSurgicalCrash) {
    pid_t test_tid = 12345;
    WakeSource test_source = WakeSource::kHciBusy;
    std::string expected_message = "wakelock watchdog BITE due to HCI timeout!";

    EXPECT_CALL(*mock_system_call_wrapper_, SetAbortMessage(StrEq(expected_message)));
    // Should NOT call RtTgsigqueueinfo
    EXPECT_CALL(*mock_system_call_wrapper_, RtTgsigqueueinfo(_, _, _, _)).Times(0);

    WakelockWatchdog::GetWatchdog().Bite(test_source, test_tid);
}

TEST_F(WakelockWatchdogTest, BiteTransportDoesNotCrash) {
    pid_t test_tid = 12345;
    WakeSource test_source = WakeSource::kTransport;

    EXPECT_CALL(*mock_system_call_wrapper_, SetAbortMessage(_)).Times(0);
    EXPECT_CALL(*mock_system_call_wrapper_, RtTgsigqueueinfo(_, _, _, _)).Times(0);

    WakelockWatchdog::GetWatchdog().Bite(test_source, test_tid);
    // Success if no crash.
}

TEST_F(WakelockWatchdogTest, BiteSnoopLoggerDoesNotCrashWhenFlagEnabled) {
    set_com_android_bluetooth_bluetooth_hal_flags_vnd_snoop_logger_evict_mode(true);
    pid_t test_tid = 12345;
    WakeSource test_source = WakeSource::kSnoopLogger;

    EXPECT_CALL(*mock_system_call_wrapper_, SetAbortMessage(_)).Times(0);
    EXPECT_CALL(*mock_system_call_wrapper_, RtTgsigqueueinfo(_, _, _, _)).Times(0);

    WakelockWatchdog::GetWatchdog().Bite(test_source, test_tid);
    // Success if no crash.
}

TEST_F(WakelockWatchdogTest, BiteSnoopLoggerCrashesWhenFlagDisabled) {
    set_com_android_bluetooth_bluetooth_hal_flags_vnd_snoop_logger_evict_mode(false);
    pid_t test_tid = 12345;
    WakeSource test_source = WakeSource::kSnoopLogger;
    std::string expected_message = "wakelock watchdog BITE due to Snoop Logger timeout!";

    EXPECT_CALL(*mock_system_call_wrapper_, SetAbortMessage(StrEq(expected_message)));
    EXPECT_CALL(*mock_system_call_wrapper_, Getpid()).WillRepeatedly(Return(100));
    EXPECT_CALL(*mock_system_call_wrapper_, Getuid()).WillRepeatedly(Return(1000));
    EXPECT_CALL(*mock_system_call_wrapper_, RtTgsigqueueinfo(100, test_tid, SIGABRT, _))
            .WillOnce(Return(0));

    WakelockWatchdog::GetWatchdog().Bite(test_source, test_tid);
}

}  // namespace bluetooth_hal::util::power
