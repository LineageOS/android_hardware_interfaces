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

use crate::BluetoothAddress;
use crate::transport::TransportType;
use crate::types::{
    BleMetaEventSubCode, CommandOpCode, EventCode, EventResultCode, GoogleEventSubCode,
    HciConstants, HciPacketType, PacketDestination, PacketSource,
};
use crate::util::Pooled;
use std::ops::Deref;
use std::sync::Arc;
use std::sync::atomic::{AtomicI32, AtomicU8, Ordering};
use std::{fmt, result};
use thiserror::Error;

enum PayloadContainer {
    Standard(Vec<u8>),
    Pooled(Pooled<Vec<u8>>),
}

impl Deref for PayloadContainer {
    type Target = [u8];
    fn deref(&self) -> &Self::Target {
        match self {
            PayloadContainer::Standard(vec) => vec.as_slice(),
            PayloadContainer::Pooled(pooled) => {
                if pooled.is_empty() {
                    &[]
                } else {
                    pooled.get(1..).unwrap_or(&[])
                }
            }
        }
    }
}

/// Internal data structure for HalPacket.
/// Using Arc for cheap cloning and thread-safe sharing.
struct PacketData {
    packet_type_byte: u8,
    payload: PayloadContainer,
    destination: AtomicU8,
    source: AtomicU8,
    transport: AtomicI32,
}

/// Represents a Bluetooth HAL packet.
/// Uses the "Inner Pattern" with Arc to allow cheap cloning and shared state.
///
/// Packet dereferences to its payload (the data bytes after the HCI type byte).
/// Indexing starts at 0 for the first byte of the payload.
#[derive(Clone)]
pub struct Packet {
    inner: Arc<PacketData>,
}

impl Deref for Packet {
    type Target = [u8];

    /// Returns a reference to the packet payload.
    fn deref(&self) -> &Self::Target {
        &self.inner.payload
    }
}

impl PartialEq for Packet {
    fn eq(&self, other: &Self) -> bool {
        self.get_type_byte() == other.get_type_byte() && self.get_payload() == other.get_payload()
    }
}

impl Eq for Packet {}

/// Errors that can occur during packet construction or parsing.
#[derive(Debug, Error, PartialEq, Eq)]
pub enum PacketError {
    #[error("Packet data is empty")]
    EmptyData,
}

pub type Result<T> = result::Result<T, PacketError>;

impl TryFrom<Vec<u8>> for Packet {
    type Error = PacketError;

    /// Creates a Packet from a raw vector of bytes.
    ///
    /// The first byte of the data MUST be the HCI packet type.
    /// Returns `Ok(Packet)` if valid, or `Err(PacketError)` if empty.
    fn try_from(mut data: Vec<u8>) -> result::Result<Self, Self::Error> {
        if data.is_empty() {
            return Err(PacketError::EmptyData);
        }

        // Extract raw packet type byte (Lossless)
        let packet_type_byte = data.remove(0);

        Ok(Self {
            inner: Arc::new(PacketData {
                packet_type_byte,
                payload: PayloadContainer::Standard(data),
                destination: AtomicU8::new(PacketDestination::None.into()),
                source: AtomicU8::new(PacketSource::None.into()),
                transport: AtomicI32::new(TransportType::Default.into()),
            }),
        })
    }
}

/// Type alias for packet routing callbacks.
pub type PacketCallback = Box<dyn Fn(Packet) + Send + Sync>;

impl Packet {
    /// The number of bytes to show in the default Display representation.
    pub const PARTIAL_STRING_SIZE: usize = 16;

    // --- Constructors ---

    /// Creates a Packet with a specific HCI packet type and its payload.
    ///
    /// This is the preferred way to create outgoing packets. It is zero-copy
    /// and avoids re-allocating the payload vector.
    /// Returns a new `Packet` instance.
    pub fn new(packet_type: HciPacketType, payload: Vec<u8>) -> Self {
        Self {
            inner: Arc::new(PacketData {
                packet_type_byte: packet_type.into(),
                payload: PayloadContainer::Standard(payload),
                destination: AtomicU8::new(PacketDestination::None.into()),
                source: AtomicU8::new(PacketSource::None.into()),
                transport: AtomicI32::new(TransportType::Default.into()),
            }),
        }
    }

