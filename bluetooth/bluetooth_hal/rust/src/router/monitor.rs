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

//! HCI Monitor definition and packet matching logic.

use crate::packet::Packet;
use crate::types::{
    EventCode, GoogleEventSubCode, HciConstants, HciPacketType, MonitorMode, PacketDestination,
};

#[derive(Debug, Clone, Copy, PartialEq, Eq, PartialOrd, Ord, Hash)]
pub enum MonitorType {
    None = 0,
    Command = 1,
    Event = 2,
    Thread = 3,
}

#[derive(Debug, Clone, PartialEq, Eq, PartialOrd, Ord, Hash)]
pub struct HciMonitor {
    monitor_type: MonitorType,
    primary_code: u16,
    destination: PacketDestination,
    mode: MonitorMode,
    monitor_offset_map: Vec<(usize, u8)>,
    exclude_offset_map: Vec<(usize, u8)>,
}

impl HciMonitor {
    pub fn new(
        monitor_type: MonitorType,
        primary_code: u16,
        destination: PacketDestination,
    ) -> Self {
        Self {
            monitor_type,
            primary_code,
            destination,
            mode: MonitorMode::Monitor,
            monitor_offset_map: Vec::new(),
            exclude_offset_map: Vec::new(),
        }
    }

    fn insert_sorted(list: &mut Vec<(usize, u8)>, offset: usize, data: u8) {
        match list.binary_search_by_key(&offset, |&(off, _)| off) {
            Ok(idx) => list[idx].1 = data,
            Err(idx) => list.insert(idx, (offset, data)),
        }
    }

    /// In-place mutation: Set the monitor mode (`Monitor`, `Intercept`, `Bypass`).
    pub fn set_mode(&mut self, mode: MonitorMode) -> &mut Self {
        self.mode = mode;
        self
    }

    /// Builder method: Set the monitor mode (`Monitor`, `Intercept`, `Bypass`), returning Self.
    pub fn with_mode(mut self, mode: MonitorMode) -> Self {
        self.mode = mode;
        self
    }

    /// In-place mutation: Add an expected byte match at the specified payload offset.
    pub fn add_offset(&mut self, offset: usize, data: u8) -> &mut Self {
        Self::insert_sorted(&mut self.monitor_offset_map, offset, data);
        self
    }

    /// In-place mutation: Add an excluded byte condition at the specified payload offset.
    pub fn add_exclusion(&mut self, offset: usize, data: u8) -> &mut Self {
        Self::insert_sorted(&mut self.exclude_offset_map, offset, data);
        self
    }

    /// Builder method: Add an expected byte match at the specified payload offset, returning Self.
    pub fn with_offset(mut self, offset: usize, data: u8) -> Self {
        Self::insert_sorted(&mut self.monitor_offset_map, offset, data);
        self
    }

    /// Builder method: Add an excluded byte condition at the specified payload
    /// offset, returning Self.
    pub fn with_exclusion(mut self, offset: usize, data: u8) -> Self {
        Self::insert_sorted(&mut self.exclude_offset_map, offset, data);
        self
    }

    pub fn monitor_type(&self) -> MonitorType {
        self.monitor_type
    }

    pub fn primary_code(&self) -> u16 {
        self.primary_code
    }

    pub fn destination(&self) -> PacketDestination {
        self.destination
    }

    pub fn mode(&self) -> MonitorMode {
        self.mode
    }

    pub fn monitor_offsets(&self) -> &[(usize, u8)] {
        &self.monitor_offset_map
    }

    pub fn exclude_offsets(&self) -> &[(usize, u8)] {
        &self.exclude_offset_map
    }

    /// Checks if the given packet matches this monitor rule.
    pub fn matches(&self, packet: &Packet) -> bool {
        let packet_destination = packet.get_destination();
        if packet_destination != PacketDestination::None && packet_destination != self.destination {
            return false;
        }

        if self.monitor_type != MonitorType::None {
            let packet_primary_code = match (self.monitor_type, packet.get_type()) {
                (MonitorType::Command, HciPacketType::Command) => packet.get_hci_command_opcode(),
                (MonitorType::Event, HciPacketType::Event) => {
                    packet.get_event_code().map(u16::from)
                }
                (MonitorType::Thread, HciPacketType::ThreadData) => Some(self.primary_code),
                _ => None,
            };

            if packet_primary_code != Some(self.primary_code) {
                return false;
            }
        }

        self.exclude_offset_map
            .iter()
            .all(|&(offset, ex_byte)| packet.get(offset).is_some_and(|&byte| byte != ex_byte))
            && self
                .monitor_offset_map
                .iter()
                .all(|&(offset, exp_byte)| packet.get(offset).is_some_and(|&byte| byte == exp_byte))
    }

