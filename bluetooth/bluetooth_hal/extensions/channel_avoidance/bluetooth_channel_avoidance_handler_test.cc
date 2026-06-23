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

#include "bluetooth_hal/extensions/channel_avoidance/bluetooth_channel_avoidance_handler.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <future>
#include <memory>
#include <vector>

#include "bluetooth_hal/hal_packet.h"
#include "bluetooth_hal/hal_types.h"
#include "bluetooth_hal/hci_router_callback.h"
#include "bluetooth_hal/hci_router_client_callback.h"
#include "bluetooth_hal/test/mock/mock_hci_router.h"
#include "bluetooth_hal/test/mock/mock_hci_router_client_agent.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"

namespace bluetooth_hal::extensions::channel_avoidance {
namespace {

using ::testing::_;
using ::testing::Action;
using ::testing::DoAll;
using ::testing::ElementsAreArray;
using ::testing::NotNull;
using ::testing::Return;
using ::testing::SaveArg;
using ::testing::StrictMock;
using ::testing::Test;
using ::testing::Values;
using ::testing::WithParamInterface;

using ::bluetooth_hal::HalState;
using ::bluetooth_hal::hci::CommandOpCode;
using ::bluetooth_hal::hci::EventCode;
using ::bluetooth_hal::hci::EventResultCode;
using ::bluetooth_hal::hci::HalPacket;
using ::bluetooth_hal::hci::HciConstants;
using ::bluetooth_hal::hci::HciPacketType;
using ::bluetooth_hal::hci::HciRouterCallback;
using ::bluetooth_hal::hci::HciRouterClientCallback;
using ::bluetooth_hal::hci::MockHciRouter;
using ::bluetooth_hal::hci::MockHciRouterClientAgent;

constexpr uint16_t kTestHciChannelAvoidanceOpcode = 0x0c3f;
constexpr uint8_t kTestHciChannelAvoidanceMapSize = 10;
constexpr int kTestMaxCommandWaitTimeMs = 1000;

class TestableBluetoothChannelAvoidanceHandler : public BluetoothChannelAvoidanceHandler {
  public:
    TestableBluetoothChannelAvoidanceHandler() = default;

    HalPacket BuildSetChannelAvoidanceCommandWrapper(
            const std::array<uint8_t, kTestHciChannelAvoidanceMapSize>& channel_map) {
        return BluetoothChannelAvoidanceHandler::BuildSetChannelAvoidanceCommand(channel_map);
    }
};

class BluetoothChannelAvoidanceHandlerTest : public Test {
  protected:
    void SetUp() override {
        MockHciRouter::SetMockRouter(&mock_hci_router_);

        MockHciRouterClientAgent::SetMockAgent(&mock_hci_router_client_agent_);
        EXPECT_CALL(mock_hci_router_client_agent_, RegisterClient(NotNull()))
                .WillOnce(DoAll(SaveArg<0>(&registered_callback_on_router_), Return(true)));

        handler_ = std::make_unique<TestableBluetoothChannelAvoidanceHandler>();
        ASSERT_NE(handler_, nullptr);
        ASSERT_EQ(registered_callback_on_router_, handler_.get());
    }

    void TearDown() override {
        EXPECT_CALL(mock_hci_router_client_agent_, UnregisterClient(handler_.get()))
                .WillOnce(Return(true));
        handler_.reset();
        MockHciRouter::SetMockRouter(nullptr);
    }

    HalPacket CreateCommandCompleteEvent(uint16_t opcode, EventResultCode status) {
        std::vector<uint8_t> parameters;
        parameters.push_back(static_cast<uint8_t>(HciPacketType::kCommand));
        parameters.push_back(opcode & 0xFF);
        parameters.push_back((opcode >> 8) & 0xFF);
        parameters.push_back(static_cast<uint8_t>(status));

        std::vector<uint8_t> event_data;
        event_data.push_back(static_cast<uint8_t>(HciPacketType::kEvent));
        event_data.push_back(static_cast<uint8_t>(EventCode::kCommandComplete));
        event_data.push_back(static_cast<uint8_t>(parameters.size()));
        event_data.insert(event_data.end(), parameters.begin(), parameters.end());
        return HalPacket(event_data);
    }

