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

//! HCI Stream Packet Rescue and Recovery Mechanism.

use std::sync::Arc;

use crate::types::{EventCode, HciConstants, HciPacketType};

#[cfg_attr(test, mockall::automock)]
pub trait ConnectionStateTracker: Send + Sync {
    fn is_connected(&self, connection_handle: u16) -> bool;
    fn connection_handle_count(&self) -> usize;
}

#[cfg_attr(test, mockall::automock)]
pub trait VendorPacketValidator: Send + Sync {
    fn is_valid_vendor_specific_event(&self, data: &[u8]) -> bool;
}

// A default null stub implementation for VendorPacketValidator (like C++ default).
struct DefaultVendorPacketValidator;
impl VendorPacketValidator for DefaultVendorPacketValidator {
    fn is_valid_vendor_specific_event(&self, _data: &[u8]) -> bool {
        false
    }
}

pub struct HciPacketRescuer {
    connection_tracker: Option<Arc<dyn ConnectionStateTracker>>,
    vendor_validator: Arc<dyn VendorPacketValidator>,
}

const ACL_PACKET_REQUIRED_LENGTH: usize = 3;
const THREAD_PACKET_REQUIRED_LENGTH: usize = 6;
const NUMBER_OF_COMPLETED_PACKETS_NUM_HANDLES_OFFSET: usize = 3;
const COMMAND_COMPLETE_NUM_PACKETS_OFFSET: usize = 3;
const HCI_EVENT_MINIMUM_LENGTH: usize = HciConstants::HCI_EVENT_LENGTH_OFFSET + 1;
const BLE_MINIMUM_EVENT_SUB_CODE_FOR_RESCUE: u8 = 0x01;
const BLE_MAXIMUM_EVENT_SUB_CODE_FOR_RESCUE: u8 = 0x29;

impl HciPacketRescuer {
    pub fn new(
        connection_tracker: Option<Arc<dyn ConnectionStateTracker>>,
        vendor_validator: Option<Arc<dyn VendorPacketValidator>>,
    ) -> Self {
        Self {
            connection_tracker,
            vendor_validator: vendor_validator
                .unwrap_or_else(|| Arc::new(DefaultVendorPacketValidator)),
        }
    }

    fn get_standard_event_param_len(&self, event_code: EventCode) -> Option<u8> {
        match event_code {
            EventCode::CommandStatus => Some(0x04),
            EventCode::ConnectionComplete => Some(0x0B),
            EventCode::ConnectionRequest => Some(0x0A),
            EventCode::DisconnectionComplete => Some(0x04),
            EventCode::ReadRemoteVersionInformationComplete => Some(0x08),
            EventCode::QosSetupComplete => Some(0x15),
            EventCode::RoleChange => Some(0x08),
            EventCode::ModeChange => Some(0x06),
            EventCode::LinkKeyRequest => Some(0x06),
            EventCode::MaxSlotsChange => Some(0x03),
            EventCode::ReadRemoteExtendedFeaturesComplete => Some(0x0D),
            EventCode::SniffSubrating => Some(0x0B),
            EventCode::EncryptionKeyRefreshComplete => Some(0x03),
            EventCode::LinkSupervisionTimeoutChanged => Some(0x04),
            EventCode::EnhancedFlushComplete => Some(0x02),
            _ => None,
        }
    }

