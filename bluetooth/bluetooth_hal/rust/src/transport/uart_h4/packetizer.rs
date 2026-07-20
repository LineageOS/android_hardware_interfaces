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

//! H4 Stream Packet Parsing and Framing.

#![allow(dead_code)]

use std::sync::Arc;
use std::{cmp, mem};

use crate::packet::Packet;
use crate::transport::hci_packet_rescuer::HciPacketRescuer;
use crate::transport::{Result, TransportError};
use crate::types::{HciConstants, HciPacketType};
use crate::util::{Pool, Pooled};

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum ParserState {
    HciHeader,
    HciPreamble,
    HciPayload,
}

struct ParserContext {
    state: ParserState,
    packet_buffer: Pooled<Vec<u8>>,
    total_bytes_read: usize,
    payload_length: usize,
}

pub(super) struct H4Packetizer {
    context: ParserContext,
    pool: Arc<Pool<Vec<u8>>>,
    rescuer: Option<HciPacketRescuer>,
}

impl ParserContext {
    fn new(pool: &Arc<Pool<Vec<u8>>>) -> Self {
        let raw_buffer = pool.pull().unwrap_or_else(|| Vec::with_capacity(2048));
        Self {
            state: ParserState::HciHeader,
            packet_buffer: Pooled::new(raw_buffer, pool.clone()),
            total_bytes_read: 0,
            payload_length: 0,
        }
    }

    fn reset(&mut self, pool: &Arc<Pool<Vec<u8>>>) {
        *self = Self::new(pool);
    }
}

impl H4Packetizer {
    pub(super) fn new() -> Self {
        let pool = Pool::new();
        Self { context: ParserContext::new(&pool), pool, rescuer: None }
    }

    pub(super) fn with_rescuer(rescuer: HciPacketRescuer) -> Self {
        let pool = Pool::new();
        Self { context: ParserContext::new(&pool), pool, rescuer: Some(rescuer) }
    }

    pub(super) fn reset(&mut self) {
        self.context.reset(&self.pool);
    }

    fn get_payload_len(&self, packet_type: HciPacketType) -> Result<usize> {
        let offset = HciConstants::get_packet_length_offset(packet_type);
        let raw_offset = 1 + offset;
        let buf = &self.context.packet_buffer;

        match packet_type {
            HciPacketType::AclData | HciPacketType::ThreadData => {
                let low =
                    *buf.get(raw_offset).ok_or(TransportError::PacketTooShort(raw_offset + 1))?;
                let high = *buf
                    .get(raw_offset + 1)
                    .ok_or(TransportError::PacketTooShort(raw_offset + 2))?;
                Ok((low as usize) | ((high as usize) << 8))
            }
            HciPacketType::IsoData => {
                let low =
                    *buf.get(raw_offset).ok_or(TransportError::PacketTooShort(raw_offset + 1))?;
                let high = *buf
                    .get(raw_offset + 1)
                    .ok_or(TransportError::PacketTooShort(raw_offset + 2))?;
                Ok((low as usize) | (((high as usize) & 0x3F) << 8))
            }
            _ => {
                let len =
                    *buf.get(raw_offset).ok_or(TransportError::PacketTooShort(raw_offset + 1))?;
                Ok(len as usize)
            }
        }
    }

    fn is_valid_hci_packet_type(packet_type: HciPacketType) -> bool {
        matches!(
            packet_type,
            HciPacketType::Command
                | HciPacketType::AclData
                | HciPacketType::ScoData
                | HciPacketType::IsoData
                | HciPacketType::Event
                | HciPacketType::ThreadData
        )
    }