    pub fn from_pooled(data: Pooled<Vec<u8>>) -> Self {
        let packet_type_byte = data.get(0).copied().unwrap_or(0);
        Self {
            inner: Arc::new(PacketData {
                packet_type_byte,
                payload: PayloadContainer::Pooled(data),
                destination: AtomicU8::new(PacketDestination::None.into()),
                source: AtomicU8::new(PacketSource::None.into()),
                transport: AtomicI32::new(TransportType::Default.into()),
            }),
        }
    }

    // --- Primary Public Accessors ---

    /// Supports getting two bytes starting at an offset in little endian.
    ///
    /// Offset is relative to the start of the payload.
    /// Returns `Some(u16)` if the read is in bounds, or `None` otherwise.
    pub fn at_u16_le(&self, offset: usize) -> Option<u16> {
        let bytes = self.get(offset..offset + 2)?;
        Some(u16::from_le_bytes(bytes.try_into().ok()?))
    }

    /// Supports getting eight bytes starting at an offset in little endian.
    ///
    /// Offset is relative to the start of the payload.
    /// Returns `Some(u64)` if the read is in bounds, or `None` otherwise.
    pub fn at_u64_le(&self, offset: usize) -> Option<u64> {
        let bytes = self.get(offset..offset + 8)?;
        Some(u64::from_le_bytes(bytes.try_into().ok()?))
    }

    /// Gets the HCI type of the packet as a type-safe enum.
    ///
    /// If the raw type byte is not recognized, returns `HciPacketType::Unknown`.
    /// Returns the `HciPacketType` enum value.
    pub fn get_type(&self) -> HciPacketType {
        HciPacketType::try_from(self.inner.packet_type_byte).unwrap_or(HciPacketType::Unknown)
    }

    /// Gets the raw HCI type byte of the packet.
    ///
    /// This is guaranteed to be the exact byte received from the hardware or stack.
    /// Returns the raw `u8` value.
    pub fn get_type_byte(&self) -> u8 {
        self.inner.packet_type_byte
    }

    /// Gets the payload of the packet (everything after the Type byte).
    /// Returns a reference to the payload byte slice.
    pub fn get_payload(&self) -> &[u8] {
        &self.inner.payload
    }

    /// Gets the final destination of the packet.
    /// Returns the `PacketDestination` enum value.
    pub fn get_destination(&self) -> PacketDestination {
        PacketDestination::try_from(self.inner.destination.load(Ordering::SeqCst))
            .unwrap_or(PacketDestination::None)
    }

    /// Sets the final destination of the packet.
    ///
    /// # Note
    /// It is **not recommended** to use this API directly. The destination
    /// of the packet will be set once it is processed by the HAL.
    pub fn set_destination(&self, destination: PacketDestination) {
        self.inner.destination.store(destination.into(), Ordering::SeqCst);
    }

    /// Gets the source of the packet.
    /// Returns the `PacketSource` enum value.
    pub fn get_source(&self) -> PacketSource {
        PacketSource::try_from(self.inner.source.load(Ordering::SeqCst))
            .unwrap_or(PacketSource::None)
    }

    /// Sets the source of the packet.
    ///
    /// # Note
    /// It is **not recommended** to use this API directly. The source
    /// of the packet will be set once it is processed by the HAL.
    pub fn set_source(&self, source: PacketSource) {
        self.inner.source.store(source.into(), Ordering::SeqCst);
    }

    /// Gets the transport type of the packet.
    /// Returns the `TransportType` enum value.
    pub fn get_transport(&self) -> TransportType {
        TransportType::try_from(self.inner.transport.load(Ordering::SeqCst))
            .unwrap_or(TransportType::Unknown)
    }

    /// Sets the transport type of the packet.
    pub fn set_transport(&self, transport: TransportType) {
        self.inner.transport.store(transport.into(), Ordering::SeqCst);
    }

    /// Gets the Bluetooth address from the payload at a given offset.
    /// Returns `Some(BluetoothAddress)` if the read is in bounds, or `None` otherwise.
    pub fn get_bluetooth_address_at(&self, offset: usize) -> Option<BluetoothAddress> {
        self.get(offset..offset + 6).and_then(|slice| {
            let bytes: [u8; 6] = slice.try_into().ok()?;
            Some(BluetoothAddress::from_le_bytes(bytes))
        })
    }

    // --- HCI Command Helpers ---

    /// Checks if the packet is a HCI command.
    /// Returns `true` if it is a command, `false` otherwise.
    pub fn is_hci_command(&self) -> bool {
        self.get_type() == HciPacketType::Command
    }

