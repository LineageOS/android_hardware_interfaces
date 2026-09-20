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

#define LOG_TAG "bluetooth_hal.extensions.ccc"

#include "bluetooth_hal/extensions/ccc/bluetooth_ccc_handler.h"

#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <string_view>
#include <thread>
#include <vector>

#include "android-base/chrono_utils.h"
#include "android-base/logging.h"
#include "bluetooth_hal/bluetooth_address.h"
#include "bluetooth_hal/config/hal_config_loader.h"
#include "bluetooth_hal/extensions/ccc/bluetooth_ccc_handler_callback.h"
#include "bluetooth_hal/extensions/ccc/bluetooth_ccc_timesync_command.h"
#include "bluetooth_hal/extensions/ccc/bluetooth_ccc_timesync_event.h"
#include "bluetooth_hal/extensions/ccc/bluetooth_ccc_util.h"
#include "bluetooth_hal/hal_packet.h"
#include "bluetooth_hal/hal_types.h"
#include "bluetooth_hal/hci_monitor.h"
#include "bluetooth_hal/util/android_base_wrapper.h"
#include "bluetooth_hal/util/system_call_wrapper.h"
#include "com_android_bluetooth_bluetooth_hal_flags.h"

namespace bluetooth_hal::extensions::ccc {

namespace hal_flags = ::com::android::bluetooth::bluetooth_hal::flags;

namespace {

using ::bluetooth_hal::config::HalConfigLoader;
using ::bluetooth_hal::hci::BluetoothAddress;
using ::bluetooth_hal::hci::EventCode;
using ::bluetooth_hal::hci::EventResultCode;
using ::bluetooth_hal::hci::HalPacket;
using ::bluetooth_hal::hci::HciEventMonitor;
using ::bluetooth_hal::hci::HciMonitor;
using ::bluetooth_hal::hci::MonitorMode;
using ::bluetooth_hal::util::AndroidBaseWrapper;
using ::bluetooth_hal::util::SystemCallWrapper;

constexpr std::string_view kTimesyncProcNode = "/proc/bluetooth/timesync";
constexpr std::string_view kCccLockProcNode = "/proc/bluetooth/sleep/ccc_lock";
constexpr std::string_view kCccLockEnabledProperty = "persist.vendor.bluetooth.ccc_lock_enabled";
constexpr std::chrono::seconds kPendingCallbackTimeout = std::chrono::seconds(3);

}  // namespace

BluetoothCccHandler::BluetoothCccHandler() {
    // Register monitor for CCC LMP events.
    HciEventMonitor ccc_lmp_event_monitor(static_cast<uint8_t>(EventCode::kVendorSpecific),
                                          static_cast<uint8_t>(TimesyncConstants::kSubEventCode),
                                          static_cast<int>(TimesyncEventOffset::kSubEventCode));
    RegisterMonitor(ccc_lmp_event_monitor, MonitorMode::kIntercept);
}

BluetoothCccHandler& BluetoothCccHandler::GetHandler() {
    static BluetoothCccHandler handler;
    return handler;
}

bool BluetoothCccHandler::RegisterForLmpEvents(
        const std::shared_ptr<BluetoothCccHandlerCallback>& callback) {
    std::unique_lock<std::mutex> reg_lock(registration_mutex_);

    if (!IsBluetoothEnabled() || callback == nullptr || callback->GetLmpEventIds().empty()) {
        LOG(WARNING) << __func__ << ": Unable to register for LMP events";
        return false;
    }

    const auto address = callback->GetAddress();
    const auto address_type = callback->GetAddressType();
    const auto lmp_event_ids = callback->GetLmpEventIds();

    auto lmp_event_size = lmp_event_ids.size();
    if (lmp_event_size == 0 || lmp_event_size > static_cast<size_t>(CccLmpEventId::kMax)) {
        LOG(WARNING) << __func__ << ": Incorrect size LMP events:" << lmp_event_size;
        return false;
    }
    LOG(INFO) << __func__ << ": address: " << address.ToString();

    {
        std::unique_lock<std::mutex> lock(mutex_);
        SetCccLock(true);
        // Push the callback to the pending queue to wait for the command complete
        // event.
        pending_callbacks_deque_.emplace_back(callback);
    }
    auto command = BluetoothCccTimesyncCommand::CreateAddCommand(address, address_type,
                                                                 CccDirection::kTx, lmp_event_ids);
    bool success = SendCommand(command);
    // If command transmission fails, OnCommandCallback will never be triggered.
    // Remove the callback from pending_callbacks_deque_ immediately so subsequent
    // unregister calls do not wait for 3 seconds and crash via LOG(FATAL).
    if (!success) {
        std::unique_lock<std::mutex> lock(mutex_);
        if (!pending_callbacks_deque_.empty() && pending_callbacks_deque_.back() == callback) {
            pending_callbacks_deque_.pop_back();
            pending_callbacks_cv_.notify_all();
        }
        if (monitor_callbacks_.empty() && pending_callbacks_deque_.empty()) {
            SetCccLock(false);
        }
    }
    return success;
}

bool BluetoothCccHandler::UnregisterLmpEvents(const BluetoothAddress& address) {
    return UnregisterLmpEventsWithType(address, AddressType::kRandom);
}

bool BluetoothCccHandler::UnregisterLmpEventsWithType(const BluetoothAddress& address,
                                                      const AddressType address_type) {
    std::unique_lock<std::mutex> reg_lock(registration_mutex_);

    if (!IsBluetoothEnabled()) {
        LOG(WARNING) << __func__ << ": Bluetooth is OFF, unable to unregister for LMP events";
        return false;
    }

    std::vector<BluetoothAddress> removed_addresses;
    {
        std::unique_lock<std::mutex> lock(mutex_);
        LOG(INFO) << __func__ << ": address: " << address.ToString();

        // If there is a pending callback waiting for command complete event, wait
        // for it.
        if (!pending_callbacks_cv_.wait_for(lock, kPendingCallbackTimeout,
                                            [&] { return pending_callbacks_deque_.empty(); })) {
            LOG(FATAL) << "Timeout: pending_callbacks_deque_ was not empty!";
        }

        auto it = std::remove_if(
                monitor_callbacks_.begin(), monitor_callbacks_.end(),
                [&address, address_type,
                 &removed_addresses](const std::shared_ptr<BluetoothCccHandlerCallback>& callback) {
                    if (callback->IsAddressEqual(address, address_type)) {
                        removed_addresses.push_back(address);
                        return true;
                    }
                    return false;
                });

        if (removed_addresses.empty()) {
            LOG(WARNING) << __func__ << ": was not registered for address: " << address.ToString();
            return false;
        }
        monitor_callbacks_.erase(it, monitor_callbacks_.end());

        if (monitor_callbacks_.empty()) {
            SetCccLock(false);
        }
    }

    bool all_success = true;
    for (const auto& removed_address : removed_addresses) {
        auto command =
                BluetoothCccTimesyncCommand::CreateRemoveCommand(removed_address, address_type);
        if (!SendCommand(command)) {
            LOG(WARNING) << __func__ << ": Failed to send REMOVE command for address: "
                         << removed_address.ToString();
            all_success = false;
        }
    }

    return all_success;
}

void BluetoothCccHandler::OnCommandCallback(const HalPacket& packet) {
    std::unique_lock<std::mutex> lock(mutex_);
    bool success = (packet.GetCommandCompleteEventResult() ==
                    static_cast<uint8_t>(EventResultCode::kSuccess));
    if (success) {
        LOG(INFO) << __func__ << ": event status: Success";
    } else {
        LOG(WARNING) << __func__ << ": event status: Failed!";
    }

    if (pending_callbacks_deque_.empty()) {
        // Pending queue is empty, which means the event is for a REMOVE or CLEAR
        // command.
        return;
    }

    // Command complete received, remove the callback from the pending queue.
    auto callback = std::move(pending_callbacks_deque_.front());
    pending_callbacks_deque_.pop_front();

    callback->OnRegistered(success);

    if (success) {
        // if the command complete event is success, keep the callback in
        // monitor_callbacks to look for DCK time sync events.
        monitor_callbacks_.push_back(std::move(callback));
    } else {
        // Command failed
        const auto& address = callback->GetAddress();
        LOG(WARNING) << __func__ << ": Add command failed for " << address.ToString();
        if (monitor_callbacks_.empty() && pending_callbacks_deque_.empty()) {
            SetCccLock(false);
        }
    }
    pending_callbacks_cv_.notify_one();
}

void BluetoothCccHandler::OnMonitorPacketCallback([[maybe_unused]] MonitorMode mode,
                                                  const HalPacket& packet) {
    std::unique_lock<std::mutex> lock(mutex_);

    uint8_t event_code = packet.GetEventCode();
    if (event_code != static_cast<uint8_t>(EventCode::kVendorSpecific)) {
        return;
    }

    if (monitor_callbacks_.empty()) {
        return;
    }

    BluetoothCccTimesyncEvent time_sync_event(packet);
    if (!time_sync_event.IsValid()) {
        LOG(WARNING) << __func__ << ": Invalid time sync event!";
        return;
    }

    uint8_t toggle_count = time_sync_event.GetToggleCount();
    uint16_t timesync_offset = time_sync_event.GetTimesyncOffset();
    uint64_t system_time = GetSystemTime(toggle_count, timesync_offset);
    if (system_time == 0) {
        int64_t offset = HalConfigLoader::GetLoader().GetSystemTimeOffsetUs();
        if (offset >= 0) {
            LOG(INFO) << __func__
                      << ": Invalid system time, using alternative method to get system time";
            uint64_t now_boot_clock_us =
                    std::chrono::duration_cast<std::chrono::microseconds>(
                            android::base::boot_clock::now().time_since_epoch())
                            .count();
            system_time = now_boot_clock_us - offset;
            LOG(INFO) << __func__ << ": current boot_clock (us): " << now_boot_clock_us
                      << ", new system_time: " << system_time;
        } else {
            LOG(WARNING) << __func__ << ": Invalid system time, drop the report.";
            return;
        }
    }

    CccTimestamp timestamp(system_time, time_sync_event.GetTimestamp());
    auto address = time_sync_event.GetAddress();
    auto address_type = time_sync_event.GetAddressType();
    auto direction = time_sync_event.GetDirection();
    auto lmp_event_id = time_sync_event.GetEventId();
    uint16_t event_counter = time_sync_event.GetEventCount();

    LOG(INFO) << " Recv address: " << address.ToString()
              << ", address_type:" << static_cast<int>(address_type)
              << ", direction: " << static_cast<int>(direction)
              << ", lmp_event_id: " << static_cast<int>(lmp_event_id)
              << ", event_counter: " << static_cast<int>(event_counter)
              << ", toggle_count: " << static_cast<int>(toggle_count)
              << ", timesync_offset: " << timesync_offset
              << ", bluetooth_time: " << timestamp.bluetooth_time
              << ", system_time: " << timestamp.system_time;

    for (const auto& callback : monitor_callbacks_) {
        if (callback->IsAddressEqual(address, static_cast<AddressType>(address_type)) &&
            callback->ContainsEventId(lmp_event_id)) {
            callback->OnEventGenerated(timestamp, address, direction, lmp_event_id, event_counter);
        }
    }
}

void BluetoothCccHandler::OnBluetoothChipReady() {
    std::unique_lock<std::mutex> lock(mutex_);
    previous_toggle_count_ = 0;
    bool ccc_lock_prop_enabled =
            AndroidBaseWrapper::GetWrapper().GetBoolProperty(kCccLockEnabledProperty.data(), false);
    ccc_lock_node_exists_ = ccc_lock_prop_enabled && (access(kCccLockProcNode.data(), F_OK) == 0);
    LOG(INFO) << __func__
              << ": ccc_lock prop enabled: " << (ccc_lock_prop_enabled ? "true" : "false")
              << ", proc node exists: " << (ccc_lock_node_exists_ ? "true" : "false");

#ifndef UNIT_TEST
    if (hal_flags::ccc_async_drain_timesync()) {
        // Drain timesync queue asynchronously in a detached thread to clear previous session's stale
        // events
        LOG(INFO) << __func__ << ": Starting timesync queue draining thread...";
        std::thread([this]() { DrainTimesyncQueue(); }).detach();
    }
#endif
}

void BluetoothCccHandler::OnBluetoothDisabled() {
    std::unique_lock<std::mutex> lock(mutex_);
    monitor_callbacks_.clear();
    previous_toggle_count_ = 0;
    while (!pending_callbacks_deque_.empty()) {
        pending_callbacks_deque_.front()->OnRegistered(false);
        pending_callbacks_deque_.pop_front();
    }
    ClearConnectionsAndReleaseCccLock();
}

uint64_t BluetoothCccHandler::GetSystemTime(uint8_t current_toggle_count, uint16_t offset) {
    // Calculate the difference using modular arithmetic to handle overflow
    // This correctly calculates the number of increments, even if
    // current_toggle_count wrapped around.
    uint8_t toggle_count = current_toggle_count - previous_toggle_count_;

    char buff[TimesyncConstants::kUint64MaxDigitInDec + 1] = {};
    for (uint8_t i = 0; i < toggle_count; i++) {
        int fd = 0;
        if ((fd = SystemCallWrapper::GetWrapper().Open(kTimesyncProcNode.data(), O_RDONLY)) < 0) {
            LOG(WARNING) << __func__ << ": Unable to open timesync node";
            return 0;
        }
        // The LMP commands can be sent multiple times to the air and we only care
        // about one that success, which is the one that toggle count points to.
        ssize_t bytes_read = SystemCallWrapper::GetWrapper().Read(
                fd, buff, TimesyncConstants::kUint64MaxDigitInDec);
        SystemCallWrapper::GetWrapper().Close(fd);
        if (bytes_read <= 0) {
            LOG(WARNING) << __func__ << ": Unable to read timesync node";
            return 0;
        }
        buff[bytes_read] = '\0';
    }
    uint64_t system_time = static_cast<uint64_t>(strtoull(buff, nullptr, 0));
    if (system_time > offset) {
        system_time -= offset;
    }

    // Update counter
    previous_toggle_count_ = current_toggle_count;

    return system_time;
}

void BluetoothCccHandler::DrainTimesyncQueue() {
    std::unique_lock<std::mutex> lock(mutex_);
    LOG(INFO) << __func__ << ": Draining timesync queue...";
    uint64_t system_time = -1;
    int iterations = 0;

    // Drain until queue is empty (system_time == 0 or EOF), capped at 50 to prevent infinite loops
    while (system_time != 0 && iterations < 50) {
        system_time = GetSystemTime(previous_toggle_count_ + 1, 0);
        iterations++;
    }

    // CRITICAL: Reset to 0 so the first real event of the session starts with a clean slate!
    previous_toggle_count_ = 0;
}

void BluetoothCccHandler::OnBluetoothChipClosed() {
    std::unique_lock<std::mutex> lock(mutex_);
    ClearConnectionsAndReleaseCccLock();
}

void BluetoothCccHandler::ClearConnectionsAndReleaseCccLock() {
    monitor_callbacks_.clear();
    SetCccLock(false);
}

void BluetoothCccHandler::SetCccLock(bool lock) {
    if (lock == ccc_locked_) {
        return;
    }
    if (!ccc_lock_node_exists_) {
        return;
    }
    const std::string val = lock ? "1" : "0";
    LOG(INFO) << __func__ << ": Writing " << val << " to ccc_lock";
    if (!SystemCallWrapper::GetWrapper().WriteStringToFile(val, std::string(kCccLockProcNode))) {
        PLOG(WARNING) << __func__ << ": Failed to write to " << kCccLockProcNode;
        return;
    }
    ccc_locked_ = lock;
}

}  // namespace bluetooth_hal::extensions::ccc
