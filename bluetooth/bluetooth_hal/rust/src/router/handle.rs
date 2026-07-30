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

//! RouterHandle API and communication types between clients and `RouterActor`.

use thiserror::Error;
use tokio::sync::{mpsc, oneshot, watch};

use crate::packet::Packet;
use crate::router::monitor::HciMonitor;
use crate::types::HalState;

#[derive(Error, Debug, Clone, PartialEq, Eq)]
pub enum RouterError {
    #[error("Router task channel closed or shutdown")]
    ChannelClosed,
    #[error("Failed to receive response from router task: {0}")]
    ResponseError(String),
}

/// Tasks sent from `RouterHandle` to the background `RouterActor` loop.
pub enum RouterTask {
    SendPacket(Packet, oneshot::Sender<bool>),
    SendPacketToStack(Packet, oneshot::Sender<bool>),
    SendCommand(Packet, oneshot::Sender<Packet>, oneshot::Sender<bool>),
    SendCommandNoAck(Packet, oneshot::Sender<bool>),
    RegisterMonitor(HciMonitor, oneshot::Sender<mpsc::Receiver<Packet>>),
}

/// A thread-safe, cheaply cloneable handle to the asynchronous HCI router
/// background task (`RouterActor`).
///
/// Clients use this handle to register packet monitors, transmit commands and data
/// packets, and inspect or subscribe to HAL state transitions.
#[derive(Clone)]
pub struct RouterHandle {
    router_task_sender: mpsc::Sender<RouterTask>,
    hal_state_receiver: watch::Receiver<HalState>,
}

impl RouterHandle {
    /// Creates a new `RouterHandle` wrapping the sender channel and watch receiver.
    pub(crate) fn new(
        router_task_sender: mpsc::Sender<RouterTask>,
        hal_state_receiver: watch::Receiver<HalState>,
    ) -> Self {
        Self { router_task_sender, hal_state_receiver }
    }

    /// Returns `true` if the background `RouterActor` loop has terminated or closed its channel.
    pub fn is_closed(&self) -> bool {
        self.router_task_sender.is_closed()
    }

    /// Transmits a general outbound packet (`Command`, `AclData`, `ScoData`, `IsoData`).
    ///
    /// # Arguments
    /// * `packet` - The `Packet` instance to transmit.
    ///
    /// # Returns
    /// * `true` if the packet was successfully written to the active transport.
    /// * `false` if the router is shut down, no transport is registered, or the write failed.
    pub async fn send(&self, packet: Packet) -> bool {
        let (send_ack_sender, send_ack_receiver) = oneshot::channel();
        if self
            .router_task_sender
            .send(RouterTask::SendPacket(packet, send_ack_sender))
            .await
            .is_err()
        {
            return false;
        }
        send_ack_receiver.await.unwrap_or(false)
    }

    /// Delivers an inbound packet directly to registered clients with monitor mode `Stack`.
    ///
    /// # Arguments
    /// * `packet` - The `Packet` directed toward the host stack (`PacketDestination::Host`).
    ///
    /// # Returns
    /// * `true` if the packet was cleanly dispatched to an active stack client.
    /// * `false` if the router is shut down, destination is not host, or no stack client exists.
    pub async fn send_packet_to_stack(&self, packet: Packet) -> bool {
        let (send_ack_sender, send_ack_receiver) = oneshot::channel();
        if self
            .router_task_sender
            .send(RouterTask::SendPacketToStack(packet, send_ack_sender))
            .await
            .is_err()
        {
            return false;
        }
        send_ack_receiver.await.unwrap_or(false)
    }