    /// Gets the command opcode of the packet if it is a HCI command.
    /// Returns `Some(u16)` opcode if valid, or `None` if not a command or too short.
    pub fn get_hci_command_opcode(&self) -> Option<u16> {
        if !self.is_hci_command() {
            return None;
        }
        self.at_u16_le(HciConstants::HCI_COMMAND_OPCODE_OFFSET)
    }

    /// Checks if the packet is a vendor HCI command.
    /// Returns `true` if it is vendor specific, `false` otherwise.
    pub fn is_vendor_specific_command(&self) -> bool {
        self.get_hci_command_opcode().map_or(false, |opcode| {
            (opcode & u16::from(CommandOpCode::VendorSpecific))
                == u16::from(CommandOpCode::VendorSpecific)
        })
    }

    // --- HCI Event Helpers ---

    /// Checks if the packet is a HCI event.
    /// Returns `true` if it is an event, `false` otherwise.
    pub fn is_hci_event(&self) -> bool {
        self.get_type() == HciPacketType::Event
    }

    /// Gets the event code of the packet if it is a HCI event.
    /// Returns `Some(u8)` event code if valid, or `None` if not an event.
    pub fn get_event_code(&self) -> Option<u8> {
        if !self.is_hci_event() {
            return None;
        }
        self.get(HciConstants::HCI_EVENT_CODE_OFFSET).copied()
    }

    /// Checks if the packet is a vendor HCI event.
    /// Returns `true` if it is vendor specific, `false` otherwise.
    pub fn is_vendor_specific_event(&self) -> bool {
        self.get_event_code() == Some(u8::from(EventCode::VendorSpecific))
    }

    /// Checks if the packet is a command complete event.
    /// Returns `true` if it is a command complete event, `false` otherwise.
    pub fn is_hci_command_complete(&self) -> bool {
        (self.get_event_code() == Some(u8::from(EventCode::CommandComplete)))
            && (self.len() >= HciConstants::HCI_COMMAND_COMPLETE_COMMAND_OPCODE_OFFSET + 2)
    }

    /// Checks if the packet is a command status event.
    /// Returns `true` if it is a command status event, `false` otherwise.
    pub fn is_hci_command_status(&self) -> bool {
        (self.get_event_code() == Some(u8::from(EventCode::CommandStatus)))
            && (self.len() >= HciConstants::HCI_COMMAND_STATUS_COMMAND_OPCODE_OFFSET + 2)
    }

    /// Gets the command opcode from a command complete event.
    /// Returns `Some(u16)` opcode if valid, or `None` otherwise.
    pub fn get_hci_command_complete_opcode(&self) -> Option<u16> {
        if !self.is_hci_command_complete() {
            return None;
        }
        self.at_u16_le(HciConstants::HCI_COMMAND_COMPLETE_COMMAND_OPCODE_OFFSET)
    }

    /// Gets the command opcode from a command status event.
    /// Returns `Some(u16)` opcode if valid, or `None` otherwise.
    pub fn get_hci_command_status_opcode(&self) -> Option<u16> {
        if !self.is_hci_command_status() {
            return None;
        }
        self.at_u16_le(HciConstants::HCI_COMMAND_STATUS_COMMAND_OPCODE_OFFSET)
    }

    /// Gets the event result if the packet is a command complete event.
    /// Returns `Some(EventResultCode)` if valid, or `None` otherwise.
    pub fn get_hci_command_complete_result(&self) -> Option<EventResultCode> {
        if !self.is_hci_command_complete() {
            return None;
        }
        self.get(HciConstants::HCI_COMMAND_COMPLETE_RESULT_OFFSET)
            .and_then(|&b| EventResultCode::try_from(b).ok())
    }

    /// Gets the event result if the packet is a command complete event.
    /// Returns `Some(EventResultCode)` if valid, or `None` otherwise.
    pub fn get_hci_command_status_result(&self) -> Option<EventResultCode> {
        if !self.is_hci_command_status() {
            return None;
        }
        self.get(HciConstants::HCI_COMMAND_STATUS_RESULT_OFFSET)
            .and_then(|&b| EventResultCode::try_from(b).ok())
    }

    /// Checks if the packet is a Google-defined vendor event.
    /// Returns `true` if it is a Google event, `false` otherwise.
    pub fn is_google_event(&self) -> bool {
        if !self.is_vendor_specific_event() {
            return false;
        }
        self.get(HciConstants::HCI_VENDOR_SPECIFIC_EVENT_SUB_CODE_OFFSET)
            .and_then(|&b| GoogleEventSubCode::try_from(b).ok())
            .is_some()
    }