    // --- Helper Constructors (Matching C++ subclasses) ---

    pub fn new_stack_monitor() -> Self {
        Self::new(MonitorType::None, 0, PacketDestination::Host).with_mode(MonitorMode::Stack)
    }

    pub fn new_event(event_code: u8) -> Self {
        Self::new(MonitorType::Event, u16::from(event_code), PacketDestination::Host)
    }

    pub fn new_event_with_sub_code(
        event_code: u8,
        sub_event_code: u8,
        sub_event_offset: usize,
    ) -> Self {
        let mut monitor = Self::new_event(event_code);
        monitor.add_offset(sub_event_offset, sub_event_code);
        monitor
    }

    pub fn new_ble_meta_event(ble_event_code: u8) -> Self {
        Self::new_event_with_sub_code(
            u8::from(EventCode::BleMeta),
            ble_event_code,
            HciConstants::HCI_BLE_EVENT_SUB_CODE_OFFSET,
        )
    }

    pub fn new_bqr_event() -> Self {
        Self::new_event_with_sub_code(
            u8::from(EventCode::VendorSpecific),
            u8::from(GoogleEventSubCode::BqrEvent),
            HciConstants::HCI_BQR_EVENT_SUB_CODE_OFFSET,
        )
    }

    pub fn new_bqr_report_event(report_id: u8) -> Self {
        let mut monitor = Self::new_bqr_event();
        monitor.add_offset(HciConstants::HCI_BQR_REPORT_ID_OFFSET, report_id);
        monitor
    }

    pub fn new_command_complete_event(command_opcode: u16) -> Self {
        let mut monitor = Self::new_event(u8::from(EventCode::CommandComplete));
        let byte1 = (command_opcode & 0xff) as u8;
        let byte2 = (command_opcode >> 8) as u8;
        monitor.add_offset(HciConstants::HCI_COMMAND_COMPLETE_COMMAND_OPCODE_OFFSET, byte1);
        monitor.add_offset(HciConstants::HCI_COMMAND_COMPLETE_COMMAND_OPCODE_OFFSET + 1, byte2);
        monitor
    }

    pub fn new_command_status_event(command_opcode: u16) -> Self {
        let mut monitor = Self::new_event(u8::from(EventCode::CommandStatus));
        let byte1 = (command_opcode & 0xff) as u8;
        let byte2 = (command_opcode >> 8) as u8;
        monitor.add_offset(HciConstants::HCI_COMMAND_STATUS_COMMAND_OPCODE_OFFSET, byte1);
        monitor.add_offset(HciConstants::HCI_COMMAND_STATUS_COMMAND_OPCODE_OFFSET + 1, byte2);
        monitor
    }

    pub fn new_command(opcode: u16) -> Self {
        Self::new(MonitorType::Command, opcode, PacketDestination::Controller)
    }

    pub fn new_command_with_sub_opcode(
        opcode: u16,
        sub_opcode: u8,
        sub_opcode_offset: usize,
    ) -> Self {
        let mut monitor = Self::new_command(opcode);
        monitor.add_offset(sub_opcode_offset, sub_opcode);
        monitor
    }

    pub fn new_thread() -> Self {
        Self::new(MonitorType::Thread, 0, PacketDestination::Host)
    }