    // Helper to set Bluetooth enabled/disabled state by simulating
    // HciRouterClient behavior.
    void SetBluetoothState(bool enabled) {
        if (enabled) {
            EXPECT_CALL(mock_hci_router_client_agent_, IsBluetoothChipReady())
                    .WillRepeatedly(Return(true));
            EXPECT_CALL(mock_hci_router_client_agent_, IsBluetoothEnabled())
                    .WillRepeatedly(Return(true));
            EXPECT_CALL(mock_hci_router_, GetHalState()).WillRepeatedly(Return(HalState::kRunning));

            registered_callback_on_router_->OnBluetoothChipReady();
            registered_callback_on_router_->OnBluetoothEnabled();
        } else {
            EXPECT_CALL(mock_hci_router_client_agent_, IsBluetoothChipReady())
                    .WillRepeatedly(Return(false));
            EXPECT_CALL(mock_hci_router_client_agent_, IsBluetoothEnabled())
                    .WillRepeatedly(Return(false));
            EXPECT_CALL(mock_hci_router_, GetHalState())
                    .WillRepeatedly(Return(HalState::kShutdown));

            registered_callback_on_router_->OnBluetoothDisabled();
            registered_callback_on_router_->OnBluetoothChipClosed();
        }
    }

    std::unique_ptr<TestableBluetoothChannelAvoidanceHandler> handler_;
    StrictMock<MockHciRouter> mock_hci_router_;
    MockHciRouterClientAgent mock_hci_router_client_agent_;
    HciRouterClientCallback* registered_callback_on_router_ = nullptr;

