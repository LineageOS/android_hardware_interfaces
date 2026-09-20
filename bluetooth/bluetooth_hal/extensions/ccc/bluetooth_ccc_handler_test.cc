#include <algorithm>
#include <cstring>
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

#include "bluetooth_hal/extensions/ccc/bluetooth_ccc_handler.h"

#include <fcntl.h>
#include <chrono>
#include <cstdint>
#include <future>
#include <memory>
#include <thread>

#include "bluetooth_hal/extensions/ccc/bluetooth_ccc_handler_callback.h"
#include "bluetooth_hal/extensions/ccc/bluetooth_ccc_timesync_event.h"
#include "bluetooth_hal/extensions/ccc/bluetooth_ccc_util.h"
#include "bluetooth_hal/hal_packet.h"
#include "bluetooth_hal/hal_types.h"
#include "bluetooth_hal/test/mock/mock_android_base_wrapper.h"
#include "bluetooth_hal/test/mock/mock_hci_router.h"
#include "bluetooth_hal/test/mock/mock_hci_router_client_agent.h"
#include "bluetooth_hal/test/mock/mock_system_call_wrapper.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"

namespace bluetooth_hal::extensions::ccc {
namespace {

using ::bluetooth_hal::HalState;
using ::bluetooth_hal::hci::BluetoothAddress;
using ::bluetooth_hal::hci::HalPacket;
using ::bluetooth_hal::hci::MockHciRouter;
using ::bluetooth_hal::hci::MockHciRouterClientAgent;
using ::bluetooth_hal::hci::MonitorMode;
using ::bluetooth_hal::util::MockAndroidBaseWrapper;
using ::bluetooth_hal::util::MockSystemCallWrapper;
using ::testing::_;
using ::testing::DoAll;
using ::testing::Invoke;
using ::testing::NotNull;
using ::testing::Return;
using ::testing::SetArrayArgument;
using ::testing::Test;

class BluetoothCccHandlerTestInstance : public BluetoothCccHandler {
  public:
    void OnCommandCallback(const HalPacket& packet) override {
        BluetoothCccHandler::OnCommandCallback(packet);
    }

    void EnableBluetooth() {
        OnBluetoothChipReady();
        OnBluetoothEnabled();
        OnHalStateChanged(HalState::kRunning, HalState::kBtChipReady);
        OnPacketCallback(HalPacket({0x04, 0x0E, 0x04, 0x01, 0x03, 0x0C, 0x00}));
    }

    void DisableBluetooth() {
        OnBluetoothDisabled();
        OnBluetoothChipClosed();
    }

    void SetCccLockNodeExists(bool exists) {
        std::unique_lock<std::mutex> lock(mutex_);
        ccc_lock_node_exists_ = exists;
    }

    bool IsCccLocked() const { return ccc_locked_; }

    bool IsCccLockNodeExists() const { return ccc_lock_node_exists_; }
};

class MockCallbackVerifier : public BluetoothCccHandlerCallback {
  public:
    MockCallbackVerifier()
        : BluetoothCccHandlerCallback(BluetoothAddress({}), std::vector<CccLmpEventId>()) {}
    MOCK_METHOD(void, OnEventGenerated,
                (const CccTimestamp& timestamp, const BluetoothAddress& address,
                 CccDirection direction, CccLmpEventId lmp_event_id, uint16_t event_counter),
                (override));
    MOCK_METHOD(void, OnRegistered, (bool status), (override));
};

class MockBluetoothCccHandlerCallback : public BluetoothCccHandlerCallback {
  public:
    MockBluetoothCccHandlerCallback(BluetoothAddress& address, std::vector<CccLmpEventId> lmp_ids,
                                    std::shared_ptr<MockCallbackVerifier> verifier,
                                    AddressType address_type = AddressType::kRandom)
        : BluetoothCccHandlerCallback(address, address_type, lmp_ids), verifier_(verifier) {};

    void OnEventGenerated(const CccTimestamp& timestamp, const BluetoothAddress& address,
                          CccDirection direction, CccLmpEventId lmp_event_id,
                          uint16_t event_counter) override {
        verifier_->OnEventGenerated(timestamp, address, direction, lmp_event_id, event_counter);
    }

    void OnRegistered(bool status) override { verifier_->OnRegistered(status); }

  private:
    std::shared_ptr<MockCallbackVerifier> verifier_;
};

class BluetoothCccHandlerTest : public Test {
  protected:
    static void SetUpTestSuite() {}

    void SetUp() override {
        MockSystemCallWrapper::SetMockWrapper(&mock_system_call_wrapper_);
        ON_CALL(mock_system_call_wrapper_, Open(_, _)).WillByDefault(Return(1));
        ON_CALL(mock_system_call_wrapper_, WriteStringToFile(_, _)).WillByDefault(Return(true));

        MockAndroidBaseWrapper::SetMockWrapper(&mock_android_base_wrapper_);
        ON_CALL(mock_android_base_wrapper_, GetBoolProperty(_, _)).WillByDefault(Return(false));

        MockHciRouterClientAgent::SetMockAgent(&mock_hci_router_client_agent_);
        EXPECT_CALL(mock_hci_router_client_agent_, RegisterClient(NotNull()))
                .WillOnce(Return(true));

        MockHciRouter::SetMockRouter(&mock_hci_router_);
        ON_CALL(mock_hci_router_, Send(_)).WillByDefault(Return(true));
        ON_CALL(mock_hci_router_, SendCommand(_, _)).WillByDefault(Return(true));

        ccc_handler_ = new BluetoothCccHandlerTestInstance();
    }

