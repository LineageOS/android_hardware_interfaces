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

//! System-level management handle and tasks for the HCI router.

use tokio::sync::{mpsc, oneshot};

use crate::chip::ChipProvisionerFactory;
use crate::transport::TransportManager;
use crate::types::HalState;

/// System lifecycle tasks sent to the background `RouterActor`.
pub(crate) enum RouterSystemTask {
    SetTransportManager(Box<dyn TransportManager>),
    SetChipProvisioner(ChipProvisionerFactory),
    Initialize(oneshot::Sender<bool>),
    TransitionState(HalState, oneshot::Sender<()>),
    Close(oneshot::Sender<()>),
    #[allow(dead_code)]
    Shutdown(oneshot::Sender<()>),
}

/// System-level handle for managing hardware initialization and HAL lifecycle states.
/// Not exposed to external crate users.
#[derive(Clone)]
pub(crate) struct RouterSystemHandle {
    sender: mpsc::Sender<RouterSystemTask>,
}

impl RouterSystemHandle {
    /// Creates a new `RouterSystemHandle`.
    pub fn new(sender: mpsc::Sender<RouterSystemTask>) -> Self {
        Self { sender }
    }

    /// Triggers hardware initialization and firmware provisioning.
    pub async fn initialize(&self) -> bool {
        let (initialize_ack_sender, initialize_ack_receiver) = oneshot::channel();
        if self.sender.send(RouterSystemTask::Initialize(initialize_ack_sender)).await.is_err() {
            return false;
        }
        initialize_ack_receiver.await.unwrap_or(false)
    }

    /// Transitions the HAL lifecycle state synchronously in test environments.
    #[cfg(test)]
    pub async fn transition_state(&self, state: HalState) {
        let (transition_ack_sender, transition_ack_receiver) = oneshot::channel();
        if self
            .sender
            .send(RouterSystemTask::TransitionState(state, transition_ack_sender))
            .await
            .is_ok()
        {
            let _ = transition_ack_receiver.await;
        }
    }

    /// Sets the transport manager used for acquiring transport backends.
    pub async fn set_transport_manager(&self, manager: Box<dyn TransportManager>) {
        if let Err(err) = self.sender.send(RouterSystemTask::SetTransportManager(manager)).await {
            log::error!("Failed to send SetTransportManager task to RouterActor: {:?}", err);
        }
    }

    /// Sets the chip provisioner factory used during initialization and resets.
    pub async fn set_chip_provisioner(&self, factory: ChipProvisionerFactory) {
        if let Err(err) = self.sender.send(RouterSystemTask::SetChipProvisioner(factory)).await {
            log::error!("Failed to send SetChipProvisioner task to RouterActor: {:?}", err);
        }
    }

    /// Initiates a graceful close of active transports and monitoring streams.
    pub async fn close(&self) {
        let (close_ack_sender, close_ack_receiver) = oneshot::channel();
        if self.sender.send(RouterSystemTask::Close(close_ack_sender)).await.is_ok() {
            let _ = close_ack_receiver.await;
        }
    }

    /// Performs a total shutdown of the router actor event loop.
    #[allow(dead_code)]
    pub async fn shutdown(&self) {
        let (shutdown_ack_sender, shutdown_ack_receiver) = oneshot::channel();
        if self.sender.send(RouterSystemTask::Shutdown(shutdown_ack_sender)).await.is_ok() {
            let _ = shutdown_ack_receiver.await;
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[tokio::test]
    async fn test_system_handle_transition_state() {
        let (system_task_sender, mut system_task_receiver) = mpsc::channel(1);
        let handle = RouterSystemHandle::new(system_task_sender);
        tokio::spawn(async move {
            handle.transition_state(HalState::Init).await;
        });
        if let Some(RouterSystemTask::TransitionState(state, ack_sender)) =
            system_task_receiver.recv().await
        {
            assert_eq!(state, HalState::Init);
            let _ = ack_sender.send(());
        } else {
            panic!("Unexpected system task received");
        }
    }
}