    /// Gets the Google event sub-code if the packet is a Google vendor event.
    /// Returns `Some(GoogleEventSubCode)` if valid, or `None` otherwise.
    pub fn get_google_event_sub_code(&self) -> Option<GoogleEventSubCode> {
        if !self.is_vendor_specific_event() {
            return None;
        }
        self.get(HciConstants::HCI_VENDOR_SPECIFIC_EVENT_SUB_CODE_OFFSET)
            .and_then(|&b| GoogleEventSubCode::try_from(b).ok())
    }

    /// Checks if the packet is a BLE meta event.
    /// Returns `true` if it is a BLE meta event, `false` otherwise.
    pub fn is_ble_meta_event(&self) -> bool {
        self.get_event_code() == Some(u8::from(EventCode::BleMeta))
    }

    /// Gets the BLE sub-event code if the packet is a BLE meta event.
    /// Returns `Some(BleMetaEventSubCode)` if valid, or `None` otherwise.
    pub fn get_ble_meta_event_sub_code(&self) -> Option<BleMetaEventSubCode> {
        if !self.is_ble_meta_event() {
            return None;
        }
        self.get(HciConstants::HCI_BLE_EVENT_SUB_CODE_OFFSET)
            .and_then(|&b| BleMetaEventSubCode::try_from(b).ok())
    }

    // --- Internal Helpers ---

    /// Formats the packet as a hex string with an optional truncation limit.
    fn to_string_internal(&self, limit: Option<usize>) -> String {
        let actual_len = self.len() + 1; // Include type byte
        let display_len = limit.map_or(actual_len, |l| std::cmp::min(actual_len, l));

        let mut output = String::with_capacity(display_len * 3 + 10);
        output.push('[');

        let hex_chars = b"0123456789ABCDEF";
        for i in 0..display_len {
            if i > 0 {
                output.push(' ');
            }
            let byte = if i == 0 { self.inner.packet_type_byte } else { self.inner.payload[i - 1] };
            output.push(hex_chars[(byte >> 4) as usize] as char);
            output.push(hex_chars[(byte & 0x0F) as usize] as char);
        }

        if actual_len > display_len {
            output.push_str("...");
        }
        output.push(']');
        output
    }
}

impl fmt::Display for Packet {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        write!(f, "{}", self.to_string_internal(Some(Self::PARTIAL_STRING_SIZE)))
    }
}

impl fmt::Debug for Packet {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        write!(f, "{}", self.to_string_internal(None))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn test_packet_constructor_with_type() {
        let p = Packet::new(HciPacketType::Command, vec![0x01, 0x02]);
        assert_eq!(p.get_type(), HciPacketType::Command);
        assert_eq!(p.get_type_byte(), 0x01);
        assert_eq!(p[0], 0x01); // First byte of payload
        assert_eq!(p.len(), 2); // Payload length only
    }

    #[test]
    fn test_packet_indexing() -> Result<()> {
        let p = Packet::try_from(vec![0x01, 0x02, 0x03, 0x04])?;
        // Index 0 is first payload byte (0x02)
        assert_eq!(p[0], 0x02);
        assert_eq!(p[2], 0x04);

        // Range access
        assert_eq!(&p[0..2], &[0x02, 0x03]);
        Ok(())
    }

    #[test]
    fn test_packet_at_u16() -> Result<()> {
        let p = Packet::try_from(vec![0x01, 0x02, 0x03, 0x04, 0x05])?;
        // Index 0: 0x02, Index 1: 0x03 -> 0x0302
        assert_eq!(p.at_u16_le(0), Some(0x0302));
        // Index 2: 0x04, Index 3: 0x05 -> 0x0504
        assert_eq!(p.at_u16_le(2), Some(0x0504));
        // Out of bounds
        assert_eq!(p.at_u16_le(3), None);
        Ok(())
    }

    #[test]
    fn test_packet_at_u64() -> Result<()> {
        let p = Packet::try_from(vec![0x01, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08])?;
        assert_eq!(p.at_u64_le(0), Some(0x0807060504030201));
        assert_eq!(p.at_u64_le(1), None);
        Ok(())
    }

    #[test]
    fn test_get_payload() {
        let p = Packet::new(HciPacketType::Command, vec![0xAA, 0xBB]);
        assert_eq!(p.get_payload(), &[0xAA, 0xBB]);
    }

