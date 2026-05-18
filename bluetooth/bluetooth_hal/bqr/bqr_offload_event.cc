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

#include "bluetooth_hal/bqr/bqr_offload_event.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <iomanip>
#include <sstream>
#include <string>

#include "bluetooth_hal/bqr/bqr_event.h"
#include "bluetooth_hal/bqr/bqr_types.h"
#include "bluetooth_hal/hal_packet.h"

namespace bluetooth_hal::bqr {
namespace {

using ::bluetooth_hal::hci::HalPacket;

std::string SubIdToString(uint8_t sub_id) {
    switch (static_cast<BqrOffloadSubId>(sub_id)) {
        case BqrOffloadSubId::kSynchronizationTimestamp:
            return "Synchronization Timestamp";
        case BqrOffloadSubId::kOffloadEventTimestamp:
            return "OffloadEvent Timestamp";
        default:
            return "Unknown SubID (" + std::to_string(sub_id) + ")";
    }
}

}  // namespace

std::string BqrOffloadEvent::TimePointToString(std::chrono::system_clock::time_point tp) {
    if (tp == std::chrono::system_clock::time_point()) {
        return "N/A";
    }
    std::time_t raw_time = std::chrono::system_clock::to_time_t(tp);
    std::tm time_info;
    localtime_r(&raw_time, &time_info);
    auto duration = tp.time_since_epoch();
    auto millis = std::chrono::duration_cast<std::chrono::milliseconds>(duration).count() % 1000;

    std::stringstream ss;
    ss << std::put_time(&time_info, "%Y-%m-%d %H:%M:%S") << "." << std::setfill('0') << std::setw(3)
       << millis;
    return ss.str();
}

BqrOffloadEvent::BqrOffloadEvent(const HalPacket& packet) : BqrEvent(packet) {
    // Both Synchronization and Offload Event Timestamp events have at least
    // SubId (1 byte) and Timestamp (8 bytes)
    is_valid_ =
            BqrEvent::IsValid() && size() >= static_cast<size_t>(BqrOffloadOffset::kTargetSubEvent);

    if (is_valid_) {
        sub_id_ = At(static_cast<size_t>(BqrOffloadOffset::kSubId));
        if (sub_id_ != static_cast<uint8_t>(BqrOffloadSubId::kSynchronizationTimestamp)) {
            // Other events (like Offload Event Timestamp) also have TargetSubEvent (1 byte)
            is_valid_ = size() >= static_cast<size_t>(BqrOffloadOffset::kEnd);
        }
        ParseData();
    }
}

void BqrOffloadEvent::ParseData() {
    if (is_valid_) {
        // Record current device real time
        device_real_time_ = std::chrono::system_clock::now();

        timestamp_ = AtUint64LittleEndian(static_cast<size_t>(BqrOffloadOffset::kTimestamp));

        if (sub_id_ == static_cast<uint8_t>(BqrOffloadSubId::kSynchronizationTimestamp)) {
            last_sync_offload_timestamp_ = timestamp_;
            last_sync_device_real_time_ = device_real_time_;
        } else {
            // Offload Event Timestamp event has TargetSubEvent
            target_sub_event_ = At(static_cast<size_t>(BqrOffloadOffset::kTargetSubEvent));
        }
    }
}

std::chrono::system_clock::time_point BqrOffloadEvent::GetOffloadEventRealTime() const {
    if (last_sync_device_real_time_ == std::chrono::system_clock::time_point()) {
        // No sync point recorded yet
        return device_real_time_;
    }

    uint64_t abs_delta = 0;
    if (timestamp_ > last_sync_offload_timestamp_) {  // timestamp overflow
        abs_delta = 0xFFFFFFFF - timestamp_ + last_sync_offload_timestamp_;
    } else {
        abs_delta = last_sync_offload_timestamp_ - timestamp_;
    }

    auto duration = std::chrono::microseconds(static_cast<int64_t>(abs_delta));
    return last_sync_device_real_time_ - duration;
}

std::chrono::system_clock::time_point BqrOffloadEvent::GetOffloadEventRealTimeBySubId(
        uint8_t sub_id) const {
    if (sub_id == target_sub_event_) {
        std::chrono::system_clock::time_point offload_event_real_time = GetOffloadEventRealTime();
        timestamp_ = 0;
        return offload_event_real_time;
    } else {
        // No matched offload event timestamp
        return std::chrono::system_clock::time_point();
    }
}

std::string BqrOffloadEvent::ToString() const {
    if (!is_valid_) {
        return "BqrOffloadEvent(Invalid)";
    }
    return "BqrOffloadEvent: " + ToVendorBqrString();
}

std::string BqrOffloadEvent::ToVendorBqrString() const {
    std::stringstream ss;
    ss << "SubID: " << SubIdToString(sub_id_) << ", Timestamp: " << std::dec << timestamp_
       << ", EventRealTime: " << TimePointToString(GetOffloadEventRealTime());

    if (sub_id_ == static_cast<uint8_t>(BqrOffloadSubId::kOffloadEventTimestamp)) {
        ss << ", TargetSubEvent: 0x" << std::hex << std::setw(2) << std::setfill('0')
           << static_cast<int>(target_sub_event_);
    }
    return ss.str();
}

}  // namespace bluetooth_hal::bqr