    pub(super) fn process_data(
        &mut self,
        data: &[u8],
        mut on_packet: impl FnMut(Packet),
    ) -> Result<usize> {
        if data.is_empty() {
            return Ok(0);
        }

        let mut consumed = 0;

        while let Some(remaining_data) = data.get(consumed..) {
            if remaining_data.is_empty() {
                break;
            }

            match self.context.state {
                ParserState::HciHeader => {
                    let raw_type = *remaining_data.get(0).ok_or(TransportError::InvalidPacket)?;

                    let mut packet_type =
                        HciPacketType::try_from(raw_type).unwrap_or(HciPacketType::Unknown);

                    let mut packet_found = Self::is_valid_hci_packet_type(packet_type);
                    let mut offset = 0;

                    if !packet_found {
                        if let Some(ref rescuer) = self.rescuer {
                            offset = rescuer.find_valid_packet_offset(remaining_data);
                            if offset < remaining_data.len() {
                                if let Some(&recovered_raw_type) = remaining_data.get(offset) {
                                    if let Ok(parsed_type) =
                                        HciPacketType::try_from(recovered_raw_type)
                                    {
                                        packet_type = parsed_type;
                                        packet_found = Self::is_valid_hci_packet_type(packet_type);
                                        log::info!(
                                            "H4 Packetizer: Drop {} bytes to recovery.",
                                            offset
                                        );
                                    }
                                }
                            }
                        }
                    }

                    if !packet_found {
                        return Err(TransportError::InvalidPacket);
                    }

                    self.context.packet_buffer.clear();
                    self.context.total_bytes_read = 0;

                    let Some(&byte) = remaining_data.get(offset) else {
                        return Err(TransportError::InvalidPacket);
                    };
                    self.context.packet_buffer.push(byte);
                    self.context.state = ParserState::HciPreamble;
                    consumed += offset + 1;
                }

                ParserState::HciPreamble => {
                    let packet_type = self.current_packet_type()?;
                    let preamble_size = HciConstants::get_preamble_size(packet_type);
                    let to_read = cmp::min(
                        remaining_data.len(),
                        preamble_size.saturating_sub(self.context.total_bytes_read),
                    );

                    self.context.packet_buffer.extend_from_slice(&remaining_data[..to_read]);
                    self.context.total_bytes_read += to_read;
                    consumed += to_read;

                    if self.context.total_bytes_read == preamble_size {
                        self.context.payload_length = self.get_payload_len(packet_type)?;
                        self.context.total_bytes_read = 0;
                        if self.context.payload_length == 0 {
                            let next_raw_buffer =
                                self.pool.pull().unwrap_or_else(|| Vec::with_capacity(2048));
                            let next_pooled_buffer =
                                Pooled::new(next_raw_buffer, self.pool.clone());

                            let old_pooled_buffer =
                                mem::replace(&mut self.context.packet_buffer, next_pooled_buffer);
                            on_packet(Packet::from_pooled(old_pooled_buffer));

                            self.context.state = ParserState::HciHeader;
                        } else {
                            self.context.state = ParserState::HciPayload;
                        }
                    }
                }

                ParserState::HciPayload => {
                    let to_read = cmp::min(
                        remaining_data.len(),
                        self.context.payload_length.saturating_sub(self.context.total_bytes_read),
                    );

                    self.context.packet_buffer.extend_from_slice(&remaining_data[..to_read]);
                    self.context.total_bytes_read += to_read;
                    consumed += to_read;

                    if self.context.total_bytes_read == self.context.payload_length {
                        let next_raw_buffer =
                            self.pool.pull().unwrap_or_else(|| Vec::with_capacity(2048));
                        let next_pooled_buffer = Pooled::new(next_raw_buffer, self.pool.clone());

                        let old_pooled_buffer =
                            mem::replace(&mut self.context.packet_buffer, next_pooled_buffer);
                        on_packet(Packet::from_pooled(old_pooled_buffer));

                        self.context.state = ParserState::HciHeader;
                        self.context.total_bytes_read = 0;
                    }
                }
            }
        }

        Ok(consumed)
    }