    #[test]
    fn test_get_bluetooth_address_at() -> Result<()> {
        // [Type(Event), Code(0x04), Len(0x0a), Addr(6), ...]
        let data =
            vec![0x04, 0x04, 0x0a, 0xcb, 0x24, 0x60, 0xc8, 0x8b, 0x08, 0x0c, 0x42, 0x5a, 0x01];
        let p = Packet::try_from(data)?;

        let expected = BluetoothAddress::from_le_bytes([0xcb, 0x24, 0x60, 0xc8, 0x8b, 0x08]);
        // Offset 2 in payload is where address starts
        assert_eq!(p.get_bluetooth_address_at(2), Some(expected));
        Ok(())
    }

    #[test]
    fn test_hci_command_helpers() -> Result<()> {
        // HCI Reset
        let p = Packet::try_from(vec![0x01, 0x03, 0x0c, 0x00])?;
        assert!(p.is_hci_command());
        assert_eq!(p.get_hci_command_opcode(), Some(0x0c03));
        Ok(())
    }

    #[test]
    fn test_hci_command_status() -> Result<()> {
        // [Type(Event), Code(Status), Len(4), Result(0x00), Num(1), Op1(0x01), Op2(0x0c)]
        let data = vec![0x04, 0x0f, 0x04, 0x00, 0x01, 0x01, 0x0c];
        let p = Packet::try_from(data)?;

        assert!(p.is_hci_command_status());
        assert_eq!(p.get_hci_command_status_opcode(), Some(0x0c01));
        assert_eq!(p.get_hci_command_status_result(), Some(EventResultCode::Success));
        Ok(())
    }

    #[test]
    fn test_debug_format() -> Result<()> {
        let p = Packet::try_from(vec![0x01, 0x0A, 0xFF])?;
        let debug_str = format!("{:?}", p);
        assert_eq!(debug_str, "[01 0A FF]");
        Ok(())
    }

    #[test]
    fn test_google_event_helpers() -> Result<()> {
        // [Type(Event), Code(Vendor), Len(2), SubCode(Bqr)]
        let data = vec![0x04, 0xff, 0x02, 0x58];
        let p = Packet::try_from(data)?;

        assert!(p.is_google_event());
        assert_eq!(p.get_google_event_sub_code(), Some(GoogleEventSubCode::BqrEvent));
        Ok(())
    }

    #[test]
    fn test_ble_meta_event_helpers() -> Result<()> {
        // [Type(Event), Code(BleMeta), Len(2), SubCode(0x01)]
        let data = vec![0x04, 0x3e, 0x02, 0x01];
        let p = Packet::try_from(data)?;

        assert!(p.is_ble_meta_event());
        assert_eq!(p.get_ble_meta_event_sub_code(), Some(BleMetaEventSubCode::ConnectionComplete));
        Ok(())
    }

    #[test]
    fn test_packet_destination_source() -> Result<()> {
        let p = Packet::try_from(vec![0x01, 0x02])?;

        // Test all destinations
        for i in 0..=3 {
            if let Ok(dest) = PacketDestination::try_from(i) {
                p.set_destination(dest);
                assert_eq!(p.get_destination(), dest);
            }
        }

        // Test all sources
        for i in 0..=2 {
            if let Ok(src) = PacketSource::try_from(i) {
                p.set_source(src);
                assert_eq!(p.get_source(), src);
            }
        }
        Ok(())
    }
    #[test]
    fn test_packet_transport() -> Result<()> {
        let p = Packet::try_from(vec![0x01, 0x02])?;
        assert_eq!(p.get_transport(), TransportType::Default);

        p.set_transport(TransportType::UartH4);
        assert_eq!(p.get_transport(), TransportType::UartH4);
        Ok(())
    }
    #[test]
    fn test_packet_to_string() -> Result<()> {
        let p = Packet::try_from(vec![0x01, 0x0A, 0xFF])?;
        assert_eq!(p.to_string_internal(Some(10)), "[01 0A FF]");
        Ok(())
    }

    #[test]
    fn test_packet_error_cases() -> Result<()> {
        assert_eq!(Packet::try_from(vec![]), Err(PacketError::EmptyData));

        // Unrecognized packet types succeed and preserve the raw byte
        let p = Packet::try_from(vec![0xFE, 0x01])?;
        assert_eq!(p.get_type(), HciPacketType::Unknown);
        assert_eq!(p.get_type_byte(), 0xFE);
        assert_eq!(p[0], 0x01); // First payload byte
        Ok(())
    }
}
