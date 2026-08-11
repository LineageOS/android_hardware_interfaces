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
#![allow(unused_imports, dead_code)]

//! HCI Command flow control queue for matching CommandComplete/CommandStatus events.

use crate::packet::Packet;
use std::collections::VecDeque;
use tokio::sync::oneshot;

pub(crate) struct QueuedHciCommand {
    pub(crate) opcode: u16,
    pub(crate) packet: Option<Packet>,
    pub(crate) command_response_sender: oneshot::Sender<Packet>,
}

/// Queue for tracking in-flight and pending HCI commands awaiting controller responses.
///
/// Note: This struct is designed to be owned exclusively by the `RouterActor` event loop
/// and is not internally thread-safe, avoiding unnecessary locking overhead.
pub struct HciCommandQueue {
    queue: VecDeque<QueuedHciCommand>,
}

impl HciCommandQueue {
    pub fn new() -> Self {
        Self { queue: VecDeque::new() }
    }

    pub fn push(
        &mut self,
        opcode: u16,
        packet: Option<Packet>,
        command_response_sender: oneshot::Sender<Packet>,
    ) {
        self.queue.push_back(QueuedHciCommand { opcode, packet, command_response_sender });
    }

    pub fn is_empty(&self) -> bool {
        self.queue.is_empty()
    }

    pub fn is_busy(&self) -> bool {
        !self.queue.is_empty()
    }

    /// Checks if the incoming packet is a CommandComplete or CommandStatus event
    /// matching the oldest active opcode (where packet is None) at the front of our queue.
    /// Returns `Some(oneshot::Sender)` if matched and popped, `None` otherwise.
    pub fn handle_event(&mut self, packet: &Packet) -> Option<oneshot::Sender<Packet>> {
        let opcode = if packet.is_hci_command_complete() {
            packet.get_hci_command_complete_opcode()
        } else if packet.is_hci_command_status() {
            packet.get_hci_command_status_opcode()
        } else {
            None
        }?;

        if self.queue.front().is_some_and(|f| f.opcode == opcode && f.packet.is_none()) {
            self.queue.pop_front().map(|queued| queued.command_response_sender)
        } else {
            None
        }
    }

    /// Takes ownership of the packet from the command at the front of the queue,
    /// transitioning its state to an active in-flight command (where packet is None)
    /// while retaining the entry in the queue to await its controller response.
    pub fn take_next_pending_packet(&mut self) -> Option<Packet> {
        self.queue.front_mut()?.packet.take()
    }

    /// Removes and returns the callback for the last queued command with the matching opcode.
    /// Used for cleaning up newly pushed entries from the tail if a transport write fails.
    pub fn remove_by_opcode(&mut self, opcode: u16) -> Option<oneshot::Sender<Packet>> {
        if let Some(pos) = self.queue.iter().rposition(|cmd| cmd.opcode == opcode) {
            let queued = self.queue.remove(pos)?;
            Some(queued.command_response_sender)
        } else {
            None
        }
    }
}

impl Default for HciCommandQueue {
    fn default() -> Self {
        Self::new()
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::types::HciPacketType;
    use googletest::prelude::*;

    #[googletest::test]
    fn test_hci_command_queue_matching() {
        let mut queue = HciCommandQueue::new();
        let (command_sender, mut command_receiver) = oneshot::channel();

        queue.push(0x0C03, None, command_sender);
        expect_that!(queue.is_empty(), eq(false));

        // Build CommandComplete for 0x0C03
        let payload = vec![0x0E, 0x04, 0x01, 0x03, 0x0C, 0x00];
        let packet = Packet::new(HciPacketType::Event, payload);

        let response_sender = queue.handle_event(&packet);
        expect_that!(response_sender.is_some(), eq(true));
        expect_that!(queue.is_empty(), eq(true));

        let _ = response_sender.unwrap().send(packet.clone());
        expect_that!(command_receiver.try_recv().is_ok(), eq(true));
    }

    #[googletest::test]
    fn test_hci_command_queue_remove_by_opcode() {
        let mut queue = HciCommandQueue::new();
        let (command_sender_1, mut command_receiver_1) = oneshot::channel();
        let (command_sender_2, _command_receiver_2) = oneshot::channel();

        queue.push(0x0C03, None, command_sender_1);
        queue.push(0x0401, None, command_sender_2);
        expect_that!(queue.is_empty(), eq(false));

        let removed = queue.remove_by_opcode(0x0C03);
        expect_that!(removed.is_some(), eq(true));
        expect_that!(queue.is_empty(), eq(false));

        // Dropping removed callback should close command_receiver_1 immediately
        drop(removed);
        expect_that!(command_receiver_1.try_recv().is_err(), eq(true));

        let removed_again = queue.remove_by_opcode(0x0C03);
        expect_that!(removed_again.is_none(), eq(true));
    }

    #[googletest::test]
    fn test_hci_command_queue_take_next_pending_packet() {
        let mut queue = HciCommandQueue::new();
        let (command_sender, _receiver) = oneshot::channel();
        let packet = Packet::new(HciPacketType::Command, vec![0x03, 0x0C, 0x00]);

        queue.push(0x0C03, Some(packet.clone()), command_sender);
        let taken_packet = queue.take_next_pending_packet().unwrap();
        expect_that!(taken_packet, eq(&packet));
        // Entry remains in queue awaiting response
        expect_that!(queue.is_empty(), eq(false));
        // Second attempt returns None since packet was already taken
        expect_that!(queue.take_next_pending_packet().is_none(), eq(true));
    }
}