    fn verify_event_code_and_its_param_length(&self, data: &[u8], event_code: EventCode) -> bool {
        let length = data.len();
        if length <= 1 {
            return false;
        }
        let payload = data.get(1..).unwrap_or_default();
        let payload_len = payload.len();

        if HciConstants::HCI_EVENT_LENGTH_OFFSET >= payload_len {
            return false;
        }

        // The parameter length byte must match the remaining data length.
        let Some(&param_len_byte) = payload.get(HciConstants::HCI_EVENT_LENGTH_OFFSET) else {
            return false;
        };
        let param_len = param_len_byte as usize;
        if param_len != payload_len.saturating_sub(HCI_EVENT_MINIMUM_LENGTH) {
            return false;
        }

        match event_code {
            EventCode::BleMeta => {
                if HciConstants::HCI_BLE_EVENT_SUB_CODE_OFFSET >= payload_len {
                    return false;
                }
                let Some(&sub_event_code) =
                    payload.get(HciConstants::HCI_BLE_EVENT_SUB_CODE_OFFSET)
                else {
                    return false;
                };
                sub_event_code >= BLE_MINIMUM_EVENT_SUB_CODE_FOR_RESCUE
                    && sub_event_code <= BLE_MAXIMUM_EVENT_SUB_CODE_FOR_RESCUE
            }
            EventCode::VendorSpecific => self.vendor_validator.is_valid_vendor_specific_event(data),
            EventCode::NumberOfCompletedPackets => {
                if NUMBER_OF_COMPLETED_PACKETS_NUM_HANDLES_OFFSET >= length {
                    return false;
                }
                let Some(&num_handles_byte) =
                    data.get(NUMBER_OF_COMPLETED_PACKETS_NUM_HANDLES_OFFSET)
                else {
                    return false;
                };
                let num_handles = num_handles_byte as usize;
                if let Some(ref tracker) = self.connection_tracker {
                    num_handles <= tracker.connection_handle_count()
                } else {
                    false
                }
            }
            EventCode::CommandComplete => {
                if COMMAND_COMPLETE_NUM_PACKETS_OFFSET >= length {
                    return false;
                }
                let Some(&num_packets) = data.get(COMMAND_COMPLETE_NUM_PACKETS_OFFSET) else {
                    return false;
                };
                num_packets == 0x01
            }
            standard_code => {
                if let Some(expected_len) = self.get_standard_event_param_len(standard_code) {
                    payload.get(HciConstants::HCI_EVENT_LENGTH_OFFSET).copied()
                        == Some(expected_len)
                } else {
                    false
                }
            }
        }
    }

    fn is_probably_valid_acl_packet(&self, data: &[u8]) -> bool {
        if ACL_PACKET_REQUIRED_LENGTH > data.len() {
            return false;
        }
        // ACL Packet Rule: Check if handle is active.
        // byte 0   : ACL Packet Type (0x02) - already verified by caller.
        // byte 1, 2: Connection Handle (12 bits handle, 4 bits boundary flags).
        let Some(&byte1) = data.get(1) else {
            return false;
        };
        let Some(&byte2) = data.get(2) else {
            return false;
        };
        let raw_handle = u16::from_le_bytes([byte1, byte2]);
        let connect_handle = raw_handle & 0x0FFF;

        if let Some(ref tracker) = self.connection_tracker {
            tracker.is_connected(connect_handle)
        } else {
            false
        }
    }

    fn is_probably_valid_thread_packet(&self, data: &[u8]) -> bool {
        if THREAD_PACKET_REQUIRED_LENGTH > data.len() {
            return false;
        }
        // Thread Packet Rule: Check fixed patterns.
        // byte 1, 2: Fixed value (0x00).
        // byte 5   : Value in range [0x80, 0x8f].
        let Some(&byte1) = data.get(1) else {
            return false;
        };
        let Some(&byte2) = data.get(2) else {
            return false;
        };
        let Some(&byte5) = data.get(5) else {
            return false;
        };
        byte1 == 0x00 && byte2 == 0x00 && (byte5 & 0xF0) == 0x80
    }

    pub fn is_valid_hci_packet(&self, data: &[u8]) -> bool {
        if data.is_empty() {
            return false;
        }

        let Some(&raw_type) = data.get(0) else {
            return false;
        };
        let Ok(hci_packet_type) = HciPacketType::try_from(raw_type) else {
            return false;
        };

        match hci_packet_type {
            HciPacketType::AclData => self.is_probably_valid_acl_packet(data),
            HciPacketType::ThreadData => self.is_probably_valid_thread_packet(data),
            HciPacketType::Event => {
                if data.len() <= 1 {
                    return false;
                }
                let payload = data.get(1..).unwrap_or_default();
                if payload.len() <= HciConstants::HCI_EVENT_CODE_OFFSET {
                    return false;
                }
                let Some(&raw_code) = payload.get(HciConstants::HCI_EVENT_CODE_OFFSET) else {
                    return false;
                };
                if let Ok(event_code) = EventCode::try_from(raw_code) {
                    self.verify_event_code_and_its_param_length(data, event_code)
                } else {
                    false
                }
            }
            _ => false,
        }
    }