    void TearDown() override {
        EXPECT_CALL(mock_hci_router_client_agent_, UnregisterClient(ccc_handler_))
                .WillOnce(Return(true));
        delete (ccc_handler_);
        MockAndroidBaseWrapper::SetMockWrapper(nullptr);
        MockSystemCallWrapper::SetMockWrapper(nullptr);
        MockHciRouterClientAgent::SetMockAgent(nullptr);
        MockHciRouter::SetMockRouter(nullptr);
    }

    void EnableBluetooth() {
        ON_CALL(mock_hci_router_, GetHalState()).WillByDefault(Return(HalState::kRunning));
        ON_CALL(mock_system_call_wrapper_, Read(_, _, _)).WillByDefault(Return(0));

        ON_CALL(mock_hci_router_client_agent_, IsBluetoothChipReady()).WillByDefault(Return(true));
        ON_CALL(mock_hci_router_client_agent_, IsBluetoothEnabled()).WillByDefault(Return(true));
        ccc_handler_->EnableBluetooth();

        ON_CALL(mock_system_call_wrapper_, Read(_, _, _))
                .WillByDefault(Invoke([&]([[maybe_unused]] int fd, void* buf, size_t count) {
                    size_t bytes_to_copy = std::min(count, sizeof(timestamp_data_));
                    std::memcpy(buf, timestamp_data_, bytes_to_copy);
                    return static_cast<int>(bytes_to_copy);
                }));
    }

    void DisableBluetooth() {
        ON_CALL(mock_hci_router_, GetHalState()).WillByDefault(Return(HalState::kBtChipReady));
        ON_CALL(mock_hci_router_client_agent_, IsBluetoothChipReady()).WillByDefault(Return(false));
        ON_CALL(mock_hci_router_client_agent_, IsBluetoothEnabled()).WillByDefault(Return(false));
        ccc_handler_->DisableBluetooth();
    }

    HalPacket GenerateTimesyncCommandCompleteEvent(bool success) {
        uint8_t status = (success ? 0x00 : 0x01);
        return HalPacket({0x04, 0x0E, 0x04, 0x01, 0x63, 0xFD, status});
    }

    BluetoothCccTimesyncEvent CreateTimesyncEvent(BluetoothAddress& address,
                                                  uint8_t toggle_count = 0x01,
                                                  uint16_t event_count = 0x5678,
                                                  AddressType address_type = AddressType::kRandom) {
        auto packet = HalPacket({
                0x04,  // HCI Event (1 byte)
                0xFF,  // Vendor event code (1 byte)
                0x17,  // Length (1 byte - 23 decimal, payload length)
                0xD0,  // Time sync sub event code (1 byte)

                address[5], address[4], address[3], address[2], address[1],
                address[0],  // Address (6 bytes)

                static_cast<uint8_t>(address_type),  // Address type
                0x00,                                // Direction (1 byte - Tx)

                // Timestamp (8 bytes - 0xAABBCCDDEEFF0011, little-endian)
                0x11, 0x00, 0xFF, 0xEE, 0xDD, 0xCC, 0xBB, 0xAA,

                0xFF,          // EventId (1 byte - EventIdConnInd)
                toggle_count,  // ToggleCount (1 byte)

                // Timesync offset (2 bytes - 0x1234, little-endian)
                0x34, 0x12,

                // Event count (2 bytes - 0x5678, little-endian)
                static_cast<uint8_t>(event_count & 0xFF),  // 0x78
                static_cast<uint8_t>(event_count >> 8)     // 0x56
        });

        return BluetoothCccTimesyncEvent(packet);
    }