    std::array<uint8_t, kTestHciChannelAvoidanceMapSize> test_channel_map_ = {
            {0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A}};
};

TEST_F(BluetoothChannelAvoidanceHandlerTest, BuildCommandCorrectly) {
    HalPacket command = handler_->BuildSetChannelAvoidanceCommandWrapper(test_channel_map_);

    ASSERT_EQ(command.GetType(), HciPacketType::kCommand);
    ASSERT_EQ(command.size(),
              1u + HciConstants::kHciCommandPreambleSize + kTestHciChannelAvoidanceMapSize);

    uint16_t opcode = command[1] | (command[2] << 8);
    ASSERT_EQ(opcode, kTestHciChannelAvoidanceOpcode);

    uint8_t param_length = command[3];
    ASSERT_EQ(param_length, kTestHciChannelAvoidanceMapSize);

    std::vector<uint8_t> sent_map_data(command.begin() + 4, command.end());
    ASSERT_EQ(sent_map_data.size(), kTestHciChannelAvoidanceMapSize);
    EXPECT_THAT(sent_map_data, ElementsAreArray(test_channel_map_));
}

TEST_F(BluetoothChannelAvoidanceHandlerTest, SetStatusWhenBluetoothDisabledReturnsFalse) {
    SetBluetoothState(false);
    ASSERT_FALSE(handler_->SetBluetoothChannelStatus(test_channel_map_));
}

TEST_F(BluetoothChannelAvoidanceHandlerTest, SetStatusWhenSendCommandFailsReturnsFalse) {
    SetBluetoothState(true);
    EXPECT_CALL(mock_hci_router_, SendCommand(_, _)).WillOnce(Return(false));

    ASSERT_FALSE(handler_->SetBluetoothChannelStatus(test_channel_map_));
}

TEST_F(BluetoothChannelAvoidanceHandlerTest, SetStatusCommandTimeoutReturnsFalse) {
    SetBluetoothState(true);
    EXPECT_CALL(mock_hci_router_, SendCommand(_, _)).WillOnce(Return(true));

    ASSERT_FALSE(handler_->SetBluetoothChannelStatus(test_channel_map_));
}

struct SetStatusTestParams {
    EventResultCode command_complete_status;
    bool expected_return_value;
    std::string test_name_suffix;
};

// Helper Action to signal when SendCommand is called.
ACTION_P(SignalPromise, p) {
    p->set_value();
    return true;
}

class BluetoothChannelAvoidanceHandlerSetStatusTest
    : public BluetoothChannelAvoidanceHandlerTest,
      public WithParamInterface<SetStatusTestParams> {};

TEST_P(BluetoothChannelAvoidanceHandlerSetStatusTest, SetStatusAndVerify) {
    SetBluetoothState(true);
    const auto& params = GetParam();

    std::promise<void> command_sent_promise;
    std::future<void> command_sent_future = command_sent_promise.get_future();

    HalPacket expected_command_packet =
            handler_->BuildSetChannelAvoidanceCommandWrapper(test_channel_map_);

    EXPECT_CALL(mock_hci_router_, SendCommand(expected_command_packet, _))
            .WillOnce(SignalPromise(&command_sent_promise));

    auto result_future = std::async(std::launch::async, [&]() {
        return handler_->SetBluetoothChannelStatus(test_channel_map_);
    });

    ASSERT_EQ(command_sent_future.wait_for(std::chrono::milliseconds(kTestMaxCommandWaitTimeMs)),
              std::future_status::ready)
            << "SendCommand was not called or timed out waiting for it.";

    if (params.test_name_suffix != "Timeout") {
        HalPacket complete_event = CreateCommandCompleteEvent(kTestHciChannelAvoidanceOpcode,
                                                              params.command_complete_status);
        registered_callback_on_router_->OnCommandCallback(complete_event);
    }

    std::chrono::milliseconds wait_duration =
            (params.test_name_suffix == "Timeout")
                    ? std::chrono::milliseconds(kTestMaxCommandWaitTimeMs + 200)
                    : std::chrono::milliseconds(kTestMaxCommandWaitTimeMs);

    ASSERT_EQ(result_future.wait_for(wait_duration), std::future_status::ready)
            << "SetBluetoothChannelStatus did not return as expected for test case: "
            << params.test_name_suffix;
    EXPECT_EQ(result_future.get(), params.expected_return_value);
}

INSTANTIATE_TEST_SUITE_P(SetStatusCommandResults, BluetoothChannelAvoidanceHandlerSetStatusTest,
                         Values(SetStatusTestParams{EventResultCode::kSuccess, true, "Success"},
                                SetStatusTestParams{EventResultCode::kFailure, false, "Failure"},
                                SetStatusTestParams{EventResultCode::kFailure, false, "Timeout"}));

TEST_F(BluetoothChannelAvoidanceHandlerTest, ConcurrentSetStatusSerialized) {
    SetBluetoothState(true);

    std::promise<void> command_A_sent;
    std::future<void> command_A_sent_future = command_A_sent.get_future();
    std::promise<void> resume_command_A;
    std::future<void> resume_command_A_future = resume_command_A.get_future();

    std::promise<void> command_B_sent;
    std::future<void> command_B_sent_future = command_B_sent.get_future();

    std::array<uint8_t, 10> map_A = {{1, 2, 3, 4, 5, 6, 7, 8, 9, 10}};
    std::array<uint8_t, 10> map_B = {{10, 9, 8, 7, 6, 5, 4, 3, 2, 1}};

    HalPacket cmd_A = handler_->BuildSetChannelAvoidanceCommandWrapper(map_A);
    HalPacket cmd_B = handler_->BuildSetChannelAvoidanceCommandWrapper(map_B);

    // Expect Command A to be sent first.
    // We will block in the Mock's SendCommand for A until we signal it to resume,
    // to ensure Thread B has time to call SetStatus and block.
    EXPECT_CALL(mock_hci_router_, SendCommand(cmd_A, _))
            .WillOnce(::testing::Invoke([&](const HalPacket&, const auto&) {
                command_A_sent.set_value();
                resume_command_A_future.wait();  // Block here
                return true;
            }));

    // Expect Command B to be sent ONLY after Command A is done.
    EXPECT_CALL(mock_hci_router_, SendCommand(cmd_B, _))
            .WillOnce(::testing::Invoke([&](const HalPacket&, const auto&) {
                command_B_sent.set_value();
                return true;
            }));

    // Start Thread A
    auto future_A = std::async(std::launch::async,
                               [&]() { return handler_->SetBluetoothChannelStatus(map_A); });

    // Wait until Thread A has entered SendCommand and blocked
    ASSERT_EQ(command_A_sent_future.wait_for(std::chrono::milliseconds(100)),
              std::future_status::ready);

    // Start Thread B concurrently. It should block because Thread A is active.
    auto future_B = std::async(std::launch::async,
                               [&]() { return handler_->SetBluetoothChannelStatus(map_B); });

    // Verify that Thread B is indeed blocked and hasn't sent Command B yet.
    ASSERT_EQ(command_B_sent_future.wait_for(std::chrono::milliseconds(50)),
              std::future_status::timeout);

    // Now resume Thread A's SendCommand.
    resume_command_A.set_value();

    // Simulate response for A.
    HalPacket resp_A =
            CreateCommandCompleteEvent(kTestHciChannelAvoidanceOpcode, EventResultCode::kSuccess);
    registered_callback_on_router_->OnCommandCallback(resp_A);

    // Thread A should now finish and return true.
    ASSERT_EQ(future_A.wait_for(std::chrono::milliseconds(100)), std::future_status::ready);
    EXPECT_TRUE(future_A.get());

    // Once Thread A finishes, Thread B should be unblocked, send Command B, and wait.
    ASSERT_EQ(command_B_sent_future.wait_for(std::chrono::milliseconds(100)),
              std::future_status::ready);

    // Simulate response for B.
    HalPacket resp_B =
            CreateCommandCompleteEvent(kTestHciChannelAvoidanceOpcode, EventResultCode::kSuccess);
    registered_callback_on_router_->OnCommandCallback(resp_B);

    // Thread B should now finish and return true.
    ASSERT_EQ(future_B.wait_for(std::chrono::milliseconds(100)), std::future_status::ready);
    EXPECT_TRUE(future_B.get());
}

TEST_F(BluetoothChannelAvoidanceHandlerTest, SetStatusTimeoutLateResponseNoCrash) {
    SetBluetoothState(true);

    std::promise<void> command_A_sent;
    std::future<void> command_A_sent_future = command_A_sent.get_future();
    std::promise<void> command_B_sent;
    std::future<void> command_B_sent_future = command_B_sent.get_future();

    std::array<uint8_t, 10> map_A = {{1, 2, 3, 4, 5, 6, 7, 8, 9, 10}};
    std::array<uint8_t, 10> map_B = {{10, 9, 8, 7, 6, 5, 4, 3, 2, 1}};

    HalPacket cmd_A = handler_->BuildSetChannelAvoidanceCommandWrapper(map_A);
    HalPacket cmd_B = handler_->BuildSetChannelAvoidanceCommandWrapper(map_B);

    // Expect Command A to be sent. We don't respond to it to trigger timeout.
    EXPECT_CALL(mock_hci_router_, SendCommand(cmd_A, _))
            .WillOnce(::testing::Invoke([&](const HalPacket&, const auto&) {
                command_A_sent.set_value();
                return true;
            }));

    // Expect Command B to be sent later.
    EXPECT_CALL(mock_hci_router_, SendCommand(cmd_B, _))
            .WillOnce(::testing::Invoke([&](const HalPacket&, const auto&) {
                command_B_sent.set_value();
                return true;
            }));

    // 1. Start Command A
    auto future_A = std::async(std::launch::async,
                               [&]() { return handler_->SetBluetoothChannelStatus(map_A); });

    // Wait for A to be sent
    ASSERT_EQ(command_A_sent_future.wait_for(std::chrono::milliseconds(100)),
              std::future_status::ready);

    // 2. Wait for Command A to time out (takes 1 second)
    ASSERT_EQ(future_A.wait_for(std::chrono::milliseconds(kTestMaxCommandWaitTimeMs + 200)),
              std::future_status::ready);
    EXPECT_FALSE(future_A.get());

    // 3. Start Command B
    auto future_B = std::async(std::launch::async,
                               [&]() { return handler_->SetBluetoothChannelStatus(map_B); });

    // Wait for B to be sent
    ASSERT_EQ(command_B_sent_future.wait_for(std::chrono::milliseconds(100)),
              std::future_status::ready);

    // 4. Simulate LATE response for A (A').
    // This will wake up B early because they are indistinguishable.
    HalPacket resp_A =
            CreateCommandCompleteEvent(kTestHciChannelAvoidanceOpcode, EventResultCode::kSuccess);
    registered_callback_on_router_->OnCommandCallback(resp_A);

    // Thread B should finish safely (no crash).
    ASSERT_EQ(future_B.wait_for(std::chrono::milliseconds(100)), std::future_status::ready);
    EXPECT_TRUE(future_B.get());

    // 5. Simulate response for B (B') arriving even later.
    // This should be safely ignored and NOT cause a double-satisfy crash.
    HalPacket resp_B =
            CreateCommandCompleteEvent(kTestHciChannelAvoidanceOpcode, EventResultCode::kSuccess);

    EXPECT_NO_FATAL_FAILURE({ registered_callback_on_router_->OnCommandCallback(resp_B); });
}

}  // namespace
}  // namespace bluetooth_hal::extensions::channel_avoidance