    /// Transmits an HCI command to the controller and returns a oneshot receiver for response.
    ///
    /// # Arguments
    /// * `packet` - The HCI command `Packet` to transmit.
    ///
    /// # Returns
    /// * `Ok(oneshot::Receiver<Packet>)` which can be `.await`ed for the response.
    /// * `Err(RouterError::ChannelClosed)` if the router actor has shut down.
    pub async fn send_command(
        &self,
        packet: Packet,
    ) -> Result<oneshot::Receiver<Packet>, RouterError> {
        let (command_response_sender, command_response_receiver) = oneshot::channel();
        let (command_dispatch_ack_sender, command_dispatch_ack_receiver) = oneshot::channel();
        self.router_task_sender
            .send(RouterTask::SendCommand(
                packet,
                command_response_sender,
                command_dispatch_ack_sender,
            ))
            .await
            .map_err(|_| RouterError::ChannelClosed)?;
        if !command_dispatch_ack_receiver.await.map_err(|_| RouterError::ChannelClosed)? {
            return Err(RouterError::ResponseError(
                "Failed to transmit command or router is shut down".to_string(),
            ));
        }
        Ok(command_response_receiver)
    }

    /// Transmits an HCI command to the controller and awaits the response packet inline.
    ///
    /// # Arguments
    /// * `packet` - The HCI command `Packet` to transmit.
    ///
    /// # Returns
    /// * `Ok(Packet)` with the matching `CommandComplete` or `CommandStatus` event.
    /// * `Err(RouterError)` if the router is shut down or channel closed.
    pub async fn send_command_and_wait(&self, packet: Packet) -> Result<Packet, RouterError> {
        let command_response_receiver = self.send_command(packet).await?;
        command_response_receiver.await.map_err(|err| RouterError::ResponseError(err.to_string()))
    }

    /// Transmits an HCI command to the controller without matching or awaiting response.
    ///
    /// # Arguments
    /// * `packet` - The HCI command `Packet` to transmit.
    ///
    /// # Returns
    /// * `true` if the packet was successfully written to the active transport.
    /// * `false` if the router is shut down, no transport is registered, or write failed.
    pub async fn send_command_no_ack(&self, packet: Packet) -> bool {
        let (command_ack_sender, command_ack_receiver) = oneshot::channel();
        if self
            .router_task_sender
            .send(RouterTask::SendCommandNoAck(packet, command_ack_sender))
            .await
            .is_err()
        {
            return false;
        }
        command_ack_receiver.await.unwrap_or(false)
    }

    /// Registers an HCI packet monitor (`HciMonitor`) with the router.
    ///
    /// # Arguments
    /// * `monitor` - The `HciMonitor` specifying matching rules and `MonitorMode`.
    ///
    /// # Returns
    /// * `Ok(mpsc::Receiver<Packet>)` yielding matching packets.
    /// * `Err(RouterError)` if the router background actor has shut down.
    pub async fn register_monitor(
        &self,
        monitor: HciMonitor,
    ) -> Result<mpsc::Receiver<Packet>, RouterError> {
        let (monitor_stream_sender, monitor_stream_receiver) = oneshot::channel();
        self.router_task_sender
            .send(RouterTask::RegisterMonitor(monitor, monitor_stream_sender))
            .await
            .map_err(|_| RouterError::ChannelClosed)?;
        monitor_stream_receiver.await.map_err(|err| RouterError::ResponseError(err.to_string()))
    }

    /// Returns the current HAL state synchronously without channel round-trip.
    pub fn get_hal_state(&self) -> HalState {
        *self.hal_state_receiver.borrow()
    }

    /// Subscribes to HAL lifecycle state transitions.
    pub fn subscribe_hal_state(&self) -> watch::Receiver<HalState> {
        self.hal_state_receiver.clone()
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::types::HalState;

    #[tokio::test]
    async fn test_router_handle_is_closed() {
        let (_task_sender, task_receiver) = mpsc::channel(1);
        let (_, hal_state_receiver) = watch::channel(HalState::Shutdown);
        let handle = RouterHandle::new(_task_sender.clone(), hal_state_receiver);
        assert!(!handle.is_closed());
        drop(_task_sender);
        drop(task_receiver);
        assert!(handle.is_closed());
    }
}