    MockHciRouter mock_hci_router_;
    MockHciRouterClientAgent mock_hci_router_client_agent_;
    MockSystemCallWrapper mock_system_call_wrapper_;
    MockAndroidBaseWrapper mock_android_base_wrapper_;
    char timestamp_data_[20] = {'1', '0', '0', '0', '0', '0', '0', '0', '0', '0'};
    BluetoothCccHandlerTestInstance* ccc_handler_;
    BluetoothAddress address_ = {0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF};
    BluetoothAddress different_address_ = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
};

TEST_F(BluetoothCccHandlerTest, HandleRegisterForLmpEventsSuccess) {
    std::vector<CccLmpEventId> lmp_ids = {CccLmpEventId::kConnectInd,
                                          CccLmpEventId::kLlPhyUpdateInd};
    auto mock_callback = std::make_shared<MockCallbackVerifier>();

    EXPECT_CALL(mock_hci_router_, SendCommand(_, _)).Times(2);
    EXPECT_CALL(*mock_callback, OnRegistered(true)).Times(1);

    EXPECT_FALSE(ccc_handler_->RegisterForLmpEvents(
            std::make_unique<MockBluetoothCccHandlerCallback>(address_, lmp_ids, mock_callback)));
    EnableBluetooth();
    EXPECT_TRUE(ccc_handler_->RegisterForLmpEvents(
            std::make_unique<MockBluetoothCccHandlerCallback>(address_, lmp_ids, mock_callback)));
    ccc_handler_->OnCommandCallback(GenerateTimesyncCommandCompleteEvent(true));

    EXPECT_TRUE(ccc_handler_->UnregisterLmpEvents(address_));
    ccc_handler_->OnCommandCallback(GenerateTimesyncCommandCompleteEvent(true));
}

TEST_F(BluetoothCccHandlerTest, HandleRegisterForLmpEventsFailed) {
    std::vector<CccLmpEventId> lmp_ids = {CccLmpEventId::kConnectInd,
                                          CccLmpEventId::kLlPhyUpdateInd};
    auto mock_callback = std::make_shared<MockCallbackVerifier>();

    EXPECT_CALL(mock_hci_router_, SendCommand(_, _)).Times(1);
    EXPECT_CALL(*mock_callback, OnRegistered(false)).Times(1);

    EXPECT_FALSE(ccc_handler_->RegisterForLmpEvents(
            std::make_unique<MockBluetoothCccHandlerCallback>(address_, lmp_ids, mock_callback)));
    EnableBluetooth();
    EXPECT_TRUE(ccc_handler_->RegisterForLmpEvents(
            std::make_unique<MockBluetoothCccHandlerCallback>(address_, lmp_ids, mock_callback)));
    ccc_handler_->OnCommandCallback(GenerateTimesyncCommandCompleteEvent(false));

    // This UnregisterLmpEvents does not invoke SendCommand to the HciRouter due
    // to the failure in the command complete event for the
    // RegisterForLmpEvents.
    EXPECT_FALSE(ccc_handler_->UnregisterLmpEvents(address_));
    ccc_handler_->OnCommandCallback(GenerateTimesyncCommandCompleteEvent(false));
}

TEST_F(BluetoothCccHandlerTest, HandleRegisterForLmpEventsEmptyLmpEvent) {
    std::vector<CccLmpEventId> lmp_ids = {};
    auto mock_callback = std::make_shared<MockCallbackVerifier>();
    EnableBluetooth();
    EXPECT_FALSE(ccc_handler_->RegisterForLmpEvents(
            std::make_unique<MockBluetoothCccHandlerCallback>(address_, lmp_ids, mock_callback)));
}

TEST_F(BluetoothCccHandlerTest, HandleRegisterForLmpEventsTooManyLmpEvent) {
    std::vector<CccLmpEventId> lmp_ids = {CccLmpEventId::kConnectInd,
                                          CccLmpEventId::kLlPhyUpdateInd, CccLmpEventId::kMax};
    auto mock_callback = std::make_shared<MockCallbackVerifier>();
    EnableBluetooth();
    EXPECT_FALSE(ccc_handler_->RegisterForLmpEvents(
            std::make_unique<MockBluetoothCccHandlerCallback>(address_, lmp_ids, mock_callback)));
}

TEST_F(BluetoothCccHandlerTest, HandleUnregisterLmpEventsDefault) {
    EXPECT_FALSE(ccc_handler_->UnregisterLmpEvents(address_));
}

TEST_F(BluetoothCccHandlerTest, HandleUnregisterLmpEventsWhenBluetoothOff) {
    std::vector<CccLmpEventId> lmp_ids = {CccLmpEventId::kConnectInd,
                                          CccLmpEventId::kLlPhyUpdateInd};
    auto mock_callback = std::make_shared<MockCallbackVerifier>();

    EXPECT_CALL(mock_hci_router_, SendCommand(_, _)).Times(1);
    EXPECT_CALL(*mock_callback, OnRegistered(true)).Times(1);

    EnableBluetooth();
    EXPECT_TRUE(ccc_handler_->RegisterForLmpEvents(
            std::make_unique<MockBluetoothCccHandlerCallback>(address_, lmp_ids, mock_callback)));
    ccc_handler_->OnCommandCallback(GenerateTimesyncCommandCompleteEvent(true));

    DisableBluetooth();
    EXPECT_FALSE(ccc_handler_->UnregisterLmpEvents(address_));
}

TEST_F(BluetoothCccHandlerTest, HandleUnregisterLmpEventsBeforeCommandComplete) {
    std::vector<CccLmpEventId> lmp_ids = {CccLmpEventId::kConnectInd,
                                          CccLmpEventId::kLlPhyUpdateInd};
    auto mock_callback = std::make_shared<MockCallbackVerifier>();

    EXPECT_CALL(mock_hci_router_, SendCommand(_, _)).Times(2);
    EXPECT_CALL(*mock_callback, OnRegistered(true)).Times(1);

    EnableBluetooth();
    EXPECT_TRUE(ccc_handler_->RegisterForLmpEvents(
            std::make_unique<MockBluetoothCccHandlerCallback>(address_, lmp_ids, mock_callback)));
    std::thread event_thread([this]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        ccc_handler_->OnCommandCallback(GenerateTimesyncCommandCompleteEvent(true));
    });
    event_thread.detach();
    // The thread should be blocked in UnregisterLmpEvents until the command
    // complete event is received.
    EXPECT_TRUE(ccc_handler_->UnregisterLmpEvents(address_));
}

TEST_F(BluetoothCccHandlerTest, HandleMonitoringTimeSyncEvent) {
    std::vector<CccLmpEventId> lmp_ids = {CccLmpEventId::kConnectInd,
                                          CccLmpEventId::kLlPhyUpdateInd};
    auto mock_callback = std::make_shared<MockCallbackVerifier>();
    auto timesync_event = CreateTimesyncEvent(address_);

    // One additional system wrapper invoke for Enabling BT
    EXPECT_CALL(mock_system_call_wrapper_, Open(_, _)).Times(1).WillRepeatedly(Return(1));
    EXPECT_CALL(mock_system_call_wrapper_, Read(_, _, _)).Times(1);
    EXPECT_CALL(mock_system_call_wrapper_, Close(_)).Times(1);
    EXPECT_CALL(mock_hci_router_, SendCommand(_, _)).Times(2);
    EXPECT_CALL(*mock_callback, OnRegistered(true)).Times(1);
    EXPECT_CALL(*mock_callback, OnEventGenerated(_, address_, _, _, _)).Times(1);

    // timesync event before register for LMP event, should not trigger a
    // callback.
    ccc_handler_->OnPacketCallback(timesync_event);

    // Register LMP event for address_
    EnableBluetooth();
    EXPECT_TRUE(ccc_handler_->RegisterForLmpEvents(
            std::make_unique<MockBluetoothCccHandlerCallback>(address_, lmp_ids, mock_callback)));

    // timesync event before register complete, should not trigger a callback.
    ccc_handler_->OnPacketCallback(timesync_event);

    ccc_handler_->OnCommandCallback(GenerateTimesyncCommandCompleteEvent(true));

    // timesync event after register complete, should trigger a callback.
    ccc_handler_->OnPacketCallback(timesync_event);

    EXPECT_TRUE(ccc_handler_->UnregisterLmpEvents(address_));
    ccc_handler_->OnCommandCallback(GenerateTimesyncCommandCompleteEvent(true));

    // timesync event after unregistery, should not trigger a callback.
    ccc_handler_->OnPacketCallback(timesync_event);
}

TEST_F(BluetoothCccHandlerTest, HandleMonitoringTimeSyncEventWithDifferentAddress) {
    std::vector<CccLmpEventId> lmp_ids = {CccLmpEventId::kConnectInd,
                                          CccLmpEventId::kLlPhyUpdateInd};
    auto mock_callback = std::make_shared<MockCallbackVerifier>();
    auto timesync_event = CreateTimesyncEvent(different_address_);

    // One additional system wrapper invoke for Enabling BT
    EXPECT_CALL(mock_system_call_wrapper_, Open(_, _)).Times(1).WillRepeatedly(Return(1));
    EXPECT_CALL(mock_system_call_wrapper_, Read(_, _, _)).Times(1);
    EXPECT_CALL(mock_system_call_wrapper_, Close(_)).Times(1);
    EXPECT_CALL(mock_hci_router_, SendCommand(_, _)).Times(1);
    EXPECT_CALL(*mock_callback, OnRegistered(true)).Times(1);
    EXPECT_CALL(*mock_callback, OnEventGenerated(_, _, _, _, _)).Times(0);

    // Register LMP event for address_
    EnableBluetooth();
    EXPECT_TRUE(ccc_handler_->RegisterForLmpEvents(
            std::make_unique<MockBluetoothCccHandlerCallback>(address_, lmp_ids, mock_callback)));

    ccc_handler_->OnCommandCallback(GenerateTimesyncCommandCompleteEvent(true));

    // timesync event for different_address_, should not trigger callback.
    ccc_handler_->OnPacketCallback(timesync_event);
}

TEST_F(BluetoothCccHandlerTest, HandleMonitoringTimeSyncEventWithDifferentAddressType) {
    std::vector<CccLmpEventId> lmp_ids = {CccLmpEventId::kConnectInd,
                                          CccLmpEventId::kLlPhyUpdateInd};
    auto mock_callback = std::make_shared<MockCallbackVerifier>();
    auto timesync_event = CreateTimesyncEvent(address_, 1, 0x1);
    auto address_type_public = CreateTimesyncEvent(address_, 2, 0x2, AddressType::kPublic);

    // One additional system wrapper invoke for Enabling BT
    EXPECT_CALL(mock_system_call_wrapper_, Open(_, _)).Times(2).WillRepeatedly(Return(1));
    EXPECT_CALL(mock_system_call_wrapper_, Read(_, _, _)).Times(2);
    EXPECT_CALL(mock_system_call_wrapper_, Close(_)).Times(2);
    EXPECT_CALL(mock_hci_router_, SendCommand(_, _)).Times(1);
    EXPECT_CALL(*mock_callback, OnRegistered(true)).Times(1);
    EXPECT_CALL(*mock_callback, OnEventGenerated(_, address_, _, _, 0x2)).Times(1);

    EnableBluetooth();
    // Register LMP event for address_ kPublic
    EXPECT_TRUE(
            ccc_handler_->RegisterForLmpEvents(std::make_unique<MockBluetoothCccHandlerCallback>(
                    address_, lmp_ids, mock_callback, AddressType::kPublic)));
    ccc_handler_->OnCommandCallback(GenerateTimesyncCommandCompleteEvent(true));

    // timesync events for each address type, should only trigger callbakc once
    ccc_handler_->OnPacketCallback(timesync_event);
    ccc_handler_->OnPacketCallback(address_type_public);
}

TEST_F(BluetoothCccHandlerTest, HandleMonitoringMultipleTimeSyncEvent) {
    std::vector<CccLmpEventId> lmp_ids = {CccLmpEventId::kConnectInd,
                                          CccLmpEventId::kLlPhyUpdateInd};
    auto mock_callback1 = std::make_shared<MockCallbackVerifier>();
    auto mock_callback2 = std::make_shared<MockCallbackVerifier>();
    auto timesync_event1 = CreateTimesyncEvent(address_, 1);
    auto timesync_event2 = CreateTimesyncEvent(different_address_, 2);

    // One additional system wrapper invoke for Enabling BT
    EXPECT_CALL(mock_system_call_wrapper_, Open(_, _)).Times(2).WillRepeatedly(Return(1));
    EXPECT_CALL(mock_system_call_wrapper_, Read(_, _, _)).Times(2);
    EXPECT_CALL(mock_system_call_wrapper_, Close(_)).Times(2);
    EXPECT_CALL(mock_hci_router_, SendCommand(_, _)).Times(2);
    EXPECT_CALL(*mock_callback1, OnRegistered(true)).Times(1);
    EXPECT_CALL(*mock_callback2, OnRegistered(true)).Times(1);
    EXPECT_CALL(*mock_callback1, OnEventGenerated(_, address_, _, _, _)).Times(1);
    EXPECT_CALL(*mock_callback2, OnEventGenerated(_, different_address_, _, _, _)).Times(1);

    EnableBluetooth();
    // Register LMP event for address_
    EXPECT_TRUE(ccc_handler_->RegisterForLmpEvents(
            std::make_unique<MockBluetoothCccHandlerCallback>(address_, lmp_ids, mock_callback1)));
    ccc_handler_->OnCommandCallback(GenerateTimesyncCommandCompleteEvent(true));

    // Register LMP event for different_address_
    EXPECT_TRUE(
            ccc_handler_->RegisterForLmpEvents(std::make_unique<MockBluetoothCccHandlerCallback>(
                    different_address_, lmp_ids, mock_callback2)));
    ccc_handler_->OnCommandCallback(GenerateTimesyncCommandCompleteEvent(true));

    // timesync events for each callback.
    ccc_handler_->OnPacketCallback(timesync_event1);
    ccc_handler_->OnPacketCallback(timesync_event2);
}

TEST_F(BluetoothCccHandlerTest, HandleMonitoringHighToggleCount) {
    std::vector<CccLmpEventId> lmp_ids = {CccLmpEventId::kConnectInd,
                                          CccLmpEventId::kLlPhyUpdateInd};
    auto mock_callback = std::make_shared<MockCallbackVerifier>();
    auto timesync_event = CreateTimesyncEvent(address_, 10);  // toggle count = 10

    // One additional system wrapper invoke for Enabling BT
    EXPECT_CALL(mock_system_call_wrapper_, Open(_, _)).Times(10).WillRepeatedly(Return(1));
    EXPECT_CALL(mock_system_call_wrapper_, Read(_, _, _)).Times(10);
    EXPECT_CALL(mock_system_call_wrapper_, Close(_)).Times(10);
    EXPECT_CALL(mock_hci_router_, SendCommand(_, _)).Times(1);
    EXPECT_CALL(*mock_callback, OnRegistered(true)).Times(1);
    EXPECT_CALL(*mock_callback, OnEventGenerated(_, address_, _, _, _)).Times(1);

    EnableBluetooth();
    // Register LMP event for address_
    EXPECT_TRUE(ccc_handler_->RegisterForLmpEvents(
            std::make_unique<MockBluetoothCccHandlerCallback>(address_, lmp_ids, mock_callback)));
    ccc_handler_->OnCommandCallback(GenerateTimesyncCommandCompleteEvent(true));

    // timesync events for each callback.
    ccc_handler_->OnPacketCallback(timesync_event);
}

TEST_F(BluetoothCccHandlerTest, RegisterLmpEventsNoDeadlockWithCallback) {
    EnableBluetooth();
    std::vector<CccLmpEventId> lmp_ids = {CccLmpEventId::kConnectInd};
    auto mock_callback = std::make_shared<MockCallbackVerifier>();

    std::mutex mock_agent_mutex;
    std::promise<void> thread_1_in_send;
    std::promise<void> thread_2_holds_lock;
    std::promise<void> resume_thread_2;

    // Thread 1 (Client Thread): RegisterForLmpEvents -> SendCommand.
    // It will try to lock mock_agent_mutex (simulating Agent Mutex).
    EXPECT_CALL(mock_hci_router_, SendCommand(_, _))
            .WillOnce(Invoke([&](const HalPacket&, const auto&) {
                thread_1_in_send.set_value();
                std::unique_lock<std::mutex> lock(mock_agent_mutex);
                return true;
            }));

    // Thread 2 (Callback Thread): Holds mock_agent_mutex and calls OnMonitorPacketCallback
    // (which tries to lock CCC Mutex).
    auto future_2 = std::async(std::launch::async, [&]() {
        std::unique_lock<std::mutex> lock(mock_agent_mutex);
        thread_2_holds_lock.set_value();

        resume_thread_2.get_future().wait();

        auto event = CreateTimesyncEvent(address_);
        ccc_handler_->OnPacketCallback(event);
    });

    // Start Thread 1
    auto future_1 = std::async(std::launch::async, [&]() {
        return ccc_handler_->RegisterForLmpEvents(std::make_unique<MockBluetoothCccHandlerCallback>(
                address_, lmp_ids, mock_callback));
    });

    // Wait until Thread 2 holds the Agent lock, and Thread 1 is in SendCommand
    ASSERT_EQ(thread_2_holds_lock.get_future().wait_for(std::chrono::milliseconds(100)),
              std::future_status::ready);
    ASSERT_EQ(thread_1_in_send.get_future().wait_for(std::chrono::milliseconds(100)),
              std::future_status::ready);

    // Release Thread 2 to call the callback.
    // If the lock-order inversion is fixed, Thread 2 will successfully acquire CCC Mutex
    // (since Thread 1 released it before calling SendCommand) and complete.
    // Thread 1 will then acquire mock_agent_mutex and complete.
    resume_thread_2.set_value();

    // Verify no deadlock occurs (both threads finish within timeout)
    ASSERT_EQ(future_2.wait_for(std::chrono::milliseconds(200)), std::future_status::ready)
            << "Deadlock detected in callback thread!";
    ASSERT_EQ(future_1.wait_for(std::chrono::milliseconds(200)), std::future_status::ready)
            << "Deadlock detected in client thread!";

    EXPECT_TRUE(future_1.get());
}

TEST_F(BluetoothCccHandlerTest, HandleMonitoringTimeSyncEventMultipleToggleCount) {
    std::vector<CccLmpEventId> lmp_ids = {CccLmpEventId::kConnectInd};
    auto mock_callback = std::make_shared<MockCallbackVerifier>();
    auto timesync_event = CreateTimesyncEvent(address_, 3);

    EXPECT_CALL(mock_system_call_wrapper_,
                Open(testing::StrEq("/proc/bluetooth/timesync"), O_RDONLY))
            .Times(3)
            .WillRepeatedly(Return(1));

    int call_count = 0;
    EXPECT_CALL(mock_system_call_wrapper_, Read(1, _, _))
            .Times(3)
            .WillRepeatedly(Invoke([&call_count](int, void* buf, size_t count) {
                call_count++;
                std::string val = std::to_string(call_count * 10000);  // "10000", "20000", "30000"
                size_t bytes_to_copy = std::min(count, val.size());
                std::memcpy(buf, val.c_str(), bytes_to_copy);
                return static_cast<int>(bytes_to_copy);
            }));

    EXPECT_CALL(mock_system_call_wrapper_, Close(1)).Times(3);

    EXPECT_CALL(mock_hci_router_, SendCommand(_, _)).Times(1);
    EXPECT_CALL(*mock_callback, OnRegistered(true)).Times(1);

    // Final read: 30000. Offset: 0x1234 (4660).
    // expected system_time = 30000 - 4660 = 25340.
    EXPECT_CALL(*mock_callback, OnEventGenerated(testing::Field(&CccTimestamp::system_time, 25340),
                                                 address_, _, _, _))
            .Times(1);

    EnableBluetooth();
    EXPECT_TRUE(ccc_handler_->RegisterForLmpEvents(
            std::make_unique<MockBluetoothCccHandlerCallback>(address_, lmp_ids, mock_callback)));
    ccc_handler_->OnCommandCallback(GenerateTimesyncCommandCompleteEvent(true));

    ccc_handler_->OnPacketCallback(timesync_event);
}

TEST_F(BluetoothCccHandlerTest, HandleMonitoringTimeSyncEvent64BitSystemTime) {
    std::vector<CccLmpEventId> lmp_ids = {CccLmpEventId::kConnectInd};
    auto mock_callback = std::make_shared<MockCallbackVerifier>();
    auto timesync_event = CreateTimesyncEvent(address_, 1);

    EXPECT_CALL(mock_system_call_wrapper_,
                Open(testing::StrEq("/proc/bluetooth/timesync"), O_RDONLY))
            .Times(1)
            .WillOnce(Return(1));

    // A 64-bit microsecond timestamp that exceeds 32-bit ULONG_MAX (e.g. ~3.5 hours uptime)
    const std::string val = "12701037258";
    EXPECT_CALL(mock_system_call_wrapper_, Read(1, _, _))
            .Times(1)
            .WillOnce(Invoke([&val](int, void* buf, size_t count) {
                size_t bytes_to_copy = std::min(count, val.size());
                std::memcpy(buf, val.c_str(), bytes_to_copy);
                return static_cast<int>(bytes_to_copy);
            }));

    EXPECT_CALL(mock_system_call_wrapper_, Close(1)).Times(1);

    EXPECT_CALL(mock_hci_router_, SendCommand(_, _)).Times(1);
    EXPECT_CALL(*mock_callback, OnRegistered(true)).Times(1);

    // Read: 12701037258ULL. Offset in CreateTimesyncEvent: 0x1234 (4660).
    // expected system_time = 12701037258 - 4660 = 12701032598.
    EXPECT_CALL(*mock_callback,
                OnEventGenerated(testing::Field(&CccTimestamp::system_time, 12701032598ULL),
                                 address_, _, _, _))
            .Times(1);

    EnableBluetooth();
    EXPECT_TRUE(ccc_handler_->RegisterForLmpEvents(
            std::make_unique<MockBluetoothCccHandlerCallback>(address_, lmp_ids, mock_callback)));
    ccc_handler_->OnCommandCallback(GenerateTimesyncCommandCompleteEvent(true));

    ccc_handler_->OnPacketCallback(timesync_event);
}

TEST_F(BluetoothCccHandlerTest, HandleCccLockPropertyDisabled) {
    std::vector<CccLmpEventId> lmp_ids = {CccLmpEventId::kConnectInd};
    auto mock_callback = std::make_shared<MockCallbackVerifier>();

    EXPECT_CALL(mock_android_base_wrapper_,
                GetBoolProperty("persist.vendor.bluetooth.ccc_lock_enabled", false))
            .WillRepeatedly(Return(false));
    EXPECT_CALL(mock_system_call_wrapper_, WriteStringToFile(_, _)).Times(0);
    EXPECT_CALL(mock_hci_router_, SendCommand(_, _)).Times(2);

    EnableBluetooth();
    EXPECT_FALSE(ccc_handler_->IsCccLockNodeExists());

    EXPECT_TRUE(ccc_handler_->RegisterForLmpEvents(
            std::make_unique<MockBluetoothCccHandlerCallback>(address_, lmp_ids, mock_callback)));
    ccc_handler_->OnCommandCallback(GenerateTimesyncCommandCompleteEvent(true));

    EXPECT_TRUE(ccc_handler_->UnregisterLmpEvents(address_));
    ccc_handler_->OnCommandCallback(GenerateTimesyncCommandCompleteEvent(true));
}

TEST_F(BluetoothCccHandlerTest, HandleCccLockAcquireAndRelease) {
    std::vector<CccLmpEventId> lmp_ids = {CccLmpEventId::kConnectInd};
    auto mock_callback = std::make_shared<MockCallbackVerifier>();

    EXPECT_CALL(mock_android_base_wrapper_,
                GetBoolProperty("persist.vendor.bluetooth.ccc_lock_enabled", false))
            .WillRepeatedly(Return(true));
    EXPECT_CALL(mock_system_call_wrapper_, WriteStringToFile("1", "/proc/bluetooth/sleep/ccc_lock"))
            .Times(1)
            .WillOnce(Return(true));
    EXPECT_CALL(mock_system_call_wrapper_, WriteStringToFile("0", "/proc/bluetooth/sleep/ccc_lock"))
            .Times(1)
            .WillOnce(Return(true));
    EXPECT_CALL(mock_hci_router_, SendCommand(_, _)).Times(2);

    EnableBluetooth();
    ccc_handler_->SetCccLockNodeExists(true);

    EXPECT_TRUE(ccc_handler_->RegisterForLmpEvents(
            std::make_unique<MockBluetoothCccHandlerCallback>(address_, lmp_ids, mock_callback)));
    EXPECT_TRUE(ccc_handler_->IsCccLocked());
    ccc_handler_->OnCommandCallback(GenerateTimesyncCommandCompleteEvent(true));

    EXPECT_TRUE(ccc_handler_->UnregisterLmpEvents(address_));
    EXPECT_FALSE(ccc_handler_->IsCccLocked());
    ccc_handler_->OnCommandCallback(GenerateTimesyncCommandCompleteEvent(true));
}

TEST_F(BluetoothCccHandlerTest, HandleCccLockMultipleRegistrations) {
    std::vector<CccLmpEventId> lmp_ids = {CccLmpEventId::kConnectInd};
    auto mock_callback1 = std::make_shared<MockCallbackVerifier>();
    auto mock_callback2 = std::make_shared<MockCallbackVerifier>();

    EXPECT_CALL(mock_system_call_wrapper_, WriteStringToFile("1", "/proc/bluetooth/sleep/ccc_lock"))
            .Times(1)
            .WillOnce(Return(true));
    EXPECT_CALL(mock_system_call_wrapper_, WriteStringToFile("0", "/proc/bluetooth/sleep/ccc_lock"))
            .Times(1)
            .WillOnce(Return(true));
    EXPECT_CALL(mock_hci_router_, SendCommand(_, _)).Times(4);

    EnableBluetooth();
    ccc_handler_->SetCccLockNodeExists(true);

    // First registration acquires CCC lock
    EXPECT_TRUE(ccc_handler_->RegisterForLmpEvents(
            std::make_unique<MockBluetoothCccHandlerCallback>(address_, lmp_ids, mock_callback1)));
    EXPECT_TRUE(ccc_handler_->IsCccLocked());
    ccc_handler_->OnCommandCallback(GenerateTimesyncCommandCompleteEvent(true));

    // Second registration does not write again (already locked)
    EXPECT_TRUE(
            ccc_handler_->RegisterForLmpEvents(std::make_unique<MockBluetoothCccHandlerCallback>(
                    different_address_, lmp_ids, mock_callback2)));
    EXPECT_TRUE(ccc_handler_->IsCccLocked());
    ccc_handler_->OnCommandCallback(GenerateTimesyncCommandCompleteEvent(true));

    // Unregistering first callback keeps CCC lock held because second callback is active
    EXPECT_TRUE(ccc_handler_->UnregisterLmpEvents(address_));
    EXPECT_TRUE(ccc_handler_->IsCccLocked());
    ccc_handler_->OnCommandCallback(GenerateTimesyncCommandCompleteEvent(true));

    // Unregistering last callback releases CCC lock
    EXPECT_TRUE(ccc_handler_->UnregisterLmpEvents(different_address_));
    EXPECT_FALSE(ccc_handler_->IsCccLocked());
    ccc_handler_->OnCommandCallback(GenerateTimesyncCommandCompleteEvent(true));
}

TEST_F(BluetoothCccHandlerTest, HandleCccLockWriteFailureDoesNotUpdateState) {
    std::vector<CccLmpEventId> lmp_ids = {CccLmpEventId::kConnectInd};
    auto mock_callback1 = std::make_shared<MockCallbackVerifier>();
    auto mock_callback2 = std::make_shared<MockCallbackVerifier>();

    EXPECT_CALL(mock_system_call_wrapper_, WriteStringToFile("1", "/proc/bluetooth/sleep/ccc_lock"))
            .Times(2)
            .WillOnce(Return(false))
            .WillOnce(Return(true));
    EXPECT_CALL(mock_hci_router_, SendCommand(_, _)).Times(2);

    EnableBluetooth();
    ccc_handler_->SetCccLockNodeExists(true);

    // First registration attempt fails to write -> ccc_locked_ remains false
    EXPECT_TRUE(ccc_handler_->RegisterForLmpEvents(
            std::make_unique<MockBluetoothCccHandlerCallback>(address_, lmp_ids, mock_callback1)));
    EXPECT_FALSE(ccc_handler_->IsCccLocked());
    ccc_handler_->OnCommandCallback(GenerateTimesyncCommandCompleteEvent(true));

    // Second registration retries the write -> succeeds -> ccc_locked_ becomes true
    EXPECT_TRUE(
            ccc_handler_->RegisterForLmpEvents(std::make_unique<MockBluetoothCccHandlerCallback>(
                    different_address_, lmp_ids, mock_callback2)));
    EXPECT_TRUE(ccc_handler_->IsCccLocked());
    ccc_handler_->OnCommandCallback(GenerateTimesyncCommandCompleteEvent(true));
}

TEST_F(BluetoothCccHandlerTest, HandleCccLockReleaseOnBluetoothDisabled) {
    std::vector<CccLmpEventId> lmp_ids = {CccLmpEventId::kConnectInd};
    auto mock_callback = std::make_shared<MockCallbackVerifier>();

    EXPECT_CALL(mock_system_call_wrapper_, WriteStringToFile("1", "/proc/bluetooth/sleep/ccc_lock"))
            .Times(1)
            .WillOnce(Return(true));
    EXPECT_CALL(mock_system_call_wrapper_, WriteStringToFile("0", "/proc/bluetooth/sleep/ccc_lock"))
            .Times(1)
            .WillOnce(Return(true));
    EXPECT_CALL(mock_hci_router_, SendCommand(_, _)).Times(1);

    EnableBluetooth();
    ccc_handler_->SetCccLockNodeExists(true);

    EXPECT_TRUE(ccc_handler_->RegisterForLmpEvents(
            std::make_unique<MockBluetoothCccHandlerCallback>(address_, lmp_ids, mock_callback)));
    EXPECT_TRUE(ccc_handler_->IsCccLocked());
    ccc_handler_->OnCommandCallback(GenerateTimesyncCommandCompleteEvent(true));

    DisableBluetooth();
    EXPECT_FALSE(ccc_handler_->IsCccLocked());
}

TEST_F(BluetoothCccHandlerTest, HandleCccLockReleaseOnSendCommandFailure) {
    std::vector<CccLmpEventId> lmp_ids = {CccLmpEventId::kConnectInd};
    auto mock_callback = std::make_shared<MockCallbackVerifier>();

    EXPECT_CALL(mock_system_call_wrapper_, WriteStringToFile("1", "/proc/bluetooth/sleep/ccc_lock"))
            .Times(1)
            .WillOnce(Return(true));
    EXPECT_CALL(mock_system_call_wrapper_, WriteStringToFile("0", "/proc/bluetooth/sleep/ccc_lock"))
            .Times(1)
            .WillOnce(Return(true));
    EXPECT_CALL(mock_hci_router_, SendCommand(_, _)).Times(1).WillOnce(Return(false));

    EnableBluetooth();
    ccc_handler_->SetCccLockNodeExists(true);

    EXPECT_FALSE(ccc_handler_->RegisterForLmpEvents(
            std::make_unique<MockBluetoothCccHandlerCallback>(address_, lmp_ids, mock_callback)));
    EXPECT_FALSE(ccc_handler_->IsCccLocked());
}

TEST_F(BluetoothCccHandlerTest, HandleCccLockSendCommandFailureWithExistingActiveSession) {
    std::vector<CccLmpEventId> lmp_ids = {CccLmpEventId::kConnectInd};
    auto mock_callback1 = std::make_shared<MockCallbackVerifier>();
    auto mock_callback2 = std::make_shared<MockCallbackVerifier>();

    EXPECT_CALL(mock_system_call_wrapper_, WriteStringToFile("1", "/proc/bluetooth/sleep/ccc_lock"))
            .Times(1)
            .WillOnce(Return(true));
    EXPECT_CALL(mock_system_call_wrapper_, WriteStringToFile("0", "/proc/bluetooth/sleep/ccc_lock"))
            .Times(1)
            .WillOnce(Return(true));
    EXPECT_CALL(mock_hci_router_, SendCommand(_, _))
            .Times(3)
            .WillOnce(Return(true))   // Register callback 1
            .WillOnce(Return(false))  // Register callback 2 fails
            .WillOnce(Return(true));  // Unregister callback 1

    EnableBluetooth();
    ccc_handler_->SetCccLockNodeExists(true);

    // Register callback 1 succeeds
    EXPECT_TRUE(ccc_handler_->RegisterForLmpEvents(
            std::make_unique<MockBluetoothCccHandlerCallback>(address_, lmp_ids, mock_callback1)));
    EXPECT_TRUE(ccc_handler_->IsCccLocked());
    ccc_handler_->OnCommandCallback(GenerateTimesyncCommandCompleteEvent(true));

    // Register callback 2 fails SendCommand -> lock remains held for callback 1
    EXPECT_FALSE(
            ccc_handler_->RegisterForLmpEvents(std::make_unique<MockBluetoothCccHandlerCallback>(
                    different_address_, lmp_ids, mock_callback2)));
    EXPECT_TRUE(ccc_handler_->IsCccLocked());

    // Unregistering callback 1 releases CCC lock
    EXPECT_TRUE(ccc_handler_->UnregisterLmpEvents(address_));
    EXPECT_FALSE(ccc_handler_->IsCccLocked());
    ccc_handler_->OnCommandCallback(GenerateTimesyncCommandCompleteEvent(true));
}

}  // namespace
}  // namespace bluetooth_hal::extensions::ccc