    pub fn find_valid_packet_offset(&self, data: &[u8]) -> usize {
        (0..data.len())
            .find(|&offset| {
                let sub_slice = data.get(offset..).unwrap_or_default();
                self.is_valid_hci_packet(sub_slice)
            })
            .unwrap_or(data.len())
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use googletest::prelude::*;
    use mockall::predicate as mock_pred;

    #[googletest::test]
    fn test_empty_data_returns_false() {
        // Given: An empty byte slice and a rescuer.
        let rescuer = HciPacketRescuer::new(None, None);
        let data = [];

        // When: is_valid_hci_packet is called.
        let result = rescuer.is_valid_hci_packet(&data);

        // Then: It returns false.
        expect_that!(result, eq(false));
    }

    #[googletest::test]
    fn test_invalid_packet_type_returns_false() {
        // Given: A packet with an invalid type byte (0xFF) and a rescuer.
        let rescuer = HciPacketRescuer::new(None, None);
        let data = [0xFF, 0x00, 0x00];

        // When: is_valid_hci_packet is called.
        let result = rescuer.is_valid_hci_packet(&data);

        // Then: It returns false.
        expect_that!(result, eq(false));
    }

    #[googletest::test]
    fn test_acl_packet_too_short_returns_false() {
        // Given: An ACL packet that is too short (2 bytes) and a rescuer.
        let rescuer = HciPacketRescuer::new(None, None);
        let data = [0x02, 0x01]; // Type ACL, but only 2 bytes.

        // When: is_valid_hci_packet is called.
        let result = rescuer.is_valid_hci_packet(&data);

        // Then: It returns false.
        expect_that!(result, eq(false));
    }

    #[googletest::test]
    fn test_acl_packet_no_tracker_returns_false() {
        // Given: A valid ACL packet structure but no connection tracker in rescuer.
        let rescuer = HciPacketRescuer::new(None, None);
        let data = [0x02, 0x01, 0x00]; // Handle 0x0001.

        // When: is_valid_hci_packet is called.
        let result = rescuer.is_valid_hci_packet(&data);

        // Then: It returns false.
        expect_that!(result, eq(false));
    }

    #[googletest::test]
    fn test_acl_packet_tracker_connected_returns_true() {
        // Given: A connection tracker with handle 1 connected, and an ACL packet for handle 1.
        let mut tracker = MockConnectionStateTracker::new();
        tracker.expect_is_connected().with(mock_pred::eq(1)).returning(|_| true);
        tracker.expect_connection_handle_count().returning(|| 1);
        let rescuer = HciPacketRescuer::new(Some(Arc::new(tracker)), None);
        let data = [0x02, 0x01, 0x00]; // Handle 1.

        // When: is_valid_hci_packet is called.
        let result = rescuer.is_valid_hci_packet(&data);

        // Then: It returns true.
        expect_that!(result, eq(true));
    }

    #[googletest::test]
    fn test_acl_packet_tracker_not_connected_returns_false() {
        // Given: A connection tracker with handle 1 connected, but ACL packet is for handle 2.
        let mut tracker = MockConnectionStateTracker::new();
        tracker.expect_is_connected().with(mock_pred::eq(2)).returning(|_| false);
        tracker.expect_connection_handle_count().returning(|| 1);
        let rescuer = HciPacketRescuer::new(Some(Arc::new(tracker)), None);
        let data = [0x02, 0x02, 0x00]; // Handle 2.

        // When: is_valid_hci_packet is called.
        let result = rescuer.is_valid_hci_packet(&data);

        // Then: It returns false.
        expect_that!(result, eq(false));
    }

    #[googletest::test]
    fn test_thread_packet_too_short_returns_false() {
        // Given: A Thread packet that is too short (5 bytes) and a rescuer.
        let rescuer = HciPacketRescuer::new(None, None);
        let data = [0x70, 0x00, 0x00, 0x01, 0x02];

        // When: is_valid_hci_packet is called.
        let result = rescuer.is_valid_hci_packet(&data);

        // Then: It returns false.
        expect_that!(result, eq(false));
    }

    #[googletest::test]
    fn test_thread_packet_invalid_fixed_patterns_returns_false() {
        // Given: A Thread packet with invalid fixed patterns (byte 1 is 0x01 instead of 0x00).
        let rescuer = HciPacketRescuer::new(None, None);
        let data = [0x70, 0x01, 0x00, 0x01, 0x02, 0x85];

        // When: is_valid_hci_packet is called.
        let result = rescuer.is_valid_hci_packet(&data);

        // Then: It returns false.
        expect_that!(result, eq(false));
    }

    #[googletest::test]
    fn test_thread_packet_valid_returns_true() {
        // Given: A valid Thread packet.
        let rescuer = HciPacketRescuer::new(None, None);
        let data = [0x70, 0x00, 0x00, 0x01, 0x02, 0x85];

        // When: is_valid_hci_packet is called.
        let result = rescuer.is_valid_hci_packet(&data);

        // Then: It returns true.
        expect_that!(result, eq(true));
    }

    #[googletest::test]
    fn test_event_packet_too_short_returns_false() {
        // Given: An Event packet that is too short (only 1 byte, which is just the type).
        let rescuer = HciPacketRescuer::new(None, None);
        let data = [0x04];

        // When: is_valid_hci_packet is called.
        let result = rescuer.is_valid_hci_packet(&data);

        // Then: It returns false.
        expect_that!(result, eq(false));
    }

    #[googletest::test]
    fn test_event_packet_command_complete_valid_returns_true() {
        // Given: A valid Command Complete Event packet.
        let rescuer = HciPacketRescuer::new(None, None);
        let data = [0x04, 0x0E, 0x04, 0x01, 0x02, 0x03, 0x04];

        // When: is_valid_hci_packet is called.
        let result = rescuer.is_valid_hci_packet(&data);

        // Then: It returns true.
        expect_that!(result, eq(true));
    }

    #[googletest::test]
    fn test_event_packet_command_complete_invalid_num_packets_returns_false() {
        // Given: A Command Complete Event packet with invalid num_packets (0x02 instead of 0x01).
        let rescuer = HciPacketRescuer::new(None, None);
        let data = [0x04, 0x0E, 0x04, 0x02, 0x02, 0x03, 0x04];

        // When: is_valid_hci_packet is called.
        let result = rescuer.is_valid_hci_packet(&data);

        // Then: It returns false.
        expect_that!(result, eq(false));
    }

    #[googletest::test]
    fn test_event_packet_ble_meta_valid_returns_true() {
        // Given: A valid BLE Meta Event packet.
        let rescuer = HciPacketRescuer::new(None, None);
        let data = [0x04, 0x3E, 0x03, 0x01, 0x02, 0x03];

        // When: is_valid_hci_packet is called.
        let result = rescuer.is_valid_hci_packet(&data);

        // Then: It returns true.
        expect_that!(result, eq(true));
    }

    #[googletest::test]
    fn test_event_packet_ble_meta_invalid_sub_code_returns_false() {
        // Given: A BLE Meta Event packet with invalid sub event code (0x00).
        let rescuer = HciPacketRescuer::new(None, None);
        let data = [0x04, 0x3E, 0x03, 0x00, 0x02, 0x03];

        // When: is_valid_hci_packet is called.
        let result = rescuer.is_valid_hci_packet(&data);

        // Then: It returns false.
        expect_that!(result, eq(false));
    }

    #[googletest::test]
    fn test_event_packet_number_of_completed_packets_valid_returns_true() {
        // Given: A tracker with 2 handles, and a Number of Completed Packets event with 2 handles.
        let mut tracker = MockConnectionStateTracker::new();
        tracker.expect_connection_handle_count().returning(|| 2);
        let rescuer = HciPacketRescuer::new(Some(Arc::new(tracker)), None);
        let data = [0x04, 0x13, 0x05, 0x02, 0x00, 0x00, 0x00, 0x00];

        // When: is_valid_hci_packet is called.
        let result = rescuer.is_valid_hci_packet(&data);

        // Then: It returns true.
        expect_that!(result, eq(true));
    }

    #[googletest::test]
    fn test_event_packet_number_of_completed_packets_too_many_handles_returns_false() {
        // Given: A tracker with 1 handle, but event has 2 handles.
        let mut tracker = MockConnectionStateTracker::new();
        tracker.expect_connection_handle_count().returning(|| 1);
        let rescuer = HciPacketRescuer::new(Some(Arc::new(tracker)), None);
        let data = [0x04, 0x13, 0x05, 0x02, 0x00, 0x00, 0x00, 0x00];

        // When: is_valid_hci_packet is called.
        let result = rescuer.is_valid_hci_packet(&data);

        // Then: It returns false.
        expect_that!(result, eq(false));
    }

    #[googletest::test]
    fn test_event_packet_vendor_specific_valid_returns_true() {
        // Given: A vendor validator that recognizes a specific packet, and that packet.
        let data = vec![0x04, 0xFF, 0x02, 0x01, 0x02];
        let mut validator = MockVendorPacketValidator::new();
        let data_capture = data.clone();
        validator
            .expect_is_valid_vendor_specific_event()
            .withf(move |arg| arg == data_capture.as_slice())
            .returning(|_| true);
        let rescuer = HciPacketRescuer::new(None, Some(Arc::new(validator)));

        // When: is_valid_hci_packet is called.
        let result = rescuer.is_valid_hci_packet(&data);

        // Then: It returns true.
        expect_that!(result, eq(true));
    }

    #[googletest::test]
    fn test_event_packet_standard_valid_returns_true() {
        // Given: A valid Connection Complete Event.
        let rescuer = HciPacketRescuer::new(None, None);
        let data =
            [0x04, 0x03, 0x0B, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00];

        // When: is_valid_hci_packet is called.
        let result = rescuer.is_valid_hci_packet(&data);

        // Then: It returns true.
        expect_that!(result, eq(true));
    }

    #[googletest::test]
    fn test_event_packet_standard_invalid_length_returns_false() {
        // Given: A Connection Complete Event with invalid length (0x0A instead of 0x0B).
        let rescuer = HciPacketRescuer::new(None, None);
        let data = [0x04, 0x03, 0x0A, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00];

        // When: is_valid_hci_packet is called.
        let result = rescuer.is_valid_hci_packet(&data);

        // Then: It returns false.
        expect_that!(result, eq(false));
    }

    #[googletest::test]
    fn test_find_valid_packet_offset_at_start() {
        // Given: A data stream starting with a valid Thread packet.
        let rescuer = HciPacketRescuer::new(None, None);
        let data = [0x70, 0x00, 0x00, 0x01, 0x02, 0x85, 0xFF, 0xFF];

        // When: find_valid_packet_offset is called.
        let offset = rescuer.find_valid_packet_offset(&data);

        // Then: It returns 0.
        expect_that!(offset, eq(0));
    }

    #[googletest::test]
    fn test_find_valid_packet_offset_with_offset() {
        // Given: A data stream with some garbage at the start, followed by a valid Thread packet.
        let rescuer = HciPacketRescuer::new(None, None);
        let data = [0xFF, 0xFF, 0x70, 0x00, 0x00, 0x01, 0x02, 0x85];

        // When: find_valid_packet_offset is called.
        let offset = rescuer.find_valid_packet_offset(&data);

        // Then: It returns 2.
        expect_that!(offset, eq(2));
    }

    #[googletest::test]
    fn test_find_valid_packet_offset_not_found() {
        // Given: A data stream with no valid packets.
        let rescuer = HciPacketRescuer::new(None, None);
        let data = [0xFF, 0xFF, 0xFF];

        // When: find_valid_packet_offset is called.
        let offset = rescuer.find_valid_packet_offset(&data);

        // Then: It returns the length of the data.
        expect_that!(offset, eq(3));
    }
}