    #[inline]
    fn current_packet_type(&self) -> Result<HciPacketType> {
        self.context
            .packet_buffer
            .get(0)
            .copied()
            .and_then(|byte| HciPacketType::try_from(byte).ok())
            .ok_or(TransportError::InvalidPacket)
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use googletest::prelude::*;

    use std::cell::RefCell;

    #[googletest::test]
    fn test_parse_command_packet_single_chunk() {
        // Given: A complete Command packet (HCI Reset).
        let mut packetizer = H4Packetizer::new();
        let data = [0x01, 0x03, 0x0c, 0x00];
        let mut packets = Vec::new();

        // When: process_data is called.
        let result = packetizer.process_data(&data, |packet| {
            packets.push(packet);
        });

        // Then:
        // 1. It returns Ok(4) (consumed 4 bytes).
        // 2. 1 packet is emitted.
        // 3. The emitted packet has type Command and correct payload.
        expect_that!(result, ok(eq(&4_usize)));
        expect_that!(packets.len(), eq(1));
        if let Some(packet) = packets.first() {
            expect_that!(packet.get_type(), eq(HciPacketType::Command));
            expect_that!(packet.get_payload(), eq(&[0x03, 0x0c, 0x00]));
        }
    }

    #[googletest::test]
    fn test_parse_command_packet_split_chunks() {
        // Given: A H4Packetizer and split chunks of a Command packet.
        let mut packetizer = H4Packetizer::new();
        let packets = RefCell::new(Vec::new());
        let mut on_packet = |packet| {
            packets.borrow_mut().push(packet);
        };

        // When/Then: Process Type byte.
        let result1 = packetizer.process_data(&[0x01], &mut on_packet);
        expect_that!(result1, ok(eq(&1_usize)));
        expect_that!(packets.borrow().len(), eq(0));

        // When/Then: Process OpCode.
        let result2 = packetizer.process_data(&[0x03, 0x0c], &mut on_packet);
        expect_that!(result2, ok(eq(&2_usize)));
        expect_that!(packets.borrow().len(), eq(0));

        // When/Then: Process Length (completes the packet).
        let result3 = packetizer.process_data(&[0x00], &mut on_packet);
        expect_that!(result3, ok(eq(&1_usize)));

        let borrowed_packets = packets.borrow();
        expect_that!(borrowed_packets.len(), eq(1));
        if let Some(packet) = borrowed_packets.first() {
            expect_that!(packet.get_type(), eq(HciPacketType::Command));
            expect_that!(packet.get_payload(), eq(&[0x03, 0x0c, 0x00]));
        }
    }

    #[googletest::test]
    fn test_parse_acl_packet_single_chunk() {
        // Given: A complete ACL packet.
        let mut packetizer = H4Packetizer::new();
        let data = [0x02, 0x01, 0x00, 0x02, 0x00, 0xAA, 0xBB];
        let mut packets = Vec::new();

        // When: process_data is called.
        let result = packetizer.process_data(&data, |packet| {
            packets.push(packet);
        });

        // Then: Consumes 7 bytes, emits 1 ACL packet.
        expect_that!(result, ok(eq(&7_usize)));
        expect_that!(packets.len(), eq(1));
        if let Some(packet) = packets.first() {
            expect_that!(packet.get_type(), eq(HciPacketType::AclData));
            expect_that!(packet.get_payload(), eq(&[0x01, 0x00, 0x02, 0x00, 0xAA, 0xBB]));
        }
    }

    #[googletest::test]
    fn test_parse_multiple_packets_back_to_back() {
        // Given: Two complete Command packets back-to-back.
        let mut packetizer = H4Packetizer::new();
        let data = [
            0x01, 0x03, 0x0c, 0x00, // Packet 1
            0x01, 0x01, 0x0c, 0x00, // Packet 2
        ];
        let mut packets = Vec::new();

        // When: process_data is called.
        let result = packetizer.process_data(&data, |packet| {
            packets.push(packet);
        });

        // Then: Consumes 8 bytes, emits 2 packets.
        expect_that!(result, ok(eq(&8_usize)));
        expect_that!(packets.len(), eq(2));
        if let Some(packet) = packets.first() {
            expect_that!(packet.get_type(), eq(HciPacketType::Command));
            expect_that!(packet.get_payload(), eq(&[0x03, 0x0c, 0x00]));
        }
        if let Some(packet) = packets.get(1) {
            expect_that!(packet.get_type(), eq(HciPacketType::Command));
            expect_that!(packet.get_payload(), eq(&[0x01, 0x0c, 0x00]));
        }
    }

    #[googletest::test]
    fn test_invalid_packet_type_without_rescuer_fails() {
        // Given: Stream starting with invalid type 0xFF, no rescuer.
        let mut packetizer = H4Packetizer::new();
        let data = [0xFF, 0x00, 0x00];

        // When: process_data is called.
        let result = packetizer.process_data(&data, |_| {});

        // Then: It returns InvalidPacket error.
        expect_that!(result, err(anything()));
    }

    #[googletest::test]
    fn test_recovery_with_rescuer_success() {
        // Given: A packetizer with a rescuer, and a stream with garbage followed by a valid Thread packet.
        let rescuer = HciPacketRescuer::new(None, None);
        let mut packetizer = H4Packetizer::with_rescuer(rescuer);
        let data = [0xFF, 0xFF, 0x70, 0x00, 0x00, 0x01, 0x00, 0x80];
        let mut packets = Vec::new();

        // When: process_data is called.
        let result = packetizer.process_data(&data, |packet| {
            packets.push(packet);
        });

        // Then:
        // 1. It succeeds and consumes all 8 bytes.
        // 2. Emits 1 packet.
        // 3. The emitted packet is the recovered Thread packet.
        expect_that!(result, ok(eq(&8_usize)));
        expect_that!(packets.len(), eq(1));
        if let Some(packet) = packets.first() {
            expect_that!(packet.get_type(), eq(HciPacketType::ThreadData));
            expect_that!(packet.get_payload(), eq(&[0x00, 0x00, 0x01, 0x00, 0x80]));
        }
    }

    #[googletest::test]
    fn test_recovery_with_rescuer_fails_when_no_valid_packet() {
        // Given: A packetizer with a rescuer, and a stream with only garbage.
        let rescuer = HciPacketRescuer::new(None, None);
        let mut packetizer = H4Packetizer::with_rescuer(rescuer);
        let data = [0xFF, 0xFF, 0xFF];

        // When: process_data is called.
        let result = packetizer.process_data(&data, |_| {});

        // Then: It returns InvalidPacket error.
        expect_that!(result, err(anything()));
    }
}
