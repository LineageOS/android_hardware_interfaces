
/*
 * Copyright 2026 The Android Open Source Project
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
#include <cstdint>
#include <vector>
#include "bluetooth_hal/bqr/bqr_types.h"
#include "bluetooth_hal/hal_packet.h"
#include "gtest/gtest.h"

namespace bluetooth_hal::bqr {
namespace {
using ::bluetooth_hal::hci::HalPacket;

HalPacket CreateSyncTimestampPacket(uint64_t timestamp) {
    std::vector<uint8_t> data = {
            0x04,  // H4 Type: HCI Event
            0xff,  // Event Code: Vendor Specific Event (0xFF)
            0x0c,  // Parameter Total Length (SubEvent(1) + ReportId(1) + SubId(1) + Timestamp(8) +
                   // TargetSubEvent(1)) = 12
            0x58,  // Sub Event: BQR event (0x58)
            0xf0,  // Report ID: Offload Timestamp (0xF0)
            0x00,  // Sub ID: Synchronization (0x00)
    };
    // Add 8 bytes timestamp (little-endian)
    for (int i = 0; i < 8; ++i) {
        data.push_back(static_cast<uint8_t>((timestamp >> (i * 8)) & 0xFF));
    }
    data.push_back(0x00);  // TargetSubEvent (not used for sync)
    return HalPacket(data);
}

HalPacket CreateMarkerTimestampPacket(uint64_t timestamp, uint8_t event_id) {
    std::vector<uint8_t> data = {
            0x04,  // H4 Type: HCI Event
            0xff,  // Event Code: Vendor Specific Event (0xFF)
            0x0c,  // Parameter Total Length
            0x58,  // Sub Event: BQR event (0x58)
            0xf0,  // Report ID: Offload Timestamp (0xF0)
            0x01,  // Sub ID: Marker (0x01)
    };
    // Add 8 bytes timestamp (little-endian)
    for (int i = 0; i < 8; ++i) {
        data.push_back(static_cast<uint8_t>((timestamp >> (i * 8)) & 0xFF));
    }
    data.push_back(event_id);  // TargetSubEvent
    return HalPacket(data);
}

TEST(BqrOffloadEventTest, SyncEventParsing) {
    uint64_t timestamp = 0x1234567890ABCDEF;
    auto packet = CreateSyncTimestampPacket(timestamp);
    BqrOffloadEvent event(packet);
    ASSERT_TRUE(event.IsValid());
    ASSERT_EQ(event.GetBqrReportId(), BqrReportId::kOffloadTimestamp);
    ASSERT_EQ(event.GetBqrEventType(), BqrEventType::kEventOffload);
    ASSERT_NE(event.ToString().find("Synchronization Timestamp"), std::string::npos);
}

TEST(BqrOffloadEventTest, MarkerEventParsing) {
    uint64_t timestamp = 0x1234567890ABCDEF;
    uint8_t event_id = 0x42;
    auto packet = CreateMarkerTimestampPacket(timestamp, event_id);
    BqrOffloadEvent event(packet);
    ASSERT_TRUE(event.IsValid());
    ASSERT_EQ(event.GetBqrReportId(), BqrReportId::kOffloadTimestamp);
    ASSERT_EQ(event.GetBqrEventType(), BqrEventType::kEventOffload);
    ASSERT_NE(event.ToString().find("OffloadEvent Timestamp"), std::string::npos);
    ASSERT_NE(event.ToString().find("TargetSubEvent: 0x42"), std::string::npos);
}

TEST(BqrOffloadEventTest, RealTimeCalculation) {
    // 1. Send sync event
    uint64_t sync_timestamp = 1000000;  // 1 second in microseconds
    auto sync_packet = CreateSyncTimestampPacket(sync_timestamp);
    BqrOffloadEvent sync_event(sync_packet);
    // 2. Send marker event with earlier timestamp
    uint64_t marker_timestamp = 500000;  // 0.5 seconds earlier
    auto marker_packet = CreateMarkerTimestampPacket(marker_timestamp, 0x01);
    BqrOffloadEvent marker_event(marker_packet);
    auto sync_time = sync_event.GetOffloadEventRealTime();
    auto marker_time = marker_event.GetOffloadEventRealTime();
    auto diff =
            std::chrono::duration_cast<std::chrono::microseconds>(sync_time - marker_time).count();
    // It should be around 500000 us.
    // Note: since GetOffloadEventRealTime uses system_clock::now() for sync_time,
    // and they were created sequentially, there might be a small processing delay.
    ASSERT_GE(diff, 490000);
    ASSERT_LE(diff, 510000);
}

}  // namespace
}  // namespace bluetooth_hal::bqr