    pub fn new_thread_with_offset(offset: usize, data: u8) -> Self {
        let mut monitor = Self::new_thread();
        monitor.add_offset(offset, data);
        monitor
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use googletest::prelude::*;

    #[googletest::test]
    fn hci_monitor_command_equal() {
        let primary_code = 0x0c03;
        let monitor1 =
            HciMonitor::new(MonitorType::Command, primary_code, PacketDestination::Controller);
        let monitor2 =
            HciMonitor::new(MonitorType::Command, primary_code, PacketDestination::Controller);
        expect_that!(&monitor1, eq(&monitor2));
    }

    #[googletest::test]
    fn hci_monitor_event_equal() {
        let primary_code = 0x02;
        let monitor1 = HciMonitor::new(MonitorType::Event, primary_code, PacketDestination::Host);
        let monitor2 = HciMonitor::new(MonitorType::Event, primary_code, PacketDestination::Host);
        expect_that!(&monitor1, eq(&monitor2));
    }

    #[googletest::test]
    fn hci_monitor_type_not_equal() {
        let primary_code = 0x0c03;
        let monitor1 =
            HciMonitor::new(MonitorType::Command, primary_code, PacketDestination::Controller);
        let monitor2 = HciMonitor::new(MonitorType::Event, primary_code, PacketDestination::Host);
        expect_that!(monitor1 == monitor2, eq(false));
    }

    #[googletest::test]
    fn hci_monitor_event_not_equal() {
        let code1 = 0x02;
        let code2 = 0x03;
        let monitor1 = HciMonitor::new(MonitorType::Event, code1, PacketDestination::Host);
        let monitor2 = HciMonitor::new(MonitorType::Event, code2, PacketDestination::Host);
        expect_that!(monitor1 == monitor2, eq(false));
    }

    #[googletest::test]
    fn hci_monitor_command_not_equal() {
        let code1 = 0xfd2b;
        let code2 = 0x1234;
        let monitor1 = HciMonitor::new(MonitorType::Command, code1, PacketDestination::Controller);
        let monitor2 = HciMonitor::new(MonitorType::Command, code2, PacketDestination::Controller);
        expect_that!(monitor1 == monitor2, eq(false));
    }

    #[googletest::test]
    fn bluetooth_packet_type_not_equal() {
        let primary_code = 0x0c03;
        let monitor = HciMonitor::new(MonitorType::Event, primary_code, PacketDestination::Host);
        let packet = Packet::try_from(vec![0x01, 0x03, 0x0c, 0x00]).unwrap();
        packet.set_destination(PacketDestination::Host);
        expect_that!(monitor.matches(&packet), eq(false));
    }

    #[googletest::test]
    fn bluetooth_packet_sub_code_not_equal() {
        let primary_code = 0xfd54;
        let secondary_code = 0x02; // should be 0x01
        let offset = 4;
        let mut monitor =
            HciMonitor::new(MonitorType::Command, primary_code, PacketDestination::Controller);
        monitor.add_offset(offset, secondary_code);

        // LE Multi ADV Command
        let packet = Packet::try_from(vec![
            0x01, 0x54, 0xfd, 0x18, 0x01, 0x90, 0x01, 0xc2, 0x01, 0x00, 0x01, 0x9e, 0x46, 0x7e,
            0x8f, 0x96, 0x66, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x07, 0x00, 0x01, 0xf1,
        ])
        .unwrap();
        packet.set_destination(PacketDestination::Controller);
        expect_that!(monitor.matches(&packet), eq(false));
    }

    #[googletest::test]
    fn bluetooth_packet_primary_code_not_equal() {
        let primary_code = 0x15; // should be 0x14
        let monitor = HciMonitor::new(MonitorType::Event, primary_code, PacketDestination::Host);
        let packet =
            Packet::try_from(vec![0x04, 0x14, 0x06, 0x00, 0x0b, 0x00, 0x00, 0x00, 0x00]).unwrap();
        packet.set_destination(PacketDestination::Host);
        expect_that!(monitor.matches(&packet), eq(false));
    }

    #[googletest::test]
    fn bluetooth_packet_offset_not_equal() {
        let primary_code = 0x3e;
        let secondary_code = 0x03;
        let offset = 6; // should be 3
        let mut monitor =
            HciMonitor::new(MonitorType::Event, primary_code, PacketDestination::Host);
        monitor.add_offset(offset, secondary_code);

        // LE Connection Update Complete event
        let packet = Packet::try_from(vec![
            0x04, 0x3e, 0x0a, 0x03, 0x00, 0x40, 0x00, 0x00, 0x06, 0x00, 0x00, 0x00, 0x0a,
        ])
        .unwrap();
        packet.set_destination(PacketDestination::Host);
        expect_that!(monitor.matches(&packet), eq(false));
    }

    #[googletest::test]
    fn bluetooth_packet_overflow_not_equal() {
        let primary_code = 0x3e;
        let secondary_code = 0x03;
        let offset = 999; // out of bounds
        let mut monitor =
            HciMonitor::new(MonitorType::Event, primary_code, PacketDestination::Host);
        monitor.add_offset(offset, secondary_code);

        let packet = Packet::try_from(vec![
            0x04, 0x3e, 0x0a, 0x03, 0x00, 0x40, 0x00, 0x00, 0x06, 0x00, 0x00, 0x00, 0x0a,
        ])
        .unwrap();
        packet.set_destination(PacketDestination::Host);
        expect_that!(monitor.matches(&packet), eq(false));
    }

    #[googletest::test]
    fn hci_monitor_destination_not_equal() {
        let code = 0x02;
        let monitor1 = HciMonitor::new(MonitorType::Event, code, PacketDestination::Host);
        let monitor2 = HciMonitor::new(MonitorType::Event, code, PacketDestination::Controller);
        expect_that!(monitor1 == monitor2, eq(false));
    }

    #[googletest::test]
    fn hci_event_monitor_with_event_code_only() {
        let event_code = 0xff;
        let monitor1 = HciMonitor::new_event(event_code);
        let monitor2 = HciMonitor::new_event(event_code);
        expect_that!(&monitor1, eq(&monitor2));
    }

    #[googletest::test]
    fn hci_event_monitor_with_sub_event_code() {
        let primary_code = 0x3e;
        let secondary_code = 0x01;
        let offset = 4;
        let monitor1 = HciMonitor::new_event_with_sub_code(primary_code, secondary_code, offset);
        let monitor2 = HciMonitor::new_event_with_sub_code(primary_code, secondary_code, offset);
        expect_that!(&monitor1, eq(&monitor2));
    }

    #[googletest::test]
    fn hci_event_monitor_offset_not_equal() {
        let event_code = 0x12;
        let sub_event_code = 0x34;
        let offset1 = 5;
        let offset2 = 6;
        let monitor1 = HciMonitor::new_event_with_sub_code(event_code, sub_event_code, offset1);
        let monitor2 = HciMonitor::new_event_with_sub_code(event_code, sub_event_code, offset2);
        expect_that!(monitor1 == monitor2, eq(false));
    }

    #[googletest::test]
    fn bluetooth_packet_event_equal() {
        let event_code = 0x14;
        let monitor = HciMonitor::new_event(event_code);
        let packet =
            Packet::try_from(vec![0x04, 0x14, 0x06, 0x00, 0x0b, 0x00, 0x00, 0x00, 0x00]).unwrap();
        packet.set_destination(PacketDestination::Host);
        expect_that!(monitor.matches(&packet), eq(true));
    }

    #[googletest::test]
    fn bluetooth_packet_event_with_sub_code_equal() {
        let event_code = 0x3e;
        let sub_event_code = 0x03;
        let offset = 2;
        let monitor = HciMonitor::new_event_with_sub_code(event_code, sub_event_code, offset);
        let packet = Packet::try_from(vec![
            0x04, 0x3e, 0x0a, 0x03, 0x00, 0x40, 0x00, 0x00, 0x06, 0x00, 0x00, 0x00, 0x0a,
        ])
        .unwrap();
        packet.set_destination(PacketDestination::Host);
        expect_that!(monitor.matches(&packet), eq(true));
    }

    #[googletest::test]
    fn hci_command_monitor_with_opcode_only() {
        let opcode = 0xff;
        let monitor1 = HciMonitor::new_command(opcode);
        let monitor2 = HciMonitor::new_command(opcode);
        expect_that!(&monitor1, eq(&monitor2));
    }

    #[googletest::test]
    fn hci_command_monitor_with_sub_opcode() {
        let primary_code = 0xfd2b;
        let secondary_code = 0x01;
        let offset = 5;
        let monitor1 =
            HciMonitor::new_command_with_sub_opcode(primary_code, secondary_code, offset);
        let monitor2 =
            HciMonitor::new_command_with_sub_opcode(primary_code, secondary_code, offset);
        expect_that!(&monitor1, eq(&monitor2));
    }

    #[googletest::test]
    fn hci_command_monitor_offset_not_equal() {
        let opcode = 0x1234;
        let sub_opcode = 0x56;
        let offset1 = 5;
        let offset2 = 6;
        let monitor1 = HciMonitor::new_command_with_sub_opcode(opcode, sub_opcode, offset1);
        let monitor2 = HciMonitor::new_command_with_sub_opcode(opcode, sub_opcode, offset2);
        expect_that!(monitor1 == monitor2, eq(false));
    }

    #[googletest::test]
    fn bluetooth_packet_command_equal() {
        let opcode = 0x0c03;
        let monitor = HciMonitor::new_command(opcode);
        let packet = Packet::try_from(vec![0x01, 0x03, 0x0c, 0x00]).unwrap();
        packet.set_destination(PacketDestination::Controller);
        expect_that!(monitor.matches(&packet), eq(true));
    }

    #[googletest::test]
    fn bluetooth_packet_command_with_sub_code_equal() {
        let opcode = 0xfd54;
        let sub_opcode = 0x01;
        let offset = 3;
        let monitor = HciMonitor::new_command_with_sub_opcode(opcode, sub_opcode, offset);
        let packet = Packet::try_from(vec![
            0x01, 0x54, 0xfd, 0x18, 0x01, 0x90, 0x01, 0xc2, 0x01, 0x00, 0x01, 0x9e, 0x46, 0x7e,
            0x8f, 0x96, 0x66, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x07, 0x00, 0x01, 0xf1,
        ])
        .unwrap();
        packet.set_destination(PacketDestination::Controller);
        expect_that!(monitor.matches(&packet), eq(true));
    }

    #[googletest::test]
    fn hci_ble_meta_event_monitor_equal() {
        let correct_ble_event = 0x03;
        let incorrect_ble_event = 0x05;
        let packet = Packet::try_from(vec![
            0x04, 0x3e, 0x0a, 0x03, 0x00, 0x40, 0x00, 0x00, 0x06, 0x00, 0x00, 0x00, 0x0a,
        ])
        .unwrap();
        packet.set_destination(PacketDestination::Host);

        let monitor1 = HciMonitor::new_ble_meta_event(correct_ble_event);
        let monitor2 = HciMonitor::new_ble_meta_event(incorrect_ble_event);

        expect_that!(&monitor1, eq(&monitor1.clone()));
        expect_that!(monitor1.matches(&packet), eq(true));
        expect_that!(monitor2.matches(&packet), eq(false));
        expect_that!(monitor1 == monitor2, eq(false));
    }

    #[googletest::test]
    fn hci_bqr_event_monitor_equal() {
        let root_inflammation_report_id = 0x05;
        let correct_packet =
            Packet::try_from(vec![0x04, 0xff, 0x04, 0x58, 0x05, 0x00, 0x01]).unwrap();
        let incorrect_packet = Packet::try_from(vec![0x01, 0x03, 0x0c, 0x00]).unwrap();
        correct_packet.set_destination(PacketDestination::Host);
        incorrect_packet.set_destination(PacketDestination::Host);

        let monitor1 = HciMonitor::new_bqr_event();
        let monitor2 = HciMonitor::new_bqr_report_event(root_inflammation_report_id);

        expect_that!(monitor1.matches(&correct_packet), eq(true));
        expect_that!(monitor2.matches(&correct_packet), eq(true));
        expect_that!(monitor1.matches(&incorrect_packet), eq(false));
        expect_that!(monitor2.matches(&incorrect_packet), eq(false));
    }

    #[googletest::test]
    fn hci_command_complete_event_monitor_equal() {
        let opcode = 0x0c03;
        let correct_packet =
            Packet::try_from(vec![0x04, 0x0e, 0x04, 0x01, 0x03, 0x0c, 0x00]).unwrap();
        let incorrect_packet = Packet::try_from(vec![0x01, 0x03, 0x0c, 0x00]).unwrap();
        correct_packet.set_destination(PacketDestination::Host);
        incorrect_packet.set_destination(PacketDestination::Host);

        let monitor = HciMonitor::new_command_complete_event(opcode);

        expect_that!(monitor.matches(&correct_packet), eq(true));
        expect_that!(monitor.matches(&incorrect_packet), eq(false));
    }

    #[googletest::test]
    fn hci_command_status_event_monitor_equal() {
        let opcode = 0x0401;
        let correct_packet =
            Packet::try_from(vec![0x04, 0x0f, 0x04, 0x00, 0x01, 0x01, 0x04]).unwrap();
        let incorrect_packet = Packet::try_from(vec![0x01, 0x03, 0x0c, 0x00]).unwrap();
        correct_packet.set_destination(PacketDestination::Host);
        incorrect_packet.set_destination(PacketDestination::Host);

        let monitor = HciMonitor::new_command_status_event(opcode);

        expect_that!(monitor.matches(&correct_packet), eq(true));
        expect_that!(monitor.matches(&incorrect_packet), eq(false));
    }

    #[googletest::test]
    fn hci_thread_monitor_equal() {
        let monitor1 = HciMonitor::new_thread();
        let monitor2 = HciMonitor::new_thread();
        expect_that!(&monitor1, eq(&monitor2));
    }

    #[googletest::test]
    fn hci_thread_monitor_with_offset_equal() {
        let offset = 2;
        let data = 0xab;
        let monitor1 = HciMonitor::new_thread_with_offset(offset, data);
        let monitor2 = HciMonitor::new_thread_with_offset(offset, data);
        expect_that!(&monitor1, eq(&monitor2));
    }

    #[googletest::test]
    fn hci_thread_monitor_offset_not_equal() {
        let offset1 = 2;
        let offset2 = 3;
        let data = 0xab;
        let monitor1 = HciMonitor::new_thread_with_offset(offset1, data);
        let monitor2 = HciMonitor::new_thread_with_offset(offset2, data);
        expect_that!(monitor1 == monitor2, eq(false));
    }

    #[googletest::test]
    fn hci_thread_monitor_data_not_equal() {
        let offset = 2;
        let data1 = 0xab;
        let data2 = 0xcd;
        let monitor1 = HciMonitor::new_thread_with_offset(offset, data1);
        let monitor2 = HciMonitor::new_thread_with_offset(offset, data2);
        expect_that!(monitor1 == monitor2, eq(false));
    }

    #[googletest::test]
    fn bluetooth_packet_thread_equal() {
        let monitor = HciMonitor::new_thread();
        let packet = Packet::try_from(vec![0x70, 0x01, 0x02, 0x03]).unwrap();
        packet.set_destination(PacketDestination::Host);
        expect_that!(monitor.matches(&packet), eq(true));
    }

    #[googletest::test]
    fn bluetooth_packet_thread_wrong_destination() {
        let monitor = HciMonitor::new_thread();
        let packet = Packet::try_from(vec![0x70, 0x01, 0x02, 0x03]).unwrap();
        packet.set_destination(PacketDestination::Controller);
        expect_that!(monitor.matches(&packet), eq(false));
    }

    #[googletest::test]
    fn bluetooth_packet_thread_with_offset_equal() {
        let offset = 1;
        let data = 0xab;
        let monitor = HciMonitor::new_thread_with_offset(offset, data);
        let packet = Packet::try_from(vec![0x70, 0x01, 0xab, 0x03]).unwrap();
        let wrong_data_packet = Packet::try_from(vec![0x70, 0x01, 0xcd, 0x03]).unwrap();
        packet.set_destination(PacketDestination::Host);
        wrong_data_packet.set_destination(PacketDestination::Host);
        expect_that!(monitor.matches(&packet), eq(true));
        expect_that!(monitor.matches(&wrong_data_packet), eq(false));
    }

    #[googletest::test]
    fn monitor_offset_exclusion_reject_packet() {
        let code = 0x1234;
        let mut monitor =
            HciMonitor::new(MonitorType::Command, code, PacketDestination::Controller);
        monitor.add_exclusion(3, 0xFF);
        let packet = Packet::try_from(vec![0x01, 0x34, 0x12, 0x30, 0xFF, 0xFF]).unwrap();
        expect_that!(monitor.matches(&packet), eq(false));
    }

    #[googletest::test]
    fn monitor_offset_exclusion_accept_packet() {
        let code = 0x1234;
        let mut monitor =
            HciMonitor::new(MonitorType::Command, code, PacketDestination::Controller);
        monitor.add_exclusion(1, 0xFF);
        let packet = Packet::try_from(vec![0x01, 0x34, 0x12, 0xFF, 0x00, 0x00, 0x30]).unwrap();
        expect_that!(monitor.matches(&packet), eq(true));
    }

    #[googletest::test]
    fn monitor_offset_exclusion_ignore_oob_packet() {
        let code = 0x1234;
        let mut monitor =
            HciMonitor::new(MonitorType::Command, code, PacketDestination::Controller);
        monitor.add_exclusion(10, 0xFF);
        let packet = Packet::try_from(vec![0x01, 0x34, 0x12, 0xFF, 0x00]).unwrap();
        expect_that!(monitor.matches(&packet), eq(false));
    }

    #[googletest::test]
    fn monitor_equality_with_exclusion() {
        let code = 0x01;
        let mut monitor1 =
            HciMonitor::new(MonitorType::Command, code, PacketDestination::Controller);
        let mut monitor2 =
            HciMonitor::new(MonitorType::Command, code, PacketDestination::Controller);
        monitor1.add_exclusion(1, 0xFE);
        monitor2.add_exclusion(1, 0xFE);
        expect_that!(&monitor1, eq(&monitor2.clone()));

        monitor2.add_exclusion(1, 0xFF);
        expect_that!(monitor1 == monitor2, eq(false));
    }

    #[googletest::test]
    fn monitor_less_than_with_exclusion() {
        let code = 0x01;
        let mut monitor1 =
            HciMonitor::new(MonitorType::Command, code, PacketDestination::Controller);
        let mut monitor2 =
            HciMonitor::new(MonitorType::Command, code, PacketDestination::Controller);
        monitor1.add_exclusion(1, 0x00);
        monitor2.add_exclusion(1, 0x10);
        expect_that!(monitor1 < monitor2, eq(true));
        expect_that!(monitor2 < monitor1, eq(false));
    }

    #[googletest::test]
    fn monitor_offset_and_exclusion_conflict() {
        let code = 0x0123;
        let mut monitor =
            HciMonitor::new(MonitorType::Command, code, PacketDestination::Controller);
        monitor.add_offset(2, 0x01);
        monitor.add_exclusion(2, 0x01);
        let packet1 = Packet::try_from(vec![0x01, 0x23, 0x01, 0x01]).unwrap();
        expect_that!(monitor.matches(&packet1), eq(false));

        let packet2 = Packet::try_from(vec![0x01, 0x23, 0x01, 0x01]).unwrap();
        expect_that!(monitor.matches(&packet2), eq(false));
    }

    #[googletest::test]
    fn monitor_offset_and_exclusion_redundant() {
        let code = 0x1234;
        let mut monitor =
            HciMonitor::new(MonitorType::Command, code, PacketDestination::Controller);
        monitor.add_offset(2, 0x01);
        monitor.add_exclusion(2, 0xFF);
        let packet1 = Packet::try_from(vec![0x01, 0x34, 0x12, 0x01]).unwrap();
        expect_that!(monitor.matches(&packet1), eq(true));

        let packet2 = Packet::try_from(vec![0x01, 0x34, 0x12, 0x02]).unwrap();
        expect_that!(monitor.matches(&packet2), eq(false));

        let packet3 = Packet::try_from(vec![0x01, 0x34, 0x12, 0xFF]).unwrap();
        expect_that!(monitor.matches(&packet3), eq(false));
    }

    #[googletest::test]
    fn monitor_and_exclusion_different_offset() {
        let code = 0x0123;
        let mut monitor =
            HciMonitor::new(MonitorType::Command, code, PacketDestination::Controller);
        monitor.add_offset(3, 0x01);
        monitor.add_exclusion(2, 0xFF);
        let packet1 = Packet::try_from(vec![0x01, 0x23, 0x01, 0xFE, 0x01]).unwrap();
        expect_that!(monitor.matches(&packet1), eq(true));

        let packet2 = Packet::try_from(vec![0x01, 0x23, 0x01, 0x00, 0x02]).unwrap();
        expect_that!(monitor.matches(&packet2), eq(false));

        let packet3 = Packet::try_from(vec![0x01, 0x23, 0x01, 0xFF, 0x01]).unwrap();
        expect_that!(monitor.matches(&packet3), eq(false));
    }

    #[googletest::test]
    fn stack_monitor_matches() {
        let monitor = HciMonitor::new_stack_monitor();
        expect_that!(monitor.mode(), eq(MonitorMode::Stack));

        // Matches event packet from controller to host
        let event_packet =
            Packet::try_from(vec![0x04, 0x0e, 0x04, 0x01, 0x03, 0x0c, 0x00]).unwrap();
        event_packet.set_destination(PacketDestination::Host);
        expect_that!(monitor.matches(&event_packet), eq(true));

        // Does not match packet going to controller
        let command_packet = Packet::try_from(vec![0x01, 0x03, 0x0c, 0x00]).unwrap();
        command_packet.set_destination(PacketDestination::Controller);
        expect_that!(monitor.matches(&command_packet), eq(false));
    }
}
